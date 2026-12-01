/* files.c - SODA 文件管理器 */
#include "lib.h"
#include "libgui.h"
#include "desktop.h"
#include "icons.h"
#include "image.h"

#define FM_W 820
#define FM_H 520
#define FM_MAX_ENTRIES 1024
#define FM_THUMB 64
#define FM_THUMB_CACHE 4
#define FM_HISTORY 16

#define FM_VIEW_LIST  0
#define FM_VIEW_ICONS 1
#define FM_VIEW_SPLIT 2

#define FM_SORT_NAME 0
#define FM_SORT_SIZE 1
#define FM_SORT_TYPE 2

#define FM_DLG_NONE     0
#define FM_DLG_RENAME   1
#define FM_DLG_DELETE   2
#define FM_DLG_PROPS    3
#define FM_DLG_MESSAGE  4

#define FM_CTX_OPEN     1
#define FM_CTX_RUN      2
#define FM_CTX_RENAME   3
#define FM_CTX_DELETE   4
#define FM_CTX_COPY     5
#define FM_CTX_CUT      6
#define FM_CTX_PASTE    7
#define FM_CTX_PROPS    8
#define FM_CTX_NEWFILE  9
#define FM_CTX_NEWDIR   10
#define FM_CTX_REFRESH  11

#define FM_KEY_UP     0x100
#define FM_KEY_DOWN   0x101
#define FM_KEY_LEFT   0x102
#define FM_KEY_RIGHT  0x103
#define FM_KEY_HOME   0x104
#define FM_KEY_END    0x105
#define FM_KEY_DELETE 0x106
#define FM_KEY_PGUP   0x107
#define FM_KEY_PGDN   0x108
#define FM_KEY_ESC    0x109
#define FM_KEY_F2     0x10B
#define FM_KEY_F5     0x10C

typedef struct {
    char name[256];
    unsigned int size;
    unsigned char type;
    int selected;
} fm_entry_t;

static gui_window_t win;
static fm_entry_t entries[FM_MAX_ENTRIES];
static int entry_count;
static int dir_fd = -1;
static int loading;
static u_mount_t u_mounts_list[U_MOUNT_MAX];
static int u_mount_count;
static int truncated;
static char cwd[256] = "/";
static char address[256] = "/";
static char filter[64];
static char search_buf[64];
static int address_edit;
static int address_select_all;
static int search_edit;
static int view_mode;
static int sort_mode;
static int selected_count;
static int last_sel = -1;
static int scroll_row;
static int last_click_entry = -1;
static unsigned long last_click_ms;

static char history[FM_HISTORY][256];
static int history_pos;
static int history_count;

static int ctx_open;
static int ctx_x, ctx_y;
static int ctx_count;
static int ctx_actions[10];
static const char* ctx_items[10];

static int need_render;
static int dlg_kind;
static int dlg_select_all;
static char dlg_title[64];
static char dlg_text[256];
static char dlg_input[64];
static char clip_path[256];
static int clip_cut;

static char preview_text[1024];
static int preview_kind;
static unsigned int preview_thumb[FM_THUMB * FM_THUMB];
static int preview_thumb_ok;
static char preview_name[256];

typedef struct {
    char path[256];
    unsigned int pixels[FM_THUMB * FM_THUMB];
    int valid;
} thumb_cache_t;

static thumb_cache_t thumb_cache[FM_THUMB_CACHE];
static int thumb_next;

static int slen(const char* s) { int n = 0; if (s) while (s[n]) n++; return n; }
static void scopy(char* d, const char* s, int max) {
    int i = 0;
    if (!d || max <= 0) return;
    if (s) for (; s[i] && i < max - 1; i++) d[i] = s[i];
    d[i] = 0;
}
static void scat(char* d, const char* s, int max) {
    int n = slen(d), i = 0;
    if (!d || !s) return;
    for (; s[i] && n < max - 1; i++) d[n++] = s[i];
    d[n] = 0;
}
static int streq(const char* a, const char* b) {
    if (!a || !b) return 0;
    while (*a && *a == *b) { a++; b++; }
    return *a == 0 && *b == 0;
}
static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int ends_with_ci(const char* s, const char* ext) {
    int ns = slen(s), ne = slen(ext);
    if (ns < ne) return 0;
    for (int i = 0; i < ne; i++)
        if (lower(s[ns - ne + i]) != lower(ext[i])) return 0;
    return 1;
}
static const char* base_name(const char* path) {
    const char* b = path;
    for (const char* p = path; p && *p; p++) if (*p == '/') b = p + 1;
    return b;
}
static void path_join(char* out, const char* dir, const char* name) {
    if (!name || !*name) { scopy(out, dir, 256); return; }
    if (name[0] == '/') { scopy(out, name, 256); return; }
    if (!dir || streq(dir, "/")) {
        scopy(out, "/", 256);
        scat(out, name, 256);
    } else {
        scopy(out, dir, 256);
        scat(out, "/", 256);
        scat(out, name, 256);
    }
}
static void path_parent(char* out, const char* path) {
    if (path && path[0] == '/' && path[1] == 'm' && path[2] == 'n' &&
        path[3] == 't' && path[4] == '/' && path[5]) {
        int rest = 5;
        while (path[rest] && path[rest] != '/') rest++;
        if (path[rest] == 0) { scopy(out, "/", 256); return; }
    }
    char tmp[256];
    scopy(tmp, path, 256);
    int n = slen(tmp);
    while (n > 1 && tmp[n - 1] == '/') tmp[--n] = 0;
    while (n > 1 && tmp[n - 1] != '/') n--;
    if (n <= 1) { scopy(out, "/", 256); return; }
    tmp[n - 1] = 0;
    scopy(out, tmp, 256);
}

static int type_of(const char* name, int vfs_type) {
    if (vfs_type == 2) return 0;
    if (ends_with_ci(name, ".sef") || ends_with_ci(name, ".elf") ||
        ends_with_ci(name, ".exe")) return 3;
    if (ends_with_ci(name, ".bmp") || ends_with_ci(name, ".png") ||
        ends_with_ci(name, ".jpg") || ends_with_ci(name, ".jpeg") ||
        ends_with_ci(name, ".ico")) return 2;
    if (ends_with_ci(name, ".txt") || ends_with_ci(name, ".md") ||
        ends_with_ci(name, ".ini") || ends_with_ci(name, ".log") ||
        ends_with_ci(name, ".cfg")) return 1;
    return 4;
}
static const char* type_name(int t) {
    if (t == 0) return "Folder";
    if (t == 1) return "Text";
    if (t == 2) return "Image";
    if (t == 3) return "Exec";
    return "File";
}
static const unsigned int* type_icon(int t) {
    if (t == 0) return icon_folder;
    if (t == 1) return icon_text;
    if (t == 2) return icon_image;
    if (t == 3) return icon_shell;
    return icon_unknown;
}

