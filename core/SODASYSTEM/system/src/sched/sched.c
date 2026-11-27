/* sched.c - SMP 内核线程、每 CPU 调度与就绪队列 */
#include "sched.h"
#include "gdt.h"
#include "spinlock.h"
#include "heap.h"
#include "vm.h"
#include "pmm.h"
#include "clock.h"
#include "lib.h"
#include "panic.h"
#include "smp.h"

#define THREAD_MAGIC      0x54485244u   /* "THRD" */
#define STACK_VADDR_BASE  0xFFFFA00000000000ULL
#define BOOT_STACK_BASE   0x94000ULL
#define BOOT_STACK_TOP    0x9F000ULL

static spinlock_t sched_lock = SPINLOCK_INIT;
static thread_t* ready_head[SCHED_MAX_PRIORITY + 1];
static thread_t* ready_tail[SCHED_MAX_PRIORITY + 1];
static thread_t* all_threads;
static uint64_t  next_tid;
static uint64_t  next_stack;
static uint64_t  switch_count;
static int       sched_is_ready;
static int       next_cpu_hint;

extern uint64_t syscall_kernel_rsp;

static void thread_trampoline(void);
static void sched_idle_loop(void) __attribute__((noreturn));

static int thread_eligible(thread_t* t, int cpu) {
    return t->pinned_cpu < 0 || t->pinned_cpu == cpu;
}

/* ---------- 全局就绪队列 ---------- */
static void ready_push(thread_t* t) {
    int p = t->priority;
    if (p < 0) p = 0;
    if (p > SCHED_MAX_PRIORITY) p = SCHED_MAX_PRIORITY;

    t->ready_next = 0;
    if (ready_tail[p]) ready_tail[p]->ready_next = t;
    else               ready_head[p] = t;
    ready_tail[p] = t;
}

static thread_t* ready_pick(int p, int cpu) {
    thread_t* prev = 0;
    thread_t* t = ready_head[p];

    while (t) {
        if (thread_eligible(t, cpu)) {
            if (prev) prev->ready_next = t->ready_next;
            else      ready_head[p] = t->ready_next;

            if (ready_tail[p] == t) {
                if (ready_head[p]) {
                    thread_t* last = ready_head[p];
                    while (last->ready_next) last = last->ready_next;
                    ready_tail[p] = last;
                } else {
                    ready_tail[p] = 0;
                }
            }

            t->ready_next = 0;
            return t;
        }
        prev = t;
        t = t->ready_next;
    }

    return 0;
}

static int ready_has(int p, int cpu) {
    for (thread_t* t = ready_head[p]; t; t = t->ready_next) {
        if (thread_eligible(t, cpu)) return 1;
    }
    return 0;
}

static thread_t* sched_pick(int cpu) {
    for (int p = 0; p <= SCHED_MAX_PRIORITY; p++) {
        thread_t* t = ready_pick(p, cpu);
        if (t) return t;
    }
    return 0;
}

static int sched_has_runnable(int cpu) {
    for (int p = 0; p <= SCHED_MAX_PRIORITY; p++) {
        if (ready_has(p, cpu)) return 1;
    }
    return 0;
}

static int sched_has_higher(int priority, int cpu) {
    for (int p = 0; p < priority; p++) {
        if (ready_has(p, cpu)) return 1;
    }
    return 0;
}

static int sched_ready_count(void) {
    int n = 0;
    for (int p = 0; p <= SCHED_MAX_PRIORITY; p++) {
        for (thread_t* t = ready_head[p]; t; t = t->ready_next) n++;
    }
    return n;
}

static int sched_choose_cpu(void) {
    int count = smp_cpu_count();
    if (count < 1) count = 1;

    for (int tries = 0; tries < count; tries++) {
        int index = next_cpu_hint++ % count;
        cpu_t* cpu = smp_cpu(index);
        if (cpu && cpu->online) return index;
    }

    return 0;
}

static thread_t* find_thread(uint64_t tid) {
    for (thread_t* t = all_threads; t; t = t->all_next) {
        if (t->id == tid) return t;
    }
    return 0;
}

static void unlink_thread(thread_t* t) {
    thread_t** pp = &all_threads;
    while (*pp) {
        if (*pp == t) {
            *pp = t->all_next;
            t->all_next = 0;
            return;
        }
        pp = &(*pp)->all_next;
    }
}

