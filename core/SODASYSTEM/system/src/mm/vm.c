/* vm.c - 四级页表、虚拟地址映射与页错误处理 */
#include "vm.h"
#include "pmm.h"
#include "lib.h"
#include "kernel.h"
#include "process.h"
#include "smp.h"

#define PML4_IDX(v) (((v) >> 39) & 0x1FF)
#define PDPT_IDX(v) (((v) >> 30) & 0x1FF)
#define PD_IDX(v)   (((v) >> 21) & 0x1FF)
#define PT_IDX(v)   (((v) >> 12) & 0x1FF)

static uint64_t* kernel_pml4;
static int       vm_ready_state;
static uint32_t  mapped_pages;
static uint32_t  page_tables;

static uint64_t read_cr3(void) {
    uint64_t v;
    __asm__ __volatile__("mov %%cr3, %0" : "=r"(v));
    return v;
}

static void write_cr3(uint64_t v) {
    __asm__ __volatile__("mov %0, %%cr3" : : "r"(v) : "memory");
}

static void flush_tlb(void) {
    write_cr3(read_cr3());
}

static void invlpg(uint64_t vaddr) {
    __asm__ __volatile__("invlpg (%0)" : : "r"(vaddr) : "memory");
}

static int table_empty(uint64_t* table) {
    for (int i = 0; i < 512; i++) {
        if (table[i]) return 0;
    }
    return 1;
}

static uint64_t* vm_alloc_table(uint64_t* entry, uint64_t flags) {
    uint64_t frame = pmm_alloc_frame();
    if (!frame) return 0;

    memset((void*)(uintptr_t)frame, 0, 4096);
    *entry = frame | VM_PRESENT | VM_WRITE | (flags & VM_USER);
    page_tables++;
    return (uint64_t*)(uintptr_t)frame;
}

static int vm_split_2mb(uint64_t* pde) {
    if (!(*pde & VM_PS)) return VM_OK;

    uint64_t base = *pde & VM_PS_ADDR_MASK;
    uint64_t flags = *pde & VM_FLAG_MASK;
    flags &= ~VM_PS;

    uint64_t frame = pmm_alloc_frame();
    if (!frame) return VM_ERR_NO_MEMORY;

    uint64_t* pt = (uint64_t*)(uintptr_t)frame;
    memset(pt, 0, 4096);
    for (uint32_t i = 0; i < 512; i++) {
        pt[i] = (base + (uint64_t)i * 4096) | flags;
    }

    *pde = frame | flags;
    page_tables++;
    flush_tlb();
    return VM_OK;
}

int vm_ready(void) {
    return vm_ready_state;
}

void vm_init(void) {
    uint64_t cr3 = read_cr3();
    kernel_pml4 = (uint64_t*)(uintptr_t)(cr3 & VM_ADDR_MASK);
    mapped_pages = 0;
    page_tables = 0;
    vm_ready_state = 1;
}

int vm_map_in(uint64_t* pml4, uint64_t vaddr, uint64_t paddr, uint64_t size, uint64_t flags) {
    if (!vm_ready_state) return VM_ERR_NOT_READY;
    if (size == 0 || (vaddr & 0xFFF) || (paddr & 0xFFF)) return VM_ERR_INVALID;

    uint64_t pages = (size + 4095) / 4096;
    uint64_t leaf_flags = (flags & (VM_FLAG_MASK | VM_NX)) & ~VM_PS;

    for (uint64_t i = 0; i < pages; i++) {
        uint64_t va = vaddr + i * 4096;
        uint64_t pa = paddr + i * 4096;

        uint64_t* pml4e = &pml4[PML4_IDX(va)];
        if (!(*pml4e & VM_PRESENT)) {
            if (!vm_alloc_table(pml4e, flags)) return VM_ERR_NO_MEMORY;
        }

        uint64_t* pdpt = (uint64_t*)(uintptr_t)(*pml4e & VM_ADDR_MASK);
        uint64_t* pdpte = &pdpt[PDPT_IDX(va)];
        if (!(*pdpte & VM_PRESENT)) {
            if (!vm_alloc_table(pdpte, flags)) return VM_ERR_NO_MEMORY;
        }
        if (*pdpte & VM_PS) return VM_ERR_BIGPAGE;

        uint64_t* pd = (uint64_t*)(uintptr_t)(*pdpte & VM_ADDR_MASK);
        uint64_t* pde = &pd[PD_IDX(va)];
        if (*pde & VM_PS) {
            int r = vm_split_2mb(pde);
            if (r != VM_OK) return r;
        }
        if (!(*pde & VM_PRESENT)) {
            if (!vm_alloc_table(pde, flags)) return VM_ERR_NO_MEMORY;
        }

        uint64_t* pt = (uint64_t*)(uintptr_t)(*pde & VM_ADDR_MASK);
        uint64_t* pte = &pt[PT_IDX(va)];
        if (*pte & VM_PRESENT) return VM_ERR_ALREADY_MAPPED;

        *pte = (pa & VM_ADDR_MASK) | leaf_flags | VM_PRESENT;
        invlpg(va);
        mapped_pages++;
    }

    return VM_OK;
}

