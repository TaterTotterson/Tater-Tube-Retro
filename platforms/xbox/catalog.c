#include "catalog.h"
#include "video_playback.h"
#ifndef TATER_MEDIA_ONLY
#include "emulators.h"
#include "xbox_install.h"
#endif
#include "platform_libc.h"
#include <stdlib.h>
#include <string.h>
#define JSMN_STATIC
#include "vendor/jsmn.h"

Row rows[MAX_ROWS];
int count, omitted;
PicksMeta picks_meta;
_Alignas(Download) _Alignas(Xbox360Install) static char arena[9 * 1024 * 1024];
static size_t used;
static char object[196608];
static jsmntok_t tokens[8192];
static int ntokens;
static char *json;

enum { ROW_CACHE_BUDGET = 2 * 1024 * 1024, ROW_CACHE_TTL = 60 * 1000 };
static struct CachedRows {
    Action section;
    char path[URL_SIZE], context[PATH_SIZE];
    void *data;
    size_t arena_size, size;
    int count;
    uint32_t cached_at, accessed;
} row_cache[8];
static size_t row_cache_bytes;

static void discard_cached_rows(struct CachedRows *entry)
{
    row_cache_bytes -= entry->size;
    free(entry->data);
    entry->data = NULL;
    entry->size = 0;
}

static struct CachedRows *find_cached_rows(Action section, const char *path, const char *context)
{
    for (size_t i = 0; i < SDL_arraysize(row_cache); i++) {
        struct CachedRows *entry = &row_cache[i];
        if (entry->data && entry->section == section && !strcmp(entry->path, path) &&
            !strcmp(entry->context, context))
            return entry;
    }
    return NULL;
}

void forget_cached_rows(Action section, const char *path, const char *context)
{
    struct CachedRows *entry = find_cached_rows(section, path, context);
    if (entry)
        discard_cached_rows(entry);
}

void clear_cached_rows(void)
{
    for (size_t i = 0; i < SDL_arraysize(row_cache); i++)
        discard_cached_rows(&row_cache[i]);
}

bool restore_cached_rows(Action section, const char *path, const char *context)
{
    struct CachedRows *entry = find_cached_rows(section, path, context);
    if (!entry)
        return false;
    uint32_t now = SDL_GetTicks();
    if (now - entry->cached_at >= ROW_CACHE_TTL) {
        discard_cached_rows(entry);
        return false;
    }
    // Rows only reference immutable literals and this fixed arena. Restore
    // the arena at its original address before making those rows visible.
    memcpy(arena, entry->data, entry->arena_size);
    memcpy(rows, (const char *)entry->data + entry->arena_size, entry->count * sizeof(*rows));
    used = entry->arena_size;
    count = entry->count;
    omitted = 0;
    entry->accessed = now;
    return true;
}

void cache_rows(Action section, const char *path, const char *context)
{
    size_t size = used + count * sizeof(*rows);
    if (!size || size > ROW_CACHE_BUDGET || omitted)
        return;
    forget_cached_rows(section, path, context);
    uint32_t now = SDL_GetTicks();
    struct CachedRows *slot;
    do {
        slot = NULL;
        struct CachedRows *oldest = NULL;
        for (size_t i = 0; i < SDL_arraysize(row_cache); i++) {
            struct CachedRows *entry = &row_cache[i];
            if (!entry->data)
                slot = entry;
            else if (!oldest || now - entry->accessed > now - oldest->accessed)
                oldest = entry;
        }
        if (slot && row_cache_bytes + size <= ROW_CACHE_BUDGET)
            break;
        discard_cached_rows(oldest);
    } while (true);

    char *snapshot = malloc(size);
    if (!snapshot)
        return;
    memcpy(snapshot, arena, used);
    memcpy(snapshot + used, rows, count * sizeof(*rows));
    *slot = (struct CachedRows){.section = section, .data = snapshot, .arena_size = used,
                                .size = size, .count = count, .cached_at = now, .accessed = now};
    SDL_strlcpy(slot->path, path, sizeof(slot->path));
    SDL_strlcpy(slot->context, context, sizeof(slot->context));
    row_cache_bytes += size;
}

void reset_rows(void)
{
    used = count = omitted = 0;
}

static const char *store(const char *s)
{
    if (!s || !*s)
        return "";
    size_t n = strlen(s) + 1;
    char *p = arena + used;
    used += n;
    memcpy(p, s, n);
    return p;
}

const char *catalog_store(const char *value)
{
    if (!value || strlen(value) + 1 > sizeof(arena) - used) {
        omitted++;
        return NULL;
    }
    return store(value);
}

Row *add(Action action, const char *title, const char *link, const char *detail, const char *art)
{
    if (!title) title = "";
    if (!link) link = "";
    if (!detail) detail = "";
    if (!art) art = "";
    size_t bytes = strlen(title) + strlen(link) + strlen(detail) + strlen(art) + 4;
    if (count == MAX_ROWS || bytes > sizeof(arena) - used) {
        omitted++;
        return NULL;
    }
    Row *r = &rows[count++];
    *r = (Row){.title = store(title), .link = store(link), .detail = store(detail),
               .art = store(art), .action = action};
    return r;
}

static int after(int index)
{
    if (index < 0 || index >= ntokens)
        return ntokens;
    int end = tokens[index++].end;
    while (index < ntokens && tokens[index].start < end)
        ++index;
    return index;
}

