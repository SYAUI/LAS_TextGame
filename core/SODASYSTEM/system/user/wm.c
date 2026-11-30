/* wm.c - SODA 用户态窗口管理器与脏矩形合成器 */
#include "lib.h"
#include "libgui.h"
#include "desktop.h"
#include "font8x16.h"
#include "icons.h"

#define WM_MAX_WINS    9
#define WM_MAX_ICONS   12
#define WM_TITLE_H     22
#define WM_BORDER      2
#define WM_TASKBAR_H   34
#define WM_DESKTOP_TOP 8
#define WM_MAX_DIRTY   24
#define WM_CURSOR_W    12
#define WM_CURSOR_H    18
#define WM_MAX_SCREEN_W 1024
#define WM_MAX_SCREEN_H 768

#define WM_ICON_FILES  1
#define WM_ICON_TERM   2
#define WM_ICON_CLOCK  3
#define WM_ICON_SEF    4

typedef struct {
    int used;
    int type;
    const char* label;
    const char* path;
    int x, y;
    int selected;
    int special;
} wm_icon_t;

static wm_icon_t desk_icons[WM_MAX_ICONS] = {
    { 1, WM_ICON_FILES, "My Computer",  "/",         16, 20, 0, 1 },
    { 1, WM_ICON_FILES, "My Documents", "/DOCS",     16, 92, 0, 1 },
    { 1, WM_ICON_TERM,  "Terminal",     "",          16, 164, 0, 1 },
    { 1, WM_ICON_CLOCK, "Clock",        "",          16, 236, 0, 1 },
    { 1, WM_ICON_SEF,   "SEF Clock",    "/CLOCK.SEF",16, 308, 0, 1 },
    { 1, WM_ICON_FILES, "Files",        "/",         16, 380, 0, 1 },
};

static int last_buttons;
static int desktop_drag = -1;
static int desktop_drag_dx, desktop_drag_dy;
static unsigned long last_icon_click_ms;
static int last_icon_click = -1;
static int bg_style;

#define WM_MENU_NONE    0
#define WM_MENU_START   1
#define WM_MENU_DESKTOP 2
#define WM_MENU_ICON    3
#define WM_MENU_ITEMS   12

static int menu_kind;
static int menu_x, menu_y, menu_w, menu_h, menu_count;
static int menu_icon_index;
static char desktop_clip[256];
static int desktop_clip_cut;

#define WM_DLG_NONE    0
#define WM_DLG_RENAME  1
#define WM_DLG_DELETE  2
#define WM_DLG_PROPS   3
#define WM_DLG_MESSAGE 4

static int wm_dlg_kind;
static int wm_dlg_icon;
static int wm_dlg_select_all;
static char wm_dlg_title[64];
static char wm_dlg_text[256];
static char wm_dlg_input[64];
static int about_open;
static const char* menu_items[WM_MENU_ITEMS];
static int menu_actions[WM_MENU_ITEMS];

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
    int hidden;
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

static int taskbar_y(void);
static void wm_close_desktop(int shutdown);
static void wm_dialog_open(int kind, int icon, const char* title,
                           const char* text);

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

