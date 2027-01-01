#include "ui.h"
#include "voice.h"
#include "display.h"
#include "emulators.h"
#include "bundles.h"
#include "browser.h"
#include "ftp.h"
#include "ota.h"
#include "presence.h"
#include "xbox_install.h"
#include "offline.h"
#include "video_playback.h"
#include "launch.h"
#include "menu_repeat.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef HOST
#include <hal/debug.h>
#include <hal/video.h>
#include <hal/xbox.h>
#include <windows.h>
#endif

#define COPY(dst, src) SDL_strlcpy(dst, src, sizeof(dst))
static Page stack[24];
Page *page = stack;
static int depth;
static unsigned system_counts[XBOX_EMULATOR_COUNT];
static bool system_counts_loaded;
static Uint32 game_counts_at;
static int xbox_count = -1;
static SDL_GameController *pad;
static bool reset_pending;
static Response response;
static bool picks_available;
static bool picks_activate_after_voice;
static Uint32 picks_checked_at;
static SDL_atomic_t picks_probe_state;
static bool picks_probe_linked;
static char picks_probe_address[sizeof(prefs.address)];
static char picks_probe_token[sizeof(prefs.token)];
static Response picks_probe_response;
static bool direct_test_launch;
enum { PICK_CACHE_LIMIT = 18 };
static struct PickImage {
    char id[65];
    unsigned char *png;
    size_t size;
    bool pending;
} pick_images[PICK_CACHE_LIMIT];
static unsigned pick_image_count;
static PickArt pick_art_response;
static int displayed_watch = -2, displayed_play = -2;
static Uint32 pick_art_deadline;
static bool narrating;
char host[24], pin[7], edit[65], message[240];
Action field;
int keypos, scroll;
const char *keys, *question, *confirm_label;
static const char *working;
static const char *pending;
static Uint32 last_progress, preview_at;
static bool dirty, previewed;
static unsigned active_display = DISPLAY_SD;
static char ftp_address[16];
static uint32_t ftp_netmask;
static const char *ftp_status = "Waiting for network";
static XboxUpdate available_update;
static bool checked_update;
static SDL_atomic_t update_probe_state;
static XboxUpdate update_probe_result;
static bool update_probe_ok;
static Uint32 update_probe_deadline, update_probe_next;
char file_clipboard[FTP_PATH_SIZE];
static unsigned file_roots;
static OfflineList offline_items;
static bool clear_offline_confirm;
#define OFFLINE_INDEX APP_FILE("offline-selections.bin")
#define OFFLINE_MEDIA APP_FILE("offline")
static bool choosing_offline(void);
static void sync_offline(void);

static const struct {
    Action action;
    unsigned hidden_mask;
    const char *title, *asset, *description;
} sections[] = {
    {PICKS, HIDE_PICKS, "Tater's Picks", "picks", "Today's movie and game recommendations."},
    {TUBE, HIDE_TUBE, "The Tube", "tube", "Browse movies and shows or tune in to Tube TV."},
    {AIR, HIDE_AIR, "Over The Air", "air", "Watch local stations from your HDHomeRun."},
    {PUBLIC, HIDE_PUBLIC, "Public Access", "public", "Play your YouTube playlists from the server."},
    {MUSIC, HIDE_MUSIC, "Tape Deck", "tape", "Browse your music and play an album."},
    {GAMES, HIDE_GAMES, "Game Center", "games", "Choose a system and play your games."},
    {PC_LINK, HIDE_PC_LINK, "PC Link", "pc", "Pair a Sunshine PC and stream games."},
};
#define LEN(a) ((int)(sizeof(a) / sizeof((a)[0])))

static void log_stage(const char *stage)
{
    write_app_checkpoint("startup.log", stage);
}

static void notice(const char *s)
{
    if (s)
        COPY(message, s);
    dirty = true;
}

static void ask_confirmation(const char *prompt, const char *label)
{
    question = prompt;
    confirm_label = label;
}

static void changed(void)
{
    set_cover(NULL, 0);
    previewed = false;
    preview_at = SDL_GetTicks() + 450;
    dirty = true;
}

static void save(void)
{
    if (!save_settings())
        notice("Cannot save. Install on a writable drive with space.");
}

static bool update_ftp(void)
{
    const char *previous = ftp_status;
    char address[16];
    uint32_t netmask;
    if (prefs.ftp_disabled) {
        ftp_stop();
        ftp_status = "Off";
    } else if (!local_network_address(address, &netmask) || !netmask) {
        ftp_stop();
        ftp_status = "Waiting for network";
    } else if (!ftp_running() || strcmp(ftp_address, address) || ftp_netmask != netmask) {
        ftp_stop();
        uint16_t port = FTP_PORT;
        if (ftp_start(address, netmask, &port)) {
            COPY(ftp_address, address);
            ftp_netmask = netmask;
            ftp_status = "On";
            return true;
        }
        ftp_status = "Unavailable";
    }
    return strcmp(previous, ftp_status) != 0;
}

static void start_progress(const char *title)
{
    working = title;
    pending = "Working...";
    last_progress = SDL_GetTicks();
    busy(working, pending, 0, 0);
}

static void start_catalog_progress(const char *title)
{
    working = title;
    pending = "Waiting for Tater Tube Server...";
    // Show progress only if the response takes long enough to see it.
    last_progress = SDL_GetTicks();
}

bool dashboard_reset_requested(void)
{
    if (reset_pending)
        return true;
    SDL_PumpEvents();
    const Sint16 trigger_pressed = 30000;
    if (pad && SDL_GameControllerGetAttached(pad) &&
        SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) >= trigger_pressed &&
        SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) >= trigger_pressed &&
        SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_BACK)) {
        // nxdk maps the original Xbox Black button to SDL's right shoulder.
        reset_pending = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) ||
                        SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START);
    }
    return reset_pending;
}

static bool show_progress(uint64_t received, uint64_t total)
{
    if (SDL_GetTicks() - last_progress < 90)
        return true;
    if (dashboard_reset_requested())
        return false;
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_CONTROLLERBUTTONDOWN &&
            (event.cbutton.button == SDL_CONTROLLER_BUTTON_B ||
             event.cbutton.button == SDL_CONTROLLER_BUTTON_BACK))
            return false;
    }
    busy(working, pending, received, total);
    last_progress = SDL_GetTicks();
    return true;
}

static bool progress(size_t received, size_t total)
{
    return show_progress(received, total);
}

static void finish(bool ok, const char *fallback)
{
    disconnect(&response);
    if (!ok && strcmp(response.error, "Canceled."))
        notice(*response.error ? response.error : fallback);
    dirty = true;
}

static bool fetch(Action section, const char *path, const char *context)
{
    start_catalog_progress(section == SNES_LIST || section == SYSTEM_LIST ? "Cartridge Link"
                                                                          : "Opening library");
    bool ok = request(&response, prefs.address, prefs.token, path, NULL, progress) &&
              read_rows(&response, section, context);
    finish(ok, "The server sent an incomplete library.");
    return ok;
}

static bool fetch_games(Action section, const char *system)
{
    char path[128];
    snprintf(path, sizeof(path), GAME_URL "?xbox_browse=1&system=%s", system);
    return fetch(section, path, system);
}

static bool fetch_media(Action section, const char *path)
{
    char browse_url[URL_SIZE];
    if (!strncmp(path, "/api/tater/usenet/items?", sizeof("/api/tater/usenet/items?") - 1) ||
        !strcmp(path, "/api/tater/playstate/continue")) {
        int length = snprintf(browse_url, sizeof(browse_url), "%s%cxbox_browse=1", path,
                              strchr(path, '?') ? '&' : '?');
        if (length > 0 && length < (int)sizeof(browse_url))
            path = browse_url;
    }
    return fetch(section, path, "");
}

static void picks_path(char path[512])
{
    SDL_strlcpy(path, "/api/tater/recommendations?profile_id=household&retro=1&xbox_systems=xbox", 512);
    for (int i = 0; i < XBOX_EMULATOR_COUNT; ++i) {
        if (emulator_installed(&xbox_emulators[i])) {
            SDL_strlcat(path, ",", 512);
            SDL_strlcat(path, xbox_emulators[i].id, 512);
        }
    }
}

static Uint32 picks_request_started;
static void load_page(void);

static bool picks_progress(size_t received, size_t total)
{
    (void)received;
    (void)total;
    // Home can load before the controller/event loop is ready. Keep its
    // background availability check away from the progress overlay.
    return SDL_GetTicks() - picks_request_started < 4000;
}

static int SDLCALL check_picks_worker(void *unused)
{
    (void)unused;
    write_app_checkpoint("picks-worker.log", "Worker started");
    picks_request_started = SDL_GetTicks();
    picks_probe_linked = server_tater_linked(&picks_probe_response, picks_probe_address,
                                             picks_probe_token, picks_progress);
    write_app_checkpoint("picks-worker.log", picks_probe_linked ? "Tater linked" : "Tater unavailable");
    SDL_AtomicSet(&picks_probe_state, 2);
    return 0;
}

static void start_picks_check(Uint32 now)
{
    if (!*prefs.token || SDL_AtomicGet(&picks_probe_state) ||
        (picks_checked_at && now - picks_checked_at < 60000))
        return;
    COPY(picks_probe_address, prefs.address);
    COPY(picks_probe_token, prefs.token);
    write_app_checkpoint("picks-main.log", "Starting worker");
    SDL_AtomicSet(&picks_probe_state, 1);
    SDL_Thread *thread = SDL_CreateThread(check_picks_worker, "Tater Link", NULL);
    if (!thread) {
        SDL_AtomicSet(&picks_probe_state, 0);
        return;
    }
    SDL_DetachThread(thread);
    write_app_checkpoint("picks-main.log", "Worker launched");
    picks_checked_at = now ? now : 1;
}

static void finish_picks_check(void)
{
    if (SDL_AtomicGet(&picks_probe_state) != 2)
        return;
    bool same = !strcmp(picks_probe_address, prefs.address) &&
                !strcmp(picks_probe_token, prefs.token);
    bool changed = false;
    if (same) {
        changed = picks_available != picks_probe_linked;
        picks_available = picks_probe_linked;
    } else
        picks_checked_at = 0;
    SDL_AtomicSet(&picks_probe_state, 0);
    write_app_checkpoint("picks-main.log", "Result applied");
    if (changed && page->action == HOME)
        load_page();
}

static bool update_probe_progress(size_t received, size_t total)
{
    (void)received;
    (void)total;
    return !SDL_TICKS_PASSED(SDL_GetTicks(), update_probe_deadline);
}

static int SDLCALL check_update_worker(void *unused)
{
    (void)unused;
    update_probe_ok = !xbox_check_update(&update_probe_result, update_probe_progress);
    SDL_AtomicSet(&update_probe_state, 2);
    return 0;
}

