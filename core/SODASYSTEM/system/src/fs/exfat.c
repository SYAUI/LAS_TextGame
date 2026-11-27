/* exfat.c - exFAT 文件系统驱动 */
#include "exfat.h"
#include "blockdev.h"
#include "heap.h"
#include "lib.h"
#include "kernel.h"

#define EXFAT_SEC_SIZE     512u
#define EXFAT_NAME_MAX     255u
#define EXFAT_EOC          0xFFFFFFFFu
#define EXFAT_ENTRY_SIZE   32u
#define EXFAT_MAX_SECS     32u
#define EXFAT_FAT_MAX      (16u * 1024u * 1024u)
#define EXFAT_BITMAP_MAX   (16u * 1024u * 1024u)

typedef struct {
    uint32_t child;
    uint32_t parent;
} exfat_parent_t;

typedef struct {
    block_device_t* bdev;
    uint32_t fat_start;
    uint32_t fat_sectors;
    uint32_t heap_start;
    uint32_t cluster_count;
    uint32_t root_cluster;
    uint32_t cluster_size;
    uint8_t  spc;
    uint32_t fat_bytes;
    uint8_t* fat;
    uint8_t* fat_dirty;
    uint32_t bitmap_cluster;
    uint32_t bitmap_len;
    uint8_t* bitmap;
    int      bitmap_dirty;
    exfat_parent_t parents[64];
    int      parent_count;
    uint8_t  sec[EXFAT_SEC_SIZE];
} exfat_fs_t;

typedef struct {
    uint32_t dir_cluster;
    uint32_t offset;
    uint8_t  attr;
    uint8_t  stream_flags;
    uint32_t first_cluster;
    uint64_t data_len;
    uint64_t valid_len;
    uint16_t name_len;
    char     name[EXFAT_NAME_MAX + 1];
} exfat_rec_t;

static uint16_t le16(const uint8_t* p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static uint32_t le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t le64(const uint8_t* p) {
    return (uint64_t)le32(p) | ((uint64_t)le32(p + 4) << 32);
}
static void put32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void put64(uint8_t* p, uint64_t v) {
    put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32));
}

static int read_sec(exfat_fs_t* fs, uint32_t lba, void* buf) {
    return blockdev_read(fs->bdev, lba, buf);
}
static int write_sec(exfat_fs_t* fs, uint32_t lba, const void* buf) {
    return blockdev_write(fs->bdev, lba, buf);
}

static uint32_t cluster_lba(exfat_fs_t* fs, uint32_t cluster) {
    return fs->heap_start + (cluster - 2) * fs->spc;
}

static uint32_t fat_get(exfat_fs_t* fs, uint32_t cluster) {
    uint32_t off = cluster * 4;
    if (off + 3 >= fs->fat_bytes) return EXFAT_EOC;
    return le32(fs->fat + off);
}

static int fat_set(exfat_fs_t* fs, uint32_t cluster, uint32_t value) {
    uint32_t off = cluster * 4;
    if (off + 3 >= fs->fat_bytes) return VFS_ERR_FULL;
    put32(fs->fat + off, value);
    if (fs->fat_dirty) fs->fat_dirty[off / 512] = 1;
    return VFS_OK;
}

static uint32_t fat_next(exfat_fs_t* fs, uint32_t cluster) {
    uint32_t v = fat_get(fs, cluster);
    if (v >= 0xFFFFFFF8u || v < 2 || v >= fs->cluster_count + 2) return 0;
    return v;
}

static int bitmap_get(exfat_fs_t* fs, uint32_t cluster) {
    uint32_t bit = cluster - 2;
    uint32_t byte = bit >> 3;
    if (byte >= fs->bitmap_len) return 0;
    return (fs->bitmap[byte] >> (bit & 7)) & 1;
}

static int bitmap_set(exfat_fs_t* fs, uint32_t cluster, int used) {
    uint32_t bit = cluster - 2;
    uint32_t byte = bit >> 3;
    if (byte >= fs->bitmap_len) return VFS_ERR_FULL;
    if (used) fs->bitmap[byte] |= (uint8_t)(1u << (bit & 7));
    else      fs->bitmap[byte] &= (uint8_t)~(1u << (bit & 7));
    fs->bitmap_dirty = 1;
    return VFS_OK;
}

static int zero_cluster(exfat_fs_t* fs, uint32_t cluster) {
    memset(fs->sec, 0, sizeof(fs->sec));
    uint32_t lba = cluster_lba(fs, cluster);
    for (uint32_t i = 0; i < fs->spc; i++) {
        if (write_sec(fs, lba + i, fs->sec) != 0) return VFS_ERR_IO;
    }
    return VFS_OK;
}

static uint32_t alloc_cluster(exfat_fs_t* fs) {
    for (uint32_t c = 2; c < fs->cluster_count + 2; c++) {
        if (!bitmap_get(fs, c)) {
            if (bitmap_set(fs, c, 1) != VFS_OK) return 0;
            if (fat_set(fs, c, EXFAT_EOC) != VFS_OK) return 0;
            if (zero_cluster(fs, c) != VFS_OK) return 0;
            return c;
        }
    }
    return 0;
}

static void free_chain(exfat_fs_t* fs, uint32_t cluster) {
    uint32_t guard = fs->cluster_count + 2;
    while (cluster >= 2 && cluster < fs->cluster_count + 2 && guard--) {
        uint32_t next = fat_next(fs, cluster);
        bitmap_set(fs, cluster, 0);
        fat_set(fs, cluster, 0);
        cluster = next;
    }
}

