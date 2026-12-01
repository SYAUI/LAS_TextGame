/* kernel.c - 内核主体、控制台路由与初始化顺序 */
#include "types.h"
#include "kernel.h"
#include "soda_pv.h"
#include "lib.h"
#include "idt.h"
#include "keyboard.h"
#include "pit.h"
#include "io.h"
#include "shell.h"
#include "ata.h"
#include "vfs.h"
#include "bootinfo.h"
#include "serial.h"
#include "panic.h"
#include "pmm.h"
#include "vm.h"
#include "heap.h"
#include "gdt.h"
#include "sched.h"
#include "process.h"
#include "syscall.h"
#include "desktop_kernel.h"
#include "atomic.h"
#include "clock.h"
#include "acpi.h"
#include "apic.h"
#include "hpet.h"
#include "pci.h"
#include "rtc.h"
#include "fb.h"
#include "mouse.h"
#include "net.h"
#include "smp.h"

#define VGA_BUFFER ((volatile uint16_t*)0xB8000)
#define VGA_WIDTH  80
#define VGA_HEIGHT 25
#define TAB_SIZE   4

static size_t terminal_row;
static size_t terminal_column;
static uint8_t terminal_color;
static volatile uint16_t* terminal_buffer;

static void terminal_update_cursor(void) {
    uint16_t pos = (uint16_t)(terminal_row * VGA_WIDTH + terminal_column);
    outb(0x3D4, 0x0F);
    outb(0x3D5, (uint8_t)(pos & 0xFF));
    outb(0x3D4, 0x0E);
    outb(0x3D5, (uint8_t)((pos >> 8) & 0xFF));
}

static void terminal_scroll(void) {
    for (size_t y = 1; y < VGA_HEIGHT; y++)
        for (size_t x = 0; x < VGA_WIDTH; x++)
            terminal_buffer[(y - 1) * VGA_WIDTH + x] =
                terminal_buffer[y * VGA_WIDTH + x];
    for (size_t x = 0; x < VGA_WIDTH; x++)
        terminal_buffer[(VGA_HEIGHT - 1) * VGA_WIDTH + x] =
            (uint16_t)terminal_color << 8 | ' ';
}

static void terminal_newline(void) {
    terminal_column = 0;
    if (++terminal_row >= VGA_HEIGHT) {
        terminal_scroll();
        terminal_row = VGA_HEIGHT - 1;
    }
}

void terminal_initialize(void) {
    if (fb_active()) {
        fb_clear();
        return;
    }
    terminal_row = 0;
    terminal_column = 0;
    terminal_color = 0x0F;
    terminal_buffer = VGA_BUFFER;
    for (size_t y = 0; y < VGA_HEIGHT; y++)
        for (size_t x = 0; x < VGA_WIDTH; x++)
            terminal_buffer[y * VGA_WIDTH + x] =
                (uint16_t)terminal_color << 8 | ' ';
    terminal_update_cursor();
}

void terminal_putchar(char c) {
    serial_putc(c);

    if (fb_active()) {
        fb_putchar(c);
        return;
    }

    switch (c) {
        case '\n':
            terminal_newline();
            terminal_update_cursor();
            return;
        case '\r':
            terminal_column = 0;
            terminal_update_cursor();
            return;
        case '\t': {
            size_t next = (terminal_column + TAB_SIZE) & ~(size_t)(TAB_SIZE - 1);
            while (terminal_column < next) terminal_putchar(' ');
            return;
        }
        case '\b':
            if (terminal_column > 0) {
                terminal_column--;
                terminal_buffer[terminal_row * VGA_WIDTH + terminal_column] =
                    (uint16_t)terminal_color << 8 | ' ';
                terminal_update_cursor();
            }
            return;
    }
    terminal_buffer[terminal_row * VGA_WIDTH + terminal_column] =
        (uint16_t)terminal_color << 8 | (uint8_t)c;
    if (++terminal_column >= VGA_WIDTH) terminal_newline();
    terminal_update_cursor();
}

void print(const char* str) {
    for (size_t i = 0; str[i] != '\0'; i++) terminal_putchar(str[i]);
}

/* VGA 辅助接口 */

void terminal_clear(void) {
    if (fb_active()) {
        fb_clear();
        return;
    }
    for (size_t y = 0; y < VGA_HEIGHT; y++)
        for (size_t x = 0; x < VGA_WIDTH; x++)
            terminal_buffer[y * VGA_WIDTH + x] =
                (uint16_t)terminal_color << 8 | ' ';
    terminal_row = 0;
    terminal_column = 0;
    terminal_update_cursor();
}

