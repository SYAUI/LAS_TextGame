/* sef.h - SODA Executable Format */
#ifndef SODA_SEF_H
#define SODA_SEF_H

#include "types.h"

#define SEF_MAGIC          "SODAEXEC"
#define SEF_MAGIC_SIZE     8
#define SEF_VERSION        1
#define SEF_HEADER_SIZE    64
#define SEF_FLAG_FLAT      0

typedef struct {
    char     magic[SEF_MAGIC_SIZE];
    uint32_t version;
    uint32_t flags;
    uint32_t header_size;
    uint32_t image_offset;
    uint64_t load_addr;
    uint64_t entry;
    uint64_t image_size;
    uint64_t mem_size;
    uint64_t reserved;
} __attribute__((packed)) sef_header_t;

struct process;
int sef_probe(const uint8_t* data, size_t size);
int sef_load_image(struct process* p, const uint8_t* data, size_t size);

#endif
