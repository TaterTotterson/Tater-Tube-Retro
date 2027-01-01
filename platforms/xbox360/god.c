#include "god.h"
#include "god_storage.h"
#include "paused_cache.h"
#include "catalog.h"
#ifndef HOST
#include "offline.h"
#endif

#include <bearssl_hash.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#ifndef HOST
#include <xsdk/kernel.h>
#endif
#define INSTALL_URL "/api/v1/player/games/xbox360/"

const GodDrive god_drives[GOD_DRIVE_COUNT] = {
#ifdef HOST
    {".", NULL, "Internal hard drive"},
    {"./usb0", NULL, "USB 0"},
    {"./usb1", NULL, "USB 1"},
    {"./usb2", NULL, "USB 2"},
#else
    {"hdd:", "\\Device\\Harddisk0\\Partition1", "Internal hard drive"},
    {"usb0:", "\\Device\\Mass0", "USB 0"},
    {"usb1:", "\\Device\\Mass1", "USB 1"},
    {"usb2:", "\\Device\\Mass2", "USB 2"},
#endif
};

enum { CHUNK = 1024 * 1024, MAX_MEMBERS = XBOX360_MAX_MEMBERS, HEADER_BYTES = 52, PATH_BYTES = GOD_PACKAGE_PATH_SIZE };
enum { DOWNLOADING = 1, PUBLISHING, INSTALLED, EVICTING };

typedef struct {
    char title[9], package[38];
} Key;

typedef struct {
    Key key;
    char version[65];
    uint32_t count, sizes[MAX_MEMBERS];
} Manifest;

typedef struct {
    char magic[8];
    Manifest game;
    uint32_t phase;
    uint64_t last_use;
} Record;

typedef struct {
    const GodDrive *drive;
    char cache[PATH_BYTES], content[PATH_BYTES];
    char staged_header[PATH_BYTES], staged_data[PATH_BYTES];
    char header[PATH_BYTES], data[PATH_BYTES];
} Paths;

typedef struct {
    Key key;
    uint64_t last_use, bytes;
} Candidate;

typedef struct {
    const GodDrive *drive;
    uint64_t need, available;
    bool resume;
} InstallTarget;

static const char record_magic[8] = "TT360C1";
static unsigned char chunk[CHUNK];

static int entry_stat(const char *path, struct stat *info)
{
#ifdef HOST
    return lstat(path, info);
#else
    return stat(path, info); // FATX has no filesystem symlinks.
#endif
}

static bool hex_field(const char *s, size_t capacity, size_t minimum)
{
    size_t length = strnlen(s, capacity);
    return length >= minimum && length < capacity && strspn(s, "0123456789abcdefABCDEF") == length;
}

static bool key_valid(const Key *key)
{
    return hex_field(key->title, sizeof(key->title), 8) && strcmp(key->title, "00000000") &&
           hex_field(key->package, sizeof(key->package), 8);
}

static bool manifest_valid(const Manifest *game)
{
    if (!key_valid(&game->key) || !hex_field(game->version, sizeof(game->version), 64) ||
        game->count < 2 || game->count > MAX_MEMBERS || game->sizes[0] < 0xad0e || game->sizes[0] > CHUNK)
        return false;
    for (unsigned i = 1; i < game->count; ++i)
        if (!game->sizes[i] || game->sizes[i] > 1u << 30)
            return false;
    return true;
}

static void make_paths(Paths *paths, const GodDrive *drive, const Key *key)
{
    paths->drive = drive;
    snprintf(paths->cache, PATH_BYTES, "%s" GOD_CACHE "/%s/%s", drive->root, key->title, key->package);
    snprintf(paths->content, PATH_BYTES, "%s" GOD_CONTENT "/%s/00007000", drive->root, key->title);
    snprintf(paths->staged_header, PATH_BYTES, "%s" GOD_CACHE "/%s/%s/header", drive->root, key->title, key->package);
    snprintf(paths->staged_data, PATH_BYTES, "%s" GOD_CACHE "/%s/%s/data", drive->root, key->title, key->package);
    snprintf(paths->header, PATH_BYTES, "%s" GOD_CONTENT "/%s/00007000/%s", drive->root, key->title, key->package);
    snprintf(paths->data, PATH_BYTES, "%s" GOD_CONTENT "/%s/00007000/%s.data", drive->root, key->title, key->package);
}

static bool mkdirs(const char *path)
{
    char folder[PATH_BYTES];
    size_t length = strlen(path);
    if (length >= sizeof(folder))
        return false;
    memcpy(folder, path, length + 1);
    for (char *end = strchr(folder, '/'); end;) {
        end = strchr(end + 1, '/');
        if (end)
            *end = '\0';
        if (mkdir(folder, 0700)) {
            struct stat info;
            if (errno != EEXIST || entry_stat(folder, &info) || !S_ISDIR(info.st_mode))
                return false;
        }
        if (end)
            *end = '/';
    }
    return true;
}

