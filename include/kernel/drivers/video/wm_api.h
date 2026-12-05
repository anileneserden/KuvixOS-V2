#ifndef WM_API_H
#define WM_API_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#pragma pack(push, 1)

typedef struct {
    int x;
    int y;
    uint8_t left_button;
    uint8_t right_button;
    uint8_t middle_button;
} wm_mouse_state_t;

typedef struct {
    int close_button_hover;
    int close_button_click;

    int maximize_button_hover;
    int maximize_button_click;

    int minimize_button_hover;
    int minimize_button_click;

    uint32_t close_button_bg;
    uint32_t close_button_hover_bg;

    uint32_t maximize_button_bg;
    uint32_t maximize_button_hover_bg;

    uint32_t minimize_button_bg;
    uint32_t minimize_button_hover_bg;
} wm_titlebar_state_t;

typedef struct {
    int screen_width;
    int screen_height;

    wm_titlebar_state_t titlebar;

    // Masaüstü -> WM pencere yönetimi çağrısı
    int (*add_window)(int x, int y, int w, int h, const char* title);

    // WM -> Çekirdek / Masaüstü çizim ve ekran komutları
    void (*draw_rect)(int x, int y, int w, int h, uint32_t color);
    void (*draw_text)(int x, int y, const char* text, uint32_t color);
    void (*put_pixel)(int x, int y, uint32_t color);
    void (*update_display)(void);

    // WM -> Çekirdek / Masaüstü girdi ve durum sorguları
    void (*get_mouse)(wm_mouse_state_t* state);
    char (*get_key)(void);
    void (*get_titlebar_name)(char* out_buf, int max_len);
    void (*log)(const char* msg);
    void (*close_wm)(void);
} WM_API;

#pragma pack(pop)

#ifdef __cplusplus
}
#endif

#endif // WM_API_H