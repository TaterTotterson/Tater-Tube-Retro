#include "arcade_install.h"
#include "god_storage.h"
#include "paused_cache.h"
#include "managed_space.h"
#ifndef HOST
#include "offline.h"
#endif

#include <bearssl_hash.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <utime.h>
#ifndef HOST
#include <xsdk/kernel.h>
#endif

enum { BLOCK = 1 << 20, MANIFEST_BYTES = 59, RESERVE = 16 << 20 };
#define ARCADE_URL "/api/v1/player/games/xbox360/arcade/"

typedef struct {
    char title[9], name[43], version[65];
    uint32_t size;
} ArcadeManifest;

typedef struct {
    char magic[8];
    ArcadeManifest game;
} ArcadeRecord;

typedef struct {
    const GodDrive *drive;
    char folder[128];
    char final[GOD_PACKAGE_PATH_SIZE];
    char cache[128];
    char stage[GOD_PACKAGE_PATH_SIZE];
    char record[GOD_PACKAGE_PATH_SIZE];
    uint64_t available, need;
    uint32_t resume;
    bool stale;
} ArcadeTarget;

static unsigned char block[BLOCK];
static const char record_magic[8] = "TTARC1";

typedef struct {
#ifdef HOST
    int fd;
#else
    HANDLE handle;
#endif
} ArcadeWriter;

#ifndef HOST
// Xbox 360 Arcade packages can exceed 2 GiB. xsdk's POSIX off_t is 32-bit,
// so package sizes and block offsets use the kernel's 64-bit file APIs.
static bool kernel_path(const GodDrive *drive, const char *path, char result[256])
{
    size_t root = strlen(drive->root);
    if (strncmp(path, drive->root, root))
        return false;
    int n = snprintf(result, 256, "%s%s", drive->device, path + root);
    if (n < 0 || n >= 256)
        return false;
    for (char *p = result; *p; ++p)
        if (*p == '/')
            *p = '\\';
    return true;
}

static OBJECT_ATTRIBUTES file_attributes(const char *path, ANSI_STRING *name)
{
    size_t length = strlen(path);
    *name = (ANSI_STRING){(uint16_t)length, (uint16_t)(length + 1), path};
    return (OBJECT_ATTRIBUTES){.name = name};
}
#endif

static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static bool complete(Response *response)
{
    if (response->known)
        return response->received == response->total;
    unsigned char extra;
    return receive(response, &extra, 1) == 0;
}

static bool manifest_valid(const ArcadeManifest *game)
{
    size_t length = strlen(game->name);
    return strlen(game->title) == 8 && strspn(game->title, "0123456789abcdefABCDEF") == 8 &&
           length >= 8 && length < sizeof(game->name) &&
           strspn(game->name, "0123456789abcdefABCDEF") == length &&
           token_valid(game->version) && game->size >= 0xad0e;
}

static bool read_manifest(const Server *server, Response *response, const char *id,
                          ArcadeManifest *game, Progress connecting)
{
    char url[160];
    snprintf(url, sizeof(url), ARCADE_URL "%s/manifest", id);
    unsigned char payload[MANIFEST_BYTES];
    bool ok = request(response, server->address, server->token, url, NULL, connecting) &&
              exact(response, payload, sizeof(payload)) && !memcmp(payload, "ARC1", 4) &&
              token_valid(response->version) &&
              (!response->known || response->total == sizeof(payload));
    if (ok) {
        memcpy(game->title, payload + 4, 8);
        memcpy(game->name, payload + 12, 43);
        game->title[8] = '\0';
        game->name[42] = '\0';
        strcpy(game->version, response->version);
        game->size = be32(payload + 55);
        ok = !payload[54] && manifest_valid(game);
    }
    ok = ok && complete(response);
    disconnect(response);
    return ok;
}

static bool directory(const char *path)
{
    struct stat info;
    return !stat(path, &info) && S_ISDIR(info.st_mode);
}