static void draw_text_ellipsis(gui_canvas_t* c, int x, int y, int maxw,
                               const char* text, unsigned int fg,
                               unsigned int bg) {
    char buf[256];
    int n = slen(text);
    int maxc = maxw / 8;
    if (maxc < 1) return;
    if (n > maxc) {
        int keep = maxc > 3 ? maxc - 3 : 0;
        for (int i = 0; i < keep; i++) buf[i] = text[i];
        buf[keep] = '.'; buf[keep + 1] = '.'; buf[keep + 2] = '.';
        buf[keep + 3] = 0;
        text = buf;
    }
    gui_text(c, x, y, text, fg, bg, 1);
}


static void num_text(char* out, unsigned int v) {
    char b[16]; int n = 0;
    if (v == 0) { out[0] = '0'; out[1] = 0; return; }
    while (v && n < 15) { b[n++] = (char)('0' + v % 10); v /= 10; }
    for (int i = 0; i < n; i++) out[i] = b[n - 1 - i];
    out[n] = 0;
}
static void size_text(char* out, unsigned int v) {
    char n[16];
    if (v >= 1024u * 1024u) {
        num_text(n, v / (1024u * 1024u));
        scopy(out, n, 32); scat(out, " MB", 32);
    } else if (v >= 1024u) {
        num_text(n, v / 1024u);
        scopy(out, n, 32); scat(out, " KB", 32);
    } else {
        num_text(n, v);
        scopy(out, n, 32); scat(out, " B", 32);
    }
}
static int match_filter(const char* name) {
    if (!filter[0]) return 1;
    int np = 0, fs = 0, star = -1;
    while (name[np]) {
        if (filter[fs] == '*') { star = fs++; continue; }
        if (filter[fs] == '?' || lower(name[np]) == lower(filter[fs])) {
            np++; fs++; continue;
        }
        if (star >= 0) { fs = star + 1; np++; continue; }
        return 0;
    }
    while (filter[fs] == '*') fs++;
    return filter[fs] == 0;
}

static void sort_entries(void) {
    for (int i = 1; i < entry_count; i++) {
        fm_entry_t key = entries[i];
        int j = i - 1;
        while (j >= 0) {
            int cmp = 0;
            if (sort_mode == FM_SORT_SIZE) {
                if (entries[j].size < key.size) cmp = -1;
                else if (entries[j].size > key.size) cmp = 1;
            } else if (sort_mode == FM_SORT_TYPE) {
                cmp = (int)entries[j].type - (int)key.type;
            }
            if (cmp == 0) {
                const char* a = entries[j].name;
                const char* b = key.name;
                while (*a && lower(*a) == lower(*b)) { a++; b++; }
                cmp = (int)lower(*a) - (int)lower(*b);
            }
            if (cmp <= 0) break;
            entries[j + 1] = entries[j];
            j--;
        }
        entries[j + 1] = key;
    }
}

static void preview_clear(void) {
    preview_kind = -1;
    preview_name[0] = 0;
    preview_text[0] = 0;
    preview_thumb_ok = 0;
}
static int bmp_thumb(const char* path, unsigned int* out);


static int read_le16(const unsigned char* p) {
    return (int)p[0] | ((int)p[1] << 8);
}
static int read_le32(const unsigned char* p) {
    return (int)p[0] | ((int)p[1] << 8) | ((int)p[2] << 16) | ((int)p[3] << 24);
}

static int bmp_thumb(const char* path, unsigned int* out) {
    int fd = (int)u_open(path, U_O_RDONLY);
    if (fd < 0) return 0;
    unsigned char hdr[54];
    long got = u_read(fd, hdr, sizeof(hdr));
    if (got < 54 || hdr[0] != 'B' || hdr[1] != 'M') { u_close(fd); return 0; }
    int off = read_le32(hdr + 10);
    int w = read_le32(hdr + 18);
    int h = read_le32(hdr + 22);
    int bpp = read_le16(hdr + 28);
    int comp = read_le32(hdr + 30);
    if (w <= 0 || h == 0 || (bpp != 24 && bpp != 32) || comp != 0) {
        u_close(fd); return 0;
    }
    int top_down = h < 0;
    if (top_down) h = -h;
    int row_bytes = (w * bpp / 8 + 3) & ~3;
    unsigned char row[4096];
    for (int ty = 0; ty < FM_THUMB; ty++) {
        int sy = top_down ? (ty * h / FM_THUMB)
                          : (h - 1 - (ty * h / FM_THUMB));
        u_seek(fd, off + sy * row_bytes, U_SEEK_SET);
        if (row_bytes > (int)sizeof(row)) break;
        long rn = u_read(fd, row, (unsigned long)row_bytes);
        if (rn < row_bytes) break;
        for (int tx = 0; tx < FM_THUMB; tx++) {
            int sx = tx * w / FM_THUMB;
            int bi = sx * bpp / 8;
            unsigned int b = row[bi], g = row[bi + 1], r = row[bi + 2];
            out[ty * FM_THUMB + tx] = gui_rgb(b, g, r);
        }
    }
    u_close(fd);
    return 1;
}

static void cache_thumb(const char* path, const unsigned int* px) {
    int slot = thumb_next++ % FM_THUMB_CACHE;
    scopy(thumb_cache[slot].path, path, 256);
    for (int i = 0; i < FM_THUMB * FM_THUMB; i++)
        thumb_cache[slot].pixels[i] = px[i];
    thumb_cache[slot].valid = 1;
}

static void load_preview_cached(int index) {
    preview_clear();
    if (index < 0 || index >= entry_count) return;
    fm_entry_t* e = &entries[index];
    scopy(preview_name, e->name, 256);
    preview_kind = e->type;
    if (preview_kind == 0) return;
    char path[256];
    path_join(path, cwd, e->name);
    if (preview_kind == 1) {
        int fd = (int)u_open(path, U_O_RDONLY);
        if (fd < 0) return;
        long n = u_read(fd, preview_text, sizeof(preview_text) - 1);
        u_close(fd);
        if (n < 0) n = 0;
        preview_text[n] = 0;
    } else if (preview_kind == 2) {
        for (int i = 0; i < FM_THUMB_CACHE; i++) {
            if (thumb_cache[i].valid && streq(thumb_cache[i].path, path)) {
                for (int k = 0; k < FM_THUMB * FM_THUMB; k++)
                    preview_thumb[k] = thumb_cache[i].pixels[k];
                preview_thumb_ok = 1;
            }
        }
        if (!preview_thumb_ok) {
            if (ends_with_ci(e->name, ".bmp"))
                preview_thumb_ok = bmp_thumb(path, preview_thumb);
            else if (ends_with_ci(e->name, ".png") ||
                     ends_with_ci(e->name, ".jpg") ||
                     ends_with_ci(e->name, ".jpeg"))
                preview_thumb_ok = image_thumb(path, preview_thumb);
            if (preview_thumb_ok) cache_thumb(path, preview_thumb);
        }
        if (ends_with_ci(e->name, ".bmp"))
            scopy(preview_text, preview_thumb_ok ? "BMP image" : "BMP decode failed", sizeof(preview_text));
        else if (ends_with_ci(e->name, ".png"))
            scopy(preview_text, preview_thumb_ok ? "PNG image" : "PNG decode failed", sizeof(preview_text));
        else
            scopy(preview_text, preview_thumb_ok ? "JPEG image" : "JPEG decode failed", sizeof(preview_text));
    }
}

