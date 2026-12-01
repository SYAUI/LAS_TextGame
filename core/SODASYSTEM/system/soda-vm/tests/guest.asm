BITS 64
ORG 0x1000

start:
    mov rax, 0xF0000000
    mov rbx, msg
.loop:
    movzx ecx, byte [rbx]
    test ecx, ecx
    jz .read
    mov [rax], ecx
    inc rbx
    jmp .loop
.read:
    mov edx, [rax + 8]
    test edx, 1
    jz .read
    mov edx, [rax + 4]
    test edx, edx
    jz .read
    mov [rax], edx
    cmp edx, 10
    jne .read
    mov dword [rax + 0x0C], 1
    hlt

msg: db "SODA-VM console ready", 10, 0
