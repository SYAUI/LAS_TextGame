; entry.asm - x86-64 内核入口
; 从 32 位保护模式建立页表，进入长模式，调用 kmain
BITS 32
SECTION .text.entry
GLOBAL _start
EXTERN kmain
EXTERN __bss_start
EXTERN __bss_end
EXTERN __stack_top

_start:
    cli
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, __stack_top

    mov ebp, ebx

    mov edi, __bss_start
    mov ecx, __bss_end
    sub ecx, edi
    xor eax, eax
    cld
    rep stosb
    mov esp, __stack_top

    mov eax, 0x80000000
    cpuid
    cmp eax, 0x80000001
    jb no_long_mode

    mov eax, 0x80000001
    cpuid
    test edx, (1 << 29)
    jz no_long_mode

    mov eax, 1
    cpuid
    test edx, (1 << 26)
    jz no_sse2

    mov eax, cr0
    and eax, ~(1 << 2)
    or eax, (1 << 1) | (1 << 5)
    mov cr0, eax

    mov eax, cr4
    or eax, (1 << 9) | (1 << 10)
    mov cr4, eax

    mov edi, pml4
    mov dword [edi], pdpt + 0x3
    mov dword [edi + 4], 0

    mov dword [pdpt + 0],  pd_tables + 0x3
    mov dword [pdpt + 4],  0
    mov dword [pdpt + 8],  pd_tables + 4096 + 0x3
    mov dword [pdpt + 12], 0
    mov dword [pdpt + 16], pd_tables + 8192 + 0x3
    mov dword [pdpt + 20], 0
    mov dword [pdpt + 24], pd_tables + 12288 + 0x3
    mov dword [pdpt + 28], 0

    mov ebx, pd_tables
    xor edx, edx
    mov ecx, 4
.fill_pd_table:
    mov edi, ebx
    mov eax, edx
    or eax, 0x83
    push ecx
    mov ecx, 512
.fill_pd_entry:
    mov [edi], eax
    mov dword [edi + 4], 0
    add eax, 0x200000
    add edi, 8
    loop .fill_pd_entry
    pop ecx
    add ebx, 4096
    add edx, 0x40000000
    loop .fill_pd_table

    mov eax, pml4
    mov cr3, eax

    mov eax, cr4
    or eax, (1 << 5)
    mov cr4, eax

    mov ecx, 0xC0000080
    rdmsr
    or eax, (1 << 8)
    wrmsr

    mov eax, cr0
    or eax, 0x80010000
    mov cr0, eax

    lgdt [gdt_descriptor]
    jmp 0x18:long_mode_entry

no_long_mode:
    mov esi, msg_no_long_mode
    jmp boot_error

no_sse2:
    mov esi, msg_no_sse2

boot_error:
    mov edi, 0xB8000
    mov ah, 0x4F
.print:
    lodsb
    test al, al
    jz .halt
    stosw
    jmp .print
.halt:
    cli
    hlt
    jmp .halt

BITS 64
long_mode_entry:
    mov ax, 0x20
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov rsp, __stack_top
    and rsp, -16
    mov edi, ebp
    cld
    call kmain

.hang:
    cli
    hlt
    jmp .hang

SECTION .data
align 8
gdt_start:
    dq 0
gdt_kernel32_code:
    dw 0xFFFF
    dw 0x0000
    db 0x00
    db 10011010b
    db 11001111b
    db 0x00
gdt_kernel32_data:
    dw 0xFFFF
    dw 0x0000
    db 0x00
    db 10010010b
    db 11001111b
    db 0x00
gdt_kernel64_code:
    dw 0xFFFF
    dw 0x0000
    db 0x00
    db 10011010b
    db 10101111b
    db 0x00
gdt_kernel64_data:
    dw 0xFFFF
    dw 0x0000
    db 0x00
    db 10010010b
    db 11001111b
    db 0x00
gdt_end:

gdt_descriptor:
    dw gdt_end - gdt_start - 1
    dd gdt_start

SECTION .rodata
msg_no_long_mode db "SODA: CPU does not support long mode", 0
msg_no_sse2      db "SODA: CPU does not support SSE2", 0

SECTION .bss
align 4096
pml4: resb 4096
pdpt: resb 4096
pd_tables: resb 4 * 4096