// -1 identifies an unreadable path or an unexpected object, 0 a missing file.
static int64_t file_bytes(const char *path)
{
    struct stat info;
    if (entry_stat(path, &info))
        return errno == ENOENT ? 0 : -1;
    return S_ISREG(info.st_mode) ? info.st_size : -1;
}

static bool absent(const char *path)
{
    struct stat info;
    return entry_stat(path, &info) && errno == ENOENT;
}

static bool publish_move(const GodDrive *drive, const char *from, const char *to)
{
#ifdef HOST
    (void)drive;
    return absent(to) && !rename(from, to);
#else
    // xsdk's POSIX rename replaces a destination. Package publication uses
    // the kernel's exclusive rename so an existing install wins a collision.
    size_t prefix = strlen(drive->root);
    char source[PATH_BYTES + 64], target[PATH_BYTES + 64];
    int source_length = snprintf(source, sizeof(source), "%s%s", drive->device, from + prefix);
    int target_length = snprintf(target, sizeof(target), "%s%s", drive->device, to + prefix);
    if (source_length < 0 || (size_t)source_length >= sizeof(source) ||
        target_length < 0 || (size_t)target_length >= sizeof(target))
        return false;
    for (char *p = source; *p; ++p)
        if (*p == '/')
            *p = '\\';
    for (char *p = target; *p; ++p)
        if (*p == '/')
            *p = '\\';
    ANSI_STRING name = {(uint16_t)source_length, (uint16_t)(source_length + 1), source};
    OBJECT_ATTRIBUTES attributes = {.name = &name};
    HANDLE handle;
    IO_STATUS_BLOCK io;
    if (!NT_SUCCESS(NtCreateFile(&handle, DELETE | SYNCHRONIZE, &attributes, &io, NULL,
                                 FILE_ATTRIBUTE_NORMAL, 0, FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT)))
        return false;
    const FILE_RENAME_INFORMATION rename_to = {
        .name = {(uint16_t)target_length, (uint16_t)(target_length + 1), target},
    };
    NTSTATUS status = NtSetInformationFile(handle, &io, &rename_to, sizeof(rename_to), FILE_RENAME_INFORMATION_CLASS);
    NTSTATUS closed = NtClose(handle);
    return NT_SUCCESS(status) && NT_SUCCESS(closed);
#endif
}

static void member_path(char path[PATH_BYTES], const Paths *paths, bool staging, unsigned part)
{
    if (!part) {
        strcpy(path, staging ? paths->staged_header : paths->header);
        return;
    }
    snprintf(path, PATH_BYTES, "%.160s/Data%04u", staging ? paths->staged_data : paths->data, part - 1);
}

static bool record_read(const Paths *paths, const Key *key, Record *record)
{
    char path[PATH_BYTES];
    snprintf(path, sizeof(path), "%.160s/install.bin", paths->cache);
    FILE *file = fopen(path, "rb");
    if (!file)
        return false;
    bool ok = fread(record, sizeof(*record), 1, file) == 1 && fgetc(file) == EOF && !ferror(file);
    fclose(file);
    return ok && !memcmp(record->magic, record_magic, sizeof(record_magic)) &&
           record->phase >= DOWNLOADING && record->phase <= EVICTING && manifest_valid(&record->game) &&
           !strcmp(key->title, record->game.key.title) && !strcmp(key->package, record->game.key.package);
}

static bool record_write(const Paths *paths, const Record *record)
{
    char path[PATH_BYTES], temporary[PATH_BYTES];
    snprintf(path, sizeof(path), "%.160s/install.bin", paths->cache);
    snprintf(temporary, sizeof(temporary), "%.160s/install.tmp", paths->cache);
    FILE *file = fopen(temporary, "wb");
    if (!file)
        return false;
    bool ok = fwrite(record, sizeof(*record), 1, file) == 1 && !fflush(file) && !fsync(fileno(file));
    bool closed = fclose(file) == 0;
    if (ok && closed && !rename(temporary, path))
        return true;
    unlink(temporary);
    return false;
}

static bool complete_payload(Response *response)
{
    if (response->known)
        return response->received == response->total;
    // A server or proxy can frame the response with chunks or connection
    // close. Reject trailing bytes even when it omits Content-Length.
    unsigned char extra;
    return receive(response, &extra, 1) == 0;
}

static bool read_manifest(const Server *server, Response *response, const char *id,
                          Manifest *game, Progress connecting)
{
    char url[160];
    snprintf(url, sizeof(url), INSTALL_URL "%s/manifest", id);
    unsigned char header[HEADER_BYTES];
    bool ok = request(response, server->address, server->token, url, NULL, connecting) &&
              exact(response, header, sizeof(header)) && !memcmp(header, "GOD1", 4) &&
              token_valid(response->version);
    if (ok) {
        memcpy(game->key.title, header + 4, 8);
        memcpy(game->key.package, header + 12, sizeof(game->key.package));
        strcpy(game->version, response->version);
        game->count = (header[50] << 8) | header[51];
        ok = game->count >= 2 && game->count <= MAX_MEMBERS &&
             (!response->known || response->total == HEADER_BYTES + game->count * 4);
        for (unsigned i = 0; ok && i < game->count; ++i) {
            unsigned char field[4];
            ok = exact(response, field, sizeof(field));
            if (ok)
                game->sizes[i] = (uint32_t)field[0] << 24 | (uint32_t)field[1] << 16 |
                                 (uint32_t)field[2] << 8 | field[3];
        }
    }
    ok = ok && complete_payload(response);
    disconnect(response);
    return ok && manifest_valid(game);
}