int vm_map(uint64_t vaddr, uint64_t paddr, uint64_t size, uint64_t flags) {
    return vm_map_in(kernel_pml4, vaddr, paddr, size, flags);
}

static void vm_cleanup_tables_in(uint64_t* pml4, uint64_t vaddr) {
    uint64_t* pml4e = &pml4[PML4_IDX(vaddr)];
    if (!(*pml4e & VM_PRESENT)) return;

    uint64_t* pdpt = (uint64_t*)(uintptr_t)(*pml4e & VM_ADDR_MASK);
    uint64_t* pdpte = &pdpt[PDPT_IDX(vaddr)];
    if (!(*pdpte & VM_PRESENT)) return;

    uint64_t* pd = (uint64_t*)(uintptr_t)(*pdpte & VM_ADDR_MASK);
    uint64_t* pde = &pd[PD_IDX(vaddr)];
    if (!(*pde & VM_PRESENT) || (*pde & VM_PS)) return;

    uint64_t* pt = (uint64_t*)(uintptr_t)(*pde & VM_ADDR_MASK);
    if (!table_empty(pt)) return;

    uint64_t pt_phys = *pde & VM_ADDR_MASK;
    if (!pmm_frame_is_allocated(pt_phys)) return;
    pmm_free_frame(pt_phys);
    *pde = 0;
    page_tables--;

    if (!table_empty(pd)) return;

    uint64_t pd_phys = *pdpte & VM_ADDR_MASK;
    if (!pmm_frame_is_allocated(pd_phys)) return;
    pmm_free_frame(pd_phys);
    *pdpte = 0;
    page_tables--;

    if (!table_empty(pdpt)) return;

    uint64_t pdpt_phys = *pml4e & VM_ADDR_MASK;
    if (!pmm_frame_is_allocated(pdpt_phys)) return;
    pmm_free_frame(pdpt_phys);
    *pml4e = 0;
    page_tables--;
}

static int vm_unmap_in(uint64_t* pml4, uint64_t vaddr, uint64_t size) {
    if (!vm_ready_state) return VM_ERR_NOT_READY;
    if (size == 0 || (vaddr & 0xFFF)) return VM_ERR_INVALID;

    uint64_t pages = (size + 4095) / 4096;

    for (uint64_t i = 0; i < pages; i++) {
        uint64_t va = vaddr + i * 4096;

        uint64_t* pml4e = &pml4[PML4_IDX(va)];
        if (!(*pml4e & VM_PRESENT)) continue;

        uint64_t* pdpt = (uint64_t*)(uintptr_t)(*pml4e & VM_ADDR_MASK);
        uint64_t* pdpte = &pdpt[PDPT_IDX(va)];
        if (!(*pdpte & VM_PRESENT)) continue;
        if (*pdpte & VM_PS) return VM_ERR_BIGPAGE;

        uint64_t* pd = (uint64_t*)(uintptr_t)(*pdpte & VM_ADDR_MASK);
        uint64_t* pde = &pd[PD_IDX(va)];
        if (!(*pde & VM_PRESENT)) continue;
        if (*pde & VM_PS) return VM_ERR_BIGPAGE;

        uint64_t* pt = (uint64_t*)(uintptr_t)(*pde & VM_ADDR_MASK);
        uint64_t* pte = &pt[PT_IDX(va)];
        if (*pte & VM_PRESENT) {
            *pte = 0;
            mapped_pages--;
            invlpg(va);
        }

        vm_cleanup_tables_in(pml4, va);
    }

    flush_tlb();
    smp_tlb_shootdown();
    return VM_OK;
}

int vm_unmap(uint64_t vaddr, uint64_t size) {
    return vm_unmap_in(kernel_pml4, vaddr, size);
}

