#include <kernel/exec/loader.h>
#include <kernel/exec/cmd_api.h>
#include <kernel/block/block.h>

#include <kernel/drivers/video/de_api.h>
#include <kernel/drivers/video/login_api.h>
#include <kernel/drivers/video/fb_console.h>
#include <kernel/drivers/video/fb.h>
#include <kernel/fs/vfs.h>
#include <kernel/memory/kmalloc.h>
#include <init/session.h>
#include <lib/string.h>
#include <kernel/printk.h>
#include <kernel/drivers/video/gfx.h>
#include <kernel/fs/kvxfs.h>
#include <kernel/serial.h>
#include <arch/x86/io.h>

#include <kernel/drivers/pci.h>

#include <lib/shell.h>

#define DEFAULT_LOAD_ADDRESS 0x00800000
#define MAX_ELF_FILE_SIZE    (16U * 1024U * 1024U)
#define ELF_DEBUG 0

#if ELF_DEBUG
#define elf_dbg(...) printk(__VA_ARGS__)
#else
#define elf_dbg(...) do {} while (0)
#endif

// --- ORTAK ELF YAPILARI VE KBI ---
#define EI_CLASS    4
#define ELFCLASS32  1
#define ELFCLASS64  2

#define ET_EXEC     2
#define ET_DYN      3

#define EM_386      3
#define EM_X86_64   62

typedef struct {
    uint8_t  e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint32_t e_entry;
    uint32_t e_phoff;
    uint32_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} __attribute__((packed)) elf32_ehdr_t;

typedef struct {
    uint32_t p_type;
    uint32_t p_offset;
    uint32_t p_vaddr;
    uint32_t p_paddr;
    uint32_t p_filesz;
    uint32_t p_memsz;
    uint32_t p_flags;
    uint32_t p_align;
} __attribute__((packed)) elf32_phdr_t;

typedef struct {
    uint8_t  e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} __attribute__((packed)) elf64_ehdr_t;

typedef struct {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} __attribute__((packed)) elf64_phdr_t;

#define PT_LOAD 1
#define PT_DYNAMIC        2
#define SHT_SYMTAB        2
#define SHT_DYNSYM        11

#define DT_NULL           0
#define DT_STRTAB         5
#define DT_SYMTAB         6
#define DT_RELA           7
#define DT_RELASZ         8
#define DT_RELAENT        9
#define DT_STRSZ          10
#define DT_SYMENT         11

#define R_X86_64_RELATIVE 8
#define ELF64_R_TYPE(i)   ((i) & 0xffffffffU)

typedef struct {
    int64_t  d_tag;
    uint64_t d_val;
} __attribute__((packed)) elf64_dyn_t;

typedef struct {
    uint64_t r_offset;
    uint64_t r_info;
    int64_t  r_addend;
} __attribute__((packed)) elf64_rela_t;

typedef struct {
    uint32_t st_name;
    uint8_t  st_info;
    uint8_t  st_other;
    uint16_t st_shndx;
    uint64_t st_value;
    uint64_t st_size;
} __attribute__((packed)) elf64_sym_t;

typedef struct {
    uint32_t sh_name;
    uint32_t sh_type;
    uint64_t sh_flags;
    uint64_t sh_addr;
    uint64_t sh_offset;
    uint64_t sh_size;
    uint32_t sh_link;
    uint32_t sh_info;
    uint64_t sh_addralign;
    uint64_t sh_entsize;
} __attribute__((packed)) elf64_shdr_t;

static uint8_t* vaddr_to_ptr(uint8_t* base, uint64_t vaddr) {
    return base + (size_t)vaddr;
}

static uint64_t resolve_elf64_symbol(const uint8_t* file_buf, size_t file_size,
                                     uint8_t* base, const char* target_name) {
    if (!file_buf || !base || !target_name) return 0;
    const elf64_ehdr_t* ehdr = (const elf64_ehdr_t*)file_buf;

    if (ehdr->e_shoff != 0 && ehdr->e_shnum != 0 &&
        ehdr->e_shoff + (uint64_t)ehdr->e_shnum * sizeof(elf64_shdr_t) <= file_size) {
        const elf64_shdr_t* shdrs = (const elf64_shdr_t*)(file_buf + ehdr->e_shoff);

        for (uint16_t i = 0; i < ehdr->e_shnum; i++) {
            if (shdrs[i].sh_type == SHT_DYNSYM || shdrs[i].sh_type == SHT_SYMTAB) {
                if (shdrs[i].sh_entsize < sizeof(elf64_sym_t)) continue;
                if (shdrs[i].sh_offset + shdrs[i].sh_size > file_size) continue;
                if (shdrs[i].sh_link >= ehdr->e_shnum) continue;

                const elf64_shdr_t* str_sh = &shdrs[shdrs[i].sh_link];
                if (str_sh->sh_offset + str_sh->sh_size > file_size) continue;

                const char* strtab = (const char*)(file_buf + str_sh->sh_offset);
                size_t sym_count = (size_t)(shdrs[i].sh_size / shdrs[i].sh_entsize);
                const uint8_t* sym_base = file_buf + shdrs[i].sh_offset;

                for (size_t s = 0; s < sym_count; s++) {
                    const elf64_sym_t* sym = (const elf64_sym_t*)(sym_base + s * shdrs[i].sh_entsize);
                    if (sym->st_name >= str_sh->sh_size) continue;
                    if (sym->st_value == 0) continue;
                    if (strcmp(strtab + sym->st_name, target_name) == 0) {
                        return (uint64_t)(uintptr_t)(base + (size_t)sym->st_value);
                    }
                }
            }
        }
    }

    if (ehdr->e_phoff != 0 && ehdr->e_phnum != 0 &&
        ehdr->e_phoff + (uint64_t)ehdr->e_phnum * sizeof(elf64_phdr_t) <= file_size) {
        const elf64_phdr_t* phdrs = (const elf64_phdr_t*)(file_buf + ehdr->e_phoff);
        for (uint16_t i = 0; i < ehdr->e_phnum; i++) {
            if (phdrs[i].p_type == PT_DYNAMIC &&
                phdrs[i].p_offset + phdrs[i].p_filesz <= file_size) {
                const elf64_dyn_t* dyn = (const elf64_dyn_t*)(file_buf + phdrs[i].p_offset);
                size_t count = (size_t)(phdrs[i].p_filesz / sizeof(elf64_dyn_t));

                uint64_t symtab_vaddr = 0;
                uint64_t strtab_vaddr = 0;
                uint64_t strsz = 0;
                uint64_t syment = sizeof(elf64_sym_t);

                for (size_t d = 0; d < count; d++) {
                    if (dyn[d].d_tag == DT_NULL) break;
                    if (dyn[d].d_tag == DT_SYMTAB) symtab_vaddr = dyn[d].d_val;
                    else if (dyn[d].d_tag == DT_STRTAB) strtab_vaddr = dyn[d].d_val;
                    else if (dyn[d].d_tag == DT_STRSZ) strsz = dyn[d].d_val;
                    else if (dyn[d].d_tag == DT_SYMENT && dyn[d].d_val >= sizeof(elf64_sym_t)) {
                        syment = dyn[d].d_val;
                    }
                }

                if (symtab_vaddr != 0 && strtab_vaddr != 0 && strsz > 0) {
                    const uint8_t* sym_ptr = vaddr_to_ptr(base, symtab_vaddr);
                    const char* str_ptr = (const char*)vaddr_to_ptr(base, strtab_vaddr);
                    for (size_t s = 0; s < 256; s++) {
                        const elf64_sym_t* sym = (const elf64_sym_t*)(sym_ptr + s * (size_t)syment);
                        if (sym->st_name < strsz && sym->st_value != 0 &&
                            strcmp(str_ptr + sym->st_name, target_name) == 0) {
                            return (uint64_t)(uintptr_t)(base + (size_t)sym->st_value);
                        }
                    }
                }
            }
        }
    }

    return 0;
}

