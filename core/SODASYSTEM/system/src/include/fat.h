/* fat.h - FAT12/16/32 驱动内部接口 */
#ifndef SODA_FAT_H
#define SODA_FAT_H

#include "vfs.h"
#include "fs.h"

fs_type_t fat_probe(block_device_t* bdev);
vfs_fs_t* fat_mount(block_device_t* bdev);
void      fat_destroy(vfs_fs_t* vfs);

#endif
