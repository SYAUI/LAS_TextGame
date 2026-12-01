/* soda_pv.c - 通过 CPUID 识别 SODA-VM 半虚拟化环境 */
#include "soda_pv.h"
#include "soda-pv.h"
#include "serial.h"
#include "kernel.h"
#include "bootinfo.h"
#include "pmm.h"
#include "vm.h"
#include "heap.h"
#include "vfs.h"
#include "ata.h"
#include "rtc.h"
#include "lib.h"
#include "shell.h"

#if SODA_DEBUG

static int pv_active;

int soda_pv_probe(void) {
    unsigned int eax, ebx, ecx, edx;
    eax = SODA_PV_CPUID_LEAF;
    ecx = 0;
    __asm__ __volatile__("cpuid"
                         : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                         :
                         : "memory");
    pv_active = (ebx == SODA_PV_SIGNATURE_EBX &&
                 ecx == SODA_PV_SIGNATURE_ECX &&
                 edx == SODA_PV_SIGNATURE_EDX) ? 1 : 0;
    return pv_active;
}

int soda_pv_active(void) {
    return pv_active;
}

/* SODA-VM 直接入口：跳过 BIOS、图形、网络、SMP 和调度器，
   只初始化串口控制台、物理/虚拟内存、堆和 VFS，然后进入 shell。 */
void soda_pv_entry(unsigned int boot_info_addr) {
    (void)boot_info_addr;
    soda_pv_probe();
    serial_init();
    terminal_initialize();
    bootinfo_init(0x9000);
    kprintf("SODA v0.20.0 - SODA-VM paravirt\n");
    pmm_init();
    vm_init();
    heap_init();

    if (ata_init() != ATA_OK)
        kprintf("PV: ATA failed\n");
    rtc_init();
    if (vfs_mount_root() != VFS_OK)
        kprintf("PV: VFS not mounted\n");

    kprintf("Shell ready. Type help.\n");
    shell_run();
    for (;;) __asm__ __volatile__("hlt");
}

#endif