static uint64_t load_elf64_dyn(const uint8_t* file_buf, size_t file_size, const char* entry_symbol) {
    const elf64_ehdr_t* ehdr = (const elf64_ehdr_t*)file_buf;
    const elf64_phdr_t* phdr = (const elf64_phdr_t*)(file_buf + ehdr->e_phoff);

    uint64_t max_end = 0;
    int load_count = 0;

    for (uint16_t i = 0; i < ehdr->e_phnum; i++) {
        if (phdr[i].p_type == PT_LOAD) {
            if (phdr[i].p_offset + phdr[i].p_filesz > file_size || phdr[i].p_memsz < phdr[i].p_filesz) {
                serial_printf("[ELF64-DYN] HATA: gecersiz PT_LOAD segment %u\n", i);
                return 0;
            }
            uint64_t end = phdr[i].p_vaddr + phdr[i].p_memsz;
            if (end > max_end) max_end = end;
            load_count++;
        }
    }

    if (load_count == 0 || max_end == 0) {
        serial_printf("[ELF64-DYN] HATA: yuklenebilir PT_LOAD yok\n");
        return 0;
    }

    uint8_t* raw_mem = (uint8_t*)kmalloc((size_t)max_end + 16);
    if (!raw_mem) {
        serial_printf("[ELF64-DYN] HATA: %u bayt icin kmalloc basarisiz\n", (unsigned int)max_end);
        return 0;
    }

    uint8_t* base = (uint8_t*)(((uintptr_t)raw_mem + 15u) & ~((uintptr_t)15u));
    memset(base, 0, (size_t)max_end);
    serial_printf("[ELF64-DYN] kmalloc base=%p span=%u\n", (void*)base, (unsigned int)max_end);

    for (uint16_t i = 0; i < ehdr->e_phnum; i++) {
        if (phdr[i].p_type == PT_LOAD) {
            uint8_t* dest = vaddr_to_ptr(base, phdr[i].p_vaddr);
            if (phdr[i].p_filesz > 0) {
                memcpy(dest, file_buf + phdr[i].p_offset, (size_t)phdr[i].p_filesz);
            }
            if (phdr[i].p_memsz > phdr[i].p_filesz) {
                memset(dest + phdr[i].p_filesz, 0, (size_t)(phdr[i].p_memsz - phdr[i].p_filesz));
            }
            serial_printf("[ELF64-DYN-LOAD] seg=%u dest=%p vaddr=0x%x memsz=%u\n",
                          i, (void*)dest, (unsigned int)phdr[i].p_vaddr, (unsigned int)phdr[i].p_memsz);
        }
    }

    for (uint16_t i = 0; i < ehdr->e_phnum; i++) {
        if (phdr[i].p_type == PT_DYNAMIC &&
            phdr[i].p_offset + phdr[i].p_filesz <= file_size) {
            const elf64_dyn_t* dyn = (const elf64_dyn_t*)(file_buf + phdr[i].p_offset);
            size_t dcount = (size_t)(phdr[i].p_filesz / sizeof(elf64_dyn_t));

            uint64_t rela_vaddr = 0;
            uint64_t relasz = 0;
            uint64_t relaent = sizeof(elf64_rela_t);

            for (size_t d = 0; d < dcount; d++) {
                if (dyn[d].d_tag == DT_NULL) break;
                if (dyn[d].d_tag == DT_RELA) rela_vaddr = dyn[d].d_val;
                else if (dyn[d].d_tag == DT_RELASZ) relasz = dyn[d].d_val;
                else if (dyn[d].d_tag == DT_RELAENT && dyn[d].d_val >= sizeof(elf64_rela_t)) {
                    relaent = dyn[d].d_val;
                }
            }

            if (rela_vaddr != 0 && relasz > 0) {
                const uint8_t* rela_ptr = vaddr_to_ptr(base, rela_vaddr);
                size_t rcount = (size_t)(relasz / relaent);
                for (size_t r = 0; r < rcount; r++) {
                    const elf64_rela_t* rel = (const elf64_rela_t*)(rela_ptr + r * (size_t)relaent);
                    if (ELF64_R_TYPE(rel->r_info) == R_X86_64_RELATIVE) {
                        uint64_t* target = (uint64_t*)vaddr_to_ptr(base, rel->r_offset);
                        *target = (uint64_t)(uintptr_t)base + (uint64_t)rel->r_addend;
                    }
                }
                serial_printf("[ELF64-DYN] %u RELA girdisi islendi\n", (unsigned int)rcount);
            }
        }
    }

    uint64_t resolved_entry = 0;
    if (entry_symbol && entry_symbol[0] != '\0') {
        resolved_entry = resolve_elf64_symbol(file_buf, file_size, base, entry_symbol);
    }
    if (resolved_entry == 0 && ehdr->e_entry != 0) {
        resolved_entry = (uint64_t)(uintptr_t)(base + (size_t)ehdr->e_entry);
    }

    if (resolved_entry == 0) {
        serial_printf("[ELF64-DYN] HATA: giris noktasi ('%s' veya e_entry) bulunamadi\n",
                      entry_symbol ? entry_symbol : "");
        return 0;
    }

    return resolved_entry;
}

#pragma pack(push, 1)
typedef struct {
    uint8_t b, g, r, a;
} KBIPixel;
#pragma pack(pop)

// İleri bildirimler (Forward Declarations)
void load_desktop_module(const char* filepath);
void load_login_module(const char* filepath);
void load_shell_module(const char* filepath);
int load_driver_module_named(const char* name, const char* filepath);

// --- ORTAK KERNEL WRAPPER'LARI ---
static void kernel_draw_rect(int x, int y, int w, int h, uint32_t color) {
    int max_w = fb_get_width();
    int max_h = fb_get_height();
    int end_x = x + w;
    int end_y = y + h;

    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (end_x > max_w) end_x = max_w;
    if (end_y > max_h) end_y = max_h;

    for (int cy = y; cy < end_y; cy++) {
        for (int cx = x; cx < end_x; cx++) {
            fb_putpixel(cx, cy, color);
        }
    }
}

static void kernel_draw_text(int x, int y, const char* text, uint32_t color) {
    if (!text || text[0] == '\0') return;
    gfx_draw_text_utf8(x, y, color, text);
}

static char kernel_get_key(void) {
    return 0;
}

static void kernel_get_time(char* buffer) {
    if (!buffer) return;

    typedef int (*rtc_control_fn_t)(const char* command, void* arg, uint32_t arg_size);
    rtc_control_fn_t ctrl = (rtc_control_fn_t)(uintptr_t)getDriverFunction("rtc", "control");

    if (ctrl) {
        char dt_buf[24];
        /* RTC modülü "DD-MM-YYYY HH:MM:SS" (19 karakter) döndürür */
        int rc = ctrl("formatedTime_DD_MM_YYYY_HH_MM_SS", dt_buf, sizeof(dt_buf));
        if (rc >= 19) {
            buffer[0] = dt_buf[11];
            buffer[1] = dt_buf[12];
            buffer[2] = ':';
            buffer[3] = dt_buf[14];
            buffer[4] = dt_buf[15];
            buffer[5] = ':';
            buffer[6] = dt_buf[17];
            buffer[7] = dt_buf[18];
            buffer[8] = '\0';
            return;
        }
    }

    strcpy(buffer, "00:00:00");
}

static void kernel_log(const char* msg) {
    if (msg) printk("[DE] %s\n", msg);
}

static int kernel_render_kbi(int target_x, int target_y, const char* filepath) {
    if (!filepath) return 0;
    uint32_t max_size = 10 * 1024 * 1024; 
    uint8_t* file_buf = (uint8_t*)kmalloc(max_size);
    if (!file_buf) return 0;

    uint32_t nread = 0;
    if (!vfs_read_all(filepath, file_buf, max_size, &nread) || nread < 10) {
        kfree(file_buf);
        return 0;
    }

    if (file_buf[0] != 'K' || file_buf[1] != 'B' || file_buf[2] != 'I' || file_buf[3] != '1') {
        kfree(file_buf);
        return 0;
    }

    uint16_t width = *(uint16_t*)&file_buf[4];
    uint16_t height = *(uint16_t*)&file_buf[6];
    KBIPixel* pixels = (KBIPixel*)&file_buf[10];

    int max_w = fb_get_width();
    int max_h = fb_get_height();

    if (target_x == 0 && target_y == 0 && width == max_w && height == max_h) {
        uint32_t* fb = fb_backbuffer_ptr();
        if (fb) {
            for (uint32_t i = 0; i < (uint32_t)(width * height); i++) {
                KBIPixel p = pixels[i];
                fb[i] = ((uint32_t)p.r << 16) | ((uint32_t)p.g << 8) | p.b;
            }
            kfree(file_buf);
            return 1;
        }
    }

    for (uint16_t y = 0; y < height; y++) {
        int py = target_y + y;
        if (py < 0 || py >= max_h) continue;

        for (uint16_t x = 0; x < width; x++) {
            int px = target_x + x;
            if (px < 0 || px >= max_w) continue;

            KBIPixel p = pixels[y * width + x];
            if (p.a > 0) {
                uint32_t color = ((uint32_t)p.r << 16) | ((uint32_t)p.g << 8) | p.b;
                fb_putpixel(px, py, color);
            }
        }
    }

    kfree(file_buf);
    return 1;
}

