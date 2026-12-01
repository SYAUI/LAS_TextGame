/* vfs.c - 路径解析、文件对象与挂载 */
#include "vfs.h"
#include "partition.h"
#include "fs.h"
#include "heap.h"
#include "lib.h"
#include "kernel.h"

typedef struct {
    int used;
    char path[32];
    char dev[16];
    char fs[16];
    uint32_t partition;
    vfs_fs_t* fs_ptr;
    vfs_node_t* root_node;
} vfs_mount_t;

static vfs_fs_t*   root_fs;
static vfs_node_t* cwd_node;
static char        cwd_path[256];
static int         mounted;
static int         current_partition;
static part_table_type_t current_table;
static char        current_bdev[16];

static vfs_mount_t mounts[VFS_MAX_MOUNTS];
static int         mount_count;

static int vfs_streq(const char* a, const char* b) {
    if (!a || !b) return 0;
    while (*a && *a == *b) { a++; b++; }
    return *a == 0 && *b == 0;
}

static void vfs_clear_mounts(void) {
    for (int i = 1; i < mount_count; i++) {
        if (mounts[i].used) {
            if (mounts[i].root_node) vfs_node_free(mounts[i].root_node);
            if (mounts[i].fs_ptr) {
                if (mounts[i].fs_ptr->destroy)
                    mounts[i].fs_ptr->destroy(mounts[i].fs_ptr);
                block_device_t* owned = mounts[i].fs_ptr->bdev_owned
                                      ? mounts[i].fs_ptr->bdev : 0;
                kfree(mounts[i].fs_ptr);
                if (owned) kfree(owned);
            }
        }
    }
    for (int i = 0; i < VFS_MAX_MOUNTS; i++) mounts[i].used = 0;
    mount_count = 0;
}

static vfs_node_t* node_dup(const vfs_node_t* n) {
    if (!n) return 0;
    return vfs_node_new(n->fs, n->type, n->cluster, n->parent_cluster,
                        n->entry_lba, n->entry_index, n->name, n->size);
}

void vfs_init(void) {
    root_fs = 0;
    cwd_node = 0;
    cwd_path[0] = 0;
    mounted = 0;
    current_partition = -1;
    current_table = PART_TABLE_NONE;
    current_bdev[0] = 0;
    mount_count = 0;
    for (int i = 0; i < VFS_MAX_MOUNTS; i++) mounts[i].used = 0;
}

static void vfs_set_root(vfs_fs_t* fs, int partition,
                         part_table_type_t table, const char* bdev_name) {
    root_fs = fs;
    cwd_node = fs->root;
    cwd_path[0] = '/';
    cwd_path[1] = 0;
    mounted = 1;
    current_partition = partition;
    current_table = table;
    int i = 0;
    for (; bdev_name && bdev_name[i] && i < (int)sizeof(current_bdev) - 1; i++) {
        current_bdev[i] = bdev_name[i];
    }
    current_bdev[i] = 0;

    for (int m = 0; m < VFS_MAX_MOUNTS; m++) mounts[m].used = 0;
    mount_count = 0;
    mounts[0].used = 1;
    mounts[0].path[0] = '/';
    mounts[0].path[1] = 0;
    for (int k = 0; k < 15 && current_bdev[k]; k++) mounts[0].dev[k] = current_bdev[k];
    mounts[0].dev[15] = 0;
    int j = 0;
    for (; root_fs->name[j] && j < 15; j++) mounts[0].fs[j] = root_fs->name[j];
    mounts[0].fs[j] = 0;
    mounts[0].partition = (uint32_t)partition;
    mounts[0].fs_ptr = fs;
    mounts[0].root_node = fs->root;
    mount_count = 1;
}

static void vfs_drop_current(void) {
    if (!root_fs) return;
    vfs_clear_mounts();
    if (cwd_node && cwd_node != root_fs->root) vfs_node_free(cwd_node);
    if (root_fs->root) vfs_node_free(root_fs->root);
    if (root_fs->destroy) root_fs->destroy(root_fs);
    block_device_t* owned = root_fs->bdev_owned ? root_fs->bdev : 0;
    kfree(root_fs);
    if (owned) kfree(owned);
    root_fs = 0;
    cwd_node = 0;
    mounted = 0;
    current_partition = -1;
    current_table = PART_TABLE_NONE;
    current_bdev[0] = 0;
}

