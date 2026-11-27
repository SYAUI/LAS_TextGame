/* clock.c - 系统节拍计数、时间换算与延时 */
#include "clock.h"
#include "hpet.h"
#include "pit.h"
#include "kernel.h"
#include "lib.h"

static volatile uint32_t clock_tick_count;
static uint32_t          clock_tick_hz = 100;
static clock_hook_t      clock_tick_hook;
static const char*       clock_tick_source = "PIT";

void clock_init(uint32_t hz) {
    if (hz == 0) hz = 100;
    clock_tick_hz     = hz;
    clock_tick_count  = 0;
    clock_tick_hook   = 0;
    clock_tick_source = "PIT";
}

void clock_tick(void) {
    clock_tick_count++;
    if (clock_tick_hook) clock_tick_hook();
}

uint32_t clock_hz(void) {
    return clock_tick_hz;
}

uint32_t clock_ticks(void) {
    return clock_tick_count;
}

uint32_t clock_ms(void) {
    uint32_t ticks = clock_tick_count;
    uint32_t secs  = ticks / clock_tick_hz;
    uint32_t rem   = ticks % clock_tick_hz;
    return secs * 1000u + (rem * 1000u) / clock_tick_hz;
}

void clock_set_hook(clock_hook_t hook) {
    clock_tick_hook = hook;
}

void clock_set_source(const char* name) {
    clock_tick_source = name ? name : "unknown";
}

const char* clock_source(void) {
    return clock_tick_source;
}

/* 优先使用 HPET 得到纳秒级延时，缺少 HPET 时按节拍忙等 */
void clock_delay_us(uint64_t us) {
    if (hpet_ready()) {
        hpet_delay_us(us);
        return;
    }

    uint64_t ms = (us + 999) / 1000;
    uint32_t start = clock_tick_count;
    uint32_t ticks = (uint32_t)((ms * clock_tick_hz + 999) / 1000);
    if (ticks == 0) ticks = 1;
    while ((uint32_t)(clock_tick_count - start) < ticks) {
        __asm__ __volatile__("hlt");
    }
}

void clock_delay_ms(uint64_t ms) {
    clock_delay_us(ms * 1000u);
}

void clock_print_uptime(void) {
    uint32_t total_ms = clock_ms();
    uint32_t s  = total_ms / 1000u;
    uint32_t ms = total_ms % 1000u;
    uint32_t m  = s / 60u;
    s = s % 60u;
    kprintf("Uptime: %um %u.%03us (%u ticks at %u Hz)\n",
            (unsigned int)m, (unsigned int)s, (unsigned int)ms,
            (unsigned int)clock_tick_count,
            (unsigned int)clock_tick_hz);
}