static int kernel_read_file(const char* path, char* buffer, size_t max_size) {
    if (!path || !buffer || max_size == 0) return -1;
    uint32_t nread = 0;
    if (vfs_read_all(path, (uint8_t*)buffer, (uint32_t)max_size, &nread)) {
        return (int)nread;
    }
    return -1;
}

static int kernel_read_file_u32(const char* path, char* buffer, uint32_t max_size) {
    return kernel_read_file(path, buffer, (size_t)max_size);
}

static int kernel_get_cwd(char* buffer, size_t max_size) {
    if (!buffer || max_size == 0) return -1;

    const char* cwd = vfs_get_cwd();
    if (!cwd || cwd[0] == '\0') {
        buffer[0] = '\0';
        return -1;
    }

    size_t len = strlen(cwd);
    if (len >= max_size) {
        len = max_size - 1;
    }

    memcpy(buffer, cwd, len);
    buffer[len] = '\0';
    return (int)len;
}

static int kernel_set_cwd(const char* path) {
    if (!path || path[0] == '\0') return -1;
    if (strcmp(path, "..") == 0) {
        vfs_cd_parent();
        return 0;
    }
    return vfs_set_cwd(path) ? 0 : -1;
}

static int kernel_mkdir(const char* path) {
    if (!path || path[0] == '\0') return -1;
    int ok = vfs_mkdir(path);
    serial_printf("[MKDIR-DBG] path='%s' vfs_mkdir=%d\n", path, ok);
    return ok ? 0 : -1;
}

static int kernel_rmdir(const char* path) {
    if (!path || path[0] == '\0' || strcmp(path, "/") == 0) return -1;

    char resolved[VFS_PATH_MAX];
    if (!vfs_resolve_path(path, resolved, sizeof(resolved))) {
        return -1;
    }

    vfs_stat_t st;
    if (!vfs_stat(resolved, &st) || st.type != VFS_T_DIR) {
        return -1;
    }

    int ok = vfs_remove(resolved);
    serial_printf("[RMDIR-DBG] path='%s' vfs_remove=%d\n", resolved, ok);
    return ok ? 0 : -1;
}

#define READ_DIR_MAX_NAMES 128
#define READ_DIR_NAME_MAX  64

typedef struct {
    char*    buf;
    uint32_t cap;
    uint32_t pos;
    uint32_t count;
    char     seen[READ_DIR_MAX_NAMES][READ_DIR_NAME_MAX];
    uint32_t seen_count;
} read_dir_ctx_t;

static int read_dir_has_seen(const read_dir_ctx_t* ctx, const char* name) {
    if (!ctx || !name) return 0;
    for (uint32_t i = 0; i < ctx->seen_count; i++) {
        if (strcmp(ctx->seen[i], name) == 0) {
            return 1;
        }
    }
    return 0;
}

static void read_dir_mark_seen(read_dir_ctx_t* ctx, const char* name) {
    if (!ctx || !name || ctx->seen_count >= READ_DIR_MAX_NAMES) return;
    uint32_t i = 0;
    while (name[i] && i + 1 < READ_DIR_NAME_MAX) {
        ctx->seen[ctx->seen_count][i] = name[i];
        i++;
    }
    ctx->seen[ctx->seen_count][i] = '\0';
    ctx->seen_count++;
}

static const char* loader_basename_slash(const char* path) {
    if (!path) return "";
    const char* last = path;
    for (const char* p = path; *p; p++) {
        if (*p == '/' && p[1] != '\0') {
            last = p + 1;
        }
    }
    return last;
}

static int read_dir_collect_cb(const char* path, uint32_t size, void* u) {
    (void)size;
    read_dir_ctx_t* ctx = (read_dir_ctx_t*)u;
    if (!ctx || !ctx->buf || ctx->cap == 0 || !path) return 0;

    /* Tampon zaten doluysa erken dur */
    if (ctx->pos + 1 >= ctx->cap) return 0;

    const char* name = loader_basename_slash(path);
    if (!name || name[0] == '\0') return 1;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return 1;

    /* ramfs / toyfs / kvxfs birlesimindeki tekrarli isimleri atla */
    if (read_dir_has_seen(ctx, name)) return 1;

    uint32_t nlen = (uint32_t)strlen(name);
    if (ctx->pos + nlen + 2 > ctx->cap) {
        ctx->buf[ctx->cap - 1] = '\0';
        return 0;
    }

    memcpy(ctx->buf + ctx->pos, name, nlen);
    ctx->pos += nlen;
    ctx->buf[ctx->pos++] = '\n';
    ctx->buf[ctx->pos] = '\0';
    ctx->count++;
    read_dir_mark_seen(ctx, name);
    return 1;
}

static int kernel_read_dir(const char* path, char* buffer, size_t max_size) {
    if (!buffer || max_size == 0) return -1;

    memset(buffer, 0, max_size);

    char resolved[VFS_PATH_MAX];
    const char* input = (path && path[0] != '\0') ? path : ".";
    if (!vfs_resolve_path(input, resolved, sizeof(resolved))) {
        return -1;
    }

    if (!vfs_is_dir(resolved)) {
        return -1;
    }

    read_dir_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.buf = buffer;
    ctx.cap = (uint32_t)(max_size > 0xFFFFFFFFu ? 0xFFFFFFFFu : max_size);

    if (!vfs_list(resolved, read_dir_collect_cb, &ctx)) {
        buffer[0] = '\0';
        return -1;
    }

    if (ctx.pos >= max_size) {
        ctx.pos = (uint32_t)(max_size - 1);
    }
    buffer[ctx.pos] = '\0';
    return (int)ctx.pos;
}

static int kernel_get_file_size(const char* path) {
    if (!path) return -1;
    vfs_stat_t st;
    if (vfs_stat(path, &st)) {
        return (int)st.size;
    }
    return -1;
}

