; stage2.asm - 第二阶段引导
; 读取启动头，获取 E820 内存图与 VBE 帧缓冲，加载内核，进入 32 位保护模式
BITS 16
ORG 0x8000


BOOT_INFO_ADDR      equ 0x9000
BOOT_HEADER_ADDR    equ 0x7E00
HEADER_LBA          equ 9
KERNEL_LOAD_SEG     equ 0x1000
KERNEL_LOAD_ADDR    equ 0x10000
MAX_KERNEL_SECTORS  equ 768

BOOT_INFO_MAGIC     equ 0x41444F53
HEADER_MAGIC        equ 0x52444842

; VBE 缓冲区
VBE_INFO_ADDR       equ 0x5000
VBE_MODE_ADDR       equ 0x5200
VBE_BEST_ADDR       equ 0x5300
VBE_BEST_MODE       equ 0x5400
VBE_BEST_SCORE      equ 0x5402
VBE_COUNTER         equ 0x5404
BOOT_INFO_FB        equ BOOT_INFO_ADDR + 16 + 128 * 24

stage2_start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    sti
    mov [boot_drive], dl

    mov ah, 0x0E
    mov al, 'S'
    int 0x10

    mov ax, HEADER_LBA
    call lba_to_chs
    mov bx, BOOT_HEADER_ADDR
    mov ax, 0x0201
    mov dl, [boot_drive]
    int 0x13
    jc disk_error
    cmp dword [BOOT_HEADER_ADDR], HEADER_MAGIC
    jne header_error

    call load_kernel

; 检查内核首字节，确认内核已加载
    mov ax, KERNEL_LOAD_SEG
    mov es, ax
    cmp byte [es:0], 0xFA
    je .kernel_ok
    mov ah, 0x0E
    mov al, 'K'
    int 0x10
    jmp halt

.kernel_ok:
    call collect_e820
    call setup_vbe
    call enable_a20
    mov ah, 0x0E
    mov al, 'L'
    int 0x10

    cli
    lgdt [gdt_descriptor]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp 0x08:protected_mode_entry

header_error:
    mov ah, 0x0E
    mov al, 'H'
    int 0x10
    jmp halt

disk_error:
    mov ah, 0x0E
    mov al, 'D'
    int 0x10
halt:
    cli
    hlt
    jmp halt

; 通过 INT 15h/E820 获取物理内存图
; 输出 boot_info: magic, version, count, boot_drive, entries
collect_e820:
    mov dword [BOOT_INFO_ADDR], BOOT_INFO_MAGIC
    mov dword [BOOT_INFO_ADDR + 4], 2
    mov dword [BOOT_INFO_ADDR + 8], 0
    mov dword [BOOT_INFO_ADDR + 16 + 128 * 24 + 24], 0
    xor eax, eax
    mov al, [boot_drive]
    mov [BOOT_INFO_ADDR + 12], eax

    mov di, BOOT_INFO_ADDR + 16
    xor ebx, ebx
    xor bp, bp

.e820_loop:
    xor ax, ax
    mov es, ax
    mov ds, ax
    mov eax, 0xE820
    mov edx, 0x534D4150
    mov ecx, 24
    int 0x15
    jc .e820_done
    cmp eax, 0x534D4150
    jne .e820_done

    push eax
    xor ax, ax
    mov ds, ax
    pop eax

    mov eax, [di + 8]
    or eax, [di + 12]
    jz .e820_skip
    inc bp
    add di, 24

.e820_skip:
    test ebx, ebx
    jz .e820_done
    cmp bp, 128
    jae .e820_done
    jmp .e820_loop

.e820_done:
    movzx eax, bp
    mov [BOOT_INFO_ADDR + 8], eax
    ret

; 查询 VBE，选择 1024x768/800x600/640x480 的 32 位线性帧缓冲模式
setup_vbe:
    mov dword [BOOT_INFO_FB + 24], 0
    mov word [VBE_BEST_MODE], 0
    mov word [VBE_BEST_SCORE], 0
    mov word [VBE_COUNTER], 0

    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ax, 0x4F00
    mov di, VBE_INFO_ADDR
    int 0x10
    cmp ax, 0x004F
    jne .done

    push ax
    xor ax, ax
    mov ds, ax
    pop ax
    cmp dword [VBE_INFO_ADDR], 0x41534556
    jne .done

    mov si, [VBE_INFO_ADDR + 0x0E]
    mov ax, [VBE_INFO_ADDR + 0x10]
    test si, si
    jz .done
    mov fs, ax