int vm_unmap_user(uint64_t* pml4, uint64_t vaddr, uint64_t size) {
    return vm_unmap_in(pml4, vaddr, size);
}

int vm_protect(uint64_t vaddr, uint64_t size, uint64_t flags) {
    if (!vm_ready_state) return VM_ERR_NOT_READY;
    if (size == 0 || (vaddr & 0xFFF)) return VM_ERR_INVALID;

    uint64_t pages = (size + 4095) / 4096;
    uint64_t prot = flags & VM_PROT_MASK;

    for (uint64_t i = 0; i < pages; i++) {
        uint64_t va = vaddr + i * 4096;

        uint64_t* pml4e = &kernel_pml4[PML4_IDX(va)];
        if (!(*pml4e & VM_PRESENT)) return VM_ERR_NOT_MAPPED;

        uint64_t* pdpt = (uint64_t*)(uintptr_t)(*pml4e & VM_ADDR_MASK);
        uint64_t* pdpte = &pdpt[PDPT_IDX(va)];
        if (!(*pdpte & VM_PRESENT)) return VM_ERR_NOT_MAPPED;

        uint64_t* pd = (uint64_t*)(uintptr_t)(*pdpte & VM_ADDR_MASK);
        uint64_t* pde = &pd[PD_IDX(va)];
        if (!(*pde & VM_PRESENT)) return VM_ERR_NOT_MAPPED;

        if (*pde & VM_PS) {
            *pde = (*pde & ~VM_PROT_MASK) | prot;
        } else {
            uint64_t* pt = (uint64_t*)(uintptr_t)(*pde & VM_ADDR_MASK);
            uint64_t* pte = &pt[PT_IDX(va)];
            if (!(*pte & VM_PRESENT)) return VM_ERR_NOT_MAPPED;
            *pte = (*pte & ~VM_PROT_MASK) | prot;
        }

        invlpg(va);
    }

    smp_tlb_shootdown();
    return VM_OK;
}

int vm_walk_in(uint64_t* pml4, uint64_t vaddr, uint64_t* paddr, uint64_t* flags) {
    if (!vm_ready_state) return VM_ERR_NOT_READY;

    uint64_t* pml4e = &pml4[PML4_IDX(vaddr)];
    if (!(*pml4e & VM_PRESENT)) return VM_ERR_NOT_MAPPED;

    uint64_t* pdpt = (uint64_t*)(uintptr_t)(*pml4e & VM_ADDR_MASK);
    uint64_t* pdpte = &pdpt[PDPT_IDX(vaddr)];
    if (!(*pdpte & VM_PRESENT)) return VM_ERR_NOT_MAPPED;

    if (*pdpte & VM_PS) {
        if (paddr) *paddr = (*pdpte & VM_1G_ADDR_MASK) + (vaddr & 0x3FFFFFFF);
        if (flags) *flags = *pdpte & (VM_FLAG_MASK | VM_NX);
        return VM_OK;
    }

    uint64_t* pd = (uint64_t*)(uintptr_t)(*pdpte & VM_ADDR_MASK);
    uint64_t* pde = &pd[PD_IDX(vaddr)];
    if (!(*pde & VM_PRESENT)) return VM_ERR_NOT_MAPPED;

    if (*pde & VM_PS) {
        if (paddr) *paddr = (*pde & VM_PS_ADDR_MASK) + (vaddr & 0x1FFFFF);
        if (flags) *flags = *pde & (VM_FLAG_MASK | VM_NX);
        return VM_OK;
    }

    uint64_t* pt = (uint64_t*)(uintptr_t)(*pde & VM_ADDR_MASK);
    uint64_t* pte = &pt[PT_IDX(vaddr)];
    if (!(*pte & VM_PRESENT)) return VM_ERR_NOT_MAPPED;

    if (paddr) *paddr = (*pte & VM_ADDR_MASK) + (vaddr & 0xFFF);
    if (flags) *flags = *pte & (VM_FLAG_MASK | VM_NX);
    return VM_OK;
}

int vm_walk(uint64_t vaddr, uint64_t* paddr, uint64_t* flags) {
    return vm_walk_in(kernel_pml4, vaddr, paddr, flags);
}


