/* rtc.c - CMOS RTC 读取与日期输出 */
#include "rtc.h"
#include "lib.h"
#include "io.h"
#include "kernel.h"

#define RTC_INDEX   0x70
#define RTC_DATA    0x71

#define RTC_SECOND      0x00
#define RTC_MINUTE      0x02
#define RTC_HOUR        0x04
#define RTC_DAY         0x07
#define RTC_MONTH       0x08
#define RTC_YEAR        0x09
#define RTC_CENTURY     0x32
#define RTC_STATUS_A    0x0A
#define RTC_STATUS_B    0x0B

static int rtc_available;

static uint8_t cmos_read(uint8_t reg) {
    outb(RTC_INDEX, reg);
    return inb(RTC_DATA);
}

static int update_in_progress(void) {
    return (cmos_read(RTC_STATUS_A) & 0x80) != 0;
}

static int wait_update_stable(void) {
    for (uint32_t i = 0; i < 1000000; i++) {
        if (!update_in_progress()) return 0;
    }
    return -1;
}

static uint8_t bcd_to_bin(uint8_t v) {
    return (uint8_t)(((v >> 4) * 10) + (v & 0x0F));
}

static int time_valid(const rtc_time_t* t) {
    if (t->month < 1 || t->month > 12) return 0;
    if (t->day < 1 || t->day > 31) return 0;
    if (t->hour > 23 || t->minute > 59 || t->second > 59) return 0;
    if (t->year < 1970 || t->year > 2200) return 0;
    return 1;
}

int rtc_init(void) {
    rtc_available = 0;

    uint8_t status_b = cmos_read(RTC_STATUS_B);
    if (status_b == 0xFF) return -1;

    rtc_time_t t;
    rtc_read(&t);
    if (!t.valid) return -1;

    rtc_available = 1;
    return 0;
}

int rtc_ready(void) {
    return rtc_available;
}

void rtc_read(rtc_time_t* t) {
    if (!t) return;
    t->valid = 0;

    for (int attempt = 0; attempt < 4; attempt++) {
        if (wait_update_stable() != 0) continue;

        uint8_t sec  = cmos_read(RTC_SECOND);
        uint8_t min  = cmos_read(RTC_MINUTE);
        uint8_t hour = cmos_read(RTC_HOUR);
        uint8_t day  = cmos_read(RTC_DAY);
        uint8_t mon  = cmos_read(RTC_MONTH);
        uint8_t year = cmos_read(RTC_YEAR);
        uint8_t cent = cmos_read(RTC_CENTURY);

        if (update_in_progress()) continue;

        uint8_t status_b = cmos_read(RTC_STATUS_B);
        int binary = (status_b & 0x04) != 0;
        int hour24 = (status_b & 0x02) != 0;

        t->binary = (uint8_t)binary;
        t->hour24 = (uint8_t)hour24;

        if (!binary) {
            sec  = bcd_to_bin(sec);
            min  = bcd_to_bin(min);
            day  = bcd_to_bin(day);
            mon  = bcd_to_bin(mon);
            year = bcd_to_bin(year);
            if (cent != 0 && cent != 0xFF) cent = bcd_to_bin(cent);

            int pm = (hour & 0x80) != 0;
            hour = (uint8_t)(hour & 0x7F);
            hour = bcd_to_bin(hour);
            if (!hour24) {
                if (pm && hour != 12) hour = (uint8_t)(hour + 12);
                if (!pm && hour == 12) hour = 0;
            }
        } else {
            if (!hour24) {
                int pm = (hour & 0x80) != 0;
                hour = (uint8_t)(hour & 0x7F);
                if (pm && hour != 12) hour = (uint8_t)(hour + 12);
                if (!pm && hour == 12) hour = 0;
            }
        }

        if (cent == 0 || cent == 0xFF) cent = 20;

        t->second = sec;
        t->minute = min;
        t->hour   = hour;
        t->day    = day;
        t->month  = mon;
        t->year   = (uint16_t)((uint16_t)(cent & 0xFF) * 100u + year);
        t->valid  = (uint8_t)time_valid(t);
        if (t->valid) return;
    }
}

void rtc_print_time(void) {
    if (!rtc_available) {
        kprintf("RTC: not available\n");
        return;
    }

    rtc_time_t t;
    rtc_read(&t);
    if (!t.valid) {
        kprintf("RTC: read failed\n");
        return;
    }

    kprintf("RTC: %04u-%02u-%02u %02u:%02u:%02u (%s, %s)\n",
            (unsigned int)t.year,
            (unsigned int)t.month,
            (unsigned int)t.day,
            (unsigned int)t.hour,
            (unsigned int)t.minute,
            (unsigned int)t.second,
            t.binary ? "binary" : "BCD",
            t.hour24 ? "24h" : "12h");
}

void rtc_print_info(void) {
    if (!rtc_available) {
        kprintf("RTC: not available\n");
        return;
    }

    uint8_t status_a = cmos_read(RTC_STATUS_A);
    uint8_t status_b = cmos_read(RTC_STATUS_B);
    uint8_t century  = cmos_read(RTC_CENTURY);

    kprintf("RTC: status A=0x%x B=0x%x century=0x%x\n",
            (unsigned int)status_a,
            (unsigned int)status_b,
            (unsigned int)century);
    rtc_print_time();
}
