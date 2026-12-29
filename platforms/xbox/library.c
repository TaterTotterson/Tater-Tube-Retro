#include "library.h"

#include <SDL.h>
#include <string.h>

static bool ends_with(const char *text, const char *suffix)
{
    size_t len = strlen(text), end = strlen(suffix);
    if (len < end)
        return false;
    text += len - end;
    for (; *text; ++text, ++suffix) {
        char lower = *text >= 'A' && *text <= 'Z' ? *text + ('a' - 'A') : *text;
        if (lower != *suffix)
            return false;
    }
    return true;
}

bool safe_path(const char *path)
{
    for (const char *part = path, *p = path;; ++p) {
        if (*p == '/' || *p == '\0') {
            if (p == part || *part == '.' || p[-1] == ' ' || p[-1] == '.')
                return false;
            if (!*p)
                return true;
            part = p + 1;
        } else if ((unsigned char)*p < 32 || (unsigned char)*p == 127 ||
                   strchr("\\:*?\"<>|;=", *p)) {
            return false;
        }
    }
}

static bool game_path_valid(System system, const char *path)
{
    if (strlen(path) >= PATH_SIZE || !safe_path(path))
        return false;
    if (system == STELLAR)
        return ends_with(path, ".iso") || ends_with(path, ".xiso") || ends_with(path, ".cso");
    if (strncmp(path, "roms/", 5) || strchr(path + 5, '/') || strlen(path + 5) > 42)
        return false;
    return ends_with(path, ".sfc") || ends_with(path, ".smc") || ends_with(path, ".zip");
}

static void read_game(char *line, Library *library)
{
    char *title = strchr(line, '\t');
    if (!title)
        goto invalid;
    *title++ = '\0';
    char *path = strchr(title, '\t');
    if (!path)
        goto invalid;
    *path++ = '\0';

    if (strcmp(line, "snes"))
        goto invalid;

    if (!*title || strlen(title) >= TITLE_SIZE || !game_path_valid(SNES, path) ||
        library->count == MAX_GAMES)
        goto invalid;
    for (const unsigned char *c = (const unsigned char *)title; *c; ++c)
        if (*c < 32 || *c == 127)
            goto invalid;

    Game *game = &library->games[library->count++];
    game->system = SNES;
    strcpy(game->title, title);
    strcpy(game->path, path);
    return;

invalid:
    ++library->skipped;
}

bool library_read(FILE *file, Library *library)
{
    library->count = 0;
    library->skipped = 0;
    char line[TITLE_SIZE + PATH_SIZE + 16];
    size_t used = 0;
    bool invalid = false;
    for (;;) {
        int c = fgetc(file);
        if (c == '\n' || c == EOF) {
            if (invalid)
                ++library->skipped;
            else if (used > 0 && line[0] != '#') {
                if (line[used - 1] == '\r')
                    --used;
                line[used] = '\0';
                if (used)
                    read_game(line, library);
            }
            if (c == EOF)
                return !ferror(file);
            used = 0;
            invalid = false;
        } else if (!c || used == sizeof(line) - 1) {
            invalid = true;
        } else if (!invalid) {
            line[used++] = (char)c;
        }
    }
}

static void xbox_slashes(char *path)
{
    for (; *path; ++path)
        if (*path == '/')
            *path = '\\';
}

bool stellar_config(FILE *file, const Game *game)
{
    if (game->system != STELLAR || !game_path_valid(STELLAR, game->path))
        return false;
    char path[PATH_SIZE];
    strcpy(path, game->path);
    xbox_slashes(path);
    return fprintf(file, "VIRTUAL_IMAGE_FILE_PATH=\\Device\\Network\\net0\\%s\r\n", path) > 0;
}

bool n64_header_key(FILE *rom, char key[9])
{
    unsigned char header[64];
    if (fread(header, 1, sizeof(header), rom) != sizeof(header))
        return false;
    // Canonical order, byte-swapped V64, or word-swapped little-endian N64.
    const unsigned char magic[] = {0x80, 0x37, 0x12, 0x40};
    const unsigned swaps[] = {0, 1, 3};
    for (unsigned i = 0; i < sizeof(swaps) / sizeof(*swaps); ++i) {
        unsigned swap = swaps[i];
        if (header[0 ^ swap] != magic[0] || header[1 ^ swap] != magic[1] ||
            header[2 ^ swap] != magic[2] || header[3 ^ swap] != magic[3])
            continue;
        snprintf(key, 9, "%02x%02x%02x%02x", header[16 ^ swap], header[17 ^ swap],
                 header[18 ^ swap], header[19 ^ swap]);
        return true;
    }
    return false;
}