static void copy_name(char* dst, const char* src) {
    size_t i = 0;
    if (src) {
        for (; src[i] && i < THREAD_NAME_MAX - 1; i++) dst[i] = src[i];
    }
    dst[i] = 0;
}

/* ---------- 内核栈 ---------- */
static void thread_stack_free_range(uint64_t base, size_t bytes) {
    for (size_t off = 0; off < bytes; off += 4096) {
        uint64_t pa = 0;
        if (vm_walk(base + off, &pa, 0) == VM_OK) {
            if (vm_unmap(base + off, 4096) == VM_OK) pmm_free_frame(pa);
        }
    }
}

static int thread_stack_alloc(thread_t* t) {
    uint64_t guard = next_stack;
    uint64_t base  = guard + SCHED_STACK_GUARD;
    uint64_t top   = base + SCHED_STACK_SIZE;

    if (top < base || top >= 0xFFFFFFFFFFFFF000ULL) return -1;

    size_t mapped = 0;
    for (; mapped < SCHED_STACK_SIZE; mapped += 4096) {
        uint64_t frame = pmm_alloc_frame();
        if (!frame) {
            thread_stack_free_range(base, mapped);
            return -1;
        }

        if (vm_map(base + mapped, frame, 4096,
                   VM_PRESENT | VM_WRITE) != VM_OK) {
            pmm_free_frame(frame);
            thread_stack_free_range(base, mapped);
            return -1;
        }

        memset((void*)(uintptr_t)(base + mapped), 0xA5, 4096);
    }

    next_stack += SCHED_STACK_GUARD + SCHED_STACK_SIZE;

    t->stack_guard = guard;
    t->stack_base  = base;
    t->stack_top   = top;
    t->stack_size  = SCHED_STACK_SIZE;
    t->owns_stack  = 1;
    return 0;
}

static void thread_free(thread_t* t) {
    cpu_t* cpu = smp_this_cpu();
    if (!t || (cpu && t == cpu->current) || t->is_idle) return;

    if (t->owns_stack && t->stack_base && t->stack_size) {
        thread_stack_free_range(t->stack_base, (size_t)t->stack_size);
    }

    t->magic = 0;
    kfree(t);
}

/* ---------- 初始线程上下文 ---------- */
static void thread_build_frame(thread_t* t) {
    uint64_t* sp = (uint64_t*)(uintptr_t)(t->stack_top - 8 - 22 * 8);

    for (int i = 0; i < 15; i++) sp[i] = 0;
    sp[15] = 0;
    sp[16] = 0;
    sp[17] = (uint64_t)(uintptr_t)thread_trampoline;
    sp[18] = GDT_KERNEL64_CS;
    sp[19] = 0x202;
    sp[20] = t->stack_top - 8;
    sp[21] = GDT_KERNEL64_DS;

    t->rsp = (uint64_t)(uintptr_t)sp;
}

static void thread_trampoline(void) {
    thread_t* t = thread_current();
    if (t && t->entry) t->entry(t->arg);
    thread_exit(0);
}

static void thread_build_user_frame(thread_t* t, const regs_t* r) {
    uint64_t* sp = (uint64_t*)(uintptr_t)(t->stack_top - 8 - 22 * 8);

    sp[0]  = r->r15;
    sp[1]  = r->r14;
    sp[2]  = r->r13;
    sp[3]  = r->r12;
    sp[4]  = r->r11;
    sp[5]  = r->r10;
    sp[6]  = r->r9;
    sp[7]  = r->r8;
    sp[8]  = r->rdi;
    sp[9]  = r->rsi;
    sp[10] = r->rbp;
    sp[11] = r->rdx;
    sp[12] = r->rcx;
    sp[13] = r->rbx;
    sp[14] = r->rax;

    sp[15] = 0;
    sp[16] = 0;
    sp[17] = r->rip;
    sp[18] = GDT_USER_CS_RPL3;
    sp[19] = r->rflags;
    sp[20] = r->rsp;
    sp[21] = GDT_USER_DS_RPL3;

    t->rsp = (uint64_t)(uintptr_t)sp;
}