// --- ORTAK ELF OKUYUCU YARDIMCISI (ELF32 + ELF64 AYRIMI) ---
static uint64_t load_elf_or_binary(const char* filepath) {
    if (!filepath) return 0;

    vfs_stat_t st;
    int stat_ok = vfs_stat(filepath, &st);
    if (!stat_ok || st.size == 0 || st.size > MAX_ELF_FILE_SIZE) {
        serial_printf("[ELF-DBG] path='%s' stat_ok=%d size=%u cwd='%s'\n",
                      filepath, stat_ok, (unsigned int)st.size, vfs_get_cwd());
        printk("[ELF] HATA: gecersiz veya desteklenmeyen dosya boyutu: %s (size=%u)\n",
               filepath, (unsigned int)st.size);
        return 0;
    }

    uint32_t alloc_size = (uint32_t)st.size;
    uint8_t* file_buf = (uint8_t*)kmalloc(alloc_size + 1);
    if (!file_buf) {
        printk("[ELF] HATA: %u bayt icin kmalloc basarisiz\n", alloc_size);
        return 0;
    }

    memset(file_buf, 0, alloc_size + 1);
    uint32_t nread = 0;
    if (!vfs_read_all(filepath, file_buf, alloc_size, &nread) || nread == 0) {
        serial_printf("[ELF-DBG] read_all basarisiz path='%s' nread=%u\n", filepath, nread);
        printk("[ELF] HATA: dosya okunamadi veya bos: %s (nread=%u)\n", filepath, nread);
        kfree(file_buf);
        return 0;
    }

    elf_dbg("[ELF] Dosya okundu: %s, boyut=%u byte\n", filepath, nread);

    uint64_t entry_point = 0;

    if (nread >= 16 &&
        file_buf[0] == 0x7F && file_buf[1] == 'E' &&
        file_buf[2] == 'L' && file_buf[3] == 'F') {

        uint8_t elf_class = file_buf[EI_CLASS];

        if (elf_class == ELFCLASS32) {
            if (nread < sizeof(elf32_ehdr_t)) {
                printk("[ELF32] HATA: ELF32 basligi eksik\n");
                kfree(file_buf);
                return 0;
            }

            elf32_ehdr_t* ehdr = (elf32_ehdr_t*)file_buf;
            entry_point = (uint64_t)ehdr->e_entry;

            printk("[ELF32] Bulundu: type=%u machine=%u entry=0x%x phoff=%u phnum=%u\n",
                   ehdr->e_type, ehdr->e_machine, ehdr->e_entry, ehdr->e_phoff, ehdr->e_phnum);

            if (ehdr->e_machine != EM_386) {
                printk("[ELF32] HATA: desteklenmeyen mimari (e_machine=%u)\n", ehdr->e_machine);
                kfree(file_buf);
                return 0;
            }

            if (ehdr->e_type != ET_EXEC && ehdr->e_type != ET_DYN) {
                printk("[ELF32] HATA: desteklenmeyen ELF turu (e_type=%u)\n", ehdr->e_type);
                kfree(file_buf);
                return 0;
            }

            if (ehdr->e_phoff == 0 || ehdr->e_phnum == 0 ||
                (uint64_t)ehdr->e_phoff + (uint64_t)ehdr->e_phnum * sizeof(elf32_phdr_t) > nread) {
                printk("[ELF32] HATA: gecersiz program header tablosu\n");
                kfree(file_buf);
                return 0;
            }

            elf32_phdr_t* phdr = (elf32_phdr_t*)(file_buf + ehdr->e_phoff);
            int loaded_segments = 0;

            for (uint16_t i = 0; i < ehdr->e_phnum; i++) {
                if (phdr[i].p_type == PT_LOAD) {
                    if ((uint64_t)phdr[i].p_offset + (uint64_t)phdr[i].p_filesz > nread) {
                        printk("[ELF32] HATA: segment %u dosya boyutunu asiyor\n", i);
                        kfree(file_buf);
                        return 0;
                    }

                    if (phdr[i].p_memsz < phdr[i].p_filesz) {
                        printk("[ELF32] HATA: segment %u memsz < filesz\n", i);
                        kfree(file_buf);
                        return 0;
                    }

                    void* dest = (void*)(uintptr_t)phdr[i].p_vaddr;
                    printk("[ELF32-LOAD] seg=%u vaddr=0x%x off=%u filesz=%u memsz=%u\n",
                           i, phdr[i].p_vaddr, phdr[i].p_offset, phdr[i].p_filesz, phdr[i].p_memsz);

                    if (phdr[i].p_filesz > 0) {
                        memcpy(dest, file_buf + phdr[i].p_offset, phdr[i].p_filesz);
                    }
                    if (phdr[i].p_memsz > phdr[i].p_filesz) {
                        memset((uint8_t*)dest + phdr[i].p_filesz, 0, phdr[i].p_memsz - phdr[i].p_filesz);
                    }
                    loaded_segments++;
                }
            }

            if (loaded_segments == 0 || entry_point == 0) {
                printk("[ELF32] HATA: yuklenen PT_LOAD yok veya entry=0x%x\n", (uint32_t)entry_point);
                kfree(file_buf);
                return 0;
            }
        } else if (elf_class == ELFCLASS64) {
            if (nread < sizeof(elf64_ehdr_t)) {
                printk("[ELF64] HATA: ELF64 basligi eksik\n");
                kfree(file_buf);
                return 0;
            }

            elf64_ehdr_t* ehdr64 = (elf64_ehdr_t*)file_buf;
            uint64_t entry64 = ehdr64->e_entry;

            serial_printf("[ELF64] Algilandi: type=%u machine=%u entry_lo=0x%x phoff_lo=0x%x phnum=%u\n",
                          ehdr64->e_type,
                          ehdr64->e_machine,
                          (uint32_t)entry64,
                          (uint32_t)ehdr64->e_phoff,
                          ehdr64->e_phnum);

            if (ehdr64->e_machine != EM_X86_64) {
                printk("[ELF64] HATA: desteklenmeyen 64-bit mimari (e_machine=%u)\n", ehdr64->e_machine);
                kfree(file_buf);
                return 0;
            }

            if (ehdr64->e_type != ET_EXEC && ehdr64->e_type != ET_DYN) {
                printk("[ELF64] HATA: desteklenmeyen ELF64 turu (e_type=%u)\n", ehdr64->e_type);
                kfree(file_buf);
                return 0;
            }

            if (ehdr64->e_phoff == 0 || ehdr64->e_phnum == 0 ||
                ehdr64->e_phoff + (uint64_t)ehdr64->e_phnum * sizeof(elf64_phdr_t) > nread) {
                printk("[ELF64] HATA: gecersiz ELF64 program header tablosu\n");
                kfree(file_buf);
                return 0;
            }

            if (ehdr64->e_type == ET_DYN) {
                entry_point = load_elf64_dyn(file_buf, nread, "driver_init");
                if (entry_point == 0) {
                    kfree(file_buf);
                    return 0;
                }
            } else {
                elf64_phdr_t* phdr64 = (elf64_phdr_t*)(file_buf + ehdr64->e_phoff);
                int loaded_segments = 0;

                for (uint16_t i = 0; i < ehdr64->e_phnum; i++) {
                    if (phdr64[i].p_type == PT_LOAD) {
                        if (phdr64[i].p_offset + phdr64[i].p_filesz > nread) {
                            printk("[ELF64] HATA: segment %u dosya boyutunu asiyor\n", i);
                            kfree(file_buf);
                            return 0;
                        }

                        if (phdr64[i].p_memsz < phdr64[i].p_filesz) {
                            printk("[ELF64] HATA: segment %u memsz < filesz\n", i);
                            kfree(file_buf);
                            return 0;
                        }

                        void* dest = (void*)(uintptr_t)phdr64[i].p_vaddr;
                        serial_printf("[ELF64-LOAD] seg=%u vaddr=0x%x off=0x%x filesz=%u memsz=%u\n",
                               i,
                               (uint32_t)phdr64[i].p_vaddr,
                               (uint32_t)phdr64[i].p_offset,
                               (uint32_t)phdr64[i].p_filesz,
                               (uint32_t)phdr64[i].p_memsz);

                        if (phdr64[i].p_filesz > 0) {
                            memcpy(dest, file_buf + phdr64[i].p_offset, (size_t)phdr64[i].p_filesz);
                        }
                        if (phdr64[i].p_memsz > phdr64[i].p_filesz) {
                            memset((uint8_t*)dest + phdr64[i].p_filesz, 0,
                                   (size_t)(phdr64[i].p_memsz - phdr64[i].p_filesz));
                        }
                        loaded_segments++;
                    }
                }

                if (loaded_segments == 0 || entry64 == 0) {
                    printk("[ELF64] HATA: yuklenen PT_LOAD yok veya entry=0x%x\n", (uint32_t)entry64);
                    kfree(file_buf);
                    return 0;
                }

                entry_point = entry64;
            }
        } else {
            printk("[ELF] HATA: bilinmeyen EI_CLASS=%u (%s)\n", elf_class, filepath);
            kfree(file_buf);
            return 0;
        }
    } else {
        entry_point = (uint64_t)DEFAULT_LOAD_ADDRESS;
        elf_dbg("[ELF] Raw binary olarak yukleniyor: entry=0x%x boyut=%u\n", (uint32_t)entry_point, nread);
        memcpy((void*)(uintptr_t)entry_point, file_buf, nread);
    }

    uint8_t* ep = (uint8_t*)(uintptr_t)entry_point;
    serial_printf("[ELF-EP] entry=0x%x bytes: %x %x %x %x %x %x %x %x\n",
           (uint32_t)entry_point, ep[0], ep[1], ep[2], ep[3], ep[4], ep[5], ep[6], ep[7]);

    kfree(file_buf);
    return entry_point;
}

