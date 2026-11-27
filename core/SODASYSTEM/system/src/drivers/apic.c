/* apic.c - LAPIC 初始化、IOAPIC 路由与定时器 */
#include "apic.h"
#include "lib.h"
#include "acpi.h"
#include "clock.h"
#include "hpet.h"
#include "idt.h"
#include "kernel.h"
#include "pit.h"
#include "sched.h"
#include "smp.h"
#include "vm.h"

#define LAPIC_ID          0x020
#define LAPIC_VERSION     0x030
#define LAPIC_TPR         0x080
#define LAPIC_EOI         0x0B0
#define LAPIC_SVR         0x0F0
#define LAPIC_LVT_TIMER   0x320
#define LAPIC_LVT_LINT0   0x350
#define LAPIC_LVT_LINT1   0x360
#define LAPIC_LVT_ERROR   0x370
#define LAPIC_TIMER_INIT  0x380
#define LAPIC_TIMER_CUR   0x390
#define LAPIC_TIMER_DCR   0x3E0
#define LAPIC_ICR_LOW     0x300
#define LAPIC_ICR_HIGH    0x310

#define IOAPIC_REG_ID     0x00
#define IOAPIC_REG_VER    0x01
#define IOAPIC_REG_TABLE  0x10

static volatile uint32_t* lapic_mmio;
static uint32_t lapic_base;
static uint32_t ioapic_base;
static uint32_t ioapic_max_entry;
static uint32_t ioapic_version;
static int      apic_available;
static int      ioapic_available;
static uint64_t timer_bus_hz;
static volatile uint32_t timer_irqs;

static uint32_t lapic_read(uint32_t reg) {
    return lapic_mmio[reg / 4];
}

static void lapic_write(uint32_t reg, uint32_t value) {
    lapic_mmio[reg / 4] = value;
}

