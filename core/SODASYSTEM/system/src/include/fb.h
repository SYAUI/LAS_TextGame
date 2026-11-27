/* fb.h - VBE 线性帧缓冲文本控制台 */
#ifndef SODA_FB_H
#define SODA_FB_H

#include "types.h"

int  fb_init(void);
int  fb_active(void);

uint32_t fb_width_px(void);
uint32_t fb_height_px(void);
uint32_t fb_pitch_bytes(void);
uint32_t* fb_base(void);
uint32_t fb_columns(void);
uint32_t fb_rows(void);

void fb_putchar(char c);
void fb_clear(void);
void fb_clear_row(size_t row);
void fb_write_at(size_t row, size_t col, const char* s);
void fb_set_cursor(size_t row, size_t col);
size_t fb_get_row(void);
size_t fb_get_col(void);

void fb_fill(uint32_t color);
void fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color);
void fb_blit(uint32_t x, uint32_t y, uint32_t w, uint32_t h,
             const uint32_t* pixels, uint32_t stride_bytes);
void fb_print_info(void);

void fb_mouse_move(int x, int y);
void fb_mouse_hide(void);

#endif
