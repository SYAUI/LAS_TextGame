/* wm.c - SODA 用户态窗口管理器与脏矩形合成器 */
#include "lib.h"
#include "libgui.h"
#include "desktop.h"
#include "font8x16.h"

#define WM_MAX_WINS    8
#define WM_TITLE_H     24
#define WM_BORDER      2
#define WM_PANEL_H     30
#define WM_MAX_DIRTY   16
#define WM_CURSOR_W    12
#define WM_CURSOR_H    18
#define WM_MAX_SCREEN_W 1024
#define WM_MAX_SCREEN_H 768

typedef struct {
    int used;
    int id;
    int pid;
    int shm_id;
    unsigned int* pixels;
    int w;
    int h;
    int x;
    int y;
    char title[32];
    int focus;
    int closing;
} wm_win_t;

typedef struct {
    int x, y, w, h;
} wm_rect_t;

static wm_win_t wins[WM_MAX_WINS];
static int win_count;
static int next_win_id = 1;
static unsigned int* screen;
static int sw, sh;
static int screen_shm;

static int cursor_x, cursor_y;
static int last_buttons;
static int dragging;
static int drag_dx, drag_dy;
static wm_rect_t dirty[WM_MAX_DIRTY];
static int dirty_count;
static int last_clock_second = -1;


static const char cursor_mask[WM_CURSOR_H][WM_CURSOR_W + 1] = {
    "X...........",
    "XX..........",
    "XWX.........",
    "XWWX........",
    "XWWWX.......",
    "XWWWWX......",
    "XWWWWWX.....",
    "XWWWWWWX....",
    "XWWWWWWWX...",
    "XWWWWWWWWX..",
    "XWWWWWWWWWX.",
    "XWWWWWXXXXX.",
    "XWWXWWX.....",
    "XWX.XWWX....",
    "XX..XWWX....",
    "X....XWWX...",
    ".....XWWX...",
    "......XX...."
};

static int rect_empty(wm_rect_t r) { return r.w <= 0 || r.h <= 0; }

static wm_rect_t rect_clip(wm_rect_t r) {
    if (r.x < 0) { r.w += r.x; r.x = 0; }
    if (r.y < 0) { r.h += r.y; r.y = 0; }
    if (r.x + r.w > sw) r.w = sw - r.x;
    if (r.y + r.h > sh) r.h = sh - r.y;
    return r;
}

static wm_rect_t rect_intersect(wm_rect_t a, wm_rect_t b) {
    wm_rect_t r;
    int x1 = a.x > b.x ? a.x : b.x;
    int y1 = a.y > b.y ? a.y : b.y;
    int x2 = (a.x + a.w < b.x + b.w) ? a.x + a.w : b.x + b.w;
    int y2 = (a.y + a.h < b.y + b.h) ? a.y + a.h : b.y + b.h;
    r.x = x1; r.y = y1; r.w = x2 - x1; r.h = y2 - y1;
    if (r.w < 0) r.w = 0;
    if (r.h < 0) r.h = 0;
    return r;
}

static void glyph_clip(wm_rect_t clip, int x, int y, char ch,
                       unsigned int fg, unsigned int bg, int scale,
                       int draw_bg) {
    unsigned char c = (unsigned char)ch;
    if (c >= 128) c = '?';
    if (scale < 1) scale = 1;
    gui_canvas_t cv;
    gui_canvas_init(&cv, screen, sw, sh, sw);
    for (int row = 0; row < 16; row++) {
        unsigned char bits = font8x16[c][row];
        for (int col = 0; col < 8; col++) {
            int lit = (bits & (0x80u >> col)) != 0;
            if (!lit && !draw_bg) continue;
            unsigned int color = lit ? fg : bg;
            for (int sy = 0; sy < scale; sy++) {
                for (int sx = 0; sx < scale; sx++) {
                    int px = x + col * scale + sx;
                    int py = y + row * scale + sy;
                    if (px >= clip.x && py >= clip.y &&
                        px < clip.x + clip.w && py < clip.y + clip.h) {
                        gui_pixel(&cv, px, py, color);
                    }
                }
            }
        }
    }
}