static void close_dir(void) {
    if (dir_fd >= 0) { u_close(dir_fd); dir_fd = -1; }
    loading = 0;
}

static void begin_dir(const char* path) {
    close_dir();
    int fd = (int)u_open(path, U_O_RDONLY);
    if (fd < 0) {
        dlg_kind = FM_DLG_MESSAGE;
        scopy(dlg_title, "Open", 64);
        scopy(dlg_text, "Cannot open directory", 256);
        return;
    }
    scopy(cwd, path[0] ? path : "/", 256);
    scopy(address, cwd, 256);
    dir_fd = fd;
    loading = 1;
    truncated = 0;
    entry_count = 0;
    selected_count = 0;
    last_sel = -1;
    scroll_row = 0;
    filter[0] = 0;
    preview_clear();
}

static void load_more(void) {
    if (!loading || dir_fd < 0) return;
    for (int i = 0; i < 48; i++) {
        u_dirent_t de;
        int r = (int)u_readdir(dir_fd, &de);
        if (r <= 0) {
            if (r < 0) {
                dlg_kind = FM_DLG_MESSAGE;
                scopy(dlg_title, "Read", 64);
                scopy(dlg_text, "Directory read failed", 256);
            }
            close_dir();
            sort_entries();
            return;
        }
        if (entry_count >= FM_MAX_ENTRIES) { truncated = 1; continue; }
        fm_entry_t* e = &entries[entry_count];
        scopy(e->name, de.name, 256);
        e->size = de.size;
        e->type = (unsigned char)type_of(de.name, de.type == 2 ? 2 : 1);
        e->selected = 0;
        entry_count++;
    }
}

static void go_dir(const char* path, int remember) {
    begin_dir(path);
    if (loading && remember) {
        if (history_pos < history_count - 1) history_count = history_pos + 1;
        if (history_count < FM_HISTORY) {
            scopy(history[history_count], path, 256);
            history_pos = history_count;
            history_count++;
        } else {
            for (int i = 1; i < FM_HISTORY; i++)
                scopy(history[i - 1], history[i], 256);
            scopy(history[FM_HISTORY - 1], path, 256);
            history_pos = FM_HISTORY - 1;
        }
    }
}

static void history_go(int dir) {
    int p = history_pos + dir;
    if (p < 0 || p >= history_count) return;
    history_pos = p;
    begin_dir(history[p]);
}

static void refresh_dir(void) {
    char path[256];
    scopy(path, cwd, 256);
    begin_dir(path);
}


static void select_index(int idx, int ctrl, int shift) {
    if (idx < 0 || idx >= entry_count) return;
    if (shift && last_sel >= 0) {
        int a = last_sel < idx ? last_sel : idx;
        int b = last_sel < idx ? idx : last_sel;
        for (int i = 0; i < entry_count; i++)
            entries[i].selected = (i >= a && i <= b);
    } else if (ctrl) {
        entries[idx].selected = !entries[idx].selected;
    } else {
        for (int i = 0; i < entry_count; i++) entries[i].selected = 0;
        entries[idx].selected = 1;
    }
    last_sel = idx;
    selected_count = 0;
    for (int i = 0; i < entry_count; i++) if (entries[i].selected) selected_count++;
    load_preview_cached(idx);
}
static int selected_first(void) {
    for (int i = 0; i < entry_count; i++) if (entries[i].selected) return i;
    return -1;
}
static int visible_index(int vi) {
    int n = 0;
    for (int i = 0; i < entry_count; i++) {
        if (!match_filter(entries[i].name)) continue;
        if (n == vi) return i;
        n++;
    }
    return -1;
}

static void unique_child(char* out, const char* name) {
    for (int n = 1; n < 100; n++) {
        char nm[32];
        if (n == 1) scopy(nm, name, 32);
        else {
            scopy(nm, name, 32);
            char num[8]; num_text(num, (unsigned int)n);
            scat(nm, num, 32);
        }
        path_join(out, cwd, nm);
        int fd = (int)u_open(out, U_O_RDONLY);
        if (fd < 0) return;
        u_close(fd);
    }
}

static void message_box(const char* title, const char* text) {
    dlg_kind = FM_DLG_MESSAGE;
    scopy(dlg_title, title, 64);
    scopy(dlg_text, text, 256);
}

static void new_file(void) {
    char path[256];
    unique_child(path, "NEW.TXT");
    int fd = (int)u_open(path, U_O_CREAT | U_O_WRONLY | U_O_TRUNC);
    if (fd < 0) { message_box("New File", "Create failed"); return; }
    u_close(fd);
    refresh_dir();
}
static void new_dir(void) {
    char path[256];
    unique_child(path, "NEWDIR");
    if (u_mkdir(path) != 0) { message_box("New Folder", "Create failed"); return; }
    refresh_dir();
}

static int delete_tree(const char* path) {
    int fd = (int)u_open(path, U_O_RDONLY);
    if (fd >= 0) {
        for (;;) {
            u_dirent_t de;
            int r = (int)u_readdir(fd, &de);
            if (r <= 0) break;
            char child[256];
            path_join(child, path, de.name);
            if (de.type == 2) delete_tree(child);
            else u_unlink(child);
        }
        u_close(fd);
    }
    return (int)u_unlink(path);
}

static int copy_file(const char* src, const char* dst) {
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
        long w = u_write(out, buf, (unsigned long)n);
        if (w != n) break;
    }
    u_close(in); u_close(out);
    return ok ? 0 : -1;
}

static int copy_tree(const char* src, const char* dst) {
    int fd = (int)u_open(src, U_O_RDONLY);
    if (fd < 0) return copy_file(src, dst);
    if (u_mkdir(dst) != 0) {
        int check = (int)u_open(dst, U_O_RDONLY);
        if (check < 0) { u_close(fd); return -1; }
        u_close(check);
    }
    for (;;) {
        u_dirent_t de;
        int r = (int)u_readdir(fd, &de);
        if (r <= 0) break;
        char s[256], d[256];
        path_join(s, src, de.name);
        path_join(d, dst, de.name);
        if (de.type == 2) copy_tree(s, d);
        else copy_file(s, d);
    }
    u_close(fd);
    return 0;
}

