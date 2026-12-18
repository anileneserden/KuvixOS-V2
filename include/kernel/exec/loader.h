#ifndef LOADER_H
#define LOADER_H

#include <stdint.h>
#include <kernel/exec/kdf.h>

// --- FONKSİYON PROTOTİPLERİ ---
void load_desktop_module(const char* filepath);
void load_login_module(const char* filepath);
void load_driver_module(const char* filepath);
void load_command_module(const char* filepath, int argc, char** argv);
void load_user_module(const char* filepath);
void load_shell_module(const char* filepath);
void* getDriverFunction(const char* driver_name, const char* function_name);
void load_autostart_drivers(const char* cfg_path);
void load_autostart_desktop(const char* cfg_path);

#endif