static bool mkdir_tree(const char *path)
{
    char copy[GOD_PACKAGE_PATH_SIZE];
    size_t length = strlen(path);
    if (length >= sizeof(copy))
        return false;
    memcpy(copy, path, length + 1);
    char *root = strchr(copy, '/');
    for (char *p = root ? strchr(root + 1, '/') : NULL; p; p = strchr(p + 1, '/')) {
        *p = '\0';
        bool ok = !mkdir(copy, 0700) || (errno == EEXIST && directory(copy));
        *p = '/';
        if (!ok)
            return false;
    }
    return !mkdir(copy, 0700) || (errno == EEXIST && directory(copy));
}

static int64_t file_bytes(const GodDrive *drive, const char *path)
{
#ifdef HOST
    (void)drive;
    struct stat info;
    if (stat(path, &info))
        return errno == ENOENT ? 0 : -1;
    return S_ISREG(info.st_mode) ? info.st_size : -1;
#else
    char kernel[256];
    if (!kernel_path(drive, path, kernel))
        return -1;
    ANSI_STRING name;
    OBJECT_ATTRIBUTES attributes = file_attributes(kernel, &name);
    FILE_NETWORK_OPEN_INFORMATION info;
    NTSTATUS status = NtQueryFullAttributesFile(&attributes, &info);
    if (status == STATUS_OBJECT_NAME_NOT_FOUND || status == STATUS_OBJECT_PATH_NOT_FOUND)
        return 0;
    if (!NT_SUCCESS(status) || (info.attributes & FILE_ATTRIBUTE_DIRECTORY) || info.end_of_file > INT64_MAX)
        return -1;
    return (int64_t)info.end_of_file;
#endif
}

static bool writer_open(ArcadeWriter *writer, const GodDrive *drive, const char *path, uint32_t offset)
{
#ifdef HOST
    (void)drive;
    writer->fd = open(path, O_WRONLY | O_CREAT, 0600);
    if (writer->fd < 0)
        return false;
    if (ftruncate(writer->fd, offset) || lseek(writer->fd, offset, SEEK_SET) != (off_t)offset) {
        (void)close(writer->fd);
        writer->fd = -1;
        return false;
    }
    return true;
#else
    char kernel[256];
    if (!kernel_path(drive, path, kernel))
        return false;
    ANSI_STRING name;
    OBJECT_ATTRIBUTES attributes = file_attributes(kernel, &name);
    IO_STATUS_BLOCK io;
    NTSTATUS status = NtCreateFile(&writer->handle, GENERIC_WRITE | SYNCHRONIZE,
                                   &attributes, &io, NULL, FILE_ATTRIBUTE_NORMAL,
                                   FILE_SHARE_READ, FILE_OPEN_IF,
                                   FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE);
    if (!NT_SUCCESS(status))
        return false;
    FILE_END_OF_FILE_INFORMATION end = {.end_of_file = offset};
    status = NtSetInformationFile(writer->handle, &io, &end, sizeof(end), FILE_END_OF_FILE_INFORMATION_CLASS);
    if (!NT_SUCCESS(status)) {
        (void)NtClose(writer->handle);
        writer->handle = 0;
    }
    return NT_SUCCESS(status);
#endif
}

static bool writer_block(ArcadeWriter *writer, uint32_t offset, size_t size)
{
#ifdef HOST
    (void)offset;
    size_t written = 0;
    while (written < size) {
        ssize_t n = write(writer->fd, block + written, size - written);
        if (n <= 0)
            return false;
        written += (size_t)n;
    }
    return !fsync(writer->fd);
#else
    IO_STATUS_BLOCK io;
    uint64_t position = offset;
    NTSTATUS status = NtWriteFile(writer->handle, 0, NULL, NULL, &io, block, (uint32_t)size, &position);
    return NT_SUCCESS(status) && io.information == size &&
           NT_SUCCESS(NtFlushBuffersFile(writer->handle, &io));
#endif
}

static void writer_truncate(ArcadeWriter *writer, uint32_t offset)
{
#ifdef HOST
    (void)ftruncate(writer->fd, offset);
#else
    FILE_END_OF_FILE_INFORMATION end = {.end_of_file = offset};
    IO_STATUS_BLOCK io;
    (void)NtSetInformationFile(writer->handle, &io, &end, sizeof(end), FILE_END_OF_FILE_INFORMATION_CLASS);
#endif
}

