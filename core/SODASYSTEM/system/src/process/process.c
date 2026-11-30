/* process.c - 用户进程、地址空间与进程等待 */
#include "process.h"
#include "elf.h"
#include "sef.h"
#include "vm.h"
#include "pmm.h"
#include "heap.h"
#include "sched.h"
#include "gdt.h"
#include "vfs.h"
#include "desktop_kernel.h"
#include "spinlock.h"
#include "lib.h"

static spinlock_t process_lock = SPINLOCK_INIT;
static process_t* process_list;
static int        next_pid;

static void copy_name(char* dst, const char* src) {
    size_t i = 0;
    if (src) {
        for (; src[i] && i < PROCESS_NAME_MAX - 1; i++) dst[i] = src[i];
    }
    dst[i] = 0;
}

void process_init(void) {
    spin_init(&process_lock);
    process_list = 0;
    next_pid = 1;
}

process_t* process_current(void) {
    thread_t* t = thread_current();
    return t ? (process_t*)t->process : 0;
}

process_t* process_find(int pid) {
    uint64_t flags = spin_lock_irqsave(&process_lock);
    process_t* p = process_list;
    while (p && p->pid != pid) p = p->next;
    spin_unlock_irqrestore(&process_lock, flags);
    return p;
}

static process_t* process_alloc(const char* name, int parent_pid) {
    process_t* p = kzalloc(sizeof(process_t));
    if (!p) return 0;

    uint64_t pml4_phys = pmm_alloc_frame();
    if (!pml4_phys) {
        kfree(p);
        return 0;
    }

    p->pml4_phys = pml4_phys;
    p->pml4 = (uint64_t*)(uintptr_t)pml4_phys;
    memcpy(p->pml4, (void*)(uintptr_t)vm_kernel_pml4(), 4096);
    p->pml4[USER_PML4_INDEX] = 0;
    p->parent_pid = parent_pid;
    p->state = PROC_RUNNING;
    copy_name(p->name, name);

    uint64_t flags = spin_lock_irqsave(&process_lock);
    p->pid = next_pid++;
    p->next = process_list;
    process_list = p;
    spin_unlock_irqrestore(&process_lock, flags);

    return p;
}

void process_free(process_t* p) {
    if (!p || p == process_current()) return;

    uint64_t flags = spin_lock_irqsave(&process_lock);
    process_t** pp = &process_list;
    while (*pp) {
        if (*pp == p) {
            *pp = p->next;
            p->next = 0;
            break;
        }
        pp = &(*pp)->next;
    }
    spin_unlock_irqrestore(&process_lock, flags);

    for (int i = 0; i < PROCESS_MAX_FDS; i++) {
        if (p->fds[i]) {
            vfs_file_unref(p->fds[i]);
            p->fds[i] = 0;
        }
    }

    desktop_cleanup_process(p);

    vm_destroy_user_space(p->pml4, USER_SPACE_BASE,
                          USER_SPACE_TOP - USER_SPACE_BASE);
    pmm_free_frame(p->pml4_phys);
    kfree(p);
}

static void process_make_regs(process_t* p, regs_t* regs) {
    memset(regs, 0, sizeof(regs_t));
    regs->rip = p->entry;
    regs->rsp = p->stack_top - 16;
    regs->rflags = 0x202;
    regs->cs = GDT_USER_CS_RPL3;
    regs->ss = GDT_USER_DS_RPL3;
}

static int process_load_image(process_t* p, const uint8_t* data, size_t size) {
    if (sef_probe(data, size)) return sef_load_image(p, data, size);
    return elf_load_image(p, data, size);
}

static int process_start_elf(const char* name, const uint8_t* data, size_t size,
                             int parent_pid) {
    process_t* p = process_alloc(name, parent_pid);
    if (!p) return -1;

    if (process_load_image(p, data, size) != 0) {
        process_free(p);
        return -1;
    }

    regs_t regs;
    process_make_regs(p, &regs);

    thread_t* t = thread_create_user(p->name, p, p->pml4_phys, &regs);
    if (!t) {
        process_free(p);
        return -1;
    }

    p->thread_id = t->id;
    return p->pid;
}

int process_create_from_image(const char* image, const char* name) {
    const uint8_t* data = 0;
    size_t size = 0;
    if (user_image_lookup(image, &data, &size) != 0) return -1;
    return process_start_elf(name, data, size, 0);
}

int process_create_from_image_parent(const char* image, const char* name,
                                     int parent_pid) {
    const uint8_t* data = 0;
    size_t size = 0;
    if (user_image_lookup(image, &data, &size) != 0) return -1;
    return process_start_elf(name, data, size, parent_pid);
}

static int read_elf_file(const char* path, const uint8_t** data, size_t* size,
                         int* owned) {
    *data = 0;
    *size = 0;
    *owned = 0;

    vfs_file_t* f = vfs_open_path(path, VFS_O_RDONLY);
    if (!f) return -1;

    size_t sz = f->node->size;
    if (sz == 0 || sz > 16 * 1024 * 1024) {
        vfs_file_unref(f);
        return -1;
    }

    uint8_t* buf = kmalloc(sz);
    if (!buf) {
        vfs_file_unref(f);
        return -1;
    }

    size_t done = 0;
    while (done < sz) {
        long n = vfs_read_file(f, buf + done, (uint32_t)(sz - done));
        if (n <= 0) break;
        done += (size_t)n;
    }
    vfs_file_unref(f);

    if (done != sz) {
        kfree(buf);
        return -1;
    }

    *data = buf;
    *size = sz;
    *owned = 1;
    return 0;
}