static int chain_ensure(exfat_fs_t* fs, uint32_t* first, uint32_t needed) {
    if (needed == 0) return VFS_OK;
    if (*first == 0) {
        uint32_t c = alloc_cluster(fs);
        if (!c) return VFS_ERR_FULL;
        *first = c;
    }

    uint32_t count = 0;
    uint32_t c = *first;
    uint32_t last = c;
    uint32_t guard = fs->cluster_count + 2;
    while (c >= 2 && c < fs->cluster_count + 2 && guard--) {
        count++;
        last = c;
        uint32_t next = fat_next(fs, c);
        if (!next) break;
        c = next;
    }

    while (count < needed) {
        uint32_t n = alloc_cluster(fs);
        if (!n) return VFS_ERR_FULL;
        if (fat_set(fs, last, n) != VFS_OK) return VFS_ERR_FULL;
        last = n;
        count++;
    }
    return VFS_OK;
}

static int chain_read(exfat_fs_t* fs, uint32_t first, uint64_t offset,
                      void* buf, uint32_t len) {
    if (len == 0) return 0;
    if (first < 2) return VFS_ERR_IO;
    uint32_t c = first;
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

static int chain_write(exfat_fs_t* fs, uint32_t first, uint64_t offset,
                       const void* buf, uint32_t len) {
    if (len == 0) return 0;
    uint32_t c = first;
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
    return (int)len;
}

/* ---------- 名字与校验和 ---------- */
static uint16_t ror1(uint16_t v) {
    return (uint16_t)((v >> 1) | ((v & 1) << 15));
}

static uint16_t name_hash(const uint16_t* name, uint16_t len) {
    uint16_t h = 0;
    for (uint16_t i = 0; i < len; i++) {
        h = (uint16_t)(ror1(h) + (name[i] & 0xFF));
        h = (uint16_t)(ror1(h) + (name[i] >> 8));
    }
    return h;
}

static int exfat_sync(vfs_fs_t* vfs);

static uint16_t set_checksum(const uint8_t* set, uint32_t entries) {
    uint16_t sum = 0;
    for (uint32_t i = 0; i < entries; i++) {
        for (uint32_t j = 0; j < 32; j++) {
            if (i == 0 && (j == 2 || j == 3)) continue;
            sum = (uint16_t)(((sum & 1) ? 0x8000 : 0) + (sum >> 1) +
                             set[i * 32 + j]);
        }
    }
    return sum;
}

static char lower_ascii(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + 32);
    return c;
}

static int name_eq_ascii(const uint16_t* name, uint16_t len, const char* s) {
    uint16_t i = 0;
    for (; i < len; i++) {
        if (!s[i]) return 0;
        if (name[i] > 0x7F) return 0;
        if (lower_ascii((char)name[i]) != lower_ascii(s[i])) return 0;
    }
    return s[i] == 0;
}

static uint16_t ascii_to_utf16(const char* s, uint16_t* out) {
    uint16_t n = 0;
    while (s[n] && n < EXFAT_NAME_MAX) {
        out[n] = (uint16_t)(uint8_t)s[n];
        n++;
    }
    return n;
}

static void utf16_to_ascii(const uint16_t* name, uint16_t len,
                           char* out, int size) {
    int pos = 0;
    for (uint16_t i = 0; i < len && pos < size - 1; i++) {
        out[pos++] = (name[i] < 0x80) ? (char)name[i] : '?';
    }
    out[pos] = 0;
}

/* ---------- 目录 ---------- */
static uint32_t dir_chain_bytes(exfat_fs_t* fs, uint32_t first) {
    uint32_t count = 0;
    uint32_t c = first;
    uint32_t guard = fs->cluster_count + 2;
    while (c >= 2 && c < fs->cluster_count + 2 && guard--) {
        count++;
        c = fat_next(fs, c);
    }
    return count * fs->cluster_size;
}

static uint32_t dir_cluster_at(exfat_fs_t* fs, uint32_t first,
                               uint32_t offset, int extend) {
    uint32_t skip = offset / fs->cluster_size;
    uint32_t c = first;
    if (c < 2) return 0;
    while (skip) {
        uint32_t next = fat_next(fs, c);
        if (!next) {
            if (!extend) return 0;
            next = alloc_cluster(fs);
            if (!next) return 0;
            if (fat_set(fs, c, next) != VFS_OK) return 0;
        }
        c = next;
        skip--;
    }
    return c;
}

static int dir_read_entry(exfat_fs_t* fs, uint32_t first, uint32_t offset,
                          uint8_t* out) {
    uint32_t c = dir_cluster_at(fs, first, offset, 0);
    if (!c) return -1;
    uint32_t in = offset % fs->cluster_size;
    uint32_t lba = cluster_lba(fs, c) + in / 512;
    uint32_t off = in % 512;
    if (read_sec(fs, lba, fs->sec) != 0) return -1;
    memcpy(out, fs->sec + off, 32);
    return 0;
}

static int dir_write_entry(exfat_fs_t* fs, uint32_t first, uint32_t offset,
                           const uint8_t* in) {
    uint32_t c = dir_cluster_at(fs, first, offset, 1);
    if (!c) return VFS_ERR_IO;
    uint32_t inoff = offset % fs->cluster_size;
    uint32_t lba = cluster_lba(fs, c) + inoff / 512;
    uint32_t off = inoff % 512;
    if (read_sec(fs, lba, fs->sec) != 0) return VFS_ERR_IO;
    memcpy(fs->sec + off, in, 32);
    return write_sec(fs, lba, fs->sec) == 0 ? VFS_OK : VFS_ERR_IO;
}

