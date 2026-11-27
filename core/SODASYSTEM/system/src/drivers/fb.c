/* fb.c - 32 位线性帧缓冲文本控制台与鼠标光标 */
#include "fb.h"
#include "bootinfo.h"
#include "font8x16.h"
#include "kernel.h"
#include "lib.h"
#include "vm.h"

#define FB_MAX_COLS  256
#define FB_MAX_ROWS  64
#define FB_FONT_W    8
#define FB_FONT_H    16
#define FB_CURSOR_W  14
#define FB_CURSOR_H  20
#define FB_MAX_RATE  (FB_MAX_COLS * FB_MAX_ROWS)

static uint8_t* fb_bytes;
static uint32_t fb_width;
static uint32_t fb_height;
static uint32_t fb_pitch;
static uint32_t fb_col_count;
static uint32_t fb_row_count;
static int      fb_available;

static uint8_t  fb_text[FB_MAX_RATE];
static uint32_t fb_row;
static uint32_t fb_col;

static int      cursor_row = -1;
static int      cursor_col = -1;
static uint32_t fg_color = 0x00C8C8C8u;
static uint32_t bg_color = 0x00000000u;

static int      mouse_visible;
static int      mouse_x;
static int      mouse_y;
static uint32_t mouse_saved[FB_CURSOR_W * FB_CURSOR_H];

/* 14x20 箭头光标，逐行保存黑色轮廓与白色填充位图 */
static const uint16_t mouse_outline[FB_CURSOR_H] = {
    0x2000, 0x3000, 0x3800, 0x2C00, 0x2600, 0x2200, 0x2100, 0x2080, 0x2040, 0x2020,
    0x2010, 0x2008, 0x20FC, 0x2040, 0x2640, 0x2F60, 0x3920, 0x31B0, 0x00E0, 0x0040
};

static const uint16_t mouse_fill[FB_CURSOR_H] = {
    0x0000, 0x0000, 0x0000, 0x1000, 0x1800, 0x1C00, 0x1E00, 0x1F00, 0x1F80, 0x1FC0,
    0x1FE0, 0x1FF0, 0x1F00, 0x1F80, 0x1980, 0x1080, 0x00C0, 0x0040, 0x0000, 0x0000
};

static uint32_t* fb_pixel(uint32_t x, uint32_t y) {
    uint8_t* p = fb_bytes + (size_t)y * fb_pitch + (size_t)x * 4;
    return (uint32_t*)p;
}

static void fb_mouse_draw_at(int x, int y);

static void fb_draw_glyph(uint32_t row, uint32_t col, char c,
                          uint32_t fg, uint32_t bg) {
    uint32_t x0 = col * FB_FONT_W;
    uint32_t y0 = row * FB_FONT_H;
    uint8_t ch = (uint8_t)c;
    if (ch >= 128) ch = '?';

    for (uint32_t y = 0; y < FB_FONT_H; y++) {
        uint8_t bits = font8x16[ch][y];
        uint32_t* line = fb_pixel(x0, y0 + y);
        for (uint32_t x = 0; x < FB_FONT_W; x++) {
            line[x] = (bits & (0x80u >> x)) ? fg : bg;
        }
    }
}

static void fb_erase_cursor(void) {
    if (!fb_available || cursor_row < 0 || cursor_col < 0) return;
    uint32_t row = (uint32_t)cursor_row;
    uint32_t col = (uint32_t)cursor_col;
    if (row >= fb_row_count || col >= fb_col_count) return;

    char c = (char)fb_text[row * fb_col_count + col];
    fb_draw_glyph(row, col, c, fg_color, bg_color);
}

static void fb_draw_cursor(void) {
    if (!fb_available || cursor_row < 0 || cursor_col < 0) return;
    uint32_t row = (uint32_t)cursor_row;
    uint32_t col = (uint32_t)cursor_col;
    if (row >= fb_row_count || col >= fb_col_count) return;

    uint32_t* line = fb_pixel(col * FB_FONT_W,
                              row * FB_FONT_H + FB_FONT_H - 2);
    for (uint32_t x = 0; x < FB_FONT_W; x++) line[x] = fg_color;
}

int fb_init(void) {
    fb_available = 0;
    cursor_row = cursor_col = -1;

    const fb_info_t* info = bootinfo_fb();
    if (!info || !info->present) return -1;
    if (info->bpp != 32 || info->phys == 0) return -2;
    if (info->width < 320 || info->height < 200) return -3;
    if (info->pitch < info->width * 4) return -4;

    fb_width  = info->width;
    fb_height = info->height;
    fb_pitch  = info->pitch;
    fb_col_count   = fb_width / FB_FONT_W;
    fb_row_count   = fb_height / FB_FONT_H;
    if (fb_col_count > FB_MAX_COLS) fb_col_count = FB_MAX_COLS;
    if (fb_row_count > FB_MAX_ROWS) fb_row_count = FB_MAX_ROWS;
    if (fb_col_count == 0 || fb_row_count == 0) return -5;

    fb_bytes = (uint8_t*)(uintptr_t)info->phys;

    vm_set_uncached(info->phys, (uint64_t)fb_pitch * fb_height);

    fb_row = 0;
    fb_col = 0;
    fb_available = 1;
    fb_clear();
    return 0;
}

