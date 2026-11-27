/* gfx.c - 零动态分配的内核帧缓冲 2D 绘图原语 */
#include "gfx.h"
#include "fb.h"
#include "font8x16.h"
#include "lib.h"

static gfx_surface_t screen;
static int screen_ready;

static int clip_rect(gfx_surface_t* s, int* x, int* y, int* w, int* h) {
    if (!s || !s->pixels || !x || !y || !w || !h) return 0;
    if (*w <= 0 || *h <= 0) return 0;
    if (*x < 0) { *w += *x; *x = 0; }
    if (*y < 0) { *h += *y; *y = 0; }
    if (*x + *w > s->width) *w = s->width - *x;
    if (*y + *h > s->height) *h = s->height - *y;
    return *w > 0 && *h > 0;
}

gfx_surface_t* gfx_screen(void) {
    if (!screen_ready && fb_active()) {
        screen.pixels = fb_base();
        screen.width = (int)fb_width_px();
        screen.height = (int)fb_height_px();
        screen.stride = (int)(fb_pitch_bytes() / 4);
        screen_ready = screen.pixels != 0;
    }
    return screen_ready ? &screen : 0;
}

int gfx_ready(void) {
    return gfx_screen() != 0;
}

uint32_t gfx_rgb(uint32_t r, uint32_t g, uint32_t b) {
    return (r & 0xFFu) | ((g & 0xFFu) << 8) | ((b & 0xFFu) << 16);
}

void gfx_clear(gfx_surface_t* s, uint32_t color) {
    if (!s) return;
    for (int y = 0; y < s->height; y++) {
        uint32_t* row = s->pixels + (size_t)y * (size_t)s->stride;
        for (int x = 0; x < s->width; x++) row[x] = color;
    }
}

void gfx_pixel(gfx_surface_t* s, int x, int y, uint32_t color) {
    if (!s || x < 0 || y < 0 || x >= s->width || y >= s->height) return;
    s->pixels[(size_t)y * (size_t)s->stride + (size_t)x] = color;
}

void gfx_fill_rect(gfx_surface_t* s, int x, int y, int w, int h, uint32_t color) {
    if (!clip_rect(s, &x, &y, &w, &h)) return;
    for (int row = 0; row < h; row++) {
        uint32_t* dst = s->pixels + (size_t)(y + row) * (size_t)s->stride + (size_t)x;
        for (int col = 0; col < w; col++) dst[col] = color;
    }
}

void gfx_hline(gfx_surface_t* s, int x, int y, int w, uint32_t color) {
    gfx_fill_rect(s, x, y, w, 1, color);
}

void gfx_vline(gfx_surface_t* s, int x, int y, int h, uint32_t color) {
    gfx_fill_rect(s, x, y, 1, h, color);
}

