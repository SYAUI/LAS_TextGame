/* timer.c - 按到期时间排序的定时器队列 */
#include "timer.h"
#include "spinlock.h"
#include "clock.h"

static timer_t*  timer_list;
static spinlock_t timer_lock = SPINLOCK_INIT;

void timer_init(timer_t* timer, void (*fn)(void* arg), void* arg) {
    timer->expire_ms = 0;
    timer->fn = fn;
    timer->arg = arg;
    timer->next = 0;
    timer->active = 0;
}

int timer_add_at(timer_t* timer, uint64_t expire_ms) {
    uint64_t flags = spin_lock_irqsave(&timer_lock);

    if (timer->active) {
        spin_unlock_irqrestore(&timer_lock, flags);
        return -1;
    }

    timer->expire_ms = expire_ms;
    timer->active = 1;
    timer->next = 0;

    timer_t** pp = &timer_list;
    while (*pp && (*pp)->expire_ms <= expire_ms) {
        pp = &(*pp)->next;
    }
    timer->next = *pp;
    *pp = timer;

    spin_unlock_irqrestore(&timer_lock, flags);
    return 0;
}

int timer_add(timer_t* timer, uint64_t delay_ms) {
    return timer_add_at(timer, (uint64_t)clock_ms() + delay_ms);
}

int timer_cancel(timer_t* timer) {
    uint64_t flags = spin_lock_irqsave(&timer_lock);
    timer_t** pp = &timer_list;

    while (*pp) {
        if (*pp == timer) {
            *pp = timer->next;
            timer->next = 0;
            timer->active = 0;
            spin_unlock_irqrestore(&timer_lock, flags);
            return 0;
        }
        pp = &(*pp)->next;
    }

    spin_unlock_irqrestore(&timer_lock, flags);
    return -1;
}

uint32_t timer_process(uint64_t now_ms) {
    uint64_t flags = spin_lock_irqsave(&timer_lock);
    timer_t* expired = 0;
    timer_t** tail = &expired;
    uint32_t count = 0;

    while (timer_list && timer_list->expire_ms <= now_ms) {
        timer_t* timer = timer_list;
        timer_list = timer->next;
        timer->next = 0;
        timer->active = 0;
        *tail = timer;
        tail = &timer->next;
        count++;
    }

    spin_unlock_irqrestore(&timer_lock, flags);

    while (expired) {
        timer_t* timer = expired;
        expired = timer->next;
        timer->next = 0;
        if (timer->fn) timer->fn(timer->arg);
    }

    return count;
}

uint32_t timer_active_count(void) {
    uint64_t flags = spin_lock_irqsave(&timer_lock);
    uint32_t count = 0;

    for (timer_t* p = timer_list; p; p = p->next) count++;

    spin_unlock_irqrestore(&timer_lock, flags);
    return count;
}