static int dir_extend(exfat_fs_t* fs, uint32_t first) {
    uint32_t c = first;
    uint32_t guard = fs->cluster_count + 2;
    while (c >= 2 && c < fs->cluster_count + 2 && guard--) {
        uint32_t next = fat_next(fs, c);
        if (!next) {
            uint32_t n = alloc_cluster(fs);
            if (!n) return VFS_ERR_FULL;
            return fat_set(fs, c, n) == VFS_OK ? VFS_OK : VFS_ERR_IO;
        }
        c = next;
    }
    return VFS_ERR_IO;
}

static int dir_find_free(exfat_fs_t* fs, uint32_t first, uint32_t need,
                         uint32_t* offset_out) {
    uint32_t total = dir_chain_bytes(fs, first);
    uint32_t run_start = 0;
    uint32_t run = 0;
    uint8_t e[32];

    for (uint32_t off = 0; ; off += 32) {
        if (off + 32 > total) {
            int r = dir_extend(fs, first);
            if (r != VFS_OK) return r;
            total += fs->cluster_size;
        }
        if (off + 32 > total) return VFS_ERR_FULL;
        if (dir_read_entry(fs, first, off, e) != 0) return VFS_ERR_IO;
        int free = (e[0] == 0x00) || ((e[0] & 0x80) == 0);
        if (free) {
            if (run == 0) run_start = off;
            run++;
            if (run >= need) {
                *offset_out = run_start;
                return VFS_OK;
            }
        } else {
            run = 0;
        }
    }
}

static int parse_set(exfat_fs_t* fs, uint32_t dir_cluster, uint32_t offset,
                     const uint8_t* set, uint32_t entries,
                     exfat_rec_t* rec) {
    (void)fs;
    const uint8_t* p = set;
    if (entries < 2 || p[0] != 0x85) return -1;
    uint32_t sec_count = p[1];
    if (sec_count + 1 > entries) return -1;
    if (set_checksum(set, sec_count + 1) != le16(p + 2)) return -1;

    const uint8_t* stream = set + 32;
    if (stream[0] != 0xC0) return -1;
    uint16_t nlen = stream[3];
    if (nlen == 0 || nlen > EXFAT_NAME_MAX) return -1;
    uint32_t name_entries = (nlen + 14) / 15;
    if (2 + name_entries > sec_count + 1) return -1;

    uint16_t name[EXFAT_NAME_MAX];
    uint32_t pos = 0;
    for (uint32_t i = 0; i < name_entries; i++) {
        const uint8_t* ne = set + (2 + i) * 32;
        if (ne[0] != 0xC1) return -1;
        for (uint32_t j = 0; j < 15 && pos < nlen; j++) {
            name[pos++] = le16(ne + 2 + j * 2);
        }
    }

    rec->dir_cluster = dir_cluster;
    rec->offset = offset;
    rec->attr = p[4];
    rec->stream_flags = stream[1];
    rec->first_cluster = le32(stream + 20);
    rec->data_len = le64(stream + 24);
    rec->valid_len = le64(stream + 8);
    rec->name_len = nlen;
    utf16_to_ascii(name, nlen, rec->name, sizeof(rec->name));
    return 0;
}

typedef int (*dir_cb_t)(exfat_fs_t* fs, uint32_t offset,
                        const uint8_t* set, uint32_t entries,
                        const exfat_rec_t* rec, void* arg);

static int dir_iterate(exfat_fs_t* fs, uint32_t first, dir_cb_t cb, void* arg) {
    uint32_t total = dir_chain_bytes(fs, first);
    uint8_t e[32];
    uint8_t set[32 * 32];

    for (uint32_t off = 0; off + 32 <= total; ) {
        if (dir_read_entry(fs, first, off, e) != 0) return VFS_ERR_IO;
        if (e[0] == 0x00) return 0;
        if (e[0] == 0x85) {
            uint32_t n = (uint32_t)e[1] + 1;
            if (n < 2 || n > EXFAT_MAX_SECS) { off += 32; continue; }
            if (off + n * 32 > total) return VFS_ERR_IO;
            for (uint32_t i = 0; i < n; i++) {
                if (dir_read_entry(fs, first, off + i * 32,
                                   set + i * 32) != 0) return VFS_ERR_IO;
            }
            exfat_rec_t rec;
            memset(&rec, 0, sizeof(rec));
            if (parse_set(fs, first, off, set, n, &rec) == 0) {
                int r = cb(fs, off, set, n, &rec, arg);
                if (r) return r;
            }
            off += n * 32;
        } else {
            off += 32;
        }
    }
    return 0;
}

typedef struct {
    const char* name;
    exfat_rec_t rec;
    int found;
} find_arg_t;

static int find_cb(exfat_fs_t* fs, uint32_t off, const uint8_t* set,
                   uint32_t entries, const exfat_rec_t* rec, void* arg) {
    (void)fs; (void)off; (void)set; (void)entries;
    find_arg_t* a = (find_arg_t*)arg;
    uint16_t name[EXFAT_NAME_MAX];
    uint32_t pos = 0;
    uint32_t name_entries = (rec->name_len + 14) / 15;
    for (uint32_t i = 0; i < name_entries; i++) {
        const uint8_t* ne = set + (2 + i) * 32;
        for (uint32_t j = 0; j < 15 && pos < rec->name_len; j++) {
            name[pos++] = le16(ne + 2 + j * 2);
        }
    }
    if (name_eq_ascii(name, rec->name_len, a->name)) {
        a->rec = *rec;
        a->found = 1;
        return 1;
    }
    return 0;
}