static bool parse(size_t length)
{
    jsmn_parser parser;
    jsmn_init(&parser);
    json = object;
    ntokens = jsmn_parse(&parser, json, length, tokens, sizeof(tokens) / sizeof(tokens[0]));
    return ntokens > 0 && tokens[0].type == JSMN_OBJECT && after(0) == ntokens;
}

static int key(int obj, const char *name)
{
    if (obj < 0 || obj >= ntokens || tokens[obj].type != JSMN_OBJECT)
        return -1;
    for (int i = obj + 1; i + 1 < ntokens && tokens[i].start < tokens[obj].end; i = after(i + 1)) {
        int n = tokens[i].end - tokens[i].start;
        if (n == (int)strlen(name) && !memcmp(json + tokens[i].start, name, n))
            return i + 1;
    }
    return -1;
}

// Decode JSON strings in place once, retaining UTF-8 for SDL_ttf.
static const char *value(int index)
{
    if (index < 0 || index >= ntokens)
        return "";
    jsmntok_t *t = &tokens[index];
    if (t->type != JSMN_STRING && t->type != JSMN_PRIMITIVE)
        return "";
    char *s = json + t->start;
    if (!json[t->end])
        return s;
    json[t->end] = 0;
    char *d = s;
    for (char *p = s; *p; p++) {
        if (*p != '\\') {
            *d++ = *p;
            continue;
        }
        p++;
        if (*p == 'u') {
            char hex[5] = {0};
            memcpy(hex, p + 1, 4);
            unsigned code = strtoul(hex, NULL, 16);
            p += 4;
            if (code < 32 || (code >= 0xd800 && code <= 0xdfff))
                code = ' ';
            if (code < 128)
                *d++ = code;
            else {
                if (code >= 2048) {
                    *d++ = 0xe0 | (code >> 12);
                    *d++ = 0x80 | ((code >> 6) & 63);
                } else
                    *d++ = 0xc0 | (code >> 6);
                *d++ = 0x80 | (code & 63);
            }
        } else
            *d++ = strchr("\"\\/", *p) ? *p : ' ';
    }
    *d = 0;
    return s;
}
static const char *field(int obj, const char *name)
{
    return value(key(obj, name));
}
bool token_valid(const char *s)
{
    return strlen(s) == 64 && strspn(s, "0123456789abcdef") == 64;
}

static bool pick_id_valid(const char *s)
{
    size_t length = strlen(s);
    return length > 0 && length <= 64 && strspn(s, "0123456789abcdef-") == length;
}

static bool small(Response *r)
{
    size_t size = 0;
    for (;;) {
        if (size >= sizeof(object) - 1)
            return false;
        int n = receive(r, object + size, sizeof(object) - 1 - size);
        if (n < 0)
            return false;
        if (!n)
            break;
        size += n;
    }
    object[size] = 0;
    return parse(size);
}

bool read_token(Response *r, char token[65])
{
    if (!small(r))
        return false;
    int data = key(0, "data");
    const char *s = field(data, "token");
    if (!token_valid(s))
        return false;
    memcpy(token, s, 65);
    return true;
}

bool read_data_field(Response *r, const char *name, char *output, size_t capacity)
{
    if (!capacity || !small(r))
        return false;
    const char *found = field(key(0, "data"), name);
    if (!*found || strlen(found) >= capacity)
        return false;
    SDL_strlcpy(output, found, capacity);
    return true;
}

static size_t decode_pick_image(const char *encoded, unsigned char output[PICK_ART_BYTES])
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    unsigned bits = 0, value = 0;
    size_t size = 0;
    for (const char *p = encoded; *p && *p != '='; ++p) {
        const char *digit = strchr(alphabet, *p);
        if (!digit)
            return 0;
        value = (value << 6) | (unsigned)(digit - alphabet);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (size == PICK_ART_BYTES)
                return 0;
            output[size++] = (unsigned char)(value >> bits);
            value &= (1u << bits) - 1u;
        }
    }
    static const unsigned char png[] = {137, 80, 78, 71, 13, 10, 26, 10};
    return size >= sizeof(png) && !memcmp(output, png, sizeof(png)) ? size : 0;
}

bool read_pick_art(Response *r, PickArt *art)
{
    *art = (PickArt){0};
    if (!small(r))
        return false;
    int data = key(0, "data");
    art->enabled = !strcmp(field(data, "enabled"), "true");
    art->pending = !strcmp(field(data, "pending"), "true");
    if (art->enabled) {
        art->watch_size = decode_pick_image(field(data, "watch"), art->watch);
        art->play_size = decode_pick_image(field(data, "play"), art->play);
    }
    return true;
}