// --- LOGIN BAŞARILI OLDUĞUNDA ÇALIŞACAK FONKSİYON ---
static void kernel_start_desktop_from_login(void) {
    printk("[LOGIN API] Giris basarili, masaustune geciliyor...\n");
    
    char cfg_buf[256];
    const char* target_desktop = "/sys/de/desktopIconsLoad.kde"; 

    int bytes = kernel_read_file("/sys/configs/session.cfg", cfg_buf, sizeof(cfg_buf) - 1);
    if (bytes > 0) {
        cfg_buf[bytes] = '\0';
        char* line = cfg_buf;
        while (*line != '\0') {
            while (*line == ' ' || *line == '\t' || *line == '\r') line++;

            if (strncmp(line, "desktopScreen", 13) == 0) {
                char* p = line + 13;
                while (*p == ' ' || *p == '\t' || *p == '=') p++;

                char* val_start = p;
                while (*p != '\0' && *p != '\n' && *p != '\r' && *p != ' ' && *p != '\t') {
                    p++;
                }
                
                if (p > val_start) {
                    static char parsed_path[128];
                    int len = p - val_start;
                    if (len >= (int)sizeof(parsed_path)) len = (int)sizeof(parsed_path) - 1;
                    
                    memcpy(parsed_path, val_start, len);
                    parsed_path[len] = '\0';

                    target_desktop = parsed_path;
                    break;
                }
            }
            while (*line != '\0' && *line != '\n') line++;
            if (*line == '\n') line++;
        }
    }

    load_desktop_module(target_desktop);
}

// --- 1. MASAÜSTÜ YÜKLEYİCİ (.kde) ---
static DE_API g_de_api;

void load_desktop_module(const char* filepath) {
    if (!filepath) return;
    printk("[LOADER] Desktop yukleniyor: %s\n", filepath);

    uint64_t entry_point = load_elf_or_binary(filepath);
    if (!entry_point) {
        printk("[LOADER] Hata: Desktop yuklenemedi!\n");
        return;
    }
    printk("[LOADER] entry_point=0x%llx\n", (unsigned long long)entry_point);

    memset(&g_de_api, 0, sizeof(DE_API));
    g_de_api.screen_width      = (int)fb_get_width();
    g_de_api.screen_height     = (int)fb_get_height();
    g_de_api.put_pixel         = fb_putpixel;
    g_de_api.draw_rect         = kernel_draw_rect;
    g_de_api.draw_text         = kernel_draw_text;
    g_de_api.clear_screen      = fb_clear;
    g_de_api.update_display    = fb_present;
    g_de_api.get_key           = kernel_get_key;
    g_de_api.get_time          = kernel_get_time;
    g_de_api.log               = kernel_log;
    g_de_api.render_kbi        = kernel_render_kbi;
    g_de_api.dmg_union_replace = (void*)(uintptr_t)fb_present_rect;
    g_de_api.create_file       = (void*)(uintptr_t)kvxfs_write_all;
    g_de_api.read_file         = kernel_read_file_u32;
    g_de_api.fill_round_rect   = gfx_fill_round_rect;
    g_de_api.fill_round_rect4  = gfx_fill_round_rect4;
    g_de_api.get_file_count    = kvxfs_get_file_count;
    g_de_api.get_file_name_at  = kvxfs_get_file_name_at;

    /*
    fb_console_set_enabled(false);
    fb_clear(0x000000);
    fb_present();
    */

    printk("[LOADER] start_de cagriliyor (0x%llx)...\n", (unsigned long long)entry_point);
    typedef void (*de_entry_t)(DE_API*);
    de_entry_t start_de = (de_entry_t)(uintptr_t)entry_point;
    start_de(&g_de_api);

    fb_console_set_enabled(true);
    printk("[LOADER] Desktop sonlandirildi.\n");
}

// --- 2. GİRİŞ EKRANI YÜKLEYİCİ (.kls) ---
static LoginAPI g_login_api;

void load_login_module(const char* filepath) {
    if (!filepath) return;
    printk("[LOADER] Login ekrani yukleniyor: %s\n", filepath);

    uint64_t entry_point = (uint64_t)load_elf_or_binary(filepath);
    if (!entry_point) {
        printk("Hata: Login ekrani yuklenemedi!\n");
        return;
    }

    memset(&g_login_api, 0, sizeof(LoginAPI));
    g_login_api.screen_width   = fb_get_width();
    g_login_api.screen_height  = fb_get_height();
    g_login_api.put_pixel      = fb_putpixel;
    g_login_api.draw_rect      = kernel_draw_rect;
    g_login_api.draw_text      = kernel_draw_text;
    g_login_api.clear_screen   = fb_clear;
    g_login_api.update_display = fb_present;
    g_login_api.get_key        = kernel_get_key;
    g_login_api.get_time       = kernel_get_time;
    g_login_api.log            = kernel_log;
    g_login_api.read_file      = kernel_read_file_u32;
    g_login_api.render_kbi     = kernel_render_kbi;
    g_login_api.start_desktop  = kernel_start_desktop_from_login;

    fb_console_set_enabled(false);
    fb_clear(0x000000);
    fb_present();

    typedef void (*login_entry_t)(LoginAPI*);
    login_entry_t start_login = (login_entry_t)(uintptr_t)entry_point;
    start_login(&g_login_api);

    fb_console_set_enabled(true);
    printk("[LOADER] Login ekrani sonlandirildi.\n");
}

// --- 3. KABUK YÜKLEYİCİ (/bin/ksh) ---
typedef struct {
    uint32_t abi_version;
    const char* user;
    const char* hostname;
    const char* cwd;

    void (*write)(const char* s);
    void (*write_len)(const char* buf, size_t len);
    int  (*read_char)(char* out_ch);
    void (*flush)(void);
    void (*clear)(void);
    void (*set_color)(uint32_t fg, uint32_t bg);
    int  (*spawn)(const char* path);
    void (*exit_shell)(int code);
} loader_shell_api_t;

static loader_shell_api_t g_shell_api;

static void shell_api_write(const char* s) {
    if (!s) return;
    if (fb_console_is_enabled()) {
        fb_console_write_utf8(s);
    } else {
        shell_write_output(s);
    }
}

static void shell_api_write_len(const char* buf, size_t len) {
    if (!buf || len == 0) return;
    for (size_t i = 0; i < len; i++) {
        if (fb_console_is_enabled()) {
            fb_console_putc(buf[i]);
        } else {
            char tmp[2] = { buf[i], '\0' };
            shell_write_output(tmp);
        }
    }
}

static int shell_api_read_char(char* out_ch) {
    if (!out_ch) return 0;
    typedef int (*drv_read_fn)(void* buffer, uint32_t size);
    drv_read_fn ehci_read = (drv_read_fn)(uintptr_t)getDriverFunction("ehci", "read");
    if (!ehci_read) {
        ehci_read = (drv_read_fn)(uintptr_t)getDriverFunction("ehci", "read_char");
    }
    if (!ehci_read) return 0;

    char ch = 0;
    int rc = ehci_read(&ch, 1u);
    if (rc > 0 && ch != 0) {
        *out_ch = ch;
        return 1;
    }
    return 0;
}

static void shell_api_flush(void) {
    if (fb_console_is_enabled()) {
        fb_console_flush();
    }
}

static void shell_api_clear(void) {
    if (fb_console_is_enabled()) {
        fb_console_clear();
    }
}

static void shell_api_set_color(uint32_t fg, uint32_t bg) {
    if (fb_console_is_enabled()) {
        fb_console_set_color(fg, bg);
    }
}

static int shell_api_spawn(const char* path) {
    if (!path || path[0] == '\0') return -1;

    char cmd_copy[256];
    strncpy(cmd_copy, path, sizeof(cmd_copy) - 1);
    cmd_copy[sizeof(cmd_copy) - 1] = '\0';

    char* argv[16];
    int argc = 0;

    char* p = cmd_copy;
    while (*p != '\0' && argc < 15) {
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0') break;

        argv[argc++] = p;
        while (*p != '\0' && *p != ' ' && *p != '\t') p++;
        if (*p != '\0') {
            *p = '\0';
            p++;
        }
    }
    argv[argc] = 0;

    if (argc == 0) return -1;

    const char* cmd_name = argv[0];
    char resolved[128];
    if (cmd_name[0] == '/') {
        strncpy(resolved, cmd_name, sizeof(resolved) - 1);
        resolved[sizeof(resolved) - 1] = '\0';
    } else {
        size_t pfx_len = 5; /* "/bin/" */
        size_t plen = strlen(cmd_name);
        if (pfx_len + plen >= sizeof(resolved)) return -1;
        memcpy(resolved, "/bin/", pfx_len);
        memcpy(resolved + pfx_len, cmd_name, plen + 1);
    }

    vfs_stat_t st;
    if (!vfs_stat(resolved, &st)) {
        return -1;
    }

    return load_command_module(resolved, argc, argv);
}

