#if defined(HOST)
#define _POSIX_C_SOURCE 200809L
#endif
#include "offline.h"
#include "emulators.h"
#include <ctype.h>
#if defined(TATER_MEDIA_ONLY) || defined(HOST)
#include <dirent.h>
#endif
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(TATER_MEDIA_ONLY) || defined(HOST)
#include <sys/stat.h>
#endif
#include <time.h>
#include "platform_libc.h"
#if !defined(HOST) && !defined(__XSDK__)
#include <SDL.h>
#endif
#if !defined(TATER_MEDIA_ONLY) && !defined(HOST)
#include <SDL.h>
#include <windows.h>
#endif

static bool create_directory(const char *path)
{
#if !defined(TATER_MEDIA_ONLY) && !defined(HOST)
    return CreateDirectoryA(path, NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
#else
    return mkdir(path, 0777) == 0 || errno == EEXIST;
#endif
}

static uint64_t media_key(const char *text)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        hash ^= *p;
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

static bool row_key(const Row *row, char *type, char id[65], char system[24],
                    char metadata[2500])
{
    if (!row) return false;
    *type = 0; id[0] = system[0] = metadata[0] = 0;
    if (row->action == MOVIE && row->playstate && row->playstate[0] == '{') {
        size_t length = strlen(row->playstate);
        if (length >= 2499 || !length || row->playstate[length - 1] != ',') return false;
        *type = 'M';
        SDL_strlcpy(metadata, row->playstate, 2500);
        snprintf(id, 65, "%016llx", (unsigned long long)media_key(metadata));
        return true;
    }
    if (row->action == XBOX_INSTALL) {
        *type = 'G'; SDL_strlcpy(system, "xbox", 24);
    } else if (row->action == XBOX360_INSTALL || row->action == XBOX360_ARCADE_INSTALL) {
        *type = row->action == XBOX360_INSTALL ? 'G' : 'A';
        SDL_strlcpy(system, "xbox360", 24);
    } else if (row->action == ROM && row->number < XBOX_EMULATOR_COUNT) {
        *type = 'R';
        SDL_strlcpy(system, xbox_emulators[row->number].id, 24);
        if (!row->link) return false;
        const Download *rom = (const Download *)(const void *)row->link;
        if (strlen(rom->file) == 64 && strspn(rom->file, "0123456789abcdef") == 64)
            SDL_strlcpy(metadata, rom->file, 2500);
    } else return false;
    if (!row->link || strlen(row->link) != 64 || strspn(row->link, "0123456789abcdef") != 64)
        return false;
    SDL_strlcpy(id, row->link, 65);
    return true;
}

bool offline_load(const char *path, OfflineList *list)
{
    memset(list, 0, sizeof(*list));
    FILE *file = fopen(path, "rb");
    if (!file && errno == ENOENT) {
        char previous[320];
        if (snprintf(previous, sizeof(previous), "%s.previous", path) < (int)sizeof(previous) &&
            rename(previous, path) == 0) file = fopen(path, "rb");
        if (!file && errno == ENOENT) return true;
    }
    if (!file) return false;
    char magic[8];
    unsigned count = 0;
    bool ok = fread(magic, 1, 8, file) == 8 && !memcmp(magic, "TTOFF02\n", 8) &&
              fread(&count, sizeof(count), 1, file) == 1 && count <= OFFLINE_MAX_ITEMS;
    if (ok && count) ok = fread(list->items, sizeof(list->items[0]), count, file) == count;
    if (ok) {
        int extra = fgetc(file);
        ok = extra == EOF && !ferror(file);
    }
    fclose(file);
    if (!ok) { memset(list, 0, sizeof(*list)); return false; }
    list->count = count;
    for (unsigned i = 0; i < count; ++i) {
        OfflineItem *item = &list->items[i];
        if (item->type != 'M' && item->type != 'G' && item->type != 'A' && item->type != 'R') return false;
        if (!memchr(item->title, 0, sizeof(item->title)) ||
            !memchr(item->id, 0, sizeof(item->id)) ||
            !memchr(item->system, 0, sizeof(item->system)) ||
            !memchr(item->metadata, 0, sizeof(item->metadata))) return false;
    }
    return true;
}

bool offline_save(const char *path, const OfflineList *list)
{
    if (list->count > OFFLINE_MAX_ITEMS) return false;
    char part[320], previous[320];
    if (snprintf(part, sizeof(part), "%s.part", path) >= (int)sizeof(part) ||
        snprintf(previous, sizeof(previous), "%s.previous", path) >= (int)sizeof(previous)) return false;
    FILE *file = fopen(part, "wb");
    if (!file) return false;
    bool ok = fwrite("TTOFF02\n", 1, 8, file) == 8 &&
              fwrite(&list->count, sizeof(list->count), 1, file) == 1 &&
              (!list->count || fwrite(list->items, sizeof(list->items[0]), list->count, file) == list->count);
    if (fclose(file)) ok = false;
    if (!ok) { remove(part); return false; }
    remove(previous);
    bool had = rename(path, previous) == 0;
    if (rename(part, path) == 0) { remove(previous); return true; }
    if (had) rename(previous, path);
    remove(part);
    return false;
}

bool offline_selected(const OfflineList *list, const Row *row)
{
    char type, id[65], system[24], metadata[2500];
    if (!row_key(row, &type, id, system, metadata)) return false;
    for (unsigned i = 0; i < list->count; ++i)
        if (offline_chosen(&list->items[i]) && list->items[i].type == type && !strcmp(list->items[i].id, id) &&
            !strcmp(list->items[i].system, system)) return true;
    return false;
}

bool offline_chosen(const OfflineItem *item)
{
    return item && !(item->type != 'M' && item->complete && item->bytes == UINT64_MAX);
}

bool offline_toggle(const char *path, OfflineList *list, const Row *row)
{
    char type, id[65], system[24], metadata[2500];
    if (!row_key(row, &type, id, system, metadata)) return false;
    for (unsigned i = 0; i < list->count; ++i)
        if (list->items[i].type == type && !strcmp(list->items[i].id, id) &&
            !strcmp(list->items[i].system, system)) {
            if (!offline_chosen(&list->items[i])) {
                list->items[i].bytes = 0;
                return offline_save(path, list);
            }
            if (type != 'M' && list->items[i].complete) {
                list->items[i].bytes = UINT64_MAX;
                return offline_save(path, list);
            }
            memmove(&list->items[i], &list->items[i + 1],
                    (list->count - i - 1) * sizeof(list->items[0]));
            --list->count;
            return offline_save(path, list);
        }
    if (list->count == OFFLINE_MAX_ITEMS) return false;
    OfflineItem *item = &list->items[list->count++];
    memset(item, 0, sizeof(*item));
    item->type = type;
    SDL_strlcpy(item->title, row->title, sizeof(item->title));
    SDL_strlcpy(item->id, id, sizeof(item->id));
    SDL_strlcpy(item->system, system, sizeof(item->system));
    SDL_strlcpy(item->metadata, metadata, sizeof(item->metadata));
    return offline_save(path, list);
}

bool offline_record_rom(const char *path, OfflineList *list, const Row *row,
                        const char *local_path)
{
    char type, id[65], system[24], metadata[2500];
    if (!row_key(row, &type, id, system, metadata) || type != 'R' ||
        !local_path || !*local_path || strlen(local_path) >= sizeof(list->items[0].metadata))
        return false;
    for (unsigned i = 0; i < list->count; ++i) {
        OfflineItem *item = &list->items[i];
        if (item->type != 'R' || strcmp(item->id, id) || strcmp(item->system, system)) continue;
        item->complete = true;
        SDL_strlcpy(item->metadata, local_path, sizeof(item->metadata));
        return offline_save(path, list);
    }
    if (list->count >= OFFLINE_MAX_ITEMS) return false;
    OfflineItem *item = &list->items[list->count++];
    memset(item, 0, sizeof(*item));
    item->type = 'R';
    item->complete = true;
    item->bytes = UINT64_MAX; // Installed through Game Center, not selected for sync.
    SDL_strlcpy(item->title, row->title, sizeof(item->title));
    SDL_strlcpy(item->id, id, sizeof(item->id));
    SDL_strlcpy(item->system, system, sizeof(item->system));
    SDL_strlcpy(item->metadata, local_path, sizeof(item->metadata));
    return offline_save(path, list);
}

bool offline_media_path(const char *directory, const OfflineItem *item,
                        char *path, size_t size)
{
#if !defined(TATER_MEDIA_ONLY) && !defined(HOST)
    return item->type == 'M' && snprintf(path, size, "%s\\%s.avi", directory, item->id) < (int)size;
#else
    return item->type == 'M' && snprintf(path, size, "%s/%s.avi", directory, item->id) < (int)size;
#endif
}

bool offline_media_ready(const char *directory, const OfflineItem *item)
{
    char path[320];
#if !defined(TATER_MEDIA_ONLY) && !defined(HOST)
    WIN32_FIND_DATAA info;
    if (!item->complete || !item->bytes ||
        !offline_media_path(directory, item, path, sizeof(path))) return false;
    HANDLE file = FindFirstFileA(path, &info);
    if (file == INVALID_HANDLE_VALUE) return false;
    FindClose(file);
    uint64_t size = ((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow;
    return !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && size == item->bytes;
#else
    struct stat info;
    return item->complete && item->bytes && offline_media_path(directory, item, path, sizeof(path)) &&
           stat(path, &info) == 0 && S_ISREG(info.st_mode) && (uint64_t)info.st_size == item->bytes;
#endif
}

bool offline_media_kind(const OfflineItem *item, const char *kind)
{
    if (!item || item->type != 'M' || !kind) return false;
    const char *field = strstr(item->metadata, "\"mediaType\":\"");
    if (!field) return false;
    field += sizeof("\"mediaType\":\"") - 1;
    size_t length = strlen(kind);
    return !strncmp(field, kind, length) && field[length] == '"';
}

bool offline_media_folder(const OfflineItem *item, unsigned level, char *out, size_t size)
{
    if (!out || !size) return false;
    out[0] = 0;
    if (!item || item->type != 'M') return false;
    const char *field = strstr(item->metadata, "\"path\":\"");
    if (!field) return false;
    field += sizeof("\"path\":\"") - 1;
    char path[1300];
    size_t used = 0;
    while (*field && *field != '"' && used + 1 < sizeof(path)) {
        char ch = *field++;
        if (ch == '\\' && *field) ch = *field++;
        path[used++] = ch;
    }
    if (*field != '"') return false;
    path[used] = 0;
    char *end = strrchr(path, '/');
    if (!end) end = strrchr(path, '\\');
    while (level-- && end) {
        *end = 0;
        end = strrchr(path, '/');
        if (!end) end = strrchr(path, '\\');
    }
    if (!end) return false;
    *end = 0;
    char *start = strrchr(path, '/');
    char *other = strrchr(path, '\\');
    if (!start || (other && other > start)) start = other;
    start = start ? start + 1 : path;
    if (!*start) return false;
    SDL_strlcpy(out, start, size);
    return true;
}

enum { OFFLINE_EVENT_LIMIT = 256, OFFLINE_EVENT_BYTES = 2800 };
typedef struct {
    unsigned count;
    char body[OFFLINE_EVENT_LIMIT][OFFLINE_EVENT_BYTES];
} OfflineEventQueue;
static OfflineEventQueue event_queue;

bool offline_event_path(const char *prefix, const char *address, const char *token,
                        char *path, size_t capacity)
{
    if (!prefix || !address || !token || !*token || !path || !capacity) return false;
    uint32_t hash = 2166136261u;
    const char *parts[] = {address, token};
    for (unsigned i = 0; i < 2; ++i) {
        for (const unsigned char *p = (const unsigned char *)parts[i]; *p; ++p) {
            hash ^= *p; hash *= 16777619u;
        }
        hash ^= 0xffu; hash *= 16777619u;
    }
    int size = snprintf(path, capacity, "%s-%08x.bin", prefix, hash);
    return size > 0 && (size_t)size < capacity;
}

static bool event_load(const char *path)
{
    event_queue.count = 0;
    FILE *file = fopen(path, "rb");
    if (!file && errno == ENOENT) {
        char previous[320];
        if (snprintf(previous, sizeof(previous), "%s.previous", path) < (int)sizeof(previous) &&
            rename(previous, path) == 0) file = fopen(path, "rb");
    }
    if (!file) return errno == ENOENT;
    char magic[8];
    unsigned count = 0;
    bool ok = fread(magic, 1, 8, file) == 8 && !memcmp(magic, "TTEVT01\n", 8) &&
              fread(&count, sizeof(count), 1, file) == 1 && count <= OFFLINE_EVENT_LIMIT;
    for (unsigned i = 0; ok && i < count; ++i)
        ok = fread(event_queue.body[i], OFFLINE_EVENT_BYTES, 1, file) == 1 &&
             memchr(event_queue.body[i], 0, OFFLINE_EVENT_BYTES) != NULL;
    if (ok) ok = fgetc(file) == EOF && !ferror(file);
    if (fclose(file)) ok = false;
    event_queue.count = ok ? count : 0;
    return ok;
}

static bool event_save(const char *path)
{
    char part[320], previous[320];
    if (snprintf(part, sizeof(part), "%s.part", path) >= (int)sizeof(part) ||
        snprintf(previous, sizeof(previous), "%s.previous", path) >= (int)sizeof(previous)) return false;
    FILE *file = fopen(part, "wb");
    if (!file) return false;
    bool ok = fwrite("TTEVT01\n", 1, 8, file) == 8 &&
              fwrite(&event_queue.count, sizeof(event_queue.count), 1, file) == 1 &&
              (!event_queue.count || fwrite(event_queue.body, OFFLINE_EVENT_BYTES,
                                            event_queue.count, file) == event_queue.count);
    if (fclose(file)) ok = false;
    if (!ok) { remove(part); return false; }
    remove(previous);
    bool had = rename(path, previous) == 0;
    if (rename(part, path) == 0) { remove(previous); return true; }
    if (had) rename(previous, path);
    remove(part);
    return false;
}

bool offline_event_append(const char *path, const char *body)
{
    if (!body || strlen(body) >= OFFLINE_EVENT_BYTES || !event_load(path) ||
        event_queue.count >= OFFLINE_EVENT_LIMIT) return false;
    memset(event_queue.body[event_queue.count], 0, OFFLINE_EVENT_BYTES);
    SDL_strlcpy(event_queue.body[event_queue.count++], body, OFFLINE_EVENT_BYTES);
    return event_save(path);
}

unsigned offline_event_flush(const char *path, OfflineEventSender sender, unsigned limit)
{
    if (!sender || !event_load(path)) return 0;
    unsigned sent = 0;
    while (event_queue.count && sent < limit && sender(event_queue.body[0])) {
        memmove(event_queue.body, event_queue.body + 1,
                (event_queue.count - 1) * OFFLINE_EVENT_BYTES);
        --event_queue.count;
        if (!event_save(path)) break;
        ++sent;
    }
    return sent;
}

bool offline_clear(const char *path, const char *media_directory, OfflineList *list)
{
#if !defined(TATER_MEDIA_ONLY) && !defined(HOST)
    char pattern[320];
    if (snprintf(pattern, sizeof(pattern), "%s\\*.avi", media_directory) >= (int)sizeof(pattern))
        return false;
    WIN32_FIND_DATAA found;
    HANDLE search = FindFirstFileA(pattern, &found);
    if (search != INVALID_HANDLE_VALUE) {
        bool ok = true;
        do {
            const char *name = found.cFileName;
            if (strlen(name) != 20 || strcmp(name + 16, ".avi") ||
                strspn(name, "0123456789abcdef") != 16) continue;
            char file[320];
            if (snprintf(file, sizeof(file), "%s\\%s", media_directory, name) >= (int)sizeof(file) ||
                !DeleteFileA(file)) ok = false;
        } while (FindNextFileA(search, &found));
        FindClose(search);
        if (!ok) return false;
    } else if (GetLastError() != ERROR_FILE_NOT_FOUND &&
               GetLastError() != ERROR_PATH_NOT_FOUND) return false;
#else
    DIR *directory = opendir(media_directory);
    if (directory) {
        bool ok = true;
        struct dirent *entry;
        while ((entry = readdir(directory))) {
            const char *name = entry->d_name;
            if (strlen(name) != 20 || strcmp(name + 16, ".avi") ||
                strspn(name, "0123456789abcdef") != 16) continue;
            char file[320];
            if (snprintf(file, sizeof(file), "%s/%s", media_directory, name) >= (int)sizeof(file) ||
                remove(file)) ok = false;
        }
        closedir(directory);
        if (!ok) return false;
    } else if (errno != ENOENT) return false;
#endif
    unsigned retained = 0;
    for (unsigned i = 0; i < list->count; ++i) {
        OfflineItem item = list->items[i];
        if (item.type == 'M' || !item.complete || !item.metadata[0]) continue;
        item.bytes = UINT64_MAX; /* installed, visible offline, no longer selected or pinned */
        list->items[retained++] = item;
    }
    list->count = retained;
    return offline_save(path, list);
}

static bool response_text(Response *response, char text[4096])
{
    size_t length = 0;
    int n;
    while (length + 1 < 4096 && (n = receive(response, text + length, 4095 - length)) > 0)
        length += (size_t)n;
    text[length] = 0;
    return length && (n == 0 || (response->known && response->received == response->total));
}

static bool job_status(const char *text, char id[65], char state[24], uint64_t *size)
{
    const char *p = strstr(text, "\"id\":\"");
    const char *s = strstr(text, "\"state\":\"");
    const char *z = strstr(text, "\"size\":");
    if (!p || !s) return false;
    p += 6; s += 9;
    if (strspn(p, "0123456789abcdef") != 64 || p[64] != '"') return false;
    memcpy(id, p, 64); id[64] = 0;
    size_t length = strcspn(s, "\"");
    if (!length || length >= 24) return false;
    memcpy(state, s, length); state[length] = 0;
    *size = z ? strtoull(z + 7, NULL, 10) : 0;
    return true;
}

const char *offline_download_video(const char *address, const char *token,
                                   const char *profile, const char *media_directory,
                                   OfflineItem *item, Response *response, Progress progress,
                                   bool (*make_space)(uint64_t bytes))
{
    if (item->type != 'M' || !item->metadata[0] || !create_directory(media_directory))
        return "Could not open offline video storage.";
    if (offline_media_ready(media_directory, item)) return NULL;
    const char *source = strstr(item->metadata, "\"sourceIndex\":");
    unsigned index = source ? (unsigned)strtoul(source + 14, NULL, 10) : 0;
    char body[2600];
    if (snprintf(body, sizeof(body), "%s\"source\":%u,\"profile\":\"%s\"}",
                 item->metadata, index, profile) >= (int)sizeof(body))
        return "Offline video metadata is too long.";
    char id[65] = "", state[24] = "", text[4096];
    uint64_t size = 0;
    if (!post_wait(response, address, token, "/api/v1/player/offline/media", body, 20000, progress) ||
        !response_text(response, text) || !job_status(text, id, state, &size)) {
        disconnect(response);
        return "Server could not prepare the offline video.";
    }
    disconnect(response);
    char url[160];
    snprintf(url, sizeof(url), "/api/v1/player/offline/media/%s", id);
    for (unsigned attempt = 0; strcmp(state, "ready") && attempt < 14400; ++attempt) {
        if (!strcmp(state, "failed")) return "Server could not transcode this video.";
        if (progress && !progress(0, 0)) return "Canceled.";
#if !defined(HOST) && !defined(__XSDK__)
        SDL_Delay(500);
#else
        const struct timespec wait = {.tv_sec = 0, .tv_nsec = 500000000L};
        nanosleep(&wait, NULL);
#endif
        if (!request_wait(response, address, token, url, 20000, progress) ||
            !response_text(response, text) || !job_status(text, id, state, &size)) {
            disconnect(response);
            return "Lost the server while preparing the video.";
        }
        disconnect(response);
    }
    if (strcmp(state, "ready") || !size) return "Offline video preparation timed out.";
    if (size > LONG_MAX) return "This offline video exceeds the console's 2 GB file limit.";
    if (make_space && !make_space(size)) return "Not enough space for the selected offline videos, even after clearing older games.";
    char destination[320], part[330];
    if (!offline_media_path(media_directory, item, destination, sizeof(destination)) ||
        snprintf(part, sizeof(part), "%s.part", destination) >= (int)sizeof(part))
        return "Offline video path is too long.";
    snprintf(url, sizeof(url), "/api/v1/player/offline/media/%s/file", id);
    if (!stream_request(response, address, token, url, progress) ||
        !response->known || response->total != size) {
        disconnect(response);
        return "Server video download did not match the prepared file.";
    }
    FILE *file = fopen(part, "wb");
    if (!file) { disconnect(response); return "Could not write the offline video."; }
    unsigned char buffer[32768];
    uint64_t received = 0;
    int n;
    while ((n = receive(response, buffer, sizeof(buffer))) > 0) {
        if (fwrite(buffer, 1, (size_t)n, file) != (size_t)n) break;
        received += (unsigned)n;
        if (progress && !progress((size_t)received, (size_t)size)) break;
    }
    bool okay = n == 0 && received == size;
    if (fclose(file)) okay = false;
    disconnect(response);
    if (!okay || rename(part, destination)) {
        remove(part);
        return "Offline video download was interrupted or storage is full.";
    }
    item->bytes = size;
    item->complete = true;
    return NULL;
}