// Older servers expose the link state in player/home but not recommendations.
// The home response can contain a large library, so only buffer its small
// capabilities object instead of the entire response.
static bool read_home_tater_link(Response *r)
{
    unsigned char chunk[4096];
    char capability[4096];
    char last_string[32] = "", pending_key[32] = "";
    size_t string_size = 0, capability_size = 0;
    int depth = 0;
    bool quoted = false, escaped = false, in_data = false, in_capabilities = false;
    int n;
    while ((n = receive(r, chunk, sizeof(chunk))) > 0) {
        for (int i = 0; i < n; ++i) {
            char c = (char)chunk[i];
            if (in_capabilities) {
                if (capability_size >= sizeof(capability) - 1)
                    return false;
                capability[capability_size++] = c;
            }
            if (quoted) {
                if (escaped)
                    escaped = false;
                else if (c == '\\')
                    escaped = true;
                else if (c == '"') {
                    quoted = false;
                    last_string[string_size] = 0;
                } else if (string_size < sizeof(last_string) - 1)
                    last_string[string_size++] = c;
                continue;
            }
            if (c == '"') {
                quoted = true;
                string_size = 0;
            } else if (c == ':') {
                SDL_strlcpy(pending_key, last_string, sizeof(pending_key));
            } else if (c == '{' || c == '[') {
                if (depth == 1 && c == '{' && !strcmp(pending_key, "data"))
                    in_data = true;
                else if (depth == 2 && in_data && c == '{' &&
                         !strcmp(pending_key, "capabilities")) {
                    in_capabilities = true;
                    capability[0] = c;
                    capability_size = 1;
                }
                pending_key[0] = 0;
                if (++depth > 128)
                    return false;
            } else if (c == '}' || c == ']') {
                if (in_capabilities && depth == 3 && c == '}') {
                    capability[capability_size] = 0;
                    jsmn_parser parser;
                    jsmntok_t fields[64];
                    jsmn_init(&parser);
                    int parsed = jsmn_parse(&parser, capability, capability_size, fields,
                                            sizeof(fields) / sizeof(fields[0]));
                    if (parsed < 3 || fields[0].type != JSMN_OBJECT)
                        return false;
                    for (int j = 1; j + 1 < parsed; j += 2) {
                        jsmntok_t *key = &fields[j], *value = &fields[j + 1];
                        if (key->type == JSMN_STRING && key->end - key->start == 9 &&
                            !memcmp(capability + key->start, "taterLink", 9))
                            return value->type == JSMN_PRIMITIVE &&
                                   value->end - value->start == 4 &&
                                   !memcmp(capability + value->start, "true", 4);
                    }
                    return false;
                }
                if (in_data && depth == 2 && c == '}')
                    in_data = false;
                if (--depth < 0)
                    return false;
                pending_key[0] = 0;
            } else if (c == ',') {
                pending_key[0] = 0;
            }
        }
    }
    return false;
}

bool server_tater_linked(Response *r, const char *address, const char *token,
                         Progress progress)
{
    bool linked = request_wait(r, address, token, "/api/v1/player/home", 5000, progress) &&
                  read_home_tater_link(r);
    disconnect(r);
    return linked;
}

bool read_activity(Response *r)
{
    if (!small(r))
        return false;
    int obj = key(0, "data");
    if (obj < 0)
        return false;
    for (int i = obj + 1; i + 1 < ntokens && tokens[i].start < tokens[obj].end; i = after(i + 1)) {
        const char *id = value(i);
        bool on = !strcmp(field(i + 1, "favorite"), "true");
        for (int j = 0; j < count; j++)
            if (rows[j].action == ROM && !strcmp(rows[j].link, id))
                rows[j].favorite = on;
    }
    return true;
}

// Keep only server-relative API paths. Never forward credentials to metadata hosts.
static const char *api(const char *url)
{
    const char *path = url;
    if (!strncmp(url, "http://", 7) || !strncmp(url, "https://", 8))
        path = strchr(strstr(url, "://") + 3, '/');
    if (!path || strncmp(path, "/api/", 5) || strlen(path) >= URL_SIZE || strpbrk(path, "\r\n "))
        return "";
    return path;
}

bool encode_query(char *dst, size_t cap, const char *src)
{
    static const char hex[] = "0123456789ABCDEF";
    while (*src) {
        unsigned char c = *src++;
        if (cap < 4)
            return false;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            strchr("-_.~", c)) {
            *dst++ = c;
            --cap;
        } else {
            *dst++ = '%';
            *dst++ = hex[c >> 4];
            *dst++ = hex[c & 15];
            cap -= 3;
        }
    }
    *dst = 0;
    return true;
}

#if !defined(TATER_MEDIA_ONLY) || defined(TATER_XBOX360_ROM)
static unsigned game_size(int index, unsigned limit)
{
    const char *value = field(index, "size");
    char *end;
    unsigned long size = strtoul(value, &end, 10);
    return *value && *value != '-' && !*end && size <= limit ? (unsigned)size : 0;
}

static bool arcade_zip(const char *name)
{
    size_t base = strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_");
    return base > 0 && base <= 38 && !SDL_strcasecmp(name + base, ".zip");
}

static bool disc_track(int index, DownloadTrack *track, unsigned *total)
{
    const char *name = field(index, "name"), *id = field(index, "id");
    const char *version = field(index, "version");
    const char *extension = strrchr(name, '.');
    unsigned size = game_size(index, MAX_DISC_BYTES - *total);
    if (!size || !token_valid(id) || !*version || strlen(version) >= sizeof(track->version) ||
        strlen(name) >= sizeof(track->name) || !safe_path(name) || !extension)
        return false;
    if (SDL_strcasecmp(extension, ".bin") && SDL_strcasecmp(extension, ".wav") &&
        SDL_strcasecmp(extension, ".iso") && SDL_strcasecmp(extension, ".mp3"))
        return false;
    strcpy(track->name, name);
    strcpy(track->file, id);
    strcpy(track->version, version);
    track->size = size;
    *total += size;
    return true;
}

