#include "guide_library.h"
#include "god.h"
#include "god_storage.h"
#include "emulators.h"
#include "salvia.h"

#include <dirent.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <xsdk/log.h>

enum { HEADER_SIZE = 0x511 };
static const char library_path[] = "game:/guide-library.bin";
static const char recent_path[] = "game:/guide-recent.bin";
static const char apps_path[] = "game:/guide-apps.bin";

typedef GuideGameRecord GuideGame;
typedef struct {
    GuideGame *games;
    unsigned count, capacity;
} GuideLibrary;

static bool file_is_regular(const char *path)
{
    struct stat st;
    return !stat(path, &st) && S_ISREG(st.st_mode);
}

static bool is_dir(const char *path)
{
    struct stat st;
    return !stat(path, &st) && S_ISDIR(st.st_mode);
}

static bool hex8(const char *value)
{
    if (strlen(value) != 8) return false;
    for (unsigned i = 0; i < 8; ++i)
        if (!((value[i] >= '0' && value[i] <= '9') ||
              (value[i] >= 'A' && value[i] <= 'F') ||
              (value[i] >= 'a' && value[i] <= 'f'))) return false;
    return true;
}

static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void clean_text(char *out, size_t capacity, const char *source)
{
    size_t used = 0;
    while (*source && used + 1 < capacity) {
        unsigned char c = (unsigned char)*source++;
        out[used++] = c < 32 || c == 127 ? ' ' : (char)c;
    }
    out[used] = 0;
}

static bool add_game(GuideLibrary *library, char kind, const char *title, const char *path)
{
    if (library->count == GUIDE_GAME_LIMIT || !title[0] || !path[0] ||
        strlen(path) >= GUIDE_GAME_PATH_SIZE) return false;
    if (library->count == library->capacity) {
        unsigned next = library->capacity ? library->capacity * 2 : 64;
        GuideGame *grown = realloc(library->games, (size_t)next * sizeof(*grown));
        if (!grown) return false;
        library->games = grown;
        library->capacity = next;
    }
    GuideGame *game = &library->games[library->count++];
    memset(game, 0, sizeof(*game));
    game->kind = kind;
    clean_text(game->title, sizeof(game->title), title);
    memcpy(game->path, path, strlen(path) + 1);
    return true;
}

static void package_title(const unsigned char header[HEADER_SIZE], char out[GUIDE_GAME_TITLE_SIZE])
{
    unsigned used = 0;
    for (unsigned i = 0x411; i + 1 < HEADER_SIZE && used + 4 < GUIDE_GAME_TITLE_SIZE; i += 2) {
        unsigned code = (unsigned)header[i] << 8 | header[i + 1];
        if (!code) break;
        if (code < 32 || (code >= 0xD800 && code <= 0xDFFF)) code = ' ';
        if (code < 0x80) out[used++] = (char)code;
        else if (code < 0x800) {
            out[used++] = (char)(0xC0 | code >> 6);
            out[used++] = (char)(0x80 | (code & 63));
        } else {
            out[used++] = (char)(0xE0 | code >> 12);
            out[used++] = (char)(0x80 | ((code >> 6) & 63));
            out[used++] = (char)(0x80 | (code & 63));
        }
    }
    out[used] = 0;
}

static void scan_packages(GuideLibrary *library, const GodDrive *drive, const char *title_id,
                          const char *type_dir, uint32_t expected_type, char kind)
{
    char folder[GUIDE_GAME_PATH_SIZE];
    int n = snprintf(folder, sizeof(folder), "%s" GOD_CONTENT "/%s/%s",
                     drive->root, title_id, type_dir);
    if (n < 0 || (size_t)n >= sizeof(folder)) return;
    DIR *dir = opendir(folder);
    if (!dir) return;
    struct dirent *entry;
    while ((entry = readdir(dir)) && library->count < GUIDE_GAME_LIMIT) {
        if (entry->d_name[0] == '.' || (kind == 'G' && strlen(entry->d_name) > 37))
            continue;
        char path[GUIDE_GAME_PATH_SIZE];
        n = snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name);
        if (n < 0 || (size_t)n >= sizeof(path) || !file_is_regular(path)) continue;
        unsigned char header[HEADER_SIZE];
        FILE *file = fopen(path, "rb");
        bool read = file && fread(header, 1, sizeof(header), file) == sizeof(header);
        if (file) fclose(file);
        if (!read || (memcmp(header, "LIVE", 4) && memcmp(header, "CON ", 4) &&
                      memcmp(header, "PIRS", 4)) || be32(header + 0x344) != expected_type)
            continue;
        char actual[9];
        snprintf(actual, sizeof(actual), "%08X", be32(header + 0x360));
        if (strcasecmp(actual, title_id)) continue;
        if (kind == 'G') {
            char data[GUIDE_GAME_PATH_SIZE + 6];
            snprintf(data, sizeof(data), "%s.data", path);
            if (!is_dir(data)) continue;
        }
        char title[GUIDE_GAME_TITLE_SIZE];
        package_title(header, title);
        if (!title[0]) snprintf(title, sizeof(title), "%s", title_id);
        (void)add_game(library, kind, title, path);
    }
    closedir(dir);
}

