/* clock.h - 系统节拍与单调时间 */
#ifndef SODA_CLOCK_H
#define SODA_CLOCK_H

#include "types.h"

typedef void (*clock_hook_t)(void);

void        clock_init(uint32_t hz);
void        clock_tick(void);
uint32_t    clock_hz(void);
uint32_t    clock_ticks(void);
uint32_t    clock_ms(void);
void        clock_set_hook(clock_hook_t hook);
void        clock_set_source(const char* name);
const char* clock_source(void);
void        clock_delay_us(uint64_t us);
void        clock_delay_ms(uint64_t ms);
void        clock_print_uptime(void);

#endif