int fb_active(void) {
    return fb_available;
}

uint32_t fb_width_px(void)   { return fb_width; }
uint32_t fb_height_px(void)  { return fb_height; }
uint32_t fb_pitch_bytes(void){ return fb_pitch; }
uint32_t* fb_base(void){ return (uint32_t*)(uintptr_t)fb_bytes; }
uint32_t fb_columns(void)    { return fb_col_count; }
uint32_t fb_rows(void)       { return fb_row_count; }

void fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color) {
    if (!fb_available) return;
    if (x >= fb_width || y >= fb_height) return;
    if (x + w > fb_width)  w = fb_width - x;
    if (y + h > fb_height) h = fb_height - y;

    for (uint32_t row = 0; row < h; row++) {
        uint32_t* line = fb_pixel(x, y + row);
        for (uint32_t col = 0; col < w; col++) line[col] = color;
    }
}

void fb_blit(uint32_t x, uint32_t y, uint32_t w, uint32_t h,
             const uint32_t* pixels, uint32_t stride_bytes) {
    if (!fb_available || !pixels || w == 0 || h == 0) return;
    if (x >= fb_width || y >= fb_height) return;
    if (x + w > fb_width) w = fb_width - x;
    if (y + h > fb_height) h = fb_height - y;

    for (uint32_t row = 0; row < h; row++) {
        const uint8_t* src = (const uint8_t*)pixels + (size_t)row * stride_bytes;
        uint32_t* dst = fb_pixel(x, y + row);
        for (uint32_t col = 0; col < w; col++) {
            dst[col] = ((const uint32_t*)src)[col];
        }
    }
}

void fb_fill(uint32_t color) {
    if (!fb_available) return;
    fb_fill_rect(0, 0, fb_width, fb_height, color);
}

static void fb_scroll(void) {
    int mouse = mouse_visible;
    if (mouse) fb_mouse_hide();

    uint32_t line_bytes = fb_pitch * FB_FONT_H;
    uint8_t* dst = fb_bytes;
    uint8_t* src = fb_bytes + line_bytes;
    size_t bytes = (size_t)fb_pitch * (fb_height - FB_FONT_H);
    memmove(dst, src, bytes);
    memset(fb_bytes + (size_t)fb_pitch * (fb_height - FB_FONT_H), 0, line_bytes);

    memmove(fb_text, fb_text + fb_col_count, (size_t)fb_col_count * (fb_row_count - 1));
    memset(fb_text + (size_t)fb_col_count * (fb_row_count - 1), ' ', fb_col_count);
    fb_row = fb_row_count - 1;

    if (mouse) fb_mouse_draw_at(mouse_x, mouse_y);
}

void fb_clear(void) {
    if (!fb_available) return;
    int mouse = mouse_visible;
    if (mouse) fb_mouse_hide();
    fb_fill(bg_color);
    memset(fb_text, ' ', sizeof(fb_text));
    fb_row = 0;
    fb_col = 0;
    cursor_row = -1;
    cursor_col = -1;
    fb_set_cursor(0, 0);
    if (mouse) fb_mouse_draw_at(mouse_x, mouse_y);
}

void fb_clear_row(size_t row) {
    if (!fb_available || row >= fb_row_count) return;
    int mouse = mouse_visible;
    if (mouse) fb_mouse_hide();
    fb_fill_rect(0, (uint32_t)row * FB_FONT_H,
                 fb_width, FB_FONT_H, bg_color);
    memset(fb_text + (size_t)row * fb_col_count, ' ', fb_col_count);
    if ((uint32_t)row == (uint32_t)cursor_row) {
        cursor_row = -1;
        cursor_col = -1;
    }
    if (mouse) fb_mouse_draw_at(mouse_x, mouse_y);
}

void fb_write_at(size_t row, size_t col, const char* s) {
    if (!fb_available || !s || row >= fb_row_count || col >= fb_col_count) return;

    int mouse = mouse_visible;
    if (mouse) fb_mouse_hide();

    if ((uint32_t)row == (uint32_t)cursor_row) {
        cursor_row = -1;
        cursor_col = -1;
    }

    size_t x = col;
    while (*s && x < fb_col_count) {
        char c = *s++;
        fb_text[row * fb_col_count + x] = (uint8_t)c;
        fb_draw_glyph((uint32_t)row, (uint32_t)x, c, fg_color, bg_color);
        x++;
    }

    if (mouse) fb_mouse_draw_at(mouse_x, mouse_y);
}