/* ---------- 调度核心 ---------- */
static regs_t* sched_switch_locked(regs_t* r, cpu_t* cpu) {
    thread_t* prev = cpu->current;

    if (!prev) {
        thread_t* first = sched_pick((int)cpu->index);
        if (!first) first = cpu->idle;
        if (!first) panic("scheduler: no current thread");

        first->state = THREAD_RUNNING;
        first->ticks_left = SCHED_SLICE_TICKS;
        first->cpu = (int)cpu->index;
        cpu->current = first;
        tss_set_rsp0_cpu(cpu->index, first->stack_top);
        return (regs_t*)(uintptr_t)first->rsp;
    }

    if (prev->state == THREAD_RUNNING && !prev->is_idle) {
        prev->state = THREAD_READY;
        ready_push(prev);
    }

    thread_t* next = sched_pick((int)cpu->index);
    if (!next) next = cpu->idle;
    if (!next) panic("scheduler: no runnable thread");

    if (next == prev) {
        prev->rsp = (uint64_t)(uintptr_t)r;
        prev->state = THREAD_RUNNING;
        prev->ticks_left = SCHED_SLICE_TICKS;
        return r;
    }

    prev->rsp = (uint64_t)(uintptr_t)r;
    prev->switches++;

    next->state = THREAD_RUNNING;
    next->ticks_left = SCHED_SLICE_TICKS;
    next->cpu = (int)cpu->index;
    cpu->current = next;
    switch_count++;
    cpu->switches++;

    tss_set_rsp0_cpu(cpu->index, next->stack_top);
    if (cpu->index == 0) syscall_kernel_rsp = next->stack_top;

    if (next->cr3 && next->cr3 != cpu->active_cr3) {
        __asm__ __volatile__("mov %0, %%cr3" : : "r"(next->cr3) : "memory");
        cpu->active_cr3 = next->cr3;
    }

    return (regs_t*)(uintptr_t)next->rsp;
}

regs_t* sched_switch(regs_t* r) {
    if (!sched_is_ready) return r;

    cpu_t* cpu = smp_this_cpu();
    if (!cpu) return r;

    spin_lock(&sched_lock);
    regs_t* next = sched_switch_locked(r, cpu);
    spin_unlock(&sched_lock);
    return next;
}

regs_t* sched_tick(regs_t* r) {
    if (!sched_is_ready) return r;

    cpu_t* cpu = smp_this_cpu();
    if (!cpu) return r;

    if (cpu->index == 0) timer_process((uint64_t)clock_ms());

    spin_lock(&sched_lock);

    thread_t* cur = cpu->current;
    if (!cur) {
        spin_unlock(&sched_lock);
        return r;
    }

    cur->cpu_ticks++;
    if (cur->is_idle) cpu->idle_ticks++;

    if (cur->ticks_left > 0) cur->ticks_left--;

    int preempt;
    if (cur->is_idle) {
        preempt = sched_has_runnable((int)cpu->index);
    } else {
        preempt = (cur->ticks_left == 0) ||
                  sched_has_higher(cur->priority, (int)cpu->index);
    }

    if (!preempt) {
        spin_unlock(&sched_lock);
        return r;
    }

    cur->ticks_left = SCHED_SLICE_TICKS;
    regs_t* next = sched_switch_locked(r, cpu);
    spin_unlock(&sched_lock);
    return next;
}

/* ---------- 定时睡眠 ---------- */
static void sleep_timer_cb(void* arg) {
    thread_t* t = (thread_t*)arg;

    uint64_t flags = irq_save();
    spin_lock(&sched_lock);
    if (t->state == THREAD_SLEEPING) {
        t->state = THREAD_READY;
        ready_push(t);
    }
    spin_unlock(&sched_lock);
    irq_restore(flags);
}

/* ---------- 初始化与启动 ---------- */
void sched_init(void) {
    sched_is_ready = 0;
    all_threads = 0;
    next_tid = 1;
    next_stack = STACK_VADDR_BASE;
    switch_count = 0;
    next_cpu_hint = 0;

    spin_init(&sched_lock);
    for (int p = 0; p <= SCHED_MAX_PRIORITY; p++) {
        ready_head[p] = 0;
        ready_tail[p] = 0;
    }

    smp_set_this_cpu(smp_cpu(0));

    thread_t* boot = kzalloc(sizeof(thread_t));
    if (!boot) panic("scheduler: no memory for idle thread");

    boot->id = 0;
    boot->magic = THREAD_MAGIC;
    copy_name(boot->name, "idle");
    boot->state = THREAD_RUNNING;
    boot->priority = SCHED_MAX_PRIORITY;
    boot->base_priority = SCHED_MAX_PRIORITY;
    boot->ticks_left = SCHED_SLICE_TICKS;
    boot->stack_base = BOOT_STACK_BASE;
    boot->stack_top = BOOT_STACK_TOP;
    boot->stack_size = BOOT_STACK_TOP - BOOT_STACK_BASE;
    boot->owns_stack = 0;
    boot->is_idle = 1;
    boot->pinned_cpu = 0;
    boot->cpu = 0;
    boot->cr3 = vm_kernel_pml4();

    all_threads = boot;

    cpu_t* cpu = smp_cpu(0);
    if (cpu) {
        cpu->current = boot;
        cpu->idle = boot;
        cpu->active_cr3 = boot->cr3;
        cpu->online = 1;
    }

    tss_set_rsp0_cpu(0, boot->stack_top);
    syscall_kernel_rsp = boot->stack_top;
    sched_is_ready = 1;
}

