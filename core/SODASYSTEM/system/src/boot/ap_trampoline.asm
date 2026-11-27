; ap_trampoline.asm - 应用处理器实模式到长模式引导代码
; 由 BSP 复制到 0x6000，SIPI 向量 0x06
BITS 16
ORG 0x6000

AP_PARAM_ADDR equ 0x6F00

ap_trampoline_start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x6E00

    in al, 0x92
    or al, 2
    and al, 0xFE
    out 0x92, al

    lgdt [gdtr]

    mov eax, cr0
    and eax, ~(1 << 2)
    or eax, (1 << 1) | (1 << 5)
    mov cr0, eax

    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp 0x08:ap_pm32

BITS 32
ap_pm32:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    mov eax, [AP_PARAM_ADDR + 0]
    mov cr3, eax

    mov eax, cr4
    or eax, (1 << 5) | (1 << 9) | (1 << 10)
    mov cr4, eax

    mov ecx, 0xC0000080
    rdmsr
    or eax, (1 << 8)
    wrmsr

    mov eax, cr0
    or eax, 0x80000001
    mov cr0, eax
    jmp 0x18:ap_lm64

BITS 64
ap_lm64:
    mov ax, 0x20
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    mov rsp, [AP_PARAM_ADDR + 8]
    mov rdi, [AP_PARAM_ADDR + 16]
    mov rax, [AP_PARAM_ADDR + 24]
    jmp rax

BITS 16
align 8
gdt_start:
    dq 0
    dq 0x00CF9A000000FFFF
    dq 0x00CF92000000FFFF
    dq 0x00AF9A000000FFFF
    dq 0x00CF92000000FFFF
gdt_end:

gdtr:
    dw gdt_end - gdt_start - 1
    dd gdt_start

ap_trampoline_end:
