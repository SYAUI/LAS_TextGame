/* partition.c - MBR/GPT 分区表解析、编辑与 CRC32 */
#include "partition.h"
#include "blockdev.h"
#include "heap.h"
#include "lib.h"
#include "vfs.h"
#include "clock.h"

#define MBR_PART_OFF   446
#define MBR_PART_SIZE  16
#define MBR_SIG_OFF    510
#define MBR_MAX_PRIMARY 4

#define GPT_HEADER_LBA 1
#define GPT_ENTRY_COUNT 128
#define GPT_ENTRY_SIZE  128
#define GPT_ENTRY_SECTORS 32
#define GPT_HEADER_SIZE 92

static const uint8_t guid_basic[16] = {
    0xA2,0xA0,0xD0,0xEB,0xE5,0xB9,0x33,0x44,
    0x87,0xC0,0x68,0xB6,0xB7,0x26,0x99,0xC7
};
static const uint8_t guid_efi[16] = {
    0x28,0x73,0x2A,0xC1,0x1F,0xF8,0xD2,0x11,
    0xBA,0x4B,0x00,0xA0,0xC9,0x3E,0xC9,0x3B
};
static const uint8_t guid_linux[16] = {
    0xAF,0x3D,0xC6,0x0F,0x83,0x84,0x72,0x47,
    0x8E,0x79,0x3D,0x69,0xD8,0x47,0x7D,0xE4
};
static const uint8_t guid_swap[16] = {
    0x6D,0xFD,0x57,0x06,0xAB,0xA4,0xC4,0x43,
    0x84,0xE5,0x09,0x33,0xC8,0x4B,0x4F,0x4F
};
static const uint8_t guid_ms_reserved[16] = {
    0x16,0xE3,0xC9,0xE3,0x5C,0x0B,0xB8,0x4D,
    0x81,0x7D,0xF9,0x2D,0xF0,0x02,0x15,0xAE
};

static uint16_t le16(const uint8_t* p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static uint32_t le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t le64(const uint8_t* p) {
    return (uint64_t)le32(p) | ((uint64_t)le32(p + 4) << 32);
}
static void put32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void put64(uint8_t* p, uint64_t v) {
    put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32));
}