static void finish_update_check(Uint32 now)
{
    if (SDL_AtomicGet(&update_probe_state) != 2)
        return;
    if (update_probe_ok) {
        available_update = update_probe_result;
        checked_update = true;
        ui_set_update_available(xbox_update_newer(available_update.version, XBOX_APP_VERSION));
        dirty = true;
    }
    write_app_checkpoint("update-probe.log", update_probe_ok ?
                         (xbox_update_newer(available_update.version, XBOX_APP_VERSION) ?
                          "New release available" : "Up to date") : "Check unavailable");
    update_probe_next = now + (update_probe_ok ? 6u * 60u * 60u * 1000u : 15u * 60u * 1000u);
    SDL_AtomicSet(&update_probe_state, 0);
}

static void start_update_check(Uint32 now)
{
    if (SDL_AtomicGet(&update_probe_state) || !SDL_TICKS_PASSED(now, update_probe_next))
        return;
    update_probe_deadline = now + 15000;
    SDL_AtomicSet(&update_probe_state, 1);
    SDL_Thread *thread = SDL_CreateThread(check_update_worker, "GitHub update", NULL);
    if (!thread) {
        SDL_AtomicSet(&update_probe_state, 0);
        update_probe_next = now + 15u * 60u * 1000u;
        return;
    }
    SDL_DetachThread(thread);
}

static bool fetch_picks(void)
{
    char path[512];
    picks_path(path);
    if (!fetch(PICKS, path, ""))
        return false;
    if (!picks_meta.link_known)
        picks_meta.linked = server_tater_linked(&response, prefs.address, prefs.token,
                                                progress);
    if (!picks_meta.linked) {
        reset_rows();
        notice("Tater Link is not connected on the server.");
        return false;
    }

    // Older servers return ranked IDs without game metadata.
    int ranked = count;
    bool need_catalog = false;
    for (int i = 0; i < ranked; ++i)
        need_catalog |= rows[i].action == GAME_PICK;
    bool matched = need_catalog && emulator_installed(emulator_for("snes")) && fetch_games(SNES_LIST, "snes");
    int out = 0;
    for (int i = 0; i < ranked; ++i) {
        if (rows[i].action != GAME_PICK) {
            rows[out++] = rows[i];
        } else if (matched) {
            for (int j = ranked; j < count; ++j) {
                if (!strcmp(rows[i].link, rows[j].link)) {
                    Row game = rows[j];
                    game.detail = rows[i].detail;
                    game.pick_id = rows[i].pick_id;
                    game.pick_game = true;
                    rows[out++] = game;
                    break;
                }
            }
        }
    }
    count = out;
    return count > 0;
}

static void clear_pick_images(void)
{
    for (unsigned i = 0; i < pick_image_count; ++i)
        free(pick_images[i].png);
    pick_image_count = 0;
    displayed_watch = displayed_play = -2;
    set_pick_art(false, NULL, 0);
    set_pick_art(true, NULL, 0);
}

static struct PickImage *pick_image(int row, bool create)
{
    if (row < 0 || row >= count || !rows[row].pick_id)
        return NULL;
    for (unsigned i = 0; i < pick_image_count; ++i)
        if (!strcmp(pick_images[i].id, rows[row].pick_id))
            return &pick_images[i];
    if (!create || pick_image_count == PICK_CACHE_LIMIT)
        return NULL;
    struct PickImage *entry = &pick_images[pick_image_count++];
    *entry = (struct PickImage){0};
    COPY(entry->id, rows[row].pick_id);
    return entry;
}

static void show_pick_images(void)
{
    int watch = page->pick_watch, play = page->pick_play;
    if (watch != displayed_watch) {
        struct PickImage *image = pick_image(watch, false);
        set_pick_art(false, image ? image->png : NULL, image ? image->size : 0);
        displayed_watch = watch;
    }
    if (play != displayed_play) {
        struct PickImage *image = pick_image(play, false);
        set_pick_art(true, image ? image->png : NULL, image ? image->size : 0);
        displayed_play = play;
    }
    dirty = true;
}

static bool append_pick_ids(char *body, size_t capacity, size_t *used, bool games,
                            int selected, unsigned limit)
{
    unsigned added = 0;
    for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i < count && added < limit; ++i) {
            if ((pass == 0) != (i == selected) || !rows[i].pick_id ||
                rows[i].pick_game != games)
                continue;
            int n = snprintf(body + *used, capacity - *used, "%s\"%s\"",
                             added ? "," : "", rows[i].pick_id);
            if (n < 0 || (size_t)n >= capacity - *used)
                return false;
            *used += (size_t)n;
            ++added;
        }
    return true;
}

static bool pick_art_progress(size_t received, size_t total)
{
    (void)received;
    (void)total;
    return !dashboard_reset_requested() &&
           !SDL_TICKS_PASSED(SDL_GetTicks(), pick_art_deadline) &&
           !SDL_HasEvent(SDL_CONTROLLERBUTTONDOWN);
}

static void cache_pick_image(int row, const unsigned char *png, size_t size, bool pending)
{
    struct PickImage *entry = pick_image(row, true);
    if (!entry)
        return;
    if (size && !entry->png) {
        entry->png = malloc(size);
        if (entry->png) {
            memcpy(entry->png, png, size);
            entry->size = size;
        }
    }
    entry->pending = !entry->png && pending;
}

static bool fetch_pick_images(int watch, int play)
{
    if (!picks_meta.batch_id[0] || page->action != PICKS)
        return false;
    char body[1800];
    int n = snprintf(body, sizeof(body),
                     "{\"profile_id\":\"household\",\"batch_id\":\"%s\",\"watch_ids\":[",
                     picks_meta.batch_id);
    if (n < 0 || (size_t)n >= sizeof(body))
        return false;
    size_t used = (size_t)n;
    if (!append_pick_ids(body, sizeof(body), &used, false, watch, 12))
        return false;
    n = snprintf(body + used, sizeof(body) - used, "],\"game_ids\":[");
    if (n < 0 || (size_t)n >= sizeof(body) - used)
        return false;
    used += (size_t)n;
    if (!append_pick_ids(body, sizeof(body), &used, true, play, 3))
        return false;
    n = snprintf(body + used, sizeof(body) - used, "],\"warm\":false}");
    if (n < 0 || (size_t)n >= sizeof(body) - used)
        return false;
    pick_art_deadline = SDL_GetTicks() + 650;
    bool ok = post_wait(&response, prefs.address, prefs.token,
                        "/api/tater/retro/pick-art", body, 650, pick_art_progress) &&
              read_pick_art(&response, &pick_art_response);
    disconnect(&response);
    if (!ok) {
        cache_pick_image(watch, NULL, 0, true);
        cache_pick_image(play, NULL, 0, true);
        return false;
    }
    cache_pick_image(watch, pick_art_response.watch, pick_art_response.watch_size,
                     pick_art_response.enabled && pick_art_response.pending);
    cache_pick_image(play, pick_art_response.play, pick_art_response.play_size,
                     pick_art_response.enabled && pick_art_response.pending);
    return pick_art_response.watch_size || pick_art_response.play_size;
}

static void preload_pick_images(void)
{
    int watch[12], play[12];
    unsigned watches = 0, games = 0;
    for (int i = 0; i < count; ++i) {
        if (!rows[i].pick_id)
            continue;
        if (rows[i].pick_game) {
            if (games < SDL_arraysize(play))
                play[games++] = i;
        } else if (watches < SDL_arraysize(watch))
            watch[watches++] = i;
    }
    unsigned pairs = watches > games ? watches : games;
    Uint32 started = SDL_GetTicks();
    for (unsigned i = 0; i < pairs && SDL_GetTicks() - started < 1800 &&
                         !SDL_HasEvent(SDL_CONTROLLERBUTTONDOWN); ++i)
        fetch_pick_images(i < watches ? watch[i] : -1, i < games ? play[i] : -1);
    displayed_watch = displayed_play = -2;
    show_pick_images();
}

static bool fetch_stream_files(void)
{
    char title[sizeof(page->title) * 2], url[URL_SIZE * 2], body[sizeof(title) + sizeof(url) + 80];
    if (!json_escape(title, sizeof(title), page->title) || !json_escape(url, sizeof(url), page->url)) {
        notice("This Stream result is too long for the Xbox.");
        return false;
    }
    snprintf(body, sizeof(body), "{\"title\":\"%s\",\"nzb_url\":\"%s\",\"timeout\":300}", title, url);
    start_progress("Preparing Stream");
    pending = "Waiting for Tater Tube Server...";
    bool ok = post_wait(&response, prefs.address, prefs.token, "/api/tater/usenet/play", body,
                        305000, progress) && read_stream_files(&response);
    finish(ok, "The server did not return a playable video.");
    return ok;
}

static void activity(const Row *favorite)
{
    char event[350] = "[]";
    if (favorite)
        snprintf(event, sizeof(event),
                 "[{\"id\":\"xbox-%.8s-%lu-%u\",\"game\":\"%s\",\"favorite\":%s}]", prefs.token,
                 (unsigned long)time(NULL), SDL_GetTicks(), favorite->link,
                 favorite->favorite ? "false" : "true");
    bool ok = request(&response, prefs.address, prefs.token, "/api/v1/player/games/activity", event,
                      progress) &&
              read_activity(&response);
    if (favorite)
        finish(ok, "Could not save your favorite.");
    else
        disconnect(&response);
}

static void report_game_launch(const char *id)
{
    if (!*prefs.token || !token_valid(id))
        return;
    char event[190];
    snprintf(event, sizeof(event),
             "[{\"id\":\"xbox-%.8s-%lu-%u\",\"game\":\"%s\"}]",
             prefs.token, (unsigned long)time(NULL), SDL_GetTicks(), id);
    (void)request(&response, prefs.address, prefs.token,
                  "/api/v1/player/games/activity", event, NULL);
    disconnect(&response);
}

static void row(Action action, const char *title, const char *info)
{
    add(action, title, "", info, "");
}

static bool file_entry(void *context, const char *name, FtpFile info)
{
    const char *directory = context;
    char remote[FTP_PATH_SIZE], local[FTP_PATH_SIZE], detail[32];
    if (!ftp_path(directory, name, file_roots, remote, local)) {
        ++omitted;
        return true;
    }
    if (info.directory) {
        const char *kind = strcmp(directory, "/") ? "Folder" : !strcmp(name, "Retro") ? "App folder" : "Drive";
        COPY(detail, kind);
    }
    else if (browser_is_xbe(name))
        COPY(detail, "Xbox executable");
    else if (info.size < 1024)
        snprintf(detail, sizeof(detail), "%u B", (unsigned)info.size);
    else if (info.size < 1024 * 1024)
        snprintf(detail, sizeof(detail), "%u KB", (unsigned)(info.size / 1024));
    else
        snprintf(detail, sizeof(detail), "%u MB", (unsigned)(info.size / (1024 * 1024)));
    Row *item = add(info.directory ? FILE_FOLDER : FILE_ITEM, name, remote, detail, "");
    return item != NULL;
}

