/* bootinfo.h - 引导阶段传递的硬件信息 */
#ifndef SODA_BOOTINFO_H
#define SODA_BOOTINFO_H

#include "types.h"

#define BOOT_INFO_ADDR      0x9000u
#define BOOT_INFO_MAGIC     0x41444F53u
#define BOOT_INFO_VERSION   2u
#define BOOT_E820_MAX       128u

#define E820_TYPE_USABLE    1u
#define E820_TYPE_RESERVED  2u
#define E820_TYPE_ACPI      3u
#define E820_TYPE_NVS       4u
#define E820_TYPE_UNUSABLE  5u

typedef struct {
    uint64_t base;
    uint64_t length;
    uint32_t type;
    uint32_t ext_attr;
} __attribute__((packed)) e820_entry_t;

/* VBE 线性帧缓冲信息，引导阶段填写 */
typedef struct {
    uint64_t phys;
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t pitch;
    uint32_t present;
    uint8_t  red_pos;
    uint8_t  red_size;
    uint8_t  green_pos;
    uint8_t  green_size;
    uint8_t  blue_pos;
    uint8_t  blue_size;
    uint16_t reserved;
} __attribute__((packed)) fb_info_t;

typedef struct {
    uint32_t     magic;
    uint32_t     version;
    uint32_t     e820_count;
    uint32_t     boot_drive;
    e820_entry_t entries[BOOT_E820_MAX];
    fb_info_t    fb;
} __attribute__((packed)) boot_info_t;

void bootinfo_init(uint32_t addr);
const boot_info_t* bootinfo_get(void);
const fb_info_t*   bootinfo_fb(void);
int  bootinfo_valid(void);
uint64_t bootinfo_usable_bytes(void);
uint64_t bootinfo_total_bytes(void);
uint32_t bootinfo_usable_mb(void);
uint32_t bootinfo_total_mb(void);
void bootinfo_print_summary(void);
void bootinfo_print_map(void);
const char* bootinfo_type_name(uint32_t type);

#endif
