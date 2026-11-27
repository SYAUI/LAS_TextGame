/* heap.c - 基于虚拟页的内核堆 */
#include "heap.h"
#include "vm.h"
#include "pmm.h"
#include "lib.h"
#include "kernel.h"

#define HEAP_MAGIC       0x48454150u
#define HEAP_ALIGN       16

typedef struct heap_block {
    uint32_t magic;
    uint32_t free;
    size_t   size;
    struct heap_block* next;
    struct heap_block* prev;
} heap_block_t;

static heap_block_t* heap_head;
static heap_block_t* heap_tail;
static size_t        heap_mapped;
static int           heap_is_ready;


static size_t align_up(size_t v) {
    return (v + HEAP_ALIGN - 1) & ~(size_t)(HEAP_ALIGN - 1);
}

static void heap_unmap_range(uint64_t vaddr, size_t size) {
    for (size_t off = 0; off < size; off += 4096) {
        uint64_t pa = 0;
        if (vm_walk(vaddr + off, &pa, 0) == VM_OK) {
            vm_unmap(vaddr + off, 4096);
            pmm_free_frame(pa);
        }
    }
}

static int heap_map_zero_range(uint64_t vaddr, size_t size) {
    size_t off = 0;
    for (; off < size; off += 4096) {
        uint64_t pa = pmm_alloc_frame();
        if (!pa) break;

        if (vm_map(vaddr + off, pa, 4096, VM_PRESENT | VM_WRITE) != VM_OK) {
            pmm_free_frame(pa);
            break;
        }
        memset((void*)(uintptr_t)(vaddr + off), 0, 4096);
    }

    if (off < size) {
        heap_unmap_range(vaddr, off);
        return -1;
    }
    return 0;
}

void heap_init(void) {
    heap_is_ready = 0;
    heap_head = 0;
    heap_tail = 0;
    heap_mapped = 0;

    if (heap_map_zero_range(HEAP_VADDR, HEAP_INITIAL_SIZE) != 0) {
        kprintf("Heap: initial mapping failed\n");
        return;
    }

    heap_mapped = HEAP_INITIAL_SIZE;

    heap_block_t* b = (heap_block_t*)(uintptr_t)HEAP_VADDR;
    b->magic = HEAP_MAGIC;
    b->free = 1;
    b->size = HEAP_INITIAL_SIZE;
    b->next = 0;
    b->prev = 0;

    heap_head = b;
    heap_tail = b;
    heap_is_ready = 1;
}

int heap_ready(void) {
    return heap_is_ready;
}

static heap_block_t* heap_find_free(size_t need) {
    for (heap_block_t* b = heap_head; b; b = b->next) {
        if (b->free && b->size >= need) return b;
    }
    return 0;
}

static int heap_grow(void) {
    if (!heap_is_ready) return -1;
    if (heap_mapped >= HEAP_MAX_SIZE) return -1;

    size_t grow = HEAP_GROW_SIZE;
    if (heap_mapped + grow > HEAP_MAX_SIZE) {
        grow = HEAP_MAX_SIZE - heap_mapped;
    }
    grow &= ~(size_t)4095;
    if (grow == 0) return -1;

    uint64_t at = HEAP_VADDR + heap_mapped;
    if (heap_map_zero_range(at, grow) != 0) return -1;

    heap_block_t* nb = (heap_block_t*)(uintptr_t)at;
    nb->magic = HEAP_MAGIC;
    nb->free = 1;
    nb->size = grow;
    nb->next = 0;
    nb->prev = heap_tail;

    if (!heap_tail) {
        heap_head = nb;
        heap_tail = nb;
    } else {
        heap_tail->next = nb;
        if (heap_tail->free) {
            heap_tail->size += grow;
            heap_tail->next = 0;
        } else {
            heap_tail = nb;
        }
    }

    heap_mapped += grow;
    return 0;
}

