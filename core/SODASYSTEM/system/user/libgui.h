/* libgui.h - SODA 用户态图形、窗口与保留模式组件 */
#ifndef SODA_LIBGUI_H
#define SODA_LIBGUI_H

#include "desktop.h"

typedef struct {
    unsigned int* pixels;
    int width;
    int height;
    int stride;
} gui_canvas_t;

unsigned int gui_rgb(unsigned int r, unsigned int g, unsigned int b);
unsigned int gui_blend(unsigned int a, unsigned int b, unsigned int alpha);

void gui_canvas_init(gui_canvas_t* c, unsigned int* pixels,
                     int width, int height, int stride);
void gui_clear(gui_canvas_t* c, unsigned int color);
void gui_pixel(gui_canvas_t* c, int x, int y, unsigned int color);
void gui_fill_rect(gui_canvas_t* c, int x, int y, int w, int h, unsigned int color);
void gui_hline(gui_canvas_t* c, int x, int y, int w, unsigned int color);
void gui_vline(gui_canvas_t* c, int x, int y, int h, unsigned int color);
void gui_line(gui_canvas_t* c, int x0, int y0, int x1, int y1, unsigned int color);
void gui_rect(gui_canvas_t* c, int x, int y, int w, int h, unsigned int color);
void gui_round_rect(gui_canvas_t* c, int x, int y, int w, int h, int r,
                    unsigned int color);
void gui_circle(gui_canvas_t* c, int cx, int cy, int r, unsigned int color);
void gui_gradient_v(gui_canvas_t* c, int x, int y, int w, int h,
                    unsigned int top, unsigned int bottom);
void gui_blit(gui_canvas_t* c, int x, int y, int w, int h,
              const unsigned int* src, int src_stride, int sx, int sy);
void gui_draw_icon(gui_canvas_t* c, int x, int y, int size,
                   const unsigned int* icon);
void gui_char(gui_canvas_t* c, int x, int y, char ch,
              unsigned int fg, unsigned int bg, int scale);
void gui_text(gui_canvas_t* c, int x, int y, const char* text,
              unsigned int fg, unsigned int bg, int scale);
int  gui_text_width(const char* text, int scale);

/* 即时模式命令缓冲 */
#define GUI_CMD_MAX 128
#define GUI_CMD_FILL  1
#define GUI_CMD_TEXT  2
#define GUI_CMD_LINE  3

typedef struct {
    int type;
    int x, y, w, h;
    unsigned int color;
    char text[40];
} gui_cmd_t;

typedef struct {
    gui_canvas_t* canvas;
    gui_cmd_t cmds[GUI_CMD_MAX];
    int count;
} gui_cmd_buffer_t;

void gui_cmd_begin(gui_cmd_buffer_t* cb, gui_canvas_t* c);
void gui_cmd_fill(gui_cmd_buffer_t* cb, int x, int y, int w, int h,
                  unsigned int color);
void gui_cmd_text(gui_cmd_buffer_t* cb, int x, int y, const char* text,
                  unsigned int color);
void gui_cmd_line(gui_cmd_buffer_t* cb, int x0, int y0, int x1, int y1,
                  unsigned int color);
void gui_cmd_flush(gui_cmd_buffer_t* cb);

/* 保留模式组件 */
#define GUI_WIDGET_LABEL  1
#define GUI_WIDGET_BUTTON 2
#define GUI_WIDGET_FIELD  3

struct gui_widget;
typedef void (*gui_widget_cb_t)(struct gui_widget* w);

typedef struct gui_widget {
    int type;
    int x, y, w, h;
    const char* text;
    int focused;
    int pressed;
    int enabled;
    gui_widget_cb_t on_click;
} gui_widget_t;

void gui_widget_render(gui_widget_t* w, gui_canvas_t* c);
int  gui_widget_hit(gui_widget_t* w, int x, int y);
int  gui_widget_event(gui_widget_t* w, int type, int mx, int my, int buttons);
void gui_widget_focus(gui_widget_t* w, int focused);

/* 窗口客户端 */
typedef struct {
    int id;
    int shm_id;
    int width;
    int height;
    int wm_pid;
    gui_canvas_t canvas;
} gui_window_t;

typedef struct {
    int type;
    int key;
    int x;
    int y;
    int buttons;
    int window_id;
} gui_event_t;

int  gui_window_create(gui_window_t* win, int width, int height, const char* title);
void gui_window_dirty(gui_window_t* win, int x, int y, int w, int h);
int  gui_window_poll(gui_window_t* win, gui_event_t* ev);
void gui_window_close(gui_window_t* win);

#endif
