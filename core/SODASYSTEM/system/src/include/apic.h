/* apic.h - 本地 APIC、IOAPIC 与 APIC 定时器 */
#ifndef SODA_APIC_H
#define SODA_APIC_H

#include "types.h"

#define APIC_TIMER_VECTOR     0x40
#define APIC_SPURIOUS_VECTOR  0xFF

int  apic_init(void);
int  apic_ready(void);
int  apic_timer_start(uint32_t hz);
int  apic_init_ap(uint32_t cpu_index);
int  apic_timer_start_ap(uint32_t hz);
void apic_send_ipi(uint8_t apic_id, uint8_t vector);
void apic_send_init(uint8_t apic_id);
void apic_send_sipi(uint8_t apic_id, uint8_t vector);
void apic_send_eoi(void);
void ioapic_route_irq(uint8_t irq, int enable);
void apic_print_info(void);

uint8_t  apic_id(void);
uint64_t apic_timer_bus_hz(void);
uint32_t apic_timer_irqs(void);

#endif
