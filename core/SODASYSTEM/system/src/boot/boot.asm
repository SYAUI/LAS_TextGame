; boot.asm - SODA 引导扇区
; 从软盘加载 stage2 到 0x8000，然后跳转执行
BITS 16
ORG 0x7C00

STAGE2_LBA      equ 1
STAGE2_SECTORS  equ 8
STAGE2_SEG      equ 0x0800
STAGE2_ADDR     equ 0x8000

start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    sti
    mov [boot_drive], dl

    mov ah, 0x0E
    mov al, 'R'
    int 0x10

    mov si, STAGE2_LBA
    mov di, STAGE2_SECTORS
    xor bp, bp

.load_stage2:
    mov ax, si
    call lba_to_chs
    mov ax, bp
    shr ax, 4
    add ax, STAGE2_SEG
    mov es, ax
    xor bx, bx
    mov ax, 0x0201
    mov dl, [cs:boot_drive]
    int 0x13
    jc disk_error
    inc si
    add bp, 512
    dec di
    jnz .load_stage2

    mov dl, [cs:boot_drive]
    jmp 0x0000:STAGE2_ADDR

disk_error:
    mov ah, 0x0E
    mov al, 'D'
    int 0x10
.hang:
    cli
    hlt
    jmp .hang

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

boot_drive db 0

times 510-($-$$) db 0
dw 0xAA55
