/* linker.ld - SODA x86-64 内核链接脚本 */
OUTPUT_FORMAT(elf64-x86-64)
ENTRY(_start)

SECTIONS
{
    . = 0x10000;
    __kernel_start = .;

    .text : ALIGN(16) {
        *(.text.entry)
        *(.text*)
    }

    .rodata : ALIGN(16) {
        *(.rodata*)
    }

    .data : ALIGN(16) {
        *(.data*)
    }

    /* BSS 与内核栈放在 2MB 以上的普通 RAM，避开 0xA0000-0xFFFFF 的 VGA/ROM 空洞。
       该区段不进入 kernel.bin，由入口代码清零。 */
    . = 0x200000;

    .bss (NOLOAD) : ALIGN(4096) {
        __bss_start = .;
        *(COMMON)
        *(.bss*)
        . = ALIGN(4096);
        __bss_end = .;
    }

    .stack (NOLOAD) : ALIGN(16) {
        __stack_bottom = .;
        . += 0x10000;
        __stack_top = .;
    }

    . = ALIGN(16);
    __kernel_end = .;

    /DISCARD/ : {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
    }
}