static block_device_t* vfs_part_bdev(block_device_t* disk, part_entry_t* p) {
    block_device_t* bdev = kzalloc(sizeof(block_device_t));
    if (!bdev) return 0;
    bdev->sectors = (uint32_t)p->sectors;
    bdev->offset = disk->offset + (uint32_t)p->start_lba;
    bdev->present = 1;
    bdev->number = p->number;
    bdev->parent = disk;
    int pos = 0;
    while (disk->name[pos] && pos < 8) { bdev->name[pos] = disk->name[pos]; pos++; }
    bdev->name[pos++] = 'p';
    if (p->number >= 100) bdev->name[pos++] = (char)('0' + (p->number / 100) % 10);
    if (p->number >= 10) bdev->name[pos++] = (char)('0' + (p->number / 10) % 10);
    bdev->name[pos++] = (char)('0' + p->number % 10);
    bdev->name[pos] = 0;
    return bdev;
}

int vfs_mount_root(void) {
    vfs_init();

    blockdev_init();
    block_device_t* disk = blockdev_disk();
    if (!disk || !disk->present) return VFS_ERR_NOTMOUNT;

    part_table_t* table = 0;
    if (partition_scan(disk, &table) != 0 || !table) return VFS_ERR_IO;

    vfs_fs_t* fs = 0;
    int partition = 0;

    if (table->type == PART_TABLE_NONE) {
        if (fs_probe(disk) != FS_TYPE_NONE) {
            fs = fs_mount(disk);
            partition = 0;
        }
    } else {
        for (uint32_t i = 0; i < PART_MAX_ENTRIES && !fs; i++) {
            part_entry_t* p = &table->entries[i];
            if (!p->used) continue;
            block_device_t* bdev = vfs_part_bdev(disk, p);
            if (!bdev) continue;
            if (fs_probe(bdev) == FS_TYPE_NONE) {
                kfree(bdev);
                continue;
            }
            fs = fs_mount(bdev);
            if (fs) {
                fs->bdev_owned = 1;
                partition = p->number;
            } else {
                kfree(bdev);
            }
        }
    }

    if (!fs) {
        partition_free(table);
        return VFS_ERR_NOTMOUNT;
    }

    vfs_set_root(fs, partition, table->type, fs->bdev->name);
    partition_free(table);
    vfs_mount_all();
    return VFS_OK;
}

static int vfs_mount_add(vfs_fs_t* fs, const block_device_t* bdev,
                          int partition) {
    if (!fs || !bdev || mount_count >= VFS_MAX_MOUNTS) return -1;
    for (int i = 0; i < mount_count; i++) {
        if (mounts[i].used && vfs_streq(mounts[i].dev, bdev->name)) return 0;
    }
    vfs_mount_t* m = &mounts[mount_count];
    m->used = 1;
    m->path[0] = '/'; m->path[1] = 'm'; m->path[2] = 'n'; m->path[3] = 't';
    m->path[4] = '/';
    int p = 5;
    for (int i = 0; bdev->name[i] && p < 31; i++) m->path[p++] = bdev->name[i];
    m->path[p] = 0;
    int i = 0;
    for (; bdev->name[i] && i < 15; i++) m->dev[i] = bdev->name[i];
    m->dev[i] = 0;
    i = 0;
    for (; fs->name[i] && i < 15; i++) m->fs[i] = fs->name[i];
    m->fs[i] = 0;
    m->partition = (uint32_t)partition;
    m->fs_ptr = fs;
    m->root_node = fs->root;
    mount_count++;
    return 1;
}

