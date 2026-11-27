/* fat.c - FAT12/16/32 文件系统驱动 */
#include "fat.h"
#include "blockdev.h"
#include "heap.h"
#include "lib.h"
#include "kernel.h"

typedef struct {
    block_device_t* bdev;
    uint32_t fat_start;
    uint32_t fat_sectors;
    uint32_t root_start;
    uint32_t root_sectors;
    uint32_t data_start;
    uint32_t cluster_count;
    uint32_t root_cluster;
    uint32_t total_sectors;
    uint32_t cluster_size;
    uint32_t fat_bytes;
    uint8_t  spc;
    uint8_t  num_fats;
    uint8_t  fat_type;
    uint8_t  dirty;
    uint8_t* fat;
    uint8_t* fat_dirty;
    uint8_t  sec[512];
} fat_fs_t;

typedef struct {
    uint8_t  jmp[3];
    uint8_t  oem[8];
    uint16_t bytes_per_sector;
    uint8_t  sectors_per_cluster;
    uint16_t reserved_sectors;
    uint8_t  num_fats;
    uint16_t root_entries;
    uint16_t total_sectors16;
    uint8_t  media;
    uint16_t fat_size16;
    uint16_t sectors_per_track;
    uint16_t num_heads;
    uint32_t hidden_sectors;
    uint32_t total_sectors32;
} __attribute__((packed)) fat_bpb_t;

typedef struct {
    uint32_t lba;
    uint32_t index;
    uint8_t  entry[32];
} fat_lookup_t;

