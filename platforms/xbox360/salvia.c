#include "salvia.h"
#include "managed_space.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <utime.h>

#ifndef SALVIA_DIR
#define SALVIA_DIR "game:/salvia"
#endif
enum { FILE_PATH = 512 };

static const char *const cores[XBOX_EMULATOR_COUNT] = {
    "Snes9x2010", "Nestopia", "Gambatte", "Gambatte", "vba-next",
    "Genesis-Plus-GX", "Genesis-Plus-GX", "Genesis-Plus-GX", "beetle-pce-fast",
    "stella2014", "beetle-lynx", "beetle-ngp", "beetle-wswan", "pcsxr-360",
    "Genesis-Plus-GX", "xbox64", "fbneo", "fbneo",
};

const char *salvia_core_for_system(unsigned system)
{
    return system < XBOX_EMULATOR_COUNT ? cores[system] : NULL;
}

static bool file_size(const char *path, unsigned expected)
{
    struct stat st;
    return !stat(path, &st) && S_ISREG(st.st_mode) && st.st_size == (off_t)expected;
}

const char *salvia_executable(void)
{
    struct stat st;
    static const char path[] = SALVIA_DIR "/default.xex";
    return !stat(path, &st) && S_ISREG(st.st_mode) ? path : NULL;
}

bool salvia_available(void)
{
    return salvia_executable() != NULL;
}

static bool directories(const char *path)
{
    char copy[FILE_PATH];
    if (strlen(path) >= sizeof(copy))
        return false;
    strcpy(copy, path);
    for (char *slash = strchr(copy, '/'); slash; slash = strchr(slash + 1, '/')) {
        *slash = 0;
        struct stat st;
        if (stat(copy, &st) && mkdir(copy, 0700))
            return false;
        if (stat(copy, &st) || !S_ISDIR(st.st_mode))
            return false;
        *slash = '/';
    }
    return true;
}

static bool game_path(const Download *rom, unsigned system, const char *name,
                      char path[FILE_PATH])
{
    if (system >= XBOX_EMULATOR_COUNT || !token_valid(rom->id) || !safe_path(name))
        return false;
    char stored_name[PATH_SIZE];
    if (strlen(name) >= sizeof(stored_name))
        return false;
    strcpy(stored_name, name);
    for (char *part = stored_name; *part; ++part) {
        if (!strchr("\"<>|?*:+;,=[]\\", *part))
            continue;
        // CUE sheets refer to track filenames, so do not rename their files
        // without rewriting the sheet. Cartridge filenames are independent.
        if (xbox_emulators[system].media == DISC_IMAGE)
            return false;
        *part = '_';
    }
    int n = snprintf(path, FILE_PATH, SALVIA_DIR "/roms/%s/%.32s/%s",
                     xbox_emulators[system].folder, rom->id, stored_name);
    return n > 0 && n < FILE_PATH;
}

static bool stamp(const Download *rom, unsigned system, char path[FILE_PATH])
{
    if (system >= XBOX_EMULATOR_COUNT || !token_valid(rom->id))
        return false;
    int n = snprintf(path, FILE_PATH, SALVIA_DIR "/roms/%s/%.32s/.verified",
                     xbox_emulators[system].folder, rom->id);
    return n > 0 && n < FILE_PATH;
}

static size_t versions(const Download *rom, char out[8192])
{
    size_t used = 0;
    for (unsigned i = 0; i <= rom->track_count; ++i) {
        const char *version = i ? rom->tracks[i - 1].version : rom->version;
        size_t n = strlen(version) + 1;
        if (n > 8192 - used)
            return 0;
        memcpy(out + used, version, n);
        used += n;
    }
    return used;
}

