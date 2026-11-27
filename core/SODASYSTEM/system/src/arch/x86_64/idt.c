/* idt.c - 64 位 IDT / PIC / 中断分发 */
#include "idt.h"
#include "gdt.h"
#include "io.h"
#include "kernel.h"
#include "lib.h"
#include "panic.h"
#include "vm.h"
#include "sched.h"
#include "process.h"
#include "apic.h"

struct idt_entry {
    uint16_t isr_low;
    uint16_t kernel_cs;
    uint8_t  ist;
    uint8_t  attributes;
    uint16_t isr_mid;
    uint32_t isr_high;
    uint32_t reserved;
} __attribute__((packed));

struct idt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

static struct idt_entry idt[256];
static struct idt_ptr   idtp;

extern void isr0(void);  extern void isr1(void);  extern void isr2(void);  extern void isr3(void);
extern void isr4(void);  extern void isr5(void);  extern void isr6(void);  extern void isr7(void);
extern void isr8(void);  extern void isr9(void);  extern void isr10(void); extern void isr11(void);
extern void isr12(void); extern void isr13(void); extern void isr14(void); extern void isr15(void);
extern void isr16(void); extern void isr17(void); extern void isr18(void); extern void isr19(void);
extern void isr20(void); extern void isr21(void); extern void isr22(void); extern void isr23(void);
extern void isr24(void); extern void isr25(void); extern void isr26(void); extern void isr27(void);
extern void isr28(void); extern void isr29(void); extern void isr30(void); extern void isr31(void);

extern void irq0(void);  extern void irq1(void);  extern void irq2(void);  extern void irq3(void);
extern void irq4(void);  extern void irq5(void);  extern void irq6(void);  extern void irq7(void);
extern void irq8(void);  extern void irq9(void);  extern void irq10(void); extern void irq11(void);
extern void irq12(void); extern void irq13(void); extern void irq14(void); extern void irq15(void);

extern void sched_isr(void);
extern void vector0x40(void);
extern void vector0x50(void);
extern void vector0x51(void);
extern void vector0xFF(void);

static irq_handler_t irq_handlers[16] = { 0 };
static isr_vector_handler_t vector_handlers[256] = { 0 };

static void idt_set_gate(uint8_t n, uint64_t handler) {
    idt[n].isr_low    = (uint16_t)(handler & 0xFFFF);
    idt[n].kernel_cs  = GDT_KERNEL64_CS;
    idt[n].ist        = 0;
    idt[n].attributes = 0x8E;
    idt[n].isr_mid    = (uint16_t)((handler >> 16) & 0xFFFF);
    idt[n].isr_high   = (uint32_t)(handler >> 32);
    idt[n].reserved   = 0;
}

void idt_init(void) {
    idtp.limit = (uint16_t)(sizeof(idt) - 1);
    idtp.base  = (uint64_t)(uintptr_t)&idt;

    memset(idt, 0, sizeof(idt));

    uint64_t isr_ptrs[32] = {
        (uint64_t)isr0,  (uint64_t)isr1,  (uint64_t)isr2,  (uint64_t)isr3,
        (uint64_t)isr4,  (uint64_t)isr5,  (uint64_t)isr6,  (uint64_t)isr7,
        (uint64_t)isr8,  (uint64_t)isr9,  (uint64_t)isr10, (uint64_t)isr11,
        (uint64_t)isr12, (uint64_t)isr13, (uint64_t)isr14, (uint64_t)isr15,
        (uint64_t)isr16, (uint64_t)isr17, (uint64_t)isr18, (uint64_t)isr19,
        (uint64_t)isr20, (uint64_t)isr21, (uint64_t)isr22, (uint64_t)isr23,
        (uint64_t)isr24, (uint64_t)isr25, (uint64_t)isr26, (uint64_t)isr27,
        (uint64_t)isr28, (uint64_t)isr29, (uint64_t)isr30, (uint64_t)isr31,
    };
    for (int i = 0; i < 32; i++) idt_set_gate((uint8_t)i, isr_ptrs[i]);

    uint64_t irq_ptrs[16] = {
        (uint64_t)irq0,  (uint64_t)irq1,  (uint64_t)irq2,  (uint64_t)irq3,
        (uint64_t)irq4,  (uint64_t)irq5,  (uint64_t)irq6,  (uint64_t)irq7,
        (uint64_t)irq8,  (uint64_t)irq9,  (uint64_t)irq10, (uint64_t)irq11,
        (uint64_t)irq12, (uint64_t)irq13, (uint64_t)irq14, (uint64_t)irq15,
    };
    for (int i = 0; i < 16; i++) idt_set_gate((uint8_t)(0x20 + i), irq_ptrs[i]);

    idt_set_gate((uint8_t)SCHED_VECTOR, (uint64_t)(uintptr_t)sched_isr);
    idt_set_gate((uint8_t)APIC_TIMER_VECTOR, (uint64_t)(uintptr_t)vector0x40);
    idt_set_gate(0x50, (uint64_t)(uintptr_t)vector0x50);
    idt_set_gate(0x51, (uint64_t)(uintptr_t)vector0x51);
    idt_set_gate((uint8_t)APIC_SPURIOUS_VECTOR, (uint64_t)(uintptr_t)vector0xFF);

    idt_load();
}