static bool verify_chunk(const char *expected, size_t size)
{
    static const char hex[] = "0123456789abcdef";
    unsigned char digest[32];
    char actual[65];
    br_sha256_context sha;
    br_sha256_init(&sha);
    br_sha256_update(&sha, chunk, size);
    br_sha256_out(&sha, digest);
    for (unsigned i = 0; i < sizeof(digest); ++i) {
        actual[2 * i] = hex[digest[i] >> 4];
        actual[2 * i + 1] = hex[digest[i] & 15];
    }
    actual[64] = '\0';
    return !strcmp(expected, actual);
}

static bool fetch_chunk(const Server *server, Response *response, const char *id,
                        const Manifest *game, unsigned part, uint32_t offset, size_t size,
                        Progress connecting)
{
    char url[260];
    snprintf(url, sizeof(url), INSTALL_URL "%s/data?version=%s&part=%u&offset=%u",
             id, game->version, part, (unsigned)offset);
    bool ok = request(response, server->address, server->token, url, NULL, connecting);
    if (ok && strcmp(response->version, game->version)) {
        snprintf(response->error, sizeof(response->error), "The game changed on the server. Select it again to resume.");
        ok = false;
    }
    if (ok && ((response->known && response->total != size) || !exact(response, chunk, size) ||
               !complete_payload(response))) {
        if (!response->error[0])
            snprintf(response->error, sizeof(response->error), "The server sent an unexpected block size. Retry to resume.");
        ok = false;
    }
    if (ok)
        ok = verify_chunk(response->sha256, size);
    disconnect(response);
    return ok;
}

static uint32_t resume_offset(uint32_t have, uint32_t size)
{
    return have == size ? size : have < size ? have / CHUNK * CHUNK : 0;
}

static const char *download(const Server *server, Response *response, const char *id,
                            const Manifest *game, const Paths *paths, Progress connecting,
                            GameProgress progress)
{
    uint64_t total = 0, done = 0;
    for (unsigned i = 0; i < game->count; ++i)
        total += game->sizes[i];
    for (unsigned i = 0; i < game->count; ++i) {
        char path[PATH_BYTES];
        member_path(path, paths, true, i);
        int64_t bytes = file_bytes(path);
        if (bytes < 0 || bytes > game->sizes[i])
            return "An Xbox 360 staging file is invalid.";
        uint32_t offset = resume_offset((uint32_t)bytes, game->sizes[i]);
        done += offset;
        if (offset == game->sizes[i])
            continue;
        int fd = open(path, O_WRONLY | O_CREAT, 0600);
        if (fd < 0)
            return "Could not open an Xbox 360 staging file.";
        if ((bytes != offset && ftruncate(fd, offset)) || lseek(fd, offset, SEEK_SET) != (off_t)offset) {
            close(fd);
            return "Could not resume the Xbox 360 download.";
        }
        const char *error = NULL;
        while (offset < game->sizes[i]) {
            size_t size = game->sizes[i] - offset;
            if (size > CHUNK)
                size = CHUNK;
            if (!progress(done, total)) {
                error = "Download paused. Select the game again to resume.";
                break;
            }
            if (!fetch_chunk(server, response, id, game, i, offset, size, connecting)) {
                error = response->error[0] ? response->error : "A download block could not be verified. Retry to resume.";
                break;
            }
            ssize_t written = write(fd, chunk, size);
            if (written != (ssize_t)size || fsync(fd)) {
                ftruncate(fd, offset);
                error = "Could not save the download block. Retry to resume.";
                break;
            }
            offset += (uint32_t)size;
            done += size;
        }
        if (close(fd) && !error)
            error = "Could not close the Xbox 360 staging file.";
        if (error)
            return error;
    }
    return NULL;
}

static bool data_matches(const char *directory, const uint32_t *sizes, unsigned members, bool missing_ok)
{
    DIR *dir = opendir(directory);
    if (!dir)
        return missing_ok && errno == ENOENT;
    bool ok = true;
    unsigned count = 0;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        const char *name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, ".."))
            continue;
        if (strncmp(name, "Data", 4) || strlen(name) != 8 || strspn(name + 4, "0123456789") != 4) {
            ok = false;
            break;
        }
        unsigned part = (unsigned)atoi(name + 4) + 1;
        char path[PATH_BYTES];
        snprintf(path, sizeof(path), "%.160s/%.8s", directory, name);
        if (part >= members || file_bytes(path) != sizes[part]) {
            ok = false;
            break;
        }
        ++count;
    }
    closedir(dir);
    return ok && (missing_ok || count == members - 1);
}