int vfs_mount_all(void) {
    if (!mounted || !root_fs) return VFS_ERR_NOTMOUNT;
    block_device_t* disk = blockdev_disk();
    if (!disk || !disk->present) return VFS_ERR_NOTMOUNT;

    part_table_t* table = 0;
    if (partition_scan(disk, &table) != 0 || !table) return VFS_ERR_IO;
    if (table->type == PART_TABLE_NONE) {
        partition_free(table);
        return mount_count;
    }

    for (uint32_t i = 0; i < PART_MAX_ENTRIES; i++) {
        part_entry_t* p = &table->entries[i];
        if (!p->used) continue;
        if (p->number == current_partition) continue;
        if (mount_count >= VFS_MAX_MOUNTS) break;
        block_device_t* bdev = vfs_part_bdev(disk, p);
        if (!bdev) continue;
        if (fs_probe(bdev) == FS_TYPE_NONE) {
            kfree(bdev);
            continue;
        }
        vfs_fs_t* fs = fs_mount(bdev);
        if (!fs) {
            kfree(bdev);
            continue;
        }
        fs->bdev_owned = 1;
        if (vfs_mount_add(fs, bdev, p->number) < 0) {
            if (fs->destroy) fs->destroy(fs);
            kfree(fs);
            kfree(bdev);
        }
    }
    partition_free(table);
    return mount_count;
}

int vfs_mount_count(void) { return mount_count; }

int vfs_mount_info_at(int index, vfs_mount_info_t* out) {
    if (!out || index < 0 || index >= mount_count || !mounts[index].used)
        return VFS_ERR_NOENT;
    int i = 0;
    for (; mounts[index].path[i] && i < 31; i++) out->path[i] = mounts[index].path[i];
    out->path[i] = 0;
    i = 0;
    for (; mounts[index].dev[i] && i < 15; i++) out->dev[i] = mounts[index].dev[i];
    out->dev[i] = 0;
    i = 0;
    for (; mounts[index].fs[i] && i < 15; i++) out->fs[i] = mounts[index].fs[i];
    out->fs[i] = 0;
    out->partition = mounts[index].partition;
    return VFS_OK;
}

int vfs_mount_partition(int number) {
    block_device_t* disk = blockdev_disk();
    if (!disk || !disk->present) return VFS_ERR_NOTMOUNT;

    part_table_t* table = 0;
    if (partition_scan(disk, &table) != 0 || !table) return VFS_ERR_IO;

    block_device_t* bdev = 0;
    int owned = 0;
    part_table_type_t table_type = table->type;

    if (table->type == PART_TABLE_NONE) {
        if (number != 0) {
            partition_free(table);
            return VFS_ERR_NOENT;
        }
        bdev = disk;
    } else if (number == 0) {
        bdev = disk;
    } else {
        part_entry_t* found = 0;
        for (uint32_t i = 0; i < PART_MAX_ENTRIES; i++) {
            part_entry_t* p = &table->entries[i];
            if (p->used && p->number == number) { found = p; break; }
        }
        if (!found) {
            partition_free(table);
            return VFS_ERR_NOENT;
        }

        bdev = vfs_part_bdev(disk, found);
        if (!bdev) {
            partition_free(table);
            return VFS_ERR_NOMEM;
        }
        owned = 1;
    }

    if (!bdev || fs_probe(bdev) == FS_TYPE_NONE) {
        if (owned) kfree(bdev);
        partition_free(table);
        return VFS_ERR_NOTMOUNT;
    }

    vfs_fs_t* fs = fs_mount(bdev);
    if (!fs) {
        if (owned) kfree(bdev);
        partition_free(table);
        return VFS_ERR_IO;
    }

    vfs_drop_current();
    fs->bdev_owned = owned;
    vfs_set_root(fs, number, table_type, bdev->name);
    partition_free(table);
    vfs_mount_all();
    return VFS_OK;
}

int vfs_mounted(void) { return mounted; }

const char* vfs_fs_name(void) {
    return (mounted && root_fs) ? root_fs->name : "none";
}

void vfs_print_info(void) {
    if (!mounted || !root_fs) {
        kprintf("VFS: not mounted\n");
        return;
    }
    kprintf("VFS: table=%s, partition=%d, bdev=%s\n",
            partition_table_name(current_table),
            current_partition, current_bdev);
    kprintf("Mounts: %d\n", mount_count);
    for (int i = 0; i < mount_count; i++) {
        if (!mounts[i].used) continue;
        kprintf("  %-18s %-10s %-6s p%u\n",
                mounts[i].path, mounts[i].dev, mounts[i].fs,
                (unsigned int)mounts[i].partition);
    }
    if (root_fs->info) root_fs->info(root_fs);
}