void idt_load(void) {
    __asm__ __volatile__("lidt %0" : : "m"(idtp));
}

void pic_remap(void) {
    outb(0x20, 0x11); io_wait();
    outb(0xA0, 0x11); io_wait();

    outb(0x21, 0x20); io_wait();
    outb(0xA1, 0x28); io_wait();

    outb(0x21, 0x04); io_wait();
    outb(0xA1, 0x02); io_wait();

    outb(0x21, 0x01); io_wait();
    outb(0xA1, 0x01); io_wait();

    outb(0x21, 0xFF);
    outb(0xA1, 0xFF);
}

void pic_send_eoi(uint8_t irq) {
    if (irq >= 8) outb(0xA0, 0x20);
    outb(0x20, 0x20);
}

void irq_install_handler(uint8_t irq, irq_handler_t handler) {
    if (irq < 16) irq_handlers[irq] = handler;
}

void irq_unmask(uint8_t irq) {
    if (irq >= 16) return;

    if (apic_ready()) {
        ioapic_route_irq(irq, 1);
        return;
    }

    uint16_t port = (irq < 8) ? 0x21 : 0xA1;
    uint8_t  bit  = (uint8_t)(1u << (irq & 7));
    uint8_t  mask = inb(port);
    outb(port, mask & ~bit);

    /* 从片中断需要同时打开主片级联 IRQ2 */
    if (irq >= 8) {
        uint8_t master = inb(0x21);
        outb(0x21, (uint8_t)(master & ~0x04u));
    }
}

void irq_mask(uint8_t irq) {
    if (irq >= 16) return;

    if (apic_ready()) {
        ioapic_route_irq(irq, 0);
        return;
    }

    uint16_t port = (irq < 8) ? 0x21 : 0xA1;
    uint8_t  bit  = (uint8_t)(1u << (irq & 7));
    uint8_t  mask = inb(port);
    outb(port, mask | bit);
}

void isr_install_vector(uint8_t vector, isr_vector_handler_t handler) {
    vector_handlers[vector] = handler;
}

regs_t* isr_handler(regs_t* r) {
    if (r->int_no == 14) {
        vm_page_fault(r);
    }

    if (r->int_no < 0x20) {
        if (r->cs & 3) {
            kprintf("\nUser exception %llu: err=0x%llx rip=0x%llx\n",
                    (unsigned long long)r->int_no,
                    (unsigned long long)r->err_code,
                    (unsigned long long)r->rip);
            process_exit_current(-1);
        }
        panic_exception(r);
    }

    if (r->int_no < 0x30) {
        uint8_t irq = (uint8_t)(r->int_no - 0x20);
        if (irq < 16 && irq_handlers[irq]) {
            irq_handlers[irq](r);
        }
        if (apic_ready()) apic_send_eoi();
        else              pic_send_eoi(irq);

        if (irq == 0 && sched_ready()) {
            r = sched_tick(r);
        }
        return r;
    }

    if (r->int_no == SCHED_VECTOR) {
        if (!sched_ready()) {
            panic("scheduler interrupt before initialization");
        }
        return sched_switch(r);
    }

    if (vector_handlers[r->int_no]) {
        return vector_handlers[r->int_no](r);
    }

    panic("unexpected interrupt vector %llu",
          (unsigned long long)r->int_no);
}