void* kmalloc(size_t size) {
    if (!heap_is_ready || size == 0) return 0;

    size_t need = align_up(size + sizeof(heap_block_t));
    if (need < sizeof(heap_block_t) + HEAP_ALIGN) {
        need = sizeof(heap_block_t) + HEAP_ALIGN;
    }

    for (;;) {
        heap_block_t* b = heap_find_free(need);
        if (b) {
            if (b->size >= need + sizeof(heap_block_t) + HEAP_ALIGN) {
                heap_block_t* nb = (heap_block_t*)((uint8_t*)b + need);
                nb->magic = HEAP_MAGIC;
                nb->free = 1;
                nb->size = b->size - need;
                nb->next = b->next;
                nb->prev = b;

                if (nb->next) nb->next->prev = nb;
                else           heap_tail = nb;

                b->size = need;
                b->next = nb;
            }
            b->free = 0;
            return (void*)(b + 1);
        }

        if (heap_grow() != 0) return 0;
    }
}

void kfree(void* ptr) {
    if (!ptr || !heap_is_ready) return;

    uintptr_t addr = (uintptr_t)ptr;
    if (addr < HEAP_VADDR || addr >= HEAP_VADDR + heap_mapped) return;

    heap_block_t* b = ((heap_block_t*)ptr) - 1;
    if (b->magic != HEAP_MAGIC || b->free) return;
    if (b->size < sizeof(heap_block_t)) return;

    b->free = 1;

    if (b->next && b->next->free) {
        heap_block_t* n = b->next;
        b->size += n->size;
        b->next = n->next;
        if (b->next) b->next->prev = b;
        else         heap_tail = b;
    }

    if (b->prev && b->prev->free) {
        heap_block_t* p = b->prev;
        p->size += b->size;
        p->next = b->next;
        if (p->next) p->next->prev = p;
        else         heap_tail = p;
    }
}

void* krealloc(void* ptr, size_t size) {
    if (!ptr) return kmalloc(size);
    if (size == 0) {
        kfree(ptr);
        return 0;
    }

    uintptr_t addr = (uintptr_t)ptr;
    if (addr < HEAP_VADDR || addr >= HEAP_VADDR + heap_mapped) return 0;

    heap_block_t* b = ((heap_block_t*)ptr) - 1;
    if (b->magic != HEAP_MAGIC || b->free) return 0;
    if (b->size < sizeof(heap_block_t)) return 0;

    size_t capacity = b->size - sizeof(heap_block_t);
    if (capacity >= size) return ptr;

    void* np = kmalloc(size);
    if (!np) return 0;

    memcpy(np, ptr, capacity);
    kfree(ptr);
    return np;
}

void* kzalloc(size_t size) {
    void* p = kmalloc(size);
    if (p) memset(p, 0, size);
    return p;
}

size_t heap_used_bytes(void) {
    size_t total = 0;
    for (heap_block_t* b = heap_head; b; b = b->next) {
        if (!b->free) total += b->size;
    }
    return total;
}

size_t heap_free_bytes(void) {
    size_t total = 0;
    for (heap_block_t* b = heap_head; b; b = b->next) {
        if (b->free) total += b->size;
    }
    return total;
}

size_t heap_mapped_bytes(void) {
    return heap_mapped;
}

uint32_t heap_block_count(void) {
    uint32_t n = 0;
    for (heap_block_t* b = heap_head; b; b = b->next) n++;
    return n;
}

void heap_print_stats(void) {
    if (!heap_is_ready) {
        kprintf("Heap: not ready\n");
        return;
    }

    size_t used = heap_used_bytes();
    size_t free_bytes = heap_free_bytes();
    uint32_t blocks = heap_block_count();

    kprintf("Heap: base=0x%llx mapped=%u KB, used=%u KB, free=%u KB, blocks=%u\n",
            (unsigned long long)HEAP_VADDR,
            (unsigned int)(heap_mapped >> 10),
            (unsigned int)(used >> 10),
            (unsigned int)(free_bytes >> 10),
            (unsigned int)blocks);
}
