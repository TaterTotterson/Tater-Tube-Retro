#include "xbox_install.h"
#include "storage.h"
#include "offline.h"
#include "bundles.h"

#include <SDL.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int last_played_first(const void *a, const void *b)
{
    const XboxInstallCandidate *left = a, *right = b;
    if (left->paused != right->paused)
        return left->paused ? -1 : 1;
    if (left->last_played != right->last_played)
        return left->last_played < right->last_played ? -1 : 1;
    return (left->index > right->index) - (left->index < right->index);
}

char xbox_install_drive(const uint64_t available[3], const uint64_t required[3],
                        XboxInstallCandidate *candidates, unsigned count, unsigned *through)
{
    *through = 0;
    int best = -1;
    uint64_t missing[3];
    for (unsigned i = 0; i < 3; ++i) {
        if (available[i] >= required[i] && (best < 0 || available[i] > available[best]))
            best = i;
        missing[i] = required[i] > available[i] ? required[i] - available[i] : 0;
    }
    if (best >= 0)
        return 'E' + best;
    if (!count)
        return 0;

    // Plan a single destination. Removing a game on another partition cannot
    // help the selected destination, even when its game is older.
    qsort(candidates, count, sizeof(*candidates), last_played_first);
    for (unsigned i = 0; i < count; ++i) {
        unsigned disk = candidates[i].drive - 'E';
        if (disk >= 3 || required[disk] == UINT64_MAX)
            continue;
        if (candidates[i].bytes >= missing[disk]) {
            *through = i + 1;
            return candidates[i].drive;
        }
        missing[disk] -= candidates[i].bytes;
    }
    return 0;
}

bool xbox_install_path_valid(const char *path)
{
    if (!*path || strlen(path) > 180)
        return false;
    const char *start = path;
    for (const unsigned char *c = (const unsigned char *)path;; ++c) {
        if (!*c || *c == '/') {
            size_t length = (const char *)c - start;
            if (!length || length > 42 || *start == ' ' || c[-1] == ' ' || c[-1] == '.')
                return false;
            if (!*c)
                return true;
            start = (const char *)c + 1;
        } else if (*c < 32 || *c > 126 || strchr("\"*+,/:;<=>?\\[]|", *c)) {
            return false;
        }
    }
}

bool xbox_install_version_valid(const char *version)
{
    return *version && strlen(version) < sizeof(((XboxGame *)0)->version) &&
           strspn(version, "0123456789abcdef-") == strlen(version);
}

#ifndef HOST
#include <bearssl.h>
#include <windows.h>

#define CACHE_ROOT "TaterXbox"
#define RECORD_MAGIC "TTXINST"
#define INSTALL_BASE "/api/v1/player/games/xbox/"
#define GIB (1024ull * 1024 * 1024)
enum { INSTALL_CHUNK = 1024 * 1024, MAX_INSTALL_ENTRIES = 32768 };

typedef struct {
    char path[181];
    uint32_t size;
    bool directory;
} InstallEntry;

typedef struct {
    InstallEntry *files;
    uint32_t count;
    uint64_t total, allocated;
} Manifest;

typedef struct {
    char magic[8];
    XboxGame game;
    char title[96];
    uint64_t total, allocated, last_played;
    unsigned ready;
} InstallRecord;

typedef struct {
    InstallRecord record;
    char drive;
    uint64_t created;
} CachedInstall;

static void install_directory(char out[64], char drive, const char *id)
{
    snprintf(out, 64, "%c:\\" CACHE_ROOT "\\tt-%.32s", drive, id);
}

static void executable(char out[256], const char *folder)
{
    snprintf(out, 256, "%s\\game\\default.xbe", folder);
}

static bool valid_game(const XboxGame *game)
{
    return !game->id[64] && !game->version[79] && token_valid(game->id) &&
           strlen(game->id) == 64 && xbox_install_version_valid(game->version);
}

static bool mkdir_if_needed(const char *name)
{
    if (CreateDirectoryA(name, NULL))
        return true;
    DWORD kind = GetFileAttributesA(name);
    return kind != INVALID_FILE_ATTRIBUTES && (kind & FILE_ATTRIBUTE_DIRECTORY);
}

static bool read_record(const char *folder, InstallRecord *record)
{
    char path[80];
    snprintf(path, sizeof(path), "%s\\install.dat", folder);
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(path, sizeof(path), "%s\\install.bak", folder);
        f = fopen(path, "rb");
    }
    if (!f)
        return false;
    bool ok = fread(record, sizeof(*record), 1, f) == 1 && fgetc(f) == EOF;
    fclose(f);
    return ok && !memcmp(record->magic, RECORD_MAGIC, sizeof(record->magic)) &&
           !record->title[sizeof(record->title) - 1] && *record->title &&
           valid_game(&record->game) && record->ready <= 1 && record->total &&
           record->total <= 16 * GIB && record->allocated >= record->total &&
           record->allocated <= 20 * GIB;
}