static void text_clip(wm_rect_t clip, int x, int y, const char* text,
                      unsigned int fg, unsigned int bg, int scale) {
    if (!text) return;
    if (scale < 1) scale = 1;
    int cx = x;
    for (const char* p = text; *p; p++) {
        if (*p == '\n') { y += 16 * scale; cx = x; continue; }
        wm_rect_t cr = { cx, y, 8 * scale, 16 * scale };
        if (!rect_empty(rect_intersect(cr, clip))) {
            glyph_clip(clip, cx, y, *p, fg, bg, scale, 1);
        }
        cx += 8 * scale;
    }
}

static void text_clip_fg(wm_rect_t clip, int x, int y, const char* text,
                         unsigned int fg, int scale) {
    if (!text) return;
    if (scale < 1) scale = 1;
    int cx = x;
    for (const char* p = text; *p; p++) {
        if (*p == '\n') { y += 16 * scale; cx = x; continue; }
        wm_rect_t cr = { cx, y, 8 * scale, 16 * scale };
        if (!rect_empty(rect_intersect(cr, clip))) {
            glyph_clip(clip, cx, y, *p, fg, 0, scale, 0);
        }
        cx += 8 * scale;
    }
}

static void dirty_add(int x, int y, int w, int h) {
    wm_rect_t r = { x, y, w, h };
    r = rect_clip(r);
    if (rect_empty(r)) return;

    for (int i = 0; i < dirty_count; i++) {
        wm_rect_t a = dirty[i];
        wm_rect_t u;
        int x1 = a.x < r.x ? a.x : r.x;
        int y1 = a.y < r.y ? a.y : r.y;
        int x2 = (a.x + a.w > r.x + r.w) ? a.x + a.w : r.x + r.w;
        int y2 = (a.y + a.h > r.y + r.h) ? a.y + a.h : r.y + r.h;
        u.x = x1; u.y = y1; u.w = x2 - x1; u.h = y2 - y1;
        int near = !(a.x + a.w + 8 < r.x || r.x + r.w + 8 < a.x ||
                     a.y + a.h + 8 < r.y || r.y + r.h + 8 < a.y);
        if (near && (long)u.w * u.h <= (long)(a.w * a.h + r.w * r.h) * 2) {
            dirty[i] = u;
            return;
        }
    }
    if (dirty_count < WM_MAX_DIRTY) {
        dirty[dirty_count++] = r;
    } else {
        dirty_count = 0;
        dirty[dirty_count++] = (wm_rect_t){ 0, 0, sw, sh };
    }
}

static int win_outer_w(wm_win_t* w) { return w->w + WM_BORDER * 2; }
static int win_outer_h(wm_win_t* w) { return w->h + WM_TITLE_H + WM_BORDER * 2; }
static int win_content_x(wm_win_t* w) { return w->x + WM_BORDER; }
static int win_content_y(wm_win_t* w) { return w->y + WM_TITLE_H + WM_BORDER; }

static int win_close_hit(wm_win_t* w, int x, int y) {
    int bx = w->x + win_outer_w(w) - 24;
    int by = w->y + 2;
    return x >= bx && x < bx + 24 && y >= by && y < by + 24;
}

static int win_text_hit(wm_win_t* w, int x, int y) {
    return x >= w->x && x < w->x + win_outer_w(w) &&
           y >= w->y && y < w->y + WM_TITLE_H;
}

static int win_content_hit(wm_win_t* w, int x, int y) {
    return x >= win_content_x(w) && x < win_content_x(w) + w->w &&
           y >= win_content_y(w) && y < win_content_y(w) + w->h;
}

