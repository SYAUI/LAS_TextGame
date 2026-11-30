/* libgui.c - 用户态 Canvas、命令缓冲、组件与窗口客户端 */
#include "libgui.h"
#include "lib.h"
#include "font8x16.h"

static int gui_clip(gui_canvas_t* c, int* x, int* y, int* w, int* h) {
    if (!c || !c->pixels || !x || !y || !w || !h) return 0;
    if (*w <= 0 || *h <= 0) return 0;
    if (*x < 0) { *w += *x; *x = 0; }
    if (*y < 0) { *h += *y; *y = 0; }
    if (*x + *w > c->width) *w = c->width - *x;
    if (*y + *h > c->height) *h = c->height - *y;
    return *w > 0 && *h > 0;
}

unsigned int gui_rgb(unsigned int r, unsigned int g, unsigned int b) {
    return (r & 0xFFu) | ((g & 0xFFu) << 8) | ((b & 0xFFu) << 16);
}

unsigned int gui_blend(unsigned int a, unsigned int b, unsigned int alpha) {
    if (alpha > 255) alpha = 255;
    unsigned int inv = 255 - alpha;
    unsigned int r = ((a & 0xFF) * alpha + (b & 0xFF) * inv) / 255;
    unsigned int g = (((a >> 8) & 0xFF) * alpha + ((b >> 8) & 0xFF) * inv) / 255;
    unsigned int bl = (((a >> 16) & 0xFF) * alpha + ((b >> 16) & 0xFF) * inv) / 255;
    return gui_rgb(r, g, bl);
}

void gui_canvas_init(gui_canvas_t* c, unsigned int* pixels,
                     int width, int height, int stride) {
    if (!c) return;
    c->pixels = pixels;
    c->width = width;
    c->height = height;
    c->stride = stride;
}

void gui_clear(gui_canvas_t* c, unsigned int color) {
    gui_fill_rect(c, 0, 0, c ? c->width : 0, c ? c->height : 0, color);
}

void gui_pixel(gui_canvas_t* c, int x, int y, unsigned int color) {
    if (!c || x < 0 || y < 0 || x >= c->width || y >= c->height) return;
    c->pixels[(unsigned long)y * (unsigned long)c->stride + (unsigned long)x] = color;
}

void gui_fill_rect(gui_canvas_t* c, int x, int y, int w, int h, unsigned int color) {
    if (!gui_clip(c, &x, &y, &w, &h)) return;
    for (int row = 0; row < h; row++) {
        unsigned int* dst = c->pixels + (unsigned long)(y + row) * (unsigned long)c->stride + (unsigned long)x;
        for (int col = 0; col < w; col++) dst[col] = color;
    }
}

void gui_hline(gui_canvas_t* c, int x, int y, int w, unsigned int color) {
    gui_fill_rect(c, x, y, w, 1, color);
}

void gui_vline(gui_canvas_t* c, int x, int y, int h, unsigned int color) {
    gui_fill_rect(c, x, y, 1, h, color);
}

void gui_line(gui_canvas_t* c, int x0, int y0, int x1, int y1, unsigned int color) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        gui_pixel(c, x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void gui_rect(gui_canvas_t* c, int x, int y, int w, int h, unsigned int color) {
    if (w <= 0 || h <= 0) return;
    gui_hline(c, x, y, w, color);
    gui_hline(c, x, y + h - 1, w, color);
    gui_vline(c, x, y, h, color);
    gui_vline(c, x + w - 1, y, h, color);
}

void gui_circle(gui_canvas_t* c, int cx, int cy, int r, unsigned int color) {
    if (r <= 0) return;
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        gui_pixel(c, cx + x, cy + y, color);
        gui_pixel(c, cx + y, cy + x, color);
        gui_pixel(c, cx - y, cy + x, color);
        gui_pixel(c, cx - x, cy + y, color);
        gui_pixel(c, cx - x, cy - y, color);
        gui_pixel(c, cx - y, cy - x, color);
        gui_pixel(c, cx + y, cy - x, color);
        gui_pixel(c, cx + x, cy - y, color);
        y++;
        if (err < 0) err += 2 * y + 1;
        else { x--; err += 2 * (y - x) + 1; }
    }
}

