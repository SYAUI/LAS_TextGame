/* idt.h - 中断描述符表 / PIC / 中断分发 */
#ifndef SODA_IDT_H
#define SODA_IDT_H

#include "types.h"

/* ISR 桩保存的 64 位寄存器快照 */
typedef struct {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rdi, rsi, rbp, rdx, rcx, rbx, rax;
    uint64_t int_no, err_code;
    uint64_t rip, cs, rflags;
    uint64_t rsp, ss;
} regs_t;

/* 每个 IRQ 注册的处理函数 */
typedef void (*irq_handler_t)(regs_t* r);

/* 任意中断向量处理函数，返回下一帧指针以支持调度 */
typedef regs_t* (*isr_vector_handler_t)(regs_t* r);

void idt_init(void);
void idt_load(void);
void pic_remap(void);
void pic_send_eoi(uint8_t irq);
void irq_install_handler(uint8_t irq, irq_handler_t handler);
void irq_unmask(uint8_t irq);
void irq_mask(uint8_t irq);
void isr_install_vector(uint8_t vector, isr_vector_handler_t handler);

#endif
