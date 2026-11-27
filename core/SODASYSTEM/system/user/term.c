/* term.c - SODA 桌面终端应用 */
#include "lib.h"
#include "libgui.h"
#include "desktop.h"

#define TERM_COLS   76
#define TERM_ROWS   19
#define TERM_LINE_H 16
#define TERM_PAD    8

typedef struct {
    char text[TERM_COLS + 1];
    int len;
} term_line_t;

static term_line_t lines[TERM_ROWS];
static int line_count;
static char input[TERM_COLS + 1];
static int input_len;
static gui_window_t win;

static unsigned int col_bg;
static unsigned int col_fg;
static unsigned int col_dim;
static unsigned int col_prompt;

static void term_clear_lines(void);
static void term_clear_click(gui_widget_t* w) {
    (void)w;
    term_clear_lines();
}

static gui_widget_t clear_btn = {
    .type = GUI_WIDGET_BUTTON,
    .x = 520,
    .y = 3,
    .w = 90,
    .h = 16,
    .text = "Clear",
    .focused = 0,
    .pressed = 0,
    .enabled = 1,
    .on_click = term_clear_click
};

static void term_line_clear(int i) {
    for (int x = 0; x < TERM_COLS; x++) lines[i].text[x] = ' ';
    lines[i].text[TERM_COLS] = 0;
    lines[i].len = 0;
}

static void term_clear_lines(void) {
    for (int i = 0; i < TERM_ROWS; i++) term_line_clear(i);
    line_count = 0;
}

static void term_scroll(void) {
    for (int i = 1; i < TERM_ROWS; i++) lines[i - 1] = lines[i];
    term_line_clear(TERM_ROWS - 1);
    line_count = TERM_ROWS - 1;
}

static void term_newline(void) {
    line_count++;
    if (line_count >= TERM_ROWS) {
        term_scroll();
    } else {
        term_line_clear(line_count);
    }
}

static void term_putc(char c) {
    if (c == '\r') return;
    if (c == '\n') { term_newline(); return; }
    if (line_count >= TERM_ROWS) term_scroll();
    if (line_count < 0) line_count = 0;
    if (c == '\b') {
        if (lines[line_count].len > 0) {
            lines[line_count].len--;
            lines[line_count].text[lines[line_count].len] = ' ';
        }
        return;
    }
    if (lines[line_count].len >= TERM_COLS - 1) term_newline();
    int i = line_count;
    lines[i].text[lines[i].len++] = c;
    lines[i].text[lines[i].len] = 0;
}

static void term_puts(const char* s) {
    if (!s) return;
    while (*s) term_putc(*s++);
}

static void term_dirty_all(void) {
    gui_window_dirty(&win, 0, 0, win.width, win.height);
}

static void term_render(int full) {
    if (line_count >= TERM_ROWS) term_scroll();
    gui_cmd_buffer_t cb;
    gui_cmd_begin(&cb, &win.canvas);
    gui_cmd_fill(&cb, 0, 0, win.width, win.height, col_bg);
    gui_cmd_fill(&cb, 0, 0, win.width, 22, gui_rgb(28, 38, 54));
    gui_cmd_text(&cb, TERM_PAD, 3, "SODA Terminal  -  type help", col_dim);
    gui_cmd_line(&cb, 0, 21, win.width, 21, gui_rgb(65, 95, 140));
    gui_cmd_flush(&cb);
    gui_widget_render(&clear_btn, &win.canvas);

    for (int i = 0; i < TERM_ROWS; i++) {
        int y = 28 + i * TERM_LINE_H;
        if (y + TERM_LINE_H > win.height) break;
        if (i < line_count) {
            gui_text(&win.canvas, TERM_PAD, y, lines[i].text,
                     col_fg, col_bg, 1);
        } else if (i == line_count) {
            gui_text(&win.canvas, TERM_PAD, y, ">", col_prompt, col_bg, 1);
            gui_text(&win.canvas, TERM_PAD + 16, y, input, col_fg, col_bg, 1);
            gui_fill_rect(&win.canvas, TERM_PAD + 16 + input_len * 8,
                          y + 14, 8, 2, col_prompt);
            break;
        }
    }
    if (full) {
        term_dirty_all();
    } else if (line_count < TERM_ROWS) {
        gui_window_dirty(&win, 0, 28 + line_count * TERM_LINE_H,
                         win.width, TERM_LINE_H);
    } else {
        term_dirty_all();
    }
}

static int term_streq(const char* a, const char* b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == 0 && *b == 0;
}

