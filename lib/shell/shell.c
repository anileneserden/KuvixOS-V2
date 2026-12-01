// lib/shell/shell.c
#include <lib/shell.h>

#include <kernel/printk.h>
#include <lib/commands.h>
#include <kernel/drivers/video/fb_console.h>
#include <kernel/drivers/video/fb.h>
#include <kernel/drivers/video/gfx.h>
#include <kernel/drivers/video/ttf.h>
#include <kernel/memory/kmalloc.h>
#include <lib/string.h>
#include <stdint.h>
#include <stddef.h>

#include <kernel/fs/vfs.h>
#include <init/session.h>

#define SHELL_TTF_CELL_W  11
#define SHELL_TTF_LINE_H  24
#define SHELL_TTF_LEFT_X  4
#define SHELL_TTF_TOP_Y   20

// ✅ Dışarıdan passwd modülünün durumunu ve tuş işleyicisini çağırabilmek için:
extern int passwd_is_active(void);
extern int passwd_handle_scancode(uint16_t scancode);

// ✅ Dışarıdan harici komut yükleyicimizi çağırabilmek için:
extern void load_command_module(const char* filepath, int argc, char** argv);

// ------------------------------------------------------------
// Identity + cwd + Font state
// ------------------------------------------------------------
static char g_username[32]        = "root";
static char g_hostname[32]        = "kuvix";
static char g_cwd[128]            = "/home";
static int  g_dirty               = 0;

static int  g_ttf_loaded          = 0;
static int  g_use_gfx_fallback    = 0;

static int  g_ttf_cursor_x        = SHELL_TTF_LEFT_X;
static int  g_ttf_baseline_y      = SHELL_TTF_TOP_Y;

static int  g_gfx_cursor_x        = 0;
static int  g_gfx_cursor_y        = 16;

// ------------------------------------------------------------
// Line editor state
// ------------------------------------------------------------
static char g_line[128];
static int  g_len = 0;
static int  g_char_x[128];
static int  g_char_y[128];

// ------------------------------------------------------------
// UTF-8 Decoder
// ------------------------------------------------------------
static uint32_t shell_utf8_next(const char* s, int* idx) {
    uint8_t b0 = (uint8_t)s[*idx];
    if (b0 == 0) return 0;

    if (b0 < 0x80) {
        (*idx)++;
        return (uint32_t)b0;
    }

    if ((b0 & 0xE0) == 0xC0) {
        uint8_t b1 = (uint8_t)s[*idx + 1];
        if ((b1 & 0xC0) == 0x80) {
            *idx += 2;
            return (((uint32_t)(b0 & 0x1F)) << 6) | (uint32_t)(b1 & 0x3F);
        }
    } else if ((b0 & 0xF0) == 0xE0) {
        uint8_t b1 = (uint8_t)s[*idx + 1];
        uint8_t b2 = (uint8_t)s[*idx + 2];
        if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80) {
            *idx += 3;
            return (((uint32_t)(b0 & 0x0F)) << 12) |
                   (((uint32_t)(b1 & 0x3F)) << 6) |
                   (uint32_t)(b2 & 0x3F);
        }
    }

    (*idx)++;
    return (uint32_t)b0;
}

// ------------------------------------------------------------
// TTF Render Helpers
// ------------------------------------------------------------
static void shell_ttf_newline(void) {
    g_ttf_cursor_x = SHELL_TTF_LEFT_X;
    g_ttf_baseline_y += SHELL_TTF_LINE_H;
    if (g_ttf_baseline_y > (int)fb_get_height() - 24) {
        fb_clear(0x00000000);
        g_ttf_cursor_x = SHELL_TTF_LEFT_X;
        g_ttf_baseline_y = SHELL_TTF_TOP_Y;
        return;
    }

    for (int y = g_ttf_baseline_y - 20; y < g_ttf_baseline_y + 8; y++) {
        for (int x = 0; x < (int)fb_get_width(); x++) {
            fb_putpixel(x, y, 0x00000000);
        }
    }
}

