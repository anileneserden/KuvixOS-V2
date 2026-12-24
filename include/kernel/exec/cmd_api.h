#ifndef CMD_API_H
#define CMD_API_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    char     name[16];       /* sda, sdb... */
    char     transport[16];  /* ata, usb-msc */
    char     model[32];      /* QEMU HARDDISK vb. */
    uint32_t sector_size;
    uint64_t sector_count;
} cmd_block_dev_t;

typedef struct {
    void (*print)(const char* str);
    char (*get_key)(void);
    int  (*read_file)(const char* path, char* buffer, uint32_t max_size);
    int  (*read_dir)(const char* path, char* buffer, uint32_t max_size);
    int  (*write_file)(const char* path, const char* buffer, uint32_t size);
    int  (*get_file_size)(const char* path);
    int  (*get_driver_value)(const char* driver_name, const char* key, char* out_buf, uint32_t max_size);
    int  (*load_driver)(const char* name, const char* filepath);
    int  (*get_cwd)(char* buffer, uint32_t max_size);
    int  (*set_cwd)(const char* path);
    void (*clear)(void);
    int  (*mkdir)(const char* path);
    int  (*rmdir)(const char* path);
    int  (*list_block_devs)(cmd_block_dev_t* out_devs, uint32_t max_devs);
} CmdAPI;

#endif