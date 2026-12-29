#ifndef TATER_XBOX360_PAUSED_CACHE_H
#define TATER_XBOX360_PAUSED_CACHE_H

#include "god_storage.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { PAUSED_GOD = 1, PAUSED_ARCADE = 2 };

typedef struct {
    unsigned kind;
    char title[9], name[43], version[65];
    uint32_t size;
    uint64_t age, bytes;
} PausedInstall;

bool paused_cache_add(PausedInstall **list, size_t *count, const PausedInstall *entry);
bool paused_cache_list(const GodDrive *drive, const char *exclude, uint64_t block,
                       PausedInstall **list, size_t *count);
bool paused_cache_remove(const GodDrive *drive, const PausedInstall *entry, uint64_t block);

bool god_paused_collect(const GodDrive *drive, const char *exclude, uint64_t block,
                        PausedInstall **list, size_t *count);
bool arcade_paused_collect(const GodDrive *drive, const char *exclude, uint64_t block,
                           PausedInstall **list, size_t *count);
bool god_paused_remove(const GodDrive *drive, const PausedInstall *entry, uint64_t block);
bool arcade_paused_remove(const GodDrive *drive, const PausedInstall *entry, uint64_t block);

#endif