static int shell_ttf_draw_glyph(uint32_t cp, int pen_x, int baseline_y, uint32_t color) {
    for (int y = baseline_y - 20; y < baseline_y + 8; y++) {
        for (int x = pen_x; x < pen_x + SHELL_TTF_CELL_W; x++) {
            fb_putpixel(x, y, 0x00000000);
        }
    }

    if (cp == ' ') {
        return SHELL_TTF_CELL_W;
    }

    int w = 0, h = 0, xoff = 0, yoff = 0;
    unsigned char* bmp = ttf_get_code_bitmap(cp, &w, &h, &xoff, &yoff);
    if (bmp) {
        int draw_x = pen_x + xoff;
        int draw_y = baseline_y + yoff;
        for (int row = 0; row < h; row++) {
            for (int col = 0; col < w; col++) {
                unsigned char alpha = bmp[row * w + col];
                if (alpha > 45) {
                    fb_putpixel(draw_x + col, draw_y + row, color);
                }
            }
        }
        ttf_free_bitmap(bmp);
    }

    return SHELL_TTF_CELL_W;
}

static void shell_ttf_draw_string_nopresent(const char* s, uint32_t color) {
    if (!s || !ttf_is_initialized()) return;

    int i = 0;
    while (s[i] != '\0') {
        uint32_t cp = shell_utf8_next(s, &i);
        if (cp == 0) break;
        if (cp == '\n') {
            shell_ttf_newline();
            continue;
        }
        if (cp == '\r') continue;

        g_ttf_cursor_x += shell_ttf_draw_glyph(cp, g_ttf_cursor_x, g_ttf_baseline_y, color);
        if (g_ttf_cursor_x > (int)fb_get_width() - SHELL_TTF_CELL_W) {
            shell_ttf_newline();
        }
    }
}

static void shell_ttf_draw_string(const char* s, uint32_t color) {
    if (!s || !ttf_is_initialized()) return;
    shell_ttf_draw_string_nopresent(s, color);
    fb_present();
}

// ------------------------------------------------------------
// Gfx UTF-8 Fallback Helpers
// ------------------------------------------------------------
static void shell_gfx_newline(void) {
    g_gfx_cursor_x = 0;
    g_gfx_cursor_y += 18;
    if (g_gfx_cursor_y > (int)fb_get_height() - 18) {
        fb_clear(0x00000000);
        g_gfx_cursor_x = 0;
        g_gfx_cursor_y = 0;
    }
}

static void shell_gfx_draw_string(const char* s, uint32_t color) {
    if (!s) return;

    char line_buf[256];
    int n = 0;
    int glyph_count = 0;
    int idx = 0;

    while (s[idx] != '\0') {
        int prev_idx = idx;
        uint32_t cp = shell_utf8_next(s, &idx);
        if (cp == 0) break;

        if (cp == '\r') continue;

        if (cp == '\n') {
            if (n > 0) {
                line_buf[n] = '\0';
                gfx_draw_text_utf8(g_gfx_cursor_x, g_gfx_cursor_y, color, line_buf);
                g_gfx_cursor_x += glyph_count * 8;
                n = 0;
                glyph_count = 0;
            }
            shell_gfx_newline();
            continue;
        }

        if (g_gfx_cursor_x + (glyph_count + 1) * 8 > (int)fb_get_width()) {
            if (n > 0) {
                line_buf[n] = '\0';
                gfx_draw_text_utf8(g_gfx_cursor_x, g_gfx_cursor_y, color, line_buf);
                n = 0;
                glyph_count = 0;
            }
            shell_gfx_newline();
        }

        int byte_len = idx - prev_idx;
        if (n + byte_len < (int)sizeof(line_buf) - 1) {
            for (int k = 0; k < byte_len; k++) {
                line_buf[n++] = s[prev_idx + k];
            }
            glyph_count++;
        }
    }

    if (n > 0) {
        line_buf[n] = '\0';
        gfx_draw_text_utf8(g_gfx_cursor_x, g_gfx_cursor_y, color, line_buf);
        g_gfx_cursor_x += glyph_count * 8;
    }

    fb_present();
}

