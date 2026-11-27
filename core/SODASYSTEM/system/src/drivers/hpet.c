/* hpet.c - HPET 主计数器与纳秒级延时 */
#include "hpet.h"
#include "lib.h"
#include "acpi.h"
#include "kernel.h"
#include "vm.h"

#define HPET_DEFAULT_BASE   0xFED00000ULL
#define HPET_REG_GCAP_ID    0x000
#define HPET_REG_GEN_CFG    0x010
#define HPET_REG_INT_STATUS 0x020
#define HPET_REG_MAIN_CNT   0x0F0

static volatile uint64_t* hpet_mmio;
static uint64_t hpet_base;
static uint64_t hpet_period_fs;
static uint64_t hpet_frequency;
static int      hpet_available;

static uint32_t hpet_read32(uint32_t reg) {
    return *(volatile uint32_t*)((volatile uint8_t*)hpet_mmio + reg);
}

static void hpet_write32(uint32_t reg, uint32_t value) {
    *(volatile uint32_t*)((volatile uint8_t*)hpet_mmio + reg) = value;
}

static int hpet_probe(uint64_t base) {
    volatile uint64_t* mmio = (volatile uint64_t*)(uintptr_t)base;
    uint64_t cap = mmio[HPET_REG_GCAP_ID / 8];
    uint32_t period = (uint32_t)(cap >> 32);
    uint16_t vendor = (uint16_t)(cap & 0xFFFF);

    if (vendor == 0xFFFF || vendor == 0) return -1;
    if (period < 1000 || period > 1000000000u) return -1;

    hpet_period_fs = period;
    hpet_frequency = 1000000000000000ULL / period;
    return 0;
}

int hpet_init(void) {
    hpet_available = 0;
    hpet_base = 0;

    uint64_t base = acpi_hpet_base();
    if (base && !hpet_probe(base)) {
        hpet_base = base;
    } else if (!hpet_probe(HPET_DEFAULT_BASE)) {
        hpet_base = HPET_DEFAULT_BASE;
    } else {
        return -1;
    }

    hpet_mmio = (volatile uint64_t*)(uintptr_t)hpet_base;

    vm_set_uncached(hpet_base, 0x1000);

    uint32_t config = hpet_read32(HPET_REG_GEN_CFG);
    config &= ~2u;
    config |= 1u;
    hpet_write32(HPET_REG_GEN_CFG, config);
    hpet_write32(HPET_REG_INT_STATUS, 1);

    hpet_available = 1;
    return 0;
}

int hpet_ready(void) {
    return hpet_available;
}

uint64_t hpet_counter(void) {
    if (!hpet_available) return 0;

    uint32_t high_before;
    uint32_t low;
    uint32_t high_after;

    do {
        high_before = hpet_read32(HPET_REG_MAIN_CNT + 4);
        low         = hpet_read32(HPET_REG_MAIN_CNT);
        high_after  = hpet_read32(HPET_REG_MAIN_CNT + 4);
    } while (high_before != high_after);

    return ((uint64_t)high_after << 32) | low;
}

uint64_t hpet_freq_hz(void) {
    return hpet_frequency;
}

uint64_t hpet_ticks_per_us(void) {
    if (!hpet_period_fs) return 0;
    return 1000000000ULL / hpet_period_fs;
}

void hpet_delay_us(uint64_t us) {
    if (!hpet_available || !hpet_period_fs) return;

    uint64_t ticks = (us * 1000000000ULL) / hpet_period_fs;
    uint64_t start = hpet_counter();
    while ((hpet_counter() - start) < ticks) {
        __asm__ __volatile__("pause");
    }
}

void hpet_print_info(void) {
    if (!hpet_available) {
        kprintf("HPET: not available\n");
        return;
    }

    uint64_t cap = *(volatile uint64_t*)((volatile uint8_t*)hpet_mmio + HPET_REG_GCAP_ID);
    uint32_t config = hpet_read32(HPET_REG_GEN_CFG);

    kprintf("HPET: base=0x%llx period=%llu fs freq=%llu Hz\n",
            (unsigned long long)hpet_base,
            (unsigned long long)hpet_period_fs,
            (unsigned long long)hpet_frequency);
    kprintf("HPET: rev=%u comparators=%u counter64=%u legacy=%u cfg=0x%x cnt=%llu\n",
            (unsigned int)(cap & 0xFF),
            (unsigned int)(((cap >> 8) & 0x1F) + 1),
            (unsigned int)((cap >> 13) & 1),
            (unsigned int)((cap >> 15) & 1),
            (unsigned int)config,
            (unsigned long long)hpet_counter());
}
