/* hpet.h - 高精度事件定时器 */
#ifndef SODA_HPET_H
#define SODA_HPET_H

#include "types.h"

int      hpet_init(void);
int      hpet_ready(void);
uint64_t hpet_counter(void);
uint64_t hpet_freq_hz(void);
uint64_t hpet_ticks_per_us(void);
void     hpet_delay_us(uint64_t us);
void     hpet_print_info(void);

#endif
