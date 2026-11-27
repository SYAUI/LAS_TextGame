/* exfat.h - exFAT 驱动内部接口 */
#ifndef SODA_EXFAT_H
#define SODA_EXFAT_H

#include "vfs.h"
#include "fs.h"

fs_type_t exfat_probe(block_device_t* bdev);
vfs_fs_t* exfat_mount(block_device_t* bdev);
void      exfat_destroy(vfs_fs_t* vfs);

#endif
