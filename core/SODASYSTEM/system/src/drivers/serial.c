/* serial.c - COM1 串口驱动，含接收中断与输入缓冲 */
#include "serial.h"
#include "lib.h"
#include "idt.h"
#include "io.h"

#define COM1_PORT     0x3F8
#define SERIAL_BUF    256

static int serial_initialized;
static volatile uint8_t  rx_buffer[SERIAL_BUF];
static volatile uint32_t rx_head;
static volatile uint32_t rx_tail;
static volatile uint32_t rx_total;

static void serial_wait_tx(void) {
    for (uint32_t i = 0; i < 100000; i++) {
        if (inb(COM1_PORT + 5) & 0x20) return;
    }
}

static void serial_push(uint8_t c) {
    uint32_t next = (rx_head + 1) % SERIAL_BUF;
    if (next == rx_tail) return;
    rx_buffer[rx_head] = c;
    rx_head = next;
    rx_total++;
}

static void serial_irq(regs_t* r) {
    (void)r;

    for (uint32_t guard = 0; guard < 32; guard++) {
        uint8_t iir = inb(COM1_PORT + 2);
        if (iir & 0x01) break;

        while (inb(COM1_PORT + 5) & 0x01) {
            char c = (char)inb(COM1_PORT);
            if (c == '\r') c = '\n';
            if ((uint8_t)c == 0x7F) c = '\b';
            serial_push((uint8_t)c);
        }
    }

    (void)inb(COM1_PORT + 5);
}

void serial_init(void) {
    outb(COM1_PORT + 1, 0x00);
    outb(COM1_PORT + 3, 0x80);
    outb(COM1_PORT + 0, 0x01);
    outb(COM1_PORT + 1, 0x00);
    outb(COM1_PORT + 3, 0x03);
    outb(COM1_PORT + 2, 0xC7);
    outb(COM1_PORT + 4, 0x0B);
    outb(COM1_PORT + 1, 0x00);

    rx_head = rx_tail = rx_total = 0;

    if (inb(COM1_PORT + 5) == 0xFF) {
        serial_initialized = 0;
        return;
    }
    serial_initialized = 1;
}

int serial_ready(void) {
    return serial_initialized;
}

void serial_putc(char c) {
    if (!serial_initialized) return;
    if (c == '\n') {
        serial_wait_tx();
        outb(COM1_PORT, '\r');
    }
    serial_wait_tx();
    outb(COM1_PORT, (uint8_t)c);
}

void serial_write(const char* s) {
    while (*s) serial_putc(*s++);
}

void serial_enable_rx(void) {
    if (!serial_initialized) return;

    while (inb(COM1_PORT + 5) & 0x01) (void)inb(COM1_PORT);

    irq_install_handler(4, serial_irq);
    outb(COM1_PORT + 1, 0x01);
    irq_unmask(4);
}

int serial_getchar(void) {
    if (rx_head == rx_tail && (inb(COM1_PORT + 5) & 0x01))
        serial_push((uint8_t)inb(COM1_PORT));
    if (rx_head == rx_tail) return -1;
    uint8_t c = rx_buffer[rx_tail];
    rx_tail = (rx_tail + 1) % SERIAL_BUF;
    return (int)c;
}

int serial_has_input(void) {
    return rx_head != rx_tail;
}

uint32_t serial_rx_count(void) {
    return rx_total;
}

void serial_print_info(void) {
    if (!serial_initialized) {
        kprintf("Serial: COM1 not detected\n");
        return;
    }

    uint8_t lsr = inb(COM1_PORT + 5);
    uint8_t mcr = inb(COM1_PORT + 4);
    kprintf("Serial: COM1 115200 8N1 base=0x%x lsr=0x%x mcr=0x%x\n",
            (unsigned int)COM1_PORT,
            (unsigned int)lsr,
            (unsigned int)mcr);
    kprintf("Serial: rx=%u buffered=%d\n",
            (unsigned int)rx_total,
            serial_has_input() ? 1 : 0);
}