static int file_order(const void *a, const void *b)
{
    const Row *left = a, *right = b;
    if (left->action != right->action)
        return left->action == FILE_FOLDER ? -1 : 1;
    return SDL_strcasecmp(left->title, right->title);
}

static int compare_rows(const void *a, const void *b)
{
    const Row *ra = a, *rb = b;
    if (ra->favorite != rb->favorite)
        return rb->favorite - ra->favorite;
    return SDL_strcasecmp(ra->title, rb->title);
}

static void reset_game_counts(void)
{
    memset(system_counts, 0, sizeof(system_counts));
    system_counts_loaded = false;
    xbox_count = -1;
}

static void load_xbox_games(bool report_errors)
{
    bool ok = true;
    if (*prefs.token) {
        start_catalog_progress("Xbox Games");
        ok = request(&response, prefs.address, prefs.token, GAME_URL "?xbox_browse=1&system=xbox",
                     NULL, progress) && read_rows(&response, XBOX_LIST, "");
        if (!ok)
            reset_rows();
        disconnect(&response);
    }
    scan_xbox_cache();
    scan_installed();
    if (report_errors && !count)
        finish(ok, "Could not load Xbox games from Tater Tube Server.");
    xbox_count = count;
}

static void mark_installed_roms(void)
{
    if (!offline_load(OFFLINE_INDEX, &offline_items)) return;
    for (int i = 0; i < count; ++i) {
        Row *game = &rows[i];
        if (game->action != ROM || !game->link ||
            game->number >= XBOX_EMULATOR_COUNT) continue;
        for (unsigned j = 0; j < offline_items.count; ++j) {
            const OfflineItem *item = &offline_items.items[j];
            if (item->type != 'R' || !item->complete || !item->metadata[0] ||
                strcmp(item->id, game->link) ||
                strcmp(item->system, xbox_emulators[game->number].id)) continue;
            char path[PATH_SIZE + 4];
            snprintf(path, sizeof(path), APP_FILE("%s"), item->metadata);
            slash(path);
            if (exists(path)) game->detail = "Play - Installed";
            break;
        }
    }
}

static void load_systems(void)
{
    if (system_counts_loaded && SDL_GetTicks() - game_counts_at >= 60000)
        reset_game_counts();
    if (*prefs.token && !system_counts_loaded) {
        start_catalog_progress("Cartridge Link");
        system_counts_loaded =
            request(&response, prefs.address, prefs.token, GAME_URL "?xbox_browse=1", NULL,
                    progress) && read_game_counts(&response, system_counts);
        if (system_counts_loaded)
            game_counts_at = SDL_GetTicks();
        finish(system_counts_loaded, "The server sent an incomplete game library.");
    }
    if (xbox_count < 0) {
        if (*message || !strcmp(response.error, "Canceled.")) {
            scan_xbox_cache();
            scan_installed();
            xbox_count = count;
        } else {
            load_xbox_games(false);
        }
        reset_rows();
    }
    scan_manifest();
    int local_snes = count;
    reset_rows();
    char detail[32];
    if (xbox_count > 0) {
        snprintf(detail, sizeof(detail), "%d %s", xbox_count, xbox_count == 1 ? "game" : "games");
        row(XBOX_LIST, "Xbox Games", detail);
    }
    for (unsigned i = 0; i < XBOX_EMULATOR_COUNT; ++i) {
        const Emulator *emu = &xbox_emulators[i];
        unsigned total = system_counts[i];
        bool snes = !strcmp(emu->id, "snes");
        if ((!total && !(snes && local_snes)) || !emulator_installed(emu))
            continue;
        if (snes && local_snes && total)
            COPY(detail, "Server + HDD");
        else {
            if (!total)
                total = local_snes;
            snprintf(detail, sizeof(detail), "%u %s", total, total == 1 ? "game" : "games");
        }
        add(snes ? SNES_LIST : SYSTEM_LIST, emu->title, emu->id, detail, "");
    }
    if (!count && !*prefs.token)
        row(PAIR, "Pair Tater Tube Server", "Get games");
}

