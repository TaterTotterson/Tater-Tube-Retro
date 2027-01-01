#include "managed_space.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/statvfs.h>

#ifndef INSTALL_DRIVE_PATH
#define INSTALL_DRIVE_PATH "game:/retro360-options.cfg.drive"
#endif

static unsigned install_preference(void)
{
    FILE *file = fopen(INSTALL_DRIVE_PATH, "rb");
    if (!file) return 0;
    int value = fgetc(file), newline = fgetc(file), end = fgetc(file);
    fclose(file);
    return value >= '0' && value <= '4' && newline == '\n' && end == EOF ?
           (unsigned)(value - '0') : 0;
}

const GodDrive *managed_selected_drive(void)
{
    unsigned choice = install_preference();
    return choice ? &god_drives[choice - 1] : NULL;
}

bool managed_game_add(ManagedGame **list, size_t *count, const ManagedGame *game)
{
    if (*count >= SIZE_MAX / sizeof(**list)) return false;
    if (!*count || !(*count & (*count - 1))) {
        size_t capacity = *count ? *count * 2 : 1;
        if (capacity > SIZE_MAX / sizeof(**list)) return false;
        ManagedGame *grown = realloc(*list, capacity * sizeof(**list));
        if (!grown) return false;
        *list = grown;
    }
    (*list)[(*count)++] = *game;
    return true;
}

const GodDrive *managed_app_drive(void)
{
    struct statvfs app, disk;
    if (statvfs("game:/", &app) || !app.f_frsize) return NULL;
    for (unsigned i = 0; i < GOD_DRIVE_COUNT; ++i)
        if (!statvfs(god_drives[i].root, &disk) &&
            disk.f_frsize == app.f_frsize && disk.f_blocks == app.f_blocks &&
            disk.f_bfree == app.f_bfree) return &god_drives[i];
    return NULL;
}

static int oldest_first(const void *a, const void *b)
{
    const ManagedGame *left = a, *right = b;
    bool left_paused = left->kind == MANAGED_PAUSED;
    bool right_paused = right->kind == MANAGED_PAUSED;
    if (left_paused != right_paused) return left_paused ? -1 : 1;
    if (left->age != right->age) return left->age < right->age ? -1 : 1;
    return (left->kind > right->kind) - (left->kind < right->kind);
}

static uint64_t add_bytes(uint64_t left, uint64_t right)
{
    return UINT64_MAX - left < right ? UINT64_MAX : left + right;
}

static bool remove_game(const ManagedGame *game, uint64_t block)
{
    switch (game->kind) {
    case MANAGED_GOD: return god_managed_remove(game);
    case MANAGED_ARCADE: return arcade_managed_remove(game);
    case MANAGED_ROM: return salvia_managed_remove(game);
    case MANAGED_PAUSED: return paused_cache_remove(game->drive, &game->key.paused, block);
    default: return false;
    }
}

const char *managed_make_space(const ManagedTarget *targets, size_t count,
                               const char *exclude, const GodDrive **chosen)
{
    if (chosen) *chosen = NULL;
    if (!targets || !count || count > GOD_DRIVE_COUNT || !chosen)
        return "No writable game install drive is available.";
    uint64_t free_bytes[GOD_DRIVE_COUNT] = {0};
    uint64_t blocks[GOD_DRIVE_COUNT] = {0};
    struct statvfs disk;
    for (size_t i = 0; i < count; ++i) {
        if (!targets[i].drive || !targets[i].need ||
            statvfs(targets[i].drive->root, &disk) || !disk.f_frsize ||
            (disk.f_flag & ST_RDONLY))
            return "Could not check the game install drive.";
        blocks[i] = disk.f_frsize;
        free_bytes[i] = (uint64_t)disk.f_bavail * disk.f_frsize;
        if (free_bytes[i] >= targets[i].need) {
            *chosen = targets[i].drive;
            return NULL;
        }
    }
    ManagedGame *games = NULL;
    size_t games_count = 0;
    const char *error = "Could not inspect Retro-managed games on the install drives.";
    for (size_t i = 0; i < count; ++i) {
        char local_exclude[192];
        const char *excluded = exclude;
        if (exclude)
            for (unsigned source = 0; source < GOD_DRIVE_COUNT; ++source) {
                size_t length = strlen(god_drives[source].root);
                if (strncmp(exclude, god_drives[source].root, length)) continue;
                if (snprintf(local_exclude, sizeof(local_exclude), "%s%s",
                             targets[i].drive->root, exclude + length) >= (int)sizeof(local_exclude))
                    goto done;
                excluded = local_exclude;
                break;
            }
        PausedInstall *paused = NULL;
        size_t paused_count = 0;
        bool ok = paused_cache_list(targets[i].drive, excluded, blocks[i], &paused, &paused_count);
        for (size_t j = 0; ok && j < paused_count; ++j) {
            ManagedGame game = {.drive = targets[i].drive, .kind = MANAGED_PAUSED,
                                .bytes = paused[j].bytes, .age = paused[j].age};
            game.key.paused = paused[j];
            ok = managed_game_add(&games, &games_count, &game);
        }
        free(paused);
        if (!ok || !god_managed_collect(targets[i].drive, excluded, blocks[i], &games, &games_count) ||
            !arcade_managed_collect(targets[i].drive, excluded, blocks[i], &games, &games_count) ||
            !salvia_managed_collect(targets[i].drive, excluded, blocks[i], &games, &games_count))
            goto done;
    }
    qsort(games, games_count, sizeof(*games), oldest_first);
    uint64_t simulated[GOD_DRIVE_COUNT];
    memcpy(simulated, free_bytes, count * sizeof(*simulated));
    for (size_t i = 0; i < games_count; ++i) {
        for (size_t j = 0; j < count; ++j)
            if (games[i].drive == targets[j].drive) {
                simulated[j] = add_bytes(simulated[j], games[i].bytes);
                break;
            }
    }
    size_t destination = 0;
    while (destination < count && simulated[destination] < targets[destination].need)
        ++destination;
    if (destination == count) {
        error = count == 1 ?
            "Not enough space on the install drive, even after clearing older games." :
            "Not enough space on any drive, even after clearing older Retro games and ROMs.";
        goto done;
    }
    error = "Could not remove an older Retro-managed game or ROM.";
    for (size_t i = 0; i < games_count; ++i) {
        if (games[i].drive != targets[destination].drive) continue;
        if (!remove_game(&games[i], blocks[destination]) ||
            statvfs(targets[destination].drive->root, &disk)) goto done;
        free_bytes[destination] = (uint64_t)disk.f_bavail * disk.f_frsize;
        if (free_bytes[destination] >= targets[destination].need) {
            *chosen = targets[destination].drive;
            error = NULL;
            goto done;
        }
    }
    error = "Could not free enough space for this game.";
done:
    free(games);
    return error;
}
