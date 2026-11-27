; syscall.asm - syscall/sysret 用户态系统调用入口
BITS 64
SECTION .text

%define USER_CS 0x33
%define USER_DS 0x2B

EXTERN syscall_handler
EXTERN syscall_kernel_rsp
EXTERN syscall_user_rsp

GLOBAL syscall_entry
syscall_entry:
    mov [rel syscall_user_rsp], rsp
    mov rsp, [rel syscall_kernel_rsp]

    push qword USER_DS
    push qword [rel syscall_user_rsp]
    push r11
    push qword USER_CS
    push rcx
    push qword 0
    push qword 0x80

    push rax
    push rbx
    push rcx
    push rdx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15

    cld
    mov rdi, rsp
    call syscall_handler
    mov rsp, rax

    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rdx
    pop rcx
    pop rbx
    pop rax

    add rsp, 16
    cli
    mov rcx, [rsp]
    mov r11, [rsp + 16]
    mov rsp, [rsp + 24]
    db 0x48, 0x0f, 0x07       ; sysretq
