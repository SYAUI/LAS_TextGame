/* panic.h - 内核崩溃与断言 */
#ifndef SODA_PANIC_H
#define SODA_PANIC_H

#include "types.h"
#include "idt.h"

void panic(const char* fmt, ...) __attribute__((noreturn));
void panic_exception(regs_t* r) __attribute__((noreturn));

#define ASSERT(cond) \
    do { \
        if (!(cond)) \
            panic("assertion failed: %s (%s:%d)", #cond, __FILE__, __LINE__); \
    } while (0)

#endif