static uint32_t crc32_bytes(const void* data, size_t len) {
    const uint8_t* p = (const uint8_t*)data;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = (uint32_t)-(int32_t)(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

static int guid_zero(const uint8_t* g) {
    for (int i = 0; i < 16; i++) if (g[i]) return 0;
    return 1;
}

static int guid_eq(const uint8_t* a, const uint8_t* b) {
    return memcmp(a, b, 16) == 0;
}

static void guid_random(uint8_t* out, uint32_t salt) {
    static uint32_t state = 0x9E3779B9u;
    uint32_t x = state ^ salt ^ (uint32_t)clock_ms();
    for (int i = 0; i < 16; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        out[i] = (uint8_t)x;
    }
    if (guid_zero(out)) out[0] = 1;
    out[6] = (uint8_t)((out[6] & 0x0F) | 0x40);
    out[8] = (uint8_t)((out[8] & 0x3F) | 0x80);
    state = x;
}


static const char* gpt_type_name(const uint8_t* g) {
    if (guid_eq(g, guid_basic)) return "Microsoft basic data";
    if (guid_eq(g, guid_efi)) return "EFI system";
    if (guid_eq(g, guid_linux)) return "Linux filesystem";
    if (guid_eq(g, guid_swap)) return "Linux swap";
    if (guid_eq(g, guid_ms_reserved)) return "Microsoft reserved";
    return "GPT unknown";
}

const char* partition_mbr_type_name(uint8_t type) {
    switch (type) {
        case 0x01: return "FAT12";
        case 0x04: return "FAT16 <32M";
        case 0x06: return "FAT16";
        case 0x07: return "exFAT/NTFS";
        case 0x0B: return "FAT32 CHS";
        case 0x0C: return "FAT32 LBA";
        case 0x0E: return "FAT16 LBA";
        case 0x0F: case 0x05: return "Extended";
        case 0x82: return "Linux swap";
        case 0x83: return "Linux";
        case 0xEE: return "GPT protective";
        case 0xEF: return "EFI system";
        default:   return "Unknown";
    }
}

const char* partition_table_name(part_table_type_t type) {
    switch (type) {
        case PART_TABLE_MBR: return "MBR";
        case PART_TABLE_GPT: return "GPT";
        default:             return "raw/none";
    }
}

static void name_to_utf16(const char* src, uint8_t* out) {
    memset(out, 0, 72);
    if (!src) return;
    for (int i = 0; i < 36 && src[i]; i++) {
        out[i * 2] = (uint8_t)src[i];
        out[i * 2 + 1] = 0;
    }
}

static void utf16_to_ascii(const uint8_t* src, char* out, int size) {
    if (size <= 0) return;
    int pos = 0;
    for (int i = 0; i < 36 && pos < size - 1; i++) {
        uint16_t c = (uint16_t)src[i * 2] | ((uint16_t)src[i * 2 + 1] << 8);
        if (c == 0) break;
        out[pos++] = (c < 0x80) ? (char)c : '?';
    }
    out[pos] = 0;
}

static int read_sec(block_device_t* disk, uint64_t lba, void* buf) {
    if (lba >= disk->sectors) return -1;
    return blockdev_read(disk, (uint32_t)lba, buf);
}

static int write_sec(block_device_t* disk, uint64_t lba, const void* buf) {
    if (lba >= disk->sectors) return -1;
    return blockdev_write(disk, (uint32_t)lba, buf);
}

static int looks_like_fs_boot(const uint8_t* sec) {
    if (memcmp(sec + 3, "EXFAT   ", 8) == 0) return 1;
    uint16_t bps = le16(sec + 11);
    uint8_t spc = sec[13];
    uint16_t reserved = le16(sec + 14);
    uint8_t fats = sec[16];
    return bps == 512 && spc != 0 && reserved != 0 && fats != 0;
}

static void entry_add_mbr(part_table_t* t, int number, const uint8_t* e) {
    if (number < 1 || number > PART_MAX_ENTRIES) return;
    part_entry_t* p = &t->entries[number - 1];
    p->used = 1;
    p->number = number;
    p->bootable = (e[0] == 0x80);
    p->mbr_type = e[4];
    p->start_lba = le32(e + 8);
    p->sectors = le32(e + 12);
    p->type_name[0] = 0;
    const char* n = partition_mbr_type_name(p->mbr_type);
    int i = 0;
    for (; n[i] && i < PART_TYPE_LEN - 1; i++) p->type_name[i] = n[i];
    p->type_name[i] = 0;
    p->name[0] = 0;
    if (t->entry_count < (uint32_t)number) t->entry_count = (uint32_t)number;
}

static void parse_ebr(part_table_t* t, block_device_t* disk, uint32_t ext_base,
                      int* logical_no) {
    uint32_t ebr = ext_base;
    uint8_t sec[512];

    for (int guard = 0; guard < 32; guard++) {
        if (read_sec(disk, ebr, sec) != 0) return;
        if (sec[MBR_SIG_OFF] != 0x55 || sec[MBR_SIG_OFF + 1] != 0xAA) return;
        uint8_t* e0 = sec + MBR_PART_OFF;
        uint32_t start = le32(e0 + 8);
        uint32_t count = le32(e0 + 12);
        if (count && e0[4] != 0x00 && e0[4] != 0x05 && e0[4] != 0x0F) {
            if (*logical_no <= PART_MAX_ENTRIES) {
                entry_add_mbr(t, *logical_no, e0);
                part_entry_t* p = &t->entries[*logical_no - 1];
                p->start_lba = (uint64_t)ebr + start;
                (*logical_no)++;
            }
        }
        uint8_t* e1 = sec + MBR_PART_OFF + MBR_PART_SIZE;
        uint32_t next = le32(e1 + 8);
        if (next == 0 || e1[4] == 0) return;
        ebr = ext_base + next;
    }
}

static int scan_mbr(block_device_t* disk, part_table_t* t, const uint8_t* sec) {
    t->type = PART_TABLE_MBR;
    t->entry_count = 0;
    int logical_no = 5;
    for (int i = 0; i < MBR_MAX_PRIMARY; i++) {
        const uint8_t* e = sec + MBR_PART_OFF + i * MBR_PART_SIZE;
        if (e[4] == 0) continue;
        if (e[4] == 0x05 || e[4] == 0x0F) {
            uint32_t ext = le32(e + 8);
            if (ext < disk->sectors) parse_ebr(t, disk, ext, &logical_no);
            continue;
        }
        entry_add_mbr(t, i + 1, e);
    }
    return 0;
}

static int gpt_parse_header(block_device_t* disk, uint64_t lba,
                            uint8_t* hdr, uint8_t** entries,
                            uint32_t* count_out, uint32_t* size_out,
                            uint64_t* entries_lba_out,
                            uint64_t* first_out, uint64_t* last_out,
                            uint8_t* disk_guid_out) {
    if (read_sec(disk, lba, hdr) != 0) return -1;
    if (memcmp(hdr, "EFI PART", 8) != 0) return -1;
    uint32_t hsize = le32(hdr + 12);
    if (hsize < GPT_HEADER_SIZE || hsize > 512) return -1;
    uint32_t stored = le32(hdr + 16);
    uint8_t tmp[512];
    memcpy(tmp, hdr, 512);
    memset(tmp + 16, 0, 4);
    if (crc32_bytes(tmp, hsize) != stored) return -1;

    uint64_t my_lba = le64(hdr + 24);
    uint64_t alt_lba = le64(hdr + 32);
    uint64_t first = le64(hdr + 40);
    uint64_t last = le64(hdr + 48);
    uint64_t elba = le64(hdr + 72);
    uint32_t count = le32(hdr + 80);
    uint32_t esize = le32(hdr + 84);
    uint32_t ecrc = le32(hdr + 88);

    if (my_lba != lba || alt_lba >= disk->sectors) return -1;
    if (count == 0 || count > 128 || esize < 128 || esize > 1024) return -1;
    if (first < 2 || last >= disk->sectors || last < first) return -1;

    size_t bytes = (size_t)count * esize;
    if (bytes > 1024 * 1024) return -1;
    uint32_t secs = (uint32_t)((bytes + 511) / 512);
    if (elba + secs > disk->sectors) return -1;

    uint8_t* ents = kmalloc(bytes);
    if (!ents) return -1;
    memset(ents, 0, bytes);
    for (uint32_t i = 0; i < secs; i++) {
        if (read_sec(disk, elba + i, ents + i * 512) != 0) {
            kfree(ents);
            return -1;
        }
    }
    if (crc32_bytes(ents, bytes) != ecrc) {
        kfree(ents);
        return -1;
    }

    *entries = ents;
    *count_out = count;
    *size_out = esize;
    *entries_lba_out = elba;
    *first_out = first;
    *last_out = last;
    memcpy(disk_guid_out, hdr + 56, 16);
    return 0;
}

static int scan_gpt(block_device_t* disk, part_table_t* t) {
    uint8_t hdr[512];
    uint8_t* entries = 0;
    uint32_t count = 0, esize = 0;
    uint64_t elba = 0, first = 0, last = 0;
    uint8_t disk_guid[16];

    if (gpt_parse_header(disk, GPT_HEADER_LBA, hdr, &entries, &count, &esize,
                         &elba, &first, &last, disk_guid) != 0) {
        entries = 0;
        if (gpt_parse_header(disk, disk->sectors - 1, hdr, &entries, &count,
                             &esize, &elba, &first, &last, disk_guid) != 0) {
            return -1;
        }
    }

    t->type = PART_TABLE_GPT;
    t->first_usable = first;
    t->last_usable = last;
    t->gpt_entry_count = count;
    t->gpt_entry_size = esize;
    t->gpt_entry_lba = elba;
    memcpy(t->disk_guid, disk_guid, 16);

    for (uint32_t i = 0; i < count; i++) {
        uint8_t* e = entries + (size_t)i * esize;
        int used = 0;
        for (int j = 0; j < 16; j++) if (e[j]) { used = 1; break; }
        if (!used) continue;
        uint64_t start = le64(e + 32);
        uint64_t end = le64(e + 40);
        if (end < start || end >= disk->sectors) continue;

        part_entry_t* p = &t->entries[i];
        p->used = 1;
        p->number = (int)i + 1;
        p->start_lba = start;
        p->sectors = end - start + 1;
        memcpy(p->gpt_type, e, 16);
        const char* n = gpt_type_name(p->gpt_type);
        int k = 0;
        for (; n[k] && k < PART_TYPE_LEN - 1; k++) p->type_name[k] = n[k];
        p->type_name[k] = 0;
        utf16_to_ascii(e + 56, p->name, PART_NAME_LEN);
        if (t->entry_count < i + 1u) t->entry_count = i + 1u;
    }

    kfree(entries);
    return 0;
}

int partition_scan(block_device_t* disk, part_table_t** out) {
    if (!disk || !disk->present || !out) return VFS_ERR_INVAL;
    if (disk->sectors == 0) return VFS_ERR_IO;

    uint8_t sec[512];
    if (read_sec(disk, 0, sec) != 0) return VFS_ERR_IO;

    part_table_t* t = kzalloc(sizeof(part_table_t));
    if (!t) return VFS_ERR_NOMEM;
    t->disk = disk;
    t->disk_sectors = disk->sectors;
    t->entries = kzalloc(sizeof(part_entry_t) * PART_MAX_ENTRIES);
    if (!t->entries) {
        kfree(t);
        return VFS_ERR_NOMEM;
    }
    t->entry_count = 0;

    if (looks_like_fs_boot(sec)) {
        t->type = PART_TABLE_NONE;
        *out = t;
        return 0;
    }

    if (sec[MBR_SIG_OFF] == 0x55 && sec[MBR_SIG_OFF + 1] == 0xAA) {
        int protective = 0;
        for (int i = 0; i < MBR_MAX_PRIMARY; i++) {
            if (sec[MBR_PART_OFF + i * MBR_PART_SIZE + 4] == 0xEE) {
                protective = 1;
                break;
            }
        }
        if (protective) {
            if (scan_gpt(disk, t) == 0) {
                *out = t;
                return 0;
            }
        }
        scan_mbr(disk, t, sec);
        *out = t;
        return 0;
    }

    t->type = PART_TABLE_NONE;
    *out = t;
    return 0;
}

void partition_free(part_table_t* table) {
    if (!table) return;
    kfree(table->entries);
    kfree(table);
}

int partition_add_bdevs(part_table_t* table) {
    if (!table) return -1;
    blockdev_clear_partitions();
    if (table->type == PART_TABLE_NONE) return 0;
    for (uint32_t i = 0; i < PART_MAX_ENTRIES; i++) {
        part_entry_t* p = &table->entries[i];
        if (!p->used) continue;
        blockdev_add_partition(table->disk, (uint32_t)p->start_lba,
                               (uint32_t)p->sectors, p->number);
    }
    return 0;
}

void partition_print(part_table_t* table) {
    if (!table) return;
    kprintf("Partition table: %s, disk %u sectors (%u MB)\n",
            partition_table_name(table->type),
            (unsigned int)table->disk_sectors,
            (unsigned int)((uint64_t)table->disk_sectors * 512 / (1024 * 1024)));
    if (table->type == PART_TABLE_NONE) {
        kprintf("  (whole disk filesystem)\n");
        return;
    }
    kprintf("  #   start(LBA)   size             type\n");
    for (uint32_t i = 0; i < PART_MAX_ENTRIES; i++) {
        part_entry_t* p = &table->entries[i];
        if (!p->used) continue;
        kprintf("  %-3d %-12llu %-12llu %s%s\n",
                p->number,
                (unsigned long long)p->start_lba,
                (unsigned long long)p->sectors,
                p->type_name,
                p->name[0] ? " " : "");
        if (p->name[0]) kprintf("      name: %s\n", p->name);
    }
}

static int type_spec(const char* type, uint8_t* mbr, const uint8_t** guid,
                     const char** display) {
    if (!type) return -1;
    if (strcmp(type, "fat12") == 0) {
        *mbr = 0x01; *guid = guid_basic; *display = "FAT12"; return 0;
    }
    if (strcmp(type, "fat16") == 0) {
        *mbr = 0x06; *guid = guid_basic; *display = "FAT16"; return 0;
    }
    if (strcmp(type, "fat32") == 0) {
        *mbr = 0x0C; *guid = guid_basic; *display = "FAT32"; return 0;
    }
    if (strcmp(type, "exfat") == 0) {
        *mbr = 0x07; *guid = guid_basic; *display = "exFAT"; return 0;
    }
    if (strcmp(type, "linux") == 0) {
        *mbr = 0x83; *guid = guid_linux; *display = "Linux"; return 0;
    }
    if (strcmp(type, "efi") == 0) {
        *mbr = 0xEF; *guid = guid_efi; *display = "EFI"; return 0;
    }
    if (strcmp(type, "swap") == 0) {
        *mbr = 0x82; *guid = guid_swap; *display = "Swap"; return 0;
    }
    if (strcmp(type, "basic") == 0) {
        *mbr = 0x83; *guid = guid_basic; *display = "Basic"; return 0;
    }
    return -1;
}

static int gpt_write_table(part_table_t* t) {
    block_device_t* disk = t->disk;
    if (disk->sectors < 68) return VFS_ERR_INVAL;
    uint64_t last = disk->sectors - 1;
    uint64_t backup_entries_lba = last - GPT_ENTRY_SECTORS;
    uint64_t first_usable = GPT_ENTRY_SECTORS + 2;
    uint64_t last_usable = backup_entries_lba - 1;

    if (guid_zero(t->disk_guid)) guid_random(t->disk_guid, disk->sectors);

    uint8_t* ents = kzalloc(GPT_ENTRY_SECTORS * 512);
    if (!ents) return VFS_ERR_NOMEM;

    for (uint32_t i = 0; i < GPT_ENTRY_COUNT; i++) {
        part_entry_t* p = &t->entries[i];
        if (!p->used) continue;
        uint8_t* e = ents + (size_t)i * GPT_ENTRY_SIZE;
        memcpy(e, p->gpt_type, 16);
        if (guid_zero(e)) memcpy(e, guid_basic, 16);
        uint8_t unique[16];
        guid_random(unique, (uint32_t)(p->start_lba ^ (i * 0x45D9F3B)));
        memcpy(e + 16, unique, 16);
        put64(e + 32, p->start_lba);
        put64(e + 40, p->start_lba + p->sectors - 1);
        put64(e + 48, 0);
        name_to_utf16(p->name, e + 56);
    }

    uint32_t ents_crc = crc32_bytes(ents, GPT_ENTRY_SECTORS * 512);
    uint8_t hdr[512];
    memset(hdr, 0, sizeof(hdr));
    memcpy(hdr, "EFI PART", 8);
    put32(hdr + 8, 0x00010000u);
    put32(hdr + 12, GPT_HEADER_SIZE);
    put64(hdr + 24, GPT_HEADER_LBA);
    put64(hdr + 32, last);
    put64(hdr + 40, first_usable);
    put64(hdr + 48, last_usable);
    memcpy(hdr + 56, t->disk_guid, 16);
    put64(hdr + 72, 2);
    put32(hdr + 80, GPT_ENTRY_COUNT);
    put32(hdr + 84, GPT_ENTRY_SIZE);
    put32(hdr + 88, ents_crc);
    put32(hdr + 16, crc32_bytes(hdr, GPT_HEADER_SIZE));

    uint8_t backup[512];
    memset(backup, 0, sizeof(backup));
    memcpy(backup, "EFI PART", 8);
    put32(backup + 8, 0x00010000u);
    put32(backup + 12, GPT_HEADER_SIZE);
    put64(backup + 24, last);
    put64(backup + 32, GPT_HEADER_LBA);
    put64(backup + 40, first_usable);
    put64(backup + 48, last_usable);
    memcpy(backup + 56, t->disk_guid, 16);
    put64(backup + 72, backup_entries_lba);
    put32(backup + 80, GPT_ENTRY_COUNT);
    put32(backup + 84, GPT_ENTRY_SIZE);
    put32(backup + 88, ents_crc);
    put32(backup + 16, crc32_bytes(backup, GPT_HEADER_SIZE));

    uint8_t pmbr[512];
    memset(pmbr, 0, sizeof(pmbr));
    uint8_t* e = pmbr + MBR_PART_OFF;
    e[4] = 0xEE;
    e[5] = 0xFE; e[6] = 0xFF; e[7] = 0xFF;
    e[8] = 1; e[9] = 0; e[10] = 0; e[11] = 0;
    uint32_t count = disk->sectors - 1;
    put32(e + 12, count);
    pmbr[MBR_SIG_OFF] = 0x55;
    pmbr[MBR_SIG_OFF + 1] = 0xAA;

    if (write_sec(disk, 0, pmbr) != 0) goto io_error;
    for (uint32_t i = 0; i < GPT_ENTRY_SECTORS; i++) {
        if (write_sec(disk, 2 + i, ents + i * 512) != 0) goto io_error;
        if (write_sec(disk, backup_entries_lba + i, ents + i * 512) != 0) goto io_error;
    }
    if (write_sec(disk, GPT_HEADER_LBA, hdr) != 0) goto io_error;
    if (write_sec(disk, last, backup) != 0) goto io_error;

    kfree(ents);
    return VFS_OK;

io_error:
    kfree(ents);
    return VFS_ERR_IO;
}

int partition_mklabel(block_device_t* disk, part_table_type_t type) {
    if (!disk || !disk->present) return VFS_ERR_INVAL;
    if (type != PART_TABLE_MBR && type != PART_TABLE_GPT) return VFS_ERR_INVAL;

    part_table_t* t = kzalloc(sizeof(part_table_t));
    if (!t) return VFS_ERR_NOMEM;
    t->disk = disk;
    t->disk_sectors = disk->sectors;
    t->entries = kzalloc(sizeof(part_entry_t) * PART_MAX_ENTRIES);
    if (!t->entries) {
        kfree(t);
        return VFS_ERR_NOMEM;
    }

    if (type == PART_TABLE_MBR) {
        uint8_t sec[512];
        memset(sec, 0, sizeof(sec));
        sec[MBR_SIG_OFF] = 0x55;
        sec[MBR_SIG_OFF + 1] = 0xAA;
        int r = write_sec(disk, 0, sec) == 0 ? VFS_OK : VFS_ERR_IO;
        kfree(t->entries);
        kfree(t);
        return r;
    }

    t->type = PART_TABLE_GPT;
    guid_random(t->disk_guid, disk->sectors);
    int r = gpt_write_table(t);
    kfree(t->entries);
    kfree(t);
    return r;
}

static int mbr_write_table(part_table_t* t) {
    uint8_t sec[512];
    if (read_sec(t->disk, 0, sec) != 0) return VFS_ERR_IO;
    if (sec[MBR_SIG_OFF] != 0x55 || sec[MBR_SIG_OFF + 1] != 0xAA) {
        memset(sec, 0, sizeof(sec));
    }
    for (int i = 0; i < MBR_MAX_PRIMARY; i++) {
        uint8_t* e = sec + MBR_PART_OFF + i * MBR_PART_SIZE;
        if (e[4] != 0x05 && e[4] != 0x0F) {
            memset(e, 0, MBR_PART_SIZE);
        }
    }
    for (uint32_t i = 0; i < PART_MAX_ENTRIES; i++) {
        part_entry_t* p = &t->entries[i];
        if (!p->used || p->number < 1 || p->number > 4) continue;
        uint8_t* e = sec + MBR_PART_OFF + (p->number - 1) * MBR_PART_SIZE;
        e[0] = p->bootable ? 0x80 : 0x00;
        e[1] = 0xFE; e[2] = 0xFF; e[3] = 0xFF;
        e[4] = p->mbr_type;
        e[5] = 0xFE; e[6] = 0xFF; e[7] = 0xFF;
        put32(e + 8, (uint32_t)p->start_lba);
        put32(e + 12, (uint32_t)p->sectors);
    }
    sec[MBR_SIG_OFF] = 0x55;
    sec[MBR_SIG_OFF + 1] = 0xAA;
    return write_sec(t->disk, 0, sec) == 0 ? VFS_OK : VFS_ERR_IO;
}

static int write_table(part_table_t* t) {
    if (t->type == PART_TABLE_GPT) return gpt_write_table(t);
    if (t->type == PART_TABLE_MBR) return mbr_write_table(t);
    return VFS_ERR_INVAL;
}

static int overlaps(part_table_t* t, uint64_t start, uint64_t sectors,
                    int ignore_number) {
    uint64_t end = start + sectors;
    for (uint32_t i = 0; i < PART_MAX_ENTRIES; i++) {
        part_entry_t* p = &t->entries[i];
        if (!p->used || p->number == ignore_number) continue;
        uint64_t pend = p->start_lba + p->sectors;
        if (start < pend && end > p->start_lba) return 1;
    }
    return 0;
}

static int find_free_slot(part_table_t* t, int max) {
    for (int i = 1; i <= max; i++) {
        if (!t->entries[i - 1].used) return i;
    }
    return 0;
}

int partition_create_mb(block_device_t* disk, uint32_t start_mb,
                        uint32_t size_mb, const char* type, int auto_start) {
    if (!disk || !disk->present || size_mb == 0) return VFS_ERR_INVAL;
    uint8_t mbr_type = 0;
    const uint8_t* type_guid = 0;
    const char* display = 0;
    if (type_spec(type, &mbr_type, &type_guid, &display) != 0) return VFS_ERR_INVAL;

    part_table_t* t = 0;
    if (partition_scan(disk, &t) != 0 || !t) return VFS_ERR_IO;
    if (t->type == PART_TABLE_NONE) {
        partition_free(t);
        return VFS_ERR_INVAL;
    }

    uint64_t sectors = (uint64_t)size_mb * 2048;
    uint64_t first = (t->type == PART_TABLE_GPT) ? t->first_usable : 1;
    uint64_t last = (t->type == PART_TABLE_GPT) ? t->last_usable : disk->sectors - 1;
    uint64_t start;
    int number;

    if (t->type == PART_TABLE_GPT) {
        number = find_free_slot(t, GPT_ENTRY_COUNT);
        if (!number) { partition_free(t); return VFS_ERR_FULL; }
    } else {
        number = find_free_slot(t, 4);
        if (!number) { partition_free(t); return VFS_ERR_FULL; }
    }

    if (auto_start || start_mb == 0) {
        start = (first + 2047) & ~2047ULL;
        for (;;) {
            uint64_t end = start + sectors - 1;
            if (end > last) { partition_free(t); return VFS_ERR_FULL; }
            int moved = 0;
            for (uint32_t i = 0; i < PART_MAX_ENTRIES; i++) {
                part_entry_t* p = &t->entries[i];
                if (!p->used) continue;
                uint64_t pend = p->start_lba + p->sectors;
                if (start < pend && end >= p->start_lba) {
                    start = (pend + 2047) & ~2047ULL;
                    moved = 1;
                    break;
                }
            }
            if (!moved) break;
        }
    } else {
        start = (uint64_t)start_mb * 2048;
        if (start < first || start + sectors - 1 > last) {
            partition_free(t);
            return VFS_ERR_INVAL;
        }
    }

    if (t->type == PART_TABLE_MBR) {
        uint8_t mbr[512];
        if (read_sec(disk, 0, mbr) == 0) {
            for (int i = 0; i < MBR_MAX_PRIMARY; i++) {
                uint8_t* e = mbr + MBR_PART_OFF + i * MBR_PART_SIZE;
                if (e[4] != 0x05 && e[4] != 0x0F) continue;
                uint64_t ext_start = le32(e + 8);
                uint64_t ext_end = ext_start + le32(e + 12);
                if (start < ext_end && start + sectors > ext_start) {
                    partition_free(t);
                    return VFS_ERR_EXIST;
                }
            }
        }
    }

    if (overlaps(t, start, sectors, 0)) {
        partition_free(t);
        return VFS_ERR_EXIST;
    }

    part_entry_t* p = &t->entries[number - 1];
    p->used = 1;
    p->number = number;
    p->start_lba = start;
    p->sectors = sectors;
    p->bootable = 0;
    if (t->type == PART_TABLE_GPT) {
        memcpy(p->gpt_type, type_guid, 16);
    } else {
        p->mbr_type = mbr_type;
    }
    int k = 0;
    for (; display[k] && k < PART_TYPE_LEN - 1; k++) p->type_name[k] = display[k];
    p->type_name[k] = 0;
    k = 0;
    for (; display[k] && k < PART_NAME_LEN - 1; k++) p->name[k] = display[k];
    p->name[k] = 0;
    if (t->entry_count < (uint32_t)number) t->entry_count = (uint32_t)number;

    int r = write_table(t);
    partition_free(t);
    return r;
}

int partition_delete(block_device_t* disk, int number) {
    if (!disk || !disk->present || number < 1) return VFS_ERR_INVAL;
    part_table_t* t = 0;
    if (partition_scan(disk, &t) != 0 || !t) return VFS_ERR_IO;
    if (t->type == PART_TABLE_NONE) {
        partition_free(t);
        return VFS_ERR_INVAL;
    }
    if (number > PART_MAX_ENTRIES || !t->entries[number - 1].used) {
        partition_free(t);
        return VFS_ERR_NOENT;
    }
    if (t->type == PART_TABLE_MBR && number > 4) {
        partition_free(t);
        return VFS_ERR_INVAL;
    }
    t->entries[number - 1].used = 0;
    memset(&t->entries[number - 1], 0, sizeof(part_entry_t));
    int r = write_table(t);
    partition_free(t);
    return r;
}