static bool save_record(const char *folder, const InstallRecord *record)
{
    char path[80], temp[80], backup[80];
    snprintf(path, sizeof(path), "%s\\install.dat", folder);
    snprintf(temp, sizeof(temp), "%s\\install.tmp", folder);
    snprintf(backup, sizeof(backup), "%s\\install.bak", folder);
    FILE *f = fopen(temp, "wb");
    if (!f)
        return false;
    bool ok = fwrite(record, sizeof(*record), 1, f) == 1;
    if (fclose(f) || !ok)
        return false;
    if (exists(path)) {
        remove(backup);
        if (rename(path, backup))
            return false;
    }
    if (rename(temp, path)) {
        rename(backup, path);
        return false;
    }
    remove(backup);
    return true;
}

static bool list_cache(CachedInstall **entries, unsigned *count)
{
    *entries = NULL;
    *count = 0;
    unsigned capacity = 0;
    for (char drive = 'E'; drive <= 'G'; drive++) {
        if (!mount_game_drive(drive))
            continue;
        char pattern[32];
        snprintf(pattern, sizeof(pattern), "%c:\\" CACHE_ROOT "\\tt-*", drive);
        WIN32_FIND_DATAA found;
        HANDLE search = FindFirstFileA(pattern, &found);
        if (search == INVALID_HANDLE_VALUE)
            continue;
        do {
            if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || strlen(found.cFileName) != 35 ||
                strspn(found.cFileName + 3, "0123456789abcdef") != 32)
                continue;
            char folder[64], expected[64];
            snprintf(folder, sizeof(folder), "%c:\\" CACHE_ROOT "\\%.35s", drive, found.cFileName);
            InstallRecord record;
            if (!read_record(folder, &record))
                continue;
            install_directory(expected, drive, record.game.id);
            if (strcmp(folder, expected))
                continue;
            if (*count == capacity) {
                unsigned next = capacity ? capacity * 2 : 32;
                CachedInstall *grown = realloc(*entries, next * sizeof(*grown));
                if (!grown) {
                    FindClose(search);
                    free(*entries);
                    *entries = NULL;
                    *count = 0;
                    return false;
                }
                *entries = grown;
                capacity = next;
            }
            uint64_t created = ((uint64_t)found.ftCreationTime.dwHighDateTime << 32) |
                               found.ftCreationTime.dwLowDateTime;
            (*entries)[(*count)++] = (CachedInstall){record, drive, created};
        } while (FindNextFileA(search, &found));
        FindClose(search);
    }
    return true;
}

static uint64_t next_play(const CachedInstall *entries, unsigned count)
{
    time_t wall = time(NULL);
    uint64_t newest = wall > 0 ? (uint64_t)wall : 0;
    for (unsigned i = 0; i < count; ++i)
        if (entries[i].record.last_played > newest)
            newest = entries[i].record.last_played;
    return newest == UINT64_MAX ? newest : newest + 1;
}

static void mark_played(const char *folder, uint64_t play)
{
    char path[80];
    snprintf(path, sizeof(path), "%s\\install.dat", folder);
    FILE *file = fopen(path, "r+b");
    if (!file) {
        snprintf(path, sizeof(path), "%s\\install.bak", folder);
        file = fopen(path, "r+b");
    }
    // The existing record can be updated even when no space is free.
    if (file) {
        if (!fseek(file, offsetof(InstallRecord, last_played), SEEK_SET))
            fwrite(&play, sizeof(play), 1, file);
        fclose(file);
    }
}

bool xbox_cached_game(const XboxGame *game, char path[256])
{
    if (!valid_game(game))
        return false;
    for (char drive = 'E'; drive <= 'G'; ++drive) {
        if (!mount_game_drive(drive))
            continue;
        char folder[64];
        install_directory(folder, drive, game->id);
        InstallRecord record;
        executable(path, folder);
        if (!read_record(folder, &record) || !record.ready || strcmp(record.game.id, game->id) ||
            strcmp(record.game.version, game->version) || !exists(path))
            continue;
        CachedInstall *entries;
        unsigned count;
        if (list_cache(&entries, &count)) {
            mark_played(folder, next_play(entries, count));
            free(entries);
        }
        return true;
    }
    return false;
}

void scan_xbox_cache(void)
{
    CachedInstall *entries;
    unsigned total;
    if (!list_cache(&entries, &total))
        return;
    for (unsigned i = 0; i < total; ++i) {
        const CachedInstall *entry = &entries[i];
        if (!entry->record.ready)
            continue;
        char folder[64], path[256];
        install_directory(folder, entry->drive, entry->record.game.id);
        executable(path, folder);
        if (!exists(path))
            continue;

        bool listed = false;
        for (int j = 0; j < count; ++j) {
            if (rows[j].action != XBOX_INSTALL)
                continue;
            const XboxGame *game = (const void *)rows[j].link;
            if (strcmp(game->id, entry->record.game.id))
                continue;
            if (!strcmp(game->version, entry->record.game.version))
                rows[j].detail = "Installed";
            listed = true;
            break;
        }
        if (!listed)
            add_xbox_game(&entry->record.game, entry->record.title, "Installed", "");
    }
    free(entries);
}

static uint64_t read_le(const unsigned char *p, unsigned bytes)
{
    uint64_t number = 0;
    for (unsigned i = 0; i < bytes; ++i)
        number |= (uint64_t)p[i] << (8 * i);
    return number;
}

static bool read_manifest(Response *response, Manifest *manifest)
{
    unsigned char head[16];
    if (!exact(response, head, sizeof(head)) || memcmp(head, "TXI1", 4))
        return false;
    manifest->count = read_le(head + 4, 4);
    manifest->total = read_le(head + 8, 8);
    if (!manifest->count || manifest->count > MAX_INSTALL_ENTRIES ||
        !manifest->total || manifest->total > 16 * GIB)
        return false;
    manifest->files = calloc(manifest->count, sizeof(*manifest->files));
    if (!manifest->files)
        return false;
    uint64_t size = 0;
    bool executable_found = false;
    for (unsigned i = 0; i < manifest->count; ++i) {
        InstallEntry *entry = &manifest->files[i];
        unsigned char header[6];
        if (!exact(response, header, sizeof(header)) || header[0] > 1 || !header[1] ||
            header[1] >= sizeof(entry->path) || !exact(response, entry->path, header[1]) ||
            strlen(entry->path) != header[1] || !xbox_install_path_valid(entry->path))
            return false;
        entry->directory = header[0] == 1;
        entry->size = read_le(header + 2, 4);
        if (entry->directory && entry->size)
            return false;
        if (!entry->directory && !SDL_strcasecmp(entry->path, "default.xbe"))
            executable_found = entry->size >= 4;
        size += entry->size;
        // Round allocations up for small files and leave room for directories.
        manifest->allocated += entry->directory ? 65536 : ((entry->size + 65535ull) & ~65535ull);
    }
    return executable_found && size == manifest->total && manifest->allocated <= 20 * GIB &&
           receive(response, head, 1) == 0;
}

static bool remove_tree(char path[256])
{
    DWORD kind = GetFileAttributesA(path);
    if (kind == INVALID_FILE_ATTRIBUTES)
        return true;
    if (!(kind & FILE_ATTRIBUTE_DIRECTORY))
        return DeleteFileA(path);
    size_t base = strlen(path);
    if (base + 3 >= 256)
        return false;
    char pattern[256];
    snprintf(pattern, sizeof(pattern), "%s\\*", path);
    WIN32_FIND_DATAA found;
    HANDLE search = FindFirstFileA(pattern, &found);
    if (search != INVALID_HANDLE_VALUE) {
        bool ok = true;
        do {
            if (!strcmp(found.cFileName, ".") || !strcmp(found.cFileName, ".."))
                continue;
            if (base + 1 + strlen(found.cFileName) >= 256 || strpbrk(found.cFileName, "\\/:")) {
                ok = false;
                break;
            }
            path[base] = '\\';
            strcpy(path + base + 1, found.cFileName);
            ok = remove_tree(path);
            path[base] = 0;
        } while (ok && FindNextFileA(search, &found));
        FindClose(search);
        if (!ok)
            return false;
    }
    return RemoveDirectoryA(path);
}

static bool cache_layout_safe(const char *folder)
{
    char pattern[80];
    snprintf(pattern, sizeof(pattern), "%s\\*", folder);
    WIN32_FIND_DATAA found;
    HANDLE search = FindFirstFileA(pattern, &found);
    if (search == INVALID_HANDLE_VALUE)
        return false;
    bool safe = true;
    do {
        const char *name = found.cFileName;
        if (!strcmp(name, ".") || !strcmp(name, ".."))
            continue;
        if (!SDL_strcasecmp(name, "game")) {
            safe = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        } else if (!SDL_strcasecmp(name, "install.dat") || !SDL_strcasecmp(name, "install.bak") ||
                   !SDL_strcasecmp(name, "install.tmp")) {
            safe = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
        } else {
            safe = false;
        }
    } while (safe && FindNextFileA(search, &found));
    FindClose(search);
    return safe;
}