int vfs_current_partition(void) {
    return current_partition;
}

const char* vfs_current_table(void) {
    return partition_table_name(current_table);
}

int vfs_sync(void) {
    if (!mounted || !root_fs) return VFS_ERR_NOTMOUNT;
    int result = VFS_OK;
    for (int i = 0; i < mount_count; i++) {
        if (!mounts[i].used || !mounts[i].fs_ptr || !mounts[i].fs_ptr->sync)
            continue;
        int r = mounts[i].fs_ptr->sync(mounts[i].fs_ptr);
        if (r != VFS_OK) result = r;
    }
    return result;
}

vfs_node_t* vfs_node_new(vfs_fs_t* fs, uint8_t type, uint32_t cluster,
                         uint32_t parent_cluster, uint32_t entry_lba,
                         uint32_t entry_index, const char* name, uint32_t size) {
    vfs_node_t* n = kzalloc(sizeof(vfs_node_t));
    if (!n) return 0;

    n->fs = fs;
    n->type = type;
    n->cluster = cluster;
    n->parent_cluster = parent_cluster;
    n->entry_lba = entry_lba;
    n->entry_index = entry_index;
    n->flags = 0;
    n->size = size;

    int i = 0;
    if (name) {
        for (; name[i] && i < VFS_NAME_MAX - 1; i++) n->name[i] = name[i];
    }
    n->name[i] = 0;
    return n;
}

void vfs_node_free(vfs_node_t* node) {
    if (node) kfree(node);
}

vfs_file_t* vfs_file_new(vfs_node_t* node, uint32_t flags) {
    if (!node) return 0;
    vfs_file_t* f = kzalloc(sizeof(vfs_file_t));
    if (!f) return 0;
    f->node = node;
    f->flags = flags;
    f->offset = 0;
    f->refs = 1;
    return f;
}

void vfs_file_ref(vfs_file_t* file) {
    if (file) file->refs++;
}

void vfs_file_unref(vfs_file_t* file) {
    if (!file) return;
    if (--file->refs > 0) return;
    vfs_node_free(file->node);
    kfree(file);
}

static int split_path(const char* path, char* dir, int dir_size,
                      char* name, int name_size) {
    if (!path || !*path) return VFS_ERR_INVAL;

    int last = -1;
    for (int i = 0; path[i]; i++) {
        if (path[i] == '/') last = i;
    }

    int dlen = 0;
    if (last < 0) {
        dir[0] = 0;
    } else if (last == 0) {
        dir[0] = '/';
        dir[1] = 0;
        dlen = 1;
    } else {
        for (int i = 0; i < last && dlen < dir_size - 1; i++) {
            dir[dlen++] = path[i];
        }
        dir[dlen] = 0;
    }

    const char* base = (last < 0) ? path : path + last + 1;
    int nlen = 0;
    while (base[nlen] && nlen < name_size - 1) {
        name[nlen] = base[nlen];
        nlen++;
    }
    name[nlen] = 0;

    if (nlen == 0) return VFS_ERR_INVAL;
    if (name[0] == '.' && name[1] == 0) return VFS_ERR_INVAL;
    if (name[0] == '.' && name[1] == '.' && name[2] == 0) return VFS_ERR_INVAL;
    return VFS_OK;
}

static vfs_mount_t* vfs_find_mount(const char* path, const char** rest) {
    vfs_mount_t* best = 0;
    int best_len = -1;
    for (int i = 0; i < mount_count; i++) {
        if (!mounts[i].used) continue;
        int len = 0;
        while (mounts[i].path[len]) len++;
        int ok = 1;
        for (int k = 0; k < len; k++) {
            if (path[k] != mounts[i].path[k]) { ok = 0; break; }
        }
        if (!ok) continue;
        if (len > 1 && path[len] != 0 && path[len] != '/') continue;
        if (len > best_len) {
            best = &mounts[i];
            best_len = len;
        }
    }
    if (!best) return 0;
    const char* p = path + best_len;
    while (*p == '/') p++;
    *rest = p;
    return best;
}