static void do_copy(int cut) {
    int i = selected_first();
    if (i < 0) return;
    path_join(clip_path, cwd, entries[i].name);
    clip_cut = cut;
}
static void do_paste(void) {
    if (!clip_path[0]) return;
    char dst[256];
    path_join(dst, cwd, base_name(clip_path));
    if (streq(clip_path, dst)) return;
    int ok;
    u_stat_t st;
    if (u_stat(clip_path, &st) == 0 && st.type == 2)
        ok = copy_tree(clip_path, dst);
    else
        ok = copy_file(clip_path, dst);
    if (ok == 0 && clip_cut) {
        delete_tree(clip_path);
        clip_cut = 0;
    }
    refresh_dir();
}

static void open_entry(int idx) {
    if (idx < 0 || idx >= entry_count) return;
    char path[256];
    path_join(path, cwd, entries[idx].name);
    if (entries[idx].type == 0) {
        go_dir(path, 1);
        return;
    }
    if (entries[idx].type == 3) {
        u_spawn(path);
        return;
    }
    load_preview_cached(idx);
}

static void delete_selected(void) {
    int n = 0;
    for (int i = 0; i < entry_count; i++) if (entries[i].selected) n++;
    if (n == 0) return;
    dlg_kind = FM_DLG_DELETE;
    scopy(dlg_title, "Delete", 64);
    char msg[128];
    scopy(msg, "Delete ", 128);
    scat(msg, n == 1 ? "selected item?" : "selected items?", 128);
    scopy(dlg_text, msg, 256);
}

static void do_delete_confirmed(void) {
    for (int i = 0; i < entry_count; i++) {
        if (!entries[i].selected) continue;
        char path[256];
        path_join(path, cwd, entries[i].name);
        delete_tree(path);
    }
    refresh_dir();
}

static void do_rename_confirmed(void) {
    int i = selected_first();
    if (i < 0 || !dlg_input[0]) return;
    char oldp[256], newp[256];
    path_join(oldp, cwd, entries[i].name);
    path_join(newp, cwd, dlg_input);
    if (u_rename(oldp, newp) != 0) message_box("Rename", "Rename failed");
    else refresh_dir();
}

static void open_rename_dialog(void) {
    int i = selected_first();
    if (i < 0) return;
    dlg_kind = FM_DLG_RENAME;
    dlg_select_all = 1;
    scopy(dlg_title, "Rename", 64);
    scopy(dlg_text, "Enter a new name:", 256);
    scopy(dlg_input, entries[i].name, 64);
}

static void open_props_dialog(void) {
    int i = selected_first();
    if (i < 0) return;
    dlg_kind = FM_DLG_PROPS;
    scopy(dlg_title, "Properties", 64);
    char path[256], sz[32];
    path_join(path, cwd, entries[i].name);
    size_text(sz, entries[i].size);
    scopy(dlg_text, "Name: ", 256);
    scat(dlg_text, entries[i].name, 256);
    scat(dlg_text, "\nPath: ", 256);
    scat(dlg_text, path, 256);
    scat(dlg_text, "\nSize: ", 256);
    scat(dlg_text, sz, 256);
    scat(dlg_text, "\nType: ", 256);
    scat(dlg_text, type_name(entries[i].type), 256);
    scat(dlg_text, "\nModified: --\nPermissions: ", 256);
    scat(dlg_text, entries[i].type == 3 ? "R-X (execute)" : "R--", 256);
}

static void ctx_add(const char* text, int action) {
    if (ctx_count >= 10) return;
    ctx_items[ctx_count] = text;
    ctx_actions[ctx_count++] = action;
}
static void open_context(int x, int y) {
    ctx_open = 1;
    ctx_x = x; ctx_y = y;
    ctx_count = 0;
    int i = selected_first();
    if (i >= 0) {
        ctx_add("Open", FM_CTX_OPEN);
        if (entries[i].type == 3) ctx_add("Run", FM_CTX_RUN);
        ctx_add("Rename", FM_CTX_RENAME);
        ctx_add("Delete", FM_CTX_DELETE);
        ctx_add("Copy", FM_CTX_COPY);
        ctx_add("Cut", FM_CTX_CUT);
        if (clip_path[0]) ctx_add("Paste", FM_CTX_PASTE);
        ctx_add("Properties", FM_CTX_PROPS);
    } else {
        ctx_add("New File", FM_CTX_NEWFILE);
        ctx_add("New Folder", FM_CTX_NEWDIR);
        if (clip_path[0]) ctx_add("Paste", FM_CTX_PASTE);
        ctx_add("Refresh", FM_CTX_REFRESH);
    }
    int h = ctx_count * 18 + 4;
    if (ctx_x + 140 > FM_W) ctx_x = FM_W - 140;
    if (ctx_y + h > FM_H) ctx_y = FM_H - h;
}
static void close_context(void) { ctx_open = 0; ctx_count = 0; }
static int context_at(int x, int y) {
    if (!ctx_open || x < ctx_x || x >= ctx_x + 140) return -1;
    int i = (y - ctx_y - 2) / 18;
    if (i < 0 || i >= ctx_count) return -1;
    return i;
}
static void context_action(int a) {
    if (a == FM_CTX_OPEN) open_entry(selected_first());
    else if (a == FM_CTX_RUN) {
        int i = selected_first();
        if (i >= 0) {
            char p[256]; path_join(p, cwd, entries[i].name);
            u_spawn(p);
        }
    } else if (a == FM_CTX_RENAME) open_rename_dialog();
    else if (a == FM_CTX_DELETE) delete_selected();
    else if (a == FM_CTX_COPY) do_copy(0);
    else if (a == FM_CTX_CUT) do_copy(1);
    else if (a == FM_CTX_PASTE) do_paste();
    else if (a == FM_CTX_PROPS) open_props_dialog();
    else if (a == FM_CTX_NEWFILE) new_file();
    else if (a == FM_CTX_NEWDIR) new_dir();
    else if (a == FM_CTX_REFRESH) refresh_dir();
    close_context();
}

/* ---------- 绘制 ---------- */
static void draw_button(gui_canvas_t* c, int x, int y, int w, int h,
                        const char* text, int active) {
    gui_fill_rect(c, x, y, w, h, active ? gui_rgb(200, 200, 200)
                                      : gui_rgb(192, 192, 192));
    gui_hline(c, x, y, w, gui_rgb(235, 235, 235));
    gui_vline(c, x, y, h, gui_rgb(235, 235, 235));
    gui_hline(c, x, y + h - 1, w, gui_rgb(80, 80, 80));
    gui_vline(c, x + w - 1, y, h, gui_rgb(80, 80, 80));
    int tw = slen(text) * 8;
    gui_text(c, x + (w - tw) / 2, y + (h - 16) / 2, text,
             gui_rgb(0, 0, 0), active ? gui_rgb(200, 200, 200)
                                      : gui_rgb(192, 192, 192), 1);
}

static int visible_count(void) {
    int n = 0;
    for (int i = 0; i < entry_count; i++)
        if (match_filter(entries[i].name)) n++;
    return n;
}