static bool writer_close(ArcadeWriter *writer)
{
#ifdef HOST
    return !close(writer->fd);
#else
    return NT_SUCCESS(NtClose(writer->handle));
#endif
}

static bool absent(const char *path)
{
    struct stat info;
    return stat(path, &info) && errno == ENOENT;
}

static bool header_valid(const char *path, const ArcadeManifest *game)
{
    unsigned char header[0x364];
    FILE *file = fopen(path, "rb");
    if (!file)
        return false;
    bool ok = fread(header, 1, sizeof(header), file) == sizeof(header);
    fclose(file);
    if (!ok)
        return false;
    char title[9];
    snprintf(title, sizeof(title), "%08X", be32(header + 0x360));
    return !memcmp(header, "LIVE", 4) && be32(header + 0x340) == 0xad0e &&
           be32(header + 0x344) == 0xd0000 && !strcasecmp(title, game->title);
}

static void paths(ArcadeTarget *target, const GodDrive *drive, const ArcadeManifest *game)
{
    memset(target, 0, sizeof(*target));
    target->drive = drive;
    snprintf(target->folder, sizeof(target->folder), "%s" GOD_CONTENT "/%s/000D0000", drive->root, game->title);
    snprintf(target->final, sizeof(target->final), "%s/%s", target->folder, game->name);
    snprintf(target->cache, sizeof(target->cache), "%s" GOD_CACHE "/Arcade/%s/%s", drive->root, game->title, game->name);
    snprintf(target->stage, sizeof(target->stage), "%s/package.part", target->cache);
    snprintf(target->record, sizeof(target->record), "%s/install.bin", target->cache);
}

static bool installed(const ArcadeTarget *target, const ArcadeManifest *game)
{
    return file_bytes(target->drive, target->final) == game->size && header_valid(target->final, game);
}

static bool record_matches(const ArcadeTarget *target, const ArcadeManifest *game, bool *stale)
{
    *stale = false;
    ArcadeRecord record;
    FILE *file = fopen(target->record, "rb");
    if (!file)
        return false;
    bool ok = fread(&record, sizeof(record), 1, file) == 1 && fgetc(file) == EOF && !ferror(file);
    fclose(file);
    if (!ok || memcmp(record.magic, record_magic, sizeof(record_magic)) ||
        memcmp(record.game.title, game->title, sizeof(game->title)) ||
        memcmp(record.game.name, game->name, sizeof(game->name)))
        return false;
    *stale = true;
    return record.game.size == game->size &&
           !memcmp(record.game.version, game->version, sizeof(game->version));
}

static bool write_record(const ArcadeTarget *target, const ArcadeManifest *game)
{
    ArcadeRecord record = {0};
    memcpy(record.magic, record_magic, sizeof(record.magic));
    record.game = *game;
    char temporary[GOD_PACKAGE_PATH_SIZE];
    snprintf(temporary, sizeof(temporary), "%s/install.tmp", target->cache);
    FILE *file = fopen(temporary, "wb");
    if (!file)
        return false;
    bool ok = fwrite(&record, sizeof(record), 1, file) == 1 && !fflush(file) && !fsync(fileno(file));
    bool closed = fclose(file) == 0;
    if (ok && closed && !rename(temporary, target->record))
        return true;
    unlink(temporary);
    return false;
}

