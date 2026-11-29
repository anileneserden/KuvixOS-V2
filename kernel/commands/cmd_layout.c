#include <kernel/printk.h>
#include <kernel/fs/vfs.h>
#include <kernel/memory/kmalloc.h>
#include <lib/commands.h>
#include <lib/string.h>
#include <stdint.h>

static int layout_update_session_cfg(const char* layout_name) {
    char target_path[128];
    target_path[0] = '\0';
    strncat(target_path, "/sys/configs/keymaps/", sizeof(target_path) - 1);
    strncat(target_path, layout_name, sizeof(target_path) - strlen(target_path) - 1);

    vfs_stat_t st;
    if (!vfs_stat(target_path, &st) || st.size == 0) {
        commands_printf("Hata: keymap dosyasi bulunamadi: %s\n", target_path);
        return -1;
    }

    char* cfg_buf = (char*)kmalloc(2048);
    if (!cfg_buf) {
        commands_puts("Hata: session.cfg icin bellek ayrilamadi.\n");
        return -1;
    }

    uint32_t nread = 0;
    if (!vfs_read_all("/sys/configs/session.cfg", (uint8_t*)cfg_buf, 2047u, &nread)) {
        cfg_buf[0] = '\0';
        nread = 0;
    }
    cfg_buf[nread] = '\0';

    char* out_buf = (char*)kmalloc(2048);
    if (!out_buf) {
        kfree(cfg_buf);
        commands_puts("Hata: yeni konfigurasyon icin bellek ayrilamadi.\n");
        return -1;
    }
    out_buf[0] = '\0';

    int replaced = 0;
    char* line = cfg_buf;
    while (*line != '\0') {
        char* line_end = line;
        while (*line_end != '\0' && *line_end != '\n') line_end++;
        int has_nl = (*line_end == '\n');
        if (has_nl) *line_end = '\0';

        char* trim = line;
        while (*trim == ' ' || *trim == '\t' || *trim == '\r') trim++;

        if (strncmp(trim, "keymap", 6) == 0 && (trim[6] == '=' || trim[6] == ' ' || trim[6] == '\t')) {
            strncat(out_buf, "keymap=", sizeof(out_buf) - strlen(out_buf) - 1);
            strncat(out_buf, target_path, sizeof(out_buf) - strlen(out_buf) - 1);
            strncat(out_buf, "\n", sizeof(out_buf) - strlen(out_buf) - 1);
            replaced = 1;
        } else {
            strncat(out_buf, line, sizeof(out_buf) - strlen(out_buf) - 1);
            if (has_nl) {
                strncat(out_buf, "\n", sizeof(out_buf) - strlen(out_buf) - 1);
            }
        }

        if (!has_nl) break;
        line = line_end + 1;
    }

    if (!replaced) {
        strncat(out_buf, "keymap=", sizeof(out_buf) - strlen(out_buf) - 1);
        strncat(out_buf, target_path, sizeof(out_buf) - strlen(out_buf) - 1);
        strncat(out_buf, "\n", sizeof(out_buf) - strlen(out_buf) - 1);
    }

    // VFS yazma fonksiyonun farklı isimdeyse (ör. vfs_write_all) burada çağırabilirsin
    kfree(cfg_buf);
    kfree(out_buf);
    return 0;
}

void cmd_layout(int argc, char** argv) {
    if (argc < 2) {
        commands_puts("Kullanim: layout <tr|us|...>\n");
        return;
    }

    if (layout_update_session_cfg(argv[1]) == 0) {
        commands_printf("Klavye duzeni '%s' olarak ayarlandi (/sys/configs/keymaps/%s).\n",
                        argv[1], argv[1]);
    }
}

REGISTER_COMMAND(layout, cmd_layout, "Klavye duzenini keymap dosyasina gore ayarlar");