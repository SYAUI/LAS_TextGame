/* mutex.c - 基于原子状态的自旋互斥量 */
#include "mutex.h"

void mutex_init(mutex_t* m) {
    spin_init(&m->lock);
    m->locked = 0;
    m->owner = 0;
}

int mutex_trylock(mutex_t* m) {
    uint64_t flags = spin_lock_irqsave(&m->lock);
    if (m->locked) {
        spin_unlock_irqrestore(&m->lock, flags);
        return 0;
    }
    m->locked = 1;
    m->owner = (void*)1;
    spin_unlock_irqrestore(&m->lock, flags);
    return 1;
}

void mutex_lock(mutex_t* m) {
    for (;;) {
        uint64_t flags = spin_lock_irqsave(&m->lock);
        if (!m->locked) {
            m->locked = 1;
            m->owner = (void*)1;
            spin_unlock_irqrestore(&m->lock, flags);
            return;
        }
        spin_unlock_irqrestore(&m->lock, flags);

        while (__atomic_load_n(&m->locked, __ATOMIC_RELAXED)) {
            __asm__ __volatile__("pause");
        }
    }
}

void mutex_unlock(mutex_t* m) {
    uint64_t flags = spin_lock_irqsave(&m->lock);
    m->locked = 0;
    m->owner = 0;
    spin_unlock_irqrestore(&m->lock, flags);
}

int mutex_is_locked(mutex_t* m) {
    return __atomic_load_n(&m->locked, __ATOMIC_RELAXED) != 0;
}