static void shell_enable_gfx_fallback(void) {
    fb_console_set_enabled(false);
    g_ttf_loaded = 0;
    g_use_gfx_fallback = 1;
    g_gfx_cursor_x = 0;
    g_gfx_cursor_y = 0;
    fb_clear(0x00000000);
    fb_present();
}

// ------------------------------------------------------------
// Font Loader (/sys/configs/session.cfg -> systemFont)
// ------------------------------------------------------------
static void shell_load_font_from_config(void) {
    char font_path[128];
    font_path[0] = '\0';

    char* cfg_buf = (char*)kmalloc(1024);
    if (cfg_buf) {
        uint32_t nread = 0;
        if (vfs_read_all("/sys/configs/session.cfg", (uint8_t*)cfg_buf, 1023u, &nread) && nread > 0) {
            cfg_buf[nread] = '\0';
            char* line = cfg_buf;
            while (*line != '\0') {
                while (*line == ' ' || *line == '\t' || *line == '\r') line++;

                if (strncmp(line, "systemFont", 10) == 0) {
                    char* p = line + 10;
                    while (*p == ' ' || *p == '\t' || *p == '=') p++;

                    char* start = p;
                    while (*p != '\0' && *p != '\n' && *p != '\r') p++;
                    while (p > start && (p[-1] == ' ' || p[-1] == '\t')) p--;

                    int len = (int)(p - start);
                    if (len > 0 && len < (int)sizeof(font_path)) {
                        memcpy(font_path, start, (size_t)len);
                        font_path[len] = '\0';
                    }
                    break;
                }

                while (*line != '\0' && *line != '\n') line++;
                if (*line == '\n') line++;
            }
        }
        kfree(cfg_buf);
    }

    if (font_path[0] == '\0') {
        shell_enable_gfx_fallback();
        return;
    }

    vfs_stat_t st;
    if (!vfs_stat(font_path, &st) || st.size == 0) {
        printk("[SHELL-TTF] Font bulunamadi veya bos: %s\n", font_path);
        shell_enable_gfx_fallback();
        return;
    }

    uint8_t* font_data = (uint8_t*)kmalloc(st.size);
    if (!font_data) {
        printk("[SHELL-TTF] Bellek ayrilamadi (%u bayt)\n", (unsigned int)st.size);
        shell_enable_gfx_fallback();
        return;
    }

    uint32_t f_read = 0;
    if (!vfs_read_all(font_path, font_data, st.size, &f_read) || f_read == 0) {
        kfree(font_data);
        printk("[SHELL-TTF] Font okunamadi: %s\n", font_path);
        shell_enable_gfx_fallback();
        return;
    }

    if (ttf_init_from_memory(font_data, (size_t)f_read, 18.0f)) {
        g_ttf_loaded = 1;
        g_use_gfx_fallback = 0;
        g_ttf_cursor_x = SHELL_TTF_LEFT_X;
        g_ttf_baseline_y = SHELL_TTF_TOP_Y;
        printk("[SHELL-TTF] Font yuklendi: %s (%u bayt)\n", font_path, (unsigned int)f_read);
    } else {
        kfree(font_data);
        printk("[SHELL-TTF] Font baslatilamadi: %s\n", font_path);
        shell_enable_gfx_fallback();
    }
}

// ------------------------------------------------------------
// Commands routing
// ------------------------------------------------------------
static void shell_cmd_out(void* u, const char* s) {
    (void)u;
    if (!s) return;
    if (g_ttf_loaded) {
        shell_ttf_draw_string(s, 0x00FFFFFF);
        return;
    }
    if (g_use_gfx_fallback) {
        shell_gfx_draw_string(s, 0x00FFFFFF);
        return;
    }
    printk("%s", s);
    g_dirty = 1;
}

