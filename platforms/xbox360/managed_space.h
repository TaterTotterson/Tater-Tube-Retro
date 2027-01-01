#ifndef TATER_XBOX360_MANAGED_SPACE_H
#define TATER_XBOX360_MANAGED_SPACE_H

#include "god_storage.h"
#include "paused_cache.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { MANAGED_GOD = 1, MANAGED_ARCADE, MANAGED_ROM, MANAGED_PAUSED };

typedef struct {
    const GodDrive *drive;
    unsigned kind;
    uint64_t bytes, age;
    union {
        struct { char title[9], name[43]; } package;
        char rom[192];
        PausedInstall paused;
    } key;
} ManagedGame;

typedef struct {
    const GodDrive *drive;
    uint64_t need;
} ManagedTarget;

bool managed_game_add(ManagedGame **list, size_t *count, const ManagedGame *game);
bool god_managed_collect(const GodDrive *drive, const char *exclude, uint64_t block,
                         ManagedGame **list, size_t *count);
bool god_managed_remove(const ManagedGame *game);
bool arcade_managed_collect(const GodDrive *drive, const char *exclude, uint64_t block,
                            ManagedGame **list, size_t *count);
bool arcade_managed_remove(const ManagedGame *game);
bool salvia_managed_collect(const GodDrive *drive, const char *exclude, uint64_t block,
                            ManagedGame **list, size_t *count);
bool salvia_managed_remove(const ManagedGame *game);

const GodDrive *managed_app_drive(void);
const GodDrive *managed_selected_drive(void);
const char *managed_make_space(const ManagedTarget *targets, size_t count,
                               const char *exclude, const GodDrive **chosen);

#endif
