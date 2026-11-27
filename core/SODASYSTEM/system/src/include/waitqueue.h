/* waitqueue.h - 等待队列 */
#ifndef SODA_WAITQUEUE_H
#define SODA_WAITQUEUE_H

#include "types.h"
#include "spinlock.h"

typedef struct wait_entry {
    void* task;
    struct wait_entry* next;
    int woken;
} wait_entry_t;

typedef struct {
    spinlock_t lock;
    wait_entry_t* head;
} wait_queue_t;

#define WAIT_QUEUE_INIT { SPINLOCK_INIT, 0 }

void wait_queue_init(wait_queue_t* wq);
void wait_entry_init(wait_entry_t* entry, void* task);
void wait_queue_add(wait_queue_t* wq, wait_entry_t* entry);
int  wait_queue_remove(wait_queue_t* wq, wait_entry_t* entry);
wait_entry_t* wait_queue_wake_one(wait_queue_t* wq);
int  wait_queue_wake_all(wait_queue_t* wq);
int  wait_queue_empty(wait_queue_t* wq);

#endif