static void wm_raise(int index) {
    if (index < 0 || index >= win_count || index == win_count - 1) return;
    wm_win_t tmp = wins[index];
    for (int i = index; i < win_count - 1; i++) wins[i] = wins[i + 1];
    wins[win_count - 1] = tmp;
}

static void wm_focus(int index) {
    if (index < 0 || index >= win_count) return;
    for (int i = 0; i < win_count; i++) {
        wins[i].focus = (i == index);
        dirty_add(wins[i].x - 4, wins[i].y - 4,
                  win_outer_w(&wins[i]) + 12, win_outer_h(&wins[i]) + 12);
    }
    wm_raise(index);
    for (int i = 0; i < win_count; i++) {
        dirty_add(wins[i].x - 4, wins[i].y - 4,
                  win_outer_w(&wins[i]) + 12, win_outer_h(&wins[i]) + 12);
    }
}

static void wm_send_event(wm_win_t* w, int type, int key, int x, int y,
                          int buttons) {
    if (!w || w->id <= 0) return;
    soda_msg_t m;
    for (unsigned int i = 0; i < sizeof(m); i++) ((unsigned char*)&m)[i] = 0;
    m.type = SODA_MSG_WIN_EVENT;
    m.id = w->id;
    m.a = type;
    m.b = key;
    m.x = x;
    m.y = y;
    m.c = buttons;
    u_ipc_send(w->pid, &m, sizeof(m));
}

static void wm_remove(int index) {
    if (index < 0 || index >= win_count) return;
    wm_win_t* w = &wins[index];
    wm_rect_t old = { w->x - 3, w->y - 3, win_outer_w(w) + 8, win_outer_h(w) + 8 };
    dirty_add(old.x, old.y, old.w, old.h);
    if (w->shm_id > 0) u_shm_release(w->shm_id);
    int was_focus = w->focus;
    for (int i = index; i < win_count - 1; i++) wins[i] = wins[i + 1];
    win_count--;
    wins[win_count].used = 0;
    if (was_focus && win_count > 0) {
        wm_focus(win_count - 1);
    }
}

static void wm_close_window(int index) {
    if (index < 0 || index >= win_count) return;
    wm_win_t* w = &wins[index];
    if (w->closing) return;
    w->closing = 1;
    soda_msg_t m;
    for (unsigned int i = 0; i < sizeof(m); i++) ((unsigned char*)&m)[i] = 0;
    m.type = SODA_MSG_WIN_DESTROY;
    m.id = w->id;
    u_ipc_send(w->pid, &m, sizeof(m));
}

static void wm_add_window(int pid, int width, int height, const char* title) {
    if (win_count >= WM_MAX_WINS) return;
    if (width < 80) width = 80;
    if (height < 60) height = 60;
    if (width > sw - 40) width = sw - 40;
    if (height > sh - WM_PANEL_H - 80) height = sh - WM_PANEL_H - 80;

    int shm_id = (int)u_shm_create((unsigned long)width * (unsigned long)height * 4u);
    if (shm_id <= 0) return;
    unsigned int* pixels = (unsigned int*)(SODA_SHM_BASE +
                          (unsigned long)(shm_id - 1) * SODA_SHM_STRIDE);
    for (int i = 0; i < width * height; i++) pixels[i] = gui_rgb(16, 20, 28);

    int idx = win_count++;
    wm_win_t* w = &wins[idx];
    w->used = 1;
    w->id = next_win_id++;
    w->pid = pid;
    w->shm_id = shm_id;
    w->pixels = pixels;
    w->w = width;
    w->h = height;
    w->x = 70 + (idx * 28) % 220;
    w->y = WM_PANEL_H + 30 + (idx * 24) % 180;
    w->focus = 0;
    w->closing = 0;
    int i = 0;
    if (title) while (title[i] && i < 31) { w->title[i] = title[i]; i++; }
    w->title[i] = 0;

    if (width >= 500) {
        w->x = 80;
        w->y = WM_PANEL_H + 40;
        w->w = width;
        w->h = height;
    } else {
        w->x = sw > 300 ? sw - width - 70 : 40;
        w->y = WM_PANEL_H + 34;
    }
    if (idx == 0) wm_focus(idx);
    if (idx > 0 && title && title[0] == 'T') {
        wm_focus(idx);
        w = &wins[win_count - 1];
    }

    dirty_add(w->x - 4, w->y - 4, win_outer_w(w) + 12, win_outer_h(w) + 12);

    soda_msg_t m;
    for (unsigned int k = 0; k < sizeof(m); k++) ((unsigned char*)&m)[k] = 0;
    m.type = SODA_MSG_WIN_CREATED;
    m.id = w->id;
    m.a = shm_id;
    m.b = w->w;
    m.c = w->h;
    u_ipc_send(pid, &m, sizeof(m));
}

