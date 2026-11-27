/* rtc.h - CMOS 实时时钟 */
#ifndef SODA_RTC_H
#define SODA_RTC_H

#include "types.h"

typedef struct {
    uint16_t year;
    uint8_t  month;
    uint8_t  day;
    uint8_t  hour;
    uint8_t  minute;
    uint8_t  second;
    uint8_t  binary;
    uint8_t  hour24;
    uint8_t  valid;
} rtc_time_t;

int  rtc_init(void);
int  rtc_ready(void);
void rtc_read(rtc_time_t* t);
void rtc_print_time(void);
void rtc_print_info(void);

#endif
