/* smp.h - SMP CPU 描述、IPI 与 AP 启动 */
#ifndef SODA_SMP_H
#define SODA_SMP_H

#include "types.h"

#define SMP_MAX_CPUS        8
#define SMP_AP_STACK_SIZE   (16 * 1024)
#define SMP_IPI_RESCHEDULE  0x50
#define SMP_IPI_TLB         0x51

struct thread;

typedef struct cpu {
    uint64_t self;
    uint32_t index;
    uint32_t apic_id;
    volatile uint32_t online;
    volatile uint32_t started;
    struct thread* current;
    struct thread* idle;
    uint64_t syscall_rsp;
    uint64_t active_cr3;
    uint64_t idle_ticks;
    uint64_t switches;
    uint64_t timer_irqs;
} cpu_t;

int  smp_init_bsp(void);
int  smp_start_aps(void);
int  smp_cpu_count(void);
int  smp_online_count(void);
int  smp_self_index(void);

cpu_t* smp_cpu(int index);
cpu_t* smp_this_cpu(void);
void   smp_set_this_cpu(cpu_t* cpu);

uint8_t smp_cpu_apic_id(int index);
int     smp_apic_id_to_cpu(uint8_t apic_id);

void smp_send_ipi(int cpu, uint8_t vector);
void smp_broadcast_ipi(uint8_t vector);
void smp_send_reschedule(int cpu);
int  smp_tlb_shootdown(void);
void smp_print_info(void);

void ap_main(uint32_t cpu_index) __attribute__((noreturn));

#endif