static void game(int obj, const Emulator *emu, unsigned *tally, bool psx_chd, const char *reason)
{
    int list = key(obj, "files");
    if (list < 0 || tokens[list].type != JSMN_ARRAY || !tokens[list].size)
        return;
    int first = list + 1, count = tokens[list].size;
    const char *id = field(obj, "id"), *file = field(first, "id"), *version = field(first, "version");
    const char *name = field(first, "name"), *extension = strrchr(name, '.');
    unsigned limit = emu->media == DISC_IMAGE ? MAX_DISC_BYTES
                     : emu->media == NINTENDO64 ? MAX_N64_BYTES : MAX_CART_BYTES;
    unsigned size = game_size(first, limit);
    if (!token_valid(id) || !token_valid(file) || !*version || strlen(version) >= 80 ||
        !size || !extension || !safe_path(name) || strlen(name) >= sizeof(((Download *)0)->name) ||
        !emulator_file_type(emu, extension))
        return;
    bool cue = emu->media == DISC_IMAGE && !SDL_strcasecmp(extension, ".cue");
    if (!cue && !psx_chd && !strcmp(emu->id, "psx"))
        return;
    if (cue ? (count < 2 || count > MAX_DISC_TRACKS + 1 || size > (1u << 20)) : count != 1)
        return;
    if (emu->media == ARCADE_SET && !arcade_zip(name))
        return;
    size_t offset = (used + _Alignof(Download) - 1) & ~((size_t)_Alignof(Download) - 1);
    size_t bytes = sizeof(Download) + (size_t)(count - 1) * sizeof(DownloadTrack);
    if (!tally && offset + bytes > sizeof(arena)) {
        omitted++;
        return;
    }
    Download *download = tally ? NULL : (void *)(arena + offset);
    unsigned total = size;
    unsigned track = 0;
    DownloadTrack scratch;
    for (int f = after(first); track < (unsigned)(count - 1); f = after(f), ++track) {
        if (!disc_track(f, download ? &download->tracks[track] : &scratch, &total))
            return;
    }
    if (tally) {
        ++*tally;
        return;
    }
    strcpy(download->id, id);
    strcpy(download->file, file);
    strcpy(download->version, version);
    strcpy(download->extension, extension);
    strcpy(download->name, name);
    download->size = size;
    download->track_count = track;
    download->arcade_name[0] = 0;
    if (emu->media == ARCADE_SET)
        strcpy(download->arcade_name, name);
    used = offset + bytes;
    const char *art = field(obj, "art");
    char cover[196] = "";
    if (strlen(art) >= 66 && art[64] == '-' && strspn(art, "abcdef0123456789") == 64)
        snprintf(cover, sizeof(cover), GAME_FILES "%.64s", art);
    Row *row = add(ROM, field(obj, "title"), "", *reason ? reason : field(obj, "genre"), cover);
    if (row) {
        row->link = download->id;
        row->number = (unsigned)(emu - xbox_emulators);
    }
}

#endif

static void category(int i, int depth)
{
    if (depth > 6)
        return;
    int children = key(i, "children");
    if (children >= 0) {
        for (int j = children + 1; j < ntokens && tokens[j].start < tokens[children].end;
             j = after(j))
            category(j, depth + 1);
        return;
    }
    const char *id = field(i, "id");
    if (strncmp(id, "local:", 6) && strncmp(id, "local-discover:", 15))
        return;
    char escaped[512], link[640];
    if (!encode_query(escaped, sizeof(escaped), id))
        return;
    snprintf(link, sizeof(link), "/api/tater/usenet/items?category_id=%s", escaped);
    add(MEDIA, field(i, "title"), link, field(i, "detail"), "");
}

static void stream_categories(int root, const char *group)
{
    if (strcmp(field(root, "id"), "stream"))
        return;
    int children = key(root, "children");
    if (children < 0 || tokens[children].type != JSMN_ARRAY)
        return;
    if (*group) {
        int list = -1;
        for (int i = children + 1; i < ntokens && tokens[i].start < tokens[children].end; i = after(i)) {
            const char *id = field(i, "id");
            if (!strcmp(*id ? id : field(i, "type"), group)) {
                list = key(i, "children");
                break;
            }
        }
        if (list < 0 || tokens[list].type != JSMN_ARRAY)
            return;
        children = list;
    }
    for (int i = children + 1; i < ntokens && tokens[i].start < tokens[children].end; i = after(i)) {
        const char *title = field(i, "title"), *type = field(i, "type"), *id = field(i, "id");
        if (!*title)
            continue;
        if (!strcmp(type, "search")) {
            add(STREAM_SEARCH, title, "", "Find a title", "");
        } else if (key(i, "children") >= 0) {
            add(STREAM_MENU, title, *id ? id : type, "", "");
        } else {
            char path[512], escaped[256], period[48];
            if (!encode_query(escaped, sizeof(escaped), id) || !*escaped)
                continue;
            if (!strcmp(type, "discover"))
                snprintf(path, sizeof(path), "/api/tater/usenet/discover?catalog=%s", escaped);
            else if (!strcmp(type, "trending")) {
                if (!encode_query(escaped, sizeof(escaped), field(i, "category")) ||
                    !encode_query(period, sizeof(period), field(i, "time")))
                    continue;
                snprintf(path, sizeof(path), "/api/tater/usenet/trending?category=%s&period=%s", escaped, period);
            } else
                snprintf(path, sizeof(path), "/api/tater/usenet/items?category_id=%s", escaped);
            add(STREAM_ITEMS, title, path, field(i, "detail"), "");
        }
    }
}

bool json_escape(char *dest, size_t cap, const char *s)
{
    while (*s) {
        if (cap < 3)
            return false;
        if (*s == '"' || *s == '\\') {
            *dest++ = '\\';
            cap--;
        }
        *dest++ = (unsigned char)*s < 32 ? ' ' : *s;
        cap--;
        s++;
    }
    *dest = 0;
    return true;
}