int process_create_from_file(const char* path, const char* name) {
    return process_create_from_file_parent(path, name, 0);
}

int process_create_from_file_parent(const char* path, const char* name,
                                    int parent_pid) {
    const uint8_t* data = 0;
    size_t size = 0;
    int owned = 0;
    if (read_elf_file(path, &data, &size, &owned) != 0) return -1;

    int pid = process_start_elf(name, data, size, parent_pid);
    if (owned) kfree((void*)data);
    return pid;
}

int process_fork(process_t* parent, const regs_t* regs) {
    if (!parent || !regs) return -1;

    process_t* child = process_alloc(parent->name, parent->pid);
    if (!child) return -1;

    if (vm_clone_user_space(parent->pml4, child->pml4,
                            USER_SPACE_BASE,
                            USER_SPACE_TOP - USER_SPACE_BASE) != VM_OK) {
        process_free(child);
        return -1;
    }

    child->entry = parent->entry;
    child->stack_top = parent->stack_top;

    for (int i = 0; i < PROCESS_MAX_FDS; i++) {
        child->fds[i] = parent->fds[i];
        if (child->fds[i]) vfs_file_ref(child->fds[i]);
    }

    regs_t child_regs = *regs;
    child_regs.rax = 0;
    child_regs.cs = GDT_USER_CS_RPL3;
    child_regs.ss = GDT_USER_DS_RPL3;

    thread_t* t = thread_create_user(child->name, child, child->pml4_phys,
                                     &child_regs);
    if (!t) {
        process_free(child);
        return -1;
    }

    child->thread_id = t->id;
    return child->pid;
}

int process_exec(process_t* p, const char* image,
                 uint64_t* entry, uint64_t* stack) {
    if (!p || !image || !entry || !stack) return -1;

    const uint8_t* data = 0;
    size_t size = 0;
    int owned = 0;

    if (user_image_lookup(image, &data, &size) != 0) {
        if (read_elf_file(image, &data, &size, &owned) != 0) return -1;
    }

    desktop_cleanup_process(p);
    vm_destroy_user_space(p->pml4, USER_SPACE_BASE,
                          USER_SPACE_TOP - USER_SPACE_BASE);

    int r = process_load_image(p, data, size);
    if (owned) kfree((void*)data);
    if (r != 0) return -2;

    *entry = p->entry;
    *stack = p->stack_top - 16;
    return 0;
}

int process_wait(process_t* parent, int* status) {
    if (!parent) return -1;

    uint64_t flags = spin_lock_irqsave(&process_lock);
    process_t* child = process_list;
    while (child && child->parent_pid != parent->pid) child = child->next;
    if (!child) {
        spin_unlock_irqrestore(&process_lock, flags);
        return -1;
    }
    uint64_t tid = child->thread_id;
    int pid = child->pid;
    spin_unlock_irqrestore(&process_lock, flags);

    int code = 0;
    if (thread_join(tid, &code) != 0) return -1;

    process_free(child);

    if (status) *status = code;
    return pid;
}

void process_exit_current(int code) {
    process_t* p = process_current();
    if (p) {
        p->state = PROC_ZOMBIE;
        p->exit_code = code;
    }
    thread_exit(code);
}

int copy_from_user(process_t* p, uint64_t uaddr, void* kbuf, size_t len) {
    if (!p || !kbuf) return -1;

    uint8_t* dst = (uint8_t*)kbuf;
    while (len > 0) {
        if (uaddr < USER_SPACE_BASE || uaddr >= USER_SPACE_LIMIT) return -1;

        uint64_t page = uaddr & ~0xFFFULL;
        uint64_t pa = 0;
        uint64_t flags = 0;
        if (vm_walk_in(p->pml4, page, &pa, &flags) != VM_OK) return -1;
        if (!(flags & VM_USER)) return -1;

        size_t off = (size_t)(uaddr & 0xFFF);
        size_t n = 4096 - off;
        if (n > len) n = len;

        memcpy(dst, (void*)(uintptr_t)(pa + off), n);
        dst += n;
        uaddr += n;
        len -= n;
    }

    return 0;
}

int copy_to_user(process_t* p, uint64_t uaddr, const void* kbuf, size_t len) {
    if (!p || !kbuf) return -1;

    const uint8_t* src = (const uint8_t*)kbuf;
    while (len > 0) {
        if (uaddr < USER_SPACE_BASE || uaddr >= USER_SPACE_LIMIT) return -1;

        uint64_t page = uaddr & ~0xFFFULL;
        uint64_t pa = 0;
        uint64_t flags = 0;
        if (vm_walk_in(p->pml4, page, &pa, &flags) != VM_OK) return -1;
        if (!(flags & VM_USER)) return -1;

        size_t off = (size_t)(uaddr & 0xFFF);
        size_t n = 4096 - off;
        if (n > len) n = len;

        memcpy((void*)(uintptr_t)(pa + off), src, n);
        src += n;
        uaddr += n;
        len -= n;
    }

    return 0;
}
