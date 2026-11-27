/* pmm.c - 基于 E820 的物理页帧位图分配器 */
#include "pmm.h"
#include "bootinfo.h"
#include "kernel.h"
#include "lib.h"

#define PMM_BITMAP_WORDS (PMM_MAX_FRAMES / 32u)

extern char __kernel_start[];
extern char __kernel_end[];

static uint32_t used_map[PMM_BITMAP_WORDS];
static uint32_t alloc_map[PMM_BITMAP_WORDS];

static uint32_t usable_frames;
static uint32_t reserved_frames;
static uint32_t allocated_frames;
static uint32_t free_frames;
static uint32_t search_hint;
static int      pmm_is_ready;

static int map_test(const uint32_t* map, uint32_t frame) {
    return (int)((map[frame >> 5] >> (frame & 31)) & 1u);
}

static void map_set(uint32_t* map, uint32_t frame) {
    map[frame >> 5] |= (1u << (frame & 31));
}

static void map_clear(uint32_t* map, uint32_t frame) {
    map[frame >> 5] &= ~(1u << (frame & 31));
}

/* 将 E820 可用区间中的完整页帧标记为空闲 */
static void pmm_mark_usable(uint64_t base, uint64_t length) {
    if (base >= PMM_MAX_PHYS || length == 0) return;
    if (length > PMM_MAX_PHYS - base) length = PMM_MAX_PHYS - base;

    uint64_t start = (base + PMM_FRAME_SIZE - 1) &
                     ~(uint64_t)(PMM_FRAME_SIZE - 1);
    uint64_t end = (base + length) & ~(uint64_t)(PMM_FRAME_SIZE - 1);
    if (end > PMM_MAX_PHYS) end = PMM_MAX_PHYS;
    if (start >= end) return;

    uint32_t first = (uint32_t)(start / PMM_FRAME_SIZE);
    uint32_t last  = (uint32_t)(end / PMM_FRAME_SIZE);

    for (uint32_t f = first; f < last; f++) {
        if (map_test(used_map, f)) {
            map_clear(used_map, f);
            usable_frames++;
        }
    }
}

/* 将覆盖指定范围的页帧标记为保留 */
static void pmm_reserve_range(uint64_t base, uint64_t length) {
    if (length == 0 || base >= PMM_MAX_PHYS) return;
    if (length > PMM_MAX_PHYS - base) length = PMM_MAX_PHYS - base;

    uint64_t end = base + length;
    uint32_t first = (uint32_t)(base / PMM_FRAME_SIZE);
    uint32_t last  = (uint32_t)((end + PMM_FRAME_SIZE - 1) / PMM_FRAME_SIZE);
    if (last > PMM_MAX_FRAMES) last = (uint32_t)PMM_MAX_FRAMES;

    for (uint32_t f = first; f < last; f++) {
        if (!map_test(used_map, f)) {
            map_set(used_map, f);
            reserved_frames++;
        } else {
            map_set(used_map, f);
        }
    }
}

void pmm_init(void) {
    pmm_is_ready = 0;
    usable_frames = 0;
    reserved_frames = 0;
    allocated_frames = 0;
    free_frames = 0;
    search_hint = 0;

    memset(used_map, 0xFF, sizeof(used_map));
    memset(alloc_map, 0x00, sizeof(alloc_map));

    if (!bootinfo_valid()) {
        kprintf("PMM: no valid E820 map\n");
        return;
    }

    const boot_info_t* bi = bootinfo_get();
    for (uint32_t i = 0; i < bi->e820_count; i++) {
        const e820_entry_t* e = &bi->entries[i];
        if (e->type == E820_TYPE_USABLE) {
            pmm_mark_usable(e->base, e->length);
        }
    }

    if (usable_frames == 0) {
        kprintf("PMM: no usable frames\n");
        return;
    }

    pmm_reserve_range(0, 0x100000);

    uint64_t kstart = (uint64_t)(uintptr_t)__kernel_start;
    uint64_t kend   = (uint64_t)(uintptr_t)__kernel_end;
    if (kend > kstart) pmm_reserve_range(kstart, kend - kstart);

    pmm_reserve_range(BOOT_INFO_ADDR, sizeof(boot_info_t));

    if (reserved_frames > usable_frames) {
        kprintf("PMM: invalid reserve accounting\n");
        return;
    }

    free_frames = usable_frames - reserved_frames;
    pmm_is_ready = 1;
}

