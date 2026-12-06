#include <stdint.h>
#include <arch/x86/io.h>
#include <kernel/serial.h>

struct idt_entry {
    uint16_t offset_1;
    uint16_t selector;
    uint8_t  ist;
    uint8_t  type_attr;
    uint16_t offset_2;
    uint32_t offset_3;
    uint32_t zero;
} __attribute__((packed));

struct idt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

static struct idt_entry idt[256];
static struct idt_ptr idtp;

extern void timer_handler_asm(void);
extern void mouse_handler_asm(void);
extern void keyboard_handler_asm(void);
extern void dummy_handler_asm(void);

void idt_set_gate(uint8_t num, uint64_t base, uint16_t sel, uint8_t flags) {
    idt[num].offset_1  = (uint16_t)(base & 0xFFFFULL);
    idt[num].selector  = sel;
    idt[num].ist       = 0;
    idt[num].type_attr = flags;
    idt[num].offset_2  = (uint16_t)((base >> 16) & 0xFFFFULL);
    idt[num].offset_3  = (uint32_t)((base >> 32) & 0xFFFFFFFFULL);
    idt[num].zero      = 0;
}

void idt_init(void) {
    serial_write("[IDT] Kurulum basliyor...\n");

    // 1. PIC Remap
    outb(0x20, 0x11); outb(0xA0, 0x11);
    outb(0x21, 0x20); outb(0xA1, 0x28);
    outb(0x21, 0x04); outb(0xA1, 0x02);
    outb(0x21, 0x01); outb(0xA1, 0x01);

    // 2. IDT Pointer ayarla
    idtp.limit = (uint16_t)(sizeof(idt) - 1);
    idtp.base  = (uint64_t)(uintptr_t)&idt;

    // 3. Varsayılan dolgu (Dummy)
    for (int i = 0; i < 256; i++) {
        idt_set_gate(i, (uint64_t)(uintptr_t)dummy_handler_asm, 0x08, 0x8E);
    }

    // 4. Donanım Kesmelerini Bağla
    idt_set_gate(32, (uint64_t)(uintptr_t)timer_handler_asm, 0x08, 0x8E);
    idt_set_gate(33, (uint64_t)(uintptr_t)keyboard_handler_asm, 0x08, 0x8E);
    idt_set_gate(44, (uint64_t)(uintptr_t)mouse_handler_asm, 0x08, 0x8E);

    // 5. Kesme Maskeleri
    outb(0x21, 0xF8);
    outb(0xA1, 0xEF);

    asm volatile("lidt %0" : : "m"(idtp));
}