static bool package_matches(const Paths *paths, unsigned count, const uint32_t *sizes)
{
    return file_bytes(paths->header) == sizes[0] && data_matches(paths->data, sizes, count, false);
}

static bool drive_space(const GodDrive *drive, struct statvfs *disk)
{
    char root[PATH_BYTES];
    snprintf(root, sizeof(root), "%s/", drive->root);
    return !statvfs(root, disk) && disk->f_frsize;
}

uint32_t god_mounted_drives(void)
{
    uint32_t mounted = 0;
    for (unsigned i = 0; i < GOD_DRIVE_COUNT; ++i) {
        struct statvfs disk;
        if (drive_space(&god_drives[i], &disk))
            mounted |= 1u << i;
    }
    return mounted;
}

static bool installed_on_any_drive(const Key *key, unsigned count, const uint32_t *sizes, uint32_t mounted)
{
    for (unsigned i = 0; i < GOD_DRIVE_COUNT; ++i) {
        if (!(mounted & (1u << i)))
            continue;
        Paths paths;
        make_paths(&paths, &god_drives[i], key);
        if (package_matches(&paths, count, sizes)) {
            Record record;
            if (!record_read(&paths, key, &record) || record.phase != EVICTING)
                return true;
        }
    }
    return false;
}

bool god_package_installed(const Xbox360Install *install, uint32_t mounted)
{
    Key key;
    memcpy(key.title, install->title, sizeof(key.title));
    memcpy(key.package, install->header, sizeof(key.package));
    if (!key_valid(&key) || install->count < 2 || install->count > MAX_MEMBERS ||
        install->sizes[0] < 0xad0e || install->sizes[0] > CHUNK)
        return false;
    return installed_on_any_drive(&key, install->count, install->sizes, mounted);
}

bool god_check_install(const Server *server, Response *response, const char *id,
                       Progress connecting, bool *installed)
{
    Manifest game = {0};
    if (!token_valid(id) || !read_manifest(server, response, id, &game, connecting))
        return false;
    *installed = installed_on_any_drive(&game.key, game.count, game.sizes, god_mounted_drives());
    return true;
}

static uint64_t now_ms(void)
{
    struct timespec now = {0};
    clock_gettime(CLOCK_REALTIME, &now);
    return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
}

static bool remove_member(const char *path)
{
    return unlink(path) == 0 || errno == ENOENT;
}

static bool empty_directory(const char *path)
{
    DIR *dir = opendir(path);
    if (!dir)
        return errno == ENOENT;
    struct dirent *entry;
    bool empty = true;
    while ((entry = readdir(dir))) {
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) {
            empty = false;
            break;
        }
    }
    closedir(dir);
    return empty;
}

static uint64_t allocated(uint64_t bytes, uint64_t block);

// A paused download is reclaimable only when the cache contains exactly the
// files Retro creates. Leave unknown files and partially published games alone.
static uint64_t paused_bytes(const Paths *paths, const Record *record, uint64_t block)
{
    if (record->phase != DOWNLOADING || !absent(paths->header) || !absent(paths->data))
        return 0;
    DIR *cache = opendir(paths->cache);
    if (!cache)
        return 0;
    bool safe = true;
    struct dirent *entry;
    while ((entry = readdir(cache))) {
        const char *name = entry->d_name;
        if (strcmp(name, ".") && strcmp(name, "..") && strcmp(name, "install.bin") &&
            strcmp(name, "install.tmp") && strcmp(name, "header") && strcmp(name, "data")) {
            safe = false;
            break;
        }
    }
    closedir(cache);
    int64_t header = file_bytes(paths->staged_header);
    if (!safe || header < 0 || header > record->game.sizes[0])
        return 0;
    uint64_t bytes = allocated((uint64_t)header, block);
    DIR *data = opendir(paths->staged_data);
    if (!data)
        return errno == ENOENT ? bytes : 0;
    while ((entry = readdir(data))) {
        const char *name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, ".."))
            continue;
        if (strncmp(name, "Data", 4) || strlen(name) != 8 || strspn(name + 4, "0123456789") != 4) {
            safe = false;
            break;
        }
        unsigned part = (unsigned)atoi(name + 4) + 1;
        char path[PATH_BYTES];
        snprintf(path, sizeof(path), "%.160s/%.8s", paths->staged_data, name);
        int64_t size = file_bytes(path);
        if (part >= record->game.count || size < 0 || size > record->game.sizes[part]) {
            safe = false;
            break;
        }
        bytes += allocated((uint64_t)size, block);
    }
    closedir(data);
    return safe ? bytes : 0;
}

