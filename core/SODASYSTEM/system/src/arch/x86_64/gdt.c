/* gdt.c - 64 位 GDT、每 CPU TSS 与栈切换 */
#include "gdt.h"
#include "lib.h"

#define GDT_FIXED_ENTRIES 7
#define GDT_ENTRY_COUNT   (GDT_FIXED_ENTRIES + GDT_MAX_CPUS * 2)

typedef struct {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  flags_limit_high;
    uint8_t  base_high;
} __attribute__((packed)) gdt_entry_t;

typedef struct {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  flags_limit_high;
    uint8_t  base_high;
    uint32_t base_upper;
    uint32_t reserved;
} __attribute__((packed)) tss_desc_t;

typedef struct {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist[7];
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap_base;
} __attribute__((packed)) tss_t;

typedef struct {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed)) gdt_ptr_t;

typedef struct {
    gdt_entry_t entries[GDT_ENTRY_COUNT];
} __attribute__((aligned(16))) gdt_table_t;

static gdt_table_t gdt_table;
static tss_t       tss[GDT_MAX_CPUS];
static gdt_ptr_t   gdt_pointer;

static void gdt_set_entry(gdt_entry_t* e, uint32_t base, uint32_t limit,
                          uint8_t access, uint8_t flags) {
    e->limit_low         = (uint16_t)(limit & 0xFFFF);
    e->base_low          = (uint16_t)(base & 0xFFFF);
    e->base_mid          = (uint8_t)((base >> 16) & 0xFF);
    e->access            = access;
    e->flags_limit_high  = (uint8_t)(((limit >> 16) & 0x0F) | (flags & 0xF0));
    e->base_high         = (uint8_t)((base >> 24) & 0xFF);
}

static void gdt_set_tss(tss_desc_t* d, uint64_t base, uint32_t limit) {
    d->limit_low        = (uint16_t)(limit & 0xFFFF);
    d->base_low         = (uint16_t)(base & 0xFFFF);
    d->base_mid         = (uint8_t)((base >> 16) & 0xFF);
    d->access           = 0x89;
    d->flags_limit_high = (uint8_t)((limit >> 16) & 0x0F);
    d->base_high        = (uint8_t)((base >> 24) & 0xFF);
    d->base_upper       = (uint32_t)(base >> 32);
    d->reserved         = 0;
}

static void gdt_reload_segments(void) {
    uint16_t ds = GDT_KERNEL64_DS;
    __asm__ __volatile__("mov %0, %%ds; mov %0, %%es; mov %0, %%fs; "
                         "mov %0, %%gs; mov %0, %%ss"
                         : : "r"(ds) : "memory");
}

void tss_set_rsp0_cpu(uint32_t cpu, uint64_t rsp0) {
    if (cpu < GDT_MAX_CPUS) tss[cpu].rsp0 = rsp0;
}

uint64_t tss_get_rsp0_cpu(uint32_t cpu) {
    if (cpu < GDT_MAX_CPUS) return tss[cpu].rsp0;
    return 0;
}

void tss_set_rsp0(uint64_t rsp0) {
    tss_set_rsp0_cpu(0, rsp0);
}

uint64_t tss_get_rsp0(void) {
    return tss_get_rsp0_cpu(0);
}

void gdt_init(void) {
    memset(&gdt_table, 0, sizeof(gdt_table));
    memset(tss, 0, sizeof(tss));

    gdt_set_entry(&gdt_table.entries[0], 0, 0, 0, 0);
    gdt_set_entry(&gdt_table.entries[1], 0, 0xFFFF, 0x9A, 0xC0);
    gdt_set_entry(&gdt_table.entries[2], 0, 0xFFFF, 0x92, 0xC0);
    gdt_set_entry(&gdt_table.entries[3], 0, 0xFFFF, 0x9A, 0xA0);
    gdt_set_entry(&gdt_table.entries[4], 0, 0xFFFF, 0x92, 0xC0);
    gdt_set_entry(&gdt_table.entries[5], 0, 0xFFFF, 0xF2, 0xC0);
    gdt_set_entry(&gdt_table.entries[6], 0, 0xFFFF, 0xFA, 0xA0);

    for (uint32_t cpu = 0; cpu < GDT_MAX_CPUS; cpu++) {
        tss[cpu].iomap_base = (uint16_t)sizeof(tss_t);
        tss[cpu].rsp0 = 0x9F000;
        gdt_set_tss((tss_desc_t*)&gdt_table.entries[GDT_FIXED_ENTRIES + cpu * 2],
                    (uint64_t)(uintptr_t)&tss[cpu],
                    (uint32_t)(sizeof(tss_t) - 1));
    }

    gdt_pointer.limit = (uint16_t)(sizeof(gdt_table) - 1);
    gdt_pointer.base  = (uint64_t)(uintptr_t)&gdt_table;

    __asm__ __volatile__("lgdt %0" : : "m"(gdt_pointer));
    __asm__ __volatile__("ltr %0" : : "rm"((uint16_t)GDT_TSS));

    gdt_reload_segments();
}



void gdt_init_ap(uint32_t cpu) {
    if (cpu >= GDT_MAX_CPUS) return;

    __asm__ __volatile__("lgdt %0" : : "m"(gdt_pointer));

    __asm__ __volatile__("ltr %0" : : "rm"(GDT_TSS_SELECTOR(cpu)));
    gdt_reload_segments();
}