void vm_destroy_user_space(uint64_t* pml4, uint64_t base, uint64_t size) {
    if (!vm_ready_state || !pml4 || size == 0) return;

    uint64_t first = PML4_IDX(base);
    uint64_t last  = PML4_IDX(base + size - 1);

    for (uint64_t pi = first; pi <= last; pi++) {
        uint64_t* pml4e = &pml4[pi];
        if (!(*pml4e & VM_PRESENT)) continue;

        uint64_t* pdpt = (uint64_t*)(uintptr_t)(*pml4e & VM_ADDR_MASK);
        for (int i = 0; i < 512; i++) {
            if (!(pdpt[i] & VM_PRESENT)) continue;
            if (pdpt[i] & VM_PS) { pdpt[i] = 0; continue; }

            uint64_t* pd = (uint64_t*)(uintptr_t)(pdpt[i] & VM_ADDR_MASK);
            for (int j = 0; j < 512; j++) {
                if (!(pd[j] & VM_PRESENT)) continue;
                if (pd[j] & VM_PS) { pd[j] = 0; continue; }

                uint64_t* pt = (uint64_t*)(uintptr_t)(pd[j] & VM_ADDR_MASK);
                for (int k = 0; k < 512; k++) {
                    if (!(pt[k] & VM_PRESENT)) continue;
                    uint64_t pa = pt[k] & VM_ADDR_MASK;
                    if (pmm_frame_is_allocated(pa)) pmm_free_frame(pa);
                    if (mapped_pages > 0) mapped_pages--;
                }

                uint64_t pt_phys = pd[j] & VM_ADDR_MASK;
                if (pmm_frame_is_allocated(pt_phys)) pmm_free_frame(pt_phys);
                if (page_tables > 0) page_tables--;
                pd[j] = 0;
            }

            uint64_t pd_phys = pdpt[i] & VM_ADDR_MASK;
            if (pmm_frame_is_allocated(pd_phys)) pmm_free_frame(pd_phys);
            if (page_tables > 0) page_tables--;
            pdpt[i] = 0;
        }

        uint64_t pdpt_phys = *pml4e & VM_ADDR_MASK;
        if (pmm_frame_is_allocated(pdpt_phys)) pmm_free_frame(pdpt_phys);
        if (page_tables > 0) page_tables--;
        *pml4e = 0;
    }

    flush_tlb();
    smp_tlb_shootdown();
}

int vm_clone_user_space(uint64_t* src_pml4, uint64_t* dst_pml4,
                        uint64_t base, uint64_t size) {
    if (!vm_ready_state || !src_pml4 || !dst_pml4 || size == 0) {
        return VM_ERR_INVALID;
    }

    uint64_t first = PML4_IDX(base);
    uint64_t last  = PML4_IDX(base + size - 1);

    for (uint64_t pi = first; pi <= last; pi++) {
        uint64_t* pml4e = &src_pml4[pi];
        if (!(*pml4e & VM_PRESENT)) continue;

        uint64_t* pdpt = (uint64_t*)(uintptr_t)(*pml4e & VM_ADDR_MASK);
        for (int i = 0; i < 512; i++) {
            if (!(pdpt[i] & VM_PRESENT)) continue;
            if (pdpt[i] & VM_PS) return VM_ERR_BIGPAGE;

            uint64_t* pd = (uint64_t*)(uintptr_t)(pdpt[i] & VM_ADDR_MASK);
            for (int j = 0; j < 512; j++) {
                if (!(pd[j] & VM_PRESENT)) continue;
                if (pd[j] & VM_PS) return VM_ERR_BIGPAGE;

                uint64_t* pt = (uint64_t*)(uintptr_t)(pd[j] & VM_ADDR_MASK);
                for (int k = 0; k < 512; k++) {
                    if (!(pt[k] & VM_PRESENT)) continue;

                    uint64_t va = (pi << 39) | ((uint64_t)i << 30) |
                                  ((uint64_t)j << 21) | ((uint64_t)k << 12);
                    uint64_t old_pa = pt[k] & VM_ADDR_MASK;
                    uint64_t new_pa = pmm_alloc_frame();
                    if (!new_pa) return VM_ERR_NO_MEMORY;

                    memcpy((void*)(uintptr_t)new_pa,
                           (void*)(uintptr_t)old_pa, 4096);

                    uint64_t flags = pt[k] & (VM_FLAG_MASK | VM_NX);
                    if (vm_map_in(dst_pml4, va, new_pa, 4096,
                                  flags | VM_PRESENT) != VM_OK) {
                        pmm_free_frame(new_pa);
                        return VM_ERR_NO_MEMORY;
                    }
                }
            }
        }
    }

    return VM_OK;
}

int vm_is_mapped(uint64_t vaddr) {
    return vm_walk(vaddr, 0, 0) == VM_OK;
}