static int split_visible_at(int x, int y) {
    int lx = 132, lw = FM_W - 214 - 132;
    if (x < lx || x >= lx + lw || y < 94 || y >= FM_H - 24) return -1;
    int gap = 6, colw = (lw - gap) / 2;
    int col = (x >= lx + colw + gap) ? 1 : 0;
    int row = (y - 94) / 18 + scroll_row;
    int half = (visible_count() + 1) / 2;
    int vi = row + (col ? half : 0);
    return visible_index(vi);
}

static int list_row_at(int x, int y) {
    if (x < 134 || x >= FM_W - 214) return -1;
    if (y < 94 || y >= FM_H - 24) return -1;
    int row = (y - 94) / 18 + scroll_row;
    return visible_index(row);
}

static void draw_preview(gui_canvas_t* c) {
    int x = FM_W - 210;
    gui_fill_rect(c, x, 70, 210, FM_H - 94, gui_rgb(192, 192, 192));
    gui_rect(c, x, 70, 210, FM_H - 94, gui_rgb(96, 96, 96));
    gui_text(c, x + 8, 76, "Preview", gui_rgb(0, 0, 0),
             gui_rgb(192, 192, 192), 1);
    if (preview_name[0] == 0) {
        gui_text(c, x + 8, 100, "No selection", gui_rgb(80, 80, 80),
                 gui_rgb(192, 192, 192), 1);
        return;
    }
    gui_text(c, x + 8, 96, preview_name, gui_rgb(0, 0, 0),
             gui_rgb(192, 192, 192), 1);
    int y = 120;
    if (preview_kind == 0) {
        gui_draw_icon(c, x + 85, y, 32, icon_folder);
    } else if (preview_kind == 2 && preview_thumb_ok) {
        for (int ty = 0; ty < 96; ty++) {
            for (int tx = 0; tx < 96; tx++) {
                int sx = tx * FM_THUMB / 96;
                int sy = ty * FM_THUMB / 96;
                gui_pixel(c, x + 56 + tx, y + ty,
                          preview_thumb[sy * FM_THUMB + sx]);
            }
        }
        y += 104;
    } else if (preview_kind == 1) {
        char line[40];
        int li = 0, lp = 0;
        for (int i = 0; i < 1024 && preview_text[i] && li < 16; i++) {
            char ch = preview_text[i];
            if (ch == '\n' || lp >= 32) {
                line[lp] = 0;
                gui_text(c, x + 8, y + li * 16, line, gui_rgb(0, 0, 0),
                         gui_rgb(192, 192, 192), 1);
                li++; lp = 0;
                if (ch == '\n') continue;
            }
            if (ch >= 32 && ch < 127) line[lp++] = ch;
        }
        if (lp && li < 16) {
            line[lp] = 0;
            gui_text(c, x + 8, y + li * 16, line, gui_rgb(0, 0, 0),
                     gui_rgb(192, 192, 192), 1);
        }
    } else {
        gui_draw_icon(c, x + 85, y, 32, type_icon(preview_kind));
        if (preview_kind == 2 && preview_text[0])
            gui_text(c, x + 8, y + 40, preview_text, gui_rgb(0, 0, 0),
                     gui_rgb(192, 192, 192), 1);
    }
}

static void draw_context(gui_canvas_t* c) {
    if (!ctx_open) return;
    int h = ctx_count * 18 + 4;
    gui_fill_rect(c, ctx_x, ctx_y, 140, h, gui_rgb(210, 210, 210));
    gui_rect(c, ctx_x, ctx_y, 140, h, gui_rgb(80, 80, 80));
    for (int i = 0; i < ctx_count; i++) {
        gui_text(c, ctx_x + 8, ctx_y + 3 + i * 18, ctx_items[i],
                 gui_rgb(0, 0, 0), gui_rgb(210, 210, 210), 1);
    }
}

static void draw_dialog(gui_canvas_t* c) {
    if (!dlg_kind) return;
    int w = 390, h = dlg_kind == FM_DLG_PROPS ? 200 : 150;
    int x = (FM_W - w) / 2, y = (FM_H - h) / 2;
    gui_fill_rect(c, x, y, w, h, gui_rgb(192, 192, 192));
    gui_rect(c, x, y, w, h, gui_rgb(0, 0, 0));
    gui_fill_rect(c, x + 2, y + 2, w - 4, 20, gui_rgb(128, 0, 0));
    gui_text(c, x + 8, y + 4, dlg_title, gui_rgb(255, 255, 255),
             gui_rgb(128, 0, 0), 1);
    int ty = y + 34;
    if (dlg_kind == FM_DLG_PROPS) {
        int li = 0, p = 0;
        char line[64];
        for (int i = 0; i < 256 && dlg_text[i]; i++) {
            if (dlg_text[i] == '\n' || p >= 60) {
                line[p] = 0;
                gui_text(c, x + 12, ty + li * 16, line, gui_rgb(0, 0, 0),
                         gui_rgb(192, 192, 192), 1);
                li++; p = 0;
                if (dlg_text[i] == '\n') continue;
            }
            line[p++] = dlg_text[i];
        }
        if (p) { line[p] = 0; gui_text(c, x + 12, ty + li * 16, line,
                                       gui_rgb(0, 0, 0), gui_rgb(192, 192, 192), 1); }
    } else {
        gui_text(c, x + 12, ty, dlg_text, gui_rgb(0, 0, 0),
                 gui_rgb(192, 192, 192), 1);
    }
    if (dlg_kind == FM_DLG_RENAME) {
        gui_fill_rect(c, x + 20, y + 78, w - 40, 22, gui_rgb(255, 255, 255));
        gui_rect(c, x + 20, y + 78, w - 40, 22, gui_rgb(80, 80, 80));
        gui_text(c, x + 24, y + 81, dlg_input, gui_rgb(0, 0, 0),
                 gui_rgb(255, 255, 255), 1);
    }
    draw_button(c, x + w - 170, y + h - 34, 70, 24,
                dlg_kind == FM_DLG_PROPS ? "OK" : "OK", 0);
    if (dlg_kind != FM_DLG_MESSAGE && dlg_kind != FM_DLG_PROPS)
        draw_button(c, x + w - 90, y + h - 34, 70, 24, "Cancel", 0);
}