static int dir_find(exfat_fs_t* fs, uint32_t dir, const char* name,
                    exfat_rec_t* out) {
    find_arg_t a;
    memset(&a, 0, sizeof(a));
    a.name = name;
    int r = dir_iterate(fs, dir, find_cb, &a);
    if (r < 0) return r;
    if (!a.found) return 0;
    *out = a.rec;
    return 1;
}

static int parent_set(exfat_fs_t* fs, uint32_t child, uint32_t parent) {
    for (int i = 0; i < fs->parent_count; i++) {
        if (fs->parents[i].child == child) {
            fs->parents[i].parent = parent;
            return 0;
        }
    }
    if (fs->parent_count < 64) {
        fs->parents[fs->parent_count].child = child;
        fs->parents[fs->parent_count].parent = parent;
        fs->parent_count++;
    }
    return 0;
}

static uint32_t parent_get(exfat_fs_t* fs, uint32_t child) {
    if (child == fs->root_cluster) return fs->root_cluster;
    for (int i = 0; i < fs->parent_count; i++) {
        if (fs->parents[i].child == child) return fs->parents[i].parent;
    }
    return fs->root_cluster;
}

/* ---------- 节点与目录项更新 ---------- */
static vfs_node_t* make_node(vfs_fs_t* vfs, const exfat_rec_t* rec) {
    uint8_t type = (rec->attr & 0x10) ? VFS_TYPE_DIR : VFS_TYPE_FILE;
    uint32_t size = 0;
    if (type == VFS_TYPE_FILE) {
        if (rec->data_len > 0xFFFFFFFFULL) return 0;
        size = (uint32_t)rec->data_len;
    }
    vfs_node_t* n = vfs_node_new(vfs, type, rec->first_cluster,
                                 rec->dir_cluster, rec->dir_cluster,
                                 rec->offset, rec->name, size);
    if (n) n->flags = rec->stream_flags;
    return n;
}

static int node_update(exfat_fs_t* fs, vfs_node_t* node) {
    uint8_t set[32 * 32];
    uint8_t e[32];
    if (dir_read_entry(fs, node->entry_lba, node->entry_index, e) != 0) {
        return VFS_ERR_IO;
    }
    if (e[0] != 0x85) return VFS_ERR_IO;
    uint32_t n = (uint32_t)e[1] + 1;
    if (n > EXFAT_MAX_SECS) return VFS_ERR_IO;
    for (uint32_t i = 0; i < n; i++) {
        if (dir_read_entry(fs, node->entry_lba, node->entry_index + i * 32,
                           set + i * 32) != 0) return VFS_ERR_IO;
    }
    uint8_t* stream = set + 32;
    put64(stream + 8, node->size);
    put32(stream + 20, node->cluster);
    put64(stream + 24, node->size);
    uint16_t sum = set_checksum(set, n);
    set[2] = (uint8_t)(sum & 0xFF);
    set[3] = (uint8_t)(sum >> 8);
    for (uint32_t i = 0; i < n; i++) {
        if (dir_write_entry(fs, node->entry_lba,
                            node->entry_index + i * 32, set + i * 32) != 0) {
            return VFS_ERR_IO;
        }
    }
    return VFS_OK;
}

static int write_set(exfat_fs_t* fs, uint32_t dir, uint32_t offset,
                     const char* name, uint8_t attr, uint32_t cluster,
                     uint64_t data_len, uint64_t valid_len,
                     exfat_rec_t* out) {
    uint16_t uname[EXFAT_NAME_MAX];
    uint16_t nlen = ascii_to_utf16(name, uname);
    if (nlen == 0) return VFS_ERR_INVAL;
    uint32_t name_entries = (nlen + 14) / 15;
    uint32_t entries = 2 + name_entries;
    if (entries > EXFAT_MAX_SECS) return VFS_ERR_INVAL;

    uint8_t set[32 * 32];
    memset(set, 0, sizeof(set));
    uint8_t* p = set;
    p[0] = 0x85;
    p[1] = (uint8_t)(entries - 1);
    p[4] = attr;
    /* 2026-01-01 00:00:00, valid exFAT timestamp */
    uint32_t ts = (46u << 25) | (1u << 21) | (1u << 16);
    put32(p + 8, ts);
    put32(p + 12, ts);
    put32(p + 16, ts);
    uint8_t* stream = set + 32;
    stream[0] = 0xC0;
    stream[1] = 0;
    stream[3] = (uint8_t)nlen;
    uint16_t hash = name_hash(uname, nlen);
    stream[4] = (uint8_t)(hash & 0xFF);
    stream[5] = (uint8_t)(hash >> 8);
    put64(stream + 8, valid_len);
    put32(stream + 20, cluster);
    put64(stream + 24, data_len);

    for (uint32_t i = 0; i < name_entries; i++) {
        uint8_t* ne = set + (2 + i) * 32;
        ne[0] = 0xC1;
        for (uint32_t j = 0; j < 15; j++) {
            uint32_t idx = i * 15 + j;
            uint16_t c = idx < nlen ? uname[idx] : 0;
            ne[2 + j * 2] = (uint8_t)(c & 0xFF);
            ne[3 + j * 2] = (uint8_t)(c >> 8);
        }
    }
    uint16_t sum = set_checksum(set, entries);
    set[2] = (uint8_t)(sum & 0xFF);
    set[3] = (uint8_t)(sum >> 8);

    for (uint32_t i = 0; i < entries; i++) {
        if (dir_write_entry(fs, dir, offset + i * 32,
                            set + i * 32) != 0) return VFS_ERR_IO;
    }

    if (out) {
        memset(out, 0, sizeof(*out));
        out->dir_cluster = dir;
        out->offset = offset;
        out->attr = attr;
        out->stream_flags = 0;
        out->first_cluster = cluster;
        out->data_len = data_len;
        out->valid_len = valid_len;
        out->name_len = nlen;
        utf16_to_ascii(uname, nlen, out->name, sizeof(out->name));
    }
    return VFS_OK;
}