static bool managed_rom_files(const char *folder, uint64_t block, uint64_t *bytes,
                              bool remove_files)
{
    char manifest[FILE_PATH];
    if (snprintf(manifest, sizeof(manifest), "%s/.managed", folder) >= (int)sizeof(manifest))
        return false;
    FILE *file = fopen(manifest, "rb");
    if (!file) return false;
    char line[PATH_SIZE + 32];
    bool ok = true;
    unsigned count = 0;
    if (!fgets(line, sizeof(line), file) || strcmp(line, "TTROM2\n")) ok = false;
    while (ok && fgets(line, sizeof(line), file)) {
        size_t length = strlen(line);
        if (!length || line[length - 1] != '\n') { ok = false; break; }
        line[length - 1] = 0;
        char *tab = strchr(line, '\t');
        if (!tab) { ok = false; break; }
        *tab = 0;
        char *end = NULL;
        errno = 0;
        unsigned long long expected = strtoull(line, &end, 10);
        if (errno || end != tab || !expected || expected > UINT32_MAX ||
            !safe_path(tab + 1) || ++count > MAX_DISC_TRACKS + 1) { ok = false; break; }
        char path[FILE_PATH];
        int n = snprintf(path, sizeof(path), "%s/%s", folder, tab + 1);
        if (n < 0 || n >= (int)sizeof(path)) { ok = false; break; }
        struct stat st;
#ifdef HOST
        if (lstat(path, &st)) { ok = false; break; }
#else
        if (stat(path, &st)) { ok = false; break; }
#endif
        if (!S_ISREG(st.st_mode) || st.st_size != (off_t)expected) { ok = false; break; }
        *bytes += ((uint64_t)st.st_size + block - 1) / block * block;
        if (remove_files && unlink(path)) ok = false;
    }
    if (ferror(file)) ok = false;
    fclose(file);
    if (!count || !ok) return false;
    if (remove_files) {
        char verified[FILE_PATH];
        snprintf(verified, sizeof(verified), "%s/.verified", folder);
        if (unlink(verified) || unlink(manifest)) return false;
        (void)rmdir(folder); // A user-added file keeps the folder in place.
    } else {
        *bytes += 2 * block; // .verified and .managed metadata.
    }
    return true;
}

static bool write_managed_files(const Download *rom, unsigned system, const char *verified)
{
    char folder[FILE_PATH], marker[FILE_PATH];
    if (strlen(verified) >= sizeof(folder)) return false;
    strcpy(folder, verified);
    char *last = strrchr(folder, '/');
    if (!last) return false;
    *last = 0;
    if (snprintf(marker, sizeof(marker), "%s/.managed", folder) >= (int)sizeof(marker))
        return false;
    FILE *file = fopen(marker, "wb");
    if (!file) return false;
    bool ok = fputs("TTROM2\n", file) >= 0;
    for (unsigned i = 0; ok && i <= rom->track_count; ++i) {
        char path[FILE_PATH];
        const char *name = i ? rom->tracks[i - 1].name : rom->name;
        if (!game_path(rom, system, name, path) ||
            strncmp(path, folder, strlen(folder)) || path[strlen(folder)] != '/') {
            ok = false;
            break;
        }
        unsigned size = i ? rom->tracks[i - 1].size : rom->size;
        ok = fprintf(file, "%u\t%s\n", size, path + strlen(folder) + 1) > 0;
    }
    if (fclose(file) || !ok) { remove(marker); return false; }
    return true;
}