.mode_loop:
    push ax
    xor ax, ax
    mov ds, ax
    pop ax

    mov cx, [fs:si]
    add si, 2
    cmp cx, 0xFFFF
    je .select

    inc word [VBE_COUNTER]
    cmp word [VBE_COUNTER], 128
    ja .select

    push si
    push fs
    push cx
    push es
    xor ax, ax
    mov es, ax
    mov ax, 0x4F01
    mov di, VBE_MODE_ADDR
    int 0x10
    pop es
    pop cx
    pop fs
    pop si

    push ax
    xor ax, ax
    mov ds, ax
    pop ax

    cmp ax, 0x004F
    jne .mode_loop

    mov ax, [VBE_MODE_ADDR]
    and ax, 0x0081
    cmp ax, 0x0081
    jne .mode_loop

    cmp byte [VBE_MODE_ADDR + 0x19], 32
    jne .mode_loop
    cmp byte [VBE_MODE_ADDR + 0x1B], 6
    jne .mode_loop
    cmp word [VBE_MODE_ADDR + 0x10], 0
    je .mode_loop
    movzx eax, word [VBE_MODE_ADDR + 0x12]
    shl eax, 2
    movzx ebx, word [VBE_MODE_ADDR + 0x10]
    cmp ebx, eax
    jb .mode_loop
    cmp dword [VBE_MODE_ADDR + 0x28], 0
    je .mode_loop

    mov ax, [VBE_MODE_ADDR + 0x12]
    mov dx, [VBE_MODE_ADDR + 0x14]
    xor bx, bx
    cmp ax, 1024
    jne .try_800
    cmp dx, 768
    jne .try_800
    mov bx, 3
    jmp .have_score
.try_800:
    cmp ax, 800
    jne .try_640
    cmp dx, 600
    jne .try_640
    mov bx, 2
    jmp .have_score
.try_640:
    cmp ax, 640
    jne .mode_loop
    cmp dx, 480
    jne .mode_loop
    mov bx, 1

.have_score:
    cmp bx, [VBE_BEST_SCORE]
    jbe .mode_loop
    mov [VBE_BEST_SCORE], bx
    mov [VBE_BEST_MODE], cx

    push si
    push fs
    push es
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov si, VBE_MODE_ADDR
    mov di, VBE_BEST_ADDR
    mov cx, 256
    cld
    rep movsb
    pop es
    pop fs
    pop si
    jmp .mode_loop

.select:
    xor ax, ax
    mov fs, ax
    mov es, ax
    mov ds, ax

    cmp word [VBE_BEST_SCORE], 0
    je .done

    mov bx, [VBE_BEST_MODE]
    or bx, 0x4000
    mov ax, 0x4F02
    int 0x10

    push ax
    xor ax, ax
    mov ds, ax
    mov es, ax
    pop ax
    cmp ax, 0x004F
    jne .done

    mov dword [BOOT_INFO_FB + 24], 1
    movzx eax, word [VBE_BEST_ADDR + 0x12]
    mov [BOOT_INFO_FB + 8], eax
    movzx eax, word [VBE_BEST_ADDR + 0x14]
    mov [BOOT_INFO_FB + 12], eax
    movzx eax, byte [VBE_BEST_ADDR + 0x19]
    mov [BOOT_INFO_FB + 16], eax
    movzx eax, word [VBE_BEST_ADDR + 0x10]
    mov [BOOT_INFO_FB + 20], eax
    mov eax, [VBE_BEST_ADDR + 0x28]
    mov [BOOT_INFO_FB], eax
    mov dword [BOOT_INFO_FB + 4], 0

    mov al, [VBE_BEST_ADDR + 0x20]
    mov [BOOT_INFO_FB + 28], al
    mov al, [VBE_BEST_ADDR + 0x1F]
    mov [BOOT_INFO_FB + 29], al
    mov al, [VBE_BEST_ADDR + 0x22]
    mov [BOOT_INFO_FB + 30], al
    mov al, [VBE_BEST_ADDR + 0x21]
    mov [BOOT_INFO_FB + 31], al
    mov al, [VBE_BEST_ADDR + 0x24]
    mov [BOOT_INFO_FB + 32], al
    mov al, [VBE_BEST_ADDR + 0x23]
    mov [BOOT_INFO_FB + 33], al

.done:
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov fs, ax
    ret

; 按启动头中的 LBA 和扇区数加载内核
load_kernel:
    xor ax, ax
    mov ds, ax
    mov si, [BOOT_HEADER_ADDR + 8]
    mov di, [BOOT_HEADER_ADDR + 12]
    test di, di
    jz .bad_header
    cmp di, MAX_KERNEL_SECTORS
    ja .bad_header

    mov ax, KERNEL_LOAD_SEG
    mov es, ax
; 每个扇区将 ES 前进 512 字节，可加载超过 64KB 的内核
.read_loop:
    mov ax, si
    call lba_to_chs
    xor bx, bx
    mov ax, 0x0201
    mov dl, [boot_drive]
    push es
    int 0x13
    pop es
    jc disk_error
    inc si
    mov ax, es
    add ax, 32
    mov es, ax
    dec di
    jnz .read_loop
    ret

.bad_header:
    jmp header_error

; 打开 A20 地址线
enable_a20:
    mov ax, 0x2401
    int 0x15
    in al, 0x92
    or al, 2
    and al, 0xFE
    out 0x92, al
    xor ax, ax
    mov ds, ax
    ret

; 输入 AX = LBA
; 输出 CH/CL/DH 为柱面/扇区/磁头
lba_to_chs:
    xor dx, dx
    mov bx, 18
    div bx
    inc dl
    mov cl, dl
    xor dx, dx
    mov bx, 2
    div bx
    mov ch, al
    mov dh, dl
    ret

BITS 32
protected_mode_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, 0x1F0000
    mov ebx, BOOT_INFO_ADDR
    jmp 0x08:KERNEL_LOAD_ADDR

BITS 16
gdt_start:
    dq 0
gdt_code:
    dw 0xFFFF
    dw 0x0000
    db 0x00
    db 10011010b
    db 11001111b
    db 0x00
gdt_data:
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

boot_drive db 0