bool arcade_managed_collect(const GodDrive *drive, const char *exclude, uint64_t block,
                            ManagedGame **list, size_t *count)
{
    char root[128];
    snprintf(root, sizeof(root), "%s" GOD_CACHE "/Arcade", drive->root);
    DIR *titles = opendir(root);
    if (!titles) return errno == ENOENT;
    bool ok = true;
    struct dirent *title;
    while (ok && (title = readdir(titles))) {
        if (strlen(title->d_name) != 8 || strspn(title->d_name, "0123456789abcdefABCDEF") != 8)
            continue;
        char directory[192];
        snprintf(directory, sizeof(directory), "%s/%s", root, title->d_name);
        DIR *packages = opendir(directory);
        if (!packages) continue;
        struct dirent *entry;
        while (ok && (entry = readdir(packages))) {
            size_t length = strlen(entry->d_name);
            if (length < 8 || length >= sizeof(((ArcadeManifest *)0)->name) ||
                strspn(entry->d_name, "0123456789abcdefABCDEF") != length) continue;
            ArcadeManifest manifest = {0};
            strcpy(manifest.title, title->d_name);
            strcpy(manifest.name, entry->d_name);
            ArcadeTarget target;
            paths(&target, drive, &manifest);
            if (exclude && !strcmp(exclude, target.cache)) continue;
            ArcadeRecord record;
            FILE *file = fopen(target.record, "rb");
            if (!file) continue;
            bool valid = fread(&record, sizeof(record), 1, file) == 1 && fgetc(file) == EOF;
            fclose(file);
            if (!valid) continue;
            if (strcmp(record.game.title, manifest.title) ||
                strcmp(record.game.name, manifest.name)) continue;
            manifest = record.game;
            bool stale = false;
            if (!manifest_valid(&manifest) || !record_matches(&target, &manifest, &stale) ||
                !installed(&target, &manifest)) continue;
#ifndef HOST
            static OfflineList selected;
            bool pinned = false;
            if (offline_load("game:/offline-selections.bin", &selected))
                for (unsigned i = 0; i < selected.count; ++i)
                    if (offline_chosen(&selected.items[i]) && selected.items[i].complete &&
                        !strcmp(selected.items[i].metadata, target.final)) { pinned = true; break; }
            if (pinned) continue;
#endif
            struct stat st;
            if (stat(target.record, &st)) continue;
            uint64_t size = (manifest.size + block - 1) / block * block + block;
            ManagedGame game = {.drive = drive, .kind = MANAGED_ARCADE, .bytes = size,
                                .age = st.st_mtime > 0 ? (uint64_t)st.st_mtime * 1000 : 0};
            strcpy(game.key.package.title, manifest.title);
            strcpy(game.key.package.name, manifest.name);
            ok = managed_game_add(list, count, &game);
        }
        closedir(packages);
    }
    closedir(titles);
    return ok;
}

bool arcade_managed_remove(const ManagedGame *game)
{
    if (!game || game->kind != MANAGED_ARCADE || !game->drive) return false;
    ArcadeManifest manifest = {0};
    strcpy(manifest.title, game->key.package.title);
    strcpy(manifest.name, game->key.package.name);
    ArcadeTarget target;
    paths(&target, game->drive, &manifest);
    ArcadeRecord record;
    FILE *file = fopen(target.record, "rb");
    if (!file) return false;
    bool valid = fread(&record, sizeof(record), 1, file) == 1 && fgetc(file) == EOF;
    fclose(file);
    bool stale = false;
    if (!valid || strcmp(record.game.title, manifest.title) ||
        strcmp(record.game.name, manifest.name) || !manifest_valid(&record.game) ||
        !record_matches(&target, &record.game, &stale) || !installed(&target, &record.game))
        return false;
    if (unlink(target.final) || unlink(target.record)) return false;
    (void)rmdir(target.cache);
    (void)rmdir(target.folder);
    return true;
}

typedef struct {
    ArcadeTarget target;
    ArcadeManifest game;
    uint64_t age, bytes;
} PausedArcade;