bool salvia_managed_collect(const GodDrive *drive, const char *exclude, uint64_t block,
                            ManagedGame **list, size_t *count)
{
    if (drive != managed_app_drive()) return true;
    for (unsigned system = 0; system < XBOX_EMULATOR_COUNT; ++system) {
        const char *name = xbox_emulators[system].folder;
        bool seen = false;
        for (unsigned prior = 0; prior < system; ++prior)
            if (!strcmp(name, xbox_emulators[prior].folder)) { seen = true; break; }
        if (seen) continue;
        char root[128];
        if (snprintf(root, sizeof(root), SALVIA_DIR "/roms/%s", name) >= (int)sizeof(root))
            return false;
        DIR *dirs = opendir(root);
        if (!dirs) {
            if (errno == ENOENT) continue;
            return false;
        }
        struct dirent *entry;
        bool ok = true;
        while (ok && (entry = readdir(dirs))) {
            if (strlen(entry->d_name) != 32 || strspn(entry->d_name, "0123456789abcdefABCDEF") != 32)
                continue;
            char folder[192], stamp_path[256];
            snprintf(folder, sizeof(folder), "%s/%s", root, entry->d_name);
            if (exclude && !strcmp(exclude, folder)) continue;
            snprintf(stamp_path, sizeof(stamp_path), "%s/.verified", folder);
            struct stat stamp_info;
            if (stat(stamp_path, &stamp_info) || !S_ISREG(stamp_info.st_mode)) continue;
            uint64_t bytes = 0;
            if (!managed_rom_files(folder, block, &bytes, false) || !bytes) continue;
            ManagedGame game = {.drive = drive, .kind = MANAGED_ROM, .bytes = bytes,
                                .age = stamp_info.st_mtime > 0 ? (uint64_t)stamp_info.st_mtime * 1000 : 0};
            if (strlen(folder) >= sizeof(game.key.rom)) continue;
            strcpy(game.key.rom, folder);
            ok = managed_game_add(list, count, &game);
        }
        closedir(dirs);
        if (!ok) return false;
    }
    return true;
}

bool salvia_managed_remove(const ManagedGame *game)
{
    if (!game || game->kind != MANAGED_ROM || game->drive != managed_app_drive() ||
        strncmp(game->key.rom, SALVIA_DIR "/roms/", strlen(SALVIA_DIR "/roms/"))) return false;
    char stamp_path[FILE_PATH];
    snprintf(stamp_path, sizeof(stamp_path), "%s/.verified", game->key.rom);
    struct stat stamp_info;
    uint64_t bytes = 0;
    if (stat(stamp_path, &stamp_info) || !S_ISREG(stamp_info.st_mode) ||
        !managed_rom_files(game->key.rom, 1, &bytes, false) || !bytes) return false;
    bytes = 0;
    return managed_rom_files(game->key.rom, 1, &bytes, true);
}

void salvia_mark_played(const char *launch_data)
{
    if (!launch_data || strncmp(launch_data, "--core=", 7)) return;
    const char *rom = strstr(launch_data, "|game:\\roms\\");
    if (!rom) return;
    rom += strlen("|game:\\roms\\");
    const char *separator = strchr(rom, '\\');
    if (!separator || separator == rom) return;
    size_t system_length = (size_t)(separator - rom);
    bool known = false;
    for (unsigned i = 0; i < XBOX_EMULATOR_COUNT; ++i)
        if (strlen(xbox_emulators[i].folder) == system_length &&
            !strncmp(rom, xbox_emulators[i].folder, system_length)) { known = true; break; }
    if (!known) return;
    const char *id = separator + 1;
    if (strlen(id) < 34 || id[32] != '\\' ||
        strspn(id, "0123456789abcdefABCDEF") != 32) return;
    char marker[FILE_PATH];
    int n = snprintf(marker, sizeof(marker), SALVIA_DIR "/roms/%.*s/%.32s/.verified",
                     (int)system_length, rom, id);
    if (n < 0 || n >= (int)sizeof(marker)) return;
    struct stat st;
    if (!stat(marker, &st) && S_ISREG(st.st_mode)) (void)utime(marker, NULL);
}

bool salvia_cached(const Download *rom, unsigned system)
{
    char marker[FILE_PATH], expected[8192], actual[8192], path[FILE_PATH];
    size_t size = versions(rom, expected);
    if (!size || !stamp(rom, system, marker))
        return false;
    FILE *file = fopen(marker, "rb");
    if (!file)
        return false;
    bool same = fread(actual, 1, size, file) == size && fgetc(file) == EOF &&
                !memcmp(expected, actual, size);
    fclose(file);
    if (!same || !game_path(rom, system, rom->name, path) || !file_size(path, rom->size))
        return false;
    for (unsigned i = 0; i < rom->track_count; ++i)
        if (!game_path(rom, system, rom->tracks[i].name, path) ||
            !file_size(path, rom->tracks[i].size))
            return false;
    return true;
}

