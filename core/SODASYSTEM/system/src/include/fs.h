/* fs.h - 文件系统探测与挂载分派 */
#ifndef SODA_FS_H
#define SODA_FS_H

#include "vfs.h"

typedef enum {
    FS_TYPE_NONE = 0,
    FS_TYPE_FAT12,
    FS_TYPE_FAT16,
    FS_TYPE_FAT32,
    FS_TYPE_EXFAT,
    FS_TYPE_UNKNOWN
} fs_type_t;

fs_type_t   fs_probe(block_device_t* bdev);
const char* fs_type_name(fs_type_t type);
vfs_fs_t*   fs_mount(block_device_t* bdev);

#endif