/* ---------- VFS 操作 ---------- */
static int exfat_lookup(vfs_fs_t* vfs, vfs_node_t* dir, const char* name,
                        vfs_node_t** out) {
    exfat_fs_t* fs = (exfat_fs_t*)vfs->priv;
    if (!dir || dir->type != VFS_TYPE_DIR) return VFS_ERR_NOTDIR;

    if (name[0] == '.' && name[1] == 0) {
        *out = vfs_node_new(vfs, dir->type, dir->cluster, dir->parent_cluster,
                            dir->entry_lba, dir->entry_index, dir->name,
                            dir->size);
        return *out ? VFS_OK : VFS_ERR_NOMEM;
    }
    if (name[0] == '.' && name[1] == '.' && name[2] == 0) {
        uint32_t parent = parent_get(fs, dir->cluster);
        uint32_t grand = parent_get(fs, parent);
        *out = vfs_node_new(vfs, VFS_TYPE_DIR, parent, grand,
                            0, 0, "..", 0);
        return *out ? VFS_OK : VFS_ERR_NOMEM;
    }

    exfat_rec_t rec;
    int r = dir_find(fs, dir->cluster, name, &rec);
    if (r < 0) return r;
    if (r == 0) return VFS_ERR_NOENT;
    vfs_node_t* n = make_node(vfs, &rec);
    if (!n) return VFS_ERR_NOMEM;
    if (n->type == VFS_TYPE_DIR && n->cluster) {
        parent_set(fs, n->cluster, dir->cluster);
    }
    *out = n;
    return VFS_OK;
}

typedef struct {
    uint32_t target;
    uint32_t count;
    vfs_dirent_t* out;
    int found;
} readdir_arg_t;

static int readdir_cb(exfat_fs_t* fs, uint32_t off, const uint8_t* set,
                      uint32_t entries, const exfat_rec_t* rec, void* arg) {
    (void)fs; (void)off; (void)set; (void)entries;
    readdir_arg_t* a = (readdir_arg_t*)arg;
    if (a->count == a->target) {
        int i = 0;
        for (; rec->name[i] && i < VFS_NAME_MAX - 1; i++) a->out->name[i] = rec->name[i];
        a->out->name[i] = 0;
        a->out->type = (rec->attr & 0x10) ? VFS_TYPE_DIR : VFS_TYPE_FILE;
        a->out->size = (rec->attr & 0x10) ? 0 : (uint32_t)rec->data_len;
        a->out->cluster = rec->first_cluster;
        a->found = 1;
        return 1;
    }
    a->count++;
    return 0;
}

static int exfat_readdir(vfs_fs_t* vfs, vfs_node_t* dir, uint32_t index,
                         vfs_dirent_t* out) {
    exfat_fs_t* fs = (exfat_fs_t*)vfs->priv;
    if (!out) return VFS_ERR_INVAL;
    readdir_arg_t a = { index, 0, out, 0 };
    int r = dir_iterate(fs, dir->cluster, readdir_cb, &a);
    if (r < 0) return r;
    return a.found ? 1 : 0;
}

static uint32_t node_next(vfs_fs_t* vfs, vfs_node_t* node, uint32_t c) {
    exfat_fs_t* fs = (exfat_fs_t*)vfs->priv;
    if (node->flags & 0x02) return c + 1;
    return fat_next(fs, c);
}

static int exfat_read(vfs_fs_t* vfs, vfs_node_t* node, uint64_t offset,
                      void* buf, uint32_t len) {
    exfat_fs_t* fs = (exfat_fs_t*)vfs->priv;
    if (node->type != VFS_TYPE_FILE) return VFS_ERR_ISDIR;
    if (offset >= node->size || len == 0) return 0;
    if (offset + len > node->size) len = (uint32_t)(node->size - offset);
    if (!node->cluster) return VFS_ERR_IO;

    uint32_t c = node->cluster;
    uint32_t skip = (uint32_t)(offset / fs->cluster_size);
    uint32_t pos = (uint32_t)(offset % fs->cluster_size);
    while (skip-- && c) c = node_next(vfs, node, c);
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
            c = node_next(vfs, node, c);
            if (!c && done < len) return VFS_ERR_IO;
        }
    }
    return (int)len;
}