static void term_date(void) {
    soda_rtc_t t;
    if (u_rtc_get(&t) != 0 || !t.valid) {
        term_puts("RTC unavailable\n");
        return;
    }
    char buf[32];
    int p = 0;
    buf[p++] = (char)('0' + (t.year / 1000) % 10);
    buf[p++] = (char)('0' + (t.year / 100) % 10);
    buf[p++] = (char)('0' + (t.year / 10) % 10);
    buf[p++] = (char)('0' + t.year % 10);
    buf[p++] = '-';
    buf[p++] = (char)('0' + t.month / 10);
    buf[p++] = (char)('0' + t.month % 10);
    buf[p++] = '-';
    buf[p++] = (char)('0' + t.day / 10);
    buf[p++] = (char)('0' + t.day % 10);
    buf[p++] = ' ';
    buf[p++] = (char)('0' + t.hour / 10);
    buf[p++] = (char)('0' + t.hour % 10);
    buf[p++] = ':';
    buf[p++] = (char)('0' + t.minute / 10);
    buf[p++] = (char)('0' + t.minute % 10);
    buf[p++] = ':';
    buf[p++] = (char)('0' + t.second / 10);
    buf[p++] = (char)('0' + t.second % 10);
    buf[p++] = '\n';
    buf[p] = 0;
    term_puts(buf);
}

static void term_ls(const char* path) {
    int fd = (int)u_open(path && *path ? path : "/", U_O_RDONLY);
    if (fd < 0) { term_puts("ls: path not found\n"); return; }
    u_dirent_t de;
    int count = 0;
    while (u_readdir(fd, &de) == 1) {
        term_puts(de.name);
        if (de.type == 2) term_puts("/");
        term_puts("  ");
        count++;
        if (count % 4 == 0) term_newline();
    }
    u_close(fd);
    if (count % 4 != 0) term_newline();
    if (count == 0) term_puts("(empty)\n");
}

static void term_cat(const char* path) {
    int fd = (int)u_open(path, U_O_RDONLY);
    if (fd < 0) { term_puts("cat: open failed\n"); return; }
    char buf[128];
    int total = 0;
    for (;;) {
        long n = u_read(fd, buf, sizeof(buf));
        if (n <= 0) break;
        for (long i = 0; i < n; i++) {
            term_putc(buf[i]);
            total++;
            if (total > 4000) break;
        }
        if (total > 4000) break;
    }
    u_close(fd);
    if (total == 0) term_puts("(empty)");
    term_newline();
}

static void term_execute(const char* cmd) {
    const char* p = cmd;
    while (*p == ' ') p++;
    if (!*p) return;

    char word[32];
    int n = 0;
    while (*p && *p != ' ' && n < 31) word[n++] = *p++;
    word[n] = 0;
    while (*p == ' ') p++;

    if (term_streq(word, "help")) {
        term_puts("commands: help echo date ls cat clear exit crash\n");
    } else if (term_streq(word, "echo")) {
        term_puts(p);
        term_newline();
    } else if (term_streq(word, "date") || term_streq(word, "time")) {
        term_date();
    } else if (term_streq(word, "ls")) {
        term_ls(p);
    } else if (term_streq(word, "cat")) {
        if (*p) term_cat(p); else term_puts("usage: cat <file>\n");
    } else if (term_streq(word, "clear")) {
        term_clear_lines();
    } else if (term_streq(word, "exit")) {
        gui_window_close(&win);
        u_exit(0);
    } else if (term_streq(word, "crash")) {
        u_exit(-1);
    } else {
        term_puts("unknown command: ");
        term_puts(word);
        term_newline();
    }
}

static int term_key(int key) {
    if (key >= 0x20 && key <= 0x7E) {
        if (input_len < TERM_COLS - 2) input[input_len++] = (char)key;
        input[input_len] = 0;
        return 0;
    } else if (key == '\b') {
        if (input_len > 0) input[--input_len] = 0;
        return 0;
    } else if (key == '\n') {
        term_puts("> ");
        term_puts(input);
        term_newline();
        input[input_len] = 0;
        if (input_len > 0) term_execute(input);
        input_len = 0;
        input[0] = 0;
        return 1;
    }
    return 0;
}

int user_main(void) {
    col_bg = gui_rgb(10, 14, 22);
    col_fg = gui_rgb(205, 220, 238);
    col_dim = gui_rgb(135, 160, 190);
    col_prompt = gui_rgb(95, 210, 150);

    if (gui_window_create(&win, 620, 360, "Terminal") != 0) u_exit(10);
    term_clear_lines();
    term_puts("SODA Terminal");
    term_newline();
    term_puts("type help for commands");
    term_newline();
    term_render(1);

    for (;;) {
        gui_event_t ev;
        int changed = 0;
        int full = 0;
        while (gui_window_poll(&win, &ev)) {
            if (ev.type == SODA_EV_KEY) {
                if (term_key(ev.key)) full = 1;
                changed = 1;
            } else if (ev.type == SODA_EV_MOUSE_DOWN ||
                       ev.type == SODA_EV_MOUSE_UP) {
                if (gui_widget_event(&clear_btn, ev.type, ev.x, ev.y,
                                     ev.buttons)) {
                    changed = 1;
                    full = 1;
                }
            } else if (ev.type == SODA_EV_CLOSE) {
                u_exit(0);
            }
        }
        if (changed) term_render(full);
        u_sleep(16);
    }
}
