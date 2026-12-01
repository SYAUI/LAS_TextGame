/* vfs.h - 虚拟文件系统接口 */
#ifndef SODA_VFS_H
#define SODA_VFS_H

#include "types.h"
#include "blockdev.h"

#define VFS_NAME_MAX 256
#define VFS_MAX_FDS  16
#define VFS_MAX_MOUNTS 8

typedef struct {
    char     path[32];
    char     dev[16];
    char     fs[16];
    uint32_t partition;
} vfs_mount_info_t;

#define VFS_TYPE_FILE 1
#define VFS_TYPE_DIR  2

#define VFS_O_RDONLY 0x0000
#define VFS_O_WRONLY 0x0001
#define VFS_O_RDWR   0x0002
#define VFS_O_CREAT  0x0040
#define VFS_O_TRUNC  0x0200

#define VFS_SEEK_SET 0
#define VFS_SEEK_CUR 1
#define VFS_SEEK_END 2

#define VFS_OK           0
#define VFS_ERR_NOENT   -1
#define VFS_ERR_EXIST   -2
#define VFS_ERR_NOTDIR  -3
#define VFS_ERR_ISDIR   -4
#define VFS_ERR_FULL    -5
#define VFS_ERR_IO      -6
#define VFS_ERR_INVAL   -7
#define VFS_ERR_NOTEMPTY -8
#define VFS_ERR_NOTMOUNT -9
#define VFS_ERR_NOMEM   -10

typedef struct vfs_node vfs_node_t;
typedef struct vfs_fs   vfs_fs_t;
typedef struct vfs_file vfs_file_t;

typedef struct {
    char     name[VFS_NAME_MAX];
    uint8_t  type;
    uint32_t size;
    uint32_t cluster;
} vfs_dirent_t;

typedef struct {
    uint32_t type;
    uint32_t size;
    uint32_t cluster;
    char     name[VFS_NAME_MAX];
} vfs_stat_t;

struct vfs_node {
    vfs_fs_t* fs;
    uint8_t   type;
    uint32_t  size;
    uint32_t  cluster;
    uint32_t  parent_cluster;
    uint32_t  entry_lba;
    uint32_t  entry_index;
    uint32_t  flags;
    char      name[VFS_NAME_MAX];
};

struct vfs_file {
    vfs_node_t* node;
    uint64_t    offset;
    uint32_t    flags;
    uint32_t    refs;
};

struct vfs_fs {
    char            name[16];
    block_device_t* bdev;
    int             bdev_owned;
    void*           priv;
    vfs_node_t*     root;

    int (*lookup)(vfs_fs_t* fs, vfs_node_t* dir, const char* name,
                  vfs_node_t** out);
    int (*readdir)(vfs_fs_t* fs, vfs_node_t* dir, uint32_t index,
                   vfs_dirent_t* out);
    int (*read)(vfs_fs_t* fs, vfs_node_t* node, uint64_t offset,
                void* buf, uint32_t len);
    int (*write)(vfs_fs_t* fs, vfs_node_t* node, uint64_t offset,
                 const void* buf, uint32_t len);
    int (*create)(vfs_fs_t* fs, vfs_node_t* dir, const char* name,
                  int type, vfs_node_t** out);
    int (*unlink)(vfs_fs_t* fs, vfs_node_t* dir, const char* name);
    int (*mkdir)(vfs_fs_t* fs, vfs_node_t* dir, const char* name,
                 vfs_node_t** out);
    int (*rename)(vfs_fs_t* fs, vfs_node_t* olddir, const char* oldname,
                  vfs_node_t* newdir, const char* newname);
    int (*truncate)(vfs_fs_t* fs, vfs_node_t* node, uint32_t size);
    int (*sync)(vfs_fs_t* fs);
    void (*info)(vfs_fs_t* fs);
    void (*destroy)(vfs_fs_t* fs);
};

void vfs_init(void);
int  vfs_mount_root(void);
int  vfs_mount_all(void);
int  vfs_mount_partition(int number);
int  vfs_mount_count(void);
int  vfs_mount_info_at(int index, vfs_mount_info_t* out);
int  vfs_mounted(void);
int  vfs_current_partition(void);
const char* vfs_current_table(void);
int  vfs_sync(void);
const char* vfs_fs_name(void);
void vfs_print_info(void);

vfs_node_t* vfs_node_new(vfs_fs_t* fs, uint8_t type, uint32_t cluster,
                         uint32_t parent_cluster, uint32_t entry_lba,
                         uint32_t entry_index, const char* name, uint32_t size);
void vfs_node_free(vfs_node_t* node);

vfs_file_t* vfs_file_new(vfs_node_t* node, uint32_t flags);
vfs_file_t* vfs_open_path(const char* path, uint32_t flags);
void vfs_file_ref(vfs_file_t* file);
void vfs_file_unref(vfs_file_t* file);

long vfs_read_file(vfs_file_t* file, void* buf, uint32_t len);
long vfs_write_file(vfs_file_t* file, const void* buf, uint32_t len);
long vfs_seek_file(vfs_file_t* file, int64_t offset, int whence);
int  vfs_readdir_file(vfs_file_t* file, vfs_dirent_t* out);

int vfs_stat_path(const char* path, vfs_stat_t* st);
int vfs_mkdir_path(const char* path);
int vfs_unlink_path(const char* path);
int vfs_rename_path(const char* oldpath, const char* newpath);
int vfs_chdir(const char* path);
void vfs_getcwd(char* buf, int size);

int vfs_ls(const char* path);
int vfs_cat(const char* path);
int vfs_write_path(const char* path, const void* data, uint32_t size);

#endif