thread_t* sched_create_idle(int cpu_index, uint64_t stack_base, uint64_t stack_top) {
    if (!sched_is_ready) return 0;

    thread_t* t = kzalloc(sizeof(thread_t));
    if (!t) return 0;

    t->id = next_tid++;
    t->magic = THREAD_MAGIC;
    copy_name(t->name, "idle");
    t->state = THREAD_RUNNING;
    t->priority = SCHED_MAX_PRIORITY;
    t->base_priority = SCHED_MAX_PRIORITY;
    t->ticks_left = SCHED_SLICE_TICKS;
    t->stack_base = stack_base;
    t->stack_top = stack_top;
    t->stack_size = stack_top - stack_base;
    t->owns_stack = 0;
    t->is_idle = 1;
    t->pinned_cpu = cpu_index;
    t->cpu = cpu_index;
    t->cr3 = vm_kernel_pml4();

    uint64_t flags = irq_save();
    spin_lock(&sched_lock);
    t->all_next = all_threads;
    all_threads = t;
    spin_unlock(&sched_lock);
    irq_restore(flags);

    return t;
}

void sched_ap_start(int cpu_index) {
    cpu_t* cpu = smp_cpu(cpu_index);
    if (!cpu || !cpu->idle) {
        for (;;) __asm__ __volatile__("cli; hlt");
    }

    cpu->current = cpu->idle;
    cpu->idle->state = THREAD_RUNNING;
    cpu->idle->ticks_left = SCHED_SLICE_TICKS;
    cpu->idle->cpu = cpu_index;
    cpu->active_cr3 = vm_kernel_pml4();
    tss_set_rsp0_cpu((uint32_t)cpu_index, cpu->idle->stack_top);
    cpu->online = 1;

    sched_idle_loop();
}

void sched_start(void) {
    if (!sched_is_ready) panic("scheduler not initialized");

    irq_disable();
    __asm__ __volatile__("int $0x81" : : : "memory");
    sched_idle_loop();
}

static void sched_idle_loop(void) {
    cpu_t* cpu = smp_this_cpu();

    for (;;) {
        if (cpu && cpu->index == 0) sched_reap();
        __asm__ __volatile__("sti; hlt" : : : "memory");
    }
}

/* ---------- 线程接口 ---------- */
thread_t* thread_create(const char* name, void (*entry)(void*), void* arg,
                        int priority) {
    if (!sched_is_ready || !entry) return 0;

    if (priority < 0) priority = 0;
    if (priority > SCHED_MAX_PRIORITY) priority = SCHED_MAX_PRIORITY;

    uint64_t flags = irq_save();

    thread_t* t = kzalloc(sizeof(thread_t));
    if (!t) {
        irq_restore(flags);
        return 0;
    }

    int target = sched_choose_cpu();

    t->id = next_tid++;
    t->magic = THREAD_MAGIC;
    copy_name(t->name, name);
    t->state = THREAD_READY;
    t->priority = priority;
    t->base_priority = priority;
    t->ticks_left = SCHED_SLICE_TICKS;
    t->entry = entry;
    t->arg = arg;
    t->cr3 = vm_kernel_pml4();
    t->pinned_cpu = -1;
    t->cpu = target;

    if (thread_stack_alloc(t) != 0) {
        kfree(t);
        irq_restore(flags);
        return 0;
    }

    thread_build_frame(t);

    spin_lock(&sched_lock);
    t->all_next = all_threads;
    all_threads = t;
    ready_push(t);
    spin_unlock(&sched_lock);

    irq_restore(flags);
    smp_send_reschedule(target);
    return t;
}

