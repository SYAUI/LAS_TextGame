/* mouse.c - PS/2 鼠标初始化、IRQ12 数据包解析与光标输出 */
#include "mouse.h"
#include "atomic.h"
#include "fb.h"
#include "idt.h"
#include "io.h"
#include "kernel.h"
#include "lib.h"

#define PS2_DATA    0x60
#define PS2_STATUS  0x64
#define PS2_CMD     0x64

#define STATUS_OUTPUT_FULL  0x01
#define STATUS_INPUT_FULL   0x02
#define STATUS_AUX_DATA     0x20

static int      mouse_available;
static int      mouse_x = 320;
static int      mouse_y = 240;
static int      mouse_buttons;
static uint32_t mouse_packet_count;
static int      mouse_desktop_mode;
static uint32_t mouse_overflow_count;
static uint8_t  mouse_packet[3];
static uint32_t mouse_index;

static int ps2_wait_input_clear(void) {
    for (uint32_t i = 0; i < 100000; i++) {
        if (!(inb(PS2_STATUS) & STATUS_INPUT_FULL)) return 0;
    }
    return -1;
}

static int ps2_wait_output_full(void) {
    for (uint32_t i = 0; i < 100000; i++) {
        if (inb(PS2_STATUS) & STATUS_OUTPUT_FULL) return 0;
    }
    return -1;
}

static int ps2_write(uint8_t value) {
    if (ps2_wait_input_clear() != 0) return -1;
    outb(PS2_DATA, value);
    return 0;
}

static int ps2_command(uint8_t command) {
    if (ps2_wait_input_clear() != 0) return -1;
    outb(PS2_CMD, command);
    return 0;
}

static int ps2_read_ack(void) {
    for (uint32_t i = 0; i < 100000; i++) {
        if (!(inb(PS2_STATUS) & STATUS_OUTPUT_FULL)) continue;
        uint8_t status = inb(PS2_STATUS);
        if (!(status & STATUS_AUX_DATA)) continue;
        uint8_t data = inb(PS2_DATA);
        if (data == 0xFA) return 0;
        if (data == 0xFE) return -2;
    }
    return -1;
}

static int aux_write(uint8_t value) {
    if (ps2_command(0xD4) != 0) return -1;
    if (ps2_write(value) != 0) return -1;
    return ps2_read_ack();
}

static void ps2_flush_output(void) {
    for (uint32_t i = 0; i < 64; i++) {
        if (!(inb(PS2_STATUS) & STATUS_OUTPUT_FULL)) break;
        inb(PS2_DATA);
    }
}

static void mouse_apply_motion(int dx, int dy) {
    int max_x = fb_active() ? (int)fb_width_px() - 1 : 639;
    int max_y = fb_active() ? (int)fb_height_px() - 1 : 479;

    mouse_x += dx;
    mouse_y += dy;
    if (mouse_x < 0) mouse_x = 0;
    if (mouse_y < 0) mouse_y = 0;
    if (mouse_x > max_x) mouse_x = max_x;
    if (mouse_y > max_y) mouse_y = max_y;

    if (fb_active() && !mouse_desktop_mode) fb_mouse_move(mouse_x, mouse_y);
}

static void mouse_irq(regs_t* r) {
    (void)r;

    uint8_t status = inb(PS2_STATUS);
    if (!(status & STATUS_OUTPUT_FULL)) return;
    if (!(status & STATUS_AUX_DATA)) return;

    uint8_t data = inb(PS2_DATA);

    if (mouse_index == 0 && !(data & 0x08)) return;

    mouse_packet[mouse_index++] = data;
    if (mouse_index < 3) return;
    mouse_index = 0;

    uint8_t flags = mouse_packet[0];

    if ((flags & 0xC0) != 0) {
        mouse_overflow_count++;
        return;
    }

    int dx = (int)(int8_t)mouse_packet[1];
    int dy = -(int)(int8_t)mouse_packet[2];

    mouse_buttons = flags & 0x07;
    mouse_packet_count++;

    mouse_apply_motion(dx, dy);
}

int mouse_init(void) {
    mouse_available = 0;
    mouse_desktop_mode = 0;
    mouse_index = 0;
    mouse_packet_count = 0;
    mouse_overflow_count = 0;
    mouse_buttons = 0;

    uint64_t flags = irq_save();

    ps2_command(0xA7);
    ps2_command(0xAD);
    ps2_flush_output();

    if (ps2_command(0x20) != 0) {
        irq_restore(flags);
        return -1;
    }
    if (ps2_wait_output_full() != 0) {
        irq_restore(flags);
        return -1;
    }

    uint8_t config = inb(PS2_DATA);
    config &= (uint8_t)~(1u << 5);
    config |= (uint8_t)(1u << 1);
    config |= (uint8_t)(1u << 6);

    if (ps2_command(0x60) != 0) {
        irq_restore(flags);
        return -1;
    }
    if (ps2_write(config) != 0) {
        irq_restore(flags);
        return -1;
    }

    ps2_command(0xA8);
    ps2_command(0xAE);

    ps2_flush_output();

    if (aux_write(0xF6) != 0) {
        irq_restore(flags);
        return -1;
    }
    if (aux_write(0xF4) != 0) {
        irq_restore(flags);
        return -1;
    }

    mouse_x = fb_active() ? (int)fb_width_px() / 2 : 320;
    mouse_y = fb_active() ? (int)fb_height_px() / 2 : 240;

    irq_install_handler(12, mouse_irq);
    irq_unmask(12);

    mouse_available = 1;
    irq_restore(flags);

    if (fb_active()) fb_mouse_move(mouse_x, mouse_y);
    return 0;
}

int mouse_ready(void) {
    return mouse_available;
}

void mouse_set_desktop_mode(int on) {
    mouse_desktop_mode = on ? 1 : 0;
    if (!fb_active()) return;
    if (mouse_desktop_mode) {
        fb_mouse_hide();
    } else {
        fb_mouse_move(mouse_x, mouse_y);
    }
}

void mouse_get_state(int* x, int* y, int* buttons) {
    uint64_t flags = irq_save();
    if (x) *x = mouse_x;
    if (y) *y = mouse_y;
    if (buttons) *buttons = mouse_buttons;
    irq_restore(flags);
}

uint32_t mouse_packets(void) {
    return mouse_packet_count;
}

void mouse_print_status(void) {
    if (!mouse_available) {
        kprintf("Mouse: not available\n");
        return;
    }

    int x, y, buttons;
    mouse_get_state(&x, &y, &buttons);

    kprintf("Mouse: x=%d y=%d buttons=0x%x packets=%u overflow=%u\n",
            x, y, (unsigned int)buttons,
            (unsigned int)mouse_packet_count,
            (unsigned int)mouse_overflow_count);
    kprintf("Mouse: aux IRQ12, %s\n",
            fb_active() ? "cursor on framebuffer" : "no framebuffer cursor");
}
