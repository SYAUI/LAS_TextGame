; start.asm - 用户程序入口
BITS 64
SECTION .text
GLOBAL _start
EXTERN user_main
EXTERN u_exit

_start:
    and rsp, -16
    call user_main
    mov rdi, rax
    call u_exit
.hang:
    hlt
    jmp .hang
