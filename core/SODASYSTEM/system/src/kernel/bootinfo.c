/* bootinfo.c - 引导信息的校验与打印 */
#include "bootinfo.h"
#include "kernel.h"
#include "lib.h"

static const boot_info_t* boot_info = 0;
static uint32_t boot_info_addr = 0;
static int boot_info_valid = 0;

void bootinfo_init(uint32_t addr) {
    boot_info_addr = addr;

    if (addr < 0x1000) {
        boot_info = 0;
        boot_info_valid = 0;
        return;
    }

    boot_info = (const boot_info_t*)(uintptr_t)addr;
    if (boot_info->magic != BOOT_INFO_MAGIC ||
        boot_info->version != BOOT_INFO_VERSION ||
        boot_info->e820_count == 0 ||
        boot_info->e820_count > BOOT_E820_MAX) {
        boot_info = 0;
        boot_info_valid = 0;
        return;
    }
    boot_info_valid = 1;
}

const boot_info_t* bootinfo_get(void) {
    return boot_info;
}

const fb_info_t* bootinfo_fb(void) {
    if (!boot_info_valid) return 0;
    return &boot_info->fb;
}

int bootinfo_valid(void) {
    return boot_info_valid;
}

uint64_t bootinfo_usable_bytes(void) {
    if (!boot_info_valid) return 0;
    uint64_t total = 0;
    for (uint32_t i = 0; i < boot_info->e820_count; i++) {
        const e820_entry_t* e = &boot_info->entries[i];
        if (e->type == E820_TYPE_USABLE) total += e->length;
    }
    return total;
}

uint64_t bootinfo_total_bytes(void) {
    if (!boot_info_valid) return 0;
    uint64_t total = 0;
    for (uint32_t i = 0; i < boot_info->e820_count; i++) {
        const e820_entry_t* e = &boot_info->entries[i];
        total += e->length;
    }
    return total;
}

uint32_t bootinfo_usable_mb(void) {
    return (uint32_t)(bootinfo_usable_bytes() >> 20);
}

uint32_t bootinfo_total_mb(void) {
    return (uint32_t)(bootinfo_total_bytes() >> 20);
}

const char* bootinfo_type_name(uint32_t type) {
    switch (type) {
        case E820_TYPE_USABLE:   return "Usable";
        case E820_TYPE_RESERVED: return "Reserved";
        case E820_TYPE_ACPI:     return "ACPI";
        case E820_TYPE_NVS:      return "ACPI NVS";
        case E820_TYPE_UNUSABLE: return "Unusable";
        default:                 return "Unknown";
    }
}

void bootinfo_print_summary(void) {
    if (!boot_info_valid) {
        kprintf("BootInfo: invalid or missing (addr=0x%x)\n", boot_info_addr);
        return;
    }
    kprintf("BootInfo: E820 entries=%u usable=%u MB total=%u MB drive=0x%x\n",
            (unsigned int)boot_info->e820_count,
            (unsigned int)bootinfo_usable_mb(),
            (unsigned int)bootinfo_total_mb(),
            (unsigned int)boot_info->boot_drive);
}

void bootinfo_print_map(void) {
    if (!boot_info_valid) {
        kprintf("BootInfo: invalid or missing (addr=0x%x)\n", boot_info_addr);
        return;
    }

    kprintf("E820 memory map (%u entries):\n", (unsigned int)boot_info->e820_count);
    kprintf("  Base              Length            Type\n");
    for (uint32_t i = 0; i < boot_info->e820_count; i++) {
        const e820_entry_t* e = &boot_info->entries[i];
        kprintf("  %08x%08x  %08x%08x  %u %s\n",
                (unsigned int)(e->base >> 32),
                (unsigned int)(e->base & 0xFFFFFFFFu),
                (unsigned int)(e->length >> 32),
                (unsigned int)(e->length & 0xFFFFFFFFu),
                (unsigned int)e->type,
                bootinfo_type_name(e->type));
    }
    kprintf("Usable: %llu bytes (0x%llx)\n",
            (unsigned long long)bootinfo_usable_bytes(),
            (unsigned long long)bootinfo_usable_bytes());
}
