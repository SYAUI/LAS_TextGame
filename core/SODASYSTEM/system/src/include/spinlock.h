/* spinlock.h - 自旋锁与关中断自旋锁 */
#ifndef SODA_SPINLOCK_H
#define SODA_SPINLOCK_H

#include "types.h"
#include "atomic.h"

typedef struct {
    volatile uint32_t locked;
} spinlock_t;

#define SPINLOCK_INIT { 0 }

static inline void spin_init(spinlock_t* lock) {
    __atomic_store_n(&lock->locked, 0, __ATOMIC_RELEASE);
}

static inline void spin_lock(spinlock_t* lock) {
    while (__atomic_exchange_n(&lock->locked, 1, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&lock->locked, __ATOMIC_RELAXED)) {
            __asm__ __volatile__("pause");
        }
    }
}

static inline int spin_trylock(spinlock_t* lock) {
    return __atomic_exchange_n(&lock->locked, 1, __ATOMIC_ACQUIRE) == 0;
}

static inline void spin_unlock(spinlock_t* lock) {
    __atomic_store_n(&lock->locked, 0, __ATOMIC_RELEASE);
}

static inline int spin_is_locked(spinlock_t* lock) {
    return __atomic_load_n(&lock->locked, __ATOMIC_RELAXED) != 0;
}

static inline uint64_t spin_lock_irqsave(spinlock_t* lock) {
    uint64_t flags = irq_save();
    spin_lock(lock);
    return flags;
}

static inline void spin_unlock_irqrestore(spinlock_t* lock, uint64_t flags) {
    spin_unlock(lock);
    irq_restore(flags);
}

#endif