static bool discard_paused(const Paths *paths, Record *record)
{
    struct statvfs disk;
    if (!drive_space(paths->drive, &disk) || !paused_bytes(paths, record, disk.f_frsize))
        return false;
    for (unsigned i = 0; i < record->game.count; ++i) {
        char path[PATH_BYTES];
        member_path(path, paths, true, i);
        if (!remove_member(path))
            return false;
    }
    if (rmdir(paths->staged_data) && errno != ENOENT)
        return false;
    char path[PATH_BYTES];
    snprintf(path, sizeof(path), "%.160s/install.tmp", paths->cache);
    if (!remove_member(path))
        return false;
    snprintf(path, sizeof(path), "%.160s/install.bin", paths->cache);
    if (!remove_member(path))
        return false;
    return !rmdir(paths->cache) || errno == ENOENT;
}

static bool evict(const Paths *paths, Record *record)
{
    if (record->phase == DOWNLOADING)
        return discard_paused(paths, record);
    const Manifest *game = &record->game;
    bool resuming = record->phase == EVICTING;
    if ((!resuming && record->phase != INSTALLED) ||
        (file_bytes(paths->header) != game->sizes[0] && !(resuming && absent(paths->header))) ||
        !data_matches(paths->data, game->sizes, game->count, resuming))
        return false;
    record->phase = EVICTING;
    if (!record_write(paths, record))
        return false;
    for (unsigned i = 0; i < game->count; ++i) {
        char path[PATH_BYTES];
        member_path(path, paths, false, i);
        if (!remove_member(path))
            return false;
    }
    if (rmdir(paths->data) && errno != ENOENT)
        return false;
    char path[PATH_BYTES];
    snprintf(path, sizeof(path), "%.160s/install.bin", paths->cache);
    if (!remove_member(path))
        return false;
    rmdir(paths->cache);
    return true;
}

static uint64_t allocated(uint64_t bytes, uint64_t block)
{
    return (bytes + block - 1) / block * block;
}

static uint64_t reclaimable(const Paths *paths, const Record *record, uint64_t block)
{
    if (record->phase == DOWNLOADING)
        return paused_bytes(paths, record, block);
    if (record->phase != INSTALLED && record->phase != EVICTING)
        return 0;
    bool resuming = record->phase == EVICTING;
    if ((file_bytes(paths->header) != record->game.sizes[0] && !(resuming && absent(paths->header))) ||
        !data_matches(paths->data, record->game.sizes, record->game.count, resuming))
        return 0;
    uint64_t result = 0;
    for (unsigned i = 0; i < record->game.count; ++i) {
        char path[PATH_BYTES];
        member_path(path, paths, false, i);
        int64_t size = file_bytes(path);
        if (size == record->game.sizes[i])
            result += allocated((uint64_t)size, block);
    }
    return result;
}

static int least_recent(const void *a, const void *b)
{
    const Candidate *left = a, *right = b;
    if (left->last_use != right->last_use)
        return left->last_use < right->last_use ? -1 : 1;
    int order = strcmp(left->key.title, right->key.title);
    return order ? order : strcmp(left->key.package, right->key.package);
}

static const char *collect_candidates(const GodDrive *drive, const Key *current, uint64_t block,
                                      Candidate **candidates, size_t *count)
{
    char cache[PATH_BYTES];
    snprintf(cache, sizeof(cache), "%s" GOD_CACHE, drive->root);
    DIR *titles = opendir(cache);
    if (!titles)
        return errno == ENOENT ? NULL : "Could not read the Xbox 360 install cache.";
    size_t capacity = 0;
    struct dirent *title;
    while ((title = readdir(titles))) {
        Key key = {0};
        if (strlen(title->d_name) != 8 || !hex_field(title->d_name, 9, 8))
            continue;
        strcpy(key.title, title->d_name);
        char path[PATH_BYTES];
        snprintf(path, sizeof(path), "%s" GOD_CACHE "/%s", drive->root, key.title);
        DIR *games = opendir(path);
        if (!games)
            continue;
        struct dirent *game;
        while ((game = readdir(games))) {
            if (!hex_field(game->d_name, sizeof(key.package), 8))
                continue;
            strcpy(key.package, game->d_name);
            if (!strcasecmp(key.title, current->title) && !strcasecmp(key.package, current->package))
                continue;
            Paths paths;
            Record record;
            make_paths(&paths, drive, &key);
#ifndef HOST
            static OfflineList selected;
            if (offline_load("game:/offline-selections.bin", &selected)) {
                bool pinned = false;
                for (unsigned i = 0; i < selected.count; ++i)
                    if (offline_chosen(&selected.items[i]) && selected.items[i].complete &&
                        !strcmp(selected.items[i].metadata, paths.header)) { pinned = true; break; }
                if (pinned) continue;
            }
#endif
            if (!record_read(&paths, &key, &record) || record.phase == DOWNLOADING)
                continue;
            uint64_t bytes = reclaimable(&paths, &record, block);
            if (!bytes)
                continue;
            if (*count == capacity) {
                size_t next = capacity ? capacity * 2 : 32;
                Candidate *grown = realloc(*candidates, next * sizeof(*grown));
                if (!grown) {
                    closedir(games);
                    closedir(titles);
                    return "Not enough memory to plan Xbox 360 cache eviction.";
                }
                *candidates = grown;
                capacity = next;
            }
            (*candidates)[(*count)++] = (Candidate){key, record.last_use, bytes};
        }
        closedir(games);
    }
    closedir(titles);
    return NULL;
}

