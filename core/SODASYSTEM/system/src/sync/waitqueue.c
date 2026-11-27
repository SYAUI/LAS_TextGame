/* waitqueue.c - 等待队列 */
#include "waitqueue.h"

void wait_queue_init(wait_queue_t* wq) {
    spin_init(&wq->lock);
    wq->head = 0;
}

void wait_entry_init(wait_entry_t* entry, void* task) {
    entry->task = task;
    entry->next = 0;
    entry->woken = 0;
}

void wait_queue_add(wait_queue_t* wq, wait_entry_t* entry) {
    uint64_t flags = spin_lock_irqsave(&wq->lock);

    entry->next = 0;
    entry->woken = 0;

    if (!wq->head) {
        wq->head = entry;
    } else {
        wait_entry_t* p = wq->head;
        while (p->next) p = p->next;
        p->next = entry;
    }

    spin_unlock_irqrestore(&wq->lock, flags);
}

int wait_queue_remove(wait_queue_t* wq, wait_entry_t* entry) {
    uint64_t flags = spin_lock_irqsave(&wq->lock);
    wait_entry_t** pp = &wq->head;

    while (*pp) {
        if (*pp == entry) {
            *pp = entry->next;
            entry->next = 0;
            spin_unlock_irqrestore(&wq->lock, flags);
            return 1;
        }
        pp = &(*pp)->next;
    }

    spin_unlock_irqrestore(&wq->lock, flags);
    return 0;
}

wait_entry_t* wait_queue_wake_one(wait_queue_t* wq) {
    uint64_t flags = spin_lock_irqsave(&wq->lock);
    wait_entry_t* entry = wq->head;

    if (entry) {
        wq->head = entry->next;
        entry->next = 0;
        entry->woken = 1;
    }

    spin_unlock_irqrestore(&wq->lock, flags);
    return entry;
}

int wait_queue_wake_all(wait_queue_t* wq) {
    uint64_t flags = spin_lock_irqsave(&wq->lock);
    int count = 0;
    wait_entry_t* p = wq->head;

    while (p) {
        wait_entry_t* next = p->next;
        p->woken = 1;
        p->next = 0;
        p = next;
        count++;
    }
    wq->head = 0;

    spin_unlock_irqrestore(&wq->lock, flags);
    return count;
}

int wait_queue_empty(wait_queue_t* wq) {
    uint64_t flags = spin_lock_irqsave(&wq->lock);
    int empty = (wq->head == 0);
    spin_unlock_irqrestore(&wq->lock, flags);
    return empty;
}
