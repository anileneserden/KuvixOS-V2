# Multiboot2 sabitleri
.set MB2_MAGIC,        0xE85250D6
.set MB2_ARCH_I386,    0
.set MB2_TAG_END,      0
.set MB2_TAG_FB,       5

.set CR0_PE,           (1 << 0)
.set CR0_PG,           (1 << 31)
.set CR4_PAE,          (1 << 5)
.set EFER_MSR,         0xC0000080
.set EFER_LME,         (1 << 8)

.section .multiboot
.align 8
mb2_header_start:
    .long MB2_MAGIC
    .long MB2_ARCH_I386
    .long mb2_header_end - mb2_header_start
    .long -(MB2_MAGIC + MB2_ARCH_I386 + (mb2_header_end - mb2_header_start))

    # Framebuffer istegi (Tag type = 5, size = 20)
    .align 8
    .short MB2_TAG_FB
    .short 0
    .long 20
    .long 1920
    .long 1080
    .long 32

    # Sonlandirici etiket (Tag type = 0, size = 8)
    .align 8
    .short MB2_TAG_END
    .short 0
    .long 8
mb2_header_end:

.section .bss
.align 4096
pml4_table:
    .skip 4096
pdpt_table:
    .skip 4096
pd0_table:
    .skip 4096
pd1_table:
    .skip 4096
pd2_table:
    .skip 4096
pd3_table:
    .skip 4096

.align 8
saved_mb2_magic:
    .long 0
saved_mb2_mbi:
    .long 0

.section .text
.code32
.global _start
.extern kernel_main
.extern stack_top

_start:
    cli
    mov %eax, saved_mb2_magic
    mov %ebx, saved_mb2_mbi

    # CPUID Long Mode kontrolu
    mov $0x80000000, %eax
    cpuid
    cmp $0x80000001, %eax
    jb .hang

    mov $0x80000001, %eax
    cpuid
    test $(1 << 29), %edx
    jz .hang

    # Sayfa tablolarini sifirla (PML4 + PDPT + 4x PD = 6 sayfa)
    xor %eax, %eax
    mov $pml4_table, %edi
    mov $(6 * 4096 / 4), %ecx
    rep stosl

    # PML4[0] -> PDPT (Present + Read/Write)
    mov $pdpt_table, %eax
    or $0x3, %eax
    mov %eax, pml4_table

    # PDPT[0..3] -> pd0..pd3 (Present + Read/Write)
    mov $pd0_table, %eax
    or $0x3, %eax
    mov %eax, pdpt_table

    mov $pd1_table, %eax
    or $0x3, %eax
    mov %eax, (pdpt_table + 8)

    mov $pd2_table, %eax
    or $0x3, %eax
    mov %eax, (pdpt_table + 16)

    mov $pd3_table, %eax
    or $0x3, %eax
    mov %eax, (pdpt_table + 24)

    # 4 * 512 = 2048 adet 2MB Huge Page (4GB identity map: Present + RW + PS)
    mov $pd0_table, %edi
    mov $0x83, %eax
    mov $2048, %ecx
1:
    mov %eax, (%edi)
    add $0x200000, %eax
    add $8, %edi
    loop 1b

    # CR3 = PML4
    mov $pml4_table, %eax
    mov %eax, %cr3

    # CR4.PAE aktif et
    mov %cr4, %eax
    or $CR4_PAE, %eax
    mov %eax, %cr4

    # IA32_EFER.LME aktif et
    mov $EFER_MSR, %ecx
    rdmsr
    or $EFER_LME, %eax
    wrmsr

    # CR0.PG ve CR0.PE aktif et (Long Mode aktif)
    mov %cr0, %eax
    or $(CR0_PG | CR0_PE), %eax
    mov %eax, %cr0

    # 64-bit GDT yukle ve 64-bit koda atla
    lgdt gdt64_ptr
    ljmp $0x08, $.start64

.hang:
    hlt
    jmp .hang

.code64
.start64:
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    mov %ax, %ss

    mov $stack_top, %rsp
    xor %ebp, %ebp

    mov saved_mb2_magic(%rip), %edi
    mov saved_mb2_mbi(%rip), %esi
    call kernel_main

.hang64:
    hlt
    jmp .hang64

.section .rodata
.align 8
gdt64:
    .quad 0x0000000000000000          # 0x00: Null descriptor
    .quad 0x00209A0000000000          # 0x08: 64-bit Code (Present, Ring 0, Execute/Read, L=1)
    .quad 0x0000920000000000          # 0x10: 64-bit Data (Present, Ring 0, Read/Write)
gdt64_end:

gdt64_ptr:
    .short (gdt64_end - gdt64 - 1)
    .quad gdt64