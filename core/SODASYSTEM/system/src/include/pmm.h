/* pmm.h - 物理页帧管理器 */
#ifndef SODA_PMM_H
#define SODA_PMM_H

#include "types.h"

#define PMM_FRAME_SIZE  4096u
#define PMM_MAX_PHYS    0x100000000ULL
#define PMM_MAX_FRAMES  (PMM_MAX_PHYS / PMM_FRAME_SIZE)

#define PMM_OK                0
#define PMM_ERR_INVALID      -1
#define PMM_ERR_NOT_ALLOCATED -2
#define PMM_ERR_NOT_READY    -3

void pmm_init(void);
int  pmm_ready(void);

uint64_t pmm_alloc_frame(void);
int      pmm_free_frame(uint64_t addr);
int      pmm_frame_is_allocated(uint64_t addr);

uint32_t pmm_usable_frames(void);
uint32_t pmm_free_frames(void);
uint32_t pmm_reserved_frames(void);
uint32_t pmm_allocated_frames(void);

uint64_t pmm_frame_size(void);
uint64_t pmm_managed_bytes(void);
uint64_t pmm_usable_bytes(void);
uint64_t pmm_free_bytes(void);
uint64_t pmm_reserved_bytes(void);
uint64_t pmm_allocated_bytes(void);

void pmm_print_stats(void);

#endif