void shell_write_output(const char* s) {
    shell_cmd_out(NULL, s);
}

static void shell_cmd_clear(void* u) {
    (void)u;
    if (g_ttf_loaded) {
        fb_clear(0x00000000);
        g_ttf_cursor_x = SHELL_TTF_LEFT_X;
        g_ttf_baseline_y = SHELL_TTF_TOP_Y;
        fb_present();
        return;
    }
    if (g_use_gfx_fallback) {
        fb_clear(0x00000000);
        g_gfx_cursor_x = 0;
        g_gfx_cursor_y = 16;
        fb_present();
        return;
    }
    fb_console_clear();
    g_dirty = 1;
}

// ------------------------------------------------------------
// Prompt
// ------------------------------------------------------------
void shell_print_prompt(void) {
    user_session_t* session = session_get_current();
    uint32_t current_uid = session ? session->uid : 1;

    const char* active_user = (session && session->username[0]) ? session->username : g_username;
    const char* cwd = vfs_get_cwd();
    const char* home_dir = (session && session->home_dir[0]) ? session->home_dir : "/home/anil";
    int home_len = strlen(home_dir);

    char prompt_buf[192];
    prompt_buf[0] = '\0';
    strncat(prompt_buf, active_user, sizeof(prompt_buf) - 1);
    strncat(prompt_buf, "@", sizeof(prompt_buf) - strlen(prompt_buf) - 1);
    strncat(prompt_buf, g_hostname, sizeof(prompt_buf) - strlen(prompt_buf) - 1);
    strncat(prompt_buf, ":", sizeof(prompt_buf) - strlen(prompt_buf) - 1);

    if (strcmp(cwd, home_dir) == 0 || (strncmp(cwd, home_dir, home_len) == 0 && cwd[home_len] == '\0')) {
        strncat(prompt_buf, "~", sizeof(prompt_buf) - strlen(prompt_buf) - 1);
    } else if (strncmp(cwd, home_dir, home_len) == 0 && cwd[home_len] == '/') {
        if (cwd[home_len + 1] == '\0') {
            strncat(prompt_buf, "~", sizeof(prompt_buf) - strlen(prompt_buf) - 1);
        } else {
            strncat(prompt_buf, "~", sizeof(prompt_buf) - strlen(prompt_buf) - 1);
            strncat(prompt_buf, cwd + home_len, sizeof(prompt_buf) - strlen(prompt_buf) - 1);
        }
    } else {
        strncat(prompt_buf, cwd, sizeof(prompt_buf) - strlen(prompt_buf) - 1);
    }

    strncat(prompt_buf, (current_uid == 0) ? "# " : "$ ", sizeof(prompt_buf) - strlen(prompt_buf) - 1);

    if (g_ttf_loaded) {
        shell_ttf_draw_string(prompt_buf, 0x00FFFFFF);
        return;
    }

    if (g_use_gfx_fallback) {
        shell_gfx_draw_string(prompt_buf, 0x00FFFFFF);
        return;
    }

    fb_console_set_color(0x00FFFFFF, 0x00000000);
    printk("%s", prompt_buf);
    g_dirty = 1;
}

// ------------------------------------------------------------
// Echo helpers
// ------------------------------------------------------------
static inline void echo_char(uint8_t c) {
    if (g_ttf_loaded) {
        int pos = g_len - 1;
        int start_x = g_ttf_cursor_x;
        int start_y = g_ttf_baseline_y;

        if (pos >= 0 && pos < 128) {
            g_char_x[pos] = start_x;
            g_char_y[pos] = start_y;
        }

        g_ttf_cursor_x += shell_ttf_draw_glyph((uint32_t)c, start_x, start_y, 0x00FFFFFF);
        if (g_ttf_cursor_x > (int)fb_get_width() - SHELL_TTF_CELL_W) {
            shell_ttf_newline();
        }
        fb_present();
        return;
    }
    if (g_use_gfx_fallback) {
        if (g_gfx_cursor_x + 8 > (int)fb_get_width()) {
            shell_gfx_newline();
        }
        char buf[2] = { (char)c, '\0' };
        gfx_draw_text_utf8(g_gfx_cursor_x, g_gfx_cursor_y, 0x00FFFFFF, buf);
        g_gfx_cursor_x += 8;
        fb_present();
        return;
    }
    printk("%c", (unsigned char)c);
    g_dirty = 1;
}