static bool evict(const CachedInstall *install)
{
    char folder[64], path[256];
    install_directory(folder, install->drive, install->record.game.id);
    InstallRecord record;
    if (!read_record(folder, &record) || !cache_layout_safe(folder) ||
        strcmp(record.game.id, install->record.game.id) ||
        record.ready != install->record.ready)
        return false;
    snprintf(path, sizeof(path), "%s\\game", folder);
    if (!remove_tree(path))
        return false;
    for (unsigned i = 0; i < 3; ++i) {
        static const char *const names[] = {"install.dat", "install.tmp", "install.bak"};
        snprintf(path, sizeof(path), "%s\\%s", folder, names[i]);
        if (exists(path) && !DeleteFileA(path))
            return false;
    }
    return RemoveDirectoryA(folder);
}

static uint64_t disk_space(char drive, uint64_t *cluster)
{
    char root[] = {drive, ':', '\\', 0};
    DWORD sectors, bytes, free_clusters;
    *cluster = 0;
    if (!mount_game_drive(drive) ||
        !GetDiskFreeSpaceA(root, &sectors, &bytes, &free_clusters, NULL))
        return 0;
    *cluster = (uint64_t)sectors * bytes;
    return (uint64_t)free_clusters * *cluster;
}

static char app_drive(void)
{
    DWORD sectors, sector_bytes, free_clusters, total_clusters;
    if (!GetDiskFreeSpaceA("D:\\", &sectors, &sector_bytes, &free_clusters, &total_clusters))
        return 0;
    uint64_t cluster = (uint64_t)sectors * sector_bytes;
    uint64_t available = (uint64_t)free_clusters * cluster;
    for (char drive = 'E'; drive <= 'G'; ++drive) {
        uint64_t candidate_cluster;
        if (disk_space(drive, &candidate_cluster) == available && candidate_cluster == cluster)
            return drive;
    }
    return 0;
}

static bool remove_candidate(CachedInstall *entries, XboxInstallCandidate *candidates,
                             unsigned index, unsigned count)
{
    unsigned item = candidates[index].index;
    if (item == XBOX_DISC_INDEX_FLAG) return xbox_bundle_remove(false);
    if (item == XBOX_ARCADE_INDEX_FLAG) return xbox_bundle_remove(true);
    if (!(item & XBOX_ROM_INDEX_FLAG)) return evict(&entries[item]);
    unsigned rom = item & ~XBOX_ROM_INDEX_FLAG;
    if (!xbox_rom_remove(rom)) return false;
    // The ROM cache is compacted after deletion; keep later planned indices valid.
    for (unsigned i = index + 1; i < count; ++i)
        if ((candidates[i].index & XBOX_ROM_INDEX_FLAG) &&
            (candidates[i].index & ~XBOX_ROM_INDEX_FLAG) > rom)
            --candidates[i].index;
    return true;
}

static uint64_t rounded_size(uint64_t bytes, uint64_t cluster)
{
    return (bytes + cluster - 1) / cluster * cluster;
}