static int win_min_hit(wm_win_t* w, int x, int y) {
    int bx = w->x + win_outer_w(w) - 46;
    int by = w->y + 2;
    return x >= bx && x < bx + 22 && y >= by && y < by + 24;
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
    wins[index].hidden = 0;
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
    dirty_add(0, taskbar_y(), sw, WM_TASKBAR_H);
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
    dirty_add(0, taskbar_y(), sw, WM_TASKBAR_H);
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

/* ---------- Desktop shell ---------- */
#define WM_ICON_FILE   5
#define WM_ICON_FOLDER 6

#define ACT_FILES      1
#define ACT_TERM       2
#define ACT_CLOCK      3
#define ACT_SEF_CLOCK  4
#define ACT_ABOUT      5
#define ACT_NEW_FILE   6
#define ACT_NEW_FOLDER 7
#define ACT_ARRANGE    8
#define ACT_BG         9
#define ACT_CLOSE_DESKTOP 10
#define ACT_SHUTDOWN   11
#define ACT_ICON_OPEN  20
#define ACT_ICON_RUN   21
#define ACT_ICON_RENAME 22
#define ACT_ICON_DELETE 23
#define ACT_ICON_COPY  24
#define ACT_ICON_CUT   25
#define ACT_ICON_PROPS 26
#define ACT_PASTE_DESKTOP 27

static char icon_labels[WM_MAX_ICONS][32];
static char icon_paths[WM_MAX_ICONS][128];

static int taskbar_y(void) { return sh - WM_TASKBAR_H; }

static unsigned int desktop_color(void) {
    if (bg_style == 1) return gui_rgb(80, 120, 150);
    if (bg_style == 2) return gui_rgb(70, 100, 70);
    return gui_rgb(128, 128, 0);
}

static const unsigned int* icon_bitmap(wm_icon_t* ic) {
    if (ic->type == WM_ICON_FILES) {
        if (ic->label && ic->label[0] == 'M' && ic->label[1] == 'y')
            return ic->label[3] == 'C' ? icon_computer : icon_folder;
        return icon_folder;
    }
    if (ic->type == WM_ICON_TERM || ic->type == WM_ICON_CLOCK ||
        ic->type == WM_ICON_SEF) return icon_shell;
    if (ic->type == WM_ICON_FOLDER) return icon_folder;
    return icon_text;
}

static int icon_hit(wm_icon_t* ic, int x, int y) {
    return x >= ic->x - 6 && x < ic->x + 38 &&
           y >= ic->y - 4 && y < ic->y + 68;
}

static int icon_at(int x, int y) {
    for (int i = 0; i < WM_MAX_ICONS; i++) {
        if (desk_icons[i].used && icon_hit(&desk_icons[i], x, y)) return i;
    }
    return -1;
}

static void icon_label_lines(const char* label, char* l1, char* l2) {
    int n = 0;
    if (label) while (label[n] && n < 31) n++;
    l2[0] = 0;
    if (n <= 9) {
        for (int i = 0; i < n; i++) l1[i] = label[i];
        l1[n] = 0;
        return;
    }
    int split = 0;
    for (int i = 0; i < n && i < 16; i++) {
        if (label[i] == ' ') { split = i; break; }
    }
    if (split <= 0 || split > 9) {
        for (int i = 0; i < 8; i++) l1[i] = label[i];
        l1[8] = l1[9] = 0;
        return;
    }
    int p = 0;
    for (int i = 0; i < split; i++) l1[p++] = label[i];
    l1[p] = 0;
    p = 0;
    for (int i = split + 1; i < n && p < 10; i++) l2[p++] = label[i];
    l2[p] = 0;
}

static void draw_icon_label(wm_rect_t clip, wm_icon_t* ic) {
    char l1[32], l2[32];
    icon_label_lines(ic->label, l1, l2);
    gui_canvas_t c;
    gui_canvas_init(&c, screen, sw, sh, sw);
    int w1 = 0, w2 = 0;
    while (l1[w1]) w1++;
    while (l2[w2]) w2++;
    int x1 = ic->x + 32 - w1 * 4;
    int y1 = ic->y + 36;
    (void)c;
    wm_rect_t t1 = { x1, y1, w1 * 8, 16 };
    if (!rect_empty(rect_intersect(t1, clip))) {
        text_clip_fg(clip, x1 + 1, y1 + 1, l1, gui_rgb(0, 0, 0), 1);
        text_clip_fg(clip, x1, y1, l1, gui_rgb(255, 255, 255), 1);
    }
    if (l2[0]) {
        int x2 = ic->x + 32 - w2 * 4;
        wm_rect_t t2 = { x2, y1 + 16, w2 * 8, 16 };
        if (!rect_empty(rect_intersect(t2, clip))) {
            text_clip_fg(clip, x2 + 1, y1 + 17, l2, gui_rgb(0, 0, 0), 1);
            text_clip_fg(clip, x2, y1 + 16, l2, gui_rgb(255, 255, 255), 1);
        }
    }
}

static void wm_draw_desktop_icons(wm_rect_t clip) {
    gui_canvas_t c;
    gui_canvas_init(&c, screen, sw, sh, sw);
    for (int i = 0; i < WM_MAX_ICONS; i++) {
        wm_icon_t* ic = &desk_icons[i];
        if (!ic->used) continue;
        wm_rect_t ir = { ic->x - 2, ic->y - 2, 36, 36 };
        if (!rect_empty(rect_intersect(ir, clip))) {
            if (ic->selected) {
                gui_fill_rect(&c, ic->x - 4, ic->y - 4, 40, 40,
                              gui_rgb(128, 0, 0));
                gui_rect(&c, ic->x - 4, ic->y - 4, 40, 40,
                         gui_rgb(255, 255, 255));
            }
            gui_draw_icon(&c, ic->x, ic->y, 32, icon_bitmap(ic));
        }
        draw_icon_label(clip, ic);
    }
}

static void icon_select(int index) {
    for (int i = 0; i < WM_MAX_ICONS; i++) {
        int was = desk_icons[i].selected;
        desk_icons[i].selected = (i == index);
        if (was || desk_icons[i].selected)
            dirty_add(desk_icons[i].x - 8, desk_icons[i].y - 8, 76, 86);
    }
}

static void wm_add_icon(int type, const char* label, const char* path) {
    for (int i = 0; i < WM_MAX_ICONS; i++) {
        if (desk_icons[i].used) continue;
        int n = 0;
        while (label && label[n] && n < 31) { icon_labels[i][n] = label[n]; n++; }
        icon_labels[i][n] = 0;
        n = 0;
        while (path && path[n] && n < 127) { icon_paths[i][n] = path[n]; n++; }
        icon_paths[i][n] = 0;
        desk_icons[i].used = 1;
        desk_icons[i].type = type;
        desk_icons[i].label = icon_labels[i];
        desk_icons[i].path = icon_paths[i];
        desk_icons[i].x = 16 + (i / 6) * 76;
        desk_icons[i].y = 20 + (i % 6) * 72;
        desk_icons[i].selected = 0;
        desk_icons[i].special = 0;
        dirty_add(desk_icons[i].x - 8, desk_icons[i].y - 8, 76, 86);
        return;
    }
}

static void wm_open_icon(int i) {
    wm_icon_t* ic = &desk_icons[i];
    if (!ic->used) return;
    if (ic->type == WM_ICON_FILES || ic->type == WM_ICON_FOLDER ||
        ic->type == WM_ICON_FILE) {
        u_spawn("soda-files");
    } else if (ic->type == WM_ICON_TERM) {
        u_spawn("soda-term");
    } else if (ic->type == WM_ICON_CLOCK) {
        u_spawn("soda-clock");
    } else if (ic->type == WM_ICON_SEF) {
        u_spawn(ic->path);
    }
}

static int lower2(char c);

static int wm_is_exec_name(const char* name) {
    int n = 0;
    while (name && name[n]) n++;
    if (n < 4) return 0;
    const char* ext = name + n - 4;
    if (strlen(ext) == 4) {
        if (lower2(ext[0]) == '.' && lower2(ext[1]) == 's' &&
            lower2(ext[2]) == 'e' && lower2(ext[3]) == 'f') return 1;
        if (lower2(ext[0]) == '.' && lower2(ext[1]) == 'e' &&
            lower2(ext[2]) == 'l' && lower2(ext[3]) == 'f') return 1;
    }
    if (n >= 4 && lower2(name[n - 4]) == '.' && lower2(name[n - 3]) == 'e' &&
        lower2(name[n - 2]) == 'x' && lower2(name[n - 1]) == 'e') return 1;
    return 0;
}

static int lower2(char c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

static const char* wm_basename(const char* path) {
    const char* b = path;
    for (const char* p = path; p && *p; p++) if (*p == '/') b = p + 1;
    return b;
}

static void wm_join(char* out, const char* dir, const char* name) {
    int n = 0;
    if (name && name[0] == '/') {
        while (name[n] && n < 255) { out[n] = name[n]; n++; }
        out[n] = 0;
        return;
    }
    if (!dir || (dir[0] == '/' && dir[1] == 0)) {
        out[0] = '/';
        n = 1;
    } else {
        while (dir && dir[n] && n < 255) { out[n] = dir[n]; n++; }
        if (n > 0 && out[n - 1] != '/' && n < 255) out[n++] = '/';
    }
    int i = 0;
    while (name && name[i] && n < 255) out[n++] = name[i++];
    out[n] = 0;
}

static int wm_copy_file(const char* src, const char* dst) {
    int in = (int)u_open(src, U_O_RDONLY);
    if (in < 0) return -1;
    int out = (int)u_open(dst, U_O_WRONLY | U_O_CREAT | U_O_TRUNC);
    if (out < 0) { u_close(in); return -1; }
    char buf[1024];
    int ok = 0;
    for (;;) {
        long n = u_read(in, buf, sizeof(buf));
        if (n < 0) break;
        if (n == 0) { ok = 1; break; }
        if (u_write(out, buf, (unsigned long)n) != n) break;
    }
    u_close(in);
    u_close(out);
    return ok ? 0 : -1;
}

static int wm_copy_tree(const char* src, const char* dst) {
    u_stat_t st;
    if (u_stat(src, &st) != 0) return -1;
    if (st.type != 2) return wm_copy_file(src, dst);
    if (u_mkdir(dst) != 0) {
        int d = (int)u_open(dst, U_O_RDONLY);
        if (d < 0) return -1;
        u_close(d);
    }
    int fd = (int)u_open(src, U_O_RDONLY);
    if (fd < 0) return -1;
    for (;;) {
        u_dirent_t de;
        int r = (int)u_readdir(fd, &de);
        if (r <= 0) break;
        char s[256], d[256];
        wm_join(s, src, de.name);
        wm_join(d, dst, de.name);
        if (de.type == 2) wm_copy_tree(s, d);
        else wm_copy_file(s, d);
    }
    u_close(fd);
    return 0;
}

static int wm_delete_tree(const char* path) {
    u_stat_t st;
    if (u_stat(path, &st) != 0) return -1;
    if (st.type == 2) {
        int fd = (int)u_open(path, U_O_RDONLY);
        if (fd >= 0) {
            for (;;) {
                u_dirent_t de;
                int r = (int)u_readdir(fd, &de);
                if (r <= 0) break;
                char child[256];
                wm_join(child, path, de.name);
                if (de.type == 2) wm_delete_tree(child);
                else u_unlink(child);
            }
            u_close(fd);
        }
    }
    return (int)u_unlink(path);
}

static void wm_dirty_icon(int i) {
    if (i < 0 || i >= WM_MAX_ICONS) return;
    dirty_add(desk_icons[i].x - 8, desk_icons[i].y - 8, 76, 86);
}

static void wm_remove_icon(int i) {
    if (i < 0 || i >= WM_MAX_ICONS) return;
    wm_dirty_icon(i);
    desk_icons[i].used = 0;
    desk_icons[i].selected = 0;
}

static int wm_find_icon_path(const char* path) {
    for (int i = 0; i < WM_MAX_ICONS; i++) {
        if (desk_icons[i].used && desk_icons[i].path &&
            strcmp(desk_icons[i].path, path) == 0) return i;
    }
    return -1;
}

static void wm_add_path_icon(const char* path, int type) {
    if (!path || !path[0]) return;
    int existing = wm_find_icon_path(path);
    if (existing >= 0) {
        icon_select(existing);
        return;
    }
    wm_add_icon(type, wm_basename(path), path);
    int idx = -1;
    for (int i = 0; i < WM_MAX_ICONS; i++) {
        if (desk_icons[i].used && desk_icons[i].path &&
            strcmp(desk_icons[i].path, path) == 0) { idx = i; break; }
    }
    if (idx >= 0) icon_select(idx);
}

static void wm_dialog_open(int kind, int icon, const char* title,
                           const char* text) {
    wm_dlg_kind = kind;
    wm_dlg_icon = icon;
    wm_dlg_select_all = (kind == WM_DLG_RENAME);
    int n = 0;
    while (title && title[n] && n < 63) { wm_dlg_title[n] = title[n]; n++; }
    wm_dlg_title[n] = 0;
    n = 0;
    while (text && text[n] && n < 255) { wm_dlg_text[n] = text[n]; n++; }
    wm_dlg_text[n] = 0;
    dirty_add(0, 0, sw, sh);
}

static void wm_dialog_close(void) {
    if (wm_dlg_kind == WM_DLG_NONE) return;
    wm_dlg_kind = WM_DLG_NONE;
    dirty_add(0, 0, sw, sh);
}

static void wm_icon_props(int i) {
    if (i < 0 || i >= WM_MAX_ICONS) return;
    char text[256];
    u_stat_t st;
    if (u_stat(desk_icons[i].path, &st) != 0) {
        wm_dialog_open(WM_DLG_MESSAGE, i, "Properties", "Cannot stat path");
        return;
    }
    char size[32];
    if (st.size >= 1024u * 1024u) {
        size[0] = (char)('0' + (st.size / (1024u * 1024u)) % 10);
        size[1] = 0;
        int n = 1;
        const char* u = " MB"; for (int k=0;u[k];k++) size[n++]=u[k]; size[n]=0;
    } else {
        unsigned int v = st.size;
        char b[16]; int n = 0;
        if (!v) b[n++] = '0';
        while (v) { b[n++] = (char)('0' + v % 10); v /= 10; }
        int p = 0;
        while (n) size[p++] = b[--n];
        size[p++] = ' '; size[p++] = 'B'; size[p] = 0;
    }
    text[0] = 0;
    int p = 0;
    const char* pre = "Path: "; while (*pre && p < 255) text[p++] = *pre++;
    const char* s = desk_icons[i].path; while (*s && p < 255) text[p++] = *s++;
    const char* mid = "\nSize: "; while (*mid && p < 255) text[p++] = *mid++;
    s = size; while (*s && p < 255) text[p++] = *s++;
    const char* tail = "\nType: ";
    while (*tail && p < 255) text[p++] = *tail++;
    s = (st.type == 2) ? "Folder" : "File";
    while (*s && p < 255) text[p++] = *s++;
    const char* tail2 = "\nModified: --\nPermissions: R--";
    while (*tail2 && p < 255) text[p++] = *tail2;
    text[p] = 0;
    wm_dialog_open(WM_DLG_PROPS, i, "Properties", text);
}

static int wm_icon_rename_apply(void) {
    int i = wm_dlg_icon;
    if (i < 0 || i >= WM_MAX_ICONS || !wm_dlg_input[0]) return 0;
    char oldp[256], newp[256];
    wm_join(oldp, "/", wm_basename(desk_icons[i].path));
    wm_join(newp, "/", wm_dlg_input);
    if (u_rename(oldp, newp) != 0) {
        wm_dialog_open(WM_DLG_MESSAGE, i, "Rename", "Rename failed");
        return 0;
    }
    int n = 0;
    while (wm_dlg_input[n] && n < 31) { icon_labels[i][n] = wm_dlg_input[n]; n++; }
    icon_labels[i][n] = 0;
    desk_icons[i].label = icon_labels[i];
    n = 0;
    while (newp[n] && n < 127) { icon_paths[i][n] = newp[n]; n++; }
    icon_paths[i][n] = 0;
    desk_icons[i].path = icon_paths[i];
    wm_dirty_icon(i);
    return 1;
}

static void wm_icon_delete_apply(void) {
    int i = wm_dlg_icon;
    if (i < 0 || i >= WM_MAX_ICONS) return;
    wm_delete_tree(desk_icons[i].path);
    wm_remove_icon(i);
}

static void wm_desktop_paste(void) {
    if (!desktop_clip[0]) return;
    char dst[256];
    wm_join(dst, "/", wm_basename(desktop_clip));
    if (strcmp(dst, desktop_clip) == 0) return;
    if (wm_copy_tree(desktop_clip, dst) != 0) {
        wm_dialog_open(WM_DLG_MESSAGE, -1, "Paste", "Paste failed");
        return;
    }
    if (desktop_clip_cut) {
        wm_delete_tree(desktop_clip);
        int src = wm_find_icon_path(desktop_clip);
        if (src >= 0) wm_remove_icon(src);
        desktop_clip_cut = 0;
    }
    u_stat_t st;
    int type = WM_ICON_FILE;
    if (u_stat(dst, &st) == 0 && st.type == 2) type = WM_ICON_FOLDER;
    else if (wm_is_exec_name(dst)) type = WM_ICON_SEF;
    wm_add_path_icon(dst, type);
}

static void wm_icon_action(int action, int index) {
    if (index < 0 || index >= WM_MAX_ICONS) return;
    wm_icon_t* ic = &desk_icons[index];
    if (action == ACT_ICON_OPEN) {
        wm_open_icon(index);
    } else if (action == ACT_ICON_RUN) {
        if (ic->path && ic->path[0]) u_spawn(ic->path);
    } else if (action == ACT_ICON_RENAME) {
        if (ic->special) return;
        wm_dialog_open(WM_DLG_RENAME, index, "Rename", "Enter a new name:");
        int n = 0;
        while (ic->label && ic->label[n] && n < 63) {
            wm_dlg_input[n] = ic->label[n]; n++;
        }
        wm_dlg_input[n] = 0;
        wm_dlg_select_all = 1;
    } else if (action == ACT_ICON_DELETE) {
        if (ic->special) return;
        wm_dialog_open(WM_DLG_DELETE, index, "Delete", "Delete this item?");
    } else if (action == ACT_ICON_COPY || action == ACT_ICON_CUT) {
        if (ic->special) return;
        int n = 0;
        while (ic->path[n] && n < 255) { desktop_clip[n] = ic->path[n]; n++; }
        desktop_clip[n] = 0;
        desktop_clip_cut = (action == ACT_ICON_CUT);
    } else if (action == ACT_ICON_PROPS) {
        if (ic->special) return;
        wm_icon_props(index);
    }
}

static void wm_open_icon_menu(int index) {
    if (index < 0 || index >= WM_MAX_ICONS) return;
    menu_kind = WM_MENU_ICON;
    menu_icon_index = index;
    menu_count = 0;
    menu_items[menu_count] = "Open";
    menu_actions[menu_count++] = ACT_ICON_OPEN;
    if (!desk_icons[index].special) {
        if (wm_is_exec_name(desk_icons[index].path)) {
            menu_items[menu_count] = "Run";
            menu_actions[menu_count++] = ACT_ICON_RUN;
        }
        menu_items[menu_count] = "Rename";
        menu_actions[menu_count++] = ACT_ICON_RENAME;
        menu_items[menu_count] = "Delete";
        menu_actions[menu_count++] = ACT_ICON_DELETE;
        menu_items[menu_count] = "Copy";
        menu_actions[menu_count++] = ACT_ICON_COPY;
        menu_items[menu_count] = "Cut";
        menu_actions[menu_count++] = ACT_ICON_CUT;
        menu_items[menu_count] = "Properties";
        menu_actions[menu_count++] = ACT_ICON_PROPS;
    }
    menu_w = 156;
    menu_h = menu_count * 20 + 6;
    menu_x = cursor_x;
    menu_y = cursor_y;
    if (menu_x + menu_w > sw) menu_x = sw - menu_w;
    if (menu_y + menu_h > taskbar_y()) menu_y = taskbar_y() - menu_h;
    if (menu_x < 0) menu_x = 0;
    if (menu_y < 0) menu_y = 0;
    dirty_add(menu_x - 2, menu_y - 2, menu_w + 6, menu_h + 6);
}

static void bevel(gui_canvas_t* c, int x, int y, int w, int h, int raised) {
    unsigned int light = gui_rgb(230, 230, 230);
    unsigned int dark = gui_rgb(96, 96, 96);
    if (raised) {
        gui_hline(c, x, y, w, light);
        gui_vline(c, x, y, h, light);
        gui_hline(c, x, y + h - 1, w, dark);
        gui_vline(c, x + w - 1, y, h, dark);
    } else {
        gui_hline(c, x, y, w, dark);
        gui_vline(c, x, y, h, dark);
        gui_hline(c, x, y + h - 1, w, light);
        gui_vline(c, x + w - 1, y, h, light);
    }
}

static void taskbar_window_rect(int i, wm_rect_t* r) {
    r->x = 66 + i * 88;
    r->y = taskbar_y() + 4;
    r->w = 84;
    r->h = 26;
}

static int taskbar_start_hit(int x, int y) {
    int ty = taskbar_y();
    return x >= 4 && x < 62 && y >= ty + 4 && y < ty + 30;
}

static int taskbar_desktop_hit(int x, int y) {
    int ty = taskbar_y();
    return x >= sw - 238 && x < sw - 164 && y >= ty + 4 && y < ty + 30;
}

static int taskbar_window_hit(int x, int y) {
    for (int i = 0; i < win_count; i++) {
        wm_rect_t r;
        taskbar_window_rect(i, &r);
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
            return i;
    }
    return -1;
}

static void wm_draw_taskbar(wm_rect_t clip) {
    int ty = taskbar_y();
    wm_rect_t p = rect_intersect((wm_rect_t){ 0, ty, sw, WM_TASKBAR_H }, clip);
    if (rect_empty(p)) return;
    gui_canvas_t c;
    gui_canvas_init(&c, screen, sw, sh, sw);
    gui_fill_rect(&c, p.x, p.y, p.w, p.h, gui_rgb(192, 192, 192));
    gui_hline(&c, p.x, ty, p.w, gui_rgb(230, 230, 230));
    gui_hline(&c, p.x, ty + WM_TASKBAR_H - 1, p.w, gui_rgb(80, 80, 80));

    bevel(&c, 4, ty + 4, 58, 26, 1);
    gui_fill_rect(&c, 6, ty + 6, 54, 22, gui_rgb(192, 192, 192));
    text_clip_fg(clip, 13, ty + 9, "Start", gui_rgb(0, 0, 0), 1);

    for (int i = 0; i < win_count; i++) {
        wm_rect_t r;
        taskbar_window_rect(i, &r);
        wm_rect_t q = rect_intersect(r, clip);
        if (rect_empty(q)) continue;
        int active = wins[i].focus && !wins[i].hidden;
        bevel(&c, r.x, r.y, r.w, r.h, active ? 0 : 1);
        gui_fill_rect(&c, r.x + 2, r.y + 2, r.w - 4, r.h - 4,
                      active ? gui_rgb(210, 210, 210) : gui_rgb(192, 192, 192));
        char title[14];
        int n = 0;
        while (wins[i].title[n] && n < 12) { title[n] = wins[i].title[n]; n++; }
        title[n] = 0;
        text_clip_fg(clip, r.x + 7, r.y + 5, title, gui_rgb(0, 0, 0), 1);
    }

    bevel(&c, sw - 238, ty + 4, 74, 26, 1);
    text_clip_fg(clip, sw - 230, ty + 9, "Desktop", gui_rgb(0, 0, 0), 1);

    wm_rect_t tr = { sw - 156, ty + 4, 152, 26 };
    bevel(&c, tr.x, tr.y, tr.w, tr.h, 0);
    gui_draw_icon(&c, tr.x + 4, tr.y + 5, 16, icon_computer);
    text_clip_fg(clip, tr.x + 24, tr.y + 5, "VOL", gui_rgb(0, 0, 0), 1);
    soda_rtc_t tm;
    if (u_rtc_get(&tm) == 0 && tm.valid) {
        char clk[6];
        clk[0] = (char)('0' + tm.hour / 10);
        clk[1] = (char)('0' + tm.hour % 10);
        clk[2] = ':';
        clk[3] = (char)('0' + tm.minute / 10);
        clk[4] = (char)('0' + tm.minute % 10);
        clk[5] = 0;
        text_clip_fg(clip, tr.x + 92, tr.y + 5, clk, gui_rgb(0, 0, 0), 1);
    }
}

static void menu_open(int kind) {
    menu_kind = kind;
    menu_count = 0;
    if (kind == WM_MENU_START) {
        menu_items[menu_count] = "Files";
        menu_actions[menu_count++] = ACT_FILES;
        menu_items[menu_count] = "Terminal";
        menu_actions[menu_count++] = ACT_TERM;
        menu_items[menu_count] = "Clock";
        menu_actions[menu_count++] = ACT_CLOCK;
        menu_items[menu_count] = "SEF Clock";
        menu_actions[menu_count++] = ACT_SEF_CLOCK;
        menu_items[menu_count] = "About SODA";
        menu_actions[menu_count++] = ACT_ABOUT;
        menu_items[menu_count] = "Close Desktop";
        menu_actions[menu_count++] = ACT_CLOSE_DESKTOP;
        menu_items[menu_count] = "Shut Down";
        menu_actions[menu_count++] = ACT_SHUTDOWN;
        menu_w = 150;
        menu_h = menu_count * 20 + 6;
        menu_x = 4;
        menu_y = taskbar_y() - menu_h - 2;
    } else if (kind == WM_MENU_DESKTOP) {
        menu_items[menu_count] = "New File";
        menu_actions[menu_count++] = ACT_NEW_FILE;
        menu_items[menu_count] = "New Folder";
        menu_actions[menu_count++] = ACT_NEW_FOLDER;
        menu_items[menu_count] = "Arrange Icons";
        menu_actions[menu_count++] = ACT_ARRANGE;
        menu_items[menu_count] = "Change Background";
        menu_actions[menu_count++] = ACT_BG;
        menu_items[menu_count] = "Open Files";
        menu_actions[menu_count++] = ACT_FILES;
        if (desktop_clip[0]) {
            menu_items[menu_count] = "Paste";
            menu_actions[menu_count++] = ACT_PASTE_DESKTOP;
        }
        menu_w = 156;
        menu_h = menu_count * 20 + 6;
        menu_x = cursor_x;
        menu_y = cursor_y;
        if (menu_x + menu_w > sw) menu_x = sw - menu_w;
        if (menu_y + menu_h > taskbar_y()) menu_y = taskbar_y() - menu_h;
        if (menu_x < 0) menu_x = 0;
        if (menu_y < 0) menu_y = 0;
    }
    if (menu_kind != WM_MENU_NONE)
        dirty_add(menu_x - 2, menu_y - 2, menu_w + 6, menu_h + 6);
}

static void menu_close(void) {
    if (menu_kind == WM_MENU_NONE) return;
    dirty_add(menu_x - 2, menu_y - 2, menu_w + 6, menu_h + 6);
    menu_kind = WM_MENU_NONE;
    menu_count = 0;
}

static void menu_action(int action) {
    if (action == ACT_FILES) u_spawn("soda-files");
    else if (action == ACT_TERM) u_spawn("soda-term");
    else if (action == ACT_CLOCK) u_spawn("soda-clock");
    else if (action == ACT_SEF_CLOCK) u_spawn("/CLOCK.SEF");
    else if (action == ACT_ABOUT) {
        about_open = 1;
        dirty_add(0, 0, sw, sh);
    } else if (action == ACT_CLOSE_DESKTOP) {
        wm_close_desktop(0);
    } else if (action == ACT_SHUTDOWN) {
        wm_close_desktop(1);
    } else if (action >= ACT_ICON_OPEN && action <= ACT_ICON_PROPS) {
        wm_icon_action(action, menu_icon_index);
    } else if (action == ACT_PASTE_DESKTOP) {
        wm_desktop_paste();
    } else if (action == ACT_NEW_FILE) {
        int fd = (int)u_open("/NEW.TXT", U_O_CREAT | U_O_WRONLY | U_O_TRUNC);
        if (fd >= 0) {
            u_close(fd);
            wm_add_icon(WM_ICON_FILE, "NEW.TXT", "/NEW.TXT");
        }
    } else if (action == ACT_NEW_FOLDER) {
        if (u_mkdir("/NEWDIR") == 0)
            wm_add_icon(WM_ICON_FOLDER, "NEWDIR", "/NEWDIR");
    } else if (action == ACT_ARRANGE) {
        for (int i = 0; i < WM_MAX_ICONS; i++) {
            if (!desk_icons[i].used) continue;
            dirty_add(desk_icons[i].x - 8, desk_icons[i].y - 8, 76, 86);
            desk_icons[i].x = 16 + (i / 6) * 76;
            desk_icons[i].y = 20 + (i % 6) * 72;
            dirty_add(desk_icons[i].x - 8, desk_icons[i].y - 8, 76, 86);
        }
    } else if (action == ACT_BG) {
        bg_style = (bg_style + 1) % 3;
        dirty_add(0, 0, sw, sh);
    }
}

static int menu_at(int x, int y) {
    if (menu_kind == WM_MENU_NONE) return -1;
    if (x < menu_x || x >= menu_x + menu_w ||
        y < menu_y + 3 || y >= menu_y + 3 + menu_count * 20) return -1;
    return (y - menu_y - 3) / 20;
}

static void wm_dialog_rect(int* x, int* y, int* w, int* h) {
    *w = 420;
    *h = (wm_dlg_kind == WM_DLG_PROPS) ? 210 : 150;
    *x = (sw - *w) / 2;
    *y = (sh - WM_TASKBAR_H - *h) / 2;
}

static void wm_draw_dialog(wm_rect_t clip) {
    if (wm_dlg_kind == WM_DLG_NONE) return;
    int x, y, w, h;
    wm_dialog_rect(&x, &y, &w, &h);
    gui_canvas_t c;
    gui_canvas_init(&c, screen, sw, sh, sw);
    gui_fill_rect(&c, x + 5, y + 5, w, h, gui_rgb(40, 40, 40));
    gui_fill_rect(&c, x, y, w, h, gui_rgb(210, 210, 210));
    bevel(&c, x, y, w, h, 1);
    gui_fill_rect(&c, x + 3, y + 3, w - 6, 20, gui_rgb(128, 0, 0));
    text_clip_fg(clip, x + 10, y + 5, wm_dlg_title, gui_rgb(255, 255, 255), 1);
    text_clip_fg(clip, x + 14, y + 34, wm_dlg_text, gui_rgb(0, 0, 0), 1);
    if (wm_dlg_kind == WM_DLG_RENAME) {
        gui_fill_rect(&c, x + 20, y + 80, w - 40, 22, gui_rgb(255, 255, 255));
        gui_rect(&c, x + 20, y + 80, w - 40, 22, gui_rgb(80, 80, 80));
        text_clip_fg(clip, x + 24, y + 83, wm_dlg_input, gui_rgb(0, 0, 0), 1);
    }
    int bx = x + w - 170, by = y + h - 34;
    gui_fill_rect(&c, bx, by, 70, 24, gui_rgb(192, 192, 192));
    bevel(&c, bx, by, 70, 24, 1);
    text_clip_fg(clip, bx + 14, by + 4, "OK", gui_rgb(0, 0, 0), 1);
    if (wm_dlg_kind != WM_DLG_PROPS && wm_dlg_kind != WM_DLG_MESSAGE) {
        gui_fill_rect(&c, bx + 80, by, 70, 24, gui_rgb(192, 192, 192));
        bevel(&c, bx + 80, by, 70, 24, 1);
        text_clip_fg(clip, bx + 88, by + 4, "Cancel", gui_rgb(0, 0, 0), 1);
    }
}

static int wm_dialog_click(int px, int py) {
    if (wm_dlg_kind == WM_DLG_NONE) return 0;
    int x, y, w, h;
    wm_dialog_rect(&x, &y, &w, &h);
    int bx = x + w - 170, by = y + h - 34;
    if (px >= bx && px < bx + 70 && py >= by && py < by + 24) {
        if (wm_dlg_kind == WM_DLG_RENAME) {
            if (wm_icon_rename_apply()) wm_dialog_close();
        } else if (wm_dlg_kind == WM_DLG_DELETE) {
            wm_icon_delete_apply();
            wm_dialog_close();
        } else {
            wm_dialog_close();
        }
    } else if (wm_dlg_kind != WM_DLG_PROPS && wm_dlg_kind != WM_DLG_MESSAGE &&
               px >= bx + 80 && px < bx + 150 && py >= by && py < by + 24) {
        wm_dialog_close();
    }
    return 1;
}

static void wm_dialog_key(int key) {
    if (wm_dlg_kind == WM_DLG_NONE) return;
    if (wm_dlg_kind == WM_DLG_RENAME) {
        int n = 0;
        while (wm_dlg_input[n]) n++;
        if (key == 0x109) { wm_dialog_close(); return; }
        if (key == '\n') {
            if (wm_icon_rename_apply()) wm_dialog_close();
            return;
        }
        if (key == '\b') {
            if (wm_dlg_select_all) { wm_dlg_input[0] = 0; wm_dlg_select_all = 0; }
            else if (n) wm_dlg_input[n - 1] = 0;
            dirty_add(0, 0, sw, sh);
            return;
        }
        if (key >= 32 && key < 127 && n < 63) {
            if (wm_dlg_select_all) { n = 0; wm_dlg_input[0] = 0; wm_dlg_select_all = 0; }
            wm_dlg_input[n] = (char)key;
            wm_dlg_input[n + 1] = 0;
            dirty_add(0, 0, sw, sh);
        }
        return;
    }
    if (key == '\n' || key == 0x109) {
        if (wm_dlg_kind == WM_DLG_DELETE) wm_icon_delete_apply();
        wm_dialog_close();
    }
}

static void wm_draw_menu(wm_rect_t clip) {
    if (menu_kind == WM_MENU_NONE) return;
    gui_canvas_t c;
    gui_canvas_init(&c, screen, sw, sh, sw);
    gui_fill_rect(&c, menu_x, menu_y, menu_w, menu_h, gui_rgb(210, 210, 210));
    bevel(&c, menu_x, menu_y, menu_w, menu_h, 1);
    for (int i = 0; i < menu_count; i++) {
        int y = menu_y + 3 + i * 20;
        wm_rect_t ir = { menu_x + 3, y, menu_w - 6, 19 };
        if (rect_empty(rect_intersect(ir, clip))) continue;
        text_clip_fg(clip, menu_x + 10, y + 2, menu_items[i],
                     gui_rgb(0, 0, 0), 1);
    }
}

static void wm_draw_about(wm_rect_t clip) {
    if (!about_open) return;
    int w = 380, h = 132;
    int x = (sw - w) / 2, y = (sh - WM_TASKBAR_H - h) / 2;
    wm_rect_t r = { x, y, w, h };
    if (rect_empty(rect_intersect(r, clip))) return;
    gui_canvas_t c;
    gui_canvas_init(&c, screen, sw, sh, sw);
    gui_fill_rect(&c, x + 4, y + 4, w, h, gui_rgb(40, 40, 40));
    gui_fill_rect(&c, x, y, w, h, gui_rgb(210, 210, 210));
    bevel(&c, x, y, w, h, 1);
    gui_fill_rect(&c, x + 3, y + 3, w - 6, 20, gui_rgb(128, 0, 0));
    text_clip_fg(clip, x + 10, y + 5, "About SODA", gui_rgb(255, 255, 255), 1);
    text_clip_fg(clip, x + 14, y + 36, "SODA Desktop v0.20", gui_rgb(0, 0, 0), 1);
    text_clip_fg(clip, x + 14, y + 56, "Classic shell / SEF / soda-files",
                 gui_rgb(0, 0, 0), 1);
    text_clip_fg(clip, x + 14, y + 76, "SEF: SODAEXEC flat image", gui_rgb(0, 0, 0), 1);
    text_clip_fg(clip, x + 14, y + 100, "Click to close", gui_rgb(80, 80, 80), 1);
}

static void wm_add_window(int pid, int width, int height, const char* title) {
    if (win_count >= WM_MAX_WINS) return;
    if (width < 80) width = 80;
    if (height < 60) height = 60;
    if (width > sw - 140) width = sw - 140;
    if (height > sh - WM_TASKBAR_H - 70)
        height = sh - WM_TASKBAR_H - 70;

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
    w->x = 120 + (idx * 28) % 140;
    w->y = 30 + (idx * 24) % 120;
    w->focus = 0;
    w->closing = 0;
    w->hidden = 0;
    int i = 0;
    if (title) while (title[i] && i < 31) { w->title[i] = title[i]; i++; }
    w->title[i] = 0;

    if (width >= 500) {
        w->x = 130;
        w->y = 40;
        w->w = width;
        w->h = height;
    } else {
        w->x = sw > 300 ? sw - width - 22 : 120;
        w->y = 40;
    }
    if (w->y + win_outer_h(w) > taskbar_y() - 4)
        w->y = taskbar_y() - 4 - win_outer_h(w);
    if (w->y < WM_DESKTOP_TOP) w->y = WM_DESKTOP_TOP;
    if (idx == 0) wm_focus(idx);
    if (idx > 0 && title &&
        (title[0] == 'T' || title[0] == 'M')) {
        wm_focus(idx);
        w = &wins[win_count - 1];
    }

    dirty_add(w->x - 4, w->y - 4, win_outer_w(w) + 12, win_outer_h(w) + 12);
    dirty_add(0, taskbar_y(), sw, WM_TASKBAR_H);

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
    gui_fill_rect(&c, clip.x, clip.y, clip.w, clip.h, desktop_color());
    wm_draw_desktop_icons(clip);
}

static void wm_update_clock(void) {
    soda_rtc_t t;
    if (u_rtc_get(&t) == 0 && t.valid && t.second != last_clock_second) {
        last_clock_second = t.second;
        dirty_add(sw - 70, sh - WM_TASKBAR_H, 70, WM_TASKBAR_H);
    }
}

static void wm_draw_window(wm_win_t* w, wm_rect_t clip) {
    if (w->hidden) return;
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

    unsigned int border = w->focus ? gui_rgb(255, 180, 80) : gui_rgb(62, 78, 105);
    wm_rect_t border_r = { w->x, w->y, outer.w, outer.h };
    border_r = rect_intersect(border_r, clip);
    if (!rect_empty(border_r)) {
        gui_fill_rect(&c, border_r.x, border_r.y, border_r.w, border_r.h, border);
    }

    wm_rect_t title = { w->x + 1, w->y + 1, outer.w - 2, WM_TITLE_H - 1 };
    title = rect_intersect(title, clip);
    if (!rect_empty(title)) {
        int top_r = w->focus ? 128 : 128;
        int top_g = w->focus ? 0 : 128;
        int top_b = w->focus ? 0 : 128;
        int bot_r = w->focus ? 64 : 90;
        int bot_g = w->focus ? 0 : 90;
        int bot_b = w->focus ? 0 : 90;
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

    int mbx = w->x + outer.w - 42;
    int mby = w->y + 4;
    wm_rect_t min_r = { mbx, mby, 16, 16 };
    min_r = rect_intersect(min_r, clip);
    if (!rect_empty(min_r)) {
        gui_fill_rect(&c, min_r.x, min_r.y, min_r.w, min_r.h,
                      gui_rgb(192, 192, 192));
        bevel(&c, mbx, mby, 16, 16, 1);
        text_clip_fg(clip, mbx + 4, mby - 1, "_", gui_rgb(0, 0, 0), 1);
    }

    int bx = w->x + outer.w - 20;
    int by = w->y + 4;
    wm_rect_t close_r = { bx, by, 16, 16 };
    close_r = rect_intersect(close_r, clip);
    if (!rect_empty(close_r)) {
        gui_fill_rect(&c, close_r.x, close_r.y, close_r.w, close_r.h,
                      gui_rgb(72, 62, 170));
        text_clip(clip, bx + 5, by + 0, "x", gui_rgb(255, 230, 230),
                  gui_rgb(72, 62, 170), 1);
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
    wm_draw_taskbar(clip);
    wm_draw_menu(clip);
    wm_draw_about(clip);
    wm_draw_dialog(clip);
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

static void wm_close_desktop(int shutdown) {
    for (int i = 0; i < win_count; i++) {
        soda_msg_t mm;
        for (unsigned int k = 0; k < sizeof(mm); k++)
            ((unsigned char*)&mm)[k] = 0;
        mm.type = SODA_MSG_WIN_DESTROY;
        mm.id = wins[i].id;
        u_ipc_send(wins[i].pid, &mm, sizeof(mm));
    }
    for (int tries = 0; tries < 50; tries++) {
        int alive = 0;
        for (int i = 0; i < win_count; i++)
            if (u_proc_alive(wins[i].pid)) alive++;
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
    if (shutdown) u_poweroff();
    u_exit(0);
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
            wm_rect_t old = { w->x - 4, w->y - 4,
                              win_outer_w(w) + 12, win_outer_h(w) + 12 };
            int nx = m.x - drag_dx;
            int ny = m.y - drag_dy;
            if (ny < WM_DESKTOP_TOP) ny = WM_DESKTOP_TOP;
            if (ny > taskbar_y() - 4 - win_outer_h(w))
                ny = taskbar_y() - 4 - win_outer_h(w);
            if (nx < -w->w / 2) nx = -w->w / 2;
            if (nx > sw - 80) nx = sw - 80;
            w->x = nx;
            w->y = ny;
            dirty_add(old.x, old.y, old.w, old.h);
            dirty_add(w->x - 4, w->y - 4,
                      win_outer_w(w) + 12, win_outer_h(w) + 12);
        } else if (desktop_drag >= 0) {
            wm_icon_t* ic = &desk_icons[desktop_drag];
            dirty_add(ic->x - 8, ic->y - 8, 76, 86);
            ic->x = m.x - desktop_drag_dx;
            ic->y = m.y - desktop_drag_dy;
            if (ic->x < 0) ic->x = 0;
            if (ic->y < 0) ic->y = 0;
            if (ic->x > sw - 76) ic->x = sw - 76;
            if (ic->y > taskbar_y() - 80) ic->y = taskbar_y() - 80;
            dirty_add(ic->x - 8, ic->y - 8, 76, 86);
        } else {
            for (int i = win_count - 1; i >= 0; i--) {
                if (!wins[i].hidden && win_content_hit(&wins[i], m.x, m.y)) {
                    wm_send_mouse(&wins[i], SODA_EV_MOUSE_MOVE,
                                  m.x, m.y, m.buttons);
                    break;
                }
            }
        }
    }

    int buttons = m.buttons & 7;
    int left = buttons & 1;
    int right = buttons & 6;
    int was_left = last_buttons & 1;
    int was_right = last_buttons & 6;

    if (left && !was_left) {
        if (wm_dlg_kind != WM_DLG_NONE) {
            wm_dialog_click(m.x, m.y);
        } else if (about_open) {
            about_open = 0;
            dirty_add(0, 0, sw, sh);
        } else if (menu_kind != WM_MENU_NONE) {
            int mi = menu_at(m.x, m.y);
            if (mi >= 0) {
                int act = menu_actions[mi];
                menu_close();
                menu_action(act);
            } else {
                menu_close();
            }
        } else if (m.y >= taskbar_y()) {
            if (taskbar_start_hit(m.x, m.y)) {
                if (menu_kind == WM_MENU_START) menu_close();
                else menu_open(WM_MENU_START);
                dirty_add(0, taskbar_y(), sw, WM_TASKBAR_H);
            } else {
                int ti = taskbar_window_hit(m.x, m.y);
                if (ti >= 0) {
                    wm_focus(ti);
                    wins[win_count - 1].hidden = 0;
                    dirty_add(0, taskbar_y(), sw, WM_TASKBAR_H);
                } else if (taskbar_desktop_hit(m.x, m.y)) {
                    int any_visible = 0;
                    for (int i = 0; i < win_count; i++)
                        if (!wins[i].hidden) any_visible = 1;
                    for (int i = 0; i < win_count; i++) {
                        wins[i].hidden = any_visible ? 1 : 0;
                        if (!wins[i].hidden && any_visible == 0)
                            wins[i].focus = 0;
                    }
                    dirty_add(0, 0, sw, sh);
                }
            }
        } else {
            int hit = -1;
            for (int i = win_count - 1; i >= 0; i--) {
                wm_win_t* w = &wins[i];
                if (!w->hidden &&
                    m.x >= w->x && m.x < w->x + win_outer_w(w) &&
                    m.y >= w->y && m.y < w->y + win_outer_h(w)) {
                    hit = i;
                    break;
                }
            }
            if (hit >= 0) {
                wm_win_t* w = &wins[hit];
                if (win_close_hit(w, m.x, m.y)) {
                    wm_close_window(hit);
                } else if (win_min_hit(w, m.x, m.y)) {
                    w->hidden = 1;
                    w->focus = 0;
                    dirty_add(w->x - 4, w->y - 4,
                              win_outer_w(w) + 12, win_outer_h(w) + 12);
                    dirty_add(0, taskbar_y(), sw, WM_TASKBAR_H);
                } else {
                    wm_focus(hit);
                    hit = win_count - 1;
                    w = &wins[hit];
                    if (win_text_hit(w, m.x, m.y)) {
                        dragging = 1;
                        drag_dx = m.x - w->x;
                        drag_dy = m.y - w->y;
                    } else if (win_content_hit(w, m.x, m.y)) {
                        wm_send_mouse(w, SODA_EV_MOUSE_DOWN,
                                      m.x, m.y, m.buttons);
                    }
                }
            } else {
                int icon = icon_at(m.x, m.y);
                if (icon >= 0) {
                    icon_select(icon);
                    unsigned long now = u_uptime_ms();
                    if (last_icon_click == icon && now - last_icon_click_ms < 1500) {
                        last_icon_click = -1;
                        desktop_drag = -1;
                        wm_open_icon(icon);
                    } else {
                        last_icon_click = icon;
                        last_icon_click_ms = now;
                        desktop_drag = icon;
                        desktop_drag_dx = m.x - desk_icons[icon].x;
                        desktop_drag_dy = m.y - desk_icons[icon].y;
                    }
                } else {
                    icon_select(-1);
                    last_icon_click = -1;
                }
            }
        }
    }

    if (!left && was_left) {
        if (dragging) dragging = 0;
        else if (desktop_drag >= 0) desktop_drag = -1;
        else {
            for (int i = win_count - 1; i >= 0; i--) {
                if (!wins[i].hidden && win_content_hit(&wins[i], m.x, m.y)) {
                    wm_send_mouse(&wins[i], SODA_EV_MOUSE_UP,
                                  m.x, m.y, m.buttons);
                    break;
                }
            }
        }
    }

    if (right && !was_right && wm_dlg_kind == WM_DLG_NONE) {
        if (menu_kind != WM_MENU_NONE) {
            menu_close();
        } else if (m.y < taskbar_y()) {
            int over = 0;
            for (int i = win_count - 1; i >= 0; i--) {
                if (!wins[i].hidden && m.x >= wins[i].x &&
                    m.x < wins[i].x + win_outer_w(&wins[i]) &&
                    m.y >= wins[i].y &&
                    m.y < wins[i].y + win_outer_h(&wins[i])) {
                    over = 1;
                    break;
                }
            }
            if (!over) {
                int ic = icon_at(m.x, m.y);
                if (ic >= 0) {
                    icon_select(ic);
                    wm_open_icon_menu(ic);
                } else {
                    menu_open(WM_MENU_DESKTOP);
                }
            } else {
                int hi = -1;
                for (int i = win_count - 1; i >= 0; i--) {
                    if (!wins[i].hidden && m.x >= wins[i].x &&
                        m.x < wins[i].x + win_outer_w(&wins[i]) &&
                        m.y >= wins[i].y &&
                        m.y < wins[i].y + win_outer_h(&wins[i])) {
                        hi = i;
                        break;
                    }
                }
                if (hi >= 0) {
                    wm_focus(hi);
                    wm_win_t* w = &wins[win_count - 1];
                    if (win_content_hit(w, m.x, m.y))
                        wm_send_mouse(w, SODA_EV_MOUSE_DOWN, m.x, m.y, m.buttons);
                }
            }
        }
    }
    if (!right && was_right) {
        for (int i = win_count - 1; i >= 0; i--) {
            if (!wins[i].hidden && win_content_hit(&wins[i], m.x, m.y)) {
                wm_send_mouse(&wins[i], SODA_EV_MOUSE_UP, m.x, m.y, m.buttons);
                break;
            }
        }
    }
    last_buttons = buttons;

    for (;;) {
        int key = (int)u_key_poll();
        if (key < 0) break;
        if (wm_dlg_kind != WM_DLG_NONE) {
            wm_dialog_key(key);
            continue;
        }
        if (key == SODA_KEY_F12) wm_close_desktop(0);
        wm_win_t* focus = 0;
        for (int i = 0; i < win_count; i++) {
            if (wins[i].focus && !wins[i].hidden) {
                focus = &wins[i];
                break;
            }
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