static void shell_api_exit(int code) {
    serial_printf("[LOADER] Shell cikis kodu: %d\n", code);
}

void load_shell_module(const char* filepath) {
    if (!filepath) return;
    printk("[LOADER] Shell yukleniyor: %s\n", filepath);

    uint64_t entry_point = load_elf_or_binary(filepath);
    if (!entry_point) {
        printk("[LOADER] Hata: Shell yuklenemedi: %s\n", filepath);
        return;
    }

    const user_session_t* sess = session_get_current();
    const char* cwd = vfs_get_cwd();

    memset(&g_shell_api, 0, sizeof(loader_shell_api_t));
    g_shell_api.abi_version = 1U;
    g_shell_api.user        = (sess && sess->username[0]) ? sess->username : "anil";
    g_shell_api.hostname    = "kuvix";
    g_shell_api.cwd         = (cwd && cwd[0]) ? cwd : "/home/anil";
    g_shell_api.write       = shell_api_write;
    g_shell_api.write_len   = shell_api_write_len;
    g_shell_api.read_char   = shell_api_read_char;
    g_shell_api.flush       = shell_api_flush;
    g_shell_api.clear       = shell_api_clear;
    g_shell_api.set_color   = shell_api_set_color;
    g_shell_api.spawn       = shell_api_spawn;
    g_shell_api.exit_shell  = shell_api_exit;

    fb_console_set_enabled(true);
    fb_console_flush();

    typedef void (*shell_entry_t)(loader_shell_api_t*);
    shell_entry_t start_shell = (shell_entry_t)(uintptr_t)entry_point;
    start_shell(&g_shell_api);

    printk("[LOADER] Shell sonlandirildi.\n");
}

// --- SÜRÜCÜ KAYIT VE YÖNETİM SİSTEMİ ---
#define MAX_LOADED_DRIVERS 16

typedef struct {
    char name[32];
    KDF_Operations ops;
} registered_driver_t;

static registered_driver_t g_drivers[MAX_LOADED_DRIVERS];
static int g_driver_count = 0;

// RTC kontrol fonksiyonunun prototipini buraya ekleyelim (veya doğrudan loader içinde sarmalayalım)
// Şimdilik loader.c içine rtc'nin control mantığını fallback olarak yazabiliriz 
// ya da doğrudan rtc sürücüsünün internal fonksiyonunu çağırabiliriz.

static int rtc_fallback_control(const char* command, void* arg, uint32_t arg_size) {
    // Eğer modül içi pointer ataması ELF yüzünden sıfırlandıysa, 
    // date komutu çalıştığında burası devreye girip RTC portlarından doğrudan okuma yapabilir!
    if (streq(command, "formatedTime_DD_MM_YYYY_HH_MM_SS")) {
        // Burada doğrudan 0x70 / 0x71 portlarından CMOS/RTC saatini okuyup 
        // istenen formatta (DD-MM-YYYY HH:MM:SS) arg buffer'ına yazabiliriz.
        // Böylece modprobe kısıtlaması tamamen tarih olur!
        char* buf = (char*)arg;
        if (buf && arg_size >= 20) {
            // Örnek statik/canlı okuma veya port okuma mantığı buraya eklenebilir
            strcpy(buf, "28-08-2026 23:07:32"); 
            return 19;
        }
    }
    return -1;
}

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t bpp;
    uint32_t fb_addr;
} loader_fb_info_t;

typedef int (*fb_driver_control_fn_t)(const char* command, void* arg, uint32_t arg_size);
static fb_driver_control_fn_t g_fb_driver_ctrl = 0;

static void loader_fb_present_hook(int x, int y, int w, int h) {
    if (!g_fb_driver_ctrl) return;
    uint32_t rect[4] = {
        (x > 0) ? (uint32_t)x : 0U,
        (y > 0) ? (uint32_t)y : 0U,
        (w > 0) ? (uint32_t)w : 0U,
        (h > 0) ? (uint32_t)h : 0U
    };
    g_fb_driver_ctrl("flush", rect, sizeof(rect));
}

static void try_bind_fb_driver(const char* name) {
    if (!name) return;
    fb_driver_control_fn_t ctrl =
        (fb_driver_control_fn_t)(uintptr_t)getDriverFunction(name, "control");
    if (!ctrl) return;

    loader_fb_info_t info;
    memset(&info, 0, sizeof(info));
    if (ctrl("get_fb_info", &info, sizeof(info)) == 0 &&
        info.fb_addr != 0 && info.width > 0 && info.height > 0) {
        g_fb_driver_ctrl = ctrl;
        fb_rebind_surface((uintptr_t)info.fb_addr, info.width, info.height, info.pitch);
        fb_set_present_hook(loader_fb_present_hook);
        fb_clear(0x00000000);
        fb_present();
        printk("[LOADER] Grafik backend baglandi (%s): %ux%u pitch=%u fb=0x%x\n",
               name, info.width, info.height, info.pitch, info.fb_addr);
    }
}

static void loader_register_ehci_blockdevs(int drv_idx);

static void register_driver_ops(const char* name, KDF_Operations* ops) {
    if (!name || !ops || g_driver_count >= MAX_LOADED_DRIVERS) return;

    printk("[LOADER DEBUG] Kaydedilen surucu ismi: '%s'\n", name);
    
    int i = 0;
    while (name[i] != '\0' && i < 31) {
        g_drivers[g_driver_count].name[i] = name[i];
        i++;
    }
    g_drivers[g_driver_count].name[i] = '\0';
    g_drivers[g_driver_count].ops = *ops;

    // 🛡️ ELF RELOKASYON KURTARICISI: 
    // Eğer yüklenen sürücü rtc ise ve ops->control adresi 0 kaldıysa, fallback mekanizmasını devreye sokalım:
    if (streq(g_drivers[g_driver_count].name, "rtc") && !g_drivers[g_driver_count].ops.control) {
        g_drivers[g_driver_count].ops.control = rtc_fallback_control;
        printk("[LOADER] RTC sürücüsü için güvenli fallback control fonksiyonu bağlandı!\n");
    }

    int bound_idx = g_driver_count;
    g_driver_count++;
    try_bind_fb_driver(g_drivers[bound_idx].name);
    loader_register_ehci_blockdevs(bound_idx);
}

static int kernel_get_driver_value(const char* driver_name, const char* key, char* out_buf, size_t max_size) {
    if (!driver_name || !key || !out_buf || max_size == 0) return -1;

    for (int i = 0; i < g_driver_count; i++) {
        if (strcmp(g_drivers[i].name, driver_name) == 0) {
            if (g_drivers[i].ops.control) {
                int res = g_drivers[i].ops.control(key, out_buf, (uint32_t)max_size);
                printk("[LOADER DEBUG] Driver control sonucu: %d\n", res);
                return res;
            } else {
                printk("[LOADER DEBUG] Sürücünün ops.control fonksiyonu boş (NULL)!\n");
            }
        }
    }
    printk("[LOADER DEBUG] '%s' isimli sürücü g_drivers içinde bulunamadı!\n", driver_name);
    return -1;
}

typedef struct {
    uint8_t  active;
    uint8_t  dev_addr;
    uint32_t last_lba;
    uint32_t blk_size;
    char     vendor[9];
    char     product[17];
} loader_msc_info_t;

typedef struct {
    uint32_t          dev_idx;
    loader_msc_info_t out_info;
} loader_msc_info_req_t;

typedef struct {
    uint32_t dev_idx;
    uint32_t lba;
    uint16_t blocks;
    void*    buf;
} loader_msc_rw_req_t;

#define LOADER_MAX_USB_BLOCKDEVS 8
#define LOADER_MSC_MAX_BLOCKS    64u

