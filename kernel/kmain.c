// kernel/kmain.c
#include <stdint.h>
#include <stddef.h>

#include <kernel/serial.h>
#include <kernel/printk.h>
#include <kernel/time.h>

#include <arch/x86/gdt.h>
#include <arch/x86/idt.h>

#include <kernel/drivers/video/fb.h>
#include <kernel/drivers/video/fb_console.h>
#include <kernel/drivers/video/gfx.h>
#include <kernel/memory/kmalloc.h>

#include <init/init.h>
#include <init/session.h>

#include <kernel/fs/fs_init.h>
#include <kernel/fs/vfs.h>
#include <lib/shell.h>
#include <kernel/exec/loader.h>

#define MB2_BOOT_MAGIC 0x36D76289U
#define MB2_TAG_END    0U
#define MB2_TAG_FB     8U

struct mb2_tag {
    uint32_t type;
    uint32_t size;
} __attribute__((packed));

struct mb2_tag_fb {
    uint32_t type;
    uint32_t size;
    uint64_t framebuffer_addr;
    uint32_t framebuffer_pitch;
    uint32_t framebuffer_width;
    uint32_t framebuffer_height;
    uint8_t  framebuffer_bpp;
    uint8_t  framebuffer_type;
    uint8_t  reserved;
} __attribute__((packed));

typedef int (*driver_read_fn)(void* buffer, uint32_t size);

extern uint8_t _end;

static inline uintptr_t align_up(uintptr_t x, uintptr_t align) {
    return (x + (align - 1u)) & ~(align - 1u);
}

static void init_memory_subsystem(void) {
    uintptr_t heap_base = align_up((uintptr_t)&_end, 0x1000u);
    size_t heap_size = 32u * 1024u * 1024u;

    kmalloc_init((void*)heap_base, heap_size);

    printk("[KMALLOC] _end=0x%x heap_base=0x%x heap_size=%u KB\n",
           (uint32_t)(uintptr_t)&_end,
           (uint32_t)heap_base,
           (uint32_t)(heap_size / 1024u));
}

static void init_display_and_fs(uint32_t magic, uintptr_t mbi_addr) {
    uintptr_t addr  = 0xFD000000ULL;
    uint32_t w      = 1024u;
    uint32_t h      = 768u;
    uint32_t pitch  = 1024u * 4u;
    uint32_t bpp    = 32u;
    int found_fb    = 0;

    if (magic == MB2_BOOT_MAGIC && mbi_addr != 0u) {
        const uint8_t* base = (const uint8_t*)mbi_addr;
        uint32_t total_size = *(const uint32_t*)base;
        const uint8_t* tag_ptr = base + 8u;
        const uint8_t* end_ptr = base + total_size;

        while (tag_ptr + sizeof(struct mb2_tag) <= end_ptr) {
            const struct mb2_tag* tag = (const struct mb2_tag*)tag_ptr;
            if (tag->type == MB2_TAG_END || tag->size < sizeof(struct mb2_tag)) {
                break;
            }
            if (tag->type == MB2_TAG_FB && tag->size >= sizeof(struct mb2_tag_fb)) {
                const struct mb2_tag_fb* fb = (const struct mb2_tag_fb*)tag;
                if (fb->framebuffer_addr != 0u &&
                    fb->framebuffer_width != 0u &&
                    fb->framebuffer_height != 0u) {
                    addr  = (uintptr_t)fb->framebuffer_addr;
                    w     = fb->framebuffer_width;
                    h     = fb->framebuffer_height;
                    pitch = fb->framebuffer_pitch;
                    bpp   = fb->framebuffer_bpp;
                    found_fb = 1;
                }
                break;
            }
            tag_ptr += (tag->size + 7u) & ~7u;
        }
    }

    if (pitch == 0u) {
        pitch = w * (bpp / 8u);
    }

    printk("MB2 FB found=%d addr=0x%x w=%u h=%u pitch=%u bpp=%u\n",
           found_fb, (uint32_t)addr, w, h, pitch, bpp);

    fb_init(addr, w, h, pitch);
    gfx_init();
    fb_console_init(0x00FFFFFFu, 0x00000000u);

    fs_init_once();
}

static void init_user_session_and_shell(void) {
    vfs_set_cwd("/home/anil");
    shell_set_username("anil");
    shell_set_hostname("kuvix");

    os_init();
    session_init();
    load_autostart_desktop("/sys/configs/autostart/session.cfg");
}

static void run_main_loop(driver_read_fn ehci_read_char) {
    printk("[EHCI] read ptr=%p\n", (void*)ehci_read_char);

    while (1) {
        if (ehci_read_char) {
            char ch = 0;
            int rc = ehci_read_char(&ch, 1u);
            if (rc > 0) {
                unsigned char uch = (unsigned char)ch;
                char printable = (uch >= 32u && uch < 127u) ? (char)uch : '?';
                printk("[EHCI-RX] rc=%d hex=0x%x dec=%u char='%c' logged=%d\n",
                       rc,
                       (unsigned int)uch,
                       (unsigned int)uch,
                       printable,
                       session_is_logged_in());
                if (ch != 0) {
                    session_handle_char(ch);
                }
            }
        }

        shell_tick();
        asm volatile("pause");
    }
}

void kernel_main(uint32_t magic, uintptr_t mbi_addr) {
    serial_init();
    printk("MB magic=0x%x\n", magic);

    gdt_init();
    idt_init();
    timer_init(1000u);

    init_memory_subsystem();
    init_display_and_fs(magic, mbi_addr);

    asm volatile("sti");

    time_init_from_rtc();
    load_autostart_drivers("/sys/configs/autostart/driver.cfg");
    driver_read_fn ehci_read_char = (driver_read_fn)getDriverFunction("ehci", "read");
    if (!ehci_read_char) {
        ehci_read_char = (driver_read_fn)getDriverFunction("ehci", "read_char");
    }

    init_user_session_and_shell();
    run_main_loop(ehci_read_char);
}