static void scan_content(GuideLibrary *library)
{
    uint32_t mounted = god_mounted_drives();
    for (unsigned drive = 0; drive < GOD_DRIVE_COUNT; ++drive) {
        if (!(mounted & (1u << drive))) continue;
        char root[GUIDE_GAME_PATH_SIZE];
        int n = snprintf(root, sizeof(root), "%s" GOD_CONTENT, god_drives[drive].root);
        if (n < 0 || (size_t)n >= sizeof(root)) continue;
        DIR *dir = opendir(root);
        if (!dir) continue;
        struct dirent *entry;
        while ((entry = readdir(dir)) && library->count < GUIDE_GAME_LIMIT) {
            if (!hex8(entry->d_name) || !strcmp(entry->d_name, "00000000")) continue;
            scan_packages(library, &god_drives[drive], entry->d_name, "00007000", 0x00007000, 'G');
            scan_packages(library, &god_drives[drive], entry->d_name, "000D0000", 0x000D0000, 'A');
            if (!strcasecmp(entry->d_name, "584E07D2"))
                scan_packages(library, &god_drives[drive], entry->d_name,
                              "00000002", 0x00000002, 'I');
        }
        closedir(dir);
    }
}

static const char *core_for_folder(const char *folder, const char *filename)
{
    const char *ext = strrchr(filename, '.');
    if (!ext) return NULL;
    for (unsigned i = 0; i < XBOX_EMULATOR_COUNT; ++i)
        if (!strcmp(xbox_emulators[i].folder, folder) &&
            emulator_file_type(&xbox_emulators[i], ext))
            return salvia_core_for_system(i);
    return NULL;
}

static void scan_roms(GuideLibrary *library)
{
    static const char root[] = "game:/salvia/roms";
    if (!salvia_available()) return;
    DIR *systems = opendir(root);
    if (!systems) return;
    struct dirent *system;
    while ((system = readdir(systems)) && library->count < GUIDE_GAME_LIMIT) {
        if (system->d_name[0] == '.') continue;
        char folder[GUIDE_GAME_PATH_SIZE];
        int n = snprintf(folder, sizeof(folder), "%s/%s", root, system->d_name);
        if (n < 0 || (size_t)n >= sizeof(folder)) continue;
        DIR *ids = opendir(folder);
        if (!ids) continue;
        struct dirent *id;
        while ((id = readdir(ids)) && library->count < GUIDE_GAME_LIMIT) {
            if (id->d_name[0] == '.') continue;
            char game_dir[GUIDE_GAME_PATH_SIZE], marker[GUIDE_GAME_PATH_SIZE];
            n = snprintf(game_dir, sizeof(game_dir), "%s/%s", folder, id->d_name);
            if (n < 0 || (size_t)n >= sizeof(game_dir) || !is_dir(game_dir)) continue;
            n = snprintf(marker, sizeof(marker), "%s/.verified", game_dir);
            if (n < 0 || (size_t)n >= sizeof(marker) || !file_is_regular(marker)) continue;
            DIR *files = opendir(game_dir);
            if (!files) continue;
            struct dirent *file;
            while ((file = readdir(files))) {
                if (file->d_name[0] == '.') continue;
                const char *core = core_for_folder(system->d_name, file->d_name);
                if (!core) continue;
                char rom[GUIDE_GAME_PATH_SIZE], launch[GUIDE_GAME_PATH_SIZE];
                n = snprintf(rom, sizeof(rom), "%s/%s", game_dir, file->d_name);
                if (n < 0 || (size_t)n >= sizeof(rom) || !file_is_regular(rom)) continue;
                n = snprintf(launch, sizeof(launch), "--core=%s|game:%s", core,
                             rom + sizeof("game:/salvia") - 1);
                if (n < 0 || (size_t)n >= sizeof(launch)) continue;
                for (char *p = launch; *p; ++p) if (*p == '/') *p = '\\';
                char title[GUIDE_GAME_TITLE_SIZE], label_path[GUIDE_GAME_PATH_SIZE];
                n = snprintf(label_path, sizeof(label_path), "%s/.tater-title", game_dir);
                FILE *label = n > 0 && (size_t)n < sizeof(label_path)
                            ? fopen(label_path, "rb") : NULL;
                if (label) {
                    size_t bytes = fread(title, 1, sizeof(title) - 1, label);
                    title[bytes] = 0;
                    fclose(label);
                } else {
                    clean_text(title, sizeof(title), file->d_name);
                    char *dot = strrchr(title, '.');
                    if (dot) *dot = 0;
                }
                (void)add_game(library, 'R', title, launch);
                break;
            }
            closedir(files);
        }
        closedir(ids);
    }
    closedir(systems);
}