static void wm_handle_ipc(void) {
    soda_msg_t m;
    while (u_ipc_recv(&m, sizeof(m)) == 1) {
        if (m.type == SODA_MSG_WIN_CREATE) {
            wm_add_window(m.from, m.a, m.b, m.text);
        } else if (m.type == SODA_MSG_WIN_DIRTY) {
            for (int i = 0; i < win_count; i++) {
                wm_win_t* w = &wins[i];
                if (w->id == m.id && w->pid == m.from) {
                    dirty_add(win_content_x(w) + m.x, win_content_y(w) + m.y,
                              m.w, m.h);
                    break;
                }
            }
        } else if (m.type == SODA_MSG_WIN_CLOSE) {
            for (int i = 0; i < win_count; i++) {
                if (wins[i].id == m.id && wins[i].pid == m.from) {
                    wm_close_window(i);
                    break;
                }
            }
        }
    }
}

static void wm_check_processes(void) {
    for (int i = 0; i < win_count; ) {
        wm_win_t* w = &wins[i];
        if (!u_proc_alive(w->pid)) {
            int pid = w->pid;
            wm_remove(i);
            u_reap(pid);
            continue;
        }
        i++;
    }
}

static void wm_paint_background(wm_rect_t clip) {
    gui_canvas_t c;
    gui_canvas_init(&c, screen, sw, sh, sw);
    int y0 = clip.y;
    int y1 = clip.y + clip.h;
    for (int y = y0; y < y1; y++) {
        int r = 18 + (8 - 18) * y / (sh > 1 ? sh - 1 : 1);
        int g = 25 + (12 - 25) * y / (sh > 1 ? sh - 1 : 1);
        int b = 45 + (24 - 45) * y / (sh > 1 ? sh - 1 : 1);
        gui_hline(&c, clip.x, y, clip.w, gui_rgb((unsigned int)r,
                 (unsigned int)g, (unsigned int)b));
    }
}

static void wm_draw_panel(wm_rect_t clip) {
    wm_rect_t p = rect_intersect((wm_rect_t){ 0, 0, sw, WM_PANEL_H }, clip);
    if (rect_empty(p)) return;
    gui_canvas_t c;
    gui_canvas_init(&c, screen, sw, sh, sw);
    gui_fill_rect(&c, p.x, p.y, p.w, p.h, gui_rgb(12, 16, 27));
    gui_hline(&c, p.x, WM_PANEL_H - 1, p.w, gui_rgb(40, 58, 86));
    wm_rect_t logo = { 10, 6, 180, 18 };
    if (!rect_empty(rect_intersect(logo, clip))) {
        text_clip(clip, 12, 7, "SODA Desktop", gui_rgb(225, 238, 255),
                  gui_rgb(12, 16, 27), 1);
    }
    soda_rtc_t t;
    if (u_rtc_get(&t) == 0 && t.valid) {
        char clock[10];
        clock[0] = (char)('0' + t.hour / 10);
        clock[1] = (char)('0' + t.hour % 10);
        clock[2] = ':';
        clock[3] = (char)('0' + t.minute / 10);
        clock[4] = (char)('0' + t.minute % 10);
        clock[5] = ':';
        clock[6] = (char)('0' + t.second / 10);
        clock[7] = (char)('0' + t.second % 10);
        clock[8] = 0;
        wm_rect_t cr = { sw - 80, 7, 64, 16 };
        if (!rect_empty(rect_intersect(cr, clip))) {
            text_clip(clip, sw - 80, 7, clock, gui_rgb(180, 205, 235),
                      gui_rgb(12, 16, 27), 1);
        }
    }
}

