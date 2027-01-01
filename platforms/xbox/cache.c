#include <SDL.h>
#include "storage.h"
#include "offline.h"
#include <string.h>
#include <stdlib.h>

// Only files created by this downloader are eligible for eviction. The
// emulator stores save RAM separately and the manifest is never changed.
enum { SLOTS = 48, BUDGET = 128 * 1024 * 1024 };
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
    used = 0;
    size_t bytes = 0;
    FILE *fp = fopen(APP_FILE("rom-cache.dat"), "rb");
    if (fp) {
        while (used < SLOTS && fread(&entries[used], sizeof(*entries), 1, fp) == 1) {
            if (!valid_entry(entries + used))
                continue;
            bytes += entries[used++].size;
        }
        fclose(fp);
    }
    snprintf(g->path, sizeof(g->path), "roms/tt-%.32s%s", rom->file, rom->extension);
    for (int i = 0; i < used; i++) {
        CacheEntry e = entries[i];
        if (strcmp(e.file, rom->file))
            continue;
        char path[100];
        filename(path, &e);
        bytes -= e.size;
        drop(i);
        if (!strcmp(e.version, rom->version) && e.size == rom->size &&
            !strcmp(e.extension, rom->extension)) {
            fp = fopen(path, "rb");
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
    while (used && (used >= SLOTS || bytes + rom->size > BUDGET)) {
        int oldest = -1;
        for (int i = 0; i < used; ++i)
            if (!pinned(&entries[i])) { oldest = i; break; }
        if (oldest < 0) break;
        char path[100];
        filename(path, &entries[oldest]);
        remove(path);
        bytes -= entries[oldest].size;
        drop(oldest);
    }
    return false;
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