static bool fetch_file(const Server *server, Response *response, const char *id,
                       const char *version, unsigned size, const char *path, Progress progress)
{
    char url[sizeof(GAME_FILES) + 64], part[FILE_PATH];
    if (!token_valid(id) || !directories(path))
        return false;
    // The parent directory exists; use a short staging name on FATX.
    const char *last = strrchr(path, '/');
    if (!last || (size_t)(last - path) + sizeof("/download.part") > sizeof(part))
        return false;
    snprintf(part, sizeof(part), "%.*s/download.part", (int)(last - path), path);
    snprintf(url, sizeof(url), GAME_FILES "%s", id);
    bool ok = request(response, server->address, server->token, url, NULL, progress) &&
              save_game_file(response, version, size, part);
    disconnect(response);
    if (!ok) {
        remove(part);
        return false;
    }
    remove(path);
    if (rename(part, path)) {
        remove(part);
        return false;
    }
    return true;
}

const char *salvia_prepare(const Server *server, Response *response, const Download *rom,
                           unsigned system, Progress progress, char launch_data[512])
{
    char path[FILE_PATH], marker[FILE_PATH], expected[8192];
    if (!salvia_available())
        return "Install Salvia in Retro/salvia first.";
    if (system >= XBOX_EMULATOR_COUNT || !game_path(rom, system, rom->name, path) ||
        !stamp(rom, system, marker))
        return "This ROM has an unsupported file path.";
    if (!salvia_cached(rom, system)) {
#ifndef HOST
        uint64_t needed = rom->size;
        for (unsigned i = 0; i < rom->track_count; ++i) needed += rom->tracks[i].size;
        const GodDrive *drive = managed_app_drive();
        const GodDrive *chosen = NULL;
        if (!drive) return "Could not identify the Salvia install drive.";
        ManagedTarget target = {drive, needed + 16ull * 1024 * 1024};
        const char *space_error = managed_make_space(&target, 1, NULL, &chosen);
        if (space_error) return space_error;
#endif
        remove(marker);
        if (!fetch_file(server, response, rom->file, rom->version, rom->size, path, progress))
            return response->error[0] ? response->error : "ROM download failed or storage is full.";
        for (unsigned i = 0; i < rom->track_count; ++i) {
            const DownloadTrack *track = &rom->tracks[i];
            if (!game_path(rom, system, track->name, path) ||
                !fetch_file(server, response, track->file, track->version, track->size, path, progress))
                return response->error[0] ? response->error : "Disc track download failed.";
        }
        size_t size = versions(rom, expected);
        if (!size || !directories(marker))
            return "Could not finish the ROM install.";
        FILE *file = fopen(marker, "wb");
        if (!file)
            return "Could not save the ROM install record.";
        bool wrote = fwrite(expected, 1, size, file) == size;
        bool closed = fclose(file) == 0;
        if (!wrote || !closed) {
            remove(marker);
            return "Could not save the ROM install record.";
        }
    }
    if (!game_path(rom, system, rom->name, path))
        return "This ROM has an unsupported file path.";
    (void)write_managed_files(rom, system, marker);
    // After the launch, game: points at the bundled Salvia folder.
    const char *relative = path + strlen(SALVIA_DIR);
    int n = snprintf(launch_data, 512, "--core=%s|game:%s", cores[system], relative);
    if (n <= 0 || n >= 512)
        return "ROM path is too long to launch.";
    for (char *p = launch_data; *p; ++p)
        if (*p == '/')
            *p = '\\';
    return NULL;
}