static int exfat_write(vfs_fs_t* vfs, vfs_node_t* node, uint64_t offset,
                       const void* buf, uint32_t len) {
    exfat_fs_t* fs = (exfat_fs_t*)vfs->priv;
    if (node->type != VFS_TYPE_FILE) return VFS_ERR_ISDIR;
    if (offset + len > 0xFFFFFFFFULL) return VFS_ERR_FULL;
    if (len == 0) return 0;

    uint32_t end = (uint32_t)(offset + len);
    uint32_t clusters = (end + fs->cluster_size - 1) / fs->cluster_size;
    int r = chain_ensure(fs, &node->cluster, clusters);
    if (r != VFS_OK) return r;

    uint32_t c = node->cluster;
    uint32_t skip = (uint32_t)(offset / fs->cluster_size);
    uint32_t pos = (uint32_t)(offset % fs->cluster_size);
    while (skip-- && c) c = node_next(vfs, node, c);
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
            c = node_next(vfs, node, c);
            if (!c && done < len) return VFS_ERR_IO;
        }
    }

    if (end > node->size) node->size = end;
    r = node_update(fs, node);
    if (r != VFS_OK) return r;
    return (int)len;
}

static int exfat_create(vfs_fs_t* vfs, vfs_node_t* dir, const char* name,
                        int type, vfs_node_t** out) {
    exfat_fs_t* fs = (exfat_fs_t*)vfs->priv;
    if (!dir || dir->type != VFS_TYPE_DIR) return VFS_ERR_NOTDIR;
    if (!name || !*name) return VFS_ERR_INVAL;
    if (strlen(name) > EXFAT_NAME_MAX) return VFS_ERR_INVAL;

    exfat_rec_t old;
    int r = dir_find(fs, dir->cluster, name, &old);
    if (r < 0) return r;
    if (r == 1) return VFS_ERR_EXIST;

    uint16_t nlen = (uint16_t)strlen(name);
    uint32_t need = 2 + (nlen + 14) / 15;
    uint32_t offset = 0;
    r = dir_find_free(fs, dir->cluster, need, &offset);
    if (r != VFS_OK) return r;

    uint32_t cluster = 0;
    uint64_t data_len = 0, valid_len = 0;
    uint8_t attr = (type == VFS_TYPE_DIR) ? 0x10 : 0x20;
    if (type == VFS_TYPE_DIR) {
        cluster = alloc_cluster(fs);
        if (!cluster) return VFS_ERR_FULL;
        data_len = fs->cluster_size;
        valid_len = fs->cluster_size;
    }

    exfat_rec_t rec;
    r = write_set(fs, dir->cluster, offset, name, attr, cluster,
                  data_len, valid_len, &rec);
    if (r != VFS_OK) {
        if (cluster) free_chain(fs, cluster);
        return r;
    }
    if (cluster) parent_set(fs, cluster, dir->cluster);

    if (exfat_sync(vfs) != VFS_OK) return VFS_ERR_IO;
    vfs_node_t* n = make_node(vfs, &rec);
    if (!n) return VFS_ERR_NOMEM;
    *out = n;
    return VFS_OK;
}

static int exfat_mkdir(vfs_fs_t* vfs, vfs_node_t* dir, const char* name,
                       vfs_node_t** out) {
    return exfat_create(vfs, dir, name, VFS_TYPE_DIR, out);
}

static int exfat_truncate(vfs_fs_t* vfs, vfs_node_t* node, uint32_t size) {
    exfat_fs_t* fs = (exfat_fs_t*)vfs->priv;
    if (node->type != VFS_TYPE_FILE) return VFS_ERR_ISDIR;

    if (size == 0) {
        if (node->cluster) free_chain(fs, node->cluster);
        node->cluster = 0;
        node->size = 0;
    } else if (size < node->size) {
        uint32_t keep = (size + fs->cluster_size - 1) / fs->cluster_size;
        uint32_t c = node->cluster;
        uint32_t count = 0;
        while (c) {
            count++;
            uint32_t next = node_next(vfs, node, c);
            if (count == keep) {
                fat_set(fs, c, EXFAT_EOC);
                if (next) free_chain(fs, next);
                break;
            }
            c = next;
        }
        node->size = size;
    } else if (size > node->size) {
        uint32_t clusters = (size + fs->cluster_size - 1) / fs->cluster_size;
        int r = chain_ensure(fs, &node->cluster, clusters);
        if (r != VFS_OK) return r;
        node->size = size;
    }

    int r = node_update(fs, node);
    if (r != VFS_OK) return r;
    return exfat_sync(vfs);
}

static int mark_deleted(exfat_fs_t* fs, uint32_t dir, uint32_t offset,
                        uint32_t entries) {
    uint8_t e[32];
    if (dir_read_entry(fs, dir, offset, e) != 0) return VFS_ERR_IO;
    e[0] = 0x05;
    if (dir_write_entry(fs, dir, offset, e) != VFS_OK) return VFS_ERR_IO;
    for (uint32_t i = 1; i < entries; i++) {
        if (dir_read_entry(fs, dir, offset + i * 32, e) != 0) return VFS_ERR_IO;
        e[0] = (uint8_t)(e[0] & 0x7F);
        if (dir_write_entry(fs, dir, offset + i * 32, e) != VFS_OK) return VFS_ERR_IO;
    }
    return VFS_OK;
}

static int exfat_unlink(vfs_fs_t* vfs, vfs_node_t* dir, const char* name) {
    exfat_fs_t* fs = (exfat_fs_t*)vfs->priv;
    exfat_rec_t rec;
    int r = dir_find(fs, dir->cluster, name, &rec);
    if (r < 0) return r;
    if (r == 0) return VFS_ERR_NOENT;

    if (rec.attr & 0x10) {
        uint32_t total = dir_chain_bytes(fs, rec.first_cluster);
        uint8_t e[32];
        for (uint32_t off = 0; off + 32 <= total; off += 32) {
            if (dir_read_entry(fs, rec.first_cluster, off, e) != 0) return VFS_ERR_IO;
            if (e[0] == 0x00) break;
            if (e[0] == 0x85) return VFS_ERR_NOTEMPTY;
        }
    }

    if (rec.first_cluster) free_chain(fs, rec.first_cluster);
    uint32_t entries = 2 + (rec.name_len + 14) / 15;
    r = mark_deleted(fs, rec.dir_cluster, rec.offset, entries);
    if (r != VFS_OK) return r;
    return exfat_sync(vfs);
}