static void load_page(void)
{
    reset_rows();
    changed();
    scroll = 0;
    char s[256];
    bool loaded_list = false;
    if (page->action != PICKS && page->action != OFFLINE_SYNC &&
        page->action != OFFLINE_LIBRARY && page->action != OFFLINE_CLEAR &&
        *prefs.token && restore_cached_rows(page->action, page->url, page->context))
        goto ready;
    switch (page->action) {
    case HOME:
        COPY(s, APP_FILE("pclink/default.xbe"));
        slash(s);
        for (int i = 0; i < LEN(sections); i++)
            if (!(prefs.hidden & sections[i].hidden_mask) &&
                (sections[i].action != PICKS || picks_available) &&
                (sections[i].action != PC_LINK || exists(s)))
                add(sections[i].action, sections[i].title, sections[i].asset,
                    sections[i].description, "");
        if (!count)
            row(SETTINGS, "Settings", "Select features to show.");
        break;
    case SETTINGS:
        row(PAIR, "Tater Tube Server", *prefs.token ? "Paired" : "Pair");
        row(OFFLINE_LIBRARY, "Offline Library", "Browse local videos and games");
        row(OFFLINE_SYNC, "Sync Offline", "Choose items; Y starts sync");
        add(FILE_BROWSER, "File Browser", "/", "", "");
        row(FTP_SETTINGS, "FTP File Transfer", ftp_status);
        row(UPDATE_SETTINGS, "Software Update", XBOX_APP_VERSION);
        row(FEATURES, "Features", "");
        row(THEME, "Highlight Color", colors[prefs.color]);
        row(SOUNDS, "Menu Sounds", sounds[prefs.sound]);
        row(DISPLAY_SETTINGS, "Display", display_modes[active_display].name);
        static const char *const drive_names[] = {"Automatic", "E:", "F:", "G:"};
        row(INSTALL_DRIVE_SETTINGS, "Install Drive", drive_names[prefs.install_drive]);
        row(INFO, "Controls", "");
        row(LIVE_GAME_REPORTING, "Live Game Reporting", xbox_presence_status());
        break;
    case OFFLINE_SYNC:
        (void)offline_load(OFFLINE_INDEX, &offline_items);
        add(MEDIA, "Movies", "/api/tater/usenet/items?category_id=local-discover%3Amovies&xbox_browse=1&full=1", "Choose movies", "");
        add(MEDIA, "Series", "/api/tater/usenet/items?category_id=local-discover%3Aseries&xbox_browse=1&full=1", "Choose episodes", "");
        row(GAMES, "Games", "Choose Xbox games and ROMs");
        break;
    case OFFLINE_LIBRARY:
        (void)offline_load(OFFLINE_INDEX, &offline_items);
        if (!*page->context) {
            bool videos = false, games = false;
            for (unsigned i = 0; i < offline_items.count; ++i) {
                const OfflineItem *item = &offline_items.items[i];
                if (item->type == 'M' && offline_media_ready(OFFLINE_MEDIA, item)) videos = true;
                else if (item->type == 'R' && item->complete && *item->metadata) {
                    char path[320];
                    snprintf(path, sizeof(path), APP_FILE("%s"), item->metadata);
                    slash(path);
                    if (exists(path)) games = true;
                }
            }
            scan_xbox_cache(); scan_installed();
            if (count) games = true;
            reset_rows();
            scan_manifest();
            for (int i = 0; i < count; ++i)
                if (rows[i].action == EXTERNAL && exists(rows[i].link)) games = true;
            reset_rows();
            if (videos) add(OFFLINE_LIBRARY, "The Tube", "tube", "Downloaded movies and episodes", "");
            if (games) add(OFFLINE_LIBRARY, "Game Center", "games", "Games installed on this Xbox", "");
        } else if (!strcmp(page->context, "tube")) {
            bool movies = false, shows = false;
            for (unsigned i = 0; i < offline_items.count; ++i) {
                const OfflineItem *item = &offline_items.items[i];
                if (!offline_media_ready(OFFLINE_MEDIA, item)) continue;
                if (offline_media_kind(item, "episode")) shows = true;
                else movies = true;
            }
            if (movies) add(OFFLINE_LIBRARY, "Movies", "movies", "Downloaded movies", "");
            if (shows) add(OFFLINE_LIBRARY, "TV Shows", "shows", "Downloaded episodes", "");
        } else if (!strcmp(page->context, "games")) {
            scan_xbox_cache(); scan_installed();
            bool native = count != 0;
            reset_rows();
            scan_manifest();
            bool local_snes = false;
            for (int i = 0; i < count; ++i)
                if (rows[i].action == EXTERNAL && exists(rows[i].link)) local_snes = true;
            reset_rows();
            if (native) add(OFFLINE_LIBRARY, "Xbox Games", "system:xbox", "Installed Xbox games", "");
            for (unsigned s = 0; s < XBOX_EMULATOR_COUNT; ++s) {
                bool available = false;
                for (unsigned i = 0; i < offline_items.count; ++i) {
                    const OfflineItem *item = &offline_items.items[i];
                    char path[320];
                    if (item->type != 'R' || !item->complete || !*item->metadata ||
                        strcmp(item->system, xbox_emulators[s].id)) continue;
                    snprintf(path, sizeof(path), APP_FILE("%s"), item->metadata);
                    slash(path);
                    if (exists(path)) { available = true; break; }
                }
                if (available || (local_snes && !strcmp(xbox_emulators[s].id, "snes"))) {
                    char key[48];
                    snprintf(key, sizeof(key), "system:%s", xbox_emulators[s].id);
                    add(OFFLINE_LIBRARY, xbox_emulators[s].title, key, "Installed ROMs", "");
                }
            }
        } else if (!strcmp(page->context, "system:xbox")) {
            scan_xbox_cache(); scan_installed();
            for (int i = 0; i < count; ) {
                if ((rows[i].action != XBOX_INSTALL && rows[i].action != SHORTCUT &&
                     rows[i].action != EXTERNAL) ||
                    ((rows[i].action == SHORTCUT || rows[i].action == EXTERNAL) &&
                     !exists(rows[i].link)))
                    memmove(rows + i, rows + i + 1, (size_t)(--count - i) * sizeof(rows[0]));
                else ++i;
            }
        } else if (!strncmp(page->context, "system:", 7)) {
            for (unsigned i = 0; i < offline_items.count; ++i) {
                const OfflineItem *item = &offline_items.items[i];
                char path[320];
                if (item->type != 'R' || !item->complete || !*item->metadata ||
                    strcmp(item->system, page->context + 7)) continue;
                snprintf(path, sizeof(path), APP_FILE("%s"), item->metadata);
                slash(path);
                if (!exists(path)) continue;
                Row *entry = add(OFFLINE_PLAY, item->title, item->metadata, "Play", "");
                if (entry) entry->number = i;
            }
            if (!strcmp(page->context + 7, "snes")) {
                scan_manifest();
                for (int i = 0; i < count; )
                    if (rows[i].action == EXTERNAL && !exists(rows[i].link))
                        memmove(rows + i, rows + i + 1, (size_t)(--count - i) * sizeof(rows[0]));
                    else ++i;
            }
        } else if (!strcmp(page->context, "movies") || !strcmp(page->context, "shows") ||
                   !strncmp(page->context, "show:", 5) || !strncmp(page->context, "season:", 7)) {
            const bool movie = !strcmp(page->context, "movies");
            const bool show_list = !strcmp(page->context, "shows");
            const bool season_list = !strncmp(page->context, "show:", 5);
            unsigned reference = 0;
            if (!movie && !show_list) {
                const char *number = page->context + (season_list ? 5 : 7);
                reference = (unsigned)strtoul(number, NULL, 10);
                if (reference >= offline_items.count) break;
            }
            char wanted_show[144] = "", wanted_season[144] = "";
            if (!movie && !show_list) {
                offline_media_folder(&offline_items.items[reference], 1, wanted_show, sizeof(wanted_show));
                offline_media_folder(&offline_items.items[reference], 0, wanted_season, sizeof(wanted_season));
            }
            for (unsigned i = 0; i < offline_items.count; ++i) {
                const OfflineItem *item = &offline_items.items[i];
                if (!offline_media_ready(OFFLINE_MEDIA, item) ||
                    (movie && offline_media_kind(item, "episode")) ||
                    (!movie && !offline_media_kind(item, "episode"))) continue;
                char show[144] = "", season[144] = "";
                if (!movie) {
                    offline_media_folder(item, 1, show, sizeof(show));
                    offline_media_folder(item, 0, season, sizeof(season));
                    if (!*show) COPY(show, "Downloaded Episodes");
                    if (!*season) COPY(season, "Episodes");
                    if (!show_list && strcmp(show, *wanted_show ? wanted_show : "Downloaded Episodes")) continue;
                    if (!show_list && !season_list &&
                        strcmp(season, *wanted_season ? wanted_season : "Episodes")) continue;
                }
                if (show_list || season_list) {
                    const char *title = show_list ? show : season;
                    bool listed = false;
                    for (int r = 0; r < count; ++r)
                        if (!strcmp(rows[r].title, title)) { listed = true; break; }
                    if (!listed) {
                        char key[32];
                        snprintf(key, sizeof(key), "%s:%u", show_list ? "show" : "season", i);
                        add(OFFLINE_LIBRARY, title, key, "Downloaded episodes", "");
                    }
                } else {
                    char path[320];
                    if (!offline_media_path(OFFLINE_MEDIA, item, path, sizeof(path))) continue;
                    Row *entry = add(OFFLINE_PLAY, item->title, path, "Offline video", "");
                    if (entry) { entry->number = i; entry->playstate = item->metadata; }
                }
            }
        }
        if (!count) row(INFO, "Nothing available offline", "Sync items or install games in Game Center");
        break;
    case OFFLINE_CLEAR:
        row(OFFLINE_CLEAR, "Clear offline data", "Remove videos and selections; keep games");
        row(SKIP, "Cancel", "Keep offline data");
        break;
    case LIVE_GAME_REPORTING: {
        bool enabled = xbox_presence_installed();
        if (enabled || xbox_presence_available()) {
            Row *toggle = add(LIVE_REPORT_TOGGLE, enabled ? "Disable Live Reporting" : "Install and Enable",
                              "", "Restart required", "");
            if (toggle)
                toggle->number = !enabled;
        } else {
            row(INFO, "Xbox Debug Monitor required", "Enable XBDM on your console");
        }
        break;
    }
    case FILE_BROWSER: {
        if (!strcmp(page->url, "/"))
            file_roots = ftp_available_roots();
        char remote[FTP_PATH_SIZE], local[FTP_PATH_SIZE];
        FtpFile folder;
        if (!ftp_path("/", page->url, file_roots, remote, local) ||
            !ftp_stat(local, &folder) || !folder.directory ||
            !ftp_list(local, file_roots, file_entry, remote)) {
            if (!omitted)
                notice("Could not open this folder.");
        }
        qsort(rows, count, sizeof(Row), file_order);
        break;
    }
    case FILE_ACTIONS:
        if (browser_is_xbe(page->url) && !*page->context)
            add(FILE_LAUNCH, "Launch Xbox executable", page->url, "", "");
        add(FILE_COPY, "Copy", page->url, "", "");
        add(FILE_DELETE, "Delete", page->url, "", "");
        break;
    case FTP_SETTINGS:
        row(FTP_TOGGLE, prefs.ftp_disabled ? "Enable FTP" : "Disable FTP", ftp_status);
        if (ftp_running()) {
            snprintf(s, sizeof(s), "%s:%u", ftp_address, FTP_PORT);
            row(FTP_DETAIL, "Xbox address", s);
            row(FTP_DETAIL, "Username", FTP_USERNAME);
            row(FTP_DETAIL, "Password", FTP_PASSWORD);
        }
        break;
    case UPDATE_SETTINGS:
        if (xbox_update_newer(available_update.version, XBOX_APP_VERSION))
            row(UPDATE_INSTALL, "Install update", available_update.version);
        row(UPDATE_CHECK, "Check GitHub for updates", checked_update && !count ? "Up to date" : "");
        row(UPDATE_TEST, "Install Test Build",
            exists(APP_FILE(XBOX_TEST_BUILD)) && exists(APP_FILE(XBOX_TEST_MANIFEST)) ?
            "Files uploaded" : "Upload via FTP");
        if (exists(APP_FILE(XBOX_UPDATE_BACKUP)))
            row(UPDATE_RESTORE, "Restore Previous Build", "");
        break;
    case PAIR:
        row(ENTER_HOST, "Server IP and port", *host ? host : "Enter address");
        row(ENTER_PIN, "Pairing code", *pin ? pin : "Six digits");
        row(CONNECT, *prefs.token ? "Pair with new code" : "Pair now", "");
        if (*prefs.token)
            row(UNPAIR, "Forget this server", "");
        else
            row(SKIP, "Set up later", "");
        break;
    case FEATURES:
        for (int i = 0; i < LEN(sections); i++) {
            unsigned mask = sections[i].hidden_mask;
            Row *option = add(TOGGLE, sections[i].title, "", prefs.hidden & mask ? "Off" : "On", "");
            if (option)
                option->number = mask;
        }
        break;
    case THEME:
        for (int i = 0; i < LEN(colors); i++)
            row(COLOR, colors[i], (int)prefs.color == i ? "Selected" : "");
        break;
    case DISPLAY_SETTINGS: {
        unsigned available = display_available();
        for (unsigned mode = DISPLAY_SD; mode < DISPLAY_COUNT; ++mode) {
            bool supported = mode == DISPLAY_AUTO || (available & (1u << mode));
            Row *option = add(DISPLAY_SELECT, display_modes[mode].name, "",
                              !supported ? "Unavailable" : mode == prefs.display ? "Selected" : "",
                              "");
            if (option)
                option->number = mode;
        }
        break;
    }
    case SOUNDS:
        for (int i = 0; i < LEN(sounds); i++)
            row(SOUND, sounds[i], (int)prefs.sound == i ? "Selected" : "");
        break;
    case INSTALL_DRIVE_SETTINGS: {
        static const char *const names[] = {"Automatic", "E:", "F:", "G:"};
        for (unsigned i = 0; i < 4; ++i) {
            Row *option = add(INSTALL_DRIVE_SELECT, names[i], "",
                              prefs.install_drive == i ? "Selected" : "", "");
            if (option) option->number = i;
        }
        break;
    }
    case INFO:
        row(INFO, "Move", "D-pad or stick");
        row(INFO, "Page through lists", "Left / right");
        row(INFO, "Fast page through lists", "Hold left / right trigger");
        row(INFO, "Refresh library", "X");
        row(INFO, "Favorite game", "Y");
        row(INFO, "Pause playback", "A");
        row(INFO, "Change channel", "Up / down");
        row(INFO, "Skip 30 seconds", "Left / right");
        break;
    case GAMES:
        COPY(page->title, "Game Center");
        load_systems();
        break;
    case XBOX_LIST:
        load_xbox_games(true);
        qsort(rows, count, sizeof(Row), compare_rows);
        if (!count && !*prefs.token)
            row(PAIR, "Pair Tater Tube Server", "Get games");
        else if (!count && !*message && strcmp(response.error, "Canceled."))
            notice("No games found. Check the Xbox folder match in Tater Tube Server.");
        break;
    case SNES_LIST:
    case SYSTEM_LIST: {
        loaded_list = *prefs.token && fetch_games(page->action, page->context);
        if (loaded_list) mark_installed_roms();
        const Emulator *emu = emulator_for(page->context);
        if (loaded_list) {
            if (emu)
                system_counts[emu - xbox_emulators] = count;
            activity(NULL);
        }
        if (page->action == SNES_LIST)
            scan_manifest();
        if (!*prefs.token && !count)
            row(PAIR, "Pair Tater Tube Server", "Get games");
        else
            qsort(rows, count, sizeof(Row), compare_rows);
        break;
    }
    case TUBE:
        row(TUBE_TV, "Tube TV", "Live channels");
        add(MEDIA, "Continue Watching", "/api/tater/playstate/continue", "", "");
        add(MEDIA, "Recently Added", "/api/tater/usenet/items?category_id=local-discover%3Arecent",
            "", "");
        row(CATEGORIES, "Movies and TV Shows", "Libraries");
        row(STREAM_MENU, "Stream", "On-demand streaming");
        break;
    case TUBE_TV:
        row(TV_MODE, "Start TV Mode", "Tune in live");
        row(CHANNELS, "Channel Guide", "Browse live channels");
        break;
    case STREAM_MENU:
        loaded_list = fetch(STREAM_MENU, "/api/tater/usenet/catalog", page->context);
        break;
    case STREAM_ITEMS:
        loaded_list = fetch(STREAM_ITEMS, page->url, "");
        break;
    case STREAM_FILES:
        // A PLAY request can queue work on the server. Opening a result is
        // the entry point; returning from playback uses the resolved list.
        loaded_list = fetch_stream_files();
        break;
    case CATEGORIES:
        loaded_list = fetch(CATEGORIES, "/api/tater/usenet/catalog?xbox_browse=1", "");
        break;
    case CHANNELS:
    case TV_MODE:
        loaded_list = fetch(CHANNELS, "/api/tater/tv/lineup?summary=1", "");
        break;
    case AIR:
        if (*prefs.token) {
            loaded_list = fetch(AIR, "/api/tater/ota/lineup", "");
            if (!loaded_list && response.status == 404)
                notice("Update Tater Tube Server for Over The Air.");
            else if (!loaded_list && (response.status == 502 || response.status == 503))
                notice("Check the HDHomeRun under Over The Air in server settings.");
        } else
            row(PAIR, "Pair Tater Tube Server", "Watch local channels");
        break;
    case PUBLIC:
        row(PUBLIC_TV, "Start TV Mode", "Surf your YouTube playlists");
        loaded_list = fetch(PUBLIC, PUBLIC_URL, "");
        break;
    case PUBLIC_TV:
        loaded_list = fetch(PUBLIC_TV, PUBLIC_URL, "");
        break;
    case VIDEOS:
        snprintf(s, sizeof(s), PUBLIC_URL "/%.128s/items", page->context);
        loaded_list = fetch(VIDEOS, s, page->context);
        break;
    case PICKS:
        clear_pick_images();
        loaded_list = fetch_picks();
        page->pick_watch = page->pick_play = -1;
        for (int i = 0; i < count; ++i) {
            if (rows[i].pick_game) {
                if (page->pick_play < 0)
                    page->pick_play = i;
            } else if (page->pick_watch < 0)
                page->pick_watch = i;
        }
        page->selected = page->pick_watch >= 0 ? page->pick_watch :
                         page->pick_play >= 0 ? page->pick_play : 0;
        break;
    case MUSIC:
        loaded_list = fetch(MUSIC, "/api/tater/music/libraries", "");
        break;
    case MEDIA:
    case ALBUMS:
    case TRACKS:
        loaded_list = fetch_media(page->action, page->url);
        break;
    default:
        break;
    }
    if (loaded_list && *prefs.token && page->action != PICKS)
        cache_rows(page->action, page->url, page->context);
ready:
    if (choosing_offline() && page->action != OFFLINE_SYNC)
        for (int i = 0; i < count; ++i)
            if (offline_selected(&offline_items, &rows[i]))
                rows[i].detail = "Selected for offline sync";
    if (page->selected >= count)
        page->selected = count ? count - 1 : 0;
    if (omitted)
        notice("Some items exceeded the Xbox memory or path limit.");
    if (page->action == XBOX_LIST)
        COPY(page->title, "Xbox Games");
    if (count > 9 && page->action != HOME && page->action != FILE_BROWSER) {
        char *bracket = strrchr(page->title, '[');
        if (bracket && bracket > page->title && bracket[-1] == ' ')
            bracket[-1] = 0;
        snprintf(s, sizeof(s), " [%d]", count);
        SDL_strlcat(page->title, s, sizeof(page->title));
    }
}