static void render(void) {
    need_render = 0;
    gui_canvas_t c = win.canvas;
    gui_fill_rect(&c, 0, 0, FM_W, FM_H, gui_rgb(192, 192, 192));
    /* 菜单栏 */
    gui_fill_rect(&c, 0, 0, FM_W, 20, gui_rgb(192, 192, 192));
    gui_text(&c, 6, 2, "File   Edit   View   Go   Help", gui_rgb(0, 0, 0),
             gui_rgb(192, 192, 192), 1);
    /* 工具栏 */
    draw_button(&c, 4, 22, 48, 22, "Back", 0);
    draw_button(&c, 54, 22, 48, 22, "Fwd", 0);
    draw_button(&c, 104, 22, 42, 22, "Up", 0);
    draw_button(&c, 148, 22, 50, 22, "New", 0);
    draw_button(&c, 200, 22, 54, 22,
                view_mode == FM_VIEW_LIST ? "List" :
                view_mode == FM_VIEW_ICONS ? "Icons" : "Split", 0);
    draw_button(&c, 256, 22, 54, 22, "Sort", 0);
    draw_button(&c, 312, 22, 64, 22, "Refresh", 0);
    /* 地址栏 */
    gui_text(&c, 6, 48, "Address:", gui_rgb(0, 0, 0), gui_rgb(192, 192, 192), 1);
    gui_fill_rect(&c, 80, 46, FM_W - 298, 22, gui_rgb(255, 255, 255));
    gui_rect(&c, 80, 46, FM_W - 298, 22, gui_rgb(80, 80, 80));
    draw_text_ellipsis(&c, 84, 49, FM_W - 306,
                       address_edit ? address : cwd,
                       gui_rgb(0, 0, 0), gui_rgb(255, 255, 255));
    gui_fill_rect(&c, FM_W - 210, 46, 202, 22, gui_rgb(255, 255, 255));
    gui_rect(&c, FM_W - 210, 46, 202, 22, gui_rgb(80, 80, 80));
    gui_text(&c, FM_W - 204, 49,
             search_edit ? search_buf : (filter[0] ? filter : "Search"),
             gui_rgb(0, 0, 0), gui_rgb(255, 255, 255), 1);
    /* 侧边栏 */
    gui_fill_rect(&c, 0, 70, 128, FM_H - 94, gui_rgb(210, 210, 210));
    gui_vline(&c, 127, 70, FM_H - 94, gui_rgb(96, 96, 96));
    gui_draw_icon(&c, 10, 78, 16, icon_computer);
    gui_text(&c, 32, 78, "My Computer", gui_rgb(0, 0, 0), gui_rgb(210, 210, 210), 1);
    gui_draw_icon(&c, 10, 108, 16, icon_folder);
    gui_text(&c, 32, 108, "My Documents", gui_rgb(0, 0, 0), gui_rgb(210, 210, 210), 1);
    gui_draw_icon(&c, 10, 138, 16, icon_folder);
    gui_text(&c, 32, 138, "Projects", gui_rgb(0, 0, 0), gui_rgb(210, 210, 210), 1);
    gui_draw_icon(&c, 10, 168, 16, icon_drive);
    gui_text(&c, 32, 168, "Root", gui_rgb(0, 0, 0), gui_rgb(210, 210, 210), 1);
    gui_draw_icon(&c, 10, 198, 16, icon_computer);
    gui_text(&c, 32, 198, "Network", gui_rgb(128, 128, 128), gui_rgb(210, 210, 210), 1);
    gui_draw_icon(&c, 10, 228, 16, icon_floppy);
    gui_text(&c, 32, 228, "Floppy A:", gui_rgb(0, 0, 0), gui_rgb(210, 210, 210), 1);
    gui_draw_icon(&c, 10, 258, 16, icon_cd);
    gui_text(&c, 32, 258, "CD-ROM", gui_rgb(0, 0, 0), gui_rgb(210, 210, 210), 1);
    int my = 284;
    for (int i = 0; i < u_mount_count && my + 18 < FM_H - 24; i++) {
        if (streq(u_mounts_list[i].path, "/")) continue;
        gui_draw_icon(&c, 10, my, 16, icon_drive);
        draw_text_ellipsis(&c, 32, my, 92, u_mounts_list[i].dev,
                           gui_rgb(0, 0, 0), gui_rgb(210, 210, 210));
        my += 24;
    }
    /* 文件区 */
    int lx = 132, lw = FM_W - 214 - 132;
    if (view_mode == FM_VIEW_ICONS) {
        int col = 0, row = 0;
        for (int i = 0; i < entry_count; i++) {
            if (!match_filter(entries[i].name)) continue;
            int ix = lx + 8 + col * 92;
            int iy = 76 + row * 88;
            if (iy + 72 > FM_H - 24) break;
            if (entries[i].selected) {
                gui_fill_rect(&c, ix - 4, iy - 4, 76, 76, gui_rgb(128, 0, 0));
            }
            gui_draw_icon(&c, ix + 16, iy, 32, type_icon(entries[i].type));
            draw_text_ellipsis(&c, ix, iy + 36, 80, entries[i].name,
                               entries[i].selected ? gui_rgb(255, 255, 255) : gui_rgb(0, 0, 0),
                               entries[i].selected ? gui_rgb(128, 0, 0) : gui_rgb(255, 255, 255));
            col++;
            if (col >= 5) { col = 0; row++; }
        }
    } else if (view_mode == FM_VIEW_SPLIT) {
        int gap = 6, colw = (lw - gap) / 2;
        int total = visible_count();
        int half = (total + 1) / 2;
        for (int col = 0; col < 2; col++) {
            int cx = lx + col * (colw + gap);
            gui_fill_rect(&c, cx, 70, colw, FM_H - 94, gui_rgb(255, 255, 255));
            gui_fill_rect(&c, cx, 70, colw, 22, gui_rgb(210, 210, 210));
            gui_text(&c, cx + 6, 74, "Name", gui_rgb(0, 0, 0), gui_rgb(210, 210, 210), 1);
            gui_text(&c, cx + colw - 52, 74, "Size", gui_rgb(0, 0, 0), gui_rgb(210, 210, 210), 1);
            for (int row = 0; row < 22; row++) {
                int vi = row + scroll_row + (col ? half : 0);
                if (vi >= total) break;
                int idx = visible_index(vi);
                if (idx < 0) break;
                int y = 94 + row * 18;
                if (y + 18 > FM_H - 24) break;
                if (entries[idx].selected)
                    gui_fill_rect(&c, cx, y, colw, 18, gui_rgb(128, 0, 0));
                gui_draw_icon(&c, cx + 4, y + 1, 16, type_icon(entries[idx].type));
                draw_text_ellipsis(&c, cx + 24, y + 1, colw - 82,
                                   entries[idx].name,
                                   entries[idx].selected ? gui_rgb(255, 255, 255) : gui_rgb(0, 0, 0),
                                   entries[idx].selected ? gui_rgb(128, 0, 0) : gui_rgb(255, 255, 255));
                char sz[32]; size_text(sz, entries[idx].size);
                gui_text(&c, cx + colw - 52, y + 1, sz,
                         entries[idx].selected ? gui_rgb(255, 255, 255) : gui_rgb(0, 0, 0),
                         entries[idx].selected ? gui_rgb(128, 0, 0) : gui_rgb(255, 255, 255), 1);
            }
        }
    } else {
        gui_fill_rect(&c, lx, 70, lw, FM_H - 94, gui_rgb(255, 255, 255));
        gui_fill_rect(&c, lx, 70, lw, 22, gui_rgb(210, 210, 210));
        gui_text(&c, lx + 6, 74, "Name", gui_rgb(0, 0, 0), gui_rgb(210, 210, 210), 1);
        gui_text(&c, lx + lw - 210, 74, "Size", gui_rgb(0, 0, 0), gui_rgb(210, 210, 210), 1);
        gui_text(&c, lx + lw - 150, 74, "Type", gui_rgb(0, 0, 0), gui_rgb(210, 210, 210), 1);
        gui_text(&c, lx + lw - 70, 74, "Modified", gui_rgb(0, 0, 0), gui_rgb(210, 210, 210), 1);
        int vi = 0;
        for (int i = 0; i < entry_count; i++) {
            if (!match_filter(entries[i].name)) continue;
            if (vi < scroll_row) { vi++; continue; }
            int y = 94 + (vi - scroll_row) * 18;
            if (y + 18 > FM_H - 24) break;
            if (entries[i].selected)
                gui_fill_rect(&c, lx, y, lw, 18, gui_rgb(128, 0, 0));
            gui_draw_icon(&c, lx + 4, y + 1, 16, type_icon(entries[i].type));
            draw_text_ellipsis(&c, lx + 24, y + 1, lw - 240,
                               entries[i].name,
                               entries[i].selected ? gui_rgb(255, 255, 255) : gui_rgb(0, 0, 0),
                               entries[i].selected ? gui_rgb(128, 0, 0) : gui_rgb(255, 255, 255));
            char sz[32]; size_text(sz, entries[i].size);
            unsigned int rfg = entries[i].selected ? gui_rgb(255, 255, 255) : gui_rgb(0, 0, 0);
            unsigned int rbg = entries[i].selected ? gui_rgb(128, 0, 0) : gui_rgb(255, 255, 255);
            gui_text(&c, lx + lw - 210, y + 1, sz, rfg, rbg, 1);
            gui_text(&c, lx + lw - 150, y + 1, type_name(entries[i].type), rfg, rbg, 1);
            gui_text(&c, lx + lw - 70, y + 1, "--", rfg, rbg, 1);
            vi++;
        }
    }
    draw_preview(&c);
    /* 状态栏 */
    gui_fill_rect(&c, 0, FM_H - 22, FM_W, 22, gui_rgb(192, 192, 192));
    gui_hline(&c, 0, FM_H - 22, FM_W, gui_rgb(235, 235, 235));
    char status[160], n1[16], n2[16], n3[32];
    unsigned int total_size = 0;
    for (int i = 0; i < entry_count; i++) total_size += entries[i].size;
    num_text(n1, (unsigned int)entry_count);
    num_text(n2, (unsigned int)selected_count);
    size_text(n3, total_size);
    scopy(status, n1, 160); scat(status, " objects   ", 160);
    scat(status, n2, 160); scat(status, " selected   total ", 160);
    scat(status, n3, 160);
    if (loading) scat(status, "   Loading...", 160);
    if (truncated) scat(status, "   (truncated)", 160);
    if (filter[0]) { scat(status, "   Filter: ", 160); scat(status, filter, 160); }
    gui_text(&c, 6, FM_H - 19, status, gui_rgb(0, 0, 0), gui_rgb(192, 192, 192), 1);
    draw_context(&c);
    draw_dialog(&c);
    gui_window_dirty(&win, 0, 0, FM_W, FM_H);
}