static int cpu_has_apic(void) {
    uint32_t a = 1, b = 0, c = 0, d = 0;
    __asm__ __volatile__("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    return (d & (1u << 9)) != 0;
}

static uint64_t read_msr(uint32_t msr) {
    uint32_t low, high;
    __asm__ __volatile__("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    return ((uint64_t)high << 32) | low;
}

static void write_msr(uint32_t msr, uint64_t value) {
    uint32_t low = (uint32_t)value;
    uint32_t high = (uint32_t)(value >> 32);
    __asm__ __volatile__("wrmsr" : : "c"(msr), "a"(low), "d"(high));
}

/* ---------- IOAPIC ---------- */
static uint32_t ioapic_read(uint32_t reg) {
    *(volatile uint32_t*)(uintptr_t)ioapic_base = reg;
    return *(volatile uint32_t*)(uintptr_t)(ioapic_base + 0x10);
}

static void ioapic_write(uint32_t reg, uint32_t value) {
    *(volatile uint32_t*)(uintptr_t)ioapic_base = reg;
    *(volatile uint32_t*)(uintptr_t)(ioapic_base + 0x10) = value;
}

static int ioapic_init(void) {
    ioapic_base = (uint32_t)acpi_ioapic_base();
    if (!ioapic_base) ioapic_base = 0xFEC00000;

    vm_set_uncached(ioapic_base, 0x1000);

    uint32_t ver = ioapic_read(IOAPIC_REG_VER);
    if (ver == 0 || ver == 0xFFFFFFFFu) return -1;

    ioapic_version  = ver & 0xFF;
    ioapic_max_entry = (ver >> 16) & 0xFF;
    if (ioapic_max_entry > 0xEF) ioapic_max_entry = 0xEF;

    for (uint32_t i = 0; i <= ioapic_max_entry; i++) {
        ioapic_write(IOAPIC_REG_TABLE + i * 2, 1u << 16);
        ioapic_write(IOAPIC_REG_TABLE + i * 2 + 1, 0);
    }

    ioapic_available = 1;
    return 0;
}

void ioapic_route_irq(uint8_t irq, int enable) {
    if (!ioapic_available) return;

    uint32_t gsi = irq;
    uint16_t flags = 0;
    acpi_irq_to_gsi(irq, &gsi, &flags);

    uint32_t gsi_base = acpi_ioapic_gsi_base();
    if (gsi < gsi_base) return;
    uint32_t index = gsi - gsi_base;
    if (index > ioapic_max_entry) return;

    uint32_t low = (uint32_t)(0x20 + irq);
    if (flags & 0x2) low |= 1u << 15;   /* 电平触发 */
    if (flags & 0x1) low |= 1u << 13;   /* 低电平有效 */
    if (!enable)     low |= 1u << 16;   /* 屏蔽 */

    uint32_t high = (uint32_t)apic_id() << 24;

    ioapic_write(IOAPIC_REG_TABLE + index * 2, low);
    ioapic_write(IOAPIC_REG_TABLE + index * 2 + 1, high);
}

/* ---------- LAPIC ---------- */
uint8_t apic_id(void) {
    if (!lapic_mmio) return 0;
    return (uint8_t)(lapic_read(LAPIC_ID) >> 24);
}

void apic_send_eoi(void) {
    if (apic_available) lapic_write(LAPIC_EOI, 0);
}

static regs_t* apic_spurious_handler(regs_t* r) {
    return r;
}

static regs_t* apic_timer_handler(regs_t* r) {
    cpu_t* cpu = smp_this_cpu();

    lapic_write(LAPIC_EOI, 0);
    timer_irqs++;
    if (cpu) {
        cpu->timer_irqs++;
        if (cpu->index == 0) clock_tick();
    } else {
        clock_tick();
    }

    if (sched_ready()) return sched_tick(r);
    return r;
}

int apic_init(void) {
    apic_available = 0;
    ioapic_available = 0;
    timer_bus_hz = 0;
    timer_irqs = 0;

    if (!cpu_has_apic()) return -1;

    uint64_t base = acpi_lapic_base();
    if (!base) base = 0xFEE00000ULL;
    if (base >= 0x100000000ULL) return -1;

    uint64_t apic_msr = read_msr(0x1B);
    uint64_t apic_base = apic_msr & 0x000FFFFFFFFFF000ULL;
    if (apic_base == 0) apic_base = base;
    write_msr(0x1B, apic_base | (1u << 11));

    lapic_base = (uint32_t)apic_base;
    lapic_mmio = (volatile uint32_t*)(uintptr_t)lapic_base;
    vm_set_uncached(lapic_base, 0x1000);

    lapic_write(LAPIC_SVR, 0x100u | APIC_SPURIOUS_VECTOR);
    lapic_write(LAPIC_TPR, 0);
    lapic_write(LAPIC_LVT_TIMER, 1u << 16);
    lapic_write(LAPIC_LVT_LINT0, 1u << 16);
    lapic_write(LAPIC_LVT_LINT1, 1u << 16);
    lapic_write(LAPIC_LVT_ERROR, 1u << 16);
    lapic_write(LAPIC_EOI, 0);

    isr_install_vector(APIC_SPURIOUS_VECTOR, apic_spurious_handler);

    if (ioapic_init() != 0) {
        /* 无 IOAPIC 时进入 PIC 虚拟线模式，LINT0 传递 ExtINT */
        lapic_write(LAPIC_LVT_LINT0, 0x700);
        lapic_write(LAPIC_LVT_LINT1, 1u << 16);
        return -1;
    }

    apic_available = 1;
    return 0;
}

int apic_ready(void) {
    return apic_available;
}

static uint32_t apic_timer_measure(void) {
    lapic_write(LAPIC_TIMER_DCR, 0x3);          /* 分频 16 */
    lapic_write(LAPIC_LVT_TIMER, 1u << 16);
    lapic_write(LAPIC_TIMER_INIT, 0xFFFFFFFFu);

    if (hpet_ready()) hpet_delay_us(10000);
    else              pit_timer2_delay_us(10000);

    uint32_t current = lapic_read(LAPIC_TIMER_CUR);
    lapic_write(LAPIC_TIMER_INIT, 0);
    lapic_write(LAPIC_LVT_TIMER, 1u << 16);

    return 0xFFFFFFFFu - current;
}

int apic_timer_start(uint32_t hz) {
    if (!apic_available || hz == 0) return -1;

    uint32_t counts = apic_timer_measure();
    if (counts < 100) return -2;

    uint64_t bus_hz = (uint64_t)counts * 100u;
    uint32_t initial = (uint32_t)((bus_hz + hz / 2) / hz);
    if (initial < 16) initial = 16;
    if (initial > 0xFFFFFFFFu) return -3;

    timer_bus_hz = bus_hz;

    isr_install_vector(APIC_TIMER_VECTOR, apic_timer_handler);

    lapic_write(LAPIC_TIMER_DCR, 0x3);
    lapic_write(LAPIC_TIMER_INIT, initial);
    lapic_write(LAPIC_LVT_TIMER, APIC_TIMER_VECTOR | (1u << 17));

    clock_set_source("LAPIC timer");
    return 0;
}

uint64_t apic_timer_bus_hz(void) {
    return timer_bus_hz;
}

static void apic_wait_delivery(void) {
    for (uint32_t i = 0; i < 100000; i++) {
        if (!(lapic_read(LAPIC_ICR_LOW) & (1u << 12))) return;
        clock_delay_us(10);
    }
}

void apic_send_ipi(uint8_t apic_id, uint8_t vector) {
    if (!lapic_mmio) return;
    lapic_write(LAPIC_ICR_HIGH, (uint32_t)apic_id << 24);
    lapic_write(LAPIC_ICR_LOW, (uint32_t)vector | (1u << 14));
    apic_wait_delivery();
}

void apic_send_init(uint8_t apic_id) {
    if (!lapic_mmio) return;
    lapic_write(LAPIC_ICR_HIGH, (uint32_t)apic_id << 24);
    lapic_write(LAPIC_ICR_LOW, 0x0000C500u);
    apic_wait_delivery();
}

void apic_send_sipi(uint8_t apic_id, uint8_t vector) {
    if (!lapic_mmio) return;
    lapic_write(LAPIC_ICR_HIGH, (uint32_t)apic_id << 24);
    lapic_write(LAPIC_ICR_LOW, 0x00004600u | (uint32_t)vector);
    apic_wait_delivery();
}

int apic_init_ap(uint32_t cpu_index) {
    if (!lapic_mmio) return -1;

    uint8_t expected = smp_cpu_apic_id((int)cpu_index);
    uint8_t id = apic_id();
    if (expected != 0xFF && id != expected) return -2;

    lapic_write(LAPIC_SVR, 0x100u | APIC_SPURIOUS_VECTOR);
    lapic_write(LAPIC_TPR, 0);
    lapic_write(LAPIC_LVT_TIMER, 1u << 16);
    lapic_write(LAPIC_LVT_LINT0, 1u << 16);
    lapic_write(LAPIC_LVT_LINT1, 1u << 16);
    lapic_write(LAPIC_LVT_ERROR, 1u << 16);
    lapic_write(LAPIC_EOI, 0);

    return 0;
}

int apic_timer_start_ap(uint32_t hz) {
    if (!lapic_mmio || timer_bus_hz == 0 || hz == 0) return -1;

    uint32_t initial = (uint32_t)((timer_bus_hz + hz / 2) / hz);
    if (initial < 16) initial = 16;

    lapic_write(LAPIC_TIMER_DCR, 0x3);
    lapic_write(LAPIC_TIMER_INIT, initial);
    lapic_write(LAPIC_LVT_TIMER, APIC_TIMER_VECTOR | (1u << 17));
    return 0;
}

uint32_t apic_timer_irqs(void) {
    return timer_irqs;
}

void apic_print_info(void) {
    if (!apic_available) {
        kprintf("APIC: not available (legacy PIC/PIT mode)\n");
        return;
    }

    uint32_t lvt = lapic_read(LAPIC_LVT_TIMER);
    uint32_t initial = lapic_read(LAPIC_TIMER_INIT);
    uint32_t current = lapic_read(LAPIC_TIMER_CUR);

    kprintf("APIC: lapic base=0x%x id=%u version=0x%x\n",
            (unsigned int)lapic_base,
            (unsigned int)apic_id(),
            (unsigned int)(lapic_read(LAPIC_VERSION) & 0xFF));
    kprintf("APIC: ioapic base=0x%x id=%u version=0x%x entries=%u\n",
            (unsigned int)ioapic_base,
            (unsigned int)(ioapic_read(IOAPIC_REG_ID) >> 24),
            (unsigned int)ioapic_version,
            (unsigned int)(ioapic_max_entry + 1));
    kprintf("APIC: timer bus=%llu Hz lvt=0x%x init=%u cur=%u irqs=%u\n",
            (unsigned long long)timer_bus_hz,
            (unsigned int)lvt,
            (unsigned int)initial,
            (unsigned int)current,
            (unsigned int)timer_irqs);
    kprintf("APIC: source=%s ticks=%u\n",
            clock_source(), (unsigned int)clock_ticks());
}