static inline void echo_newline(void) {
    if (g_ttf_loaded) {
        shell_ttf_newline();
        fb_present();
        return;
    }
    if (g_use_gfx_fallback) {
        shell_gfx_newline();
        fb_present();
        return;
    }
    printk("\n");
    g_dirty = 1;
}

static inline void echo_backspace(void) {
    if (g_ttf_loaded) {
        int pos = g_len;
        int clear_x = (pos >= 0 && pos < 128) ? g_char_x[pos] : (g_ttf_cursor_x - SHELL_TTF_CELL_W);
        int base_y  = (pos >= 0 && pos < 128) ? g_char_y[pos] : g_ttf_baseline_y;

        if (clear_x < 0) clear_x = 0;

        for (int y = base_y - 24; y < base_y + 14; y++) {
            for (int x = clear_x; x < clear_x + SHELL_TTF_CELL_W + 2; x++) {
                fb_putpixel(x, y, 0x00000000);
            }
        }

        g_ttf_cursor_x = clear_x;
        g_ttf_baseline_y = base_y;
        fb_present();
        return;
    }
    if (g_use_gfx_fallback) {
        if (g_gfx_cursor_x >= 8) {
            g_gfx_cursor_x -= 8;
        }
        for (int y = g_gfx_cursor_y; y < g_gfx_cursor_y + 16; y++) {
            for (int x = g_gfx_cursor_x; x < g_gfx_cursor_x + 8; x++) {
                fb_putpixel(x, y, 0x00000000);
            }
        }
        fb_present();
        return;
    }
    printk("\b \b");
    g_dirty = 1;
}

// ------------------------------------------------------------
// Public setters
// ------------------------------------------------------------
void shell_set_username(const char* u) {
    if (!u) return;
    strncpy(g_username, u, sizeof(g_username) - 1);
    g_username[sizeof(g_username) - 1] = 0;
}

void shell_set_hostname(const char* h) {
    if (!h) return;
    strncpy(g_hostname, h, sizeof(g_hostname) - 1);
    g_hostname[sizeof(g_hostname) - 1] = 0;
}

void shell_set_cwd(const char* p) {
    if (!p) return;
    strncpy(g_cwd, p, sizeof(g_cwd) - 1);
    g_cwd[sizeof(g_cwd) - 1] = 0;
}

// ------------------------------------------------------------
// Lifecycle
// ------------------------------------------------------------
void shell_init(void) {
    commands_set_output(shell_cmd_out, NULL);
    commands_set_clear(shell_cmd_clear, NULL);

    shell_load_font_from_config();

    if (g_ttf_loaded) {
        fb_clear(0x00000000);
        g_ttf_cursor_x = SHELL_TTF_LEFT_X;
        g_ttf_baseline_y = SHELL_TTF_TOP_Y;

        shell_ttf_draw_string_nopresent("KuvixOS Shell V2 Hazir!\nKomutlar icin 'help' yazabilirsiniz.\n\n", 0x00FFFFFF);
        g_len = 0;
        g_line[0] = 0;
        shell_print_prompt();
        g_dirty = 0;
        return;
    }

    if (g_use_gfx_fallback) {
        shell_gfx_draw_string("KuvixOS Shell V2 Hazir!\nKomutlar icin 'help' yazabilirsiniz.\n\n", 0x00FFFFFF);
        g_len = 0;
        g_line[0] = 0;
        shell_print_prompt();
        g_dirty = 0;
        return;
    }

    fb_console_clear();

    printk("KuvixOS Shell V2 Hazir!\n");
    printk("Komutlar icin 'help' yazabilirsiniz.\n\n");

    g_len = 0;
    g_line[0] = 0;

    shell_print_prompt();
    fb_console_flush();
    g_dirty = 0;
}