static bool measure_tree(char path[256], uint64_t cluster, uint64_t *bytes)
{
    WIN32_FIND_DATAA info;
    HANDLE found = FindFirstFileA(path, &info);
    if (found == INVALID_HANDLE_VALUE)
        return false;
    FindClose(found);
    if (!(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        *bytes += rounded_size(((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow, cluster);
        return true;
    }
    *bytes += cluster;
    char pattern[256];
    size_t base = strlen(path);
    if (base + 3 >= sizeof(pattern))
        return false;
    snprintf(pattern, sizeof(pattern), "%s\\*", path);
    HANDLE search = FindFirstFileA(pattern, &info);
    if (search == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_NO_MORE_FILES;
    }
    bool ok = true;
    do {
        if (!strcmp(info.cFileName, ".") || !strcmp(info.cFileName, ".."))
            continue;
        if (base + 1 + strlen(info.cFileName) >= sizeof(pattern) || strpbrk(info.cFileName, "\\/:")) {
            ok = false;
            break;
        }
        path[base] = '\\';
        strcpy(path + base + 1, info.cFileName);
        ok = measure_tree(path, cluster, bytes);
        path[base] = 0;
    } while (ok && FindNextFileA(search, &info));
    FindClose(search);
    return ok;
}

static uint64_t reclaimable_install(const CachedInstall *entry, uint64_t cluster)
{
    char folder[64], path[256];
    install_directory(folder, entry->drive, entry->record.game.id);
    if (!cache_layout_safe(folder))
        return 0;
    snprintf(path, sizeof(path), "%s\\game", folder);
    uint64_t bytes = 0;
    return measure_tree(path, cluster, &bytes) ? bytes : 0;
}

static bool pinned_offline_game(const char *id)
{
    static OfflineList selected;
    if (!offline_load(APP_FILE("offline-selections.bin"), &selected)) return false;
    for (unsigned i = 0; i < selected.count; ++i)
        if (offline_chosen(&selected.items[i]) && selected.items[i].type == 'G' &&
            !strcmp(selected.items[i].id, id)) return true;
    return false;
}

bool xbox_make_offline_space(uint64_t bytes)
{
    DWORD sectors, sector_bytes, free_clusters, total_clusters;
    if (!GetDiskFreeSpaceA("D:\\", &sectors, &sector_bytes, &free_clusters, &total_clusters))
        return false;
    uint64_t cluster = (uint64_t)sectors * sector_bytes;
    uint64_t available = (uint64_t)free_clusters * cluster;
    uint64_t required = bytes + 32u * 1024u * 1024u;
    if (available >= required) return true;
    char drive = app_drive();
    if (!drive) return false;
    CachedInstall *entries = NULL;
    unsigned count = 0;
    if (!list_cache(&entries, &count)) return false;
    XboxInstallCandidate *candidates = malloc((count + XBOX_ROM_CANDIDATE_LIMIT + 2) * sizeof(*candidates));
    if (!candidates) { free(entries); return false; }
    unsigned eligible = 0;
    uint64_t reclaimable = 0;
    for (unsigned i = 0; i < count; ++i) {
        const CachedInstall *entry = &entries[i];
        if (entry->drive != drive || pinned_offline_game(entry->record.game.id)) continue;
        uint64_t size = reclaimable_install(entry, cluster);
        if (!size) continue;
        candidates[eligible++] = (XboxInstallCandidate){drive, size,
            entry->record.ready ? entry->record.last_played : entry->created, i,
            !entry->record.ready};
        reclaimable += size;
    }
    unsigned roms = xbox_rom_candidates(candidates + eligible, drive, cluster);
    for (unsigned i = 0; i < roms; ++i) reclaimable += candidates[eligible + i].bytes;
    eligible += roms;
    for (unsigned kind = 0; kind < 2; ++kind)
        if (xbox_bundle_candidate(kind != 0, drive, cluster, candidates + eligible))
            reclaimable += candidates[eligible++].bytes;
    if (available + reclaimable < required) {
        free(candidates); free(entries); return false;
    }
    qsort(candidates, eligible, sizeof(*candidates), last_played_first);
    bool ok = true;
    for (unsigned i = 0; available < required && i < eligible; ++i) {
        if (!remove_candidate(entries, candidates, i, eligible)) { ok = false; break; }
        available = disk_space(drive, &cluster);
    }
    free(candidates);
    free(entries);
    return ok && available >= required;
}

static void game_path(char path[256], const char *folder, const InstallEntry *entry)
{
    snprintf(path, 256, "%s\\game\\%s", folder, entry->path);
    slash(path);
}

static bool prepare_files(const char *folder, const Manifest *manifest)
{
    char path[256];
    snprintf(path, sizeof(path), "%s\\game", folder);
    if (!mkdir_if_needed(path))
        return false;
    for (unsigned i = 0; i < manifest->count; ++i) {
        const InstallEntry *file = &manifest->files[i];
        game_path(path, folder, file);
        if (file->directory && !mkdir_if_needed(path))
            return false;
        if (!file->directory && !file->size) {
            HANDLE empty = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (empty == INVALID_HANDLE_VALUE)
                return false;
            CloseHandle(empty);
        }
    }
    return true;
}

static uint64_t resume_at(const char *folder, const Manifest *manifest, unsigned *member, uint32_t *within,
                          uint64_t cluster, uint64_t *allocated)
{
    uint64_t bytes = 0;
    for (; *member < manifest->count; ++*member) {
        const InstallEntry *entry = &manifest->files[*member];
        if (!entry->size)
            continue;
        char path[256];
        game_path(path, folder, entry);
        WIN32_FIND_DATAA info;
        HANDLE found = FindFirstFileA(path, &info);
        if (found == INVALID_HANDLE_VALUE)
            break;
        FindClose(found);
        if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            info.nFileSizeHigh || info.nFileSizeLow > entry->size)
            break;
        bytes += info.nFileSizeLow;
        if (allocated)
            *allocated += rounded_size(info.nFileSizeLow, cluster);
        if (info.nFileSizeLow < entry->size) {
            *within = info.nFileSizeLow;
            break;
        }
    }
    return bytes;
}

typedef struct {
    HANDLE file;
    unsigned member;
    uint32_t within;
} InstallWriter;

static void close_member(InstallWriter *writer)
{
    if (writer->file != INVALID_HANDLE_VALUE) {
        CloseHandle(writer->file);
        writer->file = INVALID_HANDLE_VALUE;
    }
}

static bool write_chunk(const char *folder, const Manifest *manifest, InstallWriter *writer,
                        const unsigned char *data, unsigned size)
{
    for (unsigned pos = 0; pos < size;) {
        while (writer->member < manifest->count && !manifest->files[writer->member].size)
            ++writer->member;
        if (writer->member == manifest->count)
            return false;
        const InstallEntry *entry = &manifest->files[writer->member];
        unsigned amount = SDL_min(entry->size - writer->within, size - pos);
        if (writer->file == INVALID_HANDLE_VALUE) {
            char path[256];
            game_path(path, folder, entry);
            writer->file = CreateFileA(path, GENERIC_WRITE, 0, NULL, writer->within ? OPEN_EXISTING : CREATE_ALWAYS,
                                       FILE_ATTRIBUTE_NORMAL, NULL);
            if (writer->file == INVALID_HANDLE_VALUE)
                return false;
            LARGE_INTEGER offset = {.QuadPart = writer->within};
            if (writer->within && !SetFilePointerEx(writer->file, offset, NULL, FILE_BEGIN))
                return false;
        }
        DWORD written = 0;
        if (!WriteFile(writer->file, data + pos, amount, &written, NULL) || written != amount)
            return false;
        pos += amount;
        writer->within += amount;
        if (writer->within == entry->size) {
            close_member(writer);
            ++writer->member;
            writer->within = 0;
        }
    }
    return true;
}

static void chunk_digest(const unsigned char *data, unsigned size, unsigned char sum[32])
{
    br_sha256_context sha;
    br_sha256_init(&sha);
    br_sha256_update(&sha, data, size);
    br_sha256_out(&sha, sum);
}

static bool verify_legacy_chunk(const unsigned char *data, unsigned size, const char *expected)
{
    static const char hex[] = "0123456789abcdef";
    unsigned char sum[32];
    char actual[65];
    chunk_digest(data, size, sum);
    for (unsigned i = 0; i < sizeof(sum); ++i) {
        actual[i * 2] = hex[sum[i] >> 4];
        actual[i * 2 + 1] = hex[sum[i] & 15];
    }
    actual[64] = 0;
    return !strcmp(actual, expected);
}

static bool read_stream_chunk(Response *response, unsigned char *data, unsigned size)
{
    unsigned char expected[32], actual[32];
    if (!exact(response, expected, sizeof(expected)) || !exact(response, data, size))
        return false;
    chunk_digest(data, size, actual);
    return !memcmp(actual, expected, sizeof(actual));
}

static bool range_chunk(const XboxGame *game, Response *response, unsigned char *data, unsigned size,
                        uint64_t offset)
{
    char url[256];
    snprintf(url, sizeof(url), INSTALL_BASE "%s/data?version=%s&offset=%llu", game->id, game->version,
             (unsigned long long)offset);
    bool ok = request(response, prefs.address, prefs.token, url, NULL, NULL) &&
              !strcmp(response->version, game->version) && response->known &&
              response->total == size && exact(response, data, size) &&
              verify_legacy_chunk(data, size, response->sha256);
    disconnect(response);
    return ok;
}

static const char *transfer(const XboxGame *game, const char *folder, const Manifest *manifest,
                            Response *response, InstallProgress progress)
{
    InstallWriter writer = {.file = INVALID_HANDLE_VALUE};
    uint64_t offset = resume_at(folder, manifest, &writer.member, &writer.within, 0, NULL);
    if (offset == manifest->total)
        return NULL;
    unsigned char *data = malloc(INSTALL_CHUNK);
    if (!data)
        return "There is not enough memory to install this game.";

    char url[256];
    snprintf(url, sizeof(url), INSTALL_BASE "%s/stream?version=%s&offset=%llu", game->id, game->version,
             (unsigned long long)offset);
    uint64_t remaining = manifest->total - offset;
    uint64_t wire_size = remaining + 32 * ((remaining + INSTALL_CHUNK - 1) / INSTALL_CHUNK);
    bool stream = stream_request(response, prefs.address, prefs.token, url, NULL) &&
                  !strcmp(response->output, "xbox-install-v1") && !strcmp(response->version, game->version) &&
                  (response->known ? response->total == wire_size : response->chunked);
    const char *interrupted = "The download was interrupted. Select the game again to resume.";
    const char *error = NULL;
    if (!stream) {
        if (response->status != 404 && !response->html)
            error = interrupted;
        disconnect(response);
    }

    while (!error && offset < manifest->total) {
        if (!progress(offset, manifest->total)) {
            SDL_strlcpy(response->error, "Canceled.", sizeof(response->error));
            error = "Installation canceled.";
            break;
        }
        unsigned size = SDL_min((uint64_t)INSTALL_CHUNK, manifest->total - offset);
        bool downloaded = stream ? read_stream_chunk(response, data, size)
                                 : range_chunk(game, response, data, size, offset);
        if (!downloaded) {
            error = interrupted;
            break;
        }
        if (!write_chunk(folder, manifest, &writer, data, size)) {
            error = "Could not save the game. Check free space, then retry.";
            break;
        }
        offset += size;
    }
    if (stream)
        disconnect(response);
    close_member(&writer);
    free(data);
    return error;
}

static uint64_t install_space(char drive, const char *folder, const Manifest *manifest,
                              uint64_t cluster, bool resume)
{
    // A new install needs the game folder, the install folder and the record.
    // Keep one cluster for the temporary record used by the final rename.
    uint64_t required = cluster;
    if (!resume) {
        char root[32];
        snprintf(root, sizeof(root), "%c:\\" CACHE_ROOT, drive);
        required += GetFileAttributesA(root) == INVALID_FILE_ATTRIBUTES ? 4 * cluster : 3 * cluster;
    }
    char path[256];
    snprintf(path, sizeof(path), "%s\\game", folder);
    if (resume && GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
        required += cluster;
    for (unsigned i = 0; i < manifest->count; ++i) {
        const InstallEntry *entry = &manifest->files[i];
        if (entry->directory) {
            game_path(path, folder, entry);
            if (!resume || GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
                required += cluster;
        } else {
            required += rounded_size(entry->size, cluster);
        }
    }
    if (resume) {
        unsigned member = 0;
        uint32_t within = 0;
        uint64_t allocated = 0;
        resume_at(folder, manifest, &member, &within, cluster, &allocated);
        required -= allocated;
    }
    return required;
}

static const char *find_install_drive(const XboxGame *game, const Manifest *manifest,
                                     const CachedInstall *entries, unsigned count, char *drive,
                                     bool *resume)
{
    const CachedInstall *previous[3] = {0};
    for (unsigned i = 0; i < count; ++i) {
        const CachedInstall *entry = &entries[i];
        if (!strcmp(entry->record.game.id, game->id))
            previous[entry->drive - 'E'] = entry;
    }
    uint64_t available[3] = {0}, cluster[3] = {0}, required[3];
    bool resumable[3] = {0};
    char resume_drive = 0;
    for (unsigned i = 0; i < 3; ++i) {
        char d = 'E' + i;
        required[i] = UINT64_MAX;
        if (prefs.install_drive && prefs.install_drive != i + 1) continue;
        available[i] = disk_space(d, &cluster[i]);
        if (!cluster[i])
            continue;
        char folder[64];
        install_directory(folder, d, game->id);
        const CachedInstall *old = previous[i];
        if (!old && GetFileAttributesA(folder) != INVALID_FILE_ATTRIBUTES)
            continue;
        if (old && !old->record.ready && !strcmp(old->record.game.version, game->version) &&
            old->record.total == manifest->total && old->record.allocated == manifest->allocated) {
            resumable[i] = true;
        }
        required[i] = install_space(d, folder, manifest, cluster[i], resumable[i]);
        if (old && !resumable[i])
            available[i] += reclaimable_install(old, cluster[i]);
        if (resumable[i] && available[i] >= required[i] && !resume_drive)
            resume_drive = d;
    }

    unsigned through = 0;
    *drive = resume_drive ? resume_drive : xbox_install_drive(available, required, NULL, 0, &through);
    XboxInstallCandidate *candidates = NULL;
    if (!*drive) {
        // Preflight each destination so no games are removed for an install
        // that cannot fit. Existing copies of the selected game are handled
        // separately and only on the chosen destination.
        candidates = malloc((count + XBOX_ROM_CANDIDATE_LIMIT + 2) * sizeof(*candidates));
        if (!candidates)
            return "There is not enough memory to prepare the install.";
        unsigned eligible = 0;
        for (unsigned i = 0; i < count; ++i) {
            const CachedInstall *item = &entries[i];
            unsigned disk = item->drive - 'E';
            if (required[disk] == UINT64_MAX)
                continue;
            if (item == previous[disk]) continue;
            if (item != previous[disk] && pinned_offline_game(item->record.game.id)) continue;
            uint64_t bytes = reclaimable_install(item, cluster[disk]);
            if (bytes)
                candidates[eligible++] = (XboxInstallCandidate){item->drive, bytes,
                    item->record.ready ? item->record.last_played : item->created, i,
                    !item->record.ready};
        }
        char rom_drive = app_drive();
        if (rom_drive && required[rom_drive - 'E'] != UINT64_MAX) {
            eligible += xbox_rom_candidates(candidates + eligible, rom_drive,
                                            cluster[rom_drive - 'E']);
            for (unsigned kind = 0; kind < 2; ++kind)
                if (xbox_bundle_candidate(kind != 0, rom_drive, cluster[rom_drive - 'E'],
                                          candidates + eligible)) ++eligible;
        }
        *drive = xbox_install_drive(available, required, candidates, eligible, &through);
    }
    if (!*drive) {
        free(candidates);
        return prefs.install_drive ?
            "Not enough space on the selected install drive for this game." :
            "There is not enough free space on E:, F: or G: to install this game.";
    }

    unsigned disk = *drive - 'E';
    *resume = resumable[disk];
    const char *error = NULL;
    if (previous[disk] && !*resume && !evict(previous[disk]))
        error = "Could not replace the old version of this Xbox game.";
    for (unsigned i = 0; !error && i < through; ++i) {
        if (disk_space(*drive, &cluster[disk]) >= required[disk]) break;
        if (candidates[i].drive == *drive &&
            !remove_candidate(entries, candidates, i, through))
            error = "Could not remove an older Retro-managed game or ROM.";
    }
    free(candidates);
    if (!error && disk_space(*drive, &cluster[disk]) < required[disk])
        error = "Could not free enough space for this Xbox game.";
    return error;
}

static const char *start_install(const XboxGame *game, const char *title, const Manifest *manifest,
                                 char folder[64], InstallRecord *record)
{
    CachedInstall *entries;
    unsigned count;
    if (!list_cache(&entries, &count))
        return "There is not enough memory to prepare the install.";
    char drive;
    bool resume;
    const char *error = find_install_drive(game, manifest, entries, count, &drive, &resume);
    free(entries);
    if (error)
        return error;
    install_directory(folder, drive, game->id);

    char root[32];
    snprintf(root, sizeof(root), "%c:\\" CACHE_ROOT, drive);
    *record = (InstallRecord){.magic = RECORD_MAGIC, .game = *game, .total = manifest->total,
                             .allocated = manifest->allocated};
    SDL_strlcpy(record->title, title, sizeof(record->title));
    if (!mkdir_if_needed(root) || !mkdir_if_needed(folder))
        return "Could not create the Xbox game folder.";
    if (!save_record(folder, record)) {
        if (!resume) {
            char temp[80];
            snprintf(temp, sizeof(temp), "%s\\install.tmp", folder);
            DeleteFileA(temp);
            RemoveDirectoryA(folder);
        }
        return "Could not save the Xbox install record.";
    }
    if (!prepare_files(folder, manifest))
        return "Could not prepare the extracted game files.";
    return NULL;
}

const char *install_xbox_game(const XboxGame *game, const char *title, Response *response, char path[256],
                             Progress connecting, InstallProgress progress)
{
    if (!valid_game(game))
        return "Invalid Xbox game.";
    char url[128], folder[64];
    snprintf(url, sizeof(url), INSTALL_BASE "%s/manifest", game->id);
    bool opened = request_wait(response, prefs.address, prefs.token, url, 300000, connecting);
    Manifest manifest = {0};
    bool ready = opened && !strcmp(response->version, game->version) && read_manifest(response, &manifest);
    disconnect(response);
    const char *error = NULL;
    if (response->status == 422) {
        error = "This disc cannot be installed on the Xbox hard drive.";
        response->error[0] = 0;
    } else if (!ready) {
        error = "Could not prepare the disc. Update the server and refresh Game Center.";
    } else {
        InstallRecord record;
        error = start_install(game, title, &manifest, folder, &record);
        if (!error)
            error = transfer(game, folder, &manifest, response, progress);
        if (!error) {
            executable(path, folder);
            FILE *xbe = fopen(path, "rb");
            char sig[4];
            bool valid = xbe && fread(sig, 1, sizeof(sig), xbe) == sizeof(sig) && !memcmp(sig, "XBEH", 4);
            if (xbe)
                fclose(xbe);
            record.ready = 1;
            if (!valid || !save_record(folder, &record))
                error = "Could not verify the Xbox game installation.";
        }
    }
    free(manifest.files);
    return error;
}
#else
void scan_xbox_cache(void) {}
bool xbox_make_offline_space(uint64_t bytes) { (void)bytes; return true; }

bool xbox_cached_game(const XboxGame *game, char path[256])
{
    (void)game;
    (void)path;
    return false;
}

const char *install_xbox_game(const XboxGame *game, const char *title, Response *response, char path[256],
                             Progress connecting, InstallProgress progress)
{
    (void)game;
    (void)title;
    (void)response;
    (void)path;
    (void)connecting;
    (void)progress;
    return "Xbox installations require an Xbox hard drive.";
}
#endif