static uint16_t le16(const uint8_t* p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static uint32_t le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int read_sec(fat_fs_t* fs, uint32_t lba, void* buf) {
    return blockdev_read(fs->bdev, lba, buf);
}
static int write_sec(fat_fs_t* fs, uint32_t lba, const void* buf) {
    return blockdev_write(fs->bdev, lba, buf);
}

static uint32_t fat_eoc(const fat_fs_t* fs) {
    if (fs->fat_type == 12) return 0x0FF8;
    if (fs->fat_type == 16) return 0xFFF8;
    return 0x0FFFFFF8;
}

static uint32_t fat_get(fat_fs_t* fs, uint32_t cluster) {
    if (fs->fat_type == 12) {
        uint32_t off = cluster + (cluster >> 1);
        if (off + 1 >= fs->fat_bytes) return 0x0FFF;
        uint16_t raw = (uint16_t)fs->fat[off] | ((uint16_t)fs->fat[off + 1] << 8);
        return (cluster & 1) ? (uint32_t)(raw >> 4) : (uint32_t)(raw & 0x0FFF);
    }
    if (fs->fat_type == 16) {
        uint32_t off = cluster * 2;
        if (off + 1 >= fs->fat_bytes) return 0xFFFF;
        return le16(fs->fat + off);
    }
    uint32_t off = cluster * 4;
    if (off + 3 >= fs->fat_bytes) return 0x0FFFFFFF;
    return le32(fs->fat + off) & 0x0FFFFFFF;
}

static int fat_set(fat_fs_t* fs, uint32_t cluster, uint32_t value) {
    uint32_t off;
    if (fs->fat_type == 12) {
        off = cluster + (cluster >> 1);
        if (off + 1 >= fs->fat_bytes) return VFS_ERR_FULL;
        uint16_t raw = (uint16_t)fs->fat[off] | ((uint16_t)fs->fat[off + 1] << 8);
        value &= 0x0FFF;
        if (cluster & 1) raw = (raw & 0x000F) | (uint16_t)(value << 4);
        else             raw = (raw & 0xF000) | (uint16_t)value;
        fs->fat[off] = (uint8_t)(raw & 0xFF);
        fs->fat[off + 1] = (uint8_t)(raw >> 8);
    } else if (fs->fat_type == 16) {
        off = cluster * 2;
        if (off + 1 >= fs->fat_bytes) return VFS_ERR_FULL;
        fs->fat[off] = (uint8_t)(value & 0xFF);
        fs->fat[off + 1] = (uint8_t)((value >> 8) & 0xFF);
    } else {
        off = cluster * 4;
        if (off + 3 >= fs->fat_bytes) return VFS_ERR_FULL;
        uint32_t old = le32(fs->fat + off);
        uint32_t v = (old & 0xF0000000) | (value & 0x0FFFFFFF);
        fs->fat[off] = (uint8_t)(v & 0xFF);
        fs->fat[off + 1] = (uint8_t)((v >> 8) & 0xFF);
        fs->fat[off + 2] = (uint8_t)((v >> 16) & 0xFF);
        fs->fat[off + 3] = (uint8_t)((v >> 24) & 0xFF);
    }
    if (fs->fat_dirty) {
        fs->fat_dirty[off / 512] = 1;
        if ((off + 1) / 512 != off / 512) fs->fat_dirty[(off + 1) / 512] = 1;
        uint32_t s3 = (off + 3) / 512;
        if (s3 < fs->fat_sectors) fs->fat_dirty[s3] = 1;
    }
    fs->dirty = 1;
    return VFS_OK;
}

static int fat_flush(fat_fs_t* fs) {
    if (!fs->dirty) return VFS_OK;
    for (uint32_t f = 0; f < fs->num_fats; f++) {
        uint32_t base = fs->fat_start + f * fs->fat_sectors;
        for (uint32_t i = 0; i < fs->fat_sectors; i++) {
            if (!fs->fat_dirty || fs->fat_dirty[i]) {
                if (write_sec(fs, base + i, fs->fat + i * 512) != 0) {
                    return VFS_ERR_IO;
                }
            }
        }
    }
    if (fs->fat_dirty) memset(fs->fat_dirty, 0, fs->fat_sectors);
    fs->dirty = 0;
    return VFS_OK;
}

static uint32_t fat_next(fat_fs_t* fs, uint32_t cluster) {
    uint32_t v = fat_get(fs, cluster);
    if (v >= fat_eoc(fs)) return 0;
    if (v < 2 || v >= fs->cluster_count + 2) return 0;
    return v;
}

static uint32_t cluster_lba(fat_fs_t* fs, uint32_t cluster) {
    return fs->data_start + (cluster - 2) * fs->spc;
}

static int cluster_zero(fat_fs_t* fs, uint32_t cluster) {
    memset(fs->sec, 0, sizeof(fs->sec));
    uint32_t lba = cluster_lba(fs, cluster);
    for (uint32_t s = 0; s < fs->spc; s++) {
        if (write_sec(fs, lba + s, fs->sec) != 0) return VFS_ERR_IO;
    }
    return VFS_OK;
}

static uint32_t fat_alloc_cluster(fat_fs_t* fs) {
    for (uint32_t c = 2; c < fs->cluster_count + 2; c++) {
        if (fat_get(fs, c) == 0) {
            if (fat_set(fs, c, fat_eoc(fs)) != VFS_OK) return 0;
            if (cluster_zero(fs, c) != VFS_OK) return 0;
            return c;
        }
    }
    return 0;
}

static void fat_free_chain(fat_fs_t* fs, uint32_t cluster) {
    uint32_t guard = fs->cluster_count + 2;
    while (cluster >= 2 && cluster < fs->cluster_count + 2 && guard--) {
        uint32_t next = fat_next(fs, cluster);
        fat_set(fs, cluster, 0);
        cluster = next;
    }
}

/* ---------- 8.3 名字 ---------- */
static void format_83(const uint8_t* raw, char* out) {
    int pos = 0;
    for (int i = 0; i < 8; i++) {
        if (raw[i] == ' ') break;
        out[pos++] = (char)raw[i];
    }
    if (raw[8] != ' ') {
        out[pos++] = '.';
        for (int i = 8; i < 11; i++) {
            if (raw[i] == ' ') break;
            out[pos++] = (char)raw[i];
        }
    }
    out[pos] = 0;
}

static int parse_83(const char* src, uint8_t* out) {
    for (int i = 0; i < 11; i++) out[i] = ' ';
    if (!src || !*src) return -1;

    if (src[0] == '.' && src[1] == 0) { out[0] = '.'; return 0; }
    if (src[0] == '.' && src[1] == '.' && src[2] == 0) {
        out[0] = '.'; out[1] = '.'; return 0;
    }

    int i = 0, o = 0;
    while (*src && *src != '.' && o < 8) {
        char c = *src++;
        if (c >= 'a' && c <= 'z') c -= 32;
        out[o++] = (uint8_t)c;
        i++;
    }
    if (i == 0) return -1;
    if (*src == '.') {
        src++;
        o = 8;
        while (*src && o < 11) {
            char c = *src++;
            if (c >= 'a' && c <= 'z') c -= 32;
            out[o++] = (uint8_t)c;
        }
    }
    return 0;
}

static uint32_t entry_cluster(fat_fs_t* fs, const uint8_t* e) {
    uint32_t c = (uint32_t)e[26] | ((uint32_t)e[27] << 8);
    if (fs->fat_type == 32) {
        c |= ((uint32_t)e[20] | ((uint32_t)e[21] << 8)) << 16;
        c &= 0x0FFFFFFF;
    }
    return c;
}

static void entry_set_cluster(fat_fs_t* fs, uint8_t* e, uint32_t cluster) {
    e[26] = (uint8_t)(cluster & 0xFF);
    e[27] = (uint8_t)((cluster >> 8) & 0xFF);
    if (fs->fat_type == 32) {
        e[20] = (uint8_t)((cluster >> 16) & 0xFF);
        e[21] = (uint8_t)((cluster >> 24) & 0xFF);
    }
}

static uint32_t entry_size(const uint8_t* e) {
    return le32(e + 28);
}

static void entry_set_size(uint8_t* e, uint32_t size) {
    e[28] = (uint8_t)(size & 0xFF);
    e[29] = (uint8_t)((size >> 8) & 0xFF);
    e[30] = (uint8_t)((size >> 16) & 0xFF);
    e[31] = (uint8_t)((size >> 24) & 0xFF);
}

/* ---------- 目录遍历 ---------- */
typedef int (*dir_cb_t)(fat_fs_t* fs, uint8_t* e, uint32_t lba,
                        uint32_t index, void* arg);

static int dir_walk(fat_fs_t* fs, uint32_t dir_cluster,
                    dir_cb_t cb, void* arg) {
    if (dir_cluster == 0 && fs->fat_type != 32) {
        for (uint32_t s = 0; s < fs->root_sectors; s++) {
            uint32_t lba = fs->root_start + s;
            if (read_sec(fs, lba, fs->sec) != 0) return VFS_ERR_IO;
            for (uint32_t i = 0; i < 16; i++) {
                int r = cb(fs, fs->sec + i * 32, lba, i, arg);
                if (r != 0) return r;
            }
        }
        return 0;
    }

    uint32_t c = (dir_cluster == 0) ? fs->root_cluster : dir_cluster;
    uint32_t guard = fs->cluster_count + 2;
    while (c >= 2 && c < fs->cluster_count + 2 && guard--) {
        uint32_t base = cluster_lba(fs, c);
        for (uint32_t s = 0; s < fs->spc; s++) {
            uint32_t lba = base + s;
            if (read_sec(fs, lba, fs->sec) != 0) return VFS_ERR_IO;
            for (uint32_t i = 0; i < 16; i++) {
                int r = cb(fs, fs->sec + i * 32, lba, i, arg);
                if (r != 0) return r;
            }
        }
        c = fat_next(fs, c);
    }
    return 0;
}

typedef struct {
    uint8_t name[11];
    fat_lookup_t found;
    int hit;
} lookup_arg_t;

static int lookup_cb(fat_fs_t* fs, uint8_t* e, uint32_t lba,
                     uint32_t index, void* arg) {
    (void)fs;
    lookup_arg_t* a = (lookup_arg_t*)arg;
    if (e[0] == 0x00) return 2;
    if (e[0] == 0xE5) return 0;
    if (e[11] & 0x08) return 0;
    if ((e[11] & 0x0F) == 0x0F) return 0;
    if (memcmp(e, a->name, 11) == 0) {
        a->found.lba = lba;
        a->found.index = index;
        memcpy(a->found.entry, e, 32);
        a->hit = 1;
        return 1;
    }
    return 0;
}

/* 查找目录项；返回 1 找到，0 未找到，负数错误 */
static int dir_lookup(fat_fs_t* fs, uint32_t dir_cluster,
                      const uint8_t name11[11], fat_lookup_t* out) {
    lookup_arg_t a;
    memset(&a, 0, sizeof(a));
    memcpy(a.name, name11, 11);

    int r = dir_walk(fs, dir_cluster, lookup_cb, &a);
    if (r < 0) return r;
    if (r == 1 && a.hit) {
        if (out) *out = a.found;
        return 1;
    }
    return 0;
}

typedef struct {
    uint32_t target;
    uint32_t count;
    vfs_dirent_t* out;
    int found;
} readdir_arg_t;

static int readdir_cb(fat_fs_t* fs, uint8_t* e, uint32_t lba,
                      uint32_t index, void* arg) {
    (void)lba; (void)index;
    readdir_arg_t* a = (readdir_arg_t*)arg;
    if (e[0] == 0x00) return 2;
    if (e[0] == 0xE5) return 0;
    if (e[11] & 0x08) return 0;
    if ((e[11] & 0x0F) == 0x0F) return 0;
    if (e[0] == '.' && (e[1] == ' ' || (e[1] == '.' && e[2] == ' '))) return 0;

    if (a->count == a->target) {
        format_83(e, a->out->name);
        a->out->type = (e[11] & 0x10) ? VFS_TYPE_DIR : VFS_TYPE_FILE;
        a->out->size = (e[11] & 0x10) ? 0 : entry_size(e);
        a->out->cluster = entry_cluster(fs, e);
        a->found = 1;
        return 1;
    }
    a->count++;
    return 0;
}

static int fat_readdir(vfs_fs_t* vfs, vfs_node_t* dir, uint32_t index,
                       vfs_dirent_t* out) {
    fat_fs_t* fs = (fat_fs_t*)vfs->priv;
    if (!out) return VFS_ERR_INVAL;
    readdir_arg_t a = { index, 0, out, 0 };
    int r = dir_walk(fs, dir->cluster, readdir_cb, &a);
    if (r < 0) return r;
    return a.found ? 1 : 0;
}

/* ---------- 节点 ---------- */
static int fat_lookup(vfs_fs_t* vfs, vfs_node_t* dir, const char* name,
                      vfs_node_t** out) {
    fat_fs_t* fs = (fat_fs_t*)vfs->priv;
    if (!dir || dir->type != VFS_TYPE_DIR) return VFS_ERR_NOTDIR;

    if (name[0] == '.' && name[1] == 0) {
        *out = vfs_node_new(vfs, dir->type, dir->cluster, dir->parent_cluster,
                            dir->entry_lba, dir->entry_index, dir->name, dir->size);
        return *out ? VFS_OK : VFS_ERR_NOMEM;
    }

    if (name[0] == '.' && name[1] == '.' && name[2] == 0) {
        if (dir->cluster == fs->root_cluster ||
            (dir->cluster == 0 && fs->fat_type != 32)) {
            *out = vfs_node_new(vfs, VFS_TYPE_DIR, fs->root_cluster,
                                fs->root_cluster, 0, 0, "/", 0);
            return *out ? VFS_OK : VFS_ERR_NOMEM;
        }
        uint8_t dotdot[11];
        parse_83("..", dotdot);
        fat_lookup_t l;
        int r = dir_lookup(fs, dir->cluster, dotdot, &l);
        if (r <= 0) return VFS_ERR_NOENT;
        uint32_t c = entry_cluster(fs, l.entry);
        *out = vfs_node_new(vfs, VFS_TYPE_DIR, c, dir->parent_cluster,
                            l.lba, l.index, "..", 0);
        return *out ? VFS_OK : VFS_ERR_NOMEM;
    }

    uint8_t name11[11];
    if (parse_83(name, name11) != 0) return VFS_ERR_INVAL;

    fat_lookup_t l;
    int r = dir_lookup(fs, dir->cluster, name11, &l);
    if (r < 0) return r;
    if (r == 0) return VFS_ERR_NOENT;

    char display[VFS_NAME_MAX];
    format_83(l.entry, display);
    uint32_t cluster = entry_cluster(fs, l.entry);
    uint8_t type = (l.entry[11] & 0x10) ? VFS_TYPE_DIR : VFS_TYPE_FILE;
    uint32_t size = type == VFS_TYPE_DIR ? 0 : entry_size(l.entry);

    *out = vfs_node_new(vfs, type, cluster, dir->cluster,
                        l.lba, l.index, display, size);
    return *out ? VFS_OK : VFS_ERR_NOMEM;
}

static int dir_update(fat_fs_t* fs, uint32_t lba, uint32_t index,
                      const uint8_t* entry) {
    if (read_sec(fs, lba, fs->sec) != 0) return VFS_ERR_IO;
    memcpy(fs->sec + index * 32, entry, 32);
    return write_sec(fs, lba, fs->sec) == 0 ? VFS_OK : VFS_ERR_IO;
}

static int node_update(fat_fs_t* fs, vfs_node_t* n) {
    if (!n->entry_lba) return VFS_ERR_IO;
    if (read_sec(fs, n->entry_lba, fs->sec) != 0) return VFS_ERR_IO;
    uint8_t* e = fs->sec + n->entry_index * 32;
    entry_set_cluster(fs, e, n->cluster);
    entry_set_size(e, n->size);
    return write_sec(fs, n->entry_lba, fs->sec) == 0 ? VFS_OK : VFS_ERR_IO;
}

/* ---------- 目录项添加 ---------- */
typedef struct {
    const uint8_t* name;
    uint8_t attr;
    uint32_t cluster;
    uint32_t size;
    int done;
    uint32_t lba;
    uint32_t index;
} add_arg_t;

static int add_cb(fat_fs_t* fs, uint8_t* e, uint32_t lba,
                  uint32_t index, void* arg) {
    add_arg_t* a = (add_arg_t*)arg;
    if (e[0] == 0x00 || e[0] == 0xE5) {
        memset(e, 0, 32);
        memcpy(e, a->name, 11);
        e[11] = a->attr;
        entry_set_cluster(fs, e, a->cluster);
        entry_set_size(e, a->size);
        if (write_sec(fs, lba, fs->sec) != 0) return -1;
        a->done = 1;
        a->lba = lba;
        a->index = index;
        return 1;
    }
    return 0;
}

static uint32_t dir_last_cluster(fat_fs_t* fs, uint32_t dir_cluster) {
    uint32_t c = (dir_cluster == 0) ? fs->root_cluster : dir_cluster;
    if (c < 2) return 0;
    uint32_t guard = fs->cluster_count + 2;
    for (;;) {
        uint32_t next = fat_next(fs, c);
        if (!next) return c;
        c = next;
        if (!guard--) return 0;
    }
}

static int dir_add(fat_fs_t* fs, uint32_t dir_cluster, const uint8_t name[11],
                   uint8_t attr, uint32_t cluster, uint32_t size,
                   uint32_t* out_lba, uint32_t* out_index) {
    add_arg_t a;
    a.name = name;
    a.attr = attr;
    a.cluster = cluster;
    a.size = size;
    a.done = 0;
    a.lba = 0;
    a.index = 0;

    int r = dir_walk(fs, dir_cluster, add_cb, &a);
    if (r < 0) return VFS_ERR_IO;
    if (a.done) {
        if (out_lba) *out_lba = a.lba;
        if (out_index) *out_index = a.index;
        return VFS_OK;
    }

    if (dir_cluster == 0 && fs->fat_type != 32) return VFS_ERR_FULL;

    uint32_t last = dir_last_cluster(fs, dir_cluster);
    if (!last) return VFS_ERR_FULL;
    uint32_t c = fat_alloc_cluster(fs);
    if (!c) return VFS_ERR_FULL;
    if (fat_set(fs, last, c) != VFS_OK) return VFS_ERR_FULL;

    uint8_t e[32];
    memset(e, 0, 32);
    memcpy(e, name, 11);
    e[11] = attr;
    entry_set_cluster(fs, e, cluster);
    entry_set_size(e, size);

    uint32_t lba = cluster_lba(fs, c);
    memset(fs->sec, 0, sizeof(fs->sec));
    memcpy(fs->sec, e, 32);
    if (write_sec(fs, lba, fs->sec) != 0) return VFS_ERR_IO;
    if (out_lba) *out_lba = lba;
    if (out_index) *out_index = 0;
    return VFS_OK;
}

/* ---------- 创建/删除/重命名 ---------- */
static int fat_create(vfs_fs_t* vfs, vfs_node_t* dir, const char* name,
                      int type, vfs_node_t** out) {
    fat_fs_t* fs = (fat_fs_t*)vfs->priv;
    if (!dir || dir->type != VFS_TYPE_DIR) return VFS_ERR_NOTDIR;

    uint8_t name11[11];
    if (parse_83(name, name11) != 0) return VFS_ERR_INVAL;
    if (name11[0] == '.') return VFS_ERR_INVAL;

    fat_lookup_t l;
    int r = dir_lookup(fs, dir->cluster, name11, &l);
    if (r < 0) return r;
    if (r == 1) return VFS_ERR_EXIST;

    uint32_t cluster = 0;
    if (type == VFS_TYPE_DIR) {
        cluster = fat_alloc_cluster(fs);
        if (!cluster) return VFS_ERR_FULL;

        uint8_t dot[32], dotdot[32];
        memset(dot, 0, sizeof(dot));
        memset(dotdot, 0, sizeof(dotdot));
        memset(dot, ' ', 11); dot[0] = '.';
        dot[11] = 0x10;
        entry_set_cluster(fs, dot, cluster);
        memset(dotdot, ' ', 11); dotdot[0] = '.'; dotdot[1] = '.';
        dotdot[11] = 0x10;
        entry_set_cluster(fs, dotdot, dir->cluster);

        uint32_t base = cluster_lba(fs, cluster);
        uint8_t dirsec[512];
        memset(dirsec, 0, sizeof(dirsec));
        memcpy(dirsec, dot, 32);
        memcpy(dirsec + 32, dotdot, 32);
        if (write_sec(fs, base, dirsec) != 0) return VFS_ERR_IO;
    }

    uint32_t lba = 0, index = 0;
    uint8_t attr = (type == VFS_TYPE_DIR) ? 0x10 : 0x20;
    r = dir_add(fs, dir->cluster, name11, attr, cluster, 0, &lba, &index);
    if (r != VFS_OK) {
        if (cluster) { fat_free_chain(fs, cluster); fat_flush(fs); }
        return r;
    }

    if (fat_flush(fs) != VFS_OK) return VFS_ERR_IO;

    char display[VFS_NAME_MAX];
    format_83(name11, display);
    *out = vfs_node_new(vfs, (uint8_t)type, cluster, dir->cluster,
                        lba, index, display, 0);
    return *out ? VFS_OK : VFS_ERR_NOMEM;
}

/* 静态空目录检查回调 */
typedef struct { int found; } empty_arg_t;
static int empty_cb(fat_fs_t* fs, uint8_t* e, uint32_t lba,
                    uint32_t index, void* arg) {
    (void)fs; (void)lba; (void)index;
    empty_arg_t* a = (empty_arg_t*)arg;
    if (e[0] == 0x00) return 2;
    if (e[0] == 0xE5) return 0;
    if (e[11] & 0x08) return 0;
    if ((e[11] & 0x0F) == 0x0F) return 0;
    if (e[0] == '.' && (e[1] == ' ' || (e[1] == '.' && e[2] == ' '))) return 0;
    a->found = 1;
    return 1;
}

static int fat_unlink(vfs_fs_t* vfs, vfs_node_t* dir, const char* name) {
    fat_fs_t* fs = (fat_fs_t*)vfs->priv;
    uint8_t name11[11];
    if (parse_83(name, name11) != 0) return VFS_ERR_INVAL;

    fat_lookup_t l;
    int r = dir_lookup(fs, dir->cluster, name11, &l);
    if (r < 0) return r;
    if (r == 0) return VFS_ERR_NOENT;

    uint8_t* e = l.entry;
    uint32_t cluster = entry_cluster(fs, e);
    if (e[11] & 0x10) {
        empty_arg_t a = { 0 };
        r = dir_walk(fs, cluster, empty_cb, &a);
        if (r < 0) return r;
        if (a.found) return VFS_ERR_NOTEMPTY;
    }

    if (cluster) fat_free_chain(fs, cluster);
    e[0] = 0xE5;
    r = dir_update(fs, l.lba, l.index, e);
    if (r != VFS_OK) return r;
    return fat_flush(fs);
}

static int fat_mkdir(vfs_fs_t* vfs, vfs_node_t* dir, const char* name,
                     vfs_node_t** out) {
    return fat_create(vfs, dir, name, VFS_TYPE_DIR, out);
}

static int fat_rename(vfs_fs_t* vfs, vfs_node_t* olddir, const char* oldname,
                      vfs_node_t* newdir, const char* newname) {
    fat_fs_t* fs = (fat_fs_t*)vfs->priv;
    if (olddir->cluster != newdir->cluster) return VFS_ERR_INVAL;

    uint8_t old11[11], new11[11];
    if (parse_83(oldname, old11) != 0 || parse_83(newname, new11) != 0) {
        return VFS_ERR_INVAL;
    }

    fat_lookup_t l;
    int r = dir_lookup(fs, olddir->cluster, old11, &l);
    if (r < 0) return r;
    if (r == 0) return VFS_ERR_NOENT;

    fat_lookup_t l2;
    r = dir_lookup(fs, olddir->cluster, new11, &l2);
    if (r < 0) return r;
    if (r == 1) return VFS_ERR_EXIST;

    memcpy(l.entry, new11, 11);
    r = dir_update(fs, l.lba, l.index, l.entry);
    if (r != VFS_OK) return r;
    return fat_flush(fs);
}

/* ---------- 文件读写 ---------- */
static int ensure_chain(fat_fs_t* fs, vfs_node_t* node, uint32_t clusters) {
    if (clusters == 0) return VFS_OK;

    if (node->cluster == 0) {
        uint32_t c = fat_alloc_cluster(fs);
        if (!c) return VFS_ERR_FULL;
        node->cluster = c;
    }

    uint32_t count = 0;
    uint32_t c = node->cluster;
    uint32_t last = c;
    while (c >= 2 && c < fs->cluster_count + 2) {
        count++;
        last = c;
        uint32_t next = fat_next(fs, c);
        if (!next) break;
        c = next;
    }

    while (count < clusters) {
        uint32_t n = fat_alloc_cluster(fs);
        if (!n) return VFS_ERR_FULL;
        if (fat_set(fs, last, n) != VFS_OK) return VFS_ERR_FULL;
        last = n;
        count++;
    }
    return VFS_OK;
}

static int fat_read(vfs_fs_t* vfs, vfs_node_t* node, uint64_t offset,
                    void* buf, uint32_t len) {
    fat_fs_t* fs = (fat_fs_t*)vfs->priv;
    if (node->type != VFS_TYPE_FILE) return VFS_ERR_ISDIR;
    if (offset >= node->size || len == 0) return 0;
    if (offset + len > node->size) len = (uint32_t)(node->size - offset);

    uint32_t c = node->cluster;
    uint32_t skip = (uint32_t)(offset / fs->cluster_size);
    uint32_t pos = (uint32_t)(offset % fs->cluster_size);
    while (skip-- && c) c = fat_next(fs, c);
    if (!c) return VFS_ERR_IO;

    uint8_t* dst = (uint8_t*)buf;
    uint32_t done = 0;
    while (done < len) {
        uint32_t lba = cluster_lba(fs, c) + pos / 512;
        uint32_t off = pos % 512;
        uint32_t chunk = 512 - off;
        if (chunk > len - done) chunk = len - done;

        if (read_sec(fs, lba, fs->sec) != 0) return VFS_ERR_IO;
        memcpy(dst + done, fs->sec + off, chunk);
        done += chunk;
        pos += chunk;

        if (pos >= fs->cluster_size) {
            pos = 0;
            c = fat_next(fs, c);
            if (!c && done < len) return VFS_ERR_IO;
        }
    }
    return (int)len;
}

static int fat_write(vfs_fs_t* vfs, vfs_node_t* node, uint64_t offset,
                     const void* buf, uint32_t len) {
    fat_fs_t* fs = (fat_fs_t*)vfs->priv;
    if (node->type != VFS_TYPE_FILE) return VFS_ERR_ISDIR;
    if (offset + len > 0xFFFFFFFFULL) return VFS_ERR_FULL;
    if (len == 0) return 0;

    uint32_t end = (uint32_t)(offset + len);
    uint32_t clusters = (end + fs->cluster_size - 1) / fs->cluster_size;
    int r = ensure_chain(fs, node, clusters);
    if (r != VFS_OK) return r;

    uint32_t c = node->cluster;
    uint32_t skip = (uint32_t)(offset / fs->cluster_size);
    uint32_t pos = (uint32_t)(offset % fs->cluster_size);
    while (skip-- && c) c = fat_next(fs, c);
    if (!c) return VFS_ERR_IO;

    const uint8_t* src = (const uint8_t*)buf;
    uint32_t done = 0;
    while (done < len) {
        uint32_t lba = cluster_lba(fs, c) + pos / 512;
        uint32_t off = pos % 512;
        uint32_t chunk = 512 - off;
        if (chunk > len - done) chunk = len - done;

        if (chunk == 512) {
            memcpy(fs->sec, src + done, 512);
        } else {
            if (read_sec(fs, lba, fs->sec) != 0) return VFS_ERR_IO;
            memcpy(fs->sec + off, src + done, chunk);
        }
        if (write_sec(fs, lba, fs->sec) != 0) return VFS_ERR_IO;

        done += chunk;
        pos += chunk;
        if (pos >= fs->cluster_size) {
            pos = 0;
            c = fat_next(fs, c);
            if (!c && done < len) return VFS_ERR_IO;
        }
    }

    if (end > node->size) node->size = end;
    r = node_update(fs, node);
    if (r != VFS_OK) return r;
    if (fat_flush(fs) != VFS_OK) return VFS_ERR_IO;
    return (int)len;
}

static int fat_truncate(vfs_fs_t* vfs, vfs_node_t* node, uint32_t size) {
    fat_fs_t* fs = (fat_fs_t*)vfs->priv;
    if (node->type != VFS_TYPE_FILE) return VFS_ERR_ISDIR;

    if (size == 0) {
        if (node->cluster) fat_free_chain(fs, node->cluster);
        node->cluster = 0;
        node->size = 0;
    } else if (size < node->size) {
        uint32_t keep = (size + fs->cluster_size - 1) / fs->cluster_size;
        uint32_t c = node->cluster;
        uint32_t prev = 0;
        uint32_t count = 0;
        while (c) {
            count++;
            uint32_t next = fat_next(fs, c);
            if (count == keep) {
                fat_set(fs, c, fat_eoc(fs));
                if (next) fat_free_chain(fs, next);
                break;
            }
            prev = c;
            c = next;
        }
        (void)prev;
        node->size = size;
    } else if (size > node->size) {
        uint32_t clusters = (size + fs->cluster_size - 1) / fs->cluster_size;
        int r = ensure_chain(fs, node, clusters);
        if (r != VFS_OK) return r;
        node->size = size;
    }

    int r = node_update(fs, node);
    if (r != VFS_OK) return r;
    return fat_flush(fs);
}

static int fat_sync(vfs_fs_t* vfs) {
    fat_fs_t* fs = (fat_fs_t*)vfs->priv;
    return fat_flush(fs);
}

static void fat_info(vfs_fs_t* vfs) {
    fat_fs_t* fs = (fat_fs_t*)vfs->priv;
    kprintf("VFS: %s, bdev=%s, %u sectors\n",
            vfs->name, fs->bdev->name, (unsigned int)fs->bdev->sectors);
    kprintf("FAT: start=%u size=%u sectors, root=%u, data=%u\n",
            (unsigned int)fs->fat_start, (unsigned int)fs->fat_sectors,
            (unsigned int)fs->root_start, (unsigned int)fs->data_start);
    kprintf("FAT: type=%u, spc=%u, clusters=%u, root_cluster=%u\n",
            (unsigned int)fs->fat_type, (unsigned int)fs->spc,
            (unsigned int)fs->cluster_count, (unsigned int)fs->root_cluster);
}

/* ---------- 挂载 ---------- */
vfs_fs_t* fat_mount(block_device_t* bdev) {
    if (!bdev || !bdev->present) return 0;
    if (bdev->sectors < 2) return 0;

    uint8_t bpb[512];
    fat_bpb_t b;
    if (blockdev_read(bdev, 0, bpb) != 0) return 0;
    memcpy(&b, bpb, sizeof(b));

    if (b.bytes_per_sector != 512 || b.sectors_per_cluster == 0 ||
        b.num_fats == 0 || b.reserved_sectors == 0) return 0;

    uint32_t total = b.total_sectors16 ? b.total_sectors16 : b.total_sectors32;
    uint32_t fat_sectors = b.fat_size16 ? b.fat_size16 : le32(bpb + 36);
    uint32_t root_entries = b.root_entries;
    if (total == 0 || fat_sectors == 0) return 0;
    if (total > bdev->sectors) total = bdev->sectors;

    uint32_t root_sectors = ((root_entries * 32) + 511) / 512;
    uint32_t fat_start = b.reserved_sectors;
    uint32_t root_start = fat_start + b.num_fats * fat_sectors;
    uint32_t data_start = root_start + root_sectors;
    if (data_start >= total) return 0;

    uint32_t clusters = (total - data_start) / b.sectors_per_cluster;
    uint8_t type;
    uint32_t root_cluster = le32(bpb + 44) & 0x0FFFFFFF;
    if (b.fat_size16 == 0 && b.root_entries == 0 && root_cluster >= 2) {
        type = 32;
    } else if (clusters < 4085) {
        type = 12;
    } else {
        type = 16;
    }

    uint32_t fat_bytes = fat_sectors * 512;
    if (fat_bytes > 8 * 1024 * 1024) return 0;

    fat_fs_t* fs = kzalloc(sizeof(fat_fs_t));
    if (!fs) return 0;
    fs->bdev = bdev;
    fs->fat_start = fat_start;
    fs->fat_sectors = fat_sectors;
    fs->root_start = root_start;
    fs->root_sectors = root_sectors;
    fs->data_start = data_start;
    fs->cluster_count = clusters;
    fs->total_sectors = total;
    fs->spc = b.sectors_per_cluster;
    fs->num_fats = b.num_fats;
    fs->fat_type = type;
    fs->cluster_size = (uint32_t)b.sectors_per_cluster * 512;
    fs->fat_bytes = fat_bytes;
    fs->root_cluster = (type == 32) ? (le32(bpb + 44) & 0x0FFFFFFF) : 0;

    fs->fat = kmalloc(fat_bytes);
    fs->fat_dirty = kzalloc(fat_sectors);
    if (!fs->fat || !fs->fat_dirty) {
        kfree(fs->fat);
        kfree(fs->fat_dirty);
        kfree(fs);
        return 0;
    }
    for (uint32_t i = 0; i < fat_sectors; i++) {
        if (blockdev_read(bdev, fat_start + i, fs->fat + i * 512) != 0) {
            kfree(fs->fat);
            kfree(fs->fat_dirty);
            kfree(fs);
            return 0;
        }
    }

    vfs_fs_t* vfs = kzalloc(sizeof(vfs_fs_t));
    if (!vfs) {
        kfree(fs->fat);
        kfree(fs->fat_dirty);
        kfree(fs);
        return 0;
    }
    vfs->bdev = bdev;
    vfs->priv = fs;
    if (type == 12) { vfs->name[0]='F'; vfs->name[1]='A'; vfs->name[2]='T'; vfs->name[3]='1'; vfs->name[4]='2'; vfs->name[5]=0; }
    else if (type == 16) { vfs->name[0]='F'; vfs->name[1]='A'; vfs->name[2]='T'; vfs->name[3]='1'; vfs->name[4]='6'; vfs->name[5]=0; }
    else { vfs->name[0]='F'; vfs->name[1]='A'; vfs->name[2]='T'; vfs->name[3]='3'; vfs->name[4]='2'; vfs->name[5]=0; }

    vfs->lookup = fat_lookup;
    vfs->readdir = fat_readdir;
    vfs->read = fat_read;
    vfs->write = fat_write;
    vfs->create = fat_create;
    vfs->unlink = fat_unlink;
    vfs->mkdir = fat_mkdir;
    vfs->rename = fat_rename;
    vfs->truncate = fat_truncate;
    vfs->sync = fat_sync;
    vfs->info = fat_info;
    vfs->destroy = fat_destroy;

    vfs->root = vfs_node_new(vfs, VFS_TYPE_DIR, fs->root_cluster,
                             fs->root_cluster, 0, 0, "/", 0);
    if (!vfs->root) {
        kfree(fs->fat);
        kfree(fs->fat_dirty);
        kfree(fs);
        kfree(vfs);
        return 0;
    }
    return vfs;
}


fs_type_t fat_probe(block_device_t* bdev) {
    if (!bdev || !bdev->present || bdev->sectors < 2) return FS_TYPE_NONE;

    uint8_t bpb[512];
    if (blockdev_read(bdev, 0, bpb) != 0) return FS_TYPE_NONE;

    uint16_t bps = le16(bpb + 11);
    uint8_t spc = bpb[13];
    uint16_t reserved = le16(bpb + 14);
    uint8_t fats = bpb[16];
    uint16_t root_entries = le16(bpb + 17);
    uint32_t total = le16(bpb + 19);
    uint32_t fat_size = le16(bpb + 22);
    if (bps != 512 || spc == 0 || reserved == 0 || fats == 0) return FS_TYPE_NONE;
    if (total == 0) total = le32(bpb + 32);
    if (fat_size == 0) fat_size = le32(bpb + 36);
    if (total == 0 || fat_size == 0) return FS_TYPE_NONE;
    if (total > bdev->sectors) total = bdev->sectors;

    uint32_t root_sectors = ((uint32_t)root_entries * 32 + 511) / 512;
    uint32_t data_start = reserved + (uint32_t)fats * fat_size + root_sectors;
    if (data_start >= total) return FS_TYPE_NONE;
    uint32_t clusters = (total - data_start) / spc;
    uint32_t root_cluster = le32(bpb + 44) & 0x0FFFFFFF;

    if (le16(bpb + 22) == 0 && root_entries == 0 && root_cluster >= 2) {
        return FS_TYPE_FAT32;
    }
    if (clusters < 4085) return FS_TYPE_FAT12;
    return FS_TYPE_FAT16;
}

void fat_destroy(vfs_fs_t* vfs) {
    if (!vfs || !vfs->priv) return;
    fat_fs_t* fs = (fat_fs_t*)vfs->priv;
    fat_flush(fs);
    kfree(fs->fat);
    kfree(fs->fat_dirty);
    kfree(fs);
    vfs->priv = 0;
}