void terminal_clear_row(size_t row) {
    if (fb_active()) {
        fb_clear_row(row);
        return;
    }
    if (row >= VGA_HEIGHT) return;
    for (size_t x = 0; x < VGA_WIDTH; x++)
        terminal_buffer[row * VGA_WIDTH + x] =
            (uint16_t)terminal_color << 8 | ' ';
}

void terminal_write_at(size_t row, size_t col, const char* s) {
    if (fb_active()) {
        fb_write_at(row, col, s);
        return;
    }
    if (row >= VGA_HEIGHT) return;
    size_t x = col;
    while (*s && x < VGA_WIDTH) {
        terminal_buffer[row * VGA_WIDTH + x] =
            (uint16_t)terminal_color << 8 | (uint8_t)*s;
        s++;
        x++;
    }
}

void terminal_set_cursor(size_t row, size_t col) {
    if (fb_active()) {
        fb_set_cursor(row, col);
        return;
    }
    if (row >= VGA_HEIGHT || col >= VGA_WIDTH) return;
    uint16_t pos = (uint16_t)(row * VGA_WIDTH + col);
    outb(0x3D4, 0x0F);
    outb(0x3D5, (uint8_t)(pos & 0xFF));
    outb(0x3D4, 0x0E);
    outb(0x3D5, (uint8_t)((pos >> 8) & 0xFF));
}

size_t terminal_get_row(void) {
    return fb_active() ? fb_get_row() : terminal_row;
}

size_t terminal_get_col(void) {
    return fb_active() ? fb_get_col() : terminal_column;
}

/* shell 线程入口 */
static void shell_thread(void* arg) {
    (void)arg;
    shell_run();
    thread_exit(0);
}

/* 内核入口 */
void kmain(uint32_t boot_info_addr) {
    serial_init();
    terminal_initialize();

    bootinfo_init(boot_info_addr);
    pmm_init();
    vm_init();

    if (fb_init() != 0) terminal_initialize();

    kprintf("SODA v0.20.0 - x86-64 long mode\n");
    kprintf("Boot: E820 + VFS + platform + net + smp + disk + desktop\n");
#if SODA_DEBUG
    if (soda_pv_probe())
        kprintf("PV: SODA-VM detected\n");
#endif

    idt_init();
    pic_remap();
    gdt_init();
    syscall_init();
    clock_init(PIT_DEFAULT_HZ);

    int acpi_result = acpi_init();
    if (acpi_result != 0) {
        kprintf("ACPI: unavailable, using defaults\n");
    }

    if (hpet_init() != 0) {
        kprintf("HPET: unavailable\n");
    }

    if (pci_init() != 0) {
        kprintf("PCI: enumeration failed\n");
    }

    int apic_ok = (apic_init() == 0);
    if (apic_ok) {
        if (acpi_ready()) acpi_enable();
        if (apic_timer_start(PIT_DEFAULT_HZ) != 0) {
            kprintf("Timer: APIC timer unavailable, using PIT\n");
            pit_init(PIT_DEFAULT_HZ);
        }
    } else {
        kprintf("Timer: APIC unavailable, using PIC and PIT\n");
        pit_init(PIT_DEFAULT_HZ);
    }

    smp_init_bsp();

    rtc_init();
    keyboard_init();
    mouse_init();
    serial_enable_rx();

    __asm__ __volatile__("sti");

    heap_init();
    process_init();
    desktop_init();

    int ata_r = ata_init();
    if (ata_r == ATA_OK) {
        if (vfs_mount_root() != VFS_OK) {
            kprintf("Storage: VFS not mounted\n");
        } else if (vfs_current_partition() == 0) {
            kprintf("Storage: raw %s\n", vfs_fs_name());
        } else {
            kprintf("Storage: %s p%d %s\n",
                    vfs_current_table(), vfs_current_partition(),
                    vfs_fs_name());
        }
    } else if (ata_r == ATA_ERR_NO_DISK) {
        kprintf("Storage: no disk\n");
    } else {
        kprintf("Storage: ATA error %d\n", ata_r);
    }
    if (vfs_mounted())
        kprintf("Mounts: %d\n", vfs_mount_count());

    net_init();

    irq_disable();
    sched_init();

    thread_t* shell = thread_create("shell", shell_thread, 0,
                                    SCHED_DEFAULT_PRIORITY);
    if (!shell) panic("failed to create shell thread");
    thread_set_affinity(shell, 0);

    smp_start_aps();
    kprintf("SMP: %d/%d CPUs online\n",
            smp_online_count(), smp_cpu_count());

    sched_start();
}
