/* semaphore.c - 计数信号量 */
#include "semaphore.h"

void sem_init(semaphore_t* sem, uint64_t value) {
    atomic_init(&sem->count, value);
}

int sem_trywait(semaphore_t* sem) {
    for (;;) {
        uint64_t value = atomic_load(&sem->count);
        if (value == 0) return 0;
        if (atomic_cmpxchg(&sem->count, value, value - 1)) return 1;
    }
}

void sem_wait(semaphore_t* sem) {
    while (!sem_trywait(sem)) {
        __asm__ __volatile__("pause");
    }
}

void sem_post(semaphore_t* sem) {
    atomic_inc(&sem->count);
}

uint64_t sem_value(semaphore_t* sem) {
    return atomic_load(&sem->count);
}
