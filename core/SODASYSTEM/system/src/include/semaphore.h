/* semaphore.h - 计数信号量 */
#ifndef SODA_SEMAPHORE_H
#define SODA_SEMAPHORE_H

#include "types.h"
#include "atomic.h"

typedef struct {
    atomic64_t count;
} semaphore_t;

void     sem_init(semaphore_t* sem, uint64_t value);
void     sem_wait(semaphore_t* sem);
int      sem_trywait(semaphore_t* sem);
void     sem_post(semaphore_t* sem);
uint64_t sem_value(semaphore_t* sem);

#endif
