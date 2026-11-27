/* desktop.h - SODA 桌面、窗口与 IPC 共享协议 */
#ifndef SODA_DESKTOP_H
#define SODA_DESKTOP_H

#define SODA_WM_NAME        "soda-wm"
#define SODA_TERM_NAME      "soda-term"
#define SODA_CLOCK_NAME     "soda-clock"

#define SODA_SHM_MAX        8
#define SODA_SHM_BASE       0x0000008040000000ULL
#define SODA_SHM_STRIDE     0x0000000001000000ULL
#define SODA_SHM_MAX_BYTES  (4u * 1024u * 1024u)

#define SODA_MSG_WIN_CREATE    1
#define SODA_MSG_WIN_CREATED   2
#define SODA_MSG_WIN_DIRTY     3
#define SODA_MSG_WIN_CLOSE     4
#define SODA_MSG_WIN_DESTROY   5
#define SODA_MSG_WIN_EVENT     6

#define SODA_EV_KEY            1
#define SODA_EV_MOUSE_MOVE     2
#define SODA_EV_MOUSE_DOWN     3
#define SODA_EV_MOUSE_UP       4
#define SODA_EV_FOCUS          5
#define SODA_EV_CLOSE          6

#define SODA_KEY_F12           0x10A

typedef struct soda_msg {
    unsigned int type;
    int from;
    int id;
    int a;
    int b;
    int c;
    int d;
    int x;
    int y;
    int w;
    int h;
    unsigned int arg;
    char text[32];
} soda_msg_t;

typedef struct soda_fb_info {
    unsigned int width;
    unsigned int height;
    unsigned int pitch;
    unsigned int bpp;
} soda_fb_info_t;

typedef struct soda_mouse {
    int x;
    int y;
    int buttons;
} soda_mouse_t;

typedef struct soda_rtc {
    int year;
    int month;
    int day;
    int hour;
    int minute;
    int second;
    int valid;
} soda_rtc_t;

#endif