static void wm_update_clock(void) {
    soda_rtc_t t;
    if (u_rtc_get(&t) == 0 && t.valid && t.second != last_clock_second) {
        last_clock_second = t.second;
        dirty_add(sw - 90, 0, 90, WM_PANEL_H);
    }
}

static void wm_draw_window(wm_win_t* w, wm_rect_t clip) {
    wm_rect_t outer = { w->x, w->y, win_outer_w(w), win_outer_h(w) };
    wm_rect_t vis = rect_intersect(outer, clip);
    if (rect_empty(vis)) return;

    gui_canvas_t c;
    gui_canvas_init(&c, screen, sw, sh, sw);

    wm_rect_t shadow = { w->x + 5, w->y + 5, outer.w, outer.h };
    shadow = rect_intersect(shadow, clip);
    if (!rect_empty(shadow)) {
        gui_fill_rect(&c, shadow.x, shadow.y, shadow.w, shadow.h,
                      gui_rgb(5, 7, 12));
    }

    unsigned int border = w->focus ? gui_rgb(80, 180, 255) : gui_rgb(62, 78, 105);
    wm_rect_t border_r = { w->x, w->y, outer.w, outer.h };
    border_r = rect_intersect(border_r, clip);
    if (!rect_empty(border_r)) {
        gui_fill_rect(&c, border_r.x, border_r.y, border_r.w, border_r.h, border);
    }

    wm_rect_t title = { w->x + 1, w->y + 1, outer.w - 2, WM_TITLE_H - 1 };
    title = rect_intersect(title, clip);
    if (!rect_empty(title)) {
        int top_r = w->focus ? 48 : 36;
        int top_g = w->focus ? 82 : 44;
        int top_b = w->focus ? 132 : 60;
        int bot_r = w->focus ? 30 : 25;
        int bot_g = w->focus ? 50 : 30;
        int bot_b = w->focus ? 86 : 42;
        int denom = WM_TITLE_H - 2;
        if (denom < 1) denom = 1;
        for (int y = title.y; y < title.y + title.h; y++) {
            int rel = y - (w->y + 1);
            if (rel < 0) rel = 0;
            if (rel > denom) rel = denom;
            int r = top_r + (bot_r - top_r) * rel / denom;
            int g = top_g + (bot_g - top_g) * rel / denom;
            int b = top_b + (bot_b - top_b) * rel / denom;
            gui_hline(&c, title.x, y, title.w,
                      gui_rgb((unsigned int)r, (unsigned int)g,
                              (unsigned int)b));
        }
    }
    wm_rect_t title_text = { w->x + 10, w->y + 6, outer.w - 40, 16 };
    if (!rect_empty(rect_intersect(title_text, clip))) {
        text_clip_fg(clip, w->x + 10, w->y + 6, w->title,
                     gui_rgb(230, 240, 255), 1);
    }

    int bx = w->x + outer.w - 20;
    int by = w->y + 4;
    wm_rect_t close_r = { bx, by, 16, 16 };
    close_r = rect_intersect(close_r, clip);
    if (!rect_empty(close_r)) {
        gui_fill_rect(&c, close_r.x, close_r.y, close_r.w, close_r.h,
                      gui_rgb(170, 62, 72));
        text_clip(clip, bx + 5, by + 0, "x", gui_rgb(255, 230, 230),
                  gui_rgb(170, 62, 72), 1);
    }

    wm_rect_t content = { win_content_x(w), win_content_y(w), w->w, w->h };
    wm_rect_t cv = rect_intersect(content, clip);
    if (!rect_empty(cv) && w->pixels) {
        gui_blit(&c, cv.x, cv.y, cv.w, cv.h, w->pixels, w->w,
                 cv.x - content.x, cv.y - content.y);
    }
}

