BITS 64

global timer_handler_asm
global mouse_handler_asm
global keyboard_handler_asm
global dummy_handler_asm

global isr_noerr_0
global isr_noerr_6
global isr_err_8
global isr_err_13
global isr_err_14

extern timer_handler
extern exception_handler_c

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

%macro ISR_NOERR 1
isr_noerr_%1:
    push qword 0
    push qword %1
    jmp isr_common
%endmacro

%macro ISR_ERR 1
isr_err_%1:
    push qword %1
    jmp isr_common
%endmacro

ISR_NOERR 0
ISR_NOERR 6
ISR_ERR   8
ISR_ERR   13
ISR_ERR   14

isr_common:
    PUSH_ALL
    mov rdi, [rsp + 15*8]   ; int_no
    mov rsi, [rsp + 16*8]   ; err_code
    mov rdx, [rsp + 17*8]   ; rip
    mov rcx, [rsp + 19*8]   ; rsp
    mov r8, rsp
    and rsp, -16
    sub rsp, 8
    call exception_handler_c
    mov rsp, r8
    POP_ALL
    add rsp, 16             ; int_no ve err_code temizle
    iretq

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