/* smp.c - BSP/AP 启动、每 CPU 状态、IPI 与 TLB shootdown */
#include "smp.h"
#include "acpi.h"
#include "apic.h"
#include "clock.h"
#include "gdt.h"
#include "heap.h"
#include "idt.h"
#include "kernel.h"
#include "lib.h"
#include "sched.h"
#include "spinlock.h"
#include "vm.h"

#define IA32_GS_BASE 0xC0000101u
#define AP_TRAMPOLINE_ADDR 0x6000u
#define AP_PARAM_ADDR      0x6F00u
#define AP_SIPI_VECTOR     0x06u

extern const uint8_t _binary_out_ap_trampoline_bin_start[];
extern const uint8_t _binary_out_ap_trampoline_bin_end[];

static cpu_t cpus[SMP_MAX_CPUS];
static int cpu_count = 1;
static volatile uint32_t tlb_ack;
static int next_ipi_cpu;

static void write_msr(uint32_t msr, uint64_t value) {
    uint32_t lo = (uint32_t)value;
    uint32_t hi = (uint32_t)(value >> 32);
    __asm__ __volatile__("wrmsr" : : "c"(msr), "a"(lo), "d"(hi));
}

cpu_t* smp_cpu(int index) {
    if (index < 0 || index >= SMP_MAX_CPUS) return 0;
    return &cpus[index];
}

cpu_t* smp_this_cpu(void) {
    cpu_t* cpu;
    __asm__ __volatile__("mov %%gs:0, %0" : "=r"(cpu));

    uintptr_t value = (uintptr_t)cpu;
    uintptr_t first = (uintptr_t)&cpus[0];
    uintptr_t last  = (uintptr_t)&cpus[SMP_MAX_CPUS];
    if (value < first || value >= last) return &cpus[0];
    return cpu;
}

void smp_set_this_cpu(cpu_t* cpu) {
    if (!cpu) return;
    cpu->self = (uint64_t)(uintptr_t)cpu;
    write_msr(IA32_GS_BASE, (uint64_t)(uintptr_t)cpu);
}

int smp_cpu_count(void) {
    return cpu_count;
}

int smp_self_index(void) {
    cpu_t* cpu = smp_this_cpu();
    return cpu ? (int)cpu->index : 0;
}

uint8_t smp_cpu_apic_id(int index) {
    if (index < 0 || index >= cpu_count) return 0xFF;
    return (uint8_t)cpus[index].apic_id;
}

int smp_apic_id_to_cpu(uint8_t apic_id) {
    for (int i = 0; i < cpu_count; i++) {
        if ((uint8_t)cpus[i].apic_id == apic_id) return i;
    }
    return -1;
}

int smp_online_count(void) {
    int count = 0;
    for (int i = 0; i < cpu_count; i++) {
        if (cpus[i].online) count++;
    }
    return count;
}

static regs_t* smp_reschedule_ipi(regs_t* r) {
    apic_send_eoi();
    if (sched_ready()) return sched_switch(r);
    return r;
}

static regs_t* smp_tlb_ipi(regs_t* r) {
    (void)r;

    uint64_t cr3;
    __asm__ __volatile__("mov %%cr3, %0" : "=r"(cr3));
    __asm__ __volatile__("mov %0, %%cr3" : : "r"(cr3) : "memory");

    __atomic_fetch_add(&tlb_ack, 1, __ATOMIC_SEQ_CST);
    apic_send_eoi();
    return r;
}

int smp_init_bsp(void) {
    memset(cpus, 0, sizeof(cpus));
    tlb_ack = 0;
    next_ipi_cpu = 0;

    int count = apic_ready() ? (int)acpi_cpu_count() : 1;
    if (count < 1) count = 1;
    if (count > SMP_MAX_CPUS) count = SMP_MAX_CPUS;

    for (int i = 0; i < count; i++) {
        cpus[i].self = (uint64_t)(uintptr_t)&cpus[i];
        cpus[i].index = (uint32_t)i;
        cpus[i].apic_id = acpi_cpu_apic_id((uint32_t)i);
        cpus[i].active_cr3 = vm_kernel_pml4();
        cpus[i].online = 0;
        cpus[i].started = 0;
    }

    uint8_t bsp_id = apic_id();
    int bsp_slot = -1;
    for (int i = 0; i < count; i++) {
        if (cpus[i].apic_id == bsp_id) {
            bsp_slot = i;
            break;
        }
    }

    if (bsp_slot > 0) {
        uint8_t saved = cpus[0].apic_id;
        cpus[0].apic_id = bsp_id;
        cpus[bsp_slot].apic_id = saved;
    } else if (bsp_slot < 0) {
        cpus[0].apic_id = bsp_id;
    }

    cpus[0].online = 1;
    cpus[0].started = 1;
    cpu_count = count;

    smp_set_this_cpu(&cpus[0]);

    isr_install_vector(SMP_IPI_RESCHEDULE, smp_reschedule_ipi);
    isr_install_vector(SMP_IPI_TLB, smp_tlb_ipi);

    return cpu_count;
}

void smp_send_ipi(int cpu, uint8_t vector) {
    if (cpu < 0 || cpu >= cpu_count) return;
    if (cpu == smp_self_index()) return;
    if (!cpus[cpu].online) return;
    apic_send_ipi((uint8_t)cpus[cpu].apic_id, vector);
}