bool god_make_offline_space(uint64_t bytes)
{
    struct statvfs app_disk, disk;
    const uint64_t reserve = 64ull * 1024 * 1024;
    if (statvfs("game:/", &app_disk) || !app_disk.f_frsize || bytes > UINT64_MAX - reserve)
        return false;
    uint64_t available = (uint64_t)app_disk.f_bavail * app_disk.f_frsize;
    if (available >= bytes + reserve) return true;
    const GodDrive *drive = NULL;
    for (unsigned i = 0; i < GOD_DRIVE_COUNT; ++i)
        if (drive_space(&god_drives[i], &disk) && disk.f_frsize == app_disk.f_frsize &&
            disk.f_blocks == app_disk.f_blocks && disk.f_bfree == app_disk.f_bfree) {
            drive = &god_drives[i]; break;
        }
    if (!drive) return false;
    Candidate *candidates = NULL;
    size_t count = 0;
    const Key none = {0};
    if (collect_candidates(drive, &none, disk.f_frsize, &candidates, &count)) {
        free(candidates); return false;
    }
    qsort(candidates, count, sizeof(*candidates), least_recent);
    uint64_t possible = available;
    for (size_t i = 0; i < count; ++i)
        possible = UINT64_MAX - possible < candidates[i].bytes ? UINT64_MAX : possible + candidates[i].bytes;
    if (possible < bytes + reserve) { free(candidates); return false; }
    for (size_t i = 0; i < count && available < bytes + reserve; ++i) {
        Paths paths;
        Record record;
        make_paths(&paths, drive, &candidates[i].key);
        if (!record_read(&paths, &candidates[i].key, &record) || !evict(&paths, &record) ||
            statvfs("game:/", &app_disk)) { free(candidates); return false; }
        available = (uint64_t)app_disk.f_bavail * app_disk.f_frsize;
    }
    free(candidates);
    return available >= bytes + reserve;
}

bool god_paused_collect(const GodDrive *drive, const char *exclude, uint64_t block,
                        PausedInstall **list, size_t *count)
{
    char root[PATH_BYTES];
    snprintf(root, sizeof(root), "%s" GOD_CACHE, drive->root);
    DIR *titles = opendir(root);
    if (!titles)
        return errno == ENOENT;
    struct dirent *title;
    while ((title = readdir(titles))) {
        Key key = {0};
        if (strlen(title->d_name) != 8 || !hex_field(title->d_name, 9, 8))
            continue;
        strcpy(key.title, title->d_name);
        char folder[PATH_BYTES];
        snprintf(folder, sizeof(folder), "%.160s/%.8s", root, key.title);
        DIR *games = opendir(folder);
        if (!games)
            continue;
        struct dirent *entry;
        while ((entry = readdir(games))) {
            if (!hex_field(entry->d_name, sizeof(key.package), 8))
                continue;
            strcpy(key.package, entry->d_name);
            Paths paths;
            make_paths(&paths, drive, &key);
            if (!strcmp(paths.cache, exclude))
                continue;
            Record record;
            if (!record_read(&paths, &key, &record))
                continue;
            uint64_t bytes = paused_bytes(&paths, &record, block);
            if (!bytes)
                continue;
            PausedInstall candidate = {.kind = PAUSED_GOD, .bytes = bytes};
            strcpy(candidate.title, key.title);
            strcpy(candidate.name, key.package);
            strcpy(candidate.version, record.game.version);
            candidate.age = record.last_use;
            if (!candidate.age) {
                char file[PATH_BYTES];
                struct stat info;
                snprintf(file, sizeof(file), "%.160s/install.bin", paths.cache);
                if (!entry_stat(file, &info) && info.st_mtime > 0)
                    candidate.age = (uint64_t)info.st_mtime * 1000;
            }
            if (!paused_cache_add(list, count, &candidate)) {
                closedir(games);
                closedir(titles);
                return false;
            }
        }
        closedir(games);
    }
    closedir(titles);
    return true;
}

bool god_paused_remove(const GodDrive *drive, const PausedInstall *entry, uint64_t block)
{
    Key key = {0};
    snprintf(key.title, sizeof(key.title), "%s", entry->title);
    size_t package_length = strnlen(entry->name, sizeof(entry->name));
    if (package_length >= sizeof(key.package))
        return false;
    memcpy(key.package, entry->name, package_length + 1);
    if (entry->kind != PAUSED_GOD || !key_valid(&key))
        return false;
    Paths paths;
    Record record;
    make_paths(&paths, drive, &key);
    return record_read(&paths, &key, &record) &&
           !strcmp(record.game.version, entry->version) &&
           paused_bytes(&paths, &record, block) == entry->bytes &&
           discard_paused(&paths, &record);
}