static int exfat_rename(vfs_fs_t* vfs, vfs_node_t* olddir, const char* oldname,
                        vfs_node_t* newdir, const char* newname) {
    exfat_fs_t* fs = (exfat_fs_t*)vfs->priv;
    if (olddir->cluster != newdir->cluster) return VFS_ERR_INVAL;
    if (!newname || !*newname || strlen(newname) > EXFAT_NAME_MAX) {
        return VFS_ERR_INVAL;
    }

    exfat_rec_t old;
    int r = dir_find(fs, olddir->cluster, oldname, &old);
    if (r < 0) return r;
    if (r == 0) return VFS_ERR_NOENT;

    exfat_rec_t tmp;
    r = dir_find(fs, olddir->cluster, newname, &tmp);
    if (r < 0) return r;
    if (r == 1) return VFS_ERR_EXIST;

    uint32_t old_entries = 2 + (old.name_len + 14) / 15;
    uint32_t new_entries = 2 + ((uint32_t)strlen(newname) + 14) / 15;
    if (old_entries == new_entries) {
        uint8_t set[32 * 32];
        for (uint32_t i = 0; i < old_entries; i++) {
            if (dir_read_entry(fs, old.dir_cluster, old.offset + i * 32,
                               set + i * 32) != 0) return VFS_ERR_IO;
        }
        uint16_t uname[EXFAT_NAME_MAX];
        uint16_t nlen = ascii_to_utf16(newname, uname);
        uint32_t name_entries = (nlen + 14) / 15;
        uint8_t* stream = set + 32;
        stream[3] = (uint8_t)nlen;
        uint16_t hash = name_hash(uname, nlen);
        stream[4] = (uint8_t)(hash & 0xFF);
        stream[5] = (uint8_t)(hash >> 8);
        for (uint32_t i = 0; i < name_entries; i++) {
            uint8_t* ne = set + (2 + i) * 32;
            for (uint32_t j = 0; j < 15; j++) {
                uint32_t idx = i * 15 + j;
                uint16_t c = idx < nlen ? uname[idx] : 0;
                ne[2 + j * 2] = (uint8_t)(c & 0xFF);
                ne[3 + j * 2] = (uint8_t)(c >> 8);
            }
        }
        uint16_t sum = set_checksum(set, old_entries);
        set[2] = (uint8_t)(sum & 0xFF);
        set[3] = (uint8_t)(sum >> 8);
        for (uint32_t i = 0; i < old_entries; i++) {
            if (dir_write_entry(fs, old.dir_cluster, old.offset + i * 32,
                                set + i * 32) != VFS_OK) return VFS_ERR_IO;
        }
    } else {
        uint32_t offset = 0;
        r = dir_find_free(fs, olddir->cluster, new_entries, &offset);
        if (r != VFS_OK) return r;
        exfat_rec_t rec;
        r = write_set(fs, olddir->cluster, offset, newname, old.attr,
                      old.first_cluster, old.data_len, old.valid_len, &rec);
        if (r != VFS_OK) return r;
        r = mark_deleted(fs, old.dir_cluster, old.offset, old_entries);
        if (r != VFS_OK) return r;
    }
    return exfat_sync(vfs);
}

static int exfat_sync(vfs_fs_t* vfs) {
    exfat_fs_t* fs = (exfat_fs_t*)vfs->priv;
    if (fs->fat_dirty) {
        for (uint32_t i = 0; i < fs->fat_sectors; i++) {
            if (fs->fat_dirty[i]) {
                if (write_sec(fs, fs->fat_start + i,
                              fs->fat + i * 512) != 0) return VFS_ERR_IO;
                fs->fat_dirty[i] = 0;
            }
        }
    }
    if (fs->bitmap_dirty) {
        int r = chain_write(fs, fs->bitmap_cluster, 0,
                            fs->bitmap, fs->bitmap_len);
        if (r < 0) return r;
        fs->bitmap_dirty = 0;
    }
    return VFS_OK;
}

static void exfat_info(vfs_fs_t* vfs) {
    exfat_fs_t* fs = (exfat_fs_t*)vfs->priv;
    kprintf("VFS: %s, bdev=%s, %u sectors\n",
            vfs->name, fs->bdev->name, (unsigned int)fs->bdev->sectors);
    kprintf("exFAT: fat=%u+%u, heap=%u, cluster=%u bytes, spc=%u\n",
            (unsigned int)fs->fat_start, (unsigned int)fs->fat_sectors,
            (unsigned int)fs->heap_start, (unsigned int)fs->cluster_size,
            (unsigned int)fs->spc);
    kprintf("exFAT: clusters=%u, root=%u, bitmap=%u/%u bytes\n",
            (unsigned int)fs->cluster_count, (unsigned int)fs->root_cluster,
            (unsigned int)fs->bitmap_cluster, (unsigned int)fs->bitmap_len);
}