bool surreal_profile(FILE *previous, FILE *updated, const char *directory, const char *skin)
{
    if (strpbrk(directory, "\r\n"))
        return false;
    // Surreal64 reads these keys from its title profile before enumerating ROMs.
    char line[1024];
    bool first = true, settings = false, written = false;
    while (previous && fgets(line, sizeof(line), previous)) {
        if (!strchr(line, '\n') && !feof(previous))
            return false;
        char *entry = line;
        if (first && !strncmp(entry, "\xef\xbb\xbf", 3))
            entry += 3;
        first = false;
        char *key = entry + strspn(entry, " \t");
        if (*key == '[') {
            settings = !SDL_strncasecmp(key, "[Settings]", 10);
            if (settings && !written) {
                if (fprintf(updated, "[Settings]\r\nPathRoms=%s\r\n", directory) < 0 ||
                    (skin && fprintf(updated, "skinname=%s\r\n", skin) < 0))
                    return false;
                written = true;
                continue;
            }
        } else if (settings) {
            size_t length = strcspn(key, " \t=\r\n");
            if ((length == 8 && !SDL_strncasecmp(key, "PathRoms", length)) ||
                (skin && length == 8 && !SDL_strncasecmp(key, "skinname", length)))
                continue;
        }
        if (fputs(entry, updated) == EOF)
            return false;
    }
    if (previous && ferror(previous))
        return false;
    if (written)
        return true;
    return fprintf(updated, "\r\n[Settings]\r\nPathRoms=%s\r\n", directory) >= 0 &&
           (!skin || fprintf(updated, "skinname=%s\r\n", skin) >= 0);
}

static bool safe_fatx(const char *path)
{
    const char *part = path;
    for (const char *p = path;; ++p) {
        if (*p == '/' || !*p) {
            if ((size_t)(p - part) > 42)
                return false;
            if (!*p)
                return true;
            part = p + 1;
        }
    }
}

bool emulator_launch_data(EmulatorLaunch *data, const Game *game, const char *app_image)
{
    if (game->system != SNES || !safe_path(game->path) || (strncmp(game->path, "roms/", 5) && strncmp(game->path, "fbl/tater-roms/", 15)) ||
        !safe_fatx(game->path) || ends_with(game->path, ".xbe"))
        return false;

    static const char base[] = "\\Device\\Harddisk0\\Partition";
    if (strncmp(app_image, base, sizeof(base) - 1))
        return false;
    const char *volume = app_image + sizeof(base) - 1;
    if (!volume[0] || volume[1] != '\\')
        return false;
    char drive;
    switch (volume[0]) {
    case '1':
        drive = 'E';
        break;
    case '6':
        drive = 'F';
        break;
    case '7':
        drive = 'G';
        break;
    default:
        return false;
    }

    const char *file = strrchr(volume, '\\') + 1;
    size_t directory = (size_t)(file - app_image);
    if (!ends_with(file, ".xbe") || strlen(file) >= sizeof(data->return_xbe) ||
        directory >= sizeof(data->return_directory))
        return false;
    memset(data, 0, sizeof(*data));
    int rom_length = snprintf(data->rom, sizeof(data->rom), "%c:%.*s%s", drive,
                              (int)(file - volume - 1), volume + 1, game->path);
    if (rom_length < 0 || (size_t)rom_length >= sizeof(data->rom))
        return false;
    xbox_slashes(data->rom);
    memcpy(data->return_directory, app_image, directory);
    memcpy(data->return_xbe, file, strlen(file) + 1);
    data->return_directory[directory] = '\0';
    data->marker = UINT32_C(0xEE456777);
    return true;
}

bool valid_disc(const char *path)
{
    return game_path_valid(STELLAR, path);
}
