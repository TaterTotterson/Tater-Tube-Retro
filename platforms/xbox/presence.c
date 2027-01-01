#include "presence.h"
#include "replace.h"
#include "storage.h"
#include "launch.h"
#include "offline.h"

#include <SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef HOST
#define DRIVE_E "E/"
#define DEVKIT "E/DEVKIT"
#define DXT_DIR DEVKIT "/dxt"
#define DXT_FILE DXT_DIR "/tater-presence.dxt"
#define DXT_PENDING DXT_DIR "/tater-presence.tmp"
#include <sys/stat.h>
static const unsigned char presence_payload[] = "MZ\0tater-presence-v1 ";
#else
#define DRIVE_E "E:\\"
#define DEVKIT "E:\\DEVKIT"
#define DXT_DIR DEVKIT "\\dxt"
#define DXT_FILE DXT_DIR "\\tater-presence.dxt"
#define DXT_PENDING DXT_DIR "\\tater-presence.tmp"
#include "presence_payload.h"
#include <windows.h>
#endif

#define PRESENCE_URL "/api/v1/player/games/xbox-presence"
#define PLAYBACK_URL "/api/v1/player/games/playback"
#define GAME_MARKER APP_FILE("offline-game-session.bin")
#define GAME_EVENTS APP_FILE("offline-game-events")

typedef struct {
    char magic[8], address[48], game_id[65], title[384], system[32];
    unsigned long long started;
    unsigned session;
    unsigned pairing_hash;
} OfflineGameSession;

static unsigned token_hash(const char *token)
{
    unsigned hash = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)token; *p; ++p) {
        hash ^= *p; hash *= 16777619u;
    }
    return hash;
}

typedef enum { MISSING, FOREIGN, OWNED, CURRENT } PresenceFile;
static bool restart_needed;

static PresenceFile installed_file(void)
{
    if (!mount_game_drive('E'))
        return MISSING;
    FILE *f = fopen(DXT_FILE, "rb");
    if (!f)
        return MISSING;

    long size = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
    unsigned char *data = size > 2 && size <= 128 * 1024 ? malloc((size_t)size) : NULL;
    PresenceFile result = FOREIGN;
    if (data && !fseek(f, 0, SEEK_SET) && fread(data, 1, (size_t)size, f) == (size_t)size) {
        static const char marker[] = "tater-presence-v1 ";
        if ((size_t)size == sizeof(presence_payload) && !memcmp(data, presence_payload, sizeof(presence_payload))) {
            result = CURRENT;
        } else if (!memcmp(data, "MZ", 2)) {
            for (long i = 2; i + (long)sizeof(marker) - 1 <= size; ++i)
                if (!memcmp(data + i, marker, sizeof(marker) - 1)) {
                    result = OWNED;
                    break;
                }
        }
    }
    free(data);
    fclose(f);
    return result;
}

bool xbox_presence_available(void)
{
    return mount_game_drive('E') && exists(DRIVE_E "xbdm.dll");
}

bool xbox_presence_installed(void)
{
    return installed_file() >= OWNED;
}

const char *xbox_presence_status(void)
{
    if (restart_needed)
        return "Restart required";
    switch (installed_file()) {
    case CURRENT:
        return xbox_presence_available() ? "Installed" : "XBDM needed";
    case OWNED:
        return "Update available";
    case FOREIGN:
        return "File conflict";
    default:
        return xbox_presence_available() ? "Off" : "XBDM needed";
    }
}

static bool install(void)
{
#ifdef HOST
    mkdir(DEVKIT, 0700);
    mkdir(DXT_DIR, 0700);
#else
    CreateDirectoryA(DEVKIT, NULL);
    CreateDirectoryA(DXT_DIR, NULL);
#endif
    FILE *f = fopen(DXT_PENDING, "wb");
    if (!f)
        return false;
    bool written = fwrite(presence_payload, 1, sizeof(presence_payload), f) == sizeof(presence_payload);
    if (fclose(f) || !written || !replace_file(DXT_PENDING, DXT_FILE)) {
        remove(DXT_PENDING);
        return false;
    }
    restart_needed = true;
    return true;
}

const char *xbox_presence_set(bool enable)
{
    PresenceFile installed = installed_file();
    if (enable) {
        if (!xbox_presence_available())
            return "Install and enable Xbox Debug Monitor on this console first.";
        if (installed == FOREIGN)
            return "Another file is using the Tater plugin name.";
        if (installed != CURRENT && !install())
            return "Could not install the reporting plugin on E:.";
    } else if (installed >= OWNED) {
        if (remove(DXT_FILE))
            return "Could not remove the reporting plugin from E:.";
        restart_needed = true;
        xbox_presence_stop();
    }
    return NULL;
}

void xbox_presence_refresh(void)
{
    if (xbox_presence_available() && installed_file() == OWNED)
        (void)install();
}

static Uint32 report_deadline;

static bool within_report_deadline(size_t received, size_t total)
{
    (void)received;
    (void)total;
    return !SDL_TICKS_PASSED(SDL_GetTicks(), report_deadline);
}

