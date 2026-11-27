/* gfx.h - 内核线性帧缓冲 2D 绘图原语 */
#ifndef SODA_GFX_H
#define SODA_GFX_H

#include "types.h"

typedef struct {
    uint32_t* pixels;
    int width;
    int height;
    int stride;
} gfx_surface_t;

gfx_surface_t* gfx_screen(void);
int  gfx_ready(void);
uint32_t gfx_rgb(uint32_t r, uint32_t g, uint32_t b);

void gfx_clear(gfx_surface_t* s, uint32_t color);
void gfx_pixel(gfx_surface_t* s, int x, int y, uint32_t color);
void gfx_fill_rect(gfx_surface_t* s, int x, int y, int w, int h, uint32_t color);
void gfx_hline(gfx_surface_t* s, int x, int y, int w, uint32_t color);
void gfx_vline(gfx_surface_t* s, int x, int y, int h, uint32_t color);
void gfx_line(gfx_surface_t* s, int x0, int y0, int x1, int y1, uint32_t color);
void gfx_rect(gfx_surface_t* s, int x, int y, int w, int h, uint32_t color);
void gfx_circle(gfx_surface_t* s, int cx, int cy, int r, uint32_t color);
void gfx_round_rect(gfx_surface_t* s, int x, int y, int w, int h, int r,
                    uint32_t color);
void gfx_gradient_v(gfx_surface_t* s, int x, int y, int w, int h,
                    uint32_t top, uint32_t bottom);
void gfx_blit(gfx_surface_t* s, int x, int y, int w, int h,
              const uint32_t* src, int src_stride, int src_x, int src_y);
void gfx_blit_alpha(gfx_surface_t* s, int x, int y, int w, int h,
                    const uint32_t* src, int src_stride, int src_x, int src_y,
                    uint32_t alpha);
void gfx_char(gfx_surface_t* s, int x, int y, char c,
              uint32_t fg, uint32_t bg, int scale);
void gfx_text(gfx_surface_t* s, int x, int y, const char* text,
              uint32_t fg, uint32_t bg, int scale);

void gfx_splash(void);

#endif
