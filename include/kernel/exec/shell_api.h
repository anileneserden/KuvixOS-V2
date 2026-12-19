#ifndef KVX_SHELL_API_H
#define KVX_SHELL_API_H

#include <stddef.h>
#include <stdint.h>

#define KVX_SHELL_ABI_VERSION 1U

#ifdef __cplusplus
extern "C" {
#endif

typedef struct shell_api {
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
    int  (*exec_cmd)(int argc, char** argv);
    void (*exit_shell)(int code);
} shell_api_t;

typedef void (*shell_entry_t)(shell_api_t* api);

#ifdef __cplusplus
}
#endif

#endif /* KVX_SHELL_API_H */