/* sef.c - SODA Executable Format 扁平镜像加载器 */
#include "sef.h"
#include "process.h"
#include "vm.h"
#include "pmm.h"
#include "lib.h"

static int sef_map_page(process_t* p, uint64_t va, uint64_t* pa) {
    uint64_t flags = 0;
    if (vm_walk_in(p->pml4, va, pa, &flags) == VM_OK) return 0;
    uint64_t frame = pmm_alloc_frame();
    if (!frame) return -1;
    memset((void*)(uintptr_t)frame, 0, 4096);
    if (vm_map_in(p->pml4, va, frame, 4096,
                  VM_PRESENT | VM_WRITE | VM_USER) != VM_OK) {
        pmm_free_frame(frame);
        return -1;
    }
    *pa = frame;
    return 0;
}

int sef_probe(const uint8_t* data, size_t size) {
    if (!data || size < SEF_HEADER_SIZE) return 0;
    return memcmp(data, SEF_MAGIC, SEF_MAGIC_SIZE) == 0;
}

int sef_load_image(process_t* p, const uint8_t* data, size_t size) {
    if (!p || !data || size < SEF_HEADER_SIZE) return -1;
    const sef_header_t* h = (const sef_header_t*)data;
    if (memcmp(h->magic, SEF_MAGIC, SEF_MAGIC_SIZE) != 0) return -1;
    if (h->version != SEF_VERSION) return -1;
    if (h->header_size < SEF_HEADER_SIZE) return -1;
    if (h->flags != SEF_FLAG_FLAT) return -1;
    if (h->image_offset < h->header_size ||
        h->image_offset > size ||
        h->image_size > size - h->image_offset) return -1;
    if (h->mem_size < h->image_size) return -1;

    uint64_t load = h->load_addr;
    uint64_t end = load + h->mem_size;
    if (end < load) return -1;
    if ((load & 0xFFF) != 0) return -1;
    if (load < USER_SPACE_BASE) return -1;
    if (end > USER_STACK_TOP - USER_STACK_SIZE) return -1;
    if (h->entry < load || h->entry >= end) return -1;

    for (uint64_t va = load; va < end; va += 4096) {
        uint64_t pa = 0;
        if (sef_map_page(p, va, &pa) != 0) return -1;
    }

    for (uint64_t i = 0; i < h->image_size; i++) {
        uint64_t va = load + i;
        uint64_t pa = 0;
        if (vm_walk_in(p->pml4, va & ~0xFFFULL, &pa, 0) != VM_OK) return -1;
        ((uint8_t*)(uintptr_t)pa)[va & 0xFFF] = data[h->image_offset + i];
    }

    for (uint64_t va = USER_STACK_TOP - USER_STACK_SIZE;
         va < USER_STACK_TOP; va += 4096) {
        uint64_t pa = 0;
        if (sef_map_page(p, va, &pa) != 0) return -1;
    }

    p->entry = h->entry;
    p->stack_top = USER_STACK_TOP;
    return 0;
}
