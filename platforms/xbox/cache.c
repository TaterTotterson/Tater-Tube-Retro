#include <SDL.h>
#include "storage.h"
#include "offline.h"
#include "xbox_install.h"
#include "file_age.h"
#include <string.h>
#include <stdlib.h>

// Only files created by this downloader are eligible for eviction. The
// emulator stores save RAM separately and the manifest is never changed.
enum { SLOTS = 48 };
typedef struct {
    char file[65], version[80], extension[6];
    unsigned size;
} CacheEntry;
static CacheEntry entries[SLOTS];
static int used;

static void filename(char path[100], const CacheEntry *e)
{
    snprintf(path, 100, APP_FILE("roms/tt-%.32s%s"), e->file, e->extension);
    slash(path);
}

static bool valid_entry(CacheEntry *e)
{
    return !e->file[64] && token_valid(e->file) && !e->version[79] && *e->version && e->size &&
           e->size <= MAX_N64_BYTES && !e->extension[5] && e->extension[0] == '.' &&
           strspn(e->extension + 1,
                  "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ") ==
               strlen(e->extension + 1) &&
           SDL_strcasecmp(e->extension, ".xbe");
}

static void save(void)
{
    const char *path = APP_FILE("rom-cache.dat"), *tmp = APP_FILE("rom-cache.tmp");
    FILE *fp = fopen(tmp, "wb");
    if (!fp)
        return;
    bool ok = fwrite(entries, sizeof(*entries), used, fp) == (size_t)used;
    if (!fclose(fp) && ok) {
        remove(path);
        rename(tmp, path);
    }
}

static void drop(int i)
{
    used--;
    memmove(entries + i, entries + i + 1, (used - i) * sizeof(*entries));
}

static void load_cache(void)
{
    used = 0;
    FILE *fp = fopen(APP_FILE("rom-cache.dat"), "rb");
    if (!fp) return;
    while (used < SLOTS && fread(&entries[used], sizeof(*entries), 1, fp) == 1)
        if (valid_entry(entries + used)) ++used;
    fclose(fp);
}

static bool pinned(const CacheEntry *entry)
{
    static OfflineList selected;
    if (!offline_load(APP_FILE("offline-selections.bin"), &selected)) return false;
    char path[100];
    filename(path, entry);
    for (unsigned i = 0; i < selected.count; ++i) {
        const OfflineItem *item = &selected.items[i];
        if (item->type != 'R' || !offline_chosen(item)) continue;
        if (!item->complete && !strcmp(item->metadata, entry->file)) return true;
        if (!item->complete) continue;
        char saved[PATH_SIZE + 4];
        snprintf(saved, sizeof(saved), APP_FILE("%s"), item->metadata);
        slash(saved);
        if (!SDL_strcasecmp(path, saved)) return true;
    }
    return false;
}

bool cached(const Download *rom, Game *g)
{
    load_cache();
    snprintf(g->path, sizeof(g->path), "roms/tt-%.32s%s", rom->file, rom->extension);
    for (int i = 0; i < used; i++) {
        CacheEntry e = entries[i];
        if (strcmp(e.file, rom->file))
            continue;
        char path[100];
        filename(path, &e);
        drop(i);
        if (!strcmp(e.version, rom->version) && e.size == rom->size &&
            !strcmp(e.extension, rom->extension)) {
            FILE *fp = fopen(path, "rb");
            if (fp) {
                bool ok = !fseek(fp, 0, SEEK_END) && ftell(fp) == (long)rom->size;
                fclose(fp);
                if (ok) {
                    entries[used++] = e;
                    save();
                    return true;
                }
            }
        }
        break;
    }
    while (used >= SLOTS) {
        int oldest = -1;
        uint64_t oldest_age = UINT64_MAX;
        for (int i = 0; i < used; ++i) {
            if (pinned(&entries[i])) continue;
            char path[100];
            uint64_t size, age;
            filename(path, &entries[i]);
            if (!xbox_file_info(path, &size, &age)) age = 0;
            if (age < oldest_age) { oldest = i; oldest_age = age; }
        }
        if (oldest < 0) break;
        char path[100];
        filename(path, &entries[oldest]);
        remove(path);
        drop(oldest);
    }
    return false;
}

unsigned xbox_rom_candidates(XboxInstallCandidate out[SLOTS], char drive, uint64_t cluster)
{
    if (!cluster) return 0;
    load_cache();
    unsigned count = 0;
    for (int i = 0; i < used; ++i) {
        char path[100];
        uint64_t size, age;
        filename(path, &entries[i]);
        if (pinned(&entries[i]) || !xbox_file_info(path, &size, &age) ||
            size != entries[i].size) continue;
        uint64_t bytes = (size + cluster - 1) / cluster * cluster;
        out[count++] = (XboxInstallCandidate){drive, bytes, age,
                                               XBOX_ROM_INDEX_FLAG | (unsigned)i, false};
    }
    return count;
}

bool xbox_rom_remove(unsigned index)
{
    if (index >= (unsigned)used || pinned(&entries[index])) return false;
    char path[100];
    filename(path, &entries[index]);
    if (remove(path)) return false;
    drop((int)index);
    save();
    return true;
}

void xbox_rom_played(const char *relative)
{
    load_cache();
    for (int i = 0; i < used; ++i) {
        char path[100];
        char stored[80];
        filename(path, &entries[i]);
        snprintf(stored, sizeof(stored), "roms/tt-%.32s%s", entries[i].file, entries[i].extension);
        if (strcmp(stored, relative)) continue;
        xbox_file_touch(path);
        return;
    }
}

void remember(const Download *rom)
{
    if (used >= SLOTS)
        return;
    CacheEntry e = {.size = rom->size};
    strcpy(e.file, rom->file);
    strcpy(e.version, rom->version);
    strcpy(e.extension, rom->extension);
    if (!valid_entry(&e))
        return;
    entries[used++] = e;
    save();
}
