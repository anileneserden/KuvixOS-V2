#include <kernel/printk.h>
#include <kernel/vga.h>
#include <kernel/serial.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdbool.h>
#include <kernel/drivers/video/fb_console.h>

typedef enum {
    LOG_TARGET_ALL = 0,
    LOG_TARGET_SERIAL,
    LOG_TARGET_FB
} log_target_t;

static bool gui_mode_enabled = true;
static bool serial_log_enabled = true;

void printk_set_gui_mode(bool enable) {
    gui_mode_enabled = enable;
}

void printk_set_serial_enabled(bool enable) {
    serial_log_enabled = enable;
}

static inline void outc_target(log_target_t target, char c) {
    if (target == LOG_TARGET_ALL) {
        vga_putc(c);
        if (serial_log_enabled) {
            if (c == '\n') {
                serial_putc('\r');
            }
            serial_putc(c);
        }
        if (gui_mode_enabled && fb_console_is_enabled()) {
            fb_console_putc(c);
            if (c == '\n') {
                fb_console_flush();
            }
        }
        return;
    }

    if (target == LOG_TARGET_SERIAL) {
        if (serial_log_enabled) {
            if (c == '\n') {
                serial_putc('\r');
            }
            serial_putc(c);
        }
        return;
    }

    if (target == LOG_TARGET_FB) {
        if (fb_console_is_enabled()) {
            fb_console_putc(c);
            if (c == '\n') {
                fb_console_flush();
            }
        }
    }
}

static void print_int_padded_target(log_target_t target, int value, int base, int width, char pad_char, bool is_signed) {
    char buf[32];
    int i = 0;
    const char *digits = "0123456789ABCDEF";
    bool negative = false;

    if (is_signed && value < 0 && base == 10) {
        negative = true;
        value = -value;
    }

    if (value == 0) {
        buf[i++] = '0';
    } else {
        unsigned int uv = (unsigned int)value;
        while (uv > 0) {
            buf[i++] = digits[uv % (unsigned)base];
            uv /= (unsigned)base;
        }
    }

    int len = i;
    while (len < width) {
        buf[i++] = pad_char;
        len++;
    }

    if (negative) {
        buf[i++] = '-';
    }

    while (--i >= 0) {
        outc_target(target, buf[i]);
    }
}

static void print_uint_padded_target(log_target_t target, unsigned int value, int base, int width, char pad_char) {
    char buf[32];
    int i = 0;
    const char *digits = "0123456789ABCDEF";

    if (value == 0) {
        buf[i++] = '0';
    } else {
        while (value > 0) {
            buf[i++] = digits[value % (unsigned)base];
            value /= (unsigned)base;
        }
    }

    while (i < width) {
        buf[i++] = pad_char;
    }

    while (i--) {
        outc_target(target, buf[i]);
    }
}

