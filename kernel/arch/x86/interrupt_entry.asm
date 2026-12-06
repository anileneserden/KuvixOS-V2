BITS 64

global timer_handler_asm
global mouse_handler_asm
global keyboard_handler_asm
global dummy_handler_asm

extern timer_handler

%macro PUSH_ALL 0
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
%endmacro

%macro POP_ALL 0
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
%endmacro

timer_handler_asm:
    PUSH_ALL
    mov rdi, rsp
    and rsp, -16
    sub rsp, 8
    call timer_handler
    mov rsp, rdi
    POP_ALL
    iretq

keyboard_handler_asm:
    push rax
    mov al, 0x20
    out 0x20, al
    pop rax
    iretq

mouse_handler_asm:
    push rax
    mov al, 0x20
    out 0xA0, al
    out 0x20, al
    pop rax
    iretq

dummy_handler_asm:
    push rax
    mov al, 0x20
    out 0x20, al
    out 0xA0, al
    pop rax
    iretq
