/* acpi.h - ACPI 表解析、电源控制与中断控制器信息 */
#ifndef SODA_ACPI_H
#define SODA_ACPI_H

#include "types.h"

#define ACPI_MAX_ISO        16
#define ACPI_MAX_CPUS       8

typedef struct {
    uint8_t  present;
    uint8_t  source;        /* ISA 中断号 */
    uint32_t gsi;           /* 全局系统中断号 */
    uint16_t flags;         /* 位 0: 触发方式, 位 1: 极性 */
} acpi_iso_t;

int  acpi_init(void);
int  acpi_ready(void);

uint64_t acpi_hpet_base(void);
uint32_t acpi_hpet_period_fs(void);

uint64_t acpi_lapic_base(void);
uint64_t acpi_ioapic_base(void);
uint8_t  acpi_ioapic_id(void);
uint32_t acpi_ioapic_gsi_base(void);
uint32_t acpi_cpu_count(void);
uint8_t  acpi_cpu_apic_id(uint32_t index);

int  acpi_irq_to_gsi(uint8_t irq, uint32_t* gsi, uint16_t* flags);
uint32_t acpi_s5_slp_typ(void);

int  acpi_enable(void);
void acpi_poweroff(void) __attribute__((noreturn));
void acpi_reboot(void) __attribute__((noreturn));

uint32_t acpi_pm_timer(void);
uint64_t acpi_pm_timer_us(void);
const char* acpi_fadt_signature(void);
uint32_t acpi_table_count(void);
const char* acpi_table_signature(uint32_t index);

void acpi_print_info(void);

#endif