void gui_round_rect(gui_canvas_t* c, int x, int y, int w, int h, int r,
                    unsigned int color) {
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    gui_fill_rect(c, x + r, y, w - 2 * r, h, color);
    gui_fill_rect(c, x, y + r, r, h - 2 * r, color);
    gui_fill_rect(c, x + w - r, y + r, r, h - 2 * r, color);
    for (int i = 0; i < r; i++) {
        int yy = r - i;
        int span = r * r - yy * yy;
        int dx = 0;
        while ((dx + 1) * (dx + 1) <= span) dx++;
        gui_hline(c, x + r - dx, y + i, dx, color);
        gui_hline(c, x + w - r, y + i, dx, color);
        gui_hline(c, x + r - dx, y + h - 1 - i, dx, color);
        gui_hline(c, x + w - r, y + h - 1 - i, dx, color);
    }
}

void gui_gradient_v(gui_canvas_t* c, int x, int y, int w, int h,
                    unsigned int top, unsigned int bottom) {
    if (h <= 0) return;
    int tr = (int)(top & 0xFF), tg = (int)((top >> 8) & 0xFF), tb = (int)((top >> 16) & 0xFF);
    int br = (int)(bottom & 0xFF), bg = (int)((bottom >> 8) & 0xFF), bb = (int)((bottom >> 16) & 0xFF);
    for (int i = 0; i < h; i++) {
        int r = tr + (br - tr) * i / (h > 1 ? h - 1 : 1);
        int g = tg + (bg - tg) * i / (h > 1 ? h - 1 : 1);
        int b = tb + (bb - tb) * i / (h > 1 ? h - 1 : 1);
        gui_hline(c, x, y + i, w, gui_rgb((unsigned int)r, (unsigned int)g, (unsigned int)b));
    }
}

void gui_blit(gui_canvas_t* c, int x, int y, int w, int h,
              const unsigned int* src, int src_stride, int sx, int sy) {
    if (!c || !src || w <= 0 || h <= 0) return;
    int dx = x, dy = y, dw = w, dh = h;
    if (!gui_clip(c, &dx, &dy, &dw, &dh)) return;
    int ox = sx + (dx - x);
    int oy = sy + (dy - y);
    for (int row = 0; row < dh; row++) {
        const unsigned int* sr = src + (unsigned long)(oy + row) * (unsigned long)src_stride + (unsigned long)ox;
        unsigned int* dr = c->pixels + (unsigned long)(dy + row) * (unsigned long)c->stride + (unsigned long)dx;
        for (int col = 0; col < dw; col++) dr[col] = sr[col];
    }
}

void gui_draw_icon(gui_canvas_t* c, int x, int y, int size,
                   const unsigned int* icon) {
    if (!c || !icon || size <= 0) return;
    for (int dy = 0; dy < size; dy++) {
        int sy = dy * 32 / size;
        for (int dx = 0; dx < size; dx++) {
            int sx = dx * 32 / size;
            unsigned int p = icon[sy * 32 + sx];
            unsigned int a = p >> 24;
            if (a == 0) continue;
            unsigned int color = p & 0x00FFFFFFu;
            int px = x + dx;
            int py = y + dy;
            if (px < 0 || py < 0 || px >= c->width || py >= c->height) continue;
            unsigned int* dst = &c->pixels[(unsigned long)py * (unsigned long)c->stride + (unsigned long)px];
            if (a == 255) *dst = color;
            else *dst = gui_blend(color, *dst, a);
        }
    }
}

void gui_char(gui_canvas_t* c, int x, int y, char ch,
              unsigned int fg, unsigned int bg, int scale) {
    if (!c) return;
    unsigned char uc = (unsigned char)ch;
    if (uc >= 128) uc = '?';
    if (scale < 1) scale = 1;
    for (int row = 0; row < 16; row++) {
        unsigned char bits = font8x16[uc][row];
        for (int col = 0; col < 8; col++) {
            unsigned int color = (bits & (0x80u >> col)) ? fg : bg;
            if (scale == 1) gui_pixel(c, x + col, y + row, color);
            else gui_fill_rect(c, x + col * scale, y + row * scale, scale, scale, color);
        }
    }
}

void gui_text(gui_canvas_t* c, int x, int y, const char* text,
              unsigned int fg, unsigned int bg, int scale) {
    if (!c || !text) return;
    if (scale < 1) scale = 1;
    int cx = x;
    for (const char* p = text; *p; p++) {
        if (*p == '\n') { y += 16 * scale; cx = x; continue; }
        gui_char(c, cx, y, *p, fg, bg, scale);
        cx += 8 * scale;
    }
}