// Save only the fields accepted by playstate. Stream URLs carry player
// credentials and must never enter watch history.
static const char *playstate(int obj, unsigned duration_seconds)
{
    static char buf[2500], title[512], path[1300], category[256], media[64];
    if (!*field(obj, "path") || !*field(obj, "categoryId") ||
        !json_escape(title, sizeof(title), field(obj, "title")) ||
        !json_escape(category, sizeof(category), field(obj, "categoryId")) ||
        !json_escape(media, sizeof(media), field(obj, "mediaType")) ||
        !json_escape(path, sizeof(path), field(obj, "path")))
        return NULL;
    int n = snprintf(buf, sizeof(buf),
                     "{\"title\":\"%s\",\"categoryId\":\"%s\",\"path\":\"%s\","
                     "\"mediaType\":\"%s\",\"durationMs\":%u,\"sourceIndex\":%d,",
                     title, category, path, media, duration_seconds * 1000u, atoi(field(obj, "sourceIndex")));
    if (n < 0 || (size_t)n >= sizeof(buf) || (size_t)n + 1 > sizeof(arena) - used)
        return NULL;
    return store(buf);
}

#ifndef TATER_MEDIA_ONLY
void add_xbox_game(const XboxGame *game, const char *title, const char *detail, const char *cover)
{
    if (sizeof(*game) > sizeof(arena) - used) {
        omitted++;
        return;
    }
    XboxGame *install = (void *)(arena + used);
    *install = *game;
    used += sizeof(*install);
    Row *row = add(XBOX_INSTALL, title, "", detail, cover);
    if (row)
        row->link = install->id;
}
#endif

#ifndef TATER_MEDIA_ONLY
static void xbox_game(int obj, const char *reason)
{
    int files = key(obj, "files");
    const char *id = field(obj, "id"), *title = field(obj, "title");
    if (strcmp(field(obj, "system"), "xbox") || files < 0 ||
        tokens[files].type != JSMN_ARRAY || tokens[files].size != 1 || !*title || !token_valid(id))
        return;
    const char *version = field(files + 1, "version");
    const char *extension = strrchr(field(files + 1, "name"), '.');
    if (!xbox_install_version_valid(version) || !extension ||
        (SDL_strcasecmp(extension, ".iso") && SDL_strcasecmp(extension, ".xiso") &&
         SDL_strcasecmp(extension, ".cso")))
        return;
    XboxGame install = {0};
    strcpy(install.id, id);
    strcpy(install.version, version);
    const char *art = field(obj, "art");
    char cover[196] = "";
    if (strlen(art) >= 66 && art[64] == '-' && strspn(art, "abcdef0123456789") == 64)
        snprintf(cover, sizeof(cover), GAME_FILES "%.64s", art);
    add_xbox_game(&install, title, *reason ? reason : "Download & Play", cover);
}
#endif

static const Xbox360Install *xbox360_install(int obj, bool arcade)
{
    const char *title = field(obj, "titleId"), *header = field(obj, "header");
    int sizes = key(obj, "sizes");
    if (strlen(title) != 8 || strlen(header) < 8 || strlen(header) >= (arcade ? 43u : 38u) || sizes < 0 ||
        tokens[sizes].type != JSMN_ARRAY || tokens[sizes].size < (arcade ? 1 : 2) ||
        (arcade && tokens[sizes].size != 1) ||
        tokens[sizes].size > XBOX360_MAX_MEMBERS)
        return NULL;
    unsigned members = tokens[sizes].size;
    size_t start = (used + _Alignof(Xbox360Install) - 1) & ~(_Alignof(Xbox360Install) - 1);
    size_t end = start + sizeof(Xbox360Install) + members * sizeof(uint32_t);
    if (end > sizeof(arena) || after(sizes) != sizes + 1 + (int)members)
        return NULL;
    Xbox360Install *install = (void *)(arena + start);
    *install = (Xbox360Install){.count = members};
    strcpy(install->title, title);
    strcpy(install->header, header);
    for (unsigned i = 0; i < members; ++i) {
        const char *size = value(sizes + 1 + i);
        char *tail;
        unsigned long long bytes = strtoull(size, &tail, 10);
        if (*size < '0' || *size > '9' || !bytes || *tail ||
            bytes > (arcade ? UINT32_MAX : (1u << 30)))
            return NULL;
        install->sizes[i] = (uint32_t)bytes;
    }
    used = end;
    return install;
}

static void xbox360_game(int obj, const char *detail, bool arcade)
{
    const char *id = field(obj, "id"), *title = field(obj, "title");
    if (!token_valid(id) || !*title)
        return;
    const char *art = field(obj, "art");
    char cover[sizeof(GAME_FILES) + 64] = "";
    if (strlen(art) >= 66 && art[64] == '-' && strspn(art, "abcdef0123456789") == 64)
        snprintf(cover, sizeof(cover), GAME_FILES "%.64s", art);
    int install = key(obj, "install");
    if (install < 0 && obj != 0)
        install = key(0, "install");
    Row *row = add(arcade ? XBOX360_ARCADE_INSTALL : XBOX360_INSTALL, title, id, detail, cover);
    if (row)
        row->xbox360_install = xbox360_install(install, arcade);
}

