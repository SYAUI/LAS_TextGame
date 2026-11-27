/* sched.h - 内核线程与调度器 */
#ifndef SODA_SCHED_H
#define SODA_SCHED_H

#include "types.h"
#include "idt.h"
#include "timer.h"

#define SCHED_MAX_PRIORITY     31
#define SCHED_DEFAULT_PRIORITY 16
#define SCHED_STACK_SIZE       (16 * 1024)
#define SCHED_STACK_GUARD      4096
#define SCHED_SLICE_TICKS      10
#define SCHED_VECTOR           0x81
#define THREAD_NAME_MAX        24

/* 线程状态 */
typedef enum {
    THREAD_READY = 0,
    THREAD_RUNNING,
    THREAD_BLOCKED,
    THREAD_SLEEPING,
    THREAD_ZOMBIE
} thread_state_t;

/* 线程控制块 */
typedef struct thread {
    uint64_t rsp;               /* 中断帧指针，切换时保存/恢复 */
    uint64_t stack_base;        /* 内核栈映射起始地址 */
    uint64_t stack_top;         /* 内核栈顶端 */
    uint64_t stack_guard;       /* 未映射的守卫页地址 */
    uint64_t stack_size;        /* 内核栈大小 */
    uint64_t id;
    char     name[THREAD_NAME_MAX];
    volatile thread_state_t state;
    int      priority;          /* 0 最高，SCHED_MAX_PRIORITY 最低 */
    int      base_priority;
    int      ticks_left;        /* 当前时间片剩余 tick */
    uint64_t cpu_ticks;
    uint64_t switches;
    void   (*entry)(void* arg);
    void*    arg;
    void*    process;
    uint64_t cr3;
    int      exit_code;
    int      detached;
    int      owns_stack;
    int      cpu;               /* 最近一次运行的 CPU */
    int      pinned_cpu;        /* -1 任意 CPU，否则固定 CPU */
    int      is_idle;
    uint32_t magic;
    struct thread* ready_next;
    struct thread* all_next;
    struct thread* join_next;
    struct thread* join_waiters;
    timer_t  sleep_timer;
} thread_t;

void sched_init(void);
void sched_start(void) __attribute__((noreturn));
int  sched_ready(void);

thread_t* sched_create_idle(int cpu, uint64_t stack_base, uint64_t stack_top);
void      sched_ap_start(int cpu) __attribute__((noreturn));
void      thread_set_affinity(thread_t* t, int cpu);

thread_t* thread_create(const char* name, void (*entry)(void*), void* arg,
                        int priority);
thread_t* thread_create_user(const char* name, void* process, uint64_t cr3,
                             const regs_t* user_regs);
int  thread_join(uint64_t tid, int* exit_code);
int  thread_detach(uint64_t tid);
void thread_exit(int code) __attribute__((noreturn));
void thread_yield(void);
void thread_sleep_ms(uint64_t ms);
int  thread_wakeup(uint64_t tid);

thread_t* thread_current(void);
uint64_t  thread_current_id(void);

void sched_reap(void);
void sched_print_threads(void);
void sched_print_info(void);

regs_t* sched_tick(regs_t* r);
regs_t* sched_switch(regs_t* r);

#endif