// ------------------------------------------------------------
// Tick
// ------------------------------------------------------------
void shell_tick(void) {
    if (!g_ttf_loaded && !g_use_gfx_fallback && g_dirty) {
        fb_console_flush();
        g_dirty = 0;
    }
}

// ------------------------------------------------------------
// Input
// ------------------------------------------------------------
void shell_handle_scancode(uint16_t ev) {
    char c = (char)(ev & 0xFF);
    if (!c) return;
    shell_handle_char(c);
}

void shell_handle_char(char c) {
    if (!c) return;

    if (c == '\n' || c == '\r') {
        g_line[g_len] = 0;
        echo_newline();

        if (g_len > 0) {
            char line_copy[128];
            strncpy(line_copy, g_line, sizeof(line_copy) - 1);
            line_copy[sizeof(line_copy) - 1] = '\0';

            char* argv[16];
            int argc = 0;
            char* p = line_copy;

            while (*p != '\0' && argc < 16) {
                while (*p == ' ' || *p == '\t') p++;
                if (*p == '\0') break;

                argv[argc++] = p;

                while (*p != '\0' && *p != ' ' && *p != '\t') p++;
                if (*p != '\0') {
                    *p = '\0';
                    p++;
                }
            }

            if (argc > 0) {
                char bin_path[128];
                int found = 0;
                vfs_stat_t st;

                if (argv[0][0] == '/') {
                    strncpy(bin_path, argv[0], sizeof(bin_path) - 1);
                    bin_path[sizeof(bin_path) - 1] = '\0';

                    if (vfs_stat(bin_path, &st) && st.type == VFS_T_FILE) {
                        found = 1;
                    }
                } else {
                    strncpy(bin_path, "/bin/", sizeof(bin_path) - 1);
                    bin_path[sizeof(bin_path) - 1] = '\0';
                    strncat(bin_path, argv[0], sizeof(bin_path) - strlen(bin_path) - 1);

                    if (vfs_stat(bin_path, &st) && st.type == VFS_T_FILE) {
                        found = 1;
                    } else {
                        strncpy(bin_path, "/usr/bin/", sizeof(bin_path) - 1);
                        bin_path[sizeof(bin_path) - 1] = '\0';
                        strncat(bin_path, argv[0], sizeof(bin_path) - strlen(bin_path) - 1);

                        if (vfs_stat(bin_path, &st) && st.type == VFS_T_FILE) {
                            found = 1;
                        } else {
                            strncpy(bin_path, "/sys/bin/", sizeof(bin_path) - 1);
                            bin_path[sizeof(bin_path) - 1] = '\0';
                            strncat(bin_path, argv[0], sizeof(bin_path) - strlen(bin_path) - 1);

                            if (vfs_stat(bin_path, &st) && st.type == VFS_T_FILE) {
                                found = 1;
                            }
                        }
                    }
                }

                if (found) {
                    load_command_module(bin_path, argc, argv);
                } else {
                    commands_execute(g_line);
                }
            }
        }

        g_len = 0;
        g_line[0] = 0;

        if (session_is_logged_in()) {
            shell_print_prompt();
        }
        return;
    }

    if (c == '\b' || (uint8_t)c == 8 || (uint8_t)c == 127) {
        if (g_len > 0) {
            g_len--;
            g_line[g_len] = 0;
            echo_backspace();
        }
        return;
    }

    uint8_t uc = (uint8_t)c;
    if (uc >= 32) {
        if (g_len < (int)sizeof(g_line) - 1) {
            g_line[g_len++] = (char)uc;
            g_line[g_len] = 0;
            echo_char(uc);
        }
    }
}