static void move(int direction);

static bool voice_progress(size_t received, size_t total)
{
    (void)received;
    (void)total;
    if (dashboard_reset_requested() || page->action != PICKS)
        return false;
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type != SDL_CONTROLLERBUTTONDOWN)
            continue;
        switch (event.cbutton.button) {
        case SDL_CONTROLLER_BUTTON_B:
        case SDL_CONTROLLER_BUTTON_BACK:
        case SDL_CONTROLLER_BUTTON_X:
            return false;
        case SDL_CONTROLLER_BUTTON_A:
            picks_activate_after_voice = true;
            return false;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: move(-2); break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: move(2); break;
        case SDL_CONTROLLER_BUTTON_DPAD_UP: move(-1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: move(1); break;
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: move(-1); break;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: move(1); break;
        default: break;
        }
    }
    static Uint32 drawn;
    if (SDL_GetTicks() - drawn >= 100) {
        drawn = SDL_GetTicks();
        draw();
    }
    return true;
}

static bool voice_output(const int16_t *pcm, unsigned frames, void *context)
{
    Progress progress = *(Progress *)context;
    while (SDL_GetQueuedAudioSize(audio) > 48000u * 4u) {
        if (!progress(0, 0))
            return false;
        SDL_Delay(10);
    }
    return SDL_QueueAudio(audio, pcm, frames * 4u) == 0;
}

static void narrate_picks(void)
{
    if (page->action != PICKS || !count ||
        (!picks_meta.watch_id[0] && !picks_meta.game_id[0]))
        return;
    if (!stop_menu_audio() || !open_audio())
        return;
    if (!pick_image_count)
        preload_pick_images();
    narrating = true;
    SDL_ClearQueuedAudio(audio);
    static Response voice = {.fd = -1};
    bool ready = voice_prepare(prefs.address, prefs.token, picks_meta.batch_id,
                               picks_meta.watch_id, picks_meta.game_id, &voice, voice_progress);
    if (ready)
        ready = voice_wav(&voice, voice_output, &(Progress){voice_progress}, voice_progress);
    disconnect(&voice);
    if (ready) {
        Uint32 began = SDL_GetTicks();
        while (SDL_GetQueuedAudioSize(audio) && SDL_GetTicks() - began < 3000 && voice_progress(0, 0))
            SDL_Delay(10);
    }
    SDL_ClearQueuedAudio(audio);
    narrating = false;
    start_menu_audio();
    dirty = true;
}

static void open_page(Action action, const char *title, const char *url, const char *context)
{
    if (depth == LEN(stack) - 1) {
        notice("Back out one level first.");
        return;
    }
    Page *next = &stack[++depth];
    memset(next, 0, sizeof(*next));
    next->action = action;
    COPY(next->title, title);
    COPY(next->url, url);
    COPY(next->context, context);
    if (action == PAIR) {
        COPY(host, prefs.address);
        pin[0] = 0;
        COPY(next->title, "Pair Tater Tube Server");
    }
    page = next;
    if (action == GAMES && !*prefs.token)
        reset_game_counts();
    load_page();
    if (action == PICKS && count && picks_meta.linked) {
        draw();
        narrate_picks();
    }
}

static void home(void)
{
    depth = 0;
    page = stack;
    page->action = HOME;
    load_page();
}

static void back(void)
{
    if (field) {
        field = 0;
        edit[0] = 0;
        return;
    }
    if (page->action == HOME) {
        open_page(SETTINGS, "Settings", "", "");
        return;
    }
    if (!depth || (page->action == PAIR && !prefs.setup)) {
        if (page->action == PICKS)
            clear_pick_images();
        home();
        return;
    }
    if (page->action == PICKS)
        clear_pick_images();
    page = &stack[--depth];
    load_page();
}

static void file_paste(bool confirmed)
{
    BrowserCopy copy;
    const char *error = browser_copy_plan(file_roots, file_clipboard, page->url, &copy);
    if (error) {
        notice(error);
        return;
    }
    if (copy.replace && !confirmed) {
        ask_confirmation("Replace the existing file?", "Replace");
        return;
    }
    // Recheck the plan once FTP is no longer writing to the same drives.
    ftp_stop();
    start_progress("Copying files");
    error = browser_copy_plan(file_roots, file_clipboard, page->url, &copy);
    if (!error && (!copy.replace || confirmed))
        error = browser_copy(&copy, progress);
    else if (!error)
        error = "The destination changed. Try pasting again.";
    load_page();
    notice(error ? error : "Copy complete.");
}

static void pair(void)
{
    if (!address_valid(host) || strlen(pin) != 6) {
        notice("Enter the server IP, port and six-digit pairing code.");
        return;
    }
    start_progress("Pairing this Xbox");
    char body[128], token[65] = {0};
    snprintf(body, sizeof(body), "{\"pin\":\"%s\",\"name\":\"Tater Tube Retro Xbox\"}", pin);
    bool ok = request(&response, host, "", "/api/tater/players/pair", body, progress) &&
              read_token(&response, token);
    finish(ok, "This server did not return a player token.");
    memset(pin, 0, sizeof(pin));
    memset(body, 0, sizeof(body));
    if (ok) {
        reset_game_counts();
        clear_cached_rows();
        picks_checked_at = 0;
        COPY(prefs.token, token);
        COPY(prefs.address, host);
        save();
        home();
    } else
        load_page();
}

static void keyboard(Action action)
{
    field = action;
    keypos = 0;
    keys = field == STREAM_SEARCH ? "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 <-'" :
           field == ENTER_HOST ? "123456789.0:" : "123456789<0>";
    COPY(edit, field == STREAM_SEARCH ? "" : field == ENTER_HOST ? host : pin);
}

static void search_stream(const char *query)
{
    char escaped[768], path[832];
    while (*query == ' ')
        ++query;
    if (strlen(query) < 3 || !encode_query(escaped, sizeof(escaped), query)) {
        notice("Enter a title with at least three characters.");
        return;
    }
    snprintf(path, sizeof(path), "/api/tater/usenet/search?q=%s", escaped);
    field = 0;
    edit[0] = 0;
    open_page(STREAM_ITEMS, "Search results", path, "");
}

static void accept(void)
{
    if (field == STREAM_SEARCH) {
        search_stream(edit);
        return;
    }
    if (field == ENTER_HOST) {
        if (!address_valid(edit)) {
            notice("Use four IP numbers, then a colon and the server port.");
            return;
        }
        if (strcmp(host, edit))
            pin[0] = 0;
        COPY(host, edit);
        page->selected = 1;
    } else {
        if (strlen(edit) != 6) {
            notice("Enter all six digits.");
            return;
        }
        COPY(pin, edit);
        page->selected = 2;
    }
    field = 0;
    memset(edit, 0, sizeof(edit));
    load_page();
}

static void erase(void)
{
    if (*edit)
        edit[strlen(edit) - 1] = 0;
}

static void digit(void)
{
    char c = keys[keypos];
    if (c == '<')
        erase();
    else if (c == '>')
        accept();
    else {
        size_t n = strlen(edit);
        if (n < (field == STREAM_SEARCH ? sizeof(edit) - 1 : field == ENTER_PIN ? 6u : 21u)) {
            edit[n] = c;
            edit[n + 1] = 0;
        }
    }
}

static bool transfer_game(const char *id, const char *version, unsigned size, const char *path)
{
    char url[120];
    snprintf(url, sizeof(url), GAME_FILES "%s", id);
    bool ok = request(&response, prefs.address, prefs.token, url, NULL, progress) &&
              save_game_file(&response, version, size, path);
    finish(ok, "Game changed or disk full. Refresh Game Center.");
    return ok;
}

static bool choosing_offline(void)
{
    for (int i = 0; i <= depth; ++i)
        if (stack[i].action == OFFLINE_SYNC) return true;
    return false;
}