int gui_text_width(const char* text, int scale) {
    if (!text) return 0;
    if (scale < 1) scale = 1;
    int n = 0;
    while (text[n]) n++;
    return n * 8 * scale;
}

/* ---------- 即时模式命令缓冲 ---------- */
void gui_cmd_begin(gui_cmd_buffer_t* cb, gui_canvas_t* c) {
    if (!cb) return;
    cb->canvas = c;
    cb->count = 0;
}

void gui_cmd_fill(gui_cmd_buffer_t* cb, int x, int y, int w, int h,
                  unsigned int color) {
    if (!cb || cb->count >= GUI_CMD_MAX) return;
    gui_cmd_t* c = &cb->cmds[cb->count++];
    c->type = GUI_CMD_FILL;
    c->x = x; c->y = y; c->w = w; c->h = h;
    c->color = color;
}

void gui_cmd_text(gui_cmd_buffer_t* cb, int x, int y, const char* text,
                  unsigned int color) {
    if (!cb || cb->count >= GUI_CMD_MAX) return;
    gui_cmd_t* c = &cb->cmds[cb->count++];
    c->type = GUI_CMD_TEXT;
    c->x = x; c->y = y; c->color = color;
    int i = 0;
    if (text) while (text[i] && i < 39) { c->text[i] = text[i]; i++; }
    c->text[i] = 0;
}

void gui_cmd_line(gui_cmd_buffer_t* cb, int x0, int y0, int x1, int y1,
                  unsigned int color) {
    if (!cb || cb->count >= GUI_CMD_MAX) return;
    gui_cmd_t* c = &cb->cmds[cb->count++];
    c->type = GUI_CMD_LINE;
    c->x = x0; c->y = y0; c->w = x1; c->h = y1;
    c->color = color;
}

void gui_cmd_flush(gui_cmd_buffer_t* cb) {
    if (!cb || !cb->canvas) return;
    for (int i = 0; i < cb->count; i++) {
        gui_cmd_t* c = &cb->cmds[i];
        if (c->type == GUI_CMD_FILL) {
            gui_fill_rect(cb->canvas, c->x, c->y, c->w, c->h, c->color);
        } else if (c->type == GUI_CMD_TEXT) {
            gui_text(cb->canvas, c->x, c->y, c->text, c->color,
                     gui_rgb(0, 0, 0), 1);
        } else if (c->type == GUI_CMD_LINE) {
            gui_line(cb->canvas, c->x, c->y, c->w, c->h, c->color);
        }
    }
}

/* ---------- 保留模式组件 ---------- */
void gui_widget_render(gui_widget_t* w, gui_canvas_t* c) {
    if (!w || !c) return;
    if (!w->enabled) {
        gui_text(c, w->x + 6, w->y + 6, w->text ? w->text : "",
                 gui_rgb(90, 90, 100), gui_rgb(30, 30, 36), 1);
        return;
    }
    if (w->type == GUI_WIDGET_BUTTON) {
        unsigned int bg = w->pressed ? gui_rgb(50, 120, 210) : gui_rgb(45, 62, 92);
        gui_round_rect(c, w->x, w->y, w->w, w->h, 6, bg);
        gui_rect(c, w->x, w->y, w->w, w->h,
                 w->focused ? gui_rgb(90, 190, 255) : gui_rgb(80, 100, 135));
        int tw = gui_text_width(w->text ? w->text : "", 1);
        gui_text(c, w->x + (w->w - tw) / 2, w->y + (w->h - 16) / 2,
                 w->text ? w->text : "", gui_rgb(235, 242, 255), bg, 1);
    } else if (w->type == GUI_WIDGET_FIELD) {
        gui_fill_rect(c, w->x, w->y, w->w, w->h, gui_rgb(18, 22, 32));
        gui_rect(c, w->x, w->y, w->w, w->h,
                 w->focused ? gui_rgb(90, 190, 255) : gui_rgb(75, 90, 118));
        gui_text(c, w->x + 6, w->y + (w->h - 16) / 2, w->text ? w->text : "",
                 gui_rgb(225, 235, 250), gui_rgb(18, 22, 32), 1);
    } else {
        gui_text(c, w->x, w->y, w->text ? w->text : "",
                 gui_rgb(210, 220, 238), gui_rgb(0, 0, 0), 1);
    }
}

int gui_widget_hit(gui_widget_t* w, int x, int y) {
    if (!w || !w->enabled) return 0;
    return x >= w->x && x < w->x + w->w && y >= w->y && y < w->y + w->h;
}