static void wm_draw_cursor(wm_rect_t clip) {
    gui_canvas_t c;
    gui_canvas_init(&c, screen, sw, sh, sw);
    for (int y = 0; y < WM_CURSOR_H; y++) {
        for (int x = 0; x < WM_CURSOR_W; x++) {
            char p = cursor_mask[y][x];
            if (p == '.') continue;
            int px = cursor_x + x;
            int py = cursor_y + y;
            if (px < clip.x || py < clip.y ||
                px >= clip.x + clip.w || py >= clip.y + clip.h) continue;
            gui_pixel(&c, px, py, p == 'X' ? gui_rgb(0, 0, 0) : gui_rgb(255, 255, 255));
        }
    }
}

static void wm_compose_rect(wm_rect_t clip) {
    clip = rect_clip(clip);
    if (rect_empty(clip)) return;
    wm_paint_background(clip);
    for (int i = 0; i < win_count; i++) wm_draw_window(&wins[i], clip);
    wm_draw_panel(clip);
    wm_draw_cursor(clip);
}

static void wm_present(void) {
    int n = dirty_count;
    dirty_count = 0;
    for (int i = 0; i < n; i++) {
        wm_rect_t r = dirty[i];
        wm_compose_rect(r);
        u_fb_present(r.x, r.y, r.w, r.h, screen, (unsigned int)sw * 4u);
    }
}

static void wm_send_mouse(wm_win_t* w, int type, int mx, int my, int buttons) {
    if (!w) return;
    wm_send_event(w, type, 0, mx - win_content_x(w), my - win_content_y(w), buttons);
}

