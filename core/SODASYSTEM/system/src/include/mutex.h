/* mutex.h - 互斥量 */
#ifndef SODA_MUTEX_H
#define SODA_MUTEX_H

#include "types.h"
#include "spinlock.h"

typedef struct {
    spinlock_t lock;
    volatile int locked;
    void* owner;
} mutex_t;

#define MUTEX_INIT { SPINLOCK_INIT, 0, 0 }

void mutex_init(mutex_t* m);
void mutex_lock(mutex_t* m);
int  mutex_trylock(mutex_t* m);
void mutex_unlock(mutex_t* m);
int  mutex_is_locked(mutex_t* m);

#endif