static void vprintk_target(log_target_t target, const char* fmt, va_list args) {
    if (!fmt) return;

    for (const char* p = fmt; *p; p++) {
        if (*p != '%') {
            unsigned char c = (unsigned char)*p;

            if (target != LOG_TARGET_SERIAL) {
                if (c == 0xC3 && p[1] != '\0') {
                    unsigned char next = (unsigned char)*(++p);
                    if (next == 0xBC) c = 0xFC;
                    else if (next == 0x9C) c = 0xDC;
                    else if (next == 0xB6) c = 0xF6;
                    else if (next == 0x96) c = 0xD6;
                    else if (next == 0xA7) c = 0xE7;
                    else if (next == 0x87) c = 0xC7;
                    else if (next == 0xA9) c = 0xE9;
                    else {
                        outc_target(target, (char)0xC3);
                        outc_target(target, (char)next);
                        continue;
                    }
                } else if (c == 0xC4 && p[1] != '\0') {
                    unsigned char next = (unsigned char)*(++p);
                    if (next == 0x9F) c = 0xF0;
                    else if (next == 0x9E) c = 0xD0;
                    else if (next == 0xB1) c = 0xFD;
                    else if (next == 0xB0) c = 0xDD;
                    else {
                        outc_target(target, (char)0xC4);
                        outc_target(target, (char)next);
                        continue;
                    }
                } else if (c == 0xC5 && p[1] != '\0') {
                    unsigned char next = (unsigned char)*(++p);
                    if (next == 0x9F) c = 0xFE;
                    else if (next == 0x9E) c = 0xDE;
                    else {
                        outc_target(target, (char)0xC5);
                        outc_target(target, (char)next);
                        continue;
                    }
                }
            }

            outc_target(target, (char)c);
            continue;
        }

        p++;
        if (*p == '\0') break;

        char pad_char = ' ';
        int width = 0;

        if (*p == '0') {
            pad_char = '0';
            p++;
        }

        while (*p >= '0' && *p <= '9') {
            width = width * 10 + (*p - '0');
            p++;
        }

        switch (*p) {
            case 's': {
                const char* s = va_arg(args, const char*);
                if (!s) s = "(null)";
                while (*s) outc_target(target, *s++);
                break;
            }
            case 'd':
                print_int_padded_target(target, va_arg(args, int), 10, width, pad_char, true);
                break;
            case 'x':
                print_uint_padded_target(target, va_arg(args, unsigned int), 16, width, pad_char);
                break;
            case 'c':
                outc_target(target, (char)va_arg(args, int));
                break;
            case 'C': {
                unsigned int fg = va_arg(args, unsigned int);
                unsigned int bg = va_arg(args, unsigned int);
                if (target != LOG_TARGET_SERIAL) {
                    fb_console_set_color(fg, bg);
                }
                break;
            }
            case 'u':
                print_uint_padded_target(target, va_arg(args, unsigned int), 10, width, pad_char);
                break;
            case 'p': {
                uintptr_t pv = (uintptr_t)va_arg(args, void*);
                outc_target(target, '0');
                outc_target(target, 'x');
                print_uint_padded_target(target, (unsigned int)pv, 16, 8, '0');
                break;
            }
            case '%':
                outc_target(target, '%');
                break;
            case 'o':
                print_uint_padded_target(target, va_arg(args, unsigned int), 8, width, pad_char);
                break;
            default:
                outc_target(target, '%');
                outc_target(target, *p);
                break;
        }
    }
}

void serial_vprintf(const char* fmt, va_list args) {
    vprintk_target(LOG_TARGET_SERIAL, fmt, args);
}

void printk(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vprintk_target(LOG_TARGET_ALL, fmt, args);
    va_end(args);
}

void serial_printf(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vprintk_target(LOG_TARGET_SERIAL, fmt, args);
    va_end(args);
}

void fb_printk(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vprintk_target(LOG_TARGET_FB, fmt, args);
    va_end(args);
}

// ---- KSPRINTF YARDIMCILARI ----
typedef struct {
    char* ptr;
} buf_context_t;

static inline void outc_to_buf(buf_context_t* ctx, char c) {
    *(ctx->ptr)++ = c;
    *(ctx->ptr) = '\0';
}

static void print_uint_buf(buf_context_t* ctx, unsigned int value, int base) {
    char buf[32];
    int i = 0;
    const char *digits = "0123456789ABCDEF";

    if (value == 0) {
        outc_to_buf(ctx, '0');
        return;
    }

    while (value > 0) {
        buf[i++] = digits[value % (unsigned)base];
        value /= (unsigned)base;
    }

    while (i--) {
        outc_to_buf(ctx, buf[i]);
    }
}

int ksprintf(char *buf, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);

    buf_context_t ctx = { .ptr = buf };
    char* start = buf;

    for (const char* p = fmt; *p; p++) {
        if (*p != '%') {
            outc_to_buf(&ctx, *p);
            continue;
        }

        p++;
        while (*p >= '0' && *p <= '9') p++;

        switch (*p) {
            case 's': {
                const char* s = va_arg(args, const char*);
                if (!s) s = "(null)";
                while (*s) outc_to_buf(&ctx, *s++);
                break;
            }
            case 'd':
            case 'u':
                print_uint_buf(&ctx, (unsigned int)va_arg(args, int), 10);
                break;
            case 'x':
                outc_to_buf(&ctx, '0');
                outc_to_buf(&ctx, 'x');
                print_uint_buf(&ctx, va_arg(args, unsigned int), 16);
                break;
            case 'c':
                outc_to_buf(&ctx, (char)va_arg(args, int));
                break;
            case '%':
                outc_to_buf(&ctx, '%');
                break;
            default:
                outc_to_buf(&ctx, '%');
                outc_to_buf(&ctx, *p);
                break;
        }
    }

    *ctx.ptr = '\0';
    va_end(args);
    return (int)(ctx.ptr - start);
}