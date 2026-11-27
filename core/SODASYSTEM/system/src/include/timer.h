/* timer.h - 定时器队列 */
#ifndef SODA_TIMER_H
#define SODA_TIMER_H

#include "types.h"

typedef struct timer {
    uint64_t expire_ms;
    void (*fn)(void* arg);
    void* arg;
    struct timer* next;
    int active;
} timer_t;

void     timer_init(timer_t* timer, void (*fn)(void* arg), void* arg);
int      timer_add(timer_t* timer, uint64_t delay_ms);
int      timer_add_at(timer_t* timer, uint64_t expire_ms);
int      timer_cancel(timer_t* timer);
uint32_t timer_process(uint64_t now_ms);
uint32_t timer_active_count(void);

#endif