int pmm_ready(void) {
    return pmm_is_ready;
}

uint64_t pmm_alloc_frame(void) {
    if (!pmm_is_ready || free_frames == 0) return 0;

    uint32_t start_word = search_hint >> 5;
    for (uint32_t n = 0; n < PMM_BITMAP_WORDS; n++) {
        uint32_t w = start_word + n;
        if (w >= PMM_BITMAP_WORDS) w -= PMM_BITMAP_WORDS;

        uint32_t inv = ~used_map[w];
        while (inv) {
            uint32_t bit = (uint32_t)__builtin_ctz(inv);
            uint32_t f = w * 32 + bit;
            if (f < PMM_MAX_FRAMES) {
                map_set(used_map, f);
                map_set(alloc_map, f);
                free_frames--;
                allocated_frames++;
                search_hint = f + 1;
                if (search_hint >= PMM_MAX_FRAMES) search_hint = 0;
                return (uint64_t)f * PMM_FRAME_SIZE;
            }
            inv &= inv - 1;
        }
    }

    return 0;
}

int pmm_free_frame(uint64_t addr) {
    if (!pmm_is_ready) return PMM_ERR_NOT_READY;
    if (addr & (PMM_FRAME_SIZE - 1)) return PMM_ERR_INVALID;

    uint64_t f64 = addr / PMM_FRAME_SIZE;
    if (f64 >= PMM_MAX_FRAMES) return PMM_ERR_INVALID;

    uint32_t f = (uint32_t)f64;
    if (!map_test(alloc_map, f)) return PMM_ERR_NOT_ALLOCATED;

    map_clear(alloc_map, f);
    map_clear(used_map, f);
    allocated_frames--;
    free_frames++;

    if (f < search_hint) search_hint = f;
    return PMM_OK;
}

int pmm_frame_is_allocated(uint64_t addr) {
    if (!pmm_is_ready) return 0;
    if (addr & (PMM_FRAME_SIZE - 1)) return 0;

    uint64_t f64 = addr / PMM_FRAME_SIZE;
    if (f64 >= PMM_MAX_FRAMES) return 0;
    return map_test(alloc_map, (uint32_t)f64);
}

uint32_t pmm_usable_frames(void)    { return usable_frames; }
uint32_t pmm_free_frames(void)      { return free_frames; }
uint32_t pmm_reserved_frames(void)  { return reserved_frames; }
uint32_t pmm_allocated_frames(void) { return allocated_frames; }

uint64_t pmm_frame_size(void)       { return PMM_FRAME_SIZE; }
uint64_t pmm_managed_bytes(void)    { return PMM_MAX_PHYS; }
uint64_t pmm_usable_bytes(void)     { return (uint64_t)usable_frames * PMM_FRAME_SIZE; }
uint64_t pmm_free_bytes(void)       { return (uint64_t)free_frames * PMM_FRAME_SIZE; }
uint64_t pmm_reserved_bytes(void)   { return (uint64_t)reserved_frames * PMM_FRAME_SIZE; }
uint64_t pmm_allocated_bytes(void)  { return (uint64_t)allocated_frames * PMM_FRAME_SIZE; }

void pmm_print_stats(void) {
    if (!pmm_is_ready) {
        kprintf("PMM: not ready\n");
        return;
    }

    kprintf("PMM: frame=%u bytes, managed=%llu MB\n",
            (unsigned int)PMM_FRAME_SIZE,
            (unsigned long long)(PMM_MAX_PHYS >> 20));
    kprintf("PMM: usable=%u frames (%llu KB), free=%u, reserved=%u, allocated=%u\n",
            (unsigned int)usable_frames,
            (unsigned long long)(pmm_usable_bytes() >> 10),
            (unsigned int)free_frames,
            (unsigned int)reserved_frames,
            (unsigned int)allocated_frames);
    kprintf("PMM: free=%llu KB, reserved=%llu KB, allocated=%llu KB\n",
            (unsigned long long)(pmm_free_bytes() >> 10),
            (unsigned long long)(pmm_reserved_bytes() >> 10),
            (unsigned long long)(pmm_allocated_bytes() >> 10));
}


