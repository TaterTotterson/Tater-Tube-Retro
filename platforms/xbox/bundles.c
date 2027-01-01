#include "bundles.h"
#include "storage.h"
#include "xbox_install.h"
#include "offline.h"
#include "file_age.h"

#include <SDL.h>
#include <ctype.h>
#include <string.h>
#ifdef HOST
#include <sys/stat.h>
#endif
#ifndef HOST
#include <windows.h>
#endif

#define DISC_DIR "roms/disc"
#define FBL_DIR "fbl/tater-roms"
#define DISC_INDEX DISC_DIR "/tater.index"
#define FBL_INDEX FBL_DIR "/tater.index"

static bool local_path(char output[PATH_SIZE], const char *relative)
{
    int size = snprintf(output, PATH_SIZE, APP_FILE("%s"), relative);
    if (size < 0 || size >= PATH_SIZE)
        return false;
    slash(output);
    return true;
}

static bool directory(const char *relative)
{
    char path[PATH_SIZE];
    if (!local_path(path, relative))
        return false;
#ifdef HOST
    struct stat status;
    return mkdir(path, 0700) == 0 || (stat(path, &status) == 0 && S_ISDIR(status.st_mode));
#else
    if (CreateDirectoryA(path, NULL))
        return true;
    DWORD attributes = GetFileAttributesA(path);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
#endif
}

static void remove_local(const char *relative)
{
    char path[PATH_SIZE];
    if (local_path(path, relative))
        remove(path);
}

static FILE *open_local(const char *relative, const char *mode)
{
    char path[PATH_SIZE];
    return local_path(path, relative) ? fopen(path, mode) : NULL;
}

static bool length_matches(const char *relative, unsigned size)
{
    FILE *file = open_local(relative, "rb");
    if (!file)
        return false;
    bool matches = !fseek(file, 0, SEEK_END) && ftell(file) == (long)size;
    fclose(file);
    return matches;
}

static void track_filename(char name[18], const Download *rom, unsigned track)
{
    const char *extension = strrchr(rom->tracks[track].name, '.');
    snprintf(name, 18, "track-%02u%s", track + 1, extension);
}

bool rewrite_cue(FILE *source, FILE *target, const Download *rom)
{
    // Rename referenced tracks to fit the FATX name limit. Only paths the
    // server associated with this game can be written to the new descriptor.
    bool seen[MAX_DISC_TRACKS] = {false};
    char line[1100];
    if (!rom->track_count || rom->track_count > MAX_DISC_TRACKS)
        return false;
    while (fgets(line, sizeof(line), source)) {
        if (strlen(line) == sizeof(line) - 1 && !strchr(line, '\n'))
            return false;
        const char *text = line;
        if (!strncmp(text, "\xef\xbb\xbf", 3))
            text += 3;
        while (*text == ' ' || *text == '\t')
            text++;
        if (SDL_strncasecmp(text, "FILE", 4) || !isspace((unsigned char)text[4])) {
            if (fputs(text, target) == EOF)
                return false;
            continue;
        }
        text += 4;
        while (*text == ' ' || *text == '\t')
            text++;
        bool quoted = *text == '"';
        if (quoted)
            text++;
        size_t length = strcspn(text, quoted ? "\"\r\n" : " \t\r\n");
        if (!length || (quoted && text[length] != '"'))
            return false;
        const char *type = text + length + (quoted ? 1 : 0);
        while (*type == ' ' || *type == '\t')
            type++;
        size_t type_length = strcspn(type, " \r\n\t");
        size_t trailer = strspn(type + type_length, " \r\n\t");
        if (type[type_length + trailer] ||
            !((type_length == 6 && !SDL_strncasecmp(type, "BINARY", 6)) ||
              (type_length == 4 && !SDL_strncasecmp(type, "WAVE", 4)) ||
              (type_length == 3 && !SDL_strncasecmp(type, "MP3", 3))))
            return false;
        if (length > 2 && !strncmp(text, "./", 2)) {
            text += 2;
            length -= 2;
        }
        unsigned index;
        for (index = 0; index < rom->track_count; ++index)
            if (strlen(rom->tracks[index].name) == length &&
                !SDL_strncasecmp(text, rom->tracks[index].name, length))
                break;
        if (index == rom->track_count)
            return false;
        seen[index] = true;
        char local[18];
        track_filename(local, rom, index);
        if (fprintf(target, "FILE \"%s\" %.*s\r\n", local, (int)type_length, type) < 0)
            return false;
    }
    for (unsigned i = 0; i < rom->track_count; ++i)
        if (!seen[i])
            return false;
    return !ferror(source);
}

static bool valid_arcade_name(const char *name)
{
    size_t length = strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_");
    return length > 0 && length <= 38 && !SDL_strcasecmp(name + length, ".zip");
}