static int resolve_node(const char* path, vfs_node_t** out) {
    if (!mounted || !root_fs || !cwd_node) return VFS_ERR_NOTMOUNT;
    if (!path || !*path) {
        *out = node_dup(cwd_node);
        return *out ? VFS_OK : VFS_ERR_NOMEM;
    }

    vfs_fs_t* fs;
    vfs_node_t* cur;
    const char* p;
    if (path[0] == '/') {
        const char* rest = 0;
        vfs_mount_t* m = vfs_find_mount(path, &rest);
        if (!m || !m->root_node) return VFS_ERR_NOENT;
        fs = m->fs_ptr;
        cur = node_dup(m->root_node);
        p = rest;
        if (!*p) {
            *out = cur;
            return cur ? VFS_OK : VFS_ERR_NOMEM;
        }
    } else {
        fs = cwd_node->fs;
        cur = node_dup(cwd_node);
        p = path;
    }
    if (!cur) return VFS_ERR_NOMEM;

    while (*p) {
        char comp[VFS_NAME_MAX];
        int n = 0;
        while (*p && *p != '/') {
            if (n < (int)sizeof(comp) - 1) comp[n++] = *p;
            p++;
        }
        comp[n] = 0;
        while (*p == '/') p++;
        if (n == 0) continue;

        if (comp[0] == '.' && comp[1] == 0) continue;

        vfs_node_t* next = 0;
        int r = fs->lookup(fs, cur, comp, &next);
        if (r != VFS_OK) {
            vfs_node_free(cur);
            return r;
        }
        vfs_node_free(cur);
        cur = next;
    }

    *out = cur;
    return VFS_OK;
}

static int resolve_parent(const char* path, vfs_node_t** parent, char* name) {
    char dir[256];
    int r = split_path(path, dir, sizeof(dir), name, VFS_NAME_MAX);
    if (r != VFS_OK) return r;

    if (dir[0] == 0) {
        *parent = node_dup(cwd_node);
    } else {
        r = resolve_node(dir, parent);
        if (r != VFS_OK) return r;
    }

    if (!*parent) return VFS_ERR_NOMEM;
    if ((*parent)->type != VFS_TYPE_DIR) {
        vfs_node_free(*parent);
        *parent = 0;
        return VFS_ERR_NOTDIR;
    }
    return VFS_OK;
}

vfs_file_t* vfs_open_path(const char* path, uint32_t flags) {
    if (!mounted || !root_fs) return 0;

    vfs_node_t* node = 0;
    int r = resolve_node(path, &node);

    if (r != VFS_OK && (flags & VFS_O_CREAT)) {
        vfs_node_t* parent = 0;
        char name[VFS_NAME_MAX];
        r = resolve_parent(path, &parent, name);
        if (r != VFS_OK) return 0;

        r = parent->fs->create(parent->fs, parent, name, VFS_TYPE_FILE, &node);
        vfs_node_free(parent);
        if (r != VFS_OK) return 0;
    } else if (r != VFS_OK) {
        return 0;
    }

    if (!node) return 0;
    if (node->type == VFS_TYPE_DIR &&
        (flags & (VFS_O_WRONLY | VFS_O_RDWR | VFS_O_TRUNC))) {
        vfs_node_free(node);
        return 0;
    }

    if ((flags & VFS_O_TRUNC) && node->type == VFS_TYPE_FILE) {
        if (node->fs->truncate(node->fs, node, 0) != VFS_OK) {
            vfs_node_free(node);
            return 0;
        }
    }

    vfs_file_t* f = vfs_file_new(node, flags);
    if (!f) {
        vfs_node_free(node);
        return 0;
    }
    return f;
}

long vfs_read_file(vfs_file_t* file, void* buf, uint32_t len) {
    if (!file || !file->node || !root_fs) return -1;
    if (file->node->type != VFS_TYPE_FILE) return -1;
    if (file->offset >= file->node->size || len == 0) return 0;

    uint64_t remain = file->node->size - file->offset;
    if (len > remain) len = (uint32_t)remain;

    int r = file->node->fs->read(file->node->fs, file->node, file->offset, buf, len);
    if (r < 0) return r;
    file->offset += (uint32_t)r;
    return r;
}