static uint64_t remaining_space(const Manifest *game, const Paths *paths, uint64_t block, bool resume)
{
    uint64_t need = 16u * CHUNK;
    for (unsigned i = 0; i < game->count; ++i) {
        int64_t have = 0;
        if (resume) {
            char path[PATH_BYTES];
            member_path(path, paths, true, i);
            have = file_bytes(path);
            if (have < 0 || have > game->sizes[i])
                return 0;
        }
        need += allocated(game->sizes[i], block) - allocated(resume_offset((uint32_t)have, game->sizes[i]), block);
    }
    return need;
}

static const char *make_space(const Manifest *game, const Paths *paths, bool resume, bool allow_eviction)
{
    struct statvfs disk;
    if (!drive_space(paths->drive, &disk))
        return "The Xbox 360 install drive is unavailable.";
    uint64_t block = disk.f_frsize;
    uint64_t need = remaining_space(game, paths, block, resume);
    if (!need)
        return "An Xbox 360 staging file is invalid.";
    uint64_t available = (uint64_t)disk.f_bavail * block;
    if (available >= need)
        return mkdirs(paths->staged_data) ? NULL : "Could not open the Xbox 360 install cache on this drive.";
    if (!allow_eviction)
        return "Space changed on the Xbox 360 install drive.";
    PausedInstall *paused = NULL;
    size_t paused_count = 0;
    if (!paused_cache_list(paths->drive, paths->cache, block, &paused, &paused_count))
        return "Could not read paused Xbox 360 downloads.";
    Candidate *candidates = NULL;
    size_t count = 0;
    const char *error = collect_candidates(paths->drive, &game->key, block, &candidates, &count);
    if (error) {
        free(paused);
        free(candidates);
        return error;
    }
    if (count)
        qsort(candidates, count, sizeof(*candidates), least_recent);
    uint64_t potential = available;
    for (size_t i = 0; i < paused_count && potential < need; ++i)
        potential += paused[i].bytes;
    for (size_t i = 0; i < count && potential < need; ++i)
        potential += candidates[i].bytes;
    if (potential < need)
        error = "The drive cannot fit this game using Retro's install cache.";
    else if (!mkdirs(paths->staged_data))
        error = "Could not open the Xbox 360 install cache on this drive.";
    for (size_t i = 0; !error && i < paused_count && available < need; ++i) {
        if (!paused_cache_remove(paths->drive, &paused[i], block) ||
            !drive_space(paths->drive, &disk)) {
            error = "Could not remove an older paused Xbox 360 download.";
            break;
        }
        available = (uint64_t)disk.f_bavail * block;
    }
    for (size_t i = 0; !error && i < count && available < need; ++i) {
        Paths old;
        Record record;
        make_paths(&old, paths->drive, &candidates[i].key);
        if (!record_read(&old, &candidates[i].key, &record) || !evict(&old, &record) ||
            !drive_space(paths->drive, &disk)) {
            error = "Could not remove an older Retro-installed game.";
            break;
        }
        available = (uint64_t)disk.f_bavail * block;
    }
    free(paused);
    free(candidates);
    return error ? error : available < need ? "Could not free enough space for this game." : NULL;
}

static bool publish(const Paths *paths, Record *record)
{
    const Manifest *game = &record->game;
    if (!mkdirs(paths->content))
        return false;
    if (absent(paths->data)) {
        if (!data_matches(paths->staged_data, game->sizes, game->count, false) ||
            !publish_move(paths->drive, paths->staged_data, paths->data))
            return false;
    } else if (!absent(paths->staged_data) || !data_matches(paths->data, game->sizes, game->count, false)) {
        return false;
    }
    // Publish the header last so the dashboard cannot see an incomplete game.
    if (absent(paths->header)) {
        if (file_bytes(paths->staged_header) != game->sizes[0] ||
            !publish_move(paths->drive, paths->staged_header, paths->header))
            return false;
    } else if (!absent(paths->staged_header) || file_bytes(paths->header) != game->sizes[0]) {
        return false;
    }
    record->phase = INSTALLED;
    record->last_use = now_ms();
    return record_write(paths, record);
}

static int target_order(const void *a, const void *b)
{
    const InstallTarget *left = a, *right = b;
    bool left_fits = left->available >= left->need, right_fits = right->available >= right->need;
    if (left_fits != right_fits)
        return left_fits ? -1 : 1;
    if (left->resume != right->resume)
        return left->resume ? -1 : 1;
    if (left->drive == god_drives || right->drive == god_drives)
        return left->drive == right->drive ? 0 : left->drive == god_drives ? -1 : 1;
    if (left->available != right->available)
        return left->available > right->available ? -1 : 1;
    return (int)(left->drive - right->drive);
}

