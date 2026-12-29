#ifndef TATER_XBOX360_GUIDE_LIBRARY_H
#define TATER_XBOX360_GUIDE_LIBRARY_H

#include <stdint.h>

enum { GUIDE_GAME_TITLE_SIZE = 96, GUIDE_GAME_PATH_SIZE = 512,
       GUIDE_GAME_LIMIT = 8192, GUIDE_APP_LIMIT = 512, GUIDE_RECENT_LIMIT = 16 };
typedef struct {
    char kind, title[GUIDE_GAME_TITLE_SIZE], path[GUIDE_GAME_PATH_SIZE];
} GuideGameRecord;
typedef struct {
    char magic[8];
    uint32_t count;
} GuideGameHeader;
_Static_assert(sizeof(GuideGameRecord) == 609, "Guide game record size");
_Static_assert(sizeof(GuideGameHeader) == 12, "Guide game header size");

// Build the Guide's installed-game index off the UI thread. A completed index
// replaces the previous one atomically so the plugin never reads a partial scan.
void guide_library_start(void);

// Record a Retro launch before leaving the title. Kind is G (GoD), A (Arcade),
// I (Indie), or R (Salvia ROM); path is the package or Salvia launch data.
void guide_library_record(char kind, const char *title, const char *path);

#endif