long vfs_write_file(vfs_file_t* file, const void* buf, uint32_t len) {
    if (!file || !file->node || !root_fs) return -1;
    if (!(file->flags & (VFS_O_WRONLY | VFS_O_RDWR))) return -1;
    if (file->node->type != VFS_TYPE_FILE) return -1;
    if (len == 0) return 0;

    int r = file->node->fs->write(file->node->fs, file->node, file->offset, buf, len);
    if (r < 0) return r;
    file->offset += (uint32_t)r;
    return r;
}

long vfs_seek_file(vfs_file_t* file, int64_t offset, int whence) {
    if (!file) return -1;

    int64_t base;
    if (whence == VFS_SEEK_SET) base = 0;
    else if (whence == VFS_SEEK_CUR) base = (int64_t)file->offset;
    else if (whence == VFS_SEEK_END) base = (int64_t)file->node->size;
    else return -1;

    int64_t pos = base + offset;
    if (pos < 0) return -1;
    file->offset = (uint64_t)pos;
    return (long)pos;
}

int vfs_readdir_file(vfs_file_t* file, vfs_dirent_t* out) {
    if (!file || !file->node || !root_fs) return -1;
    if (file->node->type != VFS_TYPE_DIR) return -1;

    int r = file->node->fs->readdir(file->node->fs, file->node, (uint32_t)file->offset, out);
    if (r == 1) file->offset++;
    return r;
}

int vfs_stat_path(const char* path, vfs_stat_t* st) {
    if (!st) return VFS_ERR_INVAL;
    vfs_node_t* n = 0;
    int r = resolve_node(path, &n);
    if (r != VFS_OK) return r;

    st->type = n->type;
    st->size = n->size;
    st->cluster = n->cluster;
    int i = 0;
    for (; n->name[i] && i < VFS_NAME_MAX - 1; i++) st->name[i] = n->name[i];
    st->name[i] = 0;

    vfs_node_free(n);
    return VFS_OK;
}

int vfs_mkdir_path(const char* path) {
    vfs_node_t* parent = 0;
    char name[VFS_NAME_MAX];
    int r = resolve_parent(path, &parent, name);
    if (r != VFS_OK) return r;

    vfs_node_t* out = 0;
    r = parent->fs->mkdir(parent->fs, parent, name, &out);
    vfs_node_free(out);
    vfs_node_free(parent);
    return r;
}

int vfs_unlink_path(const char* path) {
    vfs_node_t* parent = 0;
    char name[VFS_NAME_MAX];
    int r = resolve_parent(path, &parent, name);
    if (r != VFS_OK) return r;

    r = parent->fs->unlink(parent->fs, parent, name);
    vfs_node_free(parent);
    return r;
}

int vfs_rename_path(const char* oldpath, const char* newpath) {
    vfs_node_t* olddir = 0;
    vfs_node_t* newdir = 0;
    char oldname[VFS_NAME_MAX];
    char newname[VFS_NAME_MAX];

    int r = resolve_parent(oldpath, &olddir, oldname);
    if (r != VFS_OK) return r;
    r = resolve_parent(newpath, &newdir, newname);
    if (r != VFS_OK) {
        vfs_node_free(olddir);
        return r;
    }

    if (olddir->fs != newdir->fs) r = VFS_ERR_INVAL;
    else r = olddir->fs->rename(olddir->fs, olddir, oldname, newdir, newname);
    vfs_node_free(olddir);
    vfs_node_free(newdir);
    return r;
}

