#include "salvia.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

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