static bool paused_arcade(const ArcadeTarget *target, ArcadeManifest *game, uint64_t *age,
                          uint64_t *bytes, uint64_t block)
{
    struct stat info;
    if (stat(target->record, &info) || !S_ISREG(info.st_mode) || !absent(target->final))
        return false;
    ArcadeRecord record;
    FILE *file = fopen(target->record, "rb");
    if (!file)
        return false;
    bool valid = fread(&record, sizeof(record), 1, file) == 1 && fgetc(file) == EOF && !ferror(file);
    fclose(file);
    if (!valid || memcmp(record.magic, record_magic, sizeof(record.magic)) ||
        record.game.title[8] || record.game.name[42] || record.game.version[64] ||
        !manifest_valid(&record.game))
        return false;
    ArcadeTarget expected;
    paths(&expected, target->drive, &record.game);
    if (strcasecmp(expected.cache, target->cache))
        return false;
    DIR *dir = opendir(target->cache);
    if (!dir)
        return false;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        const char *name = entry->d_name;
        if (strcmp(name, ".") && strcmp(name, "..") && strcmp(name, "install.bin") &&
            strcmp(name, "install.tmp") && strcmp(name, "package.part")) {
            valid = false;
            break;
        }
    }
    closedir(dir);
    int64_t size = file_bytes(target->drive, target->stage);
    if (!valid || size <= 0 || size > record.game.size)
        return false;
    *game = record.game;
    *age = info.st_mtime > 0 ? (uint64_t)info.st_mtime : 0;
    *bytes = ((uint64_t)size + block - 1) / block * block;
    return true;
}

static bool collect_paused_arcade(const GodDrive *drive, const char *exclude, uint64_t block,
                                  PausedArcade **found, size_t *count)
{
    *found = NULL;
    *count = 0;
    char root[GOD_PACKAGE_PATH_SIZE];
    snprintf(root, sizeof(root), "%s" GOD_CACHE "/Arcade", drive->root);
    DIR *titles = opendir(root);
    if (!titles)
        return errno == ENOENT;
    size_t capacity = 0;
    struct dirent *title;
    while ((title = readdir(titles))) {
        if (strlen(title->d_name) != 8 || strspn(title->d_name, "0123456789abcdefABCDEF") != 8)
            continue;
        char folder[GOD_PACKAGE_PATH_SIZE];
        snprintf(folder, sizeof(folder), "%.160s/%.8s", root, title->d_name);
        DIR *games = opendir(folder);
        if (!games)
            continue;
        struct dirent *entry;
        while ((entry = readdir(games))) {
            if (strlen(entry->d_name) != 42 || strspn(entry->d_name, "0123456789abcdefABCDEF") != 42)
                continue;
            ArcadeManifest game = {0};
            snprintf(game.title, sizeof(game.title), "%s", title->d_name);
            snprintf(game.name, sizeof(game.name), "%s", entry->d_name);
            ArcadeTarget target;
            paths(&target, drive, &game);
            if (!strcmp(target.cache, exclude))
                continue;
            PausedArcade candidate = {.target = target};
            if (!paused_arcade(&target, &candidate.game, &candidate.age, &candidate.bytes, block))
                continue;
            if (*count == capacity) {
                size_t next = capacity ? capacity * 2 : 16;
                PausedArcade *grown = realloc(*found, next * sizeof(*grown));
                if (!grown) {
                    closedir(games);
                    closedir(titles);
                    free(*found);
                    *found = NULL;
                    *count = 0;
                    return false;
                }
                *found = grown;
                capacity = next;
            }
            (*found)[(*count)++] = candidate;
        }
        closedir(games);
    }
    closedir(titles);
    return true;
}

static bool discard_paused_arcade(const PausedArcade *candidate, uint64_t block)
{
    ArcadeManifest game;
    uint64_t age, bytes;
    const ArcadeTarget *target = &candidate->target;
    if (!paused_arcade(target, &game, &age, &bytes, block) ||
        strcmp(game.title, candidate->game.title) || strcmp(game.name, candidate->game.name) ||
        strcmp(game.version, candidate->game.version) || game.size != candidate->game.size ||
        bytes != candidate->bytes || unlink(target->stage))
        return false;
    char temporary[GOD_PACKAGE_PATH_SIZE];
    snprintf(temporary, sizeof(temporary), "%s/install.tmp", target->cache);
    if (unlink(temporary) && errno != ENOENT)
        return false;
    return !unlink(target->record) && !rmdir(target->cache);
}