int vfs_chdir(const char* path) {
    if (path && path[0] == '.' && path[1] == '.' && path[2] == 0 &&
        cwd_path[0] == '/' && cwd_path[1] == 'm' && cwd_path[2] == 'n' &&
        cwd_path[3] == 't' && cwd_path[4] == '/' && cwd_path[5]) {
        int rest = 5;
        while (cwd_path[rest] && cwd_path[rest] != '/') rest++;
        if (cwd_path[rest] == 0) path = "/";
    }
    vfs_node_t* n = 0;
    int r = resolve_node(path, &n);
    if (r != VFS_OK) return r;
    if (n->type != VFS_TYPE_DIR) {
        vfs_node_free(n);
        return VFS_ERR_NOTDIR;
    }

    if (cwd_node && cwd_node != cwd_node->fs->root) vfs_node_free(cwd_node);
    cwd_node = n;

    if (path && path[0] == '/') {
        int i = 0;
        for (; path[i] && i < (int)sizeof(cwd_path) - 1; i++) cwd_path[i] = path[i];
        cwd_path[i] = 0;
    } else if (path && path[0] == '.' && path[1] == '.' && path[2] == 0) {
        int len = (int)strlen(cwd_path);
        while (len > 0 && cwd_path[len - 1] != '/') len--;
        if (len > 1) len--;
        cwd_path[len] = 0;
        if (len == 0) {
            cwd_path[0] = '/';
            cwd_path[1] = 0;
        }
    } else if (!(path && path[0] == '.' && path[1] == 0)) {
        int len = (int)strlen(cwd_path);
        if (len == 0) {
            cwd_path[0] = '/';
            cwd_path[1] = 0;
            len = 1;
        }
        if (len > 1 && len < (int)sizeof(cwd_path) - 1) cwd_path[len++] = '/';
        for (int i = 0; path && path[i] && len < (int)sizeof(cwd_path) - 1; i++) {
            cwd_path[len++] = path[i];
        }
        cwd_path[len] = 0;
    }

    return VFS_OK;
}

void vfs_getcwd(char* buf, int size) {
    if (!buf || size <= 0) return;
    int i = 0;
    while (cwd_path[i] && i < size - 1) {
        buf[i] = cwd_path[i];
        i++;
    }
    buf[i] = 0;
    if (i == 0) {
        buf[0] = '/';
        if (size > 1) buf[1] = 0;
    }
}

int vfs_ls(const char* path) {
    if (path && (vfs_streq(path, "/mnt") || vfs_streq(path, "/mnt/"))) {
        kprintf("Mounts: %d\n", mount_count);
        for (int i = 0; i < mount_count; i++) {
            if (!mounts[i].used) continue;
            kprintf("  %-18s %-10s %-6s p%u\n",
                    mounts[i].path, mounts[i].dev, mounts[i].fs,
                    (unsigned int)mounts[i].partition);
        }
        return VFS_OK;
    }
    vfs_node_t* dir = 0;
    int r = resolve_node(path, &dir);
    if (r != VFS_OK) return r;
    if (dir->type != VFS_TYPE_DIR) {
        vfs_node_free(dir);
        return VFS_ERR_NOTDIR;
    }

    char pwd[256];
    vfs_getcwd(pwd, sizeof(pwd));
    const char* show = (path && *path) ? path : pwd;
    kprintf("Directory of %s:\n", show);
    kprintf("-----------------------------------\n");

    vfs_dirent_t de;
    uint32_t idx = 0;
    int count = 0;
    for (;;) {
        r = dir->fs->readdir(dir->fs, dir, idx, &de);
        if (r != 1) break;
        idx++;
        kprintf("  %-12s %s %8u  start=%u\n",
                de.name,
                de.type == VFS_TYPE_DIR ? "<DIR> " : "      ",
                (unsigned int)de.size,
                (unsigned int)de.cluster);
        count++;
    }

    if (count == 0) kprintf("  (empty)\n");
    kprintf("-----------------------------------\n");
    kprintf("%d entries\n", count);
    vfs_node_free(dir);
    return VFS_OK;
}

int vfs_cat(const char* path) {
    vfs_file_t* f = vfs_open_path(path, VFS_O_RDONLY);
    if (!f) return VFS_ERR_NOENT;

    uint8_t buf[512];
    for (;;) {
        long n = vfs_read_file(f, buf, sizeof(buf));
        if (n <= 0) break;
        for (long i = 0; i < n; i++) terminal_putchar((char)buf[i]);
    }
    vfs_file_unref(f);
    return VFS_OK;
}

int vfs_write_path(const char* path, const void* data, uint32_t size) {
    vfs_file_t* f = vfs_open_path(path, VFS_O_WRONLY | VFS_O_CREAT | VFS_O_TRUNC);
    if (!f) return VFS_ERR_IO;

    long n = vfs_write_file(f, data, size);
    vfs_file_unref(f);
    return (n == (long)size) ? VFS_OK : VFS_ERR_IO;
}