thread_t* thread_create_user(const char* name, void* process, uint64_t cr3,
                             const regs_t* user_regs) {
    if (!sched_is_ready || !process || !user_regs || !cr3) return 0;

    uint64_t flags = irq_save();

    thread_t* t = kzalloc(sizeof(thread_t));
    if (!t) {
        irq_restore(flags);
        return 0;
    }

    t->id = next_tid++;
    t->magic = THREAD_MAGIC;
    copy_name(t->name, name);
    t->state = THREAD_READY;
    t->priority = SCHED_DEFAULT_PRIORITY;
    t->base_priority = SCHED_DEFAULT_PRIORITY;
    t->ticks_left = SCHED_SLICE_TICKS;
    t->process = process;
    t->cr3 = cr3;
    t->pinned_cpu = 0;
    t->cpu = 0;

    if (thread_stack_alloc(t) != 0) {
        kfree(t);
        irq_restore(flags);
        return 0;
    }

    thread_build_user_frame(t, user_regs);

    spin_lock(&sched_lock);
    t->all_next = all_threads;
    all_threads = t;
    ready_push(t);
    spin_unlock(&sched_lock);

    irq_restore(flags);
    smp_send_reschedule(0);
    return t;
}

thread_t* thread_current(void) {
    cpu_t* cpu = smp_this_cpu();
    return cpu ? cpu->current : 0;
}

uint64_t thread_current_id(void) {
    thread_t* t = thread_current();
    return t ? t->id : 0;
}

void thread_set_affinity(thread_t* t, int cpu) {
    if (!t) return;

    uint64_t flags = irq_save();
    spin_lock(&sched_lock);
    t->pinned_cpu = cpu;
    spin_unlock(&sched_lock);
    irq_restore(flags);

    if (cpu >= 0) smp_send_reschedule(cpu);
}

int thread_join(uint64_t tid, int* exit_code) {
    if (!sched_is_ready) return -1;

    uint64_t flags = irq_save();
    thread_t* target = 0;
    thread_t* cur = thread_current();

    for (;;) {
        spin_lock(&sched_lock);

        if (!target) target = find_thread(tid);
        if (!target || target == cur) {
            spin_unlock(&sched_lock);
            irq_restore(flags);
            return -1;
        }

        if (target->state == THREAD_ZOMBIE) {
            int code = target->exit_code;
            if (smp_self_index() == 0) {
                unlink_thread(target);
                spin_unlock(&sched_lock);
                irq_restore(flags);
                thread_free(target);
            } else {
                target->detached = 1;
                spin_unlock(&sched_lock);
                irq_restore(flags);
            }
            if (exit_code) *exit_code = code;
            return 0;
        }

        if (target->join_waiters) {
            spin_unlock(&sched_lock);
            irq_restore(flags);
            return -2;
        }

        cur->state = THREAD_BLOCKED;
        cur->join_next = target->join_waiters;
        target->join_waiters = cur;
        spin_unlock(&sched_lock);

        __asm__ __volatile__("int $0x81" : : : "memory");
    }
}

int thread_detach(uint64_t tid) {
    if (!sched_is_ready) return -1;

    uint64_t flags = irq_save();
    spin_lock(&sched_lock);

    thread_t* t = find_thread(tid);
    thread_t* cur = thread_current();
    if (!t || t == cur || t->join_waiters) {
        spin_unlock(&sched_lock);
        irq_restore(flags);
        return -1;
    }

    if (t->state == THREAD_ZOMBIE) {
        if (smp_self_index() == 0) {
            unlink_thread(t);
            spin_unlock(&sched_lock);
            irq_restore(flags);
            thread_free(t);
            return 0;
        }
        t->detached = 1;
        spin_unlock(&sched_lock);
        irq_restore(flags);
        return 0;
    }

    t->detached = 1;
    spin_unlock(&sched_lock);
    irq_restore(flags);
    return 0;
}

void thread_exit(int code) {
    uint64_t flags = irq_save();

    spin_lock(&sched_lock);

    thread_t* t = thread_current();
    if (t) {
        t->state = THREAD_ZOMBIE;
        t->exit_code = code;

        thread_t* w = t->join_waiters;
        t->join_waiters = 0;
        while (w) {
            thread_t* next = w->join_next;
            w->join_next = 0;
            w->state = THREAD_READY;
            ready_push(w);
            w = next;
        }
    }

    spin_unlock(&sched_lock);
    (void)flags;

    __asm__ __volatile__("int $0x81" : : : "memory");

    for (;;) __asm__ __volatile__("cli; hlt");
}