static bool xex_file(const char *name)
{
    const char *extension = strrchr(name, '.');
    return extension && !strcasecmp(extension, ".xex");
}

static void scan_app_folder(GuideLibrary *apps, const char *folder,
                            const char *folder_name, unsigned depth, unsigned *budget)
{
    if (apps->count >= GUIDE_APP_LIMIT || !*budget) return;
    char default_xex[GUIDE_GAME_PATH_SIZE];
    int n = snprintf(default_xex, sizeof(default_xex), "%s/default.xex", folder);
    bool has_default = n > 0 && (size_t)n < sizeof(default_xex) &&
                       file_is_regular(default_xex);
    if (has_default) (void)add_game(apps, 'X', folder_name, default_xex);
    DIR *dir = opendir(folder);
    if (!dir) return;
    struct dirent *entry;
    while ((entry = readdir(dir)) && *budget && apps->count < GUIDE_APP_LIMIT) {
        --*budget;
        const char *name = entry->d_name;
        if (name[0] == '.' || strpbrk(name, ":/\\")) continue;
        char path[GUIDE_GAME_PATH_SIZE];
        n = snprintf(path, sizeof(path), "%s/%s", folder, name);
        if (n < 0 || (size_t)n >= sizeof(path)) continue;
        if (is_dir(path)) {
            // A folder with default.xex is one app; descend through grouping
            // folders only, so asset and helper XEX files do not fill the list.
            if (!has_default && depth < 3)
                scan_app_folder(apps, path, name, depth + 1, budget);
        } else if (!has_default && xex_file(name) && file_is_regular(path)) {
            char title[GUIDE_GAME_TITLE_SIZE];
            clean_text(title, sizeof(title), name);
            char *dot = strrchr(title, '.');
            if (dot) *dot = 0;
            (void)add_game(apps, 'X', title, path);
        }
    }
    closedir(dir);
}

static void scan_apps(GuideLibrary *apps)
{
    unsigned budget = 8192;
    uint32_t mounted = god_mounted_drives();
    for (unsigned drive = 0; drive < GOD_DRIVE_COUNT && budget &&
                             apps->count < GUIDE_APP_LIMIT; ++drive) {
        if (!(mounted & (1u << drive))) continue;
        char root[GUIDE_GAME_PATH_SIZE];
        int n = snprintf(root, sizeof(root), "%s/", god_drives[drive].root);
        if (n < 0 || (size_t)n >= sizeof(root)) continue;
        DIR *dir = opendir(root);
        if (!dir) continue;
        struct dirent *entry;
        while ((entry = readdir(dir)) && budget && apps->count < GUIDE_APP_LIMIT) {
            --budget;
            const char *name = entry->d_name;
            if (strcasecmp(name, "App") && strcasecmp(name, "Apps") &&
                strcasecmp(name, "Applications") && strcasecmp(name, "Homebrew"))
                continue;
            char path[GUIDE_GAME_PATH_SIZE];
            n = snprintf(path, sizeof(path), "%s%s", root, name);
            if (n > 0 && (size_t)n < sizeof(path) && is_dir(path))
                scan_app_folder(apps, path, name, 0, &budget);
        }
        closedir(dir);
    }
}

static int game_order(const void *a, const void *b)
{
    const GuideGame *left = a, *right = b;
    int title = strcasecmp(left->title, right->title);
    return title ? title : strcmp(left->path, right->path);
}

static void publish_index(const char *part, const char *target,
                          const char *magic, const GuideLibrary *library,
                          const char *description)
{
    FILE *file = fopen(part, "wb");
    if (!file) return;
    GuideGameHeader header = {.count = library->count};
    memcpy(header.magic, magic, 6);
    bool written = fwrite(&header, sizeof(header), 1, file) == 1 &&
                   (!library->count ||
                    fwrite(library->games, sizeof(*library->games), library->count, file)
                    == library->count);
    if (fclose(file) || !written || rename(part, target))
        xsdk_log_write("Retro Guide: could not publish %s index", description);
    else
        xsdk_log_write("Retro Guide: indexed %u %s", library->count, description);
}

