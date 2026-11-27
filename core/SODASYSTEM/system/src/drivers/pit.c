/* pit.c - 8254 定时器与节拍回退路径 */
#include "pit.h"
#include "clock.h"
#include "idt.h"
#include "io.h"
#include "kernel.h"

static void pit_irq(regs_t* r) {
    (void)r;
    clock_tick();
}

void pit_init(uint32_t hz) {
    if (hz == 0) hz = PIT_DEFAULT_HZ;

    uint32_t divisor = PIT_BASE_FREQ / hz;
    if (divisor == 0)     divisor = 1;
    if (divisor > 0xFFFF) divisor = 0xFFFF;

    /* 命令字 0x36 = 通道0 | 先低后高 | 模式3(方波) | 二进制 */
    outb(0x43, 0x36);
    outb(0x40, (uint8_t)(divisor & 0xFF));
    outb(0x40, (uint8_t)((divisor >> 8) & 0xFF));

    clock_set_source("PIT");
    irq_install_handler(0, pit_irq);
    irq_unmask(0);
}

/* 使用通道 2 单次模式做不依赖中断的短延时，最长一次约 40 ms */
void pit_timer2_delay_us(uint32_t us) {
    while (us > 0) {
        uint32_t chunk = (us > 40000) ? 40000 : us;
        uint32_t count = (chunk * PIT_BASE_FREQ + 999999u) / 1000000u;
        if (count == 0) count = 1;
        if (count > 0xFFFF) count = 0xFFFF;

        outb(0x61, (uint8_t)(inb(0x61) & ~3u));
        outb(0x43, 0xB0);
        outb(0x42, (uint8_t)(count & 0xFF));
        outb(0x42, (uint8_t)((count >> 8) & 0xFF));
        outb(0x61, (uint8_t)((inb(0x61) & ~3u) | 1u));

        for (uint32_t spin = 0; spin < 100000000u; spin++) {
            if (inb(0x61) & 0x20) break;
        }

        us -= chunk;
    }
}