static void item(Action section, const char *context, const char *name)
{
    if (section == XBOX360_LIST) {
        xbox360_game(0, "", false);
        return;
    }
    if (section == XBOX360_ARCADE) {
        xbox360_game(0, "", true);
        return;
    }
#ifndef TATER_MEDIA_ONLY
    if (section == XBOX_LIST) {
        xbox_game(0, "");
        return;
    }
#endif
    if (section == CATEGORIES) {
        category(0, 0);
        return;
    }
    if (section == STREAM_MENU) {
        stream_categories(0, context);
        return;
    }
    if (!strcmp(name, "game_picks")) {
#ifdef TATER_MEDIA_ONLY
        int game_obj = key(0, "game");
        const char *system = field(game_obj, "system");
        if (!strcmp(system, "xbox360")) {
            if (key(0, "install") >= 0)
                xbox360_game(game_obj, field(0, "reason"), !strcmp(field(0, "kind"), "arcade"));
            else if (picks_meta.legacy_game_count < SDL_arraysize(picks_meta.legacy_games)) {
                const char *id = field(game_obj, "id");
                if (token_valid(id)) {
                    unsigned index = picks_meta.legacy_game_count++;
                    SDL_strlcpy(picks_meta.legacy_games[index].id, id,
                                sizeof(picks_meta.legacy_games[index].id));
                    SDL_strlcpy(picks_meta.legacy_games[index].reason, field(0, "reason"),
                                sizeof(picks_meta.legacy_games[index].reason));
                }
            }
        }
#ifdef TATER_XBOX360_ROM
        else {
            const Emulator *emu = emulator_for(system);
            if (emu && emulator_installed(emu))
                game(game_obj, emu, NULL, true, field(0, "reason"));
        }
#endif
#else
        const char *id = field(0, "id");
        int item = key(0, "game");
        if (item >= 0) {
            int playable = 0;
            for (int i = 0; i < count; ++i)
                playable += rows[i].action == ROM || rows[i].action == XBOX_INSTALL;
            if (playable >= 3)
                return;
            const char *system = field(item, "system");
            const char *reason = field(0, "reason");
            const Emulator *emu = emulator_for(system);
            if (!strcmp(system, "xbox"))
                xbox_game(item, reason);
            else if (emu && emulator_installed(emu))
                game(item, emu, NULL, pcsxbox_v25_installed(), reason);
            return;
        }
        if (token_valid(id))
            add(GAME_PICK, "Game pick", id, field(0, "reason"), "");
#endif
        return;
    }
    int obj = section == PICKS ? key(0, "launch") : 0;
    const char *title = field(0, "title");
    const char *art = api(field(obj, "poster"));
    const char *detail = field(obj, "artist");
    if (!*detail)
        detail = field(obj, section == TRACKS ? "albumArtist" : "mediaType");
    if (!*title || obj < 0)
        return;
    if (section == STREAM_ITEMS) {
        const char *nzb = field(obj, "nzbUrl");
        const char *query = field(obj, "searchQuery");
        if ((!strncmp(nzb, "http://", 7) || !strncmp(nzb, "https://", 8)) && strlen(nzb) < URL_SIZE)
            add(STREAM_RESULT, title, nzb, field(obj, "sizeText"), art);
        else if (!strcmp(field(obj, "type"), "discovery") && *query)
            add(STREAM_SEARCH, title, query, "Find streams", art);
        return;
    }
    if (section == PICKS && !strncmp(field(obj, "type"), "local", 5)) {
        const char *reason = field(0, "reason");
        if (*reason)
            detail = reason;
    }
    if (section == RECENT_PICKS) {
        if (count >= 6)
            return;
        detail = "Recently added";
    }
    static char link[URL_SIZE], escaped[URL_SIZE], cat[512];
    const char *id = field(obj, "id");
    const char *category_id = field(obj, "categoryId");
    const char *stream = api(field(obj, "streamUrl"));
    if (section == PUBLIC || section == PUBLIC_TV || section == VIDEOS) {
        if (!*id || strlen(id) > 128 ||
            strspn(id, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") !=
                strlen(id))
            return;
        if (section == PUBLIC)
            add(VIDEOS, title, id, "Playlist", art);
        else if (section == PUBLIC_TV) {
            char label[200];
            snprintf(label, sizeof(label), "%02d  %.170s", count + 2, title);
            add(LIVE, label, id, "YouTube playlist", "");
        } else {
            snprintf(link, sizeof(link), PUBLIC_URL "/%s/%s/stream?quality=360", context, id);
            add(CLIP, title, link, "YouTube", art);
        }
    } else if (section == CHANNELS || section == AIR) {
        const char *number = field(obj, "number");
        if (!encode_query(escaped, 256, number) || !*number)
            return;
        if (section == AIR)
            snprintf(link, sizeof(link), "/api/tater/ota/stream?channel=%.256s", escaped);
        else
            snprintf(link, sizeof(link), "/api/tater/tv/channel/%.256s/stream", escaped);
        char label[200];
        snprintf(label, sizeof(label), "%.8s  %.170s", number, title);
        if (section == CHANNELS)
            art = api(field(obj, "logoUrl"));
        Row *row = add(LIVE, label, link, field(key(obj, "now"), "title"), art);
        if (row && section == CHANNELS && *art && strcmp(field(obj, "logoOverlayEnabled"), "false")) {
            const char *placement = field(obj, "logoPosition");
            unsigned corner = CHANNEL_LOGO_BOTTOM_RIGHT;
            if (!strcmp(placement, "top_left")) corner = CHANNEL_LOGO_TOP_LEFT;
            else if (!strcmp(placement, "top_right")) corner = CHANNEL_LOGO_TOP_RIGHT;
            else if (!strcmp(placement, "bottom_left")) corner = CHANNEL_LOGO_BOTTOM_LEFT;
            row->number = CHANNEL_LOGO_ENABLED | corner;
        }
    } else if (section == MUSIC || section == ALBUMS) {
        const char *keyname = field(obj, "key");
        if (!*keyname)
            keyname = field(obj, "ratingKey");
        if (!strncmp(category_id, "local:", 6))
            category_id += 6;
        if (!encode_query(escaped, 1800, section == MUSIC ? category_id : keyname) || !*escaped)
            return;
        snprintf(link, sizeof(link), "/api/tater/music/%s=%.1800s",
                 section == MUSIC ? "albums?category_id" : "tracks?album_id", escaped);
        add(section == MUSIC ? ALBUMS : TRACKS, title, link, detail, art);
    } else if (*stream) {
        Row *row = add(section == TRACKS ? SONG : MOVIE, title, stream, detail, art);
        if (row) {
            const char *duration = field(obj, "durationSeconds");
            if (!*duration)
                duration = field(obj, "duration");
            unsigned long seconds = strtoul(duration, NULL, 10);
            if (seconds <= UINT32_MAX / 1000u)
                row->duration_seconds = (unsigned)seconds;
            if (row->action == SONG) {
                const char *album = field(obj, "album");
                if (strlen(album) + 1 <= sizeof(arena) - used)
                    row->album = store(album);
            } else {
                row->number = (unsigned)strtoul(field(obj, "viewOffsetSeconds"), NULL, 10);
                row->playstate = playstate(obj, row->duration_seconds);
            }
        }
    } else if (*category_id && *field(obj, "path")) {
        if (!encode_query(cat, sizeof(cat), category_id) || !encode_query(escaped, 1400, field(obj, "path")))
            return;
        snprintf(link, sizeof(link),
                 "/api/tater/usenet/items?category_id=%s%.512s&source=%d&path=%.1400s",
                 strncmp(category_id, "local:", 6) ? "local:" : "", cat,
                 atoi(field(obj, "sourceIndex")), escaped);
        add(MEDIA, title, link, section == PICKS || section == RECENT_PICKS ? detail : "Browse", art);
    }
}

static const char *array_name(Action a)
{
    switch (a) {
    case CATEGORIES:
    case STREAM_MENU:
        return "categories";
    case SYSTEM_LIST:
    case SNES_LIST:
    case XBOX_LIST:
    case XBOX360_LIST:
    case XBOX360_ARCADE:
        return "games";
    case PUBLIC:
    case PUBLIC_TV:
        return "playlists";
    case MUSIC:
        return "libraries";
    case ALBUMS:
        return "albums";
    case TRACKS:
        return "tracks";
    case AIR:
    case CHANNELS:
        return "channels";
    default:
        return "items";
    }
}

static unsigned public_tv_duration(const char *text)
{
    enum { DEFAULT_SECONDS = 300, MAX_SECONDS = 86400 };
    if (*text < '0' || *text > '9')
        return DEFAULT_SECONDS;

    // nxdk's strtod is unimplemented. Only the whole seconds and the first
    // fractional digit are needed to round a playlist duration.
    char *end;
    unsigned long whole = strtoul(text, &end, 10);
    if (whole > MAX_SECONDS)
        return DEFAULT_SECONDS;

    bool has_fraction = false, round_up = false;
    if (*end == '.') {
        const char *fraction = ++end;
        size_t digits = strspn(fraction, "0123456789");
        if (!digits)
            return DEFAULT_SECONDS;
        has_fraction = strspn(fraction, "0") < digits;
        round_up = *fraction >= '5';
        end += digits;
    }
    if (*end || (!whole && !has_fraction) || (whole == MAX_SECONDS && has_fraction))
        return DEFAULT_SECONDS;
    unsigned seconds = (unsigned)whole + (unsigned)round_up;
    return seconds < 5 ? 5 : seconds;
}

static void public_tv_video(PublicTvPlaylist *playlist)
{
    const char *id = field(0, "id");
    if (strlen(id) != sizeof(playlist->videos[0].id) - 1 ||
        strspn(id, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != strlen(id) ||
        playlist->count == PUBLIC_TV_MAX_VIDEOS)
        return;
    PublicTvVideo *video = &playlist->videos[playlist->count++];
    memcpy(video->id, id, sizeof(video->id));
    video->seconds = public_tv_duration(field(0, "duration"));
}

// Only retain a single element of data.<array>. A game catalog can exceed
// the console's memory before filtering out other systems and BIOS files.
static bool read_items(Response *r, Action section, const char *context, unsigned *totals,
                       PublicTvPlaylist *playlist)
{
    static unsigned char chunk[16384];
#if !defined(TATER_MEDIA_ONLY) || defined(TATER_XBOX360_ROM)
    bool games = section == SNES_LIST || section == SYSTEM_LIST;
    bool psx_chd = games && pcsxbox_v25_installed();
#else
    (void)totals;
#endif
    if (section == PICKS)
        picks_meta = (PicksMeta){0};
    int depth = 0, array = 0, record = 0;
    bool batch_record = false;
    bool quoted = false, escape = false, active = false, seen = false, overflow = false;
    char property[48] = "", current[48] = "";
    size_t len = 0, name_len = 0;
    for (;;) {
        int n = receive(r, chunk, sizeof(chunk));
        if (n < 0)
            return false;
        if (!n)
            break;
        for (int i = 0; i < n; ++i) {
            char c = chunk[i];
            if (record) {
                if (len < sizeof(object) - 1)
                    object[len++] = c;
                else
                    overflow = true;
            }
            if (quoted) {
                if (escape)
                    escape = false;
                else if (c == '\\')
                    escape = true;
                else if (c == '"') {
                    quoted = false;
                    property[name_len] = 0;
                } else if (!record && name_len + 1 < sizeof(property))
                    property[name_len++] = c;
                continue;
            }
            if (c == '"') {
                quoted = true;
                name_len = 0;
                continue;
            }
            if (c == '{' || c == '[') {
                if (++depth > 128)
                    return false;
                if (depth == 2 && c == '{')
                    active = !strcmp(property, "data");
                if (section == PICKS && active && depth == 3 && c == '{' &&
                    !strcmp(property, "batch")) {
                    record = depth;
                    batch_record = true;
                    len = 1;
                    object[0] = c;
                    overflow = false;
                }
                if (active && depth == 3 && c == '[' &&
                    (!strcmp(property, array_name(section)) ||
                     (section == PICKS && (!strcmp(property, "game_picks") ||
                                          !strcmp(property, "recommendations"))))) {
                    seen = true;
                    array = depth;
                    strcpy(current, property);
                } else if (array && depth == array + 1 && c == '{') {
                    record = depth;
                    len = 1;
                    object[0] = c;
                    overflow = false;
                }
            } else if (c == '}' || c == ']') {
                if (record && depth == record) {
                    if (overflow) {
                        if (!playlist)
                            omitted++;
                    } else {
                        object[len] = 0;
                        if (!parse(len))
                            return false;
                        if (batch_record) {
                            SDL_strlcpy(picks_meta.batch_id, field(0, "id"), sizeof(picks_meta.batch_id));
                            SDL_strlcpy(picks_meta.assistant_name, field(0, "assistant_name"),
                                        sizeof(picks_meta.assistant_name));
                        } else if (playlist)
                            public_tv_video(playlist);
#if !defined(TATER_MEDIA_ONLY) || defined(TATER_XBOX360_ROM)
                        else if (games) {
                            const char *system = field(0, "system");
                            if (totals || !strcmp(system, context)) {
                                const Emulator *emu = emulator_for(system);
                                if (emu)
                                    game(0, emu, totals ? &totals[emu - xbox_emulators] : NULL, psx_chd, "");
                            }
                        }
#endif
                        else {
                            if (section == PICKS) {
                                char *target = !strcmp(current, "game_picks") ? picks_meta.game_id :
                                               !strcmp(current, "items") ? picks_meta.watch_id : NULL;
                                if (target && !*target)
                                    SDL_strlcpy(target, field(0, "id"), 65);
                            }
                            int before = count;
                            item(section, context, current);
                            if (section == PICKS && count > before) {
                                const char *id = field(0, "id");
                                if (pick_id_valid(id)) {
                                    const char *saved = catalog_store(id);
                                    for (int row = before; row < count; ++row) {
                                        rows[row].pick_id = saved;
                                        rows[row].pick_game = !strcmp(current, "game_picks");
                                    }
                                }
                            }
                        }
                    }
                    record = 0;
                    batch_record = false;
                }
                if (depth == array)
                    array = 0;
                if (depth == 2)
                    active = false;
                if (--depth < 0)
                    return false;
            } else if (section == PICKS && active && depth == 2 &&
                       !strcmp(property, "tater_link") && (c == 't' || c == 'f')) {
                picks_meta.link_known = true;
                picks_meta.linked = c == 't';
            }
        }
    }
    return seen && !depth && !quoted;
}

bool read_rows(Response *r, Action section, const char *context)
{
    return read_items(r, section, context, NULL, NULL);
}

bool read_public_tv_playlist(Response *r, PublicTvPlaylist *playlist)
{
    playlist->count = 0;
    return read_items(r, VIDEOS, "", NULL, playlist);
}

bool read_stream_files(Response *r)
{
    if (!small(r))
        return false;
    int list = key(0, "streams");
    if (list < 0 || tokens[list].type != JSMN_ARRAY)
        return false;
    for (int i = list + 1; i < ntokens && tokens[i].start < tokens[list].end; i = after(i)) {
        const char *url = api(field(i, "url"));
        if (strncmp(url, "/api/files/stream?", sizeof("/api/files/stream?") - 1))
            continue;
        const char *title = field(i, "title");
        add(MOVIE, *title ? title : "Play video", url, "", "");
    }
    return true;
}

bool read_game_counts(Response *r, unsigned totals[XBOX_EMULATOR_COUNT])
{
    unsigned parsed[XBOX_EMULATOR_COUNT] = {0};
    if (!read_items(r, SYSTEM_LIST, "", parsed, NULL))
        return false;
    memcpy(totals, parsed, sizeof(parsed));
    return true;
}

bool save_game_file(Response *r, const char *version, unsigned expected, const char *file)
{
    if (strcmp(r->version, version) || (r->known && expected != r->total))
        return false;
    FILE *fp = fopen(file, "wb");
    if (!fp)
        return false;
    unsigned size = 0;
    static unsigned char buf[32768];
    int n;
    while ((n = receive(r, buf, sizeof(buf))) > 0) {
        if ((unsigned)n > expected - size || fwrite(buf, 1, n, fp) != (size_t)n)
            break;
        size += (unsigned)n;
    }
    bool ok = fclose(fp) == 0 && n == 0 && size == expected;
    if (!ok)
        remove(file);
    return ok;
}

bool save_rom(Response *r, const Download *game, const char *file)
{
    return save_game_file(r, game->version, game->size, file);
}
