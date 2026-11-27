/* clock.c - SODA 桌面数字时钟应用 */
#include "lib.h"
#include "libgui.h"
#include "desktop.h"

static gui_window_t win;
static int last_second = -1;

static void clock_render(void) {
    soda_rtc_t t;
    int valid = (u_rtc_get(&t) == 0 && t.valid);
    char hhmmss[9];
    if (valid) {
        hhmmss[0] = (char)('0' + t.hour / 10);
        hhmmss[1] = (char)('0' + t.hour % 10);
        hhmmss[2] = ':';
        hhmmss[3] = (char)('0' + t.minute / 10);
        hhmmss[4] = (char)('0' + t.minute % 10);
        hhmmss[5] = ':';
        hhmmss[6] = (char)('0' + t.second / 10);
        hhmmss[7] = (char)('0' + t.second % 10);
        hhmmss[8] = 0;
        last_second = t.second;
    } else {
        const char* dashes = "--:--:--";
        for (int i = 0; i < 9; i++) hhmmss[i] = dashes[i];
    }

    gui_cmd_buffer_t cb;
    gui_cmd_begin(&cb, &win.canvas);
    gui_cmd_fill(&cb, 0, 0, win.width, win.height, gui_rgb(15, 22, 36));
    gui_cmd_fill(&cb, 0, 0, win.width, 4, gui_rgb(80, 190, 255));
    gui_cmd_flush(&cb);

    gui_text(&win.canvas, 22, 28, hhmmss, gui_rgb(235, 245, 255),
             gui_rgb(15, 22, 36), 3);
    char date[24];
    int p = 0;
    if (valid) {
        date[p++] = (char)('0' + (t.year / 1000) % 10);
        date[p++] = (char)('0' + (t.year / 100) % 10);
        date[p++] = (char)('0' + (t.year / 10) % 10);
        date[p++] = (char)('0' + t.year % 10);
        date[p++] = '-';
        date[p++] = (char)('0' + t.month / 10);
        date[p++] = (char)('0' + t.month % 10);
        date[p++] = '-';
        date[p++] = (char)('0' + t.day / 10);
        date[p++] = (char)('0' + t.day % 10);
    } else {
        const char* s = "RTC unavailable";
        while (*s) date[p++] = *s++;
    }
    date[p] = 0;
    gui_text(&win.canvas, 54, 82, date, gui_rgb(150, 180, 215),
             gui_rgb(15, 22, 36), 1);
    gui_window_dirty(&win, 0, 0, win.width, win.height);
}

int user_main(void) {
    if (gui_window_create(&win, 240, 112, "Clock") != 0) u_exit(11);
    clock_render();
    for (;;) {
        gui_event_t ev;
        while (gui_window_poll(&win, &ev)) {
            if (ev.type == SODA_EV_CLOSE) u_exit(0);
        }
        soda_rtc_t t;
        if (u_rtc_get(&t) == 0 && t.valid && t.second != last_second) {
            clock_render();
        }
        u_sleep(50);
    }
}