/* 将恒等映射中的一段物理地址标记为非缓存，用于 MMIO 区域 */
int vm_set_uncached(uint64_t paddr, uint64_t size) {
    if (!vm_ready_state) return VM_ERR_NOT_READY;
    if (size == 0) return VM_ERR_INVALID;

    uint64_t start = paddr & ~0xFFFULL;
    uint64_t end   = (paddr + size + 0xFFF) & ~0xFFFULL;

    for (uint64_t va = start; va < end; va += 0x1000) {
        uint64_t* pml4e = &kernel_pml4[PML4_IDX(va)];
        if (!(*pml4e & VM_PRESENT)) return VM_ERR_NOT_MAPPED;

        uint64_t* pdpt = (uint64_t*)(uintptr_t)(*pml4e & VM_ADDR_MASK);
        uint64_t* pdpte = &pdpt[PDPT_IDX(va)];
        if (!(*pdpte & VM_PRESENT)) return VM_ERR_NOT_MAPPED;

        if (*pdpte & VM_PS) {
            *pdpte |= VM_PCD;
            continue;
        }

        uint64_t* pd = (uint64_t*)(uintptr_t)(*pdpte & VM_ADDR_MASK);
        uint64_t* pde = &pd[PD_IDX(va)];
        if (!(*pde & VM_PRESENT)) return VM_ERR_NOT_MAPPED;

        if (*pde & VM_PS) {
            *pde |= VM_PCD;
            continue;
        }

        uint64_t* pt = (uint64_t*)(uintptr_t)(*pde & VM_ADDR_MASK);
        uint64_t* pte = &pt[PT_IDX(va)];
        if (!(*pte & VM_PRESENT)) return VM_ERR_NOT_MAPPED;
        *pte |= VM_PCD;
    }

    flush_tlb();
    return VM_OK;
}

uint32_t vm_mapped_pages(void) { return mapped_pages; }
uint32_t vm_page_tables(void)  { return page_tables; }
uint64_t vm_kernel_pml4(void)  { return (uint64_t)(uintptr_t)kernel_pml4; }

void vm_print_info(void) {
    if (!vm_ready_state) {
        kprintf("VM: not ready\n");
        return;
    }
    kprintf("VM: cr3=0x%llx pml4=0x%llx\n",
            (unsigned long long)read_cr3(),
            (unsigned long long)(uintptr_t)kernel_pml4);
    kprintf("VM: mapped pages=%u, page tables=%u\n",
            (unsigned int)mapped_pages, (unsigned int)page_tables);
}

void vm_page_fault(regs_t* r) {
    __asm__ __volatile__("cli");

    uint64_t cr2 = 0;
    __asm__ __volatile__("mov %%cr2, %0" : "=r"(cr2));

    uint64_t pa = 0;
    uint64_t fl = 0;
    process_t* p = process_current();
    int mapped = p ? (vm_walk_in(p->pml4, cr2, &pa, &fl) == VM_OK)
                   : (vm_walk(cr2, &pa, &fl) == VM_OK);

    if ((r->cs & 3) == 3) {
        kprintf("\nUser process fault: pid=%d vaddr=0x%llx err=0x%llx rip=0x%llx\n",
                p ? p->pid : -1,
                (unsigned long long)cr2,
                (unsigned long long)r->err_code,
                (unsigned long long)r->rip);
        process_exit_current(-1);
    }

    kprintf("\n*** PAGE FAULT ***\n");
    kprintf("  vaddr=0x%llx mapped=%d\n",
            (unsigned long long)cr2, mapped);
    kprintf("  err=0x%llx P=%u W=%u U=%u RSVD=%u ID=%u\n",
            (unsigned long long)r->err_code,
            (unsigned int)(r->err_code & 1),
            (unsigned int)((r->err_code >> 1) & 1),
            (unsigned int)((r->err_code >> 2) & 1),
            (unsigned int)((r->err_code >> 3) & 1),
            (unsigned int)((r->err_code >> 4) & 1));
    kprintf("  rip=0x%llx cs=0x%llx rflags=0x%llx\n",
            (unsigned long long)r->rip,
            (unsigned long long)r->cs,
            (unsigned long long)r->rflags);
    if (mapped) {
        kprintf("  paddr=0x%llx flags=0x%llx\n",
                (unsigned long long)pa, (unsigned long long)fl);
    }
    kprintf("System halted. Reset the machine.\n");

    for (;;) {
        __asm__ __volatile__("cli; hlt");
    }
}
