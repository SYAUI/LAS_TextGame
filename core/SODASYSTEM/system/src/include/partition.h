/* partition.h - MBR/GPT 分区表解析、编辑与分区视图 */
#ifndef SODA_PARTITION_H
#define SODA_PARTITION_H

#include "types.h"
#include "blockdev.h"

#define PART_MAX_ENTRIES 128
#define PART_NAME_LEN    36
#define PART_TYPE_LEN    40

typedef enum {
    PART_TABLE_NONE = 0,
    PART_TABLE_MBR  = 1,
    PART_TABLE_GPT  = 2
} part_table_type_t;

typedef struct {
    int      used;
    int      number;
    uint64_t start_lba;
    uint64_t sectors;
    uint8_t  mbr_type;
    uint8_t  gpt_type[16];
    int      bootable;
    char     type_name[PART_TYPE_LEN];
    char     name[PART_NAME_LEN];
} part_entry_t;

typedef struct {
    part_table_type_t type;
    block_device_t*   disk;
    uint32_t          disk_sectors;
    uint32_t          entry_count;
    part_entry_t*     entries;
    uint8_t           disk_guid[16];
    uint64_t          first_usable;
    uint64_t          last_usable;
    uint32_t          gpt_entry_count;
    uint32_t          gpt_entry_size;
    uint64_t          gpt_entry_lba;
} part_table_t;

int  partition_scan(block_device_t* disk, part_table_t** out);
void partition_free(part_table_t* table);
int  partition_add_bdevs(part_table_t* table);

int  partition_mklabel(block_device_t* disk, part_table_type_t type);
int  partition_create_mb(block_device_t* disk, uint32_t start_mb,
                         uint32_t size_mb, const char* type, int auto_start);
int  partition_delete(block_device_t* disk, int number);

void partition_print(part_table_t* table);
const char* partition_table_name(part_table_type_t type);
const char* partition_mbr_type_name(uint8_t type);

#endif