static const char *install_offline_rom(const Row *row, OfflineItem *item)
{
    const Download *rom = (const Download *)(const void *)row->link;
    Game game = {.system = SNES};
    COPY(game.title, row->title);
    const Emulator *emu = emulator_for(item->system);
    if (emu && (emu->media == DISC_IMAGE || emu->media == ARCADE_SET)) {
        const char *error = prepare_game_bundle(rom, &game, transfer_game);
        if (error) return error;
    } else if (!cached(rom, &game)) {
        if (!xbox_make_offline_space(rom->size))
            return "Not enough space for the selected ROM.";
        char link[120], path[PATH_SIZE + 4];
        snprintf(link, sizeof(link), GAME_FILES "%s", rom->file);
        snprintf(path, sizeof(path), APP_FILE("%s"), game.path);
        slash(path);
#ifndef HOST
        CreateDirectoryA(APP_FILE("roms"), NULL);
#endif
        const char *temp = APP_FILE("download.tmp");
        bool ok = request(&response, prefs.address, prefs.token, link, NULL, progress) &&
                  save_rom(&response, rom, temp);
        finish(ok, "ROM changed or disk full. Refresh Game Center.");
        if (!ok) { remove(temp); return "Could not download the selected ROM."; }
        remove(path);
        if (rename(temp, path)) { remove(temp); return "Could not install the selected ROM."; }
        remember(rom);
    }
    COPY(item->metadata, game.path);
    return NULL;
}

static void sync_offline(void)
{
    unsigned chosen = 0;
    for (unsigned i = 0; i < offline_items.count; ++i)
        if (offline_chosen(&offline_items.items[i])) ++chosen;
    if (!chosen) { notice("Choose movies, episodes or games first."); return; }
    if (!*prefs.token) { notice("Pair Tater Tube Server before syncing."); return; }
    const char *error = NULL;
    unsigned completed = 0;
    for (unsigned i = 0; i < offline_items.count; ++i) {
        OfflineItem *item = &offline_items.items[i];
        if (!offline_chosen(item)) continue;
        start_progress("Syncing offline library");
        pending = item->title;
        busy(working, pending, 0, 0);
        if (item->type == 'M') {
            error = offline_download_video(prefs.address, prefs.token, "xbox", OFFLINE_MEDIA,
                                           item, &response, progress, xbox_make_offline_space);
        } else {
            Action section = item->type == 'G' ? XBOX_LIST : SYSTEM_LIST;
            char path[140];
            snprintf(path, sizeof(path), GAME_URL "?xbox_browse=1&system=%s", item->system);
            if (!fetch(section, path, item->system)) {
                error = "Could not load a selected game from the server.";
                break;
            }
            Row *match = NULL;
            for (int r = 0; r < count; ++r)
                if (rows[r].link && !strcmp(rows[r].link, item->id) &&
                    rows[r].action == (item->type == 'G' ? XBOX_INSTALL : ROM)) {
                    match = &rows[r]; break;
                }
            if (!match) { error = "A selected game is no longer on the server."; break; }
            start_progress("Installing offline game");
            pending = item->title;
            if (item->type == 'G') {
                char installed[256];
                XboxGame game = *(const XboxGame *)(const void *)match->link;
                if (!xbox_cached_game(&game, installed))
                    error = install_xbox_game(&game, match->title, &response, installed,
                                              progress, show_progress);
                if (!error && !xbox_cached_game(&game, installed))
                    error = "Could not verify the installed Xbox game.";
                if (!error) COPY(item->metadata, installed);
            } else error = install_offline_rom(match, item);
            if (!error) item->complete = true;
        }
        disconnect(&response);
        if (error) break;
        if (!offline_save(OFFLINE_INDEX, &offline_items)) {
            error = "Could not save the offline library.";
            break;
        }
        ++completed;
    }
    char result[240];
    if (error) snprintf(result, sizeof(result), "%s", error);
    else snprintf(result, sizeof(result), "Offline sync complete: %u items ready.", completed);
    load_page();
    notice(result);
}

static void run_game(Row *r)
{
    Game game = {.system = SNES};
    COPY(game.title, r->title);
    if (r->action == EXTERNAL) {
        COPY(game.path, r->link);
        notice(launch_game(&game));
        return;
    }
    const Download *rom = (const Download *)(const void *)r->link;
    char link[120], path[PATH_SIZE + 4];
    const char *system = r->number < XBOX_EMULATOR_COUNT ? xbox_emulators[r->number].id : "snes";
    const Emulator *emu = emulator_for(system);
    if (!strcmp(system, "psx") && !pcsxbox_v25_installed() &&
        (SDL_strcasecmp(rom->extension, ".cue") != 0)) {
        notice("CHD and PBP games need PCSXBox v25. Install it in psx25.");
        return;
    }
    if (emu && (emu->media == DISC_IMAGE || emu->media == ARCADE_SET)) {
        start_progress("Dial-up  /  Downloading");
        response.error[0] = 0;
        const char *error = prepare_game_bundle(rom, &game, transfer_game);
        if (!error) {
            (void)offline_load(OFFLINE_INDEX, &offline_items);
            (void)offline_record_rom(OFFLINE_INDEX, &offline_items, r, game.path);
            report_game_launch(rom->id);
            notice(launch_rom(&game, system, rom->id));
        } else if (!*message && strcmp(response.error, "Canceled."))
            notice(error);
        dirty = true;
        return;
    }
    if (cached(rom, &game)) {
        (void)offline_load(OFFLINE_INDEX, &offline_items);
        (void)offline_record_rom(OFFLINE_INDEX, &offline_items, r, game.path);
        report_game_launch(rom->id);
        notice(launch_rom(&game, system, rom->id));
        return;
    }
    if (!xbox_make_offline_space(rom->size)) {
        notice("Not enough space for this ROM, even after clearing older games.");
        return;
    }
    snprintf(link, sizeof(link), GAME_FILES "%s", rom->file);
    snprintf(path, sizeof(path), APP_FILE("%s"), game.path);
    slash(path);
#ifndef HOST
    CreateDirectoryA(APP_FILE("roms"), NULL);
#endif
    const char *tmp = APP_FILE("download.tmp");
    start_progress("Dial-up  /  Downloading");
    bool ok = request(&response, prefs.address, prefs.token, link, NULL, progress) &&
              save_rom(&response, rom, tmp);
    finish(ok, "ROM changed or disk full. Refresh Game Center.");
    if (!ok) {
        remove(tmp);
        return;
    }
    remove(path);
    if (rename(tmp, path)) {
        remove(tmp);
        notice("Could not install the game on disk.");
        return;
    }
    remember(rom);
    (void)offline_load(OFFLINE_INDEX, &offline_items);
    (void)offline_record_rom(OFFLINE_INDEX, &offline_items, r, game.path);
    report_game_launch(rom->id);
    notice(launch_rom(&game, system, rom->id));
}

static void leave_playback_page(void)
{
    char playback_message[sizeof(message)];
    COPY(playback_message, message);
    back();
    if (*playback_message)
        notice(playback_message);
}

static void start_tv_mode(void)
{
    int previous = depth;
    open_page(TV_MODE, "Tube TV", "", "");
    if (depth == previous)
        return;
    for (int i = 0; i < count; ++i) {
        if (!strncmp(rows[i].title, "02  ", 4) || !strncmp(rows[i].title, "2  ", 3)) {
            page->selected = i;
            break;
        }
    }
    if (count)
        play_media();
    else if (!*message && strcmp(response.error, "Canceled."))
        notice("No live channels are available. Check Tube TV on the server.");
    leave_playback_page();
}

static void start_public_tv_mode(void)
{
    int previous = depth;
    open_page(PUBLIC_TV, "Public Access TV", "", "");
    if (depth == previous)
        return;
    if (count)
        play_media();
    else if (!*message && strcmp(response.error, "Canceled."))
        notice("Add YouTube playlists on Tater Tube Server to start TV Mode.");
    leave_playback_page();
}

