/* power.c - 电源关闭入口 */
#include "power.h"
#include "lib.h"
#include "acpi.h"
#include "io.h"
#include "kernel.h"

void poweroff(void) {
    __asm__ __volatile__("cli");

    kprintf("Power off requested.\n");

    if (acpi_ready()) {
        acpi_poweroff();
    }

    outw(0x0604, 0x3400);
    outw(0x0604, 0x2000);
    outw(0xB004, 0x3400);
    outw(0xB004, 0x2000);
    outw(0x4004, 0x3400);

    for (;;) {
        __asm__ __volatile__("cli; hlt");
    }
}