void fb_set_cursor(size_t row, size_t col) {
    if (!fb_available || row >= fb_row_count || col >= fb_col_count) return;

    fb_erase_cursor();
    cursor_row = (int)row;
    cursor_col = (int)col;
    fb_draw_cursor();
}

size_t fb_get_row(void) { return fb_row; }
size_t fb_get_col(void) { return fb_col; }

void fb_putchar(char c) {
    if (!fb_available) return;

    int mouse = mouse_visible;
    if (mouse) fb_mouse_hide();

    switch (c) {
        case '\n':
            fb_erase_cursor();
            fb_col = 0;
            fb_row++;
            if (fb_row >= fb_row_count) fb_scroll();
            fb_set_cursor(fb_row, fb_col);
            if (mouse) fb_mouse_draw_at(mouse_x, mouse_y);
            return;
        case '\r':
            fb_erase_cursor();
            fb_col = 0;
            fb_set_cursor(fb_row, fb_col);
            if (mouse) fb_mouse_draw_at(mouse_x, mouse_y);
            return;
        case '\t': {
            uint32_t next = (fb_col + 4u) & ~3u;
            while (fb_col < next && fb_col < fb_col_count) fb_putchar(' ');
            if (mouse) fb_mouse_draw_at(mouse_x, mouse_y);
            return;
        }
        case '\b':
            if (fb_col > 0) {
                fb_erase_cursor();
                fb_col--;
                fb_text[fb_row * fb_col_count + fb_col] = ' ';
                fb_draw_glyph(fb_row, fb_col, ' ', fg_color, bg_color);
                fb_set_cursor(fb_row, fb_col);
            }
            if (mouse) fb_mouse_draw_at(mouse_x, mouse_y);
            return;
    }

    fb_erase_cursor();
    if (fb_col >= fb_col_count) {
        fb_col = 0;
        fb_row++;
        if (fb_row >= fb_row_count) fb_scroll();
    }

    fb_text[fb_row * fb_col_count + fb_col] = (uint8_t)c;
    fb_draw_glyph(fb_row, fb_col, c, fg_color, bg_color);
    fb_col++;
    fb_set_cursor(fb_row, fb_col < fb_col_count ? fb_col : fb_col_count - 1);

    if (mouse) fb_mouse_draw_at(mouse_x, mouse_y);
}

void fb_print_info(void) {
    if (!fb_available) {
        kprintf("FB: not available (VGA text mode)\n");
        return;
    }

    kprintf("FB: %ux%u %u bpp pitch=%u phys=0x%llx\n",
            (unsigned int)fb_width, (unsigned int)fb_height,
            (unsigned int)32, (unsigned int)fb_pitch,
            (unsigned long long)(uintptr_t)fb_bytes);
    kprintf("FB: console %ux%u cells, font 8x16, cursor=%d,%d\n",
            (unsigned int)fb_col_count, (unsigned int)fb_row_count,
            cursor_row, cursor_col);
}

/* ---------- 鼠标光标 ---------- */
static void fb_mouse_draw_at(int x, int y) {
    if (!fb_available) return;

    for (uint32_t row = 0; row < FB_CURSOR_H; row++) {
        for (uint32_t col = 0; col < FB_CURSOR_W; col++) {
            uint32_t* p = fb_pixel((uint32_t)x + col, (uint32_t)y + row);
            mouse_saved[row * FB_CURSOR_W + col] = *p;
        }
    }

    for (uint32_t row = 0; row < FB_CURSOR_H; row++) {
        uint16_t outline = mouse_outline[row];
        uint16_t fill = mouse_fill[row];
        for (uint32_t col = 0; col < FB_CURSOR_W; col++) {
            uint16_t bit = (uint16_t)(1u << (FB_CURSOR_W - 1 - col));
            if (fill & bit) {
                *fb_pixel((uint32_t)x + col, (uint32_t)y + row) = 0x00FFFFFFu;
            } else if (outline & bit) {
                *fb_pixel((uint32_t)x + col, (uint32_t)y + row) = 0x00000000u;
            }
        }
    }
    mouse_visible = 1;
}

void fb_mouse_hide(void) {
    if (!fb_available || !mouse_visible) return;

    for (uint32_t row = 0; row < FB_CURSOR_H; row++) {
        for (uint32_t col = 0; col < FB_CURSOR_W; col++) {
            *fb_pixel((uint32_t)mouse_x + col, (uint32_t)mouse_y + row) =
                mouse_saved[row * FB_CURSOR_W + col];
        }
    }
    mouse_visible = 0;
}

void fb_mouse_move(int x, int y) {
    if (!fb_available) return;

    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if ((uint32_t)x > fb_width - FB_CURSOR_W) x = (int)(fb_width - FB_CURSOR_W);
    if ((uint32_t)y > fb_height - FB_CURSOR_H) y = (int)(fb_height - FB_CURSOR_H);

    fb_mouse_hide();

    mouse_x = x;
    mouse_y = y;
    fb_mouse_draw_at(mouse_x, mouse_y);
}