static bool send_report(const char *body)
{
    if (!*prefs.token)
        return false;
    static Response response;
    report_deadline = SDL_GetTicks() + 750;
    bool sent = post_wait(&response, prefs.address, prefs.token, PRESENCE_URL, body, 750, within_report_deadline);
    disconnect(&response);
    return sent;
}

static bool send_game_event(const char *body)
{
    static Response response;
    report_deadline = SDL_GetTicks() + 750;
    bool sent = post_wait(&response, prefs.address, prefs.token, PLAYBACK_URL,
                          body, 750, within_report_deadline);
    sent = sent || response.status == 204;
    disconnect(&response);
    return sent;
}

static void save_game_session(const char *id, const char *title, const char *system)
{
    if (!id || !token_valid(id) || !title || !system || !*prefs.token) return;
    OfflineGameSession marker = {0};
    memcpy(marker.magic, "TTGAME1", 8);
    SDL_strlcpy(marker.address, prefs.address, sizeof(marker.address));
    SDL_strlcpy(marker.game_id, id, sizeof(marker.game_id));
    SDL_strlcpy(marker.title, title, sizeof(marker.title));
    SDL_strlcpy(marker.system, system, sizeof(marker.system));
    marker.started = (unsigned long long)time(NULL);
    marker.session = SDL_GetTicks() ^ token_hash(prefs.token);
    marker.pairing_hash = token_hash(prefs.token);
    if (!marker.started) return;
    FILE *file = fopen(GAME_MARKER ".part", "wb");
    if (!file) return;
    bool saved = fwrite(&marker, 1, sizeof(marker), file) == sizeof(marker);
    if (fclose(file)) saved = false;
    if (saved) {
        remove(GAME_MARKER);
        if (rename(GAME_MARKER ".part", GAME_MARKER) == 0) return;
    }
    remove(GAME_MARKER ".part");
}

void xbox_presence_cancel_launch(void) { remove(GAME_MARKER); }

void xbox_presence_finish_offline(void)
{
    FILE *file = fopen(GAME_MARKER, "rb");
    if (file) {
        OfflineGameSession marker = {0};
        bool valid = fread(&marker, 1, sizeof(marker), file) == sizeof(marker) &&
                     fgetc(file) == EOF && !memcmp(marker.magic, "TTGAME1", 8);
        fclose(file);
        unsigned long long now = (unsigned long long)time(NULL);
        if (valid && now >= marker.started && now - marker.started <= 12 * 3600 &&
            memchr(marker.address, 0, sizeof(marker.address)) &&
            memchr(marker.game_id, 0, sizeof(marker.game_id)) &&
            memchr(marker.title, 0, sizeof(marker.title)) &&
            memchr(marker.system, 0, sizeof(marker.system)) &&
            !strcmp(marker.address, prefs.address) && marker.pairing_hash == token_hash(prefs.token) &&
            token_valid(marker.game_id)) {
            char title[768], body[1500];
            if (json_escape(title, sizeof(title), marker.title)) {
                int size = snprintf(body, sizeof(body),
                    "{\"session_id\":\"xbox-%u-%llu\",\"started_at_ms\":%llu,"
                    "\"state\":\"stopped\",\"game_id\":\"%s\",\"title\":\"%s\","
                    "\"system\":\"%s\",\"elapsed_seconds\":%llu}",
                    marker.session, marker.started, marker.started * 1000,
                    marker.game_id, title, marker.system, now - marker.started);
                char path[160];
                if (size > 0 && (size_t)size < sizeof(body) &&
                    offline_event_path(GAME_EVENTS, prefs.address, prefs.token, path, sizeof(path)) &&
                    offline_event_append(path, body))
                    remove(GAME_MARKER);
            }
        } else remove(GAME_MARKER);
    }
}

void xbox_presence_sync_offline(void)
{
    char path[160];
    if (offline_event_path(GAME_EVENTS, prefs.address, prefs.token, path, sizeof(path)))
        (void)offline_event_flush(path, send_game_event, 8);
}

void xbox_presence_launch(const char *id, const char *title, const char *system,
                          const char *xbe, const char *rom)
{
    if (!*prefs.token) return;

    char escaped_title[384], escaped_xbe[768], escaped_rom[800], body[2200];
    if (!json_escape(escaped_title, sizeof(escaped_title), title) ||
        !json_escape(escaped_xbe, sizeof(escaped_xbe), xbe) ||
        !json_escape(escaped_rom, sizeof(escaped_rom), rom))
        return;
    int length = snprintf(body, sizeof(body),
                          "{\"state\":\"launch\",\"game_id\":\"%s\",\"title\":\"%s\",\"system\":\"%s\","
                          "\"xbe\":\"%s\",\"rom\":\"%s\"}",
                          id && token_valid(id) ? id : "", escaped_title, system, escaped_xbe, escaped_rom);
    if (length > 0 && (size_t)length < sizeof(body)) {
        bool sent = xbox_presence_installed() && xbox_presence_available() && send_report(body);
        if (!sent) save_game_session(id, title, system);
    }
}

void xbox_presence_stop(void)
{
    send_report("{\"state\":\"stop\"}");
}
