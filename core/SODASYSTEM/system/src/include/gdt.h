/* gdt.h - 内核 GDT 段选择子与 TSS */
#ifndef SODA_GDT_H
#define SODA_GDT_H

#include "types.h"

#define GDT_KERNEL32_CS 0x08
#define GDT_KERNEL32_DS 0x10
#define GDT_KERNEL64_CS 0x18
#define GDT_KERNEL64_DS 0x20
#define GDT_USER_DS     0x28
#define GDT_USER_CS     0x30
#define GDT_TSS         0x38
#define GDT_MAX_CPUS    8
#define GDT_TSS_SELECTOR(cpu) ((uint16_t)(GDT_TSS + (cpu) * 16))

#define GDT_USER_DS_RPL3 (GDT_USER_DS | 3)
#define GDT_USER_CS_RPL3 (GDT_USER_CS | 3)

void gdt_init(void);
void gdt_init_ap(uint32_t cpu);
void tss_set_rsp0(uint64_t rsp0);
uint64_t tss_get_rsp0(void);
void tss_set_rsp0_cpu(uint32_t cpu, uint64_t rsp0);
uint64_t tss_get_rsp0_cpu(uint32_t cpu);

#endif
