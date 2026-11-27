/* fs.c - 文件系统探测与驱动分派 */
#include "fs.h"
#include "fat.h"
#include "exfat.h"

fs_type_t fs_probe(block_device_t* bdev) {
    if (!bdev || !bdev->present || bdev->sectors < 2) return FS_TYPE_NONE;

    fs_type_t t = fat_probe(bdev);
    if (t != FS_TYPE_NONE) return t;
    t = exfat_probe(bdev);
    if (t != FS_TYPE_NONE) return t;
    return FS_TYPE_NONE;
}

const char* fs_type_name(fs_type_t type) {
    switch (type) {
        case FS_TYPE_FAT12: return "FAT12";
        case FS_TYPE_FAT16: return "FAT16";
        case FS_TYPE_FAT32: return "FAT32";
        case FS_TYPE_EXFAT: return "exFAT";
        case FS_TYPE_UNKNOWN: return "unknown";
        default: return "none";
    }
}

vfs_fs_t* fs_mount(block_device_t* bdev) {
    fs_type_t t = fs_probe(bdev);
    if (t == FS_TYPE_FAT12 || t == FS_TYPE_FAT16 || t == FS_TYPE_FAT32) {
        return fat_mount(bdev);
    }
    if (t == FS_TYPE_EXFAT) return exfat_mount(bdev);
    return 0;
}