static void open_selected(void) {
    int i = selected_first();
    if (i >= 0) open_entry(i);
}

static void click_entry(int x, int y) {
    int idx = -1;
    if (view_mode == FM_VIEW_ICONS) {
        int lx = 132;
        int col = (x - lx - 8) / 92;
        int row = (y - 76) / 88;
        if (col >= 0 && col < 5 && row >= 0) {
            int vi = 0;
            for (int i = 0; i < entry_count; i++) {
                if (!match_filter(entries[i].name)) continue;
                if (vi == row * 5 + col) { idx = i; break; }
                vi++;
            }
        }
    } else if (view_mode == FM_VIEW_SPLIT) {
        idx = split_visible_at(x, y);
    } else {
        idx = list_row_at(x, y);
    }
    if (idx < 0) return;
    int mods = (int)u_key_mods();
    select_index(idx, (mods & 2) != 0, (mods & 1) != 0);
    unsigned long now = u_uptime_ms();
    if (last_click_entry == idx && now - last_click_ms < 1500) {
        last_click_entry = -1;
        open_entry(idx);
    } else {
        last_click_entry = idx;
        last_click_ms = now;
    }
}

static void toolbar_click(int x, int y) {
    if (y < 22 || y >= 44) return;
    if (x >= 4 && x < 52) history_go(-1);
    else if (x >= 54 && x < 102) history_go(1);
    else if (x >= 104 && x < 146) {
        char p[256]; path_parent(p, cwd); go_dir(p, 1);
    } else if (x >= 148 && x < 198) open_context(x, 44);
    else if (x >= 200 && x < 254) view_mode = (view_mode + 1) % 3;
    else if (x >= 256 && x < 310) sort_mode = (sort_mode + 1) % 3;
    else if (x >= 312 && x < 376) refresh_dir();
}

static void sidebar_click(int x, int y) {
    if (x >= 128) return;
    if (y >= 74 && y < 104) go_dir("/", 1);
    else if (y >= 104 && y < 134) go_dir("/DOCS", 1);
    else if (y >= 134 && y < 164) go_dir("/PROJECT", 1);
    else if (y >= 164 && y < 194) go_dir("/", 1);
    else if (y >= 224 && y < 254) message_box("Floppy A:", "No disk in drive A:");
    else if (y >= 254 && y < 284) message_box("CD-ROM", "No media in CD-ROM");
    else {
        int my = 284;
        for (int i = 0; i < u_mount_count; i++) {
            if (streq(u_mounts_list[i].path, "/")) continue;
            if (y >= my && y < my + 22) { go_dir(u_mounts_list[i].path, 1); return; }
            my += 24;
        }
    }
}

static void dialog_click(int x, int y) {
    int w = 390, h = dlg_kind == FM_DLG_PROPS ? 200 : 150;
    int dx = (FM_W - w) / 2, dy = (FM_H - h) / 2;
    int bx = dx + w - 170, by = dy + h - 34;
    if (x >= bx && x < bx + 70 && y >= by && y < by + 24) {
        if (dlg_kind == FM_DLG_RENAME) do_rename_confirmed();
        else if (dlg_kind == FM_DLG_DELETE) do_delete_confirmed();
        dlg_kind = FM_DLG_NONE;
        refresh_dir();
    } else if (dlg_kind != FM_DLG_MESSAGE && dlg_kind != FM_DLG_PROPS &&
               x >= bx + 80 && x < bx + 150 && y >= by && y < by + 24) {
        dlg_kind = FM_DLG_NONE;
    }
}