void thread_yield(void) {
    if (!sched_is_ready) return;

    uint64_t flags = irq_save();
    __asm__ __volatile__("int $0x81" : : : "memory");
    irq_restore(flags);
}

void thread_sleep_ms(uint64_t ms) {
    if (!sched_is_ready) return;
    if (ms == 0) {
        thread_yield();
        return;
    }

    uint64_t flags = irq_save();
    spin_lock(&sched_lock);

    thread_t* t = thread_current();
    if (!t) {
        spin_unlock(&sched_lock);
        irq_restore(flags);
        return;
    }

    timer_cancel(&t->sleep_timer);
    timer_init(&t->sleep_timer, sleep_timer_cb, t);

    t->state = THREAD_SLEEPING;
    if (timer_add(&t->sleep_timer, ms) != 0) {
        t->state = THREAD_RUNNING;
        spin_unlock(&sched_lock);
        irq_restore(flags);
        return;
    }

    spin_unlock(&sched_lock);

    __asm__ __volatile__("int $0x81" : : : "memory");
    irq_restore(flags);
}

int thread_wakeup(uint64_t tid) {
    if (!sched_is_ready) return -1;

    uint64_t flags = irq_save();
    spin_lock(&sched_lock);

    thread_t* t = find_thread(tid);
    thread_t* cur = thread_current();
    if (!t || t == cur || t->state != THREAD_SLEEPING) {
        spin_unlock(&sched_lock);
        irq_restore(flags);
        return -1;
    }

    timer_cancel(&t->sleep_timer);
    t->state = THREAD_READY;
    ready_push(t);
    int target = t->pinned_cpu >= 0 ? t->pinned_cpu : t->cpu;

    spin_unlock(&sched_lock);
    irq_restore(flags);

    smp_send_reschedule(target);
    return 0;
}

void sched_reap(void) {
    if (!sched_is_ready) return;

    thread_t* dead = 0;

    uint64_t flags = irq_save();
    spin_lock(&sched_lock);

    thread_t** pp = &all_threads;
    while (*pp) {
        thread_t* t = *pp;
        if (t->state == THREAD_ZOMBIE && t->detached && !t->join_waiters) {
            *pp = t->all_next;
            t->all_next = dead;
            dead = t;
        } else {
            pp = &t->all_next;
        }
    }

    spin_unlock(&sched_lock);
    irq_restore(flags);

    while (dead) {
        thread_t* next = dead->all_next;
        thread_free(dead);
        dead = next;
    }
}

/* ---------- 状态输出 ---------- */
static const char* state_name(thread_state_t s) {
    switch (s) {
        case THREAD_READY:    return "ready";
        case THREAD_RUNNING:  return "running";
        case THREAD_BLOCKED:  return "blocked";
        case THREAD_SLEEPING: return "sleeping";
        case THREAD_ZOMBIE:   return "zombie";
        default:              return "?";
    }
}

void sched_print_threads(void) {
    uint64_t flags = irq_save();
    spin_lock(&sched_lock);

    cpu_t* self = smp_this_cpu();
    thread_t* current = self ? self->current : 0;

    kprintf("ID  NAME             STATE     PRIO CPU TICKS   SWITCH  STACK\n");
    for (thread_t* t = all_threads; t; t = t->all_next) {
        kprintf("%c%3llu %-16s %-9s %2d  %2d  %-7llu %-7llu 0x%llx\n",
                (t == current) ? '*' : ' ',
                (unsigned long long)t->id,
                t->name,
                state_name(t->state),
                t->priority,
                t->cpu,
                (unsigned long long)t->cpu_ticks,
                (unsigned long long)t->switches,
                (unsigned long long)t->stack_top);
    }

    spin_unlock(&sched_lock);
    irq_restore(flags);
}

void sched_print_info(void) {
    uint64_t flags = irq_save();
    spin_lock(&sched_lock);

    uint64_t idle = 0;
    for (int i = 0; i < smp_cpu_count(); i++) {
        cpu_t* cpu = smp_cpu(i);
        if (cpu) idle += cpu->idle_ticks;
    }

    kprintf("Sched: cpus=%d online=%d switches=%llu idle_ticks=%llu ready=%d\n",
            smp_cpu_count(), smp_online_count(),
            (unsigned long long)switch_count,
            (unsigned long long)idle,
            sched_ready_count());

    spin_unlock(&sched_lock);
    irq_restore(flags);
}

int sched_ready(void) {
    return sched_is_ready;
}
