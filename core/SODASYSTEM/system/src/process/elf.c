/* elf.c - ELF64 用户程序加载 */
#include "process.h"
#include "elf.h"
#include "vm.h"
#include "pmm.h"
#include "lib.h"

static int map_user_page(process_t* p, uint64_t va, uint64_t* pa) {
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

int elf_load_image(process_t* p, const uint8_t* data, size_t size) {
    if (!p || !data || size < sizeof(elf64_ehdr_t)) return -1;

    const elf64_ehdr_t* eh = (const elf64_ehdr_t*)data;
    if (eh->e_ident[0] != ELF_MAGIC0 || eh->e_ident[1] != ELF_MAGIC1 ||
        eh->e_ident[2] != ELF_MAGIC2 || eh->e_ident[3] != ELF_MAGIC3) {
        return -1;
    }
    if (eh->e_ident[4] != ELF_CLASS64 || eh->e_ident[5] != ELF_DATA_LSB) {
        return -1;
    }
    if (eh->e_type != ELF_ET_EXEC || eh->e_machine != ELF_EM_X86_64) {
        return -1;
    }
    if (eh->e_phentsize != sizeof(elf64_phdr_t) || eh->e_phnum == 0) {
        return -1;
    }
    if (eh->e_phoff > size ||
        (uint64_t)eh->e_phnum * sizeof(elf64_phdr_t) > size - eh->e_phoff) {
        return -1;
    }

    const elf64_phdr_t* ph = (const elf64_phdr_t*)(data + eh->e_phoff);
    int loaded = 0;

    for (uint16_t i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != ELF_PT_LOAD) continue;
        if (ph[i].p_memsz == 0) continue;
        if (ph[i].p_filesz > ph[i].p_memsz) return -1;
        if (ph[i].p_offset > size || ph[i].p_filesz > size - ph[i].p_offset) {
            return -1;
        }

        uint64_t vaddr = ph[i].p_vaddr;
        uint64_t memsz = ph[i].p_memsz;
        if (vaddr < USER_SPACE_BASE) return -1;
        if (vaddr + memsz < vaddr) return -1;
        if (vaddr + memsz > USER_STACK_TOP - USER_STACK_SIZE) return -1;

        uint64_t start = vaddr & ~0xFFFULL;
        uint64_t end   = (vaddr + memsz + 0xFFF) & ~0xFFFULL;

        for (uint64_t va = start; va < end; va += 4096) {
            uint64_t pa = 0;
            if (map_user_page(p, va, &pa) != 0) return -1;
        }

        for (uint64_t j = 0; j < ph[i].p_filesz; j++) {
            uint64_t kva = vaddr + j;
            uint64_t page_va = kva & ~0xFFFULL;
            uint64_t pa = 0;
            if (vm_walk_in(p->pml4, page_va, &pa, 0) != VM_OK) return -1;
            ((uint8_t*)(uintptr_t)pa)[kva & 0xFFF] = data[ph[i].p_offset + j];
        }

        loaded = 1;
    }

    if (!loaded) return -1;

    for (uint64_t va = USER_STACK_TOP - USER_STACK_SIZE;
         va < USER_STACK_TOP; va += 4096) {
        uint64_t pa = 0;
        if (map_user_page(p, va, &pa) != 0) return -1;
    }

    uint64_t entry_pa = 0;
    if (vm_walk_in(p->pml4, eh->e_entry, &entry_pa, 0) != VM_OK) return -1;

    p->entry = eh->e_entry;
    p->stack_top = USER_STACK_TOP;
    return 0;
}
