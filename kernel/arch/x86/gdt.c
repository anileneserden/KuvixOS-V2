#include <stdint.h>

// GDT Giriş Yapısı
struct gdt_entry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_middle;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  base_high;
} __attribute__((packed));

// 64-bit GDT Pointer Yapısı (2 byte limit + 8 byte base)
struct gdt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

struct gdt_entry gdt[3];
struct gdt_ptr gp;

void gdt_init(void) {
    gp.limit = (uint16_t)(sizeof(struct gdt_entry) * 3) - 1;
    gp.base  = (uint64_t)(uintptr_t)&gdt;

    // 1. Null (0x00)
    gdt[0] = (struct gdt_entry){0, 0, 0, 0, 0, 0};
    // 2. 64-bit Code Segment (0x08): Present + Ring 0 + Code/Exec/Read, L=1 (granularity 0x20)
    gdt[1] = (struct gdt_entry){0x0000, 0, 0, 0x9A, 0x20, 0};
    // 3. 64-bit Data Segment (0x10): Present + Ring 0 + Data/Read/Write
    gdt[2] = (struct gdt_entry){0x0000, 0, 0, 0x92, 0x00, 0};

    asm volatile(
        "lgdt %0\n\t"
        "mov $0x10, %%ax\n\t"
        "mov %%ax, %%ds\n\t"
        "mov %%ax, %%es\n\t"
        "mov %%ax, %%fs\n\t"
        "mov %%ax, %%gs\n\t"
        "mov %%ax, %%ss\n\t"
        "pushq $0x08\n\t"
        "leaq .next(%%rip), %%rax\n\t"
        "pushq %%rax\n\t"
        "lretq\n\t"
        ".next:\n\t"
        :
        : "m"(gp)
        : "rax", "memory"
    );
}