#ifndef TATER_STORAGE_H
#define TATER_STORAGE_H
#include "catalog.h"
#include "launch.h"

enum {
    HIDE_PICKS = 1u << 0,
    HIDE_AIR = 1u << 1,
    HIDE_PUBLIC = 1u << 2,
    HIDE_TUBE = 1u << 3,
    HIDE_MUSIC = 1u << 4,
    HIDE_GAMES = 1u << 5,
    HIDE_PC_LINK = 1u << 6,
};

typedef struct {
    char address[24], token[65];
    unsigned color, sound, hidden;
    bool setup, ftp_disabled;
    unsigned display, install_drive; // 0 = Auto, 1/2/3 = E:/F:/G:
} Settings;
extern Settings prefs;
bool save_settings(void);
bool save_display_settings(unsigned display);
bool save_ftp_settings(bool enabled);
void read_settings(void);
void scan_installed(void);
void scan_manifest(void);
bool mount_game_drive(char drive);
const char *launch_pc(void);
const char *launch_shortcut(const char *path, const char *title);
const char *launch_rom(const Game *game, const char *system, const char *id);
bool cached(const Download *rom, Game *game);
void remember(const Download *rom);
bool exists(const char *path);
void slash(char *path);
#endif
