/* panic.c - 内核崩溃、异常诊断与断言 */
#include "panic.h"
#include "kernel.h"
#include "lib.h"

static const char* exception_names[32] = {
    "Divide Error",
    "Debug",
    "NMI",
    "Breakpoint",
    "Overflow",
    "BOUND Range",
    "Invalid Opcode",
    "Device Not Available",
    "Double Fault",
    "Coprocessor Segment Overrun",
    "Invalid TSS",
    "Segment Not Present",
    "Stack-Segment Fault",
    "General Protection",
    "Page Fault",
    "Reserved",
    "x87 Floating Point",
    "Alignment Check",
    "Machine Check",
    "SIMD Floating Point",
    "Virtualization",
    "Control Protection",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved"
};

static void panic_halt(void) __attribute__((noreturn));

static void panic_halt(void) {
    __asm__ __volatile__("cli");
    for (;;) __asm__ __volatile__("hlt");
}

void panic(const char* fmt, ...) {
    __asm__ __volatile__("cli");

    kprintf("\n*** KERNEL PANIC ***\n");
    va_list ap;
    va_start(ap, fmt);
    vkprintf(fmt, ap);
    va_end(ap);
    kprintf("\nSystem halted. Reset the machine.\n");

    panic_halt();
}

void panic_exception(regs_t* r) {
    __asm__ __volatile__("cli");

    const char* name = "Unknown";
    if (r->int_no < 32) name = exception_names[r->int_no];

    kprintf("\n*** CPU EXCEPTION %llu: %s ***\n",
            (unsigned long long)r->int_no, name);
    kprintf("  err=0x%llx rip=0x%llx cs=0x%llx rflags=0x%llx\n",
            (unsigned long long)r->err_code,
            (unsigned long long)r->rip,
            (unsigned long long)r->cs,
            (unsigned long long)r->rflags);

    if (r->int_no == 14) {
        uint64_t cr2 = 0;
        __asm__ __volatile__("mov %%cr2, %0" : "=r"(cr2));
        kprintf("  cr2=0x%llx  P=%u W=%u U=%u RSVD=%u ID=%u\n",
                (unsigned long long)cr2,
                (unsigned int)(r->err_code & 1),
                (unsigned int)((r->err_code >> 1) & 1),
                (unsigned int)((r->err_code >> 2) & 1),
                (unsigned int)((r->err_code >> 3) & 1),
                (unsigned int)((r->err_code >> 4) & 1));
    }

    kprintf("  rax=0x%016llx rbx=0x%016llx rcx=0x%016llx\n",
            (unsigned long long)r->rax, (unsigned long long)r->rbx,
            (unsigned long long)r->rcx);
    kprintf("  rdx=0x%016llx rsi=0x%016llx rdi=0x%016llx\n",
            (unsigned long long)r->rdx, (unsigned long long)r->rsi,
            (unsigned long long)r->rdi);
    kprintf("  rbp=0x%016llx r8 =0x%016llx r9 =0x%016llx\n",
            (unsigned long long)r->rbp, (unsigned long long)r->r8,
            (unsigned long long)r->r9);
    kprintf("  r10=0x%016llx r11=0x%016llx r12=0x%016llx\n",
            (unsigned long long)r->r10, (unsigned long long)r->r11,
            (unsigned long long)r->r12);
    kprintf("  r13=0x%016llx r14=0x%016llx r15=0x%016llx\n",
            (unsigned long long)r->r13, (unsigned long long)r->r14,
            (unsigned long long)r->r15);
    kprintf("System halted. Reset the machine.\n");

    panic_halt();
}