bool arcade_paused_collect(const GodDrive *drive, const char *exclude, uint64_t block,
                           PausedInstall **list, size_t *count)
{
    PausedArcade *found;
    size_t total;
    if (!collect_paused_arcade(drive, exclude, block, &found, &total))
        return false;
    for (size_t i = 0; i < total; ++i) {
        const PausedArcade *paused = &found[i];
        PausedInstall entry = {.kind = PAUSED_ARCADE, .size = paused->game.size,
                               .age = paused->age * 1000, .bytes = paused->bytes};
        strcpy(entry.title, paused->game.title);
        strcpy(entry.name, paused->game.name);
        strcpy(entry.version, paused->game.version);
        if (!paused_cache_add(list, count, &entry)) {
            free(found);
            return false;
        }
    }
    free(found);
    return true;
}

bool arcade_paused_remove(const GodDrive *drive, const PausedInstall *entry, uint64_t block)
{
    if (entry->kind != PAUSED_ARCADE)
        return false;
    ArcadeManifest game = {0};
    snprintf(game.title, sizeof(game.title), "%s", entry->title);
    snprintf(game.name, sizeof(game.name), "%s", entry->name);
    snprintf(game.version, sizeof(game.version), "%s", entry->version);
    game.size = entry->size;
    if (!manifest_valid(&game))
        return false;
    PausedArcade paused = {.game = game, .bytes = entry->bytes};
    paths(&paused.target, drive, &game);
    return discard_paused_arcade(&paused, block);
}

static bool verify_block(Response *response, size_t size)
{
    static const char digits[] = "0123456789abcdef";
    unsigned char digest[32];
    char actual[65];
    br_sha256_context hash;
    br_sha256_init(&hash);
    br_sha256_update(&hash, block, size);
    br_sha256_out(&hash, digest);
    for (unsigned i = 0; i < sizeof(digest); ++i) {
        actual[2 * i] = digits[digest[i] >> 4];
        actual[2 * i + 1] = digits[digest[i] & 15];
    }
    actual[64] = '\0';
    return !strcmp(actual, response->sha256);
}

static bool fetch_block(const Server *server, Response *response, const char *id,
                        const ArcadeManifest *game, uint32_t offset, size_t size, Progress connecting)
{
    char url[260];
    snprintf(url, sizeof(url), ARCADE_URL "%s/data?version=%s&offset=%u", id, game->version, offset);
    bool ok = request(response, server->address, server->token, url, NULL, connecting);
    if (ok && strcmp(response->version, game->version)) {
        snprintf(response->error, sizeof(response->error), "The Arcade game changed on the server. Select it again.");
        ok = false;
    }
    if (ok && ((response->known && response->total != size) || !exact(response, block, size) || !complete(response))) {
        if (!response->error[0])
            snprintf(response->error, sizeof(response->error), "The server sent an unexpected Arcade block size.");
        ok = false;
    }
    if (ok)
        ok = verify_block(response, size);
    disconnect(response);
    return ok;
}

static const char *download(const Server *server, Response *response, const char *id,
                            const ArcadeManifest *game, ArcadeTarget *target,
                            Progress connecting, GameProgress progress)
{
    int64_t have = file_bytes(target->drive, target->stage);
    if (have < 0 || have > game->size)
        return "The Arcade staging file is invalid.";
    uint32_t offset = have == game->size ? game->size : (uint32_t)have / BLOCK * BLOCK;
    ArcadeWriter writer = {0};
    if (!writer_open(&writer, target->drive, target->stage, offset))
        return "Could not resume the Arcade download.";
    const char *error = NULL;
    while (offset < game->size) {
        size_t size = game->size - offset < BLOCK ? game->size - offset : BLOCK;
        if (!progress(offset, game->size)) {
            error = "Download paused. Select the Arcade game again to resume.";
            break;
        }
        if (!fetch_block(server, response, id, game, offset, size, connecting)) {
            error = response->error[0] ? response->error : "An Arcade download block could not be verified.";
            break;
        }
        if (!writer_block(&writer, offset, size)) {
            writer_truncate(&writer, offset);
            error = "Could not save an Arcade download block.";
            break;
        }
        offset += (uint32_t)size;
    }
    if (!writer_close(&writer) && !error)
        error = "Could not close the Arcade staging file.";
    if (!error && !header_valid(target->stage, game))
        error = "The downloaded Arcade package has an invalid header.";
    return error;
}