static void remove_old_rom_recents(void)
{
    FILE *old = fopen(recent_path, "rb");
    if (!old) return;
    GuideGameHeader header;
    GuideGame recent[GUIDE_RECENT_LIMIT];
    bool valid = fread(&header, sizeof(header), 1, old) == 1 &&
                 !memcmp(header.magic, "TTRCB2", 6) &&
                 header.count <= GUIDE_RECENT_LIMIT &&
                 fread(recent, sizeof(*recent), header.count, old) == header.count;
    fclose(old);
    if (!valid) return;
    unsigned kept = 0;
    for (unsigned i = 0; i < header.count; ++i) {
        if (recent[i].kind == 'R' &&
            (!memchr(recent[i].path, 0, sizeof(recent[i].path)) ||
             !strstr(recent[i].path, "|game:\\roms\\")))
            continue;
        recent[kept++] = recent[i];
    }
    if (kept == header.count) return;
    FILE *file = fopen("game:/guide-recent.part", "wb");
    if (!file) return;
    header.count = kept;
    bool written = fwrite(&header, sizeof(header), 1, file) == 1 &&
                   (!kept || fwrite(recent, sizeof(*recent), kept, file) == kept);
    if (fclose(file) || !written || rename("game:/guide-recent.part", recent_path))
        xsdk_log_write("Retro Guide: could not clear old Salvia recents");
}

static void *scan_library(void *unused)
{
    (void)unused;
    GuideLibrary library = {0}, apps = {0};
    scan_content(&library);
    scan_roms(&library);
    scan_apps(&apps);
    if (library.count > 1)
        qsort(library.games, library.count, sizeof(*library.games), game_order);
    if (apps.count > 1)
        qsort(apps.games, apps.count, sizeof(*apps.games), game_order);
    publish_index("game:/guide-library.part", library_path, "TTGLB2", &library,
                  "installed games and ROMs");
    publish_index("game:/guide-apps.part", apps_path, "TTAPB1", &apps,
                  "installed apps");
    free(library.games);
    free(apps.games);
    return NULL;
}

void guide_library_start(void)
{
    remove_old_rom_recents();
    pthread_t thread;
    if (!pthread_create(&thread, NULL, scan_library, NULL))
        (void)pthread_detach(thread);
}

static void save_rom_title(const char *title, const char *launch)
{
    const char *rom = strchr(launch, '|');
    static const char prefix[] = "game:\\roms\\";
    if (!rom || strncmp(rom + 1, prefix, sizeof(prefix) - 1)) return;
    char path[GUIDE_GAME_PATH_SIZE];
    int n = snprintf(path, sizeof(path), "game:/salvia/%s", rom + 1 + sizeof("game:\\") - 1);
    if (n < 0 || (size_t)n >= sizeof(path)) return;
    for (char *p = path; *p; ++p) if (*p == '\\') *p = '/';
    char *last = strrchr(path, '/');
    if (!last || (size_t)(last - path) + sizeof("/.tater-title") >= sizeof(path)) return;
    snprintf(last, sizeof(path) - (size_t)(last - path), "/.tater-title");
    FILE *file = fopen(path, "wb");
    if (!file) return;
    char clean[GUIDE_GAME_TITLE_SIZE];
    clean_text(clean, sizeof(clean), title);
    (void)fwrite(clean, 1, strlen(clean), file);
    (void)fclose(file);
}

void guide_library_record(char kind, const char *title, const char *path)
{
    if ((kind != 'G' && kind != 'A' && kind != 'I' && kind != 'R') ||
        !title || !path || strlen(path) >= GUIDE_GAME_PATH_SIZE) return;
    GuideGame recent[GUIDE_RECENT_LIMIT] = {0};
    unsigned count = 0;
    recent[0].kind = kind;
    clean_text(recent[0].title, sizeof(recent[0].title), title);
    strcpy(recent[0].path, path);
    count = 1;
    FILE *old = fopen(recent_path, "rb");
    if (old) {
        GuideGameHeader header;
        if (fread(&header, sizeof(header), 1, old) == 1 &&
            !memcmp(header.magic, "TTRCB2", 6) && header.count <= GUIDE_RECENT_LIMIT)
            for (unsigned i = 0; i < header.count && count < GUIDE_RECENT_LIMIT; ++i) {
                GuideGame previous;
                if (fread(&previous, sizeof(previous), 1, old) != 1) break;
                if (!memchr(previous.title, 0, sizeof(previous.title)) ||
                    !memchr(previous.path, 0, sizeof(previous.path)) ||
                    !strcmp(previous.path, path)) continue;
                recent[count++] = previous;
            }
        fclose(old);
    }
    FILE *file = fopen("game:/guide-recent.part", "wb");
    if (file) {
        GuideGameHeader header = {.magic = "TTRCB2", .count = count};
        bool ok = fwrite(&header, sizeof(header), 1, file) == 1 &&
                  fwrite(recent, sizeof(*recent), count, file) == count;
        if (fclose(file) || !ok || rename("game:/guide-recent.part", recent_path))
            xsdk_log_write("Retro Guide: could not update recent games");
    }
    if (kind == 'R') save_rom_title(title, path);
}