static void activate(void)
{
    if (field) {
        digit();
        return;
    }
    if (!count)
        return;
    Row *r = &rows[page->selected];
    if (choosing_offline() &&
        (r->action == MOVIE || r->action == ROM || r->action == XBOX_INSTALL)) {
        bool selected = offline_selected(&offline_items, r);
        if (!offline_toggle(OFFLINE_INDEX, &offline_items, r))
            notice("Could not save this offline selection.");
        else
            notice(selected ? "Removed from offline sync." : "Selected for offline sync.");
        load_page();
        return;
    }
    if (!*prefs.token && (r->action == AIR || r->action == PUBLIC || r->action == MUSIC ||
                          r->action == TUBE || r->action == PICKS)) {
        open_page(PAIR, "", "", "");
        return;
    }
    switch (r->action) {
    case OFFLINE_PLAY: {
        const OfflineItem *item = r->number < offline_items.count ? &offline_items.items[r->number] : NULL;
        if (!item) { notice("Offline item is unavailable."); break; }
        if (item->type == 'M') {
            r->action = MOVIE;
            r->number = 0;
            play_media();
            r->action = OFFLINE_PLAY;
            r->number = (unsigned)(item - offline_items.items);
            changed();
        } else if (item->type == 'G') {
            draw_game_launch(item->title, "XBOX GAME", "Starting your game...");
            notice(launch_cached_xbox(item->metadata, item->id, item->title));
        } else {
            Game game = {.system = SNES};
            COPY(game.title, item->title);
            COPY(game.path, item->metadata);
            notice(launch_rom(&game, item->system, item->id));
        }
        break;
    }
    case OFFLINE_CLEAR:
        clear_offline_confirm = true;
        ask_confirmation("Remove offline videos and selections? Installed games and saves stay.", "Clear");
        break;
    case TV_MODE:
        start_tv_mode();
        break;
    case PUBLIC_TV:
        start_public_tv_mode();
        break;
    case STREAM_MENU:
        open_page(STREAM_MENU, r->title, "", r->link);
        break;
    case STREAM_SEARCH:
        if (*r->link)
            search_stream(r->link);
        else
            keyboard(STREAM_SEARCH);
        break;
    case STREAM_RESULT: {
        int previous = depth;
        open_page(STREAM_FILES, r->title, r->link, "");
        if (depth > previous && count == 1) {
            play_media();
            leave_playback_page();
        }
        break;
    }
    case FILE_FOLDER:
        open_page(FILE_BROWSER, "File Browser", r->link, "");
        break;
    case INSTALL_DRIVE_SETTINGS:
        open_page(INSTALL_DRIVE_SETTINGS, "Install Drive", "", "");
        break;
    case INSTALL_DRIVE_SELECT:
        prefs.install_drive = r->number;
        save();
        load_page();
        break;
    case FILE_ITEM:
        open_page(FILE_ACTIONS, r->title, r->link, "");
        break;
    case FILE_COPY:
        COPY(file_clipboard, r->link);
        back();
        notice("Copied to clipboard. Open a destination folder and press X to paste.");
        break;
    case FILE_DELETE:
        ask_confirmation(*page->context ? "Delete folder and all contents?"
                                        : "Delete this file permanently?",
                         "Delete");
        break;
    case FILE_LAUNCH:
        notice(browser_launch(file_roots, r->link));
        break;
    case ENTER_HOST:
    case ENTER_PIN:
        keyboard(r->action);
        break;
    case FTP_TOGGLE:
        if (save_ftp_settings(prefs.ftp_disabled)) {
            update_ftp();
            load_page();
        } else {
            notice("Could not save FTP settings.");
        }
        break;
    case FTP_DETAIL:
        break;
    case LIVE_REPORT_TOGGLE:
        ask_confirmation(r->number ? "Install live reporting and restart?"
                                   : "Remove live reporting and restart?",
                         r->number ? "Install" : "Disable");
        break;
    case UPDATE_CHECK: {
        if (SDL_AtomicGet(&update_probe_state) == 1) {
            notice("Checking GitHub in the background. Try again shortly.");
            break;
        }
        finish_update_check(SDL_GetTicks());
        start_progress("Checking for updates");
        XboxUpdate candidate;
        const char *error = xbox_check_update(&candidate, progress);
        if (!error)
            available_update = candidate;
        if (!error) {
            checked_update = true;
            ui_set_update_available(xbox_update_newer(available_update.version, XBOX_APP_VERSION));
        }
        update_probe_next = SDL_GetTicks() + (error ? 15u * 60u * 1000u : 6u * 60u * 60u * 1000u);
        load_page();
        if (error && strcmp(error, "Canceled."))
            notice(error);
        break;
    }
    case UPDATE_INSTALL:
        if (SDL_AtomicGet(&update_probe_state) == 1) {
            notice("Checking GitHub in the background. Try again shortly.");
            break;
        }
        ask_confirmation("Install update and restart Retro?", "Install");
        break;
    case UPDATE_TEST: {
        XboxUpdate build;
        const char *error = xbox_read_test_manifest(&build);
        if (error || !exists(APP_FILE(XBOX_TEST_BUILD)))
            notice(error ? error : "Upload " XBOX_TEST_BUILD " to /Retro over FTP.");
        else
            ask_confirmation("Install the uploaded test build and restart Retro?", "Install");
        break;
    }
    case UPDATE_RESTORE:
        ask_confirmation("Restore the previous build and restart Retro?", "Restore");
        break;
    case CONNECT:
        pair();
        break;
    case SKIP:
        save();
        home();
        break;
    case DISPLAY_SELECT:
#ifndef HOST
        if (r->number != DISPLAY_AUTO && !(display_available() & (1u << r->number))) {
            notice("Enable this mode in the Xbox video settings and use an HD-capable connection.");
        } else if (r->number != prefs.display || active_display != display_choose(prefs.display, display_available())) {
            display_restart(r->number);
            notice("Could not restart to test the new display mode.");
        }
#endif
        break;
    case UNPAIR:
        ask_confirmation("Forget this server?", "Forget");
        break;
    case PC_LINK:
        ask_confirmation("Open PC Link?", "Open");
        break;
    case TOGGLE:
        prefs.hidden ^= r->number;
        save();
        load_page();
        break;
    case COLOR:
        prefs.color = page->selected;
        save();
        load_page();
        break;
    case SOUND:
        prefs.sound = page->selected;
        save();
        load_page();
        if (prefs.sound == 6)
            stop_menu_audio();
        else
            start_menu_audio();
        sound(1);
        break;
    case ROM:
    case EXTERNAL:
        ask_confirmation("Play this game?", "Play");
        break;
    case XBOX_INSTALL: {
        XboxGame game = *(const XboxGame *)(const void *)r->link;
        char path[256];
        if (!xbox_cached_game(&game, path)) {
            start_progress("Installing Xbox game");
            pending = "Preparing the disc on Tater Tube Server...";
            const char *error = install_xbox_game(&game, r->title, &response, path, progress, show_progress);
            finish(!error, error);
            if (error)
                break;
            if (!xbox_cached_game(&game, path)) {
                notice("Could not reopen the Xbox game installation.");
                break;
            }
        }
        report_game_launch(game.id);
        draw_game_launch(r->title, "XBOX GAME", "Starting your game...");
        notice(launch_cached_xbox(path, game.id, r->title));
        break;
    }
    case SHORTCUT:
        ask_confirmation("Launch Xbox game?", "Launch");
        break;
    case MOVIE:
    case LIVE:
    case CLIP:
    case SONG:
        play_media();
        if (r->action == MOVIE) {
            forget_cached_rows(MEDIA, "/api/tater/playstate/continue", "");
            forget_cached_rows(page->action, page->url, page->context);
        }
        changed();
        break;
    case SNES_LIST:
    case SYSTEM_LIST:
        open_page(r->action, r->title, "", r->link);
        break;
    case OFFLINE_LIBRARY:
        open_page(OFFLINE_LIBRARY, r->title, "", r->link);
        break;
    case VIDEOS:
        open_page(VIDEOS, r->title, "", r->link);
        break;
    case INFO:
        if (page->action != INFO && page->action != LIVE_GAME_REPORTING)
            open_page(INFO, "Controls", "", "");
        break;
    default:
        open_page(r->action, r->title, r->link, "");
        break;
    }
}

static void return_to_dashboard(void)
{
    if (prepare_launch())
        SDL_Quit();
#ifndef HOST
    XLaunchXBE(NULL);
#endif
}

static void confirm(void)
{
    question = NULL;
    if (clear_offline_confirm) {
        clear_offline_confirm = false;
        bool ok = offline_clear(OFFLINE_INDEX, OFFLINE_MEDIA, &offline_items);
        load_page();
        notice(ok ? "Offline videos and selections cleared. Games remain installed."
                  : "Could not clear all offline video files.");
        return;
    }
    if (page->action == FILE_BROWSER) {
        file_paste(true);
        return;
    }
    Row *r = rows + page->selected;
    if (r->action == FILE_DELETE) {
        ftp_stop();
        start_progress("Deleting files");
        const char *error = browser_delete(file_roots, r->link);
        back();
        notice(error ? error : "Deleted.");
    } else if (r->action == LIVE_REPORT_TOGGLE) {
        const char *failure = xbox_presence_set(r->number != 0);
        if (failure)
            notice(failure);
#ifndef HOST
        else
            return_to_dashboard();
#endif
        load_page();
    } else if (r->action == UPDATE_INSTALL) {
        if (SDL_AtomicGet(&update_probe_state) == 1) {
            notice("Checking GitHub in the background. Try again shortly.");
            return;
        }
        start_progress("Downloading Xbox update");
        const char *error = xbox_install_update(&available_update, progress);
        if (error && strcmp(error, "Canceled."))
            notice(error);
    } else if (r->action == UPDATE_TEST || r->action == UPDATE_RESTORE) {
        bool restore = r->action == UPDATE_RESTORE;
        start_progress(restore ? "Restoring previous build" : "Checking test build");
        notice(xbox_install_local_update(restore));
    } else if (r->action == PC_LINK)
        notice(launch_pc());
    else if (r->action == UNPAIR) {
        reset_game_counts();
        clear_cached_rows();
        picks_checked_at = 0;
        picks_available = false;
        memset(prefs.token, 0, sizeof(prefs.token));
        prefs.address[0] = 0;
        save();
        home();
    } else if (r->action == SHORTCUT) {
        draw_game_launch(r->title, "XBOX GAME", "Starting your game...");
        notice(launch_shortcut(r->link, r->title));
    }
    else
        run_game(r);
}

static void button(int b)
{
    dirty = true;
    if (*message) {
        *message = 0;
        return;
    }
    if (question) {
        if (b == SDL_CONTROLLER_BUTTON_A)
            confirm();
        else if (b == SDL_CONTROLLER_BUTTON_B || b == SDL_CONTROLLER_BUTTON_BACK) {
            question = NULL;
            clear_offline_confirm = false;
        }
        return;
    }
    if (b == SDL_CONTROLLER_BUTTON_B || b == SDL_CONTROLLER_BUTTON_BACK) {
        sound(2);
        back();
        return;
    }
    if (b == SDL_CONTROLLER_BUTTON_A) {
        sound(1);
        activate();
        return;
    }
    if (field) {
        if (b == SDL_CONTROLLER_BUTTON_START)
            accept();
        if (b == SDL_CONTROLLER_BUTTON_X)
            erase();
        return;
    }
    if (page->action == FILE_BROWSER) {
        if (b == SDL_CONTROLLER_BUTTON_X) {
            if (*file_clipboard && strcmp(page->url, "/"))
                file_paste(false);
            else
                load_page();
        } else if (b == SDL_CONTROLLER_BUTTON_Y && count && strcmp(page->url, "/")) {
            const Row *r = rows + page->selected;
            open_page(FILE_ACTIONS, r->title, r->link, r->action == FILE_FOLDER ? "folder" : "");
        } else if (b == SDL_CONTROLLER_BUTTON_START) {
            load_page();
        }
        return;
    }
    if (choosing_offline() && b == SDL_CONTROLLER_BUTTON_Y) {
        sync_offline();
        return;
    }
    if (page->action == OFFLINE_SYNC && b == SDL_CONTROLLER_BUTTON_X) {
        clear_offline_confirm = true;
        ask_confirmation("Remove offline videos and selections? Installed games and saves stay.", "Clear");
        return;
    }
    if (b == SDL_CONTROLLER_BUTTON_X) {
        sound(3);
        if (page->action == PICKS)
            narrate_picks();
        else if (page->action == HOME && !(prefs.hidden & HIDE_GAMES))
            open_page(GAMES, "Game Center", "", "");
        else {
            if (page->action == GAMES) {
                reset_game_counts();
                clear_cached_rows();
            } else {
                forget_cached_rows(page->action, page->url, page->context);
            }
            load_page();
        }
    } else if (b == SDL_CONTROLLER_BUTTON_Y && count && rows[page->selected].action == ROM) {
        start_progress("Updating favorites");
        activity(rows + page->selected);
        forget_cached_rows(page->action, page->url, page->context);
    } else if (b == SDL_CONTROLLER_BUTTON_START && page->action != SETTINGS)
        open_page(SETTINGS, "Settings", "", "");
}

static void move(int direction)
{
    if (question || *message)
        return;
    int dx = direction == -2 ? -1 : direction == 2 ? 1 : 0;
    int dy = dx ? 0 : direction;
    if (field) {
        int cols = field == STREAM_SEARCH ? 8 : 4, lines = field == STREAM_SEARCH ? 5 : 3;
        keypos = ((keypos / cols + dy + lines) % lines) * cols + (keypos % cols + dx + cols) % cols;
    } else if (count && page->action == PICKS) {
        int previous = page->selected;
        if (dx) {
            int target = dx > 0 ? page->pick_play : page->pick_watch;
            if (target >= 0)
                page->selected = target;
        } else {
            bool play = rows[page->selected].pick_game;
            int next = page->selected;
            do {
                next = (next + dy + count) % count;
            } while (next != page->selected && rows[next].pick_game != play);
            page->selected = next;
        }
        if (page->selected != previous) {
            if (rows[page->selected].pick_game)
                page->pick_play = page->selected;
            else
                page->pick_watch = page->selected;
            show_pick_images();
            previewed = false;
            preview_at = SDL_GetTicks() + 450;
        }
    } else if (count) {
        int newpos = page->selected + dy + dx * 9;
        if (dx) {
            int next = SDL_max(0, SDL_min(newpos, count - 1));
            scroll += next - page->selected;
            page->selected = next;
        } else {
            page->selected = (newpos + count) % count;
        }
        changed();
    }
    dirty = true;
    if (!narrating)
        sound(dx ? 3 : 0);
}