const char *arcade_install(const Server *server, Response *response, const char *id,
                           bool play_existing, Progress connecting, GameProgress progress,
                           const char **destination, char package[GOD_PACKAGE_PATH_SIZE])
{
    package[0] = '\0';
    if (destination)
        *destination = NULL;
    if (!token_valid(id))
        return "Invalid Arcade game ID.";
    ArcadeManifest game = {0};
    if (!read_manifest(server, response, id, &game, connecting))
        return response->error[0] ? response->error : "The Arcade install manifest is invalid.";

    ArcadeTarget targets[GOD_DRIVE_COUNT];
    unsigned count = 0;
    const GodDrive *preferred = managed_selected_drive();
    for (unsigned i = 0; i < GOD_DRIVE_COUNT; ++i) {
        if (preferred && &god_drives[i] != preferred && !play_existing) continue;
        ArcadeTarget target;
        paths(&target, &god_drives[i], &game);
        if (installed(&target, &game)) {
            bool stale = false;
            if (record_matches(&target, &game, &stale)) (void)utime(target.record, NULL);
            else {
                struct stat old_cache;
                if (stat(target.cache, &old_cache) == 0 && S_ISDIR(old_cache.st_mode) &&
                    absent(target.stage) && absent(target.record))
                    (void)write_record(&target, &game);
            }
            strcpy(package, target.final);
            return NULL;
        }
        if (play_existing)
            continue;
        struct statvfs disk;
        if (statvfs(god_drives[i].root, &disk) || !disk.f_frsize || (disk.f_flag & ST_RDONLY) ||
            !absent(target.final))
            continue;
        int64_t staged = file_bytes(target.drive, target.stage);
        if (staged < 0)
            continue;
        bool resume = staged > 0 && record_matches(&target, &game, &target.stale);
        if (staged > 0 && !resume && !target.stale)
            continue;
        if (staged > game.size && resume)
            continue;
        target.resume = resume ? (uint32_t)staged / BLOCK * BLOCK : 0;
        target.available = (uint64_t)disk.f_bavail * disk.f_frsize;
        target.need = (uint64_t)game.size - target.resume + RESERVE;
        targets[count++] = target;
    }
    if (play_existing)
        return "Reconnect the Arcade game's drive, or select Download & Install again.";
    if (!count)
        return "No writable HDD or USB drive is available for this Arcade game.";
    ManagedTarget plan[GOD_DRIVE_COUNT];
    unsigned planned = 0;
    for (unsigned pass = 0; pass < 2; ++pass)
        for (unsigned i = 0; i < count; ++i)
            if (!!targets[i].resume == (pass == 0))
                plan[planned++] = (ManagedTarget){targets[i].drive, targets[i].need};
    const GodDrive *drive = NULL;
    const char *space_error = managed_make_space(plan, planned, targets[0].cache, &drive);
    if (space_error) return space_error;
    ArcadeTarget *chosen = NULL;
    for (unsigned i = 0; i < count; ++i)
        if (targets[i].drive == drive) { chosen = &targets[i]; break; }
    if (!chosen) return "Could not select the Arcade install drive.";
    if (destination)
        *destination = chosen->drive->label;
    if (!mkdir_tree(chosen->cache) || !mkdir_tree(chosen->folder))
        return "Could not create the Arcade install folder.";
    if (chosen->stale && !chosen->resume && (unlink(chosen->stage) || unlink(chosen->record)))
        return "Could not clear the previous Arcade download.";
    if (!chosen->resume && !write_record(chosen, &game))
        return "Could not save the Arcade download record.";
    const char *error = download(server, response, id, &game, chosen, connecting, progress);
    if (error)
        return error;
    if (!absent(chosen->final) || rename(chosen->stage, chosen->final))
        return "Could not publish the Arcade package. Select it again to retry.";
    // Keep the verified record so only Retro-installed Arcade games can enter
    // the shared oldest-played cleanup list.
    strcpy(package, chosen->final);
    return NULL;
}