static void handle_key(int key) {
    if (dlg_kind) {
        if (dlg_kind == FM_DLG_RENAME) {
            int n = slen(dlg_input);
            if (key == FM_KEY_ESC) { dlg_kind = FM_DLG_NONE; return; }
            if (key == '\n') { do_rename_confirmed(); dlg_kind = FM_DLG_NONE; refresh_dir(); return; }
            if (key == '\b') {
                if (dlg_select_all) { dlg_input[0] = 0; dlg_select_all = 0; }
                else if (n) dlg_input[n - 1] = 0;
                return;
            }
            if (key >= 32 && key < 127 && n < 63) {
                if (dlg_select_all) { n = 0; dlg_input[0] = 0; dlg_select_all = 0; }
                dlg_input[n] = (char)key; dlg_input[n + 1] = 0;
            }
        } else if (key == FM_KEY_ESC) {
            dlg_kind = FM_DLG_NONE;
        }
        return;
    }
    if (address_edit) {
        int n = slen(address);
        if (key == FM_KEY_ESC) { address_edit = 0; return; }
        if (key == '\n') {
            address_edit = 0;
            go_dir(address, 1);
            return;
        }
        if (key == '\b') {
            if (address_select_all) { address[0] = 0; address_select_all = 0; }
            else if (n) address[n - 1] = 0;
            return;
        }
        if (key >= 32 && key < 127 && n < 255) {
            if (address_select_all) { n = 0; address[0] = 0; address_select_all = 0; }
            address[n] = (char)key; address[n + 1] = 0;
        }
        return;
    }
    if (search_edit) {
        int n = slen(search_buf);
        if (key == FM_KEY_ESC) { search_edit = 0; search_buf[0] = 0; filter[0] = 0; return; }
        if (key == '\n') { search_edit = 0; scopy(filter, search_buf, 64); return; }
        if (key == '\b') { if (n) search_buf[n - 1] = 0; scopy(filter, search_buf, 64); return; }
        if (key >= 32 && key < 127 && n < 63) {
            search_buf[n] = (char)key; search_buf[n + 1] = 0;
            scopy(filter, search_buf, 64);
        }
        return;
    }
    if (ctx_open) {
        if (key == FM_KEY_ESC) close_context();
        return;
    }
    int mods = (int)u_key_mods();
    if ((mods & 2) && (key == 'a' || key == 'A')) {
        for (int i = 0; i < entry_count; i++) entries[i].selected = 1;
        selected_count = entry_count;
        return;
    }
    if ((mods & 2) && (key == 'f' || key == 'F')) {
        search_edit = 1;
        search_buf[0] = 0;
        filter[0] = 0;
        return;
    }
    if ((mods & 2) && (key == 'l' || key == 'L')) {
        address_edit = 1;
        address_select_all = 1;
        scopy(address, cwd, 256);
        return;
    }
    if ((mods & 2) && (key == 'c' || key == 'C')) { do_copy(0); return; }
    if ((mods & 2) && (key == 'x' || key == 'X')) { do_copy(1); return; }
    if ((mods & 2) && (key == 'v' || key == 'V')) { do_paste(); return; }
    if (key == FM_KEY_F2) { open_rename_dialog(); return; }
    if (key == FM_KEY_F5) { refresh_dir(); return; }
    if (key == FM_KEY_DELETE) { delete_selected(); return; }
    if (key == FM_KEY_ESC) { close_context(); dlg_kind = FM_DLG_NONE; return; }
    if (key == '\n') { open_selected(); return; }
    if (key == '\b') { char p[256]; path_parent(p, cwd); go_dir(p, 1); return; }
    int cur = selected_first();
    if (key == FM_KEY_UP) {
        int vi = 0;
        for (int i = 0; i < entry_count; i++) if (match_filter(entries[i].name)) {
            if (entries[i].selected) break;
            vi++;
        }
        if (vi > 0) select_index(visible_index(vi - 1), 0, 0);
    } else if (key == FM_KEY_DOWN) {
        int vi = 0;
        for (int i = 0; i < entry_count; i++) if (match_filter(entries[i].name)) {
            if (entries[i].selected) break;
            vi++;
        }
        select_index(visible_index(vi + 1), 0, 0);
    } else if (key == FM_KEY_PGUP) {
        scroll_row -= 10; if (scroll_row < 0) scroll_row = 0;
    } else if (key == FM_KEY_PGDN) {
        scroll_row += 10;
    }
    (void)cur;
}

static void handle_event(gui_event_t* ev) {
    if (ev->type == SODA_EV_CLOSE) u_exit(0);
    if (ev->type == SODA_EV_KEY) {
        handle_key(ev->key);
        render();
        return;
    }
    if (ev->type == SODA_EV_MOUSE_DOWN || ev->type == SODA_EV_MOUSE_UP) {
        int x = ev->x, y = ev->y;
        if (ev->type == SODA_EV_MOUSE_UP) return;
        if (dlg_kind) { dialog_click(x, y); render(); return; }
        if (ctx_open) {
            int i = context_at(x, y);
            if (i >= 0) context_action(ctx_actions[i]);
            else close_context();
            render();
            return;
        }
        if (y >= FM_H - 22) return;
        if (x >= FM_W - 210 && y < 70) {
            if (y >= 46 && y < 68) { search_edit = 1; search_buf[0] = 0; render(); }
            return;
        }
        if (y < 20) return;
        if (y < 44) { toolbar_click(x, y); render(); return; }
        if (y < 70) {
            if (y >= 46 && x >= 80 && x < FM_W - 298) {
                address_edit = 1;
                address_select_all = 1;
                scopy(address, cwd, 256);
                render();
            } else if (y >= 46 && x >= FM_W - 210) {
                search_edit = 1; search_buf[0] = 0; filter[0] = 0; render();
            }
            return;
        }
        if (y >= 70 && y < 94 && x >= 132 && x < FM_W - 214) {
            int lw = FM_W - 214 - 132;
            if (x < 132 + lw - 210) sort_mode = FM_SORT_NAME;
            else if (x < 132 + lw - 150) sort_mode = FM_SORT_SIZE;
            else sort_mode = FM_SORT_TYPE;
            sort_entries();
            render();
            return;
        }
        if (x < 128) { sidebar_click(x, y); render(); return; }
        if (ev->buttons & 6) {
            click_entry(x, y);
            open_context(x, y);
            render();
            return;
        }
        if (x >= FM_W - 210) return;
        click_entry(x, y);
        render();
    }
}

int user_main(void) {
    if (gui_window_create(&win, FM_W, FM_H, "My Computer") != 0) u_exit(10);
    image_init();
    u_mount_count = (int)u_mounts(u_mounts_list, U_MOUNT_MAX);
    if (u_mount_count < 0) u_mount_count = 0;
    if (u_mount_count > U_MOUNT_MAX) u_mount_count = U_MOUNT_MAX;
    history_pos = -1;
    history_count = 0;
    go_dir("/", 1);
    need_render = 1;
    for (;;) {
        if (loading) {
            load_more();
            need_render = 1;
        }
        gui_event_t ev;
        while (gui_window_poll(&win, &ev)) handle_event(&ev);
        if (need_render) {
            need_render = 0;
            render();
        }
        u_sleep(16);
    }
}
