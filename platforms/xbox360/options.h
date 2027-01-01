#ifndef TATER_XBOX360_OPTIONS_H
#define TATER_XBOX360_OPTIONS_H

#include <stdbool.h>

enum {
    HIDE_PICKS = 1u << 0, HIDE_TUBE = 1u << 1, HIDE_AIR = 1u << 2,
    HIDE_PUBLIC = 1u << 3, HIDE_MUSIC = 1u << 4, HIDE_GAMES = 1u << 5,
    HIDE_PC_LINK = 1u << 6,
};

typedef struct {
    unsigned color, sound, hidden, display, install_drive; // 0 = Auto; 1-4 = HDD/USB 0-2
    bool ftp_enabled, guide_enabled;
} Options;

enum { COLOR_COUNT = 8, SOUND_COUNT = 7, SOUND_OFF = 6, DISPLAY_COUNT = 2 };
extern const char *const option_colors[COLOR_COUNT];
extern const char *const option_sounds[SOUND_COUNT];
extern const char *const option_displays[DISPLAY_COUNT];

void options_load(Options *options, const char *path);
bool options_save(const Options *options, const char *path);
bool options_set_guide(bool enabled, const char *path);
bool options_set_install_drive(unsigned drive, const char *path);

#endif
