/* blockdev.h - 块设备与分区视图 */
#ifndef SODA_BLOCKDEV_H
#define SODA_BLOCKDEV_H

#include "types.h"

#define BLOCKDEV_SECTOR_SIZE 512
#define BLOCKDEV_MAX_PARTS   16

typedef struct block_device {
    char     name[16];
    uint32_t sectors;
    uint32_t offset;
    int      present;
    int      number;
    struct block_device* parent;
} block_device_t;

void blockdev_init(void);
block_device_t* blockdev_disk(void);

void blockdev_clear_partitions(void);
block_device_t* blockdev_add_partition(block_device_t* parent,
                                       uint32_t start, uint32_t count,
                                       int number);
block_device_t* blockdev_find_partition(int number);

int blockdev_read(block_device_t* dev, uint32_t lba, void* buf);
int blockdev_write(block_device_t* dev, uint32_t lba, const void* buf);

#endif
