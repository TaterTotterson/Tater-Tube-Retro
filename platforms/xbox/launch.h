#ifndef TATER_XBOX_LAUNCH_H
#define TATER_XBOX_LAUNCH_H

#include "library.h"

#ifdef HOST
#define APP_FILE(name) name
#else
#define APP_FILE(name) "D:\\" name
#endif

// A successful title launch replaces the current app.
const char *launch_game(const Game *game);
const char *launch_cached_xbox(const char *path, const char *id, const char *title);
const char *launch_xbe(const char *file, const char *absolute);
void write_app_checkpoint(const char *filename, const char *stage);
#ifndef HOST
bool stellar_mount_available(void);
#endif

#endif