void gfx_line(gfx_surface_t* s, int x0, int y0, int x1, int y1, uint32_t color) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        gfx_pixel(s, x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void gfx_rect(gfx_surface_t* s, int x, int y, int w, int h, uint32_t color) {
    if (w <= 0 || h <= 0) return;
    gfx_hline(s, x, y, w, color);
    gfx_hline(s, x, y + h - 1, w, color);
    gfx_vline(s, x, y, h, color);
    gfx_vline(s, x + w - 1, y, h, color);
}

void gfx_circle(gfx_surface_t* s, int cx, int cy, int r, uint32_t color) {
    if (r <= 0) return;
    int x = r;
    int y = 0;
    int err = 1 - r;
    while (x >= y) {
        gfx_pixel(s, cx + x, cy + y, color);
        gfx_pixel(s, cx + y, cy + x, color);
        gfx_pixel(s, cx - y, cy + x, color);
        gfx_pixel(s, cx - x, cy + y, color);
        gfx_pixel(s, cx - x, cy - y, color);
        gfx_pixel(s, cx - y, cy - x, color);
        gfx_pixel(s, cx + y, cy - x, color);
        gfx_pixel(s, cx + x, cy - y, color);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

void gfx_round_rect(gfx_surface_t* s, int x, int y, int w, int h, int r,
                    uint32_t color) {
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    gfx_fill_rect(s, x + r, y, w - 2 * r, h, color);
    gfx_fill_rect(s, x, y + r, r, h - 2 * r, color);
    gfx_fill_rect(s, x + w - r, y + r, r, h - 2 * r, color);
    for (int i = 0; i < r; i++) {
        int dy = r - i;
        int dx2 = r * r - dy * dy;
        int dx = 0;
        while ((dx + 1) * (dx + 1) <= dx2) dx++;
        gfx_hline(s, x + r - dx, y + i, dx, color);
        gfx_hline(s, x + w - r, y + i, dx, color);
        gfx_hline(s, x + r - dx, y + h - 1 - i, dx, color);
        gfx_hline(s, x + w - r, y + h - 1 - i, dx, color);
    }
}

void gfx_gradient_v(gfx_surface_t* s, int x, int y, int w, int h,
                    uint32_t top, uint32_t bottom) {
    if (h <= 0) return;
    int tr = (int)(top & 0xFF), tg = (int)((top >> 8) & 0xFF), tb = (int)((top >> 16) & 0xFF);
    int br = (int)(bottom & 0xFF), bg = (int)((bottom >> 8) & 0xFF), bb = (int)((bottom >> 16) & 0xFF);
    for (int i = 0; i < h; i++) {
        int r = tr + (br - tr) * i / (h > 1 ? h - 1 : 1);
        int g = tg + (bg - tg) * i / (h > 1 ? h - 1 : 1);
        int b = tb + (bb - tb) * i / (h > 1 ? h - 1 : 1);
        gfx_hline(s, x, y + i, w, gfx_rgb((uint32_t)r, (uint32_t)g, (uint32_t)b));
    }
}

void gfx_blit(gfx_surface_t* s, int x, int y, int w, int h,
              const uint32_t* src, int src_stride, int src_x, int src_y) {
    if (!s || !src || w <= 0 || h <= 0) return;
    int dx = x, dy = y, dw = w, dh = h;
    if (!clip_rect(s, &dx, &dy, &dw, &dh)) return;
    int sx = src_x + (dx - x);
    int sy = src_y + (dy - y);
    for (int row = 0; row < dh; row++) {
        const uint32_t* sr = src + (size_t)(sy + row) * (size_t)src_stride + (size_t)sx;
        uint32_t* dr = s->pixels + (size_t)(dy + row) * (size_t)s->stride + (size_t)dx;
        for (int col = 0; col < dw; col++) dr[col] = sr[col];
    }
}

void gfx_blit_alpha(gfx_surface_t* s, int x, int y, int w, int h,
                    const uint32_t* src, int src_stride, int src_x, int src_y,
                    uint32_t alpha) {
    if (!s || !src || w <= 0 || h <= 0) return;
    if (alpha > 255) alpha = 255;
    int dx = x, dy = y, dw = w, dh = h;
    if (!clip_rect(s, &dx, &dy, &dw, &dh)) return;
    int sx = src_x + (dx - x);
    int sy = src_y + (dy - y);
    for (int row = 0; row < dh; row++) {
        const uint32_t* sr = src + (size_t)(sy + row) * (size_t)src_stride + (size_t)sx;
        uint32_t* dr = s->pixels + (size_t)(dy + row) * (size_t)s->stride + (size_t)dx;
        for (int col = 0; col < dw; col++) {
            uint32_t a = alpha, b = 255 - alpha;
            uint32_t r = ((sr[col] & 0xFF) * a + (dr[col] & 0xFF) * b) / 255;
            uint32_t g = (((sr[col] >> 8) & 0xFF) * a + ((dr[col] >> 8) & 0xFF) * b) / 255;
            uint32_t bl = (((sr[col] >> 16) & 0xFF) * a + ((dr[col] >> 16) & 0xFF) * b) / 255;
            dr[col] = gfx_rgb(r, g, bl);
        }
    }
}

void gfx_char(gfx_surface_t* s, int x, int y, char c,
              uint32_t fg, uint32_t bg, int scale) {
    if (!s) return;
    unsigned char ch = (unsigned char)c;
    if (ch >= 128) ch = '?';
    if (scale < 1) scale = 1;
    for (int row = 0; row < 16; row++) {
        unsigned char bits = font8x16[ch][row];
        for (int col = 0; col < 8; col++) {
            uint32_t color = (bits & (0x80u >> col)) ? fg : bg;
            if (scale == 1) {
                gfx_pixel(s, x + col, y + row, color);
            } else {
                gfx_fill_rect(s, x + col * scale, y + row * scale,
                              scale, scale, color);
            }
        }
    }
}

void gfx_text(gfx_surface_t* s, int x, int y, const char* text,
              uint32_t fg, uint32_t bg, int scale) {
    if (!s || !text) return;
    if (scale < 1) scale = 1;
    int cx = x;
    for (const char* p = text; *p; p++) {
        if (*p == '\n') {
            y += 16 * scale;
            cx = x;
            continue;
        }
        gfx_char(s, cx, y, *p, fg, bg, scale);
        cx += 8 * scale;
    }
}

void gfx_splash(void) {
    gfx_surface_t* s = gfx_screen();
    if (!s) return;
    gfx_gradient_v(s, 0, 0, s->width, s->height,
                   gfx_rgb(18, 25, 45), gfx_rgb(8, 12, 24));
    int x = s->width / 2 - 230;
    int y = s->height / 2 - 90;
    gfx_round_rect(s, x, y, 460, 180, 18, gfx_rgb(28, 38, 62));
    gfx_rect(s, x, y, 460, 180, gfx_rgb(64, 90, 140));
    gfx_text(s, x + 40, y + 36, "SODA Desktop", gfx_rgb(235, 242, 255),
             gfx_rgb(28, 38, 62), 3);
    gfx_text(s, x + 42, y + 105, "starting window manager ...",
             gfx_rgb(150, 180, 220), gfx_rgb(28, 38, 62), 1);
    gfx_fill_rect(s, x + 42, y + 140, 376, 6, gfx_rgb(40, 54, 82));
    gfx_fill_rect(s, x + 42, y + 140, 230, 6, gfx_rgb(80, 180, 255));
}