/* ---------- 挂载 ---------- */
fs_type_t exfat_probe(block_device_t* bdev) {
    if (!bdev || !bdev->present || bdev->sectors < 2) return FS_TYPE_NONE;
    uint8_t b[512];
    if (blockdev_read(bdev, 0, b) != 0) return FS_TYPE_NONE;
    if (memcmp(b + 3, "EXFAT   ", 8) != 0) return FS_TYPE_NONE;
    if (b[108] != 9 || b[109] > 25 || b[110] != 1) return FS_TYPE_NONE;
    uint32_t fat = le32(b + 80);
    uint32_t fat_len = le32(b + 84);
    uint32_t heap = le32(b + 88);
    uint32_t clusters = le32(b + 92);
    uint32_t root = le32(b + 96);
    if (fat == 0 || fat_len == 0 || heap == 0 || clusters == 0) return FS_TYPE_NONE;
    if (root < 2 || root >= clusters + 2) return FS_TYPE_NONE;
    if (fat + fat_len > bdev->sectors || heap > bdev->sectors) return FS_TYPE_NONE;
    return FS_TYPE_EXFAT;
}

static int load_system_entries(exfat_fs_t* fs) {
    uint32_t total = dir_chain_bytes(fs, fs->root_cluster);
    uint8_t e[32];
    fs->bitmap_cluster = 0;
    fs->bitmap_len = 0;

    for (uint32_t off = 0; off + 32 <= total; off += 32) {
        if (dir_read_entry(fs, fs->root_cluster, off, e) != 0) return VFS_ERR_IO;
        if (e[0] == 0x00) break;
        if (e[0] == 0x81) {
            fs->bitmap_cluster = le32(e + 20);
            fs->bitmap_len = le32(e + 24);
        } else if (e[0] == 0x85) {
            uint32_t n = (uint32_t)e[1] + 1;
            off += (n - 1) * 32;
        }
    }
    if (!fs->bitmap_cluster || !fs->bitmap_len) return VFS_ERR_IO;
    if (fs->bitmap_len > EXFAT_BITMAP_MAX) return VFS_ERR_IO;
    if ((uint64_t)fs->bitmap_len * 8 < fs->cluster_count) return VFS_ERR_IO;
    return VFS_OK;
}

vfs_fs_t* exfat_mount(block_device_t* bdev) {
    if (exfat_probe(bdev) == FS_TYPE_NONE) return 0;

    uint8_t b[512];
    if (blockdev_read(bdev, 0, b) != 0) return 0;

    exfat_fs_t* fs = kzalloc(sizeof(exfat_fs_t));
    if (!fs) return 0;
    fs->bdev = bdev;
    fs->fat_start = le32(b + 80);
    fs->fat_sectors = le32(b + 84);
    fs->heap_start = le32(b + 88);
    fs->cluster_count = le32(b + 92);
    fs->root_cluster = le32(b + 96);
    fs->spc = (uint8_t)(1u << b[109]);
    fs->cluster_size = (uint32_t)fs->spc * 512;
    fs->fat_bytes = fs->fat_sectors * 512;
    if (fs->fat_bytes > EXFAT_FAT_MAX) goto fail;

    fs->fat = kmalloc(fs->fat_bytes);
    fs->fat_dirty = kzalloc(fs->fat_sectors);
    if (!fs->fat || !fs->fat_dirty) goto fail;
    for (uint32_t i = 0; i < fs->fat_sectors; i++) {
        if (read_sec(fs, fs->fat_start + i, fs->fat + i * 512) != 0) goto fail;
    }

    if (load_system_entries(fs) != VFS_OK) goto fail;
    fs->bitmap = kmalloc(fs->bitmap_len);
    if (!fs->bitmap) goto fail;
    memset(fs->bitmap, 0, fs->bitmap_len);
    if (chain_read(fs, fs->bitmap_cluster, 0, fs->bitmap,
                   fs->bitmap_len) < 0) goto fail;

    fs->parent_count = 0;
    parent_set(fs, fs->root_cluster, fs->root_cluster);

    vfs_fs_t* vfs = kzalloc(sizeof(vfs_fs_t));
    if (!vfs) goto fail;
    vfs->bdev = bdev;
    vfs->priv = fs;
    int i = 0;
    const char* name = "exFAT";
    while (name[i]) { vfs->name[i] = name[i]; i++; }
    vfs->name[i] = 0;

    vfs->lookup = exfat_lookup;
    vfs->readdir = exfat_readdir;
    vfs->read = exfat_read;
    vfs->write = exfat_write;
    vfs->create = exfat_create;
    vfs->unlink = exfat_unlink;
    vfs->mkdir = exfat_mkdir;
    vfs->rename = exfat_rename;
    vfs->truncate = exfat_truncate;
    vfs->sync = exfat_sync;
    vfs->info = exfat_info;
    vfs->destroy = exfat_destroy;

    vfs->root = vfs_node_new(vfs, VFS_TYPE_DIR, fs->root_cluster,
                             fs->root_cluster, 0, 0, "/", 0);
    if (!vfs->root) {
        kfree(vfs);
        goto fail;
    }
    return vfs;

fail:
    if (fs) {
        kfree(fs->fat);
        kfree(fs->fat_dirty);
        kfree(fs->bitmap);
        kfree(fs);
    }
    return 0;
}

void exfat_destroy(vfs_fs_t* vfs) {
    if (!vfs || !vfs->priv) return;
    exfat_fs_t* fs = (exfat_fs_t*)vfs->priv;
    exfat_sync(vfs);
    kfree(fs->fat);
    kfree(fs->fat_dirty);
    kfree(fs->bitmap);
    kfree(fs);
    vfs->priv = 0;
}