static void wm_input(void) {
    soda_mouse_t m;
    if (u_mouse_get(&m) != 0) return;
    if (m.x != cursor_x || m.y != cursor_y) {
        int ox = cursor_x, oy = cursor_y;
        cursor_x = m.x;
        cursor_y = m.y;
        dirty_add(ox - 1, oy - 1, WM_CURSOR_W + 2, WM_CURSOR_H + 2);
        dirty_add(cursor_x - 1, cursor_y - 1, WM_CURSOR_W + 2, WM_CURSOR_H + 2);

        if (dragging && win_count > 0) {
            wm_win_t* w = &wins[win_count - 1];
            wm_rect_t old = { w->x - 4, w->y - 4, win_outer_w(w) + 12, win_outer_h(w) + 12 };
            int nx = m.x - drag_dx;
            int ny = m.y - drag_dy;
            if (ny < WM_PANEL_H + 2) ny = WM_PANEL_H + 2;
            if (nx < -w->w / 2) nx = -w->w / 2;
            if (nx > sw - 80) nx = sw - 80;
            w->x = nx;
            w->y = ny;
            dirty_add(old.x, old.y, old.w, old.h);
            dirty_add(w->x - 4, w->y - 4, win_outer_w(w) + 12, win_outer_h(w) + 12);
        } else {
            for (int i = win_count - 1; i >= 0; i--) {
                if (win_content_hit(&wins[i], m.x, m.y)) {
                    wm_send_mouse(&wins[i], SODA_EV_MOUSE_MOVE,
                                  m.x, m.y, m.buttons);
                    break;
                }
            }
        }
    }

    int pressed = m.buttons & 1;
    if (pressed != last_buttons) {
        if (pressed) {
            int hit = -1;
            for (int i = win_count - 1; i >= 0; i--) {
                wm_win_t* w = &wins[i];
                if (m.x >= w->x && m.x < w->x + win_outer_w(w) &&
                    m.y >= w->y && m.y < w->y + win_outer_h(w)) {
                    hit = i;
                    break;
                }
            }
            if (hit >= 0) {
                wm_win_t* w = &wins[hit];
                if (win_close_hit(w, m.x, m.y)) {
                    wm_close_window(hit);
                } else {
                    wm_focus(hit);
                    hit = win_count - 1;
                    w = &wins[hit];
                    if (win_text_hit(w, m.x, m.y)) {
                        dragging = 1;
                        drag_dx = m.x - w->x;
                        drag_dy = m.y - w->y;
                    } else if (win_content_hit(w, m.x, m.y)) {
                        wm_send_mouse(w, SODA_EV_MOUSE_DOWN, m.x, m.y, m.buttons);
                    }
                }
            }
        } else {
            if (dragging) {
                dragging = 0;
            } else {
                for (int i = win_count - 1; i >= 0; i--) {
                    if (win_content_hit(&wins[i], m.x, m.y)) {
                        wm_send_mouse(&wins[i], SODA_EV_MOUSE_UP, m.x, m.y, m.buttons);
                        break;
                    }
                }
            }
        }
        last_buttons = pressed;
    }

    for (;;) {
        int key = (int)u_key_poll();
        if (key < 0) break;
        if (key == SODA_KEY_F12) {
            for (int i = 0; i < win_count; i++) {
                soda_msg_t mm;
                for (unsigned int k = 0; k < sizeof(mm); k++) ((unsigned char*)&mm)[k] = 0;
                mm.type = SODA_MSG_WIN_DESTROY;
                mm.id = wins[i].id;
                u_ipc_send(wins[i].pid, &mm, sizeof(mm));
            }
            for (int tries = 0; tries < 50; tries++) {
                int alive = 0;
                for (int i = 0; i < win_count; i++) {
                    if (u_proc_alive(wins[i].pid)) alive++;
                }
                if (!alive) break;
                u_sleep(20);
            }
            for (int i = 0; i < win_count; i++) {
                int pid = wins[i].pid;
                u_shm_release(wins[i].shm_id);
                u_reap(pid);
            }
            if (screen_shm > 0) u_shm_release(screen_shm);
            u_desktop_mode(0);
            u_exit(0);
        }
        wm_win_t* focus = 0;
        for (int i = 0; i < win_count; i++) {
            if (wins[i].focus) { focus = &wins[i]; break; }
        }
        if (focus) wm_send_event(focus, SODA_EV_KEY, key, 0, 0, 0);
    }
}

static void wm_init_screen(void) {
    soda_fb_info_t fi;
    if (u_fb_info(&fi) != 0 || fi.width == 0 || fi.height == 0) u_exit(2);
    sw = (int)fi.width;
    sh = (int)fi.height;
    if (sw > WM_MAX_SCREEN_W) sw = WM_MAX_SCREEN_W;
    if (sh > WM_MAX_SCREEN_H) sh = WM_MAX_SCREEN_H;
    screen_shm = (int)u_shm_create((unsigned long)sw * (unsigned long)sh * 4u);
    if (screen_shm <= 0) u_exit(3);
    screen = (unsigned int*)(SODA_SHM_BASE +
             (unsigned long)(screen_shm - 1) * SODA_SHM_STRIDE);
    cursor_x = sw / 2;
    cursor_y = sh / 2;
    dirty_add(0, 0, sw, sh);
}

int user_main(void) {
    u_desktop_mode(1);
    if (u_wm_register() != 0) u_exit(4);
    wm_init_screen();

    int t1 = (int)u_spawn(SODA_TERM_NAME);
    int t2 = (int)u_spawn(SODA_CLOCK_NAME);
    (void)t1; (void)t2;

    for (;;) {
        wm_handle_ipc();
        wm_check_processes();
        wm_input();
        wm_update_clock();
        wm_present();
        u_sleep(16);
    }
}