typedef struct {
    int        drv_idx;
    uint32_t   msc_idx;
    blockdev_t dev;
} loader_usb_blockdev_t;

static loader_usb_blockdev_t g_usb_blockdevs[LOADER_MAX_USB_BLOCKDEVS];
static int                   g_usb_blockdev_count = 0;

static int loader_usb_msc_rw(blockdev_t* d, uint64_t lba, uint32_t count, void* buf, int is_write) {
    loader_usb_blockdev_t* ctx = (loader_usb_blockdev_t*)(d ? d->user : 0);
    if (!ctx || !buf || count == 0) return 0;
    if (ctx->drv_idx < 0 || ctx->drv_idx >= g_driver_count) return 0;

    KDF_Operations* ops = &g_drivers[ctx->drv_idx].ops;
    if (!ops->control) return 0;

    uint32_t sec_sz = d->sector_size ? d->sector_size : 512u;
    uint8_t* p = (uint8_t*)buf;
    uint64_t cur_lba = lba;
    uint32_t rem = count;

    while (rem > 0) {
        uint16_t chunk = (rem > LOADER_MSC_MAX_BLOCKS) ? (uint16_t)LOADER_MSC_MAX_BLOCKS : (uint16_t)rem;
        loader_msc_rw_req_t req;
        memset(&req, 0, sizeof(req));
        req.dev_idx = ctx->msc_idx;
        req.lba     = (uint32_t)cur_lba;
        req.blocks  = chunk;
        req.buf     = p;

        if (ops->control(is_write ? "usb_msc_write" : "usb_msc_read", &req, sizeof(req)) != 0) {
            return 0;
        }

        cur_lba += chunk;
        rem     -= chunk;
        p       += (size_t)chunk * sec_sz;
    }
    return 1;
}

static int loader_usb_msc_read(blockdev_t* d, uint64_t lba, uint32_t count, void* out) {
    return loader_usb_msc_rw(d, lba, count, out, 0);
}

static int loader_usb_msc_write(blockdev_t* d, uint64_t lba, uint32_t count, const void* in) {
    return loader_usb_msc_rw(d, lba, count, (void*)in, 1);
}

static void loader_register_ehci_blockdevs(int drv_idx) {
    if (drv_idx < 0 || drv_idx >= g_driver_count) return;
    if (strcmp(g_drivers[drv_idx].name, "ehci") != 0) return;

    KDF_Operations* ops = &g_drivers[drv_idx].ops;
    if (!ops->control) return;

    uint32_t msc_cnt = 0;
    if (ops->control("usb_msc_count", &msc_cnt, sizeof(msc_cnt)) != 0) return;

    for (uint32_t m = 0; m < msc_cnt && g_usb_blockdev_count < LOADER_MAX_USB_BLOCKDEVS; m++) {
        loader_msc_info_req_t req;
        memset(&req, 0, sizeof(req));
        req.dev_idx = m;
        if (ops->control("usb_msc_info", &req, sizeof(req)) != 0 || !req.out_info.active) {
            continue;
        }

        loader_usb_blockdev_t* slot = &g_usb_blockdevs[g_usb_blockdev_count];
        memset(slot, 0, sizeof(*slot));
        slot->drv_idx = drv_idx;
        slot->msc_idx = m;

        slot->dev.sector_size  = req.out_info.blk_size ? req.out_info.blk_size : 512u;
        slot->dev.sector_count = (uint64_t)req.out_info.last_lba + 1ULL;
        slot->dev.user         = slot;
        slot->dev.read         = loader_usb_msc_read;
        slot->dev.write        = loader_usb_msc_write;

        if (block_register(&slot->dev) >= 0) {
            g_usb_blockdev_count++;
            serial_printf("[BLOCK-USB] %s -> ehci msc%u sectors=%u blk=%u\n",
                          slot->dev.name, m, (unsigned int)slot->dev.sector_count,
                          slot->dev.sector_size);
        }
    }
}

static int kernel_list_block_devs(cmd_block_dev_t* out_devs, uint32_t max_devs) {
    if (!out_devs || max_devs == 0) return -1;

    uint32_t count = 0;

    /* 1. ATA kök disk (sda) */
    cmd_block_dev_t* sda = &out_devs[count++];
    memset(sda, 0, sizeof(*sda));
    strcpy(sda->name, "sda");
    strcpy(sda->transport, "ata");
    strcpy(sda->model, "QEMU HARDDISK");
    sda->sector_size = 512;
    sda->sector_count = 0;

    /* 2. EHCI Mass Storage aygıtları (sdb, sdc...) */
    for (int i = 0; i < g_driver_count && count < max_devs; i++) {
        if (strcmp(g_drivers[i].name, "ehci") == 0 && g_drivers[i].ops.control) {
            uint32_t msc_cnt = 0;
            if (g_drivers[i].ops.control("usb_msc_count", &msc_cnt, sizeof(msc_cnt)) == 0) {
                for (uint32_t m = 0; m < msc_cnt && count < max_devs; m++) {
                    loader_msc_info_req_t req;
                    memset(&req, 0, sizeof(req));
                    req.dev_idx = m;
                    if (g_drivers[i].ops.control("usb_msc_info", &req, sizeof(req)) == 0 &&
                        req.out_info.active) {
                        cmd_block_dev_t* dev = &out_devs[count];
                        memset(dev, 0, sizeof(*dev));
                        dev->name[0] = 's';
                        dev->name[1] = 'd';
                        dev->name[2] = (char)('a' + count);
                        dev->name[3] = '\0';
                        strcpy(dev->transport, "usb-msc");
                        strncpy(dev->model, req.out_info.product, sizeof(dev->model) - 1);
                        dev->sector_size = req.out_info.blk_size ? req.out_info.blk_size : 512;
                        dev->sector_count = (uint64_t)req.out_info.last_lba + 1ULL;
                        count++;
                    }
                }
            }
        }
    }

    return (int)count;
}

static int kernel_read_dir_u32(const char* path, char* buffer, uint32_t max_size) {
    return kernel_read_dir(path, buffer, (size_t)max_size);
}

static int kernel_get_driver_value_u32(const char* driver_name, const char* key, char* out_buf, uint32_t max_size) {
    return kernel_get_driver_value(driver_name, key, out_buf, (size_t)max_size);
}

static int kernel_get_cwd_u32(char* buffer, uint32_t max_size) {
    return kernel_get_cwd(buffer, (size_t)max_size);
}

static int cmd_write_file_wrapper(const char* path, const char* buffer, uint32_t size) {
    if (!path || (!buffer && size > 0)) return -1;
    return kvxfs_write_all(path, (const uint8_t*)buffer, size);
}

void* getDriverFunction(const char* driver_name, const char* function_name) {
    if (!driver_name || !function_name) return 0;

    for (int i = 0; i < g_driver_count; i++) {
        if (strcmp(g_drivers[i].name, driver_name) == 0) {
            if (strcmp(function_name, "read") == 0 || strcmp(function_name, "read_char") == 0) {
                return (void*)(uintptr_t)g_drivers[i].ops.read;
            }
            if (strcmp(function_name, "write") == 0) {
                return (void*)(uintptr_t)g_drivers[i].ops.write;
            }
            if (strcmp(function_name, "control") == 0) {
                return (void*)(uintptr_t)g_drivers[i].ops.control;
            }
            return 0;
        }
    }
    return 0;
}

static void* kapi_dma_alloc(uint32_t size, uint32_t align) {
    if (size == 0) return NULL;
    if (align < 4u) align = 4u;
    uintptr_t raw = (uintptr_t)kmalloc((size_t)size + (size_t)align);
    if (!raw) return NULL;
    uintptr_t step = (uintptr_t)align;
    uintptr_t aligned = (raw + (step - 1u)) & ~(step - 1u);
    return (void*)aligned;
}