static bool art_progress(size_t pos, size_t total)
{
    return !dashboard_reset_requested() && pos < 1536 * 1024 && total <= 1536 * 1024 &&
           SDL_GetTicks() - preview_at < 1200 &&
           !SDL_HasEvent(SDL_CONTROLLERBUTTONDOWN);
}

static void preview(void)
{
    previewed = true;
    if (page->action == PICKS) {
        struct PickImage *watch = pick_image(page->pick_watch, false);
        struct PickImage *play = pick_image(page->pick_play, false);
        if (picks_meta.batch_id[0] &&
            ((page->pick_watch >= 0 && (!watch || (!watch->png && watch->pending))) ||
             (page->pick_play >= 0 && (!play || (!play->png && play->pending))))) {
            fetch_pick_images(page->pick_watch, page->pick_play);
            displayed_watch = displayed_play = -2;
            show_pick_images();
            watch = pick_image(page->pick_watch, false);
            play = pick_image(page->pick_play, false);
            if ((watch && watch->pending) || (play && play->pending)) {
                previewed = false;
                preview_at = SDL_GetTicks() + 4500;
            }
        }
        return;
    }
    if (!count || !*rows[page->selected].art || page->action == HOME)
        return;
    static unsigned char photo[1536 * 1024];
    if (request(&response, prefs.address, prefs.token, rows[page->selected].art, NULL,
                art_progress)) {
        size_t size = 0;
        while (size < sizeof(photo)) {
            int n = receive(&response, photo + size, sizeof(photo) - size);
            if (n <= 0) {
                if (n == 0 && size) {
                    set_cover(photo, size);
                    dirty = true;
                }
                break;
            }
            size += n;
        }
    }
    disconnect(&response);
}

#ifndef HOST
static void open_pad(void)
{
    if (pad && !SDL_GameControllerGetAttached(pad)) {
        SDL_GameControllerClose(pad);
        pad = NULL;
    }
    for (int i = 0; !pad && i < SDL_NumJoysticks(); i++)
        if (SDL_IsGameController(i))
            pad = SDL_GameControllerOpen(i);
}

int main(void)
{
    DisplayBoot video;
    const char *test_name = XBOX_TEST_BUILD;
    size_t test_name_length = strlen(test_name);
    size_t image_length = XeImageFileName->Length;
    direct_test_launch = image_length > test_name_length &&
                         XeImageFileName->Buffer[image_length - test_name_length - 1] == '\\' &&
                         !SDL_strncasecmp(XeImageFileName->Buffer + image_length - test_name_length,
                                          test_name, test_name_length);
    log_stage("Entering Retro");
    read_settings();
    xbox_presence_refresh();
    xbox_presence_finish_offline();
    log_stage("Setting video mode");
    if (!display_start(prefs.display, &video)) {
        XLaunchXBE(NULL);
        return 1;
    }
    active_display = video.active;
    log_stage("Starting Retro");
    if (!init_ui(display_modes[active_display].width, display_modes[active_display].height)) {
        if (active_display != DISPLAY_SD)
            display_restart(DISPLAY_SAFE);
        goto error;
    }
    bool startup_logo = video.trial >= DISPLAY_COUNT && draw_startup_logo();
    const Uint32 startup_end = SDL_GetTicks() + 1850;
    write_app_checkpoint("startup-test.log", "Loading Home");
    home();
    write_app_checkpoint("startup-test.log", "Home loaded");
    if (!prefs.setup) {
        open_page(PAIR, "", "", "");
        COPY(page->title, "Welcome to Tater");
    }
    if (!startup_logo)
        draw();
    log_stage("Starting controllers");
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER))
        goto error;
    open_pad();
    log_stage("Retro ready");
    write_app_checkpoint("startup-test.log", "Retro ready");
    Uint32 boot_time = SDL_GetTicks();
    const Uint32 trial_end = boot_time + 15000;
    unsigned preview_seconds = 0;
    bool accept_armed = false;
    Uint32 recovery_start = 0;
    if (video.trial < DISPLAY_COUNT) {
        open_page(SETTINGS, "Settings", "", "");
        open_page(DISPLAY_SETTINGS, "Display", "", "");
    }
    MenuRepeat repeat = {0};
    Uint32 last = 0;
    Uint32 ftp_check_at = 0;
    bool first_frame = true;
    bool picks_network_started = false, picks_network_ready = false;
    update_probe_next = SDL_GetTicks() + 3000;
    Uint32 update_probe_poll_at = update_probe_next;
    Uint32 history_next = SDL_GetTicks() + 5000;
    while (!dashboard_reset_requested()) {
        Uint32 ticks = SDL_GetTicks();
        if (!startup_logo && *prefs.token && SDL_TICKS_PASSED(ticks, history_next)) {
            history_next = ticks + 15000;
            char address[16];
            uint32_t netmask;
            if (local_network_address(address, &netmask)) {
                xbox_sync_offline_history();
                xbox_presence_sync_offline();
            }
        }
        if (!startup_logo && !first_frame) {
            finish_update_check(ticks);
            if (SDL_TICKS_PASSED(ticks, update_probe_poll_at) &&
                SDL_TICKS_PASSED(ticks, update_probe_next) &&
                SDL_AtomicGet(&update_probe_state) == 0) {
                update_probe_poll_at = ticks + 5000;
                char address[16];
                uint32_t netmask;
                if (local_network_address(address, &netmask))
                    start_update_check(ticks);
            }
        }
        if (!startup_logo && !first_frame && *prefs.token) {
            finish_picks_check();
            if (!picks_network_started) {
                write_app_checkpoint("picks-main.log", "Starting network");
                picks_network_started = true;
            }
            char address[16];
            uint32_t netmask;
            if (local_network_address(address, &netmask)) {
                if (!picks_network_ready) {
                    write_app_checkpoint("picks-main.log", "Network ready");
                    picks_network_ready = true;
                }
                start_picks_check(ticks);
            }
        }
        if (!direct_test_launch && SDL_TICKS_PASSED(ticks, ftp_check_at)) {
            ftp_check_at = ticks + 1000;
            if (update_ftp() && (page->action == SETTINGS || page->action == FTP_SETTINGS))
                load_page();
        }
        SDL_Event e;
        while (!reset_pending && SDL_PollEvent(&e)) {
            if (e.type == SDL_CONTROLLERDEVICEADDED || e.type == SDL_CONTROLLERDEVICEREMOVED)
                open_pad();
            if (e.type != SDL_CONTROLLERBUTTONDOWN || !pad ||
                e.cbutton.which != SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) ||
                e.cbutton.button >= SDL_CONTROLLER_BUTTON_DPAD_UP)
                continue;
            if (startup_logo) {
                startup_logo = false;
                continue;
            }
            if (video.trial < DISPLAY_COUNT) {
                if (e.cbutton.button == SDL_CONTROLLER_BUTTON_B ||
                    e.cbutton.button == SDL_CONTROLLER_BUTTON_BACK) {
                    display_restart(DISPLAY_SAVED);
                } else if (e.cbutton.button == SDL_CONTROLLER_BUTTON_A && accept_armed) {
                    if (!save_display_settings(video.trial)) {
                        display_restart(DISPLAY_SAVED);
                    } else {
                        video.trial = DISPLAY_SAVED;
                        load_page();
                    }
                }
            } else {
                button(e.cbutton.button);
            }
        }
        if (picks_activate_after_voice) {
            picks_activate_after_voice = false;
            if (page->action == PICKS)
                button(SDL_CONTROLLER_BUTTON_A);
        }
        if (reset_pending)
            break;
        Uint32 now = SDL_GetTicks();
        if (video.trial < DISPLAY_COUNT) {
            if (SDL_TICKS_PASSED(now, trial_end)) {
                display_restart(DISPLAY_SAVED);
                video.trial = DISPLAY_SAVED;
                notice("Could not restore the previous display mode. Restart Retro.");
                continue;
            }
            unsigned seconds = (trial_end - now + 999) / 1000;
            if (seconds != preview_seconds) {
                draw_display_preview(display_modes[active_display].name, seconds);
                preview_seconds = seconds;
            }
            if (pad && !SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_A))
                accept_armed = true;
            SDL_Delay(12);
            continue;
        }

        // A previously confirmed HD mode may be incompatible with a new TV.
        // Holding B at startup returns to the standard mode even with a blank screen.
        if (active_display != DISPLAY_SD && now - boot_time < 4500 && pad &&
            SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_B)) {
            if (!recovery_start)
                recovery_start = now;
            if (now - recovery_start >= 500) {
                save_display_settings(DISPLAY_SD);
                display_restart(DISPLAY_SAFE);
                boot_time = now - 4500;
            }
        } else {
            recovery_start = 0;
        }

        if (startup_logo) {
            if (!SDL_TICKS_PASSED(now, startup_end)) {
                SDL_Delay(12);
                continue;
            }
            startup_logo = false;
            write_app_checkpoint("startup-test.log", "Logo elapsed");
        }

        int dir = 0;
        bool fast = false;
        if (pad && SDL_GameControllerGetAttached(pad)) {
            int x = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX);
            int y = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
            bool left = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) >= 12000;
            bool right = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) >= 12000;
            fast = !field && left != right;
            if (fast)
                dir = left ? -2 : 2;
            else if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_UP) || y < -17000)
                dir = -1;
            else if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_DOWN) || y > 17000)
                dir = 1;
            else if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_LEFT) ||
                     x < -17000)
                dir = -2;
            else if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_RIGHT) ||
                     x > 17000)
                dir = 2;
        } else
            open_pad();
        // Include the trigger state so switching between the D-pad and trigger starts a fresh repeat.
        unsigned direction = dir ? (unsigned)(dir + 3) + (fast ? 8 : 0) : 0;
        if (menu_repeat(&repeat, direction, now, fast ? FAST_PAGE_DELAY_MS : 290,
                        fast ? FAST_PAGE_REPEAT_MS : 92))
            move(dir);
        if (dirty || now - last >= 15000) {
            draw();
            if (first_frame) {
                write_app_checkpoint("startup-test.log", "Home drawn");
                first_frame = false;
            }
            dirty = false;
            last = now;
        }
        if (!dir && !previewed && !question && !field && !*message &&
            SDL_TICKS_PASSED(now, preview_at))
            preview();
        SDL_Delay(12);
    }
    return_to_dashboard();
    return 0;
error:
    log_stage(SDL_GetError());
    debugClearScreen();
    debugPrint("Tater Tube Retro\n%s\nReturning to dashboard...", SDL_GetError());
    Sleep(5500);
    XLaunchXBE(NULL);
    return 1;
}
#endif