static bool valid_disc_name(const char *name)
{
    if (strncmp(name, "tt-", 3) || strspn(name + 3, "0123456789abcdef") != 32)
        return false;
    const char *extension = name + 35;
    return !SDL_strcasecmp(extension, ".cue") || !SDL_strcasecmp(extension, ".iso") ||
           !SDL_strcasecmp(extension, ".chd") || !SDL_strcasecmp(extension, ".pbp");
}

static void primary_name(char name[43], const Download *rom)
{
    if (*rom->arcade_name)
        SDL_strlcpy(name, rom->arcade_name, 43);
    else
        snprintf(name, 43, "tt-%.32s%s", rom->id, rom->extension);
}

static void clear_bundle(bool arcade)
{
    const char *index_path = arcade ? FBL_INDEX : DISC_INDEX;
    FILE *index = open_local(index_path, "rb");
    if (index) {
        char name[45];
        if (fgets(name, sizeof(name), index)) {
            name[strcspn(name, "\r\n")] = 0;
            if (arcade ? valid_arcade_name(name) : valid_disc_name(name)) {
                char path[100];
                snprintf(path, sizeof(path), "%s/%s", arcade ? FBL_DIR : DISC_DIR, name);
                remove_local(path);
            }
        }
        fclose(index);
    }
    if (arcade) {
        remove_local(index_path);
        return;
    }
    remove_local(index_path);
    remove_local(DISC_DIR "/original.cue");
    static const char *const extensions[] = {"bin", "wav", "iso", "mp3"};
    for (unsigned i = 1; i <= MAX_DISC_TRACKS; ++i) {
        for (unsigned j = 0; j < sizeof(extensions) / sizeof(*extensions); ++j) {
            char path[100];
            snprintf(path, sizeof(path), DISC_DIR "/track-%02u.%s", i, extensions[j]);
            remove_local(path);
        }
    }
}

static uint64_t allocated_file(const char *relative, uint64_t cluster, uint64_t *age)
{
    char path[PATH_SIZE];
    uint64_t size, modified;
    if (!local_path(path, relative) || !xbox_file_info(path, &size, &modified))
        return 0;
    if (age) *age = modified;
    return (size + cluster - 1) / cluster * cluster;
}

bool xbox_bundle_candidate(bool arcade, char drive, uint64_t cluster,
                           XboxInstallCandidate *candidate)
{
    if (!cluster || !candidate) return false;
    const char *index_path = arcade ? FBL_INDEX : DISC_INDEX;
    FILE *index = open_local(index_path, "rb");
    if (!index) return false;
    char name[45];
    bool valid = fgets(name, sizeof(name), index) != NULL && fgetc(index) != EOF;
    fclose(index);
    if (!valid) return false;
    name[strcspn(name, "\r\n")] = 0;
    if (arcade ? !valid_arcade_name(name) : !valid_disc_name(name)) return false;
    char primary[100];
    snprintf(primary, sizeof(primary), "%s/%s", arcade ? FBL_DIR : DISC_DIR, name);
    static OfflineList selected;
    if (offline_load(APP_FILE("offline-selections.bin"), &selected))
        for (unsigned i = 0; i < selected.count; ++i)
            if (selected.items[i].type == 'R' && offline_chosen(&selected.items[i]) &&
                !strcmp(selected.items[i].metadata, primary)) return false;
    uint64_t age = 0;
    uint64_t bytes = allocated_file(primary, cluster, &age);
    if (!bytes) return false;
    bytes += allocated_file(index_path, cluster, NULL);
    if (!arcade) {
        bytes += allocated_file(DISC_DIR "/original.cue", cluster, NULL);
        static const char *const extensions[] = {"bin", "wav", "iso", "mp3"};
        for (unsigned i = 1; i <= MAX_DISC_TRACKS; ++i)
            for (unsigned j = 0; j < sizeof(extensions) / sizeof(*extensions); ++j) {
                char track[100];
                snprintf(track, sizeof(track), DISC_DIR "/track-%02u.%s", i, extensions[j]);
                bytes += allocated_file(track, cluster, NULL);
            }
    }
    *candidate = (XboxInstallCandidate){drive, bytes, age,
        arcade ? XBOX_ARCADE_INDEX_FLAG : XBOX_DISC_INDEX_FLAG, false};
    return true;
}

bool xbox_bundle_remove(bool arcade)
{
    const char *index_path = arcade ? FBL_INDEX : DISC_INDEX;
    FILE *index = open_local(index_path, "rb");
    if (!index) return false;
    fclose(index);
    clear_bundle(arcade);
    index = open_local(index_path, "rb");
    if (index) fclose(index);
    return index == NULL;
}

void xbox_bundle_played(const char *relative)
{
    if (strncmp(relative, DISC_DIR "/", strlen(DISC_DIR) + 1) &&
        strncmp(relative, FBL_DIR "/", strlen(FBL_DIR) + 1)) return;
    char path[PATH_SIZE];
    if (local_path(path, relative)) xbox_file_touch(path);
}