void smp_broadcast_ipi(uint8_t vector) {
    for (int i = 0; i < cpu_count; i++) {
        if (i != smp_self_index() && cpus[i].online) {
            apic_send_ipi((uint8_t)cpus[i].apic_id, vector);
        }
    }
}

void smp_send_reschedule(int cpu) {
    smp_send_ipi(cpu, SMP_IPI_RESCHEDULE);
}

int smp_tlb_shootdown(void) {
    int self = smp_self_index();
    int others = 0;

    for (int i = 0; i < cpu_count; i++) {
        if (i != self && cpus[i].online) others++;
    }
    if (others == 0) return 0;

    __atomic_store_n(&tlb_ack, 0, __ATOMIC_SEQ_CST);

    for (int i = 0; i < cpu_count; i++) {
        if (i != self && cpus[i].online) {
            apic_send_ipi((uint8_t)cpus[i].apic_id, SMP_IPI_TLB);
        }
    }

    for (uint32_t i = 0; i < 100000; i++) {
        if (__atomic_load_n(&tlb_ack, __ATOMIC_SEQ_CST) >= (uint32_t)others) break;
        clock_delay_us(10);
    }

    return (int)__atomic_load_n(&tlb_ack, __ATOMIC_SEQ_CST);
}

void ap_main(uint32_t cpu_index) {
    cpu_t* cpu = smp_cpu((int)cpu_index);
    if (!cpu) {
        for (;;) __asm__ __volatile__("cli; hlt");
    }

    idt_load();
    gdt_init_ap(cpu_index);
    smp_set_this_cpu(cpu);

    if (apic_init_ap(cpu_index) != 0 ||
        apic_timer_start_ap(clock_hz()) != 0) {
        cpu->started = 1;
        cpu->online = 0;
        for (;;) __asm__ __volatile__("cli; hlt");
    }

    cpu->started = 1;
    sched_ap_start((int)cpu_index);

    for (;;) __asm__ __volatile__("cli; hlt");
}

int smp_start_aps(void) {
    if (cpu_count <= 1) return 0;

    uint32_t trampoline_size = (uint32_t)(_binary_out_ap_trampoline_bin_end -
                                          _binary_out_ap_trampoline_bin_start);
    if (trampoline_size == 0 || trampoline_size > 0xE00) return -1;

    memcpy((void*)(uintptr_t)AP_TRAMPOLINE_ADDR,
           _binary_out_ap_trampoline_bin_start, trampoline_size);

    volatile uint64_t* param = (volatile uint64_t*)(uintptr_t)AP_PARAM_ADDR;

    for (int index = 1; index < cpu_count; index++) {
        if (cpus[index].apic_id == 0xFF) continue;

        uint8_t* stack = kmalloc(SMP_AP_STACK_SIZE);
        if (!stack) {
            kprintf("SMP: no stack for CPU %d\n", index);
            continue;
        }
        memset(stack, 0, SMP_AP_STACK_SIZE);

        thread_t* idle = sched_create_idle(index,
                                           (uint64_t)(uintptr_t)stack,
                                           (uint64_t)(uintptr_t)stack + SMP_AP_STACK_SIZE);
        if (!idle) {
            kfree(stack);
            kprintf("SMP: no idle thread for CPU %d\n", index);
            continue;
        }

        cpus[index].idle = idle;
        cpus[index].online = 0;
        cpus[index].started = 0;

        param[0] = vm_kernel_pml4();
        param[1] = (uint64_t)(uintptr_t)stack + SMP_AP_STACK_SIZE;
        param[2] = (uint64_t)index;
        param[3] = (uint64_t)(uintptr_t)ap_main;
        wmb();

        apic_send_init((uint8_t)cpus[index].apic_id);
        clock_delay_us(10000);
        apic_send_sipi((uint8_t)cpus[index].apic_id, AP_SIPI_VECTOR);
        clock_delay_us(200);
        apic_send_sipi((uint8_t)cpus[index].apic_id, AP_SIPI_VECTOR);
        clock_delay_us(1000);

        int online = 0;
        for (uint32_t wait = 0; wait < 10000; wait++) {
            if (cpus[index].online) {
                online = 1;
                break;
            }
            clock_delay_us(100);
        }
        if (!online) {
            kprintf("SMP: CPU %d failed to boot\n", index);
        }
    }

    return 0;
}

void smp_print_info(void) {
    kprintf("SMP: cpus=%d online=%d\n", cpu_count, smp_online_count());
    kprintf("CPU APIC ONLINE CURRENT          IDLE_TICKS SWITCHES TIMER\n");
    for (int i = 0; i < cpu_count; i++) {
        thread_t* cur = cpus[i].current;
        kprintf("%3d %4u %6d %-16s %10llu %8llu %5llu\n",
                i,
                (unsigned int)cpus[i].apic_id,
                cpus[i].online ? 1 : 0,
                cur ? cur->name : "-",
                (unsigned long long)cpus[i].idle_ticks,
                (unsigned long long)cpus[i].switches,
                (unsigned long long)cpus[i].timer_irqs);
    }
}