int gui_widget_event(gui_widget_t* w, int type, int mx, int my, int buttons) {
    (void)buttons;
    if (!w || !w->enabled) return 0;
    if (type == SODA_EV_MOUSE_DOWN) {
        if (gui_widget_hit(w, mx, my)) {
            w->pressed = 1;
            w->focused = 1;
            return 1;
        }
    } else if (type == SODA_EV_MOUSE_UP) {
        if (w->pressed && gui_widget_hit(w, mx, my)) {
            w->pressed = 0;
            if (w->on_click) w->on_click(w);
            return 1;
        }
        w->pressed = 0;
    }
    return 0;
}

void gui_widget_focus(gui_widget_t* w, int focused) {
    if (w) w->focused = focused;
}

/* ---------- 窗口客户端 ---------- */
int gui_window_create(gui_window_t* win, int width, int height, const char* title) {
    if (!win || width <= 0 || height <= 0) return -1;
    win->id = 0;
    win->shm_id = 0;
    win->width = width;
    win->height = height;
    win->wm_pid = 0;

    for (int i = 0; i < 200; i++) {
        win->wm_pid = (int)u_wm_pid();
        if (win->wm_pid > 0) break;
        u_sleep(10);
    }
    if (win->wm_pid <= 0) return -1;

    soda_msg_t msg;
    for (unsigned int i = 0; i < sizeof(msg); i++) ((unsigned char*)&msg)[i] = 0;
    msg.type = SODA_MSG_WIN_CREATE;
    msg.a = width;
    msg.b = height;
    if (title) {
        int i = 0;
        while (title[i] && i < 31) { msg.text[i] = title[i]; i++; }
        msg.text[i] = 0;
    }
    if (u_ipc_send(win->wm_pid, &msg, sizeof(msg)) != 0) return -1;

    for (int tries = 0; tries < 600; tries++) {
        soda_msg_t in;
        if (u_ipc_recv(&in, sizeof(in)) == 1) {
            if (in.type == SODA_MSG_WIN_CREATED && in.from == win->wm_pid) {
                win->id = in.id;
                win->shm_id = in.a;
                win->width = in.b;
                win->height = in.c;
                long addr = u_shm_map(win->shm_id);
                if (addr < 0) return -1;
                gui_canvas_init(&win->canvas, (unsigned int*)addr,
                                win->width, win->height, win->width);
                return 0;
            }
            if (in.type == SODA_MSG_WIN_DESTROY) return -1;
        }
        u_sleep(5);
    }
    return -1;
}

void gui_window_dirty(gui_window_t* win, int x, int y, int w, int h) {
    if (!win || win->id <= 0 || w <= 0 || h <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > win->width) w = win->width - x;
    if (y + h > win->height) h = win->height - y;
    if (w <= 0 || h <= 0) return;

    soda_msg_t msg;
    for (unsigned int i = 0; i < sizeof(msg); i++) ((unsigned char*)&msg)[i] = 0;
    msg.type = SODA_MSG_WIN_DIRTY;
    msg.id = win->id;
    msg.x = x; msg.y = y; msg.w = w; msg.h = h;
    u_ipc_send(win->wm_pid, &msg, sizeof(msg));
}

int gui_window_poll(gui_window_t* win, gui_event_t* ev) {
    if (!win || !ev) return 0;
    soda_msg_t in;
    if (u_ipc_recv(&in, sizeof(in)) != 1) return 0;

    if (in.type == SODA_MSG_WIN_EVENT && in.id == win->id) {
        ev->type = in.a;
        ev->key = in.b;
        ev->x = in.x;
        ev->y = in.y;
        ev->buttons = in.c;
        ev->window_id = in.id;
        return 1;
    }
    if (in.type == SODA_MSG_WIN_DESTROY && in.id == win->id) {
        ev->type = SODA_EV_CLOSE;
        ev->key = 0;
        ev->x = ev->y = 0;
        ev->buttons = 0;
        ev->window_id = in.id;
        return 1;
    }
    return 0;
}

void gui_window_close(gui_window_t* win) {
    if (!win || win->id <= 0) return;
    soda_msg_t msg;
    for (unsigned int i = 0; i < sizeof(msg); i++) ((unsigned char*)&msg)[i] = 0;
    msg.type = SODA_MSG_WIN_CLOSE;
    msg.id = win->id;
    u_ipc_send(win->wm_pid, &msg, sizeof(msg));
}
