/* vm.h - 虚拟内存与四级页表管理 */
#ifndef SODA_VM_H
#define SODA_VM_H

#include "types.h"
#include "idt.h"

/* 页表项标志 */
#define VM_PRESENT   (1ULL << 0)
#define VM_WRITE     (1ULL << 1)
#define VM_USER      (1ULL << 2)
#define VM_PWT       (1ULL << 3)
#define VM_PCD       (1ULL << 4)
#define VM_ACCESSED  (1ULL << 5)
#define VM_DIRTY     (1ULL << 6)
#define VM_PS        (1ULL << 7)
#define VM_GLOBAL    (1ULL << 8)
#define VM_NX        (1ULL << 63)

#define VM_FLAG_MASK     0x0000000000000FFFULL
#define VM_ADDR_MASK     0x000FFFFFFFFFF000ULL
#define VM_PS_ADDR_MASK  0x000FFFFFFFE00000ULL
#define VM_1G_ADDR_MASK  0x000FFFFFC0000000ULL
#define VM_PROT_MASK     (VM_WRITE | VM_USER | VM_NX | VM_PWT | VM_PCD)

#define VM_TEST_VADDR    0x0000000100000000ULL
#define VM_FAULT_VADDR   0x0000000200000000ULL

#define VM_OK                  0
#define VM_ERR_INVALID        -1
#define VM_ERR_NOT_READY      -2
#define VM_ERR_NO_MEMORY      -3
#define VM_ERR_NOT_MAPPED     -4
#define VM_ERR_ALREADY_MAPPED -5
#define VM_ERR_BIGPAGE        -6

void vm_init(void);
int  vm_ready(void);

int vm_map(uint64_t vaddr, uint64_t paddr, uint64_t size, uint64_t flags);
int vm_map_in(uint64_t* pml4, uint64_t vaddr, uint64_t paddr,
              uint64_t size, uint64_t flags);
int vm_unmap(uint64_t vaddr, uint64_t size);
int vm_unmap_user(uint64_t* pml4, uint64_t vaddr, uint64_t size);
int vm_protect(uint64_t vaddr, uint64_t size, uint64_t flags);
int vm_walk(uint64_t vaddr, uint64_t* paddr, uint64_t* flags);
int vm_walk_in(uint64_t* pml4, uint64_t vaddr, uint64_t* paddr, uint64_t* flags);
int vm_is_mapped(uint64_t vaddr);
int vm_set_uncached(uint64_t paddr, uint64_t size);

void vm_destroy_user_space(uint64_t* pml4, uint64_t base, uint64_t size);
int  vm_clone_user_space(uint64_t* src_pml4, uint64_t* dst_pml4,
                         uint64_t base, uint64_t size);

uint32_t vm_mapped_pages(void);
uint32_t vm_page_tables(void);
uint64_t vm_kernel_pml4(void);
void     vm_print_info(void);

void vm_page_fault(regs_t* r) __attribute__((noreturn));

#endif
