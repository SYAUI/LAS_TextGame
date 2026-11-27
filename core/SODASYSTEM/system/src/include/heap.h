/* heap.h - 内核堆 */
#ifndef SODA_HEAP_H
#define SODA_HEAP_H

#include "types.h"

#define HEAP_VADDR        0xFFFF900000000000ULL
#define HEAP_INITIAL_SIZE (256 * 1024)
#define HEAP_GROW_SIZE    (256 * 1024)
#define HEAP_MAX_SIZE     (64 * 1024 * 1024)

void  heap_init(void);
int   heap_ready(void);

void* kmalloc(size_t size);
void  kfree(void* ptr);
void* krealloc(void* ptr, size_t size);
void* kzalloc(size_t size);

size_t   heap_used_bytes(void);
size_t   heap_free_bytes(void);
size_t   heap_mapped_bytes(void);
uint32_t heap_block_count(void);
void     heap_print_stats(void);

#endif