static const char *install_to_drive(const Server *server, Response *response, const char *id,
                                    const Manifest *game, const Paths *paths,
                                    Progress connecting, GameProgress progress)
{
    Record record;
    bool resume = record_read(paths, &game->key, &record) && record.phase == DOWNLOADING;
    if (resume && strcmp(record.game.version, game->version)) {
        for (unsigned i = 0; i < record.game.count; ++i) {
            char path[PATH_BYTES];
            member_path(path, paths, true, i);
            if (!remove_member(path))
                return "Could not clear an older staged Xbox 360 download.";
        }
        resume = false;
    }
    if (!absent(paths->header) || !absent(paths->data))
        return "An incomplete or different package already exists at this location.";
    if (!resume && (!absent(paths->staged_header) || !empty_directory(paths->staged_data)))
        return "Unrecognized files occupy this game's Retro staging folder.";
    if (!resume) {
        memset(&record, 0, sizeof(record));
        memcpy(record.magic, record_magic, sizeof(record_magic));
        record.game = *game;
        record.phase = DOWNLOADING;
        record.last_use = now_ms();
        if (!record_write(paths, &record))
            return "Could not save the Xbox 360 install record.";
    }
    const char *error = download(server, response, id, game, paths, connecting, progress);
    if (error)
        return error;
    if (!absent(paths->header) || !absent(paths->data))
        return "Another package appeared at this location during the download.";
    record.phase = PUBLISHING;
    if (!record_write(paths, &record) || !publish(paths, &record))
        return "Could not publish the Xbox 360 game. Select it again to retry.";
    return NULL;
}

const char *god_install(const Server *server, Response *response, const char *id,
                        bool play_existing, Progress connecting, GameProgress progress, const char **destination,
                        char package[GOD_PACKAGE_PATH_SIZE])
{
    package[0] = '\0';
    if (destination)
        *destination = NULL;
    if (!token_valid(id))
        return "Invalid Xbox 360 game ID.";
    Manifest game = {0};
    if (!read_manifest(server, response, id, &game, connecting))
        return response->error[0] ? response->error : "The server did not send a valid GoD install manifest.";

    InstallTarget targets[GOD_DRIVE_COUNT];
    unsigned count = 0;
    const char *error = "No Xbox 360 game storage is mounted.";
    for (unsigned i = 0; i < GOD_DRIVE_COUNT; ++i) {
        const GodDrive *drive = &god_drives[i];
        struct statvfs disk;
        if (!drive_space(drive, &disk))
            continue;
        Paths paths;
        make_paths(&paths, drive, &game.key);
        Record record;
        bool managed = record_read(&paths, &game.key, &record);
        if (managed && record.phase == PUBLISHING) {
            if (publish(&paths, &record)) {
                strcpy(package, paths.header);
                return NULL;
            }
            error = "Could not finish publishing the Xbox 360 game.";
            continue;
        }
        if (managed && record.phase == EVICTING) {
            if (play_existing)
                continue;
            if (!evict(&paths, &record) || !drive_space(drive, &disk)) {
                error = "Could not finish removing the previous Xbox 360 download.";
                continue;
            }
            managed = false;
        }
        if (package_matches(&paths, game.count, game.sizes)) {
            if (managed && record.phase == INSTALLED) {
                uint64_t now = now_ms();
                record.last_use = now > record.last_use ? now : record.last_use + 1;
                if (!record_write(&paths, &record))
                    return "The game is installed. Retro could not update its last-use record.";
            }
            strcpy(package, paths.header);
            return NULL;
        }
        if (play_existing)
            continue;
        if (disk.f_flag & ST_RDONLY) {
            error = "The Xbox 360 install drive is read-only.";
            continue;
        }
        if (!absent(paths.header) || !absent(paths.data)) {
            error = "An incomplete or different package already exists at this location.";
            continue;
        }
        bool staging = managed && record.phase == DOWNLOADING;
        if (!staging && (!absent(paths.staged_header) || !empty_directory(paths.staged_data))) {
            error = "Unrecognized files occupy this game's Retro staging folder.";
            continue;
        }
        bool resume = staging && !strcmp(record.game.version, game.version);
        uint64_t need = remaining_space(&game, &paths, disk.f_frsize, resume);
        if (!need) {
            error = "An Xbox 360 staging file is invalid.";
            continue;
        }
        targets[count++] = (InstallTarget){drive, need, (uint64_t)disk.f_bavail * disk.f_frsize, resume};
    }

    if (play_existing)
        return "Reconnect the game's drive, or select Download & Install again.";

    qsort(targets, count, sizeof(*targets), target_order);
    for (unsigned pass = 0; pass < 2; ++pass) {
        bool allow_eviction = pass != 0;
        for (unsigned i = 0; i < count; ++i) {
            const InstallTarget *target = &targets[i];
            if (!allow_eviction && target->available < target->need)
                break;
            Paths paths;
            make_paths(&paths, target->drive, &game.key);
            error = make_space(&game, &paths, target->resume, allow_eviction);
            if (error)
                continue;
            if (destination)
                *destination = target->drive->label;
            error = install_to_drive(server, response, id, &game, &paths, connecting, progress);
            if (!error)
                strcpy(package, paths.header);
            return error;
        }
    }
    return error;
}
