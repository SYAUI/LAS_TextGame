/* blockdev.c - ATA 块设备与分区偏移视图 */
#include "blockdev.h"
#include "ata.h"
#include "lib.h"

static block_device_t disk;
static block_device_t parts[BLOCKDEV_MAX_PARTS];
static int part_count;

void blockdev_init(void) {
    memset(&disk, 0, sizeof(disk));
    disk.name[0] = 'a'; disk.name[1] = 't'; disk.name[2] = 'a';
    disk.name[3] = '0'; disk.name[4] = 0;
    disk.sectors = ata_get_sector_count();
    disk.offset = 0;
    disk.present = ata_is_present();
    disk.number = 0;
    disk.parent = 0;
    part_count = 0;
}

block_device_t* blockdev_disk(void) {
    return &disk;
}

void blockdev_clear_partitions(void) {
    part_count = 0;
    memset(parts, 0, sizeof(parts));
}

block_device_t* blockdev_add_partition(block_device_t* parent,
                                       uint32_t start, uint32_t count,
                                       int number) {
    if (!parent || !parent->present) return 0;
    if (part_count >= BLOCKDEV_MAX_PARTS) return 0;
    if (start >= parent->sectors) return 0;
    if (count == 0 || count > parent->sectors - start) return 0;

    block_device_t* p = &parts[part_count++];
    memset(p, 0, sizeof(*p));
    p->sectors = count;
    p->offset = parent->offset + start;
    p->present = 1;
    p->number = number;
    p->parent = parent;

    int pos = 0;
    const char* base = parent->name;
    while (base[pos] && pos < 8) { p->name[pos] = base[pos]; pos++; }
    p->name[pos++] = 'p';
    if (number >= 100) p->name[pos++] = (char)('0' + number / 100);
    if (number >= 10) p->name[pos++] = (char)('0' + (number / 10) % 10);
    p->name[pos++] = (char)('0' + number % 10);
    p->name[pos] = 0;
    return p;
}

block_device_t* blockdev_find_partition(int number) {
    for (int i = 0; i < part_count; i++) {
        if (parts[i].number == number) return &parts[i];
    }
    return 0;
}

int blockdev_read(block_device_t* dev, uint32_t lba, void* buf) {
    if (!dev || !dev->present || !buf) return -1;
    if (lba >= dev->sectors) return -1;
    return ata_read_sector(dev->offset + lba, (uint8_t*)buf);
}

int blockdev_write(block_device_t* dev, uint32_t lba, const void* buf) {
    if (!dev || !dev->present || !buf) return -1;
    if (lba >= dev->sectors) return -1;
    return ata_write_sector(dev->offset + lba, (const uint8_t*)buf);
}