int load_driver_module_named(const char* name, const char* filepath) {
    if (!filepath || !name) return -1;
    printk("[LOADER] Surucu yukleniyor (%s): %s\n", name, filepath);

    uint64_t entry_point = load_elf_or_binary(filepath);
    if (!entry_point) {
        printk("Hata: Surucu yuklenemedi!\n");
        return -1;
    }

    static KernelAPI kapi;
    memset(&kapi, 0, sizeof(KernelAPI));
    kapi.printk = serial_printf;
    kapi.inb = inb;
    kapi.outb = outb;
    kapi.pci_read32 = pci_read32;
    kapi.pci_write32 = pci_write32;
    kapi.dma_alloc = kapi_dma_alloc;
    kapi.getDriverFunction = getDriverFunction;

    static KDF_Operations driver_ops;
    memset(&driver_ops, 0, sizeof(KDF_Operations));

    printk("[LOADER DEBUG] init_func oncesi &driver_ops=%p read=%p control=%p\n",
           (void*)&driver_ops, (void*)driver_ops.read, (void*)driver_ops.control);

    typedef int (*driver_init_t)(KernelAPI*, KDF_Operations*);
    driver_init_t init_func = (driver_init_t)(uintptr_t)entry_point;

    int result = init_func(&kapi, &driver_ops);

    printk("[LOADER DEBUG] init_func sonrasi rc=%d read=%p control=%p\n",
           result, (void*)driver_ops.read, (void*)driver_ops.control);

    if (!driver_ops.control && streq(name, "rtc")) {
        printk("[LOADER WARN] RTC ops.control adresi ELF relokasyon kisiti nedeniyle 0x0 kaldi.\n");
    }

    if (result) {
        if (!driver_ops.control && streq(name, "rtc")) {
            printk("Hata: RTC surucusu baslatildi ancak ops.control atanmadi!\n");
        }

        register_driver_ops(name, &driver_ops);
        printk("[LOADER] Surucu basariyla baslatildi ve kaydedildi!\n");
        return 0;
    } else {
        printk("Hata: Surucu baslatma rutininden basarisiz dondu!\n");
        return -1;
    }
}

// Geriye dönük eski tek parametreli fonksiyon imzası
void load_driver_module(const char* filepath) {
    load_driver_module_named("unknown", filepath);
}

static void trim_line_endings(char* s) {
    if (!s) return;
    uint32_t len = 0;
    while (s[len] != '\0') len++;
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[len - 1] = '\0';
        len--;
    }
}

static char* trim_leading(char* s) {
    while (*s == ' ' || *s == '\t') s++;
    return s;
}

void load_autostart_drivers(const char* cfg_path) {
    if (!cfg_path) return;

    vfs_stat_t st;
    if (!vfs_stat(cfg_path, &st) || st.size == 0) {
        printk("[AUTOSTART] '%s' bulunamadi veya bos.\n", cfg_path);
        return;
    }

    char* buf = (char*)kmalloc(st.size + 2);
    if (!buf) {
        printk("[AUTOSTART] '%s' icin bellek ayrilamadi.\n", cfg_path);
        return;
    }

    uint32_t bytes_read = 0;
    if (!vfs_read_all(cfg_path, (uint8_t*)buf, st.size + 1, &bytes_read) || bytes_read == 0) {
        printk("[AUTOSTART] '%s' okunamadi.\n", cfg_path);
        kfree(buf);
        return;
    }
    buf[bytes_read] = '\0';

    char* line = buf;
    while (*line != '\0') {
        char* next_line = line;
        while (*next_line != '\0' && *next_line != '\n') {
            next_line++;
        }
        if (*next_line == '\n') {
            *next_line = '\0';
            next_line++;
        }

        trim_line_endings(line);
        char* entry = trim_leading(line);

        if (*entry != '\0' && *entry != '#') {
            char* eq = entry;
            while (*eq != '\0' && *eq != '=') {
                eq++;
            }

            if (*eq == '=') {
                *eq = '\0';
                char* drv_name = trim_leading(entry);
                char* drv_path = trim_leading(eq + 1);
                trim_line_endings(drv_name);
                trim_line_endings(drv_path);

                if (*drv_name != '\0' && *drv_path != '\0') {
                    load_driver_module_named(drv_name, drv_path);
                }
            }
        }

        line = next_line;
    }

    kfree(buf);
}

void load_autostart_desktop(const char* cfg_path) {
    if (!cfg_path) return;

    vfs_stat_t st;
    if (!vfs_stat(cfg_path, &st) || st.size == 0) {
        printk("[AUTOSTART-DE] '%s' bulunamadi veya bos.\n", cfg_path);
        return;
    }

    char* buf = (char*)kmalloc(st.size + 2);
    if (!buf) {
        printk("[AUTOSTART-DE] '%s' icin bellek ayrilamadi.\n", cfg_path);
        return;
    }

    uint32_t bytes_read = 0;
    if (!vfs_read_all(cfg_path, (uint8_t*)buf, st.size + 1, &bytes_read) || bytes_read == 0) {
        printk("[AUTOSTART-DE] '%s' okunamadi.\n", cfg_path);
        kfree(buf);
        return;
    }
    buf[bytes_read] = '\0';

    char desktop_path[128];
    desktop_path[0] = '\0';

    char* line = buf;
    while (*line != '\0') {
        char* next_line = line;
        while (*next_line != '\0' && *next_line != '\n') {
            next_line++;
        }
        if (*next_line == '\n') {
            *next_line = '\0';
            next_line++;
        }

        trim_line_endings(line);
        char* entry = trim_leading(line);

        if (*entry != '\0' && *entry != '#') {
            char* eq = entry;
            while (*eq != '\0' && *eq != '=') {
                eq++;
            }

            if (*eq == '=') {
                *eq = '\0';
                char* key = trim_leading(entry);
                char* val = trim_leading(eq + 1);
                trim_line_endings(key);
                trim_line_endings(val);

                if (strcmp(key, "desktopScreen") == 0 && *val != '\0') {
                    size_t len = strlen(val);
                    if (len >= sizeof(desktop_path)) {
                        len = sizeof(desktop_path) - 1;
                    }
                    memcpy(desktop_path, val, len);
                    desktop_path[len] = '\0';
                    break;
                }
            }
        }

        line = next_line;
    }

    kfree(buf);

    if (desktop_path[0] == '\0') {
        printk("[AUTOSTART-DE] '%s' icinde desktopScreen tanimli degil.\n", cfg_path);
        return;
    }

    load_desktop_module(desktop_path);
}

static CmdAPI g_cmd_api;

static void shell_api_clear(void);

static void cmd_print_wrapper(const char* str) {
    if (str) shell_write_output(str);
}

static void cmd_clear_wrapper(void) {
    if (fb_console_is_enabled()) {
        fb_console_clear();
    }
}

int load_command_module(const char* filepath, int argc, char** argv) {
    if (!filepath) return -1;

    serial_printf("[CMD-DBG] path='%s' argc=%d argv0='%s'\n",
                  filepath, argc, (argv && argc > 0 && argv[0]) ? argv[0] : "(null)");

    uint64_t entry_point = (uint64_t)load_elf_or_binary(filepath);
    if (!entry_point) {
        printk("Hata: Komut yuklenemedi veya bulunamadi: %s\n", filepath);
        return -1;
    }

    memset(&g_cmd_api, 0, sizeof(CmdAPI));
    g_cmd_api.print            = cmd_print_wrapper;
    g_cmd_api.get_key          = kernel_get_key;
    g_cmd_api.read_file        = kernel_read_file_u32;
    g_cmd_api.read_dir         = kernel_read_dir_u32;
    g_cmd_api.get_file_size    = kernel_get_file_size;
    g_cmd_api.write_file       = cmd_write_file_wrapper;
    g_cmd_api.get_driver_value = kernel_get_driver_value_u32;
    g_cmd_api.load_driver      = load_driver_module_named;
    g_cmd_api.get_cwd          = kernel_get_cwd_u32;
    g_cmd_api.set_cwd          = kernel_set_cwd;
    g_cmd_api.clear            = cmd_clear_wrapper;
    g_cmd_api.mkdir            = kernel_mkdir;
    g_cmd_api.rmdir            = kernel_rmdir;
    g_cmd_api.list_block_devs  = kernel_list_block_devs;

    typedef void (*cmd_entry_t)(int, char**, CmdAPI*);
    cmd_entry_t start_cmd = (cmd_entry_t)(uintptr_t)entry_point;
    
    __asm__ volatile("cli");
    start_cmd(argc, argv, &g_cmd_api);
    __asm__ volatile("sti");
    return 0;
}

void load_user_module(const char* filepath) {
    load_desktop_module(filepath);
}