[BITS 32]
extern timer_handler

global timer_handler_asm
global mouse_handler_asm
global keyboard_handler_asm    ; Linker'ın aradığı isim artık burada!
global dummy_handler_asm

; --- GÜVENLİ KESME GİRİŞİ (TIMER) ---
timer_handler_asm:
    pushad
    call timer_handler
    popad
    iretd

; --- GÜVENLİ KESME GİRİŞİ (KEYBOARD - PS/2 DEVRE DIŞI) ---
keyboard_handler_asm:
    push eax
    mov al, 0x20
    out 0x20, al
    pop eax
    iretd

; --- GÜVENLİ KESME GİRİŞİ (MOUSE - PS/2 DEVRE DIŞI) ---
mouse_handler_asm:
    push eax
    mov al, 0x20
    out 0xA0, al
    out 0x20, al
    pop eax
    iretd

; --- GÜVENLİ DUMMY GİRİŞİ ---
dummy_handler_asm:
    push eax
    mov al, 0x20
    out 0x20, al
    out 0xA0, al
    pop eax
    iretd