static bool index_matches(const char *path, const Download *rom)
{
    FILE *index = open_local(path, "rb");
    if (!index)
        return false;
    char line[150], expected[150];
    char name[43];
    primary_name(name, rom);
    snprintf(expected, sizeof(expected), "%s\n", name);
    bool ok = fgets(line, sizeof(line), index) && !strcmp(line, expected);
    snprintf(expected, sizeof(expected), "%s %s\n", rom->file, rom->version);
    ok = ok && fgets(line, sizeof(line), index) && !strcmp(line, expected);
    for (unsigned i = 0; ok && i < rom->track_count; ++i) {
        snprintf(expected, sizeof(expected), "%s %s\n", rom->tracks[i].file, rom->tracks[i].version);
        ok = fgets(line, sizeof(line), index) && !strcmp(line, expected);
        char name[18], track[100];
        track_filename(name, rom, i);
        snprintf(track, sizeof(track), DISC_DIR "/%s", name);
        ok = ok && length_matches(track, rom->tracks[i].size);
    }
    ok = ok && feof(index) == 0 && fgetc(index) == EOF;
    fclose(index);
    return ok;
}

static bool save_index(const char *path, const Download *rom, bool complete)
{
    FILE *index = open_local(path, "wb");
    if (!index)
        return false;
    char name[43];
    primary_name(name, rom);
    bool ok = fprintf(index, "%s\n", name) > 0;
    if (complete) {
        ok = ok && fprintf(index, "%s %s\n", rom->file, rom->version) > 0;
        for (unsigned i = 0; ok && i < rom->track_count; ++i)
            ok = fprintf(index, "%s %s\n", rom->tracks[i].file, rom->tracks[i].version) > 0;
    }
    return fclose(index) == 0 && ok;
}

static bool disk_room(const char *relative, uint64_t bytes)
{
#ifndef HOST
    char path[PATH_SIZE];
    ULARGE_INTEGER available;
    if (!local_path(path, relative) || !GetDiskFreeSpaceExA(path, &available, NULL, NULL))
        return false;
    return available.QuadPart >= (unsigned long long)bytes + 16 * 1024 * 1024;
#else
    (void)relative;
    (void)bytes;
    return true;
#endif
}

const char *prepare_game_bundle(const Download *rom, Game *game, GameTransfer transfer)
{
    bool arcade = *rom->arcade_name;
    bool cue = rom->track_count != 0;
    const char *dir = arcade ? FBL_DIR : DISC_DIR;
    const char *index = arcade ? FBL_INDEX : DISC_INDEX;
    if ((arcade && !valid_arcade_name(rom->arcade_name)) ||
        (!arcade && !cue && SDL_strcasecmp(rom->extension, ".iso") &&
         SDL_strcasecmp(rom->extension, ".chd") && SDL_strcasecmp(rom->extension, ".pbp")) ||
        rom->track_count > MAX_DISC_TRACKS)
        return "Unsupported game files.";
    if ((!arcade && !directory("roms")) || !directory(dir))
        return "Could not prepare the Xbox game folder.";

    char name[43];
    primary_name(name, rom);
    snprintf(game->path, sizeof(game->path), "%s/%s", dir, name);

    char local[PATH_SIZE];
    bool present = cue ? local_path(local, game->path) && exists(local)
                       : length_matches(game->path, rom->size);
    if (present && index_matches(index, rom))
        return NULL;

    clear_bundle(arcade);
    uint64_t total = rom->size;
    for (unsigned i = 0; i < rom->track_count; ++i)
        total += rom->tracks[i].size;
    if (!xbox_make_offline_space(total) || !disk_room(dir, total))
        return "There is not enough free space for this game.";
    // Record the arcade filename before transfer so a retry can remove
    // an interrupted download. The entry becomes reusable only on success.
    if (!save_index(index, rom, false))
        return "Could not save the Xbox download index.";
    const char *primary = cue ? DISC_DIR "/original.cue" : game->path;
    char path[PATH_SIZE];
    bool ok = local_path(path, primary) && transfer(rom->file, rom->version, rom->size, path);
    if (ok && cue) {
        FILE *source = open_local(primary, "rb");
        FILE *target = open_local(game->path, "wb");
        ok = source && target && rewrite_cue(source, target, rom);
        if (source)
            fclose(source);
        if (target && fclose(target))
            ok = false;
        remove_local(primary);
        if (!ok) {
            clear_bundle(arcade);
            return "This disc's CUE sheet could not be prepared.";
        }
    }
    for (unsigned i = 0; ok && i < rom->track_count; ++i) {
        char name[18], relative[100];
        track_filename(name, rom, i);
        snprintf(relative, sizeof(relative), DISC_DIR "/%s", name);
        const DownloadTrack *track = rom->tracks + i;
        ok = local_path(path, relative) && transfer(track->file, track->version, track->size, path);
    }
    if (!ok || !save_index(index, rom, true)) {
        clear_bundle(arcade);
        return "Download incomplete. Refresh Game Center and try again.";
    }
    return NULL;
}
