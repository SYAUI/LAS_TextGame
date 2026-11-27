/* atomic.h - 原子操作、内存屏障和中断状态控制 */
#ifndef SODA_ATOMIC_H
#define SODA_ATOMIC_H

#include "types.h"

typedef struct {
    volatile uint64_t value;
} atomic64_t;

#define ATOMIC64_INIT(v) { (v) }

static inline void atomic_init(atomic64_t* a, uint64_t v) {
    __atomic_store_n(&a->value, v, __ATOMIC_SEQ_CST);
}

static inline uint64_t atomic_load(const atomic64_t* a) {
    return __atomic_load_n(&a->value, __ATOMIC_SEQ_CST);
}

static inline void atomic_store(atomic64_t* a, uint64_t v) {
    __atomic_store_n(&a->value, v, __ATOMIC_SEQ_CST);
}

static inline uint64_t atomic_fetch_add(atomic64_t* a, uint64_t v) {
    return __atomic_fetch_add(&a->value, v, __ATOMIC_SEQ_CST);
}

static inline uint64_t atomic_add_fetch(atomic64_t* a, uint64_t v) {
    return __atomic_add_fetch(&a->value, v, __ATOMIC_SEQ_CST);
}

static inline uint64_t atomic_fetch_sub(atomic64_t* a, uint64_t v) {
    return __atomic_fetch_sub(&a->value, v, __ATOMIC_SEQ_CST);
}

static inline uint64_t atomic_sub_fetch(atomic64_t* a, uint64_t v) {
    return __atomic_sub_fetch(&a->value, v, __ATOMIC_SEQ_CST);
}

static inline uint64_t atomic_inc(atomic64_t* a) {
    return atomic_fetch_add(a, 1);
}

static inline uint64_t atomic_dec(atomic64_t* a) {
    return atomic_fetch_sub(a, 1);
}

static inline int atomic_cmpxchg(atomic64_t* a, uint64_t expected, uint64_t desired) {
    return __atomic_compare_exchange_n(&a->value, &expected, desired, 0,
                                       __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST) ? 1 : 0;
}

static inline uint64_t atomic_xchg(atomic64_t* a, uint64_t v) {
    return __atomic_exchange_n(&a->value, v, __ATOMIC_SEQ_CST);
}

static inline void mb(void) {
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

static inline void rmb(void) {
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
}

static inline void wmb(void) {
    __atomic_thread_fence(__ATOMIC_RELEASE);
}

static inline uint64_t irq_save(void) {
    uint64_t flags;
    __asm__ __volatile__("pushfq; popq %0; cli"
                         : "=r"(flags)
                         :
                         : "memory", "cc");
    return flags;
}

static inline void irq_restore(uint64_t flags) {
    if (flags & (1ULL << 9)) {
        __asm__ __volatile__("sti" : : : "memory");
    }
}

static inline void irq_disable(void) {
    __asm__ __volatile__("cli" : : : "memory");
}

static inline void irq_enable(void) {
    __asm__ __volatile__("sti" : : : "memory");
}

static inline int irq_enabled(void) {
    uint64_t flags;
    __asm__ __volatile__("pushfq; popq %0" : "=r"(flags) : : "memory");
    return (int)((flags >> 9) & 1);
}

#endif
