#include "blit.h"
#include "arcade_install.h"
#include "activity_probe.h"
#include "app_presence.h"
#include "client.h"
#include "content_library.h"
#include "god.h"
#include "god_storage.h"
#include "guide_library.h"
#include "xna_launch.h"
#include "file_ops.h"
#include "ftp.h"
#include "menu_sound.h"
#include "menu_repeat.h"
#include "options.h"
#include "ota.h"
#include "platform_libc.h"
#include "playback.h"
#include "salvia.h"
#include "ui.h"
#include "voice.h"
#include "offline.h"

#include <dirent.h>
#include <errno.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <xsdk/log.h>
#include <xsdk/present.h>
#include <xsdk/xam.h>

#define SETTINGS_PATH "game:\\retro360.cfg"
#define OPTIONS_PATH "game:\\retro360-options.cfg"
#define GUIDE_CHOICE_PATH "game:/retro360-options.cfg.guide"
#define GUIDE_VERSION_PATH "game:/retro-version.txt"
#define ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))

enum { PAGE_LIMIT = 12, ART_SETTLE_MS = 400, ART_TIMEOUT_MS = 750 };
enum { FAST_PAGE_UP = 1u << 16, FAST_PAGE_DOWN = 1u << 17, TRIGGER_THRESHOLD = 96 };
typedef enum {
    MENU_HOME, MENU_TUBE, MENU_SETTINGS, MENU_PAIR, MENU_FEATURES, MENU_COLORS,
    MENU_SOUNDS, MENU_DISPLAY, MENU_INSTALL_DRIVE, MENU_FTP, MENU_UPDATES, MENU_CONTROLS,
    MENU_FORGET_SERVER, MENU_UPDATE_CONFIRM
} Menu;
typedef enum { EDIT_NONE, EDIT_ADDRESS, EDIT_PIN, EDIT_SEARCH } Edit;

typedef struct {
    char title[160], path[URL_SIZE], context[160];
    Action action;
    UiArt art;
    int selected, scroll;
    int pick_watch, pick_play;
} Page;

enum { HOME_GAMES = 5 };
static const Row home_rows[] = {
    {.title = "Tater's Picks", .action = PICKS, .link = PICKS_URL,
     .detail = "Movie and game recommendations from your library."},
    {.title = "The Tube", .action = TUBE},
    {.title = "Over The Air", .action = AIR, .link = "/api/tater/ota/lineup",
     .detail = "Watch local stations from your HDHomeRun."},
    {.title = "Public Access", .action = PUBLIC, .link = PUBLIC_URL,
     .detail = "Browse and watch your YouTube playlists."},
    {.title = "Tape Deck", .action = MUSIC, .link = "/api/tater/music/libraries",
     .detail = "Browse your music libraries and play an album."},
    [HOME_GAMES] = {.title = "Game Center", .action = GAMES,
                    .detail = "Download and play games from your library."},
    {.title = "PC Link", .action = PC_LINK, .detail = "Stream games from a Sunshine PC."},
};
static const UiArt home_art[] = {
    UI_ART_PICKS, UI_ART_TUBE, UI_ART_AIR, UI_ART_PUBLIC, UI_ART_TAPE, UI_ART_GAMES, UI_ART_PC,
};

static const Row tube_rows[] = {
    {.title = "Tube TV", .action = TUBE_TV, .detail = "Tune in to your live channels."},
    {.title = "Continue Watching", .link = "/api/tater/playstate/continue", .action = MEDIA,
     .detail = "Pick up where you left off."},
    {.title = "Recently Added", .link = RECENT_URL, .action = MEDIA, .detail = "See what's new in your library."},
    {.title = "Movies and TV Shows", .link = CATALOG_URL, .action = CATEGORIES,
     .detail = "Browse your movie and TV libraries."},
    {.title = "Stream", .link = CATALOG_URL, .action = STREAM_MENU,
     .detail = "Browse your server's on-demand streaming catalog."},
};
static const Row tv_rows[] = {
    {.title = "Start TV Mode", .link = LINEUP_URL, .action = TV_MODE, .detail = "Tune in live"},
    {.title = "Channel Guide", .link = LINEUP_URL, .action = CHANNELS, .detail = "Browse live channels"},
};
static const Row xbox_games = {
    .title = "Xbox 360 Games", .link = "/api/v1/player/games/xbox360/catalog", .action = XBOX360_LIST,
    .detail = "Play installed games or download from your server.",
};
static const Row arcade_games = {.title = "Xbox Live Arcade", .action = XBOX360_ARCADE,
                                .link = "/api/v1/player/games/xbox360/arcade/catalog",
                                .detail = "Play installed Arcade games or download from your server."};
static const Row indie_games = {.title = "Indie Games", .action = XBOX360_INDIE,
                               .detail = "Play installed Indie games from HDD or USB."};
static const Row settings_rows[] = {
    {.title = "Tater Tube Server", .action = PAIR, .detail = "Manage the server pairing."},
    {.title = "Offline Library", .action = OFFLINE_LIBRARY, .detail = "Browse local videos and games."},
    {.title = "Sync Offline", .action = OFFLINE_SYNC, .detail = "Choose movies, episodes and games. Y starts sync."},
    {.title = "File Browser", .action = FILE_BROWSER, .detail = "Browse storage and open Xbox 360 apps."},
    {.title = "FTP File Transfer", .action = FTP_SETTINGS, .detail = "Transfer files on your local network."},
    {.title = "Software Update", .action = UPDATE_SETTINGS, .detail = "Check GitHub for a new build."},
    {.title = "Features", .action = FEATURES, .detail = "Choose which sections appear on Home."},
    {.title = "Highlight Color", .action = THEME, .detail = "Choose a menu accent color."},
    {.title = "Menu Sounds", .action = SOUNDS, .detail = "Choose a sound pack or turn sounds off."},
    {.title = "Display", .action = DISPLAY_SETTINGS, .detail = "Choose 720p or the console's output mode."},
    {.title = "Install Drive", .action = INSTALL_DRIVE_SETTINGS,
     .detail = "Choose where games install and where older games are cleared."},
    {.title = "Controls", .action = INFO, .detail = "See the Xbox 360 controls."},
    {.title = "Tater Guide", .action = TATER_GUIDE_TOGGLE,
     .detail = "Show Retro menus in Guide and report games while they run."},
};
static const Row setup = {.title = "Pair Tater Tube Server", .action = PAIR};

static Server server;
static OfflineList offline_items;
#define OFFLINE_INDEX "game:/offline-selections.bin"
#define OFFLINE_MEDIA "game:/offline"
#define OFFLINE_EVENTS "game:/offline-events"
static char picks_url[512] = PICKS_URL;
static Options options;
static Response response;
static Page pages[PAGE_LIMIT];
static unsigned depth;
static Menu menu;
static Edit editing;
static int home_selection, unpaired_selection, tube_selection, settings_selection, pair_selection, key_selection;
static int option_selection, settings_scroll, option_scroll;
static Row option_rows[16], visible_home[ARRAY_COUNT(home_rows)];
static UiArt visible_home_art[ARRAY_COUNT(home_art)];
static int option_count;
static char ftp_address[16], ftp_endpoint[40];
static char file_clipboard[URL_SIZE];
static const char *ftp_status = "Off";
static uint32_t ftp_check_at;
static char address[24], pin[7], edit[65], status[160];
static bool canceled, display_ready;
static uint32_t last_buttons, queued_buttons;
static uint32_t width, height, last_work_frame, art_since;
static MenuRepeat navigation_repeat;
static bool art_pending, install_check_pending;
static bool pick_art_pending;
static uint32_t pick_art_next_at;
static PickArt pick_art;
enum { PICK_CACHE_LIMIT = 24 };
typedef struct {
    int row;
    char id[65];
    unsigned char *png;
    size_t size;
    bool pending;
} PickImage;
static PickImage pick_images[PICK_CACHE_LIMIT];
static unsigned pick_image_count;
static bool pick_art_preloaded;
static uint32_t game_drives;
static bool game_drives_checked;
static bool picks_visible;
static uint32_t picks_checked_at;
static struct {
    pthread_mutex_t mutex;
    Server paired;
    Response response;
    int state;
    bool linked;
} picks_probe = {.mutex = PTHREAD_MUTEX_INITIALIZER};
static const char *install_destination;
static char install_progress_title[64];
static UiProgress work;
static Blit menu_blit;
static char clock_text[16];
static const char *pc_link;
static const Row *now_playing;
static int playback_step;
static int playback_seek;
static bool seekable;
static bool paused;
static char pending_update;
static Xbox360Update available_update;
static bool update_checked;
static struct {
    pthread_mutex_t mutex;
    Xbox360Update result;
    int state;
    bool ok;
    uint32_t deadline, next;
} update_probe = {.mutex = PTHREAD_MUTEX_INITIALIZER};
static unsigned music_seconds, music_levels[TAPE_BANDS];

static void push_page(Action action, const char *title, const char *path, const char *context, UiArt art);
static bool regular_file(const char *path);
static bool choosing_offline(void);

static void message(const char *text)
{
    snprintf(status, sizeof(status), "%s", text);
}

static void save_options(void)
{
    if (!options_save(&options, OPTIONS_PATH))
        message("Settings could not be saved. Check free space in Retro's folder.");
}

static void update_ftp(void)
{
    if (!options.ftp_enabled) {
        ftp_stop();
        ftp_status = "Off";
        return;
    }
    char address[16];
    uint32_t unused;
    if (!local_network_address(address, &unused)) {
        ftp_stop();
        ftp_status = "Waiting for network";
        return;
    }
    if (ftp_running() && !strcmp(address, ftp_address)) {
        ftp_status = "On";
        return;
    }
    ftp_stop();
    uint16_t port = FTP_PORT;
    if (!ftp_start(address, htonl(0xffffff00u), &port)) {
        ftp_status = ftp_error();
        return;
    }
    snprintf(ftp_address, sizeof(ftp_address), "%s", address);
    snprintf(ftp_endpoint, sizeof(ftp_endpoint), "%s:%u", address, port);
    ftp_status = "On";
}

static bool open_display(void)
{
    if (!NT_SUCCESS(xsdk_gpu_open())) {
        xsdk_log_write("Tater Tube Retro: could not open the GPU");
        return false;
    }
    XsdkDisplayMode mode = options.display ? XSDK_DISPLAY_KERNEL : XSDK_DISPLAY_720P;
    if (!NT_SUCCESS(xsdk_present_open(mode, 3, 1, &width, &height))) {
        xsdk_log_write("Tater Tube Retro: could not open the display");
        xsdk_gpu_close();
        return false;
    }
    if (!blit_open(&menu_blit, UI_WIDTH, UI_HEIGHT, true)) {
        xsdk_log_write("Tater Tube Retro: could not open the menu renderer");
        blit_close(&menu_blit);
        xsdk_present_close();
        xsdk_gpu_close();
        return false;
    }
    display_ready = true;
    return true;
}


static void close_display(void)
{
    if (!display_ready)
        return;
    blit_close(&menu_blit);
    xsdk_present_close();
    xsdk_gpu_close();
    display_ready = false;
}

static uint32_t pressed_buttons(void)
{
    const uint32_t dir = INPUT_GAMEPAD_DPAD_UP | INPUT_GAMEPAD_DPAD_DOWN |
                         INPUT_GAMEPAD_DPAD_LEFT | INPUT_GAMEPAD_DPAD_RIGHT;
    INPUT_STATE input = {0};
    XamInputGetState(0, 0, &input);
    uint32_t buttons = input.gamepad.buttons;
    if (!(buttons & dir)) {
        if (input.gamepad.thumb_ly > 16000)
            buttons |= INPUT_GAMEPAD_DPAD_UP;
        else if (input.gamepad.thumb_ly < -16000)
            buttons |= INPUT_GAMEPAD_DPAD_DOWN;
        else if (input.gamepad.thumb_lx > 16000)
            buttons |= INPUT_GAMEPAD_DPAD_RIGHT;
        else if (input.gamepad.thumb_lx < -16000)
            buttons |= INPUT_GAMEPAD_DPAD_LEFT;
    }
    bool left = input.gamepad.left_trigger >= TRIGGER_THRESHOLD;
    bool right = input.gamepad.right_trigger >= TRIGGER_THRESHOLD;
    uint32_t trigger = left == right ? 0 : left ? FAST_PAGE_UP : FAST_PAGE_DOWN;
    buttons |= trigger;
    uint32_t pressed = buttons & ~last_buttons;
    uint32_t direction = trigger ? trigger : buttons & dir;
    if (menu_repeat(&navigation_repeat, direction, SDL_GetTicks(),
                    trigger ? FAST_PAGE_DELAY_MS : 350, trigger ? FAST_PAGE_REPEAT_MS : 125))
        pressed |= direction;
    last_buttons = buttons;
    return xsdk_system_ui_open() ? 0 : pressed;
}

static bool keep_working(size_t received, size_t total)
{
    (void)received;
    (void)total;
    if (pressed_buttons() & (INPUT_GAMEPAD_B | INPUT_GAMEPAD_BACK))
        canceled = true;
    return !canceled;
}

static bool update_clock(void)
{
    time_t now = time(NULL);
    static time_t minute = (time_t)-1;
    if (now < 0 || now / 60 == minute)
        return false;
    minute = now / 60;
    struct tm *local = localtime(&now);
    if (!local)
        return false;
    strftime(clock_text, sizeof(clock_text), "%I:%M %p", local);
    if (clock_text[0] == '0')
        memmove(clock_text, clock_text + 1, strlen(clock_text));
    return true;
}

static const char *keyboard_keys(void)
{
    if (editing == EDIT_SEARCH)
        return "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 '-.";
    return editing == EDIT_ADDRESS ? "123456789.0:" : "1234567890";
}

static int keyboard_columns(void)
{
    return editing == EDIT_SEARCH ? 10 : 3;
}

static const unsigned home_masks[] = {
    HIDE_PICKS, HIDE_TUBE, HIDE_AIR, HIDE_PUBLIC, HIDE_MUSIC, HIDE_GAMES, HIDE_PC_LINK
};

static int home_count(void)
{
    int visible = 0;
    for (unsigned i = 0; i < ARRAY_COUNT(home_rows); ++i) {
        if ((options.hidden & home_masks[i]) ||
            (i == 0 && !picks_visible))
            continue;
        visible_home[visible] = home_rows[i];
        if (i == 0)
            visible_home[visible].link = picks_url;
        visible_home_art[visible++] = home_art[i];
    }
    if (home_selection >= visible)
        home_selection = visible ? visible - 1 : 0;
    return visible;
}

static void *check_picks_link(void *unused)
{
    (void)unused;
    bool linked = server_tater_linked(&picks_probe.response, picks_probe.paired.address,
                                      picks_probe.paired.token, NULL);
    pthread_mutex_lock(&picks_probe.mutex);
    picks_probe.linked = linked;
    picks_probe.state = 2;
    pthread_mutex_unlock(&picks_probe.mutex);
    return NULL;
}

static void refresh_picks_visibility(void)
{
    if (!server.token[0]) {
        picks_visible = false;
        return;
    }
    SDL_strlcpy(picks_url, PICKS_URL, sizeof(picks_url));
    if (emulator_installed(&xbox_emulators[0])) {
        for (unsigned i = 0; i < XBOX_EMULATOR_COUNT; ++i) {
            if (strlen(picks_url) + strlen(xbox_emulators[i].id) + 2 > sizeof(picks_url))
                break;
            strcat(picks_url, ",");
            strcat(picks_url, xbox_emulators[i].id);
        }
    }
    pthread_mutex_lock(&picks_probe.mutex);
    if (picks_probe.state) {
        pthread_mutex_unlock(&picks_probe.mutex);
        return;
    }
    picks_probe.paired = server;
    picks_probe.state = 1;
    pthread_mutex_unlock(&picks_probe.mutex);
    pthread_t thread;
    if (pthread_create(&thread, NULL, check_picks_link, NULL)) {
        pthread_mutex_lock(&picks_probe.mutex);
        picks_probe.state = 0;
        pthread_mutex_unlock(&picks_probe.mutex);
        return;
    }
    (void)pthread_detach(thread);
    picks_checked_at = SDL_GetTicks() ? SDL_GetTicks() : 1;
}

static bool finish_picks_visibility(void)
{
    pthread_mutex_lock(&picks_probe.mutex);
    bool done = picks_probe.state == 2;
    bool linked = picks_probe.linked;
    Server paired = picks_probe.paired;
    if (done)
        picks_probe.state = 0;
    pthread_mutex_unlock(&picks_probe.mutex);
    if (!done)
        return false;
    if (strcmp(paired.address, server.address) || strcmp(paired.token, server.token)) {
        picks_checked_at = 0;
        return false;
    }
    bool changed = picks_visible != linked;
    picks_visible = linked;
    return changed;
}

static bool update_probe_progress(size_t received, size_t total)
{
    (void)received;
    (void)total;
    return (int32_t)(SDL_GetTicks() - update_probe.deadline) < 0;
}

static void *check_update_worker(void *unused)
{
    (void)unused;
    Xbox360Update result;
    bool ok = !xbox360_check_update(&result, update_probe_progress);
    pthread_mutex_lock(&update_probe.mutex);
    update_probe.result = result;
    update_probe.ok = ok;
    update_probe.state = 2;
    pthread_mutex_unlock(&update_probe.mutex);
    return NULL;
}

static bool finish_update_check(uint32_t now)
{
    pthread_mutex_lock(&update_probe.mutex);
    bool done = update_probe.state == 2;
    bool ok = update_probe.ok;
    if (done) {
        if (ok) {
            available_update = update_probe.result;
            update_checked = true;
        }
        update_probe.next = now + (ok ? 6u * 60u * 60u * 1000u : 15u * 60u * 1000u);
        update_probe.state = 0;
    }
    pthread_mutex_unlock(&update_probe.mutex);
    if (done)
        xsdk_log_write("Background GitHub check: %s", ok ?
                       (xbox360_update_newer(available_update.version, XBOX360_VERSION) ?
                        "new release available" : "up to date") : "unavailable");
    return done && ok;
}

static bool update_check_running(void)
{
    pthread_mutex_lock(&update_probe.mutex);
    bool running = update_probe.state == 1;
    pthread_mutex_unlock(&update_probe.mutex);
    return running;
}

static void start_update_check(uint32_t now)
{
    pthread_mutex_lock(&update_probe.mutex);
    if (update_probe.state || (int32_t)(now - update_probe.next) < 0) {
        pthread_mutex_unlock(&update_probe.mutex);
        return;
    }
    update_probe.deadline = now + 15000;
    update_probe.state = 1;
    pthread_mutex_unlock(&update_probe.mutex);
    pthread_t thread;
    if (pthread_create(&thread, NULL, check_update_worker, NULL)) {
        pthread_mutex_lock(&update_probe.mutex);
        update_probe.state = 0;
        update_probe.next = now + 15u * 60u * 1000u;
        pthread_mutex_unlock(&update_probe.mutex);
        return;
    }
    (void)pthread_detach(thread);
}

static void option_row(const char *title, Action action, const char *detail, unsigned number)
{
    option_rows[option_count++] = (Row){.title = title, .action = action, .detail = detail, .number = number};
}

static const char *option_heading(void)
{
    switch (menu) {
    case MENU_FEATURES: return "Features";
    case MENU_COLORS: return "Highlight Color";
    case MENU_SOUNDS: return "Menu Sounds";
    case MENU_DISPLAY: return "Display";
    case MENU_INSTALL_DRIVE: return "Install Drive";
    case MENU_FTP: return "FTP File Transfer";
    case MENU_UPDATES: return "Software Update";
    case MENU_CONTROLS: return "Controls";
    case MENU_FORGET_SERVER: return "Forget Server";
    case MENU_UPDATE_CONFIRM: return pending_update == 'R' ? "Restore Build" :
                                     pending_update == 'G' ? "Install Update" : "Install Test Build";
    default: return "Settings";
    }
}

static void fill_options(void)
{
    option_count = 0;
    switch (menu) {
    case MENU_SETTINGS:
        for (unsigned i = 0; i < ARRAY_COUNT(settings_rows); ++i) {
            option_rows[option_count++] = settings_rows[i];
            switch (option_rows[i].action) {
            case PAIR: option_rows[i].detail = server.token[0] ? "Paired" : "Pair a server"; break;
            case FTP_SETTINGS: option_rows[i].detail = ftp_status; break;
            case UPDATE_SETTINGS: option_rows[i].detail = XBOX360_VERSION; break;
            case THEME: option_rows[i].detail = option_colors[options.color]; break;
            case SOUNDS: option_rows[i].detail = option_sounds[options.sound]; break;
            case DISPLAY_SETTINGS: option_rows[i].detail = option_displays[options.display]; break;
            case INSTALL_DRIVE_SETTINGS: option_rows[i].detail = options.install_drive ?
                god_drives[options.install_drive - 1].label : "Automatic"; break;
            case TATER_GUIDE_TOGGLE: option_rows[i].detail = options.guide_enabled ? "On" : "Off"; break;
            default: break;
            }
        }
        break;
    case MENU_FEATURES:
        for (unsigned i = 0; i < ARRAY_COUNT(home_rows); ++i)
            option_row(home_rows[i].title, TOGGLE, options.hidden & home_masks[i] ? "Off" : "On", home_masks[i]);
        break;
    case MENU_COLORS:
        for (unsigned i = 0; i < COLOR_COUNT; ++i)
            option_row(option_colors[i], COLOR, options.color == i ? "Selected" : "", i);
        break;
    case MENU_SOUNDS:
        for (unsigned i = 0; i < SOUND_COUNT; ++i)
            option_row(option_sounds[i], SOUND, options.sound == i ? "Selected" : "", i);
        break;
    case MENU_DISPLAY:
        for (unsigned i = 0; i < DISPLAY_COUNT; ++i)
            option_row(option_displays[i], DISPLAY_SELECT, options.display == i ? "Selected" : "", i);
        break;
    case MENU_INSTALL_DRIVE:
        option_row("Automatic", INSTALL_DRIVE_SELECT,
                   options.install_drive == 0 ? "Selected" : "", 0);
        for (unsigned i = 0; i < GOD_DRIVE_COUNT; ++i)
            option_row(god_drives[i].label, INSTALL_DRIVE_SELECT,
                       options.install_drive == i + 1 ? "Selected" : "", i + 1);
        break;
    case MENU_FTP:
        option_row(options.ftp_enabled ? "Disable FTP" : "Enable FTP", FTP_TOGGLE, ftp_status, 0);
        if (ftp_running()) {
            option_row("Xbox 360 address", FTP_DETAIL, ftp_endpoint, 0);
            option_row("Username", FTP_DETAIL, FTP_USERNAME, 0);
            option_row("Password", FTP_DETAIL, FTP_PASSWORD, 0);
            option_row("Shared drives", FTP_DETAIL, "Retro, Hdd1 and mounted USB drives", 0);
        }
        break;
    case MENU_UPDATES:
        option_row("Installed version", FTP_DETAIL, XBOX360_VERSION, 0);
        option_row("Check GitHub for updates", UPDATE_CHECK,
                   update_checked ? "Checked" : "Download the latest release details.", 0);
        if (update_checked && xbox360_update_newer(available_update.version, XBOX360_VERSION)) {
            static char update_label[64];
            snprintf(update_label, sizeof(update_label), "Install version %s", available_update.version);
            option_row(update_label, UPDATE_INSTALL, "Download, verify and restart Retro.", 0);
        }
        option_row("Install uploaded test build", UPDATE_TEST,
                   "Upload default-test.xex into Retro's folder, then select this.", 0);
        if (regular_file("game:/default-backup.xex"))
            option_row("Restore previous build", UPDATE_RESTORE,
                       "Restore the build saved before the last test install.", 0);
        break;
    case MENU_CONTROLS:
        option_row("Move", INFO, "D-pad or left stick", 0);
        option_row("Page through lists", INFO, "Left / right or LB / RB", 0);
        option_row("Fast page", INFO, "Hold LT / RT", 0);
        option_row("Select / pause", INFO, "A", 0);
        option_row("Back / stop", INFO, "B", 0);
        option_row("Refresh / Game Center", INFO, "X", 0);
        option_row("Open Settings", INFO, "B from Home", 0);
        break;
    case MENU_FORGET_SERVER:
        option_row("Forget this server", UNPAIR, "Remove this Xbox 360's saved pairing.", 0);
        option_row("Cancel", SKIP, "Keep this server paired.", 0);
        break;
    case MENU_UPDATE_CONFIRM:
        option_row(pending_update == 'R' ? "Restore and restart" : "Install and restart",
                   UPDATE_INSTALL, "Retro will restart after the files are switched.", 0);
        option_row("Cancel", SKIP, "Keep the current build.", 0);
        break;
    default:
        break;
    }
}

static void settings_view(UiView *view)
{
    fill_options();
    int *selected = menu == MENU_SETTINGS ? &settings_selection : &option_selection;
    int *scroll = menu == MENU_SETTINGS ? &settings_scroll : &option_scroll;
    if (*selected >= option_count)
        *selected = option_count ? option_count - 1 : 0;
    if (*selected < *scroll)
        *scroll = *selected;
    if (*selected >= *scroll + UI_ROWS)
        *scroll = *selected - UI_ROWS + 1;
    view->heading = option_heading();
    view->library = view->section_panel = true;
    view->action = menu == MENU_CONTROLS || menu == MENU_UPDATES ? NULL : "Select";
    view->list = option_rows;
    view->count = option_count;
    view->selected = *selected;
    view->scroll = *scroll;
    const Row *row = option_count ? &option_rows[*selected] : NULL;
    UiArt art = menu == MENU_FEATURES ? home_art[*selected] :
                menu == MENU_FTP || menu == MENU_DISPLAY ? UI_ART_LOCAL : UI_ART_PC;
    view->panel = (UiPanel){row ? row->title : NULL, row ? row->detail : NULL, art};
}

static bool draw_menu(bool dirty)
{
    if (!dirty)
        return blit_present(&menu_blit, width, height, NULL);

    UiView view = {.action = "Open", .back = "Back", .notice = status,
                   .update_available = update_checked &&
                       xbox360_update_newer(available_update.version, XBOX360_VERSION)};
    Row pair_rows[] = {
        {.title = "Server address", .action = ENTER_HOST},
        {.title = "Pairing code", .action = ENTER_PIN},
        {.title = "Pair this Xbox 360", .action = CONNECT},
        {.title = "Forget this server", .action = UNPAIR},
    };
    Row offline_rows[] = {setup, home_rows[ARRAY_COUNT(home_rows) - 1]};
    char masked[sizeof(pin)] = "";
    if (depth) {
        const Page *page = &pages[depth - 1];
        const Row *row = count ? &rows[page->selected] : NULL;
        view.heading = page->title;
        view.library = true;
        view.list = rows;
        view.count = count;
        view.selected = page->selected;
        view.scroll = page->scroll;
        if (page->action == PICKS) {
            view.picks = true;
            view.pick_watch = page->pick_watch;
            view.pick_play = page->pick_play;
            view.shortcut = "Listen";
        }
        if (!row)
            view.action = NULL;
        else if (row->action == MOVIE)
            view.action = row->number ? "Resume" : "Play";
        else if (row->action == SONG || row->action == CLIP)
            view.action = "Play";
        else if (row->action == XBOX360_INSTALL || row->action == XBOX360_ARCADE_INSTALL || row->action == ROM)
            view.action = row->install_checked ? ui_install_action(row) : "Check Install";
        else if (row->action == XBOX360_LOCAL)
            view.action = "Play";
        else if (row->action == FILE_DELETE)
            view.action = "Delete";
        else if (row->action == FILE_COPY)
            view.action = "Copy";
        else if (row->action == FILE_ITEM)
            view.action = "Actions";
        else if (row->action == FILE_LAUNCH)
            view.action = page->action == FILE_ACTIONS ? "Launch" : "Actions";
        else if (row->action == LIVE)
            view.action = "Tune in";
        view.shortcut = page->action == OFFLINE_SYNC ? "Clear offline data" :
                        page->action == PICKS ? "Listen" :
                        page->action == FILE_BROWSER ? (file_clipboard[0] ? "Paste" : "Refresh") :
                        page->action == STREAM_FILES || page->action == FILE_ACTIONS ||
                        page->action == FILE_DELETE ? NULL : "Refresh";
        view.extra = choosing_offline() && page->action != OFFLINE_CLEAR ? "Sync selected" :
                     page->action == FILE_BROWSER && row && row->action == FILE_FOLDER
                     ? "Folder Actions" : NULL;
        view.panel = (UiPanel){.title = row ? row->title : NULL, .detail = row ? row->detail : NULL,
                              .art = page->art};
    } else if (menu == MENU_PAIR) {
        view.heading = "Tater Tube Server";
        view.section_panel = true;
        view.action = "Select";
        view.list = pair_rows;
        view.count = server.token[0] ? ARRAY_COUNT(pair_rows) : ARRAY_COUNT(pair_rows) - 1;
        view.selected = pair_selection;
        view.panel = (UiPanel){pair_rows[pair_selection].title,
            pair_selection == 0 ? (address[0] ? address : "Enter the server IPv4 address and port.") :
            pair_selection == 1 && pin[0] ? "Six-digit code entered." :
            pair_selection == 3 ? "Remove the saved player token from this Xbox 360." :
            "Create a six-digit code in Players on your Tater Tube Server.", UI_ART_PC};
    } else if (menu == MENU_SETTINGS || menu > MENU_PAIR) {
        settings_view(&view);
    } else if (menu == MENU_TUBE) {
        view.heading = "The Tube";
        view.list = tube_rows;
        view.count = ARRAY_COUNT(tube_rows);
        view.selected = tube_selection;
        view.panel = (UiPanel){tube_rows[tube_selection].title, tube_rows[tube_selection].detail, UI_ART_TUBE};
    } else {
        view.back = "Settings";
        view.section_panel = true;
        if (!server.token[0]) {
            view.list = offline_rows;
            view.count = options.hidden & HIDE_PC_LINK ? 1 : 2;
            if (unpaired_selection >= view.count)
                unpaired_selection = 0;
            view.selected = unpaired_selection;
            view.panel = unpaired_selection ?
                         (UiPanel){offline_rows[1].title, offline_rows[1].detail, UI_ART_PC} :
                         (UiPanel){setup.title, "Connect to your library to watch and play.", UI_ART_PC};
        } else {
            view.count = home_count();
            view.list = visible_home;
            view.selected = home_selection;
            view.shortcut = "Games";
            if (view.count) {
                const Row *row = &visible_home[home_selection];
                view.panel = (UiPanel){row->title, row->detail, visible_home_art[home_selection]};
                if (row->action == TUBE)
                    view.panel = (UiPanel){"Movies & TV", "Browse your library or tune in to Tube TV.", UI_ART_TUBE};
            } else {
                view.panel = (UiPanel){"No sections selected", "Press B to turn on features in Settings.", UI_ART_PC};
            }
        }
    }
    if (editing != EDIT_NONE) {
        if (editing == EDIT_PIN)
            memset(masked, '*', strlen(edit));
        view.heading = editing == EDIT_SEARCH ? "Search Stream" : editing == EDIT_ADDRESS
                       ? "Server IP and port" : "Six-digit pairing code";
        view.keys = keyboard_keys();
        view.entry = editing == EDIT_PIN ? masked : edit;
        view.key_selection = key_selection;
        view.key_columns = keyboard_columns();
        view.action = "Type";
        view.shortcut = "Erase";
        view.back = "Cancel";
        view.library = false;
    }
    return blit_present(&menu_blit, width, height, ui_draw(&view, NULL, clock_text));
}

static void draw_work(void)
{
    work.pulse = last_work_frame / 100;
    UiView view = {.update_available = update_checked &&
                   xbox360_update_newer(available_update.version, XBOX360_VERSION)};
    blit_present(&menu_blit, width, height, ui_draw(&view, &work, clock_text));
}

static void begin_work(const char *title, const char *detail, bool cancel)
{
    work = (UiProgress){.title = title, .detail = detail, .cancel = cancel};
    last_work_frame = SDL_GetTicks();
    canceled = false;
    draw_work();
}

static void show_game_launch(const char *title, const char *kind, const char *detail)
{
    if (blit_present(&menu_blit, width, height,
                     ui_launch(title, detail, kind, SDL_GetTicks() / 100))) {
        const struct timespec pause = {.tv_sec = 0, .tv_nsec = 250000000L};
        nanosleep(&pause, NULL);
    }
}

static bool work_progress(size_t received, size_t total)
{
    if (!keep_working(received, total))
        return false;
    uint32_t now = SDL_GetTicks();
    if (now - last_work_frame >= 100) {
        last_work_frame = now;
        draw_work();
    }
    return true;
}

static bool game_progress(uint64_t received, uint64_t total)
{
    work.received = received;
    work.total = total;
    if (total && work.title != install_progress_title) {
        snprintf(install_progress_title, sizeof(install_progress_title), "Downloading to %s", install_destination);
        work.title = install_progress_title;
    }
    return work_progress(0, 0);
}

static bool update_progress(size_t received, size_t total)
{
    work.received = received;
    work.total = total;
    return work_progress(received, total);
}

static void report_rom_launch(const char *id)
{
    if (!server.token[0] || !token_valid(id))
        return;
    char event[190];
    snprintf(event, sizeof(event),
             "[{\"id\":\"x360-rom-%u-%u\",\"game\":\"%s\"}]",
             (unsigned)time(NULL), SDL_GetTicks(), id);
    (void)post_wait(&response, server.address, server.token,
                    "/api/v1/player/games/activity", event, 1000, NULL);
    disconnect(&response);
}

static void launch_rom(Row *row)
{
    const Download *rom = (const Download *)(const void *)row->link;
    char launch_data[512];
    begin_work(row->installed ? "Starting ROM" : "Downloading ROM", row->title, true);
    const char *error = salvia_prepare(&server, &response, rom, row->number,
                                       work_progress, launch_data);
    if (error) {
        if (canceled)
            message("ROM download canceled. Select it again to retry.");
        else
            message(error);
        return;
    }
    row->installed = row->install_checked = true;
    guide_library_start();
    guide_library_record('R', row->title, launch_data);
    report_rom_launch(rom->id);
    menu_sound_stop();
    show_game_launch(row->title, "ROM", "Starting emulator...");
    close_display();
    salvia_mark_played(launch_data);
    xsdk_launch(salvia_executable(), launch_data, strlen(launch_data) + 1);
    if (open_display())
        message("Salvia could not start this ROM.");
}

static void launch_game(const char *package, const char *title)
{
    guide_library_record(strstr(package, "/000D0000/") ? 'A' : 'G', title, package);
    menu_sound_stop();
    show_game_launch(title, strstr(package, "/000D0000/") ? "ARCADE GAME" : "XBOX 360 GAME",
                     "Starting your game...");
    close_display();
    uint32_t result = god_launch(package);
    xsdk_log_write("Xbox 360 Games: package launch returned 0x%08X", (unsigned)result);
    if (open_display())
        snprintf(status, sizeof(status), "Game launch returned 0x%08X. Press Back to try Aurora.", (unsigned)result);
}

static void launch_indie(const char *package, const char *title)
{
    guide_library_record('I', title, package);
    menu_sound_stop();
    show_game_launch(title, "INDIE GAME", "Starting your game...");
    close_display();
    const char *error = xna_launch(package);
    xsdk_log_write("Indie Games: launch failed: %s", error);
    if (open_display())
        message(error);
}

static void open_pairing(void)
{
    menu = MENU_PAIR;
    pair_selection = 0;
    snprintf(address, sizeof(address), "%s", server.address);
    pin[0] = '\0';
}

static void keyboard_input(uint32_t pressed)
{
    const char *keys = keyboard_keys();
    int key_count = (int)strlen(keys);
    int columns = keyboard_columns();
    size_t length = strlen(edit);
    if (pressed & INPUT_GAMEPAD_B) {
        editing = EDIT_NONE;
    } else if (pressed & INPUT_GAMEPAD_START) {
        if (editing == EDIT_SEARCH) {
            char escaped[256], path[320];
            const char *query = edit + strspn(edit, " ");
            if (strlen(query) < 3 || !encode_query(escaped, sizeof(escaped), query)) {
                message("Enter a title with at least three characters.");
                return;
            }
            snprintf(path, sizeof(path), "/api/tater/usenet/search?q=%s", escaped);
            editing = EDIT_NONE;
            push_page(STREAM_ITEMS, "Search results", path, "", UI_ART_TUBE);
            return;
        }
        if (editing == EDIT_ADDRESS && !address_valid(edit)) {
            message("Use an IPv4 address and port, for example 192.168.1.20:4229.");
            return;
        }
        if (editing == EDIT_PIN && length != 6) {
            message("Enter all six digits from the server.");
            return;
        }
        if (editing == EDIT_ADDRESS) {
            if (strcmp(edit, address))
                pin[0] = '\0';
            memcpy(address, edit, length + 1);
            pair_selection = 1;
        } else {
            memcpy(pin, edit, sizeof(pin));
            pair_selection = 2;
        }
        editing = EDIT_NONE;
    } else if (pressed & INPUT_GAMEPAD_X) {
        if (length)
            edit[length - 1] = '\0';
    } else if (pressed & INPUT_GAMEPAD_A) {
        size_t limit = editing == EDIT_SEARCH ? sizeof(edit) - 1 :
                       editing == EDIT_ADDRESS ? sizeof(address) - 1 : sizeof(pin) - 1;
        if (length < limit) {
            edit[length] = keys[key_selection];
            edit[length + 1] = '\0';
        }
    } else if ((pressed & INPUT_GAMEPAD_DPAD_LEFT) && key_selection % columns != 0) {
        --key_selection;
    } else if ((pressed & INPUT_GAMEPAD_DPAD_RIGHT) && key_selection % columns != columns - 1 &&
               key_selection + 1 < key_count) {
        ++key_selection;
    } else if ((pressed & INPUT_GAMEPAD_DPAD_UP) && key_selection >= columns) {
        key_selection -= columns;
    } else if ((pressed & INPUT_GAMEPAD_DPAD_DOWN) && key_selection + columns < key_count) {
        key_selection += columns;
    }
}

static bool move_selection(uint32_t pressed, int *selected, int items, int page)
{
    int next = *selected;
    if (pressed & FAST_PAGE_UP)
        next -= page;
    else if (pressed & FAST_PAGE_DOWN)
        next += page;
    else if (pressed & INPUT_GAMEPAD_DPAD_UP)
        --next;
    else if (pressed & INPUT_GAMEPAD_DPAD_DOWN)
        ++next;
    else if (pressed & (INPUT_GAMEPAD_DPAD_LEFT | INPUT_GAMEPAD_LEFT_SHOULDER))
        next -= page;
    else if (pressed & (INPUT_GAMEPAD_DPAD_RIGHT | INPUT_GAMEPAD_RIGHT_SHOULDER))
        next += page;
    if (next >= items)
        next = items - 1;
    if (next < 0)
        next = 0;
    bool changed = next != *selected;
    *selected = next;
    return changed;
}

static void pair_input(uint32_t pressed)
{
    if (editing != EDIT_NONE) {
        keyboard_input(pressed);
    } else if (pressed & INPUT_GAMEPAD_B) {
        menu = server.token[0] ? MENU_SETTINGS : MENU_HOME;
        memset(pin, 0, sizeof(pin));
    } else if (pressed & INPUT_GAMEPAD_A) {
        if (pair_selection == 3 && server.token[0]) {
            menu = MENU_FORGET_SERVER;
            option_selection = option_scroll = 0;
            return;
        }
        if (pair_selection < 2) {
            editing = pair_selection == 0 ? EDIT_ADDRESS : EDIT_PIN;
            snprintf(edit, sizeof(edit), "%s", editing == EDIT_ADDRESS ? address : pin);
            key_selection = 0;
            return;
        }
        begin_work("Pairing with Tater Tube Server", NULL, true);
        bool paired = server_pair(&server, &response, address, pin, work_progress);
        memset(pin, 0, sizeof(pin));
        memset(edit, 0, sizeof(edit));
        if (!paired) {
            if (!canceled)
                message(response.error);
            pair_selection = 1;
            return;
        }
        menu = MENU_HOME;
        home_selection = 0;
        bool saved = server_save(&server, SETTINGS_PATH);
        refresh_picks_visibility();
        message(saved ? "Paired with Tater Tube Server."
                      : "Paired for this session. Settings could not be saved.");
        if (saved && options.guide_enabled && regular_file("game:/retro-presence4.xex")) {
            unsigned result = activity_probe_load();
            xsdk_log_write("Retro presence plugin pairing load returned 0x%08X", result);
        }
    } else {
        move_selection(pressed, &pair_selection, server.token[0] ? 4 : 3, UI_ROWS);
    }
}

static void clear_pick_cache(void)
{
    for (unsigned i = 0; i < pick_image_count; ++i)
        free(pick_images[i].png);
    pick_image_count = 0;
    pick_art_preloaded = false;
}

static PickImage *pick_cache(int row, bool create)
{
    if (row < 0 || row >= count || !rows[row].pick_id)
        return NULL;
    for (unsigned i = 0; i < pick_image_count; ++i)
        if (pick_images[i].row == row) {
            if (!strcmp(pick_images[i].id, rows[row].pick_id))
                return &pick_images[i];
            if (!create)
                return NULL;
            free(pick_images[i].png);
            pick_images[i] = (PickImage){.row = row};
            SDL_strlcpy(pick_images[i].id, rows[row].pick_id, sizeof(pick_images[i].id));
            return &pick_images[i];
        }
    if (!create || pick_image_count == PICK_CACHE_LIMIT)
        return NULL;
    PickImage *entry = &pick_images[pick_image_count++];
    *entry = (PickImage){.row = row};
    SDL_strlcpy(entry->id, rows[row].pick_id, sizeof(entry->id));
    return entry;
}

static void show_cached_pick_art(const Page *page)
{
    const PickImage *watch = pick_cache(page->pick_watch, false);
    const PickImage *play = pick_cache(page->pick_play, false);
    ui_set_pick_art(false, watch ? watch->png : NULL, watch ? watch->size : 0);
    ui_set_pick_art(true, play ? play->png : NULL, play ? play->size : 0);
    bool need_watch = page->pick_watch >= 0 && (!watch || watch->pending);
    bool need_play = page->pick_play >= 0 && (!play || play->pending);
    pick_art_pending = picks_meta.batch_id[0] && (need_watch || need_play);
}

static void update_catalog_preview(void)
{
    ui_clear_cover();
    ui_clear_pick_art();
    art_pending = install_check_pending = false;
    pick_art_pending = false;
    if (depth && count) {
        const Page *page = &pages[depth - 1];
        for (int i = page->scroll; i < count && i < page->scroll + UI_ROWS; ++i) {
            Row *row = &rows[i];
            if (row->action == ROM && !row->install_checked) {
                row->installed = salvia_cached((const Download *)(const void *)row->link,
                                               row->number);
                row->install_checked = true;
            } else if (row->xbox360_install && !row->install_checked) {
                if (!game_drives_checked) {
                    game_drives = god_mounted_drives();
                    game_drives_checked = true;
                }
                row->installed = row->local_package || god_package_installed(row->xbox360_install, game_drives);
                row->install_checked = true;
            }
        }
        const Row *row = &rows[page->selected];
        art_pending = page->action != PICKS && *row->art;
        if (page->action == PICKS)
            show_cached_pick_art(page);
        install_check_pending = (row->action == XBOX360_INSTALL || row->action == XBOX360_ARCADE_INSTALL) &&
                                !row->install_checked;
    }
    art_since = SDL_GetTicks();
    pick_art_next_at = art_since + ART_SETTLE_MS;
}

static bool art_progress(size_t received, size_t total)
{
    (void)received;
    (void)total;
    queued_buttons |= pressed_buttons();
    return !queued_buttons && SDL_GetTicks() - art_since < ART_TIMEOUT_MS;
}

static bool load_cover(void)
{
    art_pending = false;
    art_since = SDL_GetTicks();
    const Row *row = &rows[pages[depth - 1].selected];
    size_t image_size;
    const unsigned char *image = server_cover(&server, &response, row->art, &image_size, art_progress);
    return !queued_buttons && image && ui_set_cover(image, image_size);
}

static bool append_pick_ids(char *body, size_t capacity, size_t *used, bool games,
                            int selected, unsigned limit)
{
    if (selected < 0)
        return true;
    unsigned added = 0;
    for (int pass = 0; pass < 2; ++pass) {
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
    }
    return true;
}

static void cache_pick_image(int row, const unsigned char *png, size_t size, bool pending)
{
    PickImage *entry = pick_cache(row, true);
    if (!entry)
        return;
    if (size && (!entry->png || entry->size != size || memcmp(entry->png, png, size))) {
        unsigned char *copy = malloc(size);
        if (copy) {
            memcpy(copy, png, size);
            free(entry->png);
            entry->png = copy;
            entry->size = size;
        }
    }
    entry->pending = !entry->png && pending;
}

static bool fetch_pick_art(int watch_row, int play_row)
{
    if (!depth || pages[depth - 1].action != PICKS)
        return false;
    char body[1800];
    int n = snprintf(body, sizeof(body),
                     "{\"profile_id\":\"household\",\"batch_id\":\"%s\",\"watch_ids\":[",
                     picks_meta.batch_id);
    if (n < 0 || (size_t)n >= sizeof(body))
        return false;
    size_t used = (size_t)n;
    if (!append_pick_ids(body, sizeof(body), &used, false, watch_row, 12))
        return false;
    n = snprintf(body + used, sizeof(body) - used, "],\"game_ids\":[");
    if (n < 0 || (size_t)n >= sizeof(body) - used)
        return false;
    used += (size_t)n;
    if (!append_pick_ids(body, sizeof(body), &used, true, play_row, 3))
        return false;
    n = snprintf(body + used, sizeof(body) - used, "],\"warm\":false}");
    if (n < 0 || (size_t)n >= sizeof(body) - used)
        return false;
    art_since = SDL_GetTicks();
    bool ok = post_wait(&response, server.address, server.token,
                        "/api/tater/retro/pick-art", body, 650, art_progress) &&
              read_pick_art(&response, &pick_art);
    disconnect(&response);
    if (!ok) {
        cache_pick_image(watch_row, NULL, 0, true);
        cache_pick_image(play_row, NULL, 0, true);
        return false;
    }
    if (!pick_art.enabled) {
        cache_pick_image(watch_row, NULL, 0, false);
        cache_pick_image(play_row, NULL, 0, false);
        return false;
    }
    cache_pick_image(watch_row, pick_art.watch, pick_art.watch_size, pick_art.pending);
    cache_pick_image(play_row, pick_art.play, pick_art.play_size, pick_art.pending);
    return pick_art.watch_size || pick_art.play_size;
}

static bool load_pick_art(void)
{
    pick_art_pending = false;
    const Page *page = &pages[depth - 1];
    bool changed = fetch_pick_art(page->pick_watch, page->pick_play);
    show_cached_pick_art(page);
    if (pick_art_pending)
        pick_art_next_at = SDL_GetTicks() + 4500;
    return changed;
}

static void preload_pick_art(void)
{
    if (pick_art_preloaded || !depth || pages[depth - 1].action != PICKS)
        return;
    pick_art_preloaded = true;
    int watch[12], play[12];
    unsigned watches = 0, games = 0;
    for (int i = 0; i < count; ++i) {
        if (!rows[i].pick_id)
            continue;
        if (rows[i].pick_game) {
            if (games < ARRAY_COUNT(play))
                play[games++] = i;
        } else if (watches < ARRAY_COUNT(watch))
            watch[watches++] = i;
    }
    unsigned pairs = watches > games ? watches : games;
    uint32_t started = SDL_GetTicks();
    for (unsigned i = 0; i < pairs && !queued_buttons && SDL_GetTicks() - started < 1800; ++i)
        fetch_pick_art(i < watches ? watch[i] : -1, i < games ? play[i] : -1);
    show_cached_pick_art(&pages[depth - 1]);
    if (pick_art_pending)
        pick_art_next_at = SDL_GetTicks() + 4500;
}

static void clamp_scroll(Page *page)
{
    int visible = UI_ROWS;
    if (page->scroll < 0)
        page->scroll = 0;
    if (page->selected < page->scroll)
        page->scroll = page->selected;
    if (page->selected >= page->scroll + visible)
        page->scroll = page->selected - visible + 1;
    int end = count > visible ? count - visible : 0;
    if (page->scroll > end)
        page->scroll = end;
}

static bool regular_file(const char *path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static void publish_guide_version(void)
{
    static const char record[] = "TTRV1 " XBOX360_VERSION "\n";
    FILE *file = fopen(GUIDE_VERSION_PATH, "wb");
    if (!file) {
        xsdk_log_write("Retro Guide: could not open installed-version record");
        return;
    }
    bool written = fwrite(record, 1, sizeof(record) - 1, file) == sizeof(record) - 1;
    if (fclose(file) || !written)
        xsdk_log_write("Retro Guide: could not save installed-version record");
}

static const char *find_pc_link(void)
{
    static const char *const paths[] = {"game:/pclink/default.xex", "hdd:/Apps/MoonX360/default.xex"};
    for (unsigned i = 0; i < ARRAY_COUNT(paths); ++i)
        if (regular_file(paths[i]))
            return paths[i];
    return NULL;
}

static void launch_app(const char *path, const char *title)
{
    if (!regular_file(path)) {
        message("The Xbox 360 app could not be found.");
        return;
    }
    menu_sound_stop();
    show_game_launch(title, "APP", "Opening your app...");
    close_display();
    xsdk_launch(path, NULL, 0);
    if (open_display())
        message("The Xbox 360 app could not be opened.");
}

static void open_pc_link(void)
{
    pc_link = find_pc_link();
    if (pc_link)
        launch_app(pc_link, "PC Link");
    else
        message("Install MoonX360 in Retro/pclink to use PC Link.");
}

static void launch_update(char operation)
{
    const char *source = operation == 'R' ? "game:/default-backup.xex" :
                         operation == 'G' ? "game:/default-update.xex" : "game:/default-test.xex";
    if (!regular_file("game:/retro-update.xex") || !regular_file(source) ||
        (operation == 'G' && !regular_file("game:/retro-presence4-update.xex"))) {
        message("The updater or selected build is missing from Retro's folder.");
        menu = MENU_UPDATES;
        return;
    }
    menu_sound_stop();
    ftp_stop();
    begin_work("Updating Retro", "Switching the Xbox 360 build and restarting.", false);
    close_display();
    xsdk_launch("game:/retro-update.xex", &operation, 1);
    if (open_display())
        message("Could not start the Xbox 360 updater.");
}

static int file_order(const void *a, const void *b)
{
    const Row *left = a, *right = b;
    bool folders_first = (left->action == FILE_FOLDER) != (right->action == FILE_FOLDER);
    return folders_first ? (left->action == FILE_FOLDER ? -1 : 1) : strcasecmp(left->title, right->title);
}

static void browse_files(const char *directory)
{
    reset_rows();
    if (!*directory) {
        static const struct {const char *name, *path;} drives[] = {
            {"Retro folder", "game:/"}, {"Hard drive", "hdd:/"}, {"USB 0", "usb0:/"},
            {"USB 1", "usb1:/"}, {"USB 2", "usb2:/"},
        };
        for (unsigned i = 0; i < ARRAY_COUNT(drives); ++i) {
            struct stat info;
            if (!stat(drives[i].path, &info) && S_ISDIR(info.st_mode))
                add(FILE_FOLDER, drives[i].name, drives[i].path, drives[i].path, "");
        }
        return;
    }
    DIR *dir = opendir(directory);
    if (!dir) {
        message("Could not open this folder.");
        return;
    }
    while (!canceled) {
        struct dirent *entry = readdir(dir);
        if (!entry)
            break;
        const char *name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..") || strpbrk(name, ":/\\"))
            continue;
        char path[URL_SIZE];
        int n = snprintf(path, sizeof(path), "%s%s%s", directory,
                         directory[strlen(directory) - 1] == '/' ? "" : "/", name);
        if (n < 0 || (size_t)n >= sizeof(path))
            continue;
        if (!work_progress(0, 0))
            break;
        struct stat info;
        if (stat(path, &info))
            continue;
        if (S_ISDIR(info.st_mode))
            add(FILE_FOLDER, name, path, "Folder", "");
        else if (S_ISREG(info.st_mode)) {
            const char *ext = strrchr(name, '.');
            bool xex = ext && !strcasecmp(ext, ".xex");
            char detail[48];
            snprintf(detail, sizeof(detail), "%llu KB", (unsigned long long)info.st_size / 1024);
            add(xex ? FILE_LAUNCH : FILE_ITEM, name, path, xex ? "Launch Xbox 360 executable" : detail, "");
        }
        if (count == MAX_ROWS || omitted)
            break;
    }
    closedir(dir);
    qsort(rows, (size_t)count, sizeof(*rows), file_order);
}

static void append_menu_row(const Row *row)
{
    add(row->action, row->title, row->link ? row->link : "",
        row->detail ? row->detail : "", "");
}

static bool choosing_offline(void)
{
    for (unsigned i = 0; i < depth; ++i)
        if (pages[i].action == OFFLINE_SYNC) return true;
    return false;
}

static int offline_rom_system(const char *launch)
{
    const char *folder = strstr(launch, "\\roms\\");
    if (!folder) folder = strstr(launch, "/roms/");
    if (!folder) return -1;
    folder += 6;
    for (unsigned i = 0; i < XBOX_EMULATOR_COUNT; ++i) {
        const size_t length = strlen(xbox_emulators[i].folder);
        if (!strncasecmp(folder, xbox_emulators[i].folder, length) &&
            (folder[length] == '\\' || folder[length] == '/')) return (int)i;
    }
    return -1;
}

static bool offline_rom_ready(const char *launch)
{
    if (!salvia_available()) return false;
    const char *game = strstr(launch, "|game:");
    if (!game) return false;
    char path[512];
    int used = snprintf(path, sizeof(path), "game:/salvia%s", game + 6);
    if (used <= 0 || (size_t)used >= sizeof(path)) return false;
    for (char *part = path; *part; ++part)
        if (*part == '\\') *part = '/';
    return regular_file(path);
}

static bool offline_guide_matches(char kind, const char *path, const char *context)
{
    if (!context || !*context) return true;
    if (!strcmp(context, "system:xbox360")) return kind == 'G';
    if (!strcmp(context, "system:arcade")) return kind == 'A';
    if (!strcmp(context, "system:indie")) return kind == 'I';
    if (strncmp(context, "system:", 7) || kind != 'R') return false;
    const int system = offline_rom_system(path);
    return system >= 0 && !strcmp(context + 7, xbox_emulators[system].id);
}

static void append_offline_installed(const char *context)
{
    FILE *file = fopen("game:/guide-library.bin", "rb");
    if (!file) return;
    GuideGameHeader header;
    if (fread(&header, sizeof(header), 1, file) != 1 ||
        memcmp(header.magic, "TTGLB2", 6) || header.count > GUIDE_GAME_LIMIT) {
        fclose(file);
        return;
    }
    for (uint32_t i = 0; i < header.count; ++i) {
        GuideGameRecord game;
        if (fread(&game, sizeof(game), 1, file) != 1) break;
        if (!memchr(game.title, 0, sizeof(game.title)) ||
            !memchr(game.path, 0, sizeof(game.path)) || !game.title[0] || !game.path[0] ||
            (game.kind != 'G' && game.kind != 'A' && game.kind != 'I' && game.kind != 'R')) continue;
        if (!offline_guide_matches(game.kind, game.path, context) ||
            (game.kind == 'R' ? !offline_rom_ready(game.path) : !regular_file(game.path))) continue;
        bool listed = false;
        for (int row = 0; row < count; ++row)
            if (rows[row].action == OFFLINE_PLAY && !strcmp(rows[row].link, game.path)) {
                listed = true;
                break;
            }
        if (listed) continue;
        Row *row = add(OFFLINE_INSTALLED, game.title, game.path,
                       game.kind == 'R' ? "Installed ROM" : "Installed game", "");
        if (row) row->number = (unsigned char)game.kind;
    }
    fclose(file);
}

static void load_page(bool refresh)
{
    Page *page = &pages[depth - 1];
    if (page->action == PICKS && refresh)
        clear_pick_cache();
    game_drives_checked = false;
    if (page->action == OFFLINE_SYNC) {
        reset_rows();
        (void)offline_load(OFFLINE_INDEX, &offline_items);
        add(MEDIA, "Movies", "/api/tater/usenet/items?category_id=local-discover%3Amovies&xbox_browse=1&full=1",
            "Choose movies to take offline.", "");
        add(MEDIA, "Series", "/api/tater/usenet/items?category_id=local-discover%3Aseries&xbox_browse=1&full=1",
            "Choose individual episodes.", "");
        add(GAMES, "Games", "", "Choose Xbox 360 games and ROMs.", "");
    } else if (page->action == OFFLINE_LIBRARY) {
        reset_rows();
        (void)offline_load(OFFLINE_INDEX, &offline_items);
        if (!page->context[0]) {
            bool videos = false, games = false;
            for (unsigned i = 0; i < offline_items.count; ++i) {
                const OfflineItem *item = &offline_items.items[i];
                if (item->type == 'M' && offline_media_ready(OFFLINE_MEDIA, item)) videos = true;
                else if (item->complete && item->metadata[0] &&
                         (item->type == 'R' ? offline_rom_ready(item->metadata) :
                                               regular_file(item->metadata))) games = true;
            }
            append_offline_installed(NULL);
            if (count) games = true;
            reset_rows();
            if (videos) add(OFFLINE_LIBRARY, "The Tube", "tube", "Downloaded movies and episodes", "");
            if (games) add(OFFLINE_LIBRARY, "Game Center", "games", "Games installed on this Xbox 360", "");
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
            bool native[3] = {false, false, false};
            bool systems[XBOX_EMULATOR_COUNT] = {false};
            for (unsigned i = 0; i < offline_items.count; ++i) {
                const OfflineItem *item = &offline_items.items[i];
                if (!item->complete || !item->metadata[0]) continue;
                if (item->type == 'G' && regular_file(item->metadata)) native[0] = true;
                else if (item->type == 'A' && regular_file(item->metadata)) native[1] = true;
                else if (item->type == 'R' && offline_rom_ready(item->metadata))
                    for (unsigned s = 0; s < XBOX_EMULATOR_COUNT; ++s)
                        if (!strcmp(item->system, xbox_emulators[s].id)) systems[s] = true;
            }
            append_offline_installed(NULL);
            for (int i = 0; i < count; ++i) {
                if (rows[i].number == 'G') native[0] = true;
                else if (rows[i].number == 'A') native[1] = true;
                else if (rows[i].number == 'I') native[2] = true;
                else if (rows[i].number == 'R') {
                    int system = offline_rom_system(rows[i].link);
                    if (system >= 0) systems[system] = true;
                }
            }
            reset_rows();
            if (native[0]) add(OFFLINE_LIBRARY, "Xbox 360 Games", "system:xbox360", "Installed games", "");
            if (native[1]) add(OFFLINE_LIBRARY, "Xbox Live Arcade", "system:arcade", "Installed Arcade games", "");
            if (native[2]) add(OFFLINE_LIBRARY, "Indie Games", "system:indie", "Installed Indie games", "");
            for (unsigned s = 0; s < XBOX_EMULATOR_COUNT; ++s)
                if (systems[s]) {
                    char key[64];
                    snprintf(key, sizeof(key), "system:%s", xbox_emulators[s].id);
                    add(OFFLINE_LIBRARY, xbox_emulators[s].title, key, "Installed ROMs", "");
                }
        } else if (!strncmp(page->context, "system:", 7)) {
            for (unsigned i = 0; i < offline_items.count; ++i) {
                const OfflineItem *item = &offline_items.items[i];
                if (!item->complete || !item->metadata[0] ||
                    (item->type == 'G' && strcmp(page->context, "system:xbox360")) ||
                    (item->type == 'A' && strcmp(page->context, "system:arcade")) ||
                    (item->type == 'R' && strcmp(item->system, page->context + 7)) ||
                    (item->type != 'G' && item->type != 'A' && item->type != 'R') ||
                    (item->type == 'R' ? !offline_rom_ready(item->metadata) :
                                          !regular_file(item->metadata))) continue;
                Row *row = add(OFFLINE_PLAY, item->title, item->metadata, "Play", "");
                if (row) row->number = i;
            }
            append_offline_installed(page->context);
        } else if (!strcmp(page->context, "movies") || !strcmp(page->context, "shows") ||
                   !strncmp(page->context, "show:", 5) || !strncmp(page->context, "season:", 7)) {
            const bool movie = !strcmp(page->context, "movies");
            const bool show_list = !strcmp(page->context, "shows");
            const bool season_list = !strncmp(page->context, "show:", 5);
            unsigned reference = 0;
            if (!movie && !show_list) {
                reference = (unsigned)strtoul(page->context + (season_list ? 5 : 7), NULL, 10);
                if (reference >= offline_items.count) return;
            }
            char wanted_show[128] = "", wanted_season[128] = "";
            if (!movie && !show_list) {
                offline_media_folder(&offline_items.items[reference], 1, wanted_show, sizeof(wanted_show));
                offline_media_folder(&offline_items.items[reference], 0, wanted_season, sizeof(wanted_season));
            }
            for (unsigned i = 0; i < offline_items.count; ++i) {
                const OfflineItem *item = &offline_items.items[i];
                if (!offline_media_ready(OFFLINE_MEDIA, item) ||
                    (movie && offline_media_kind(item, "episode")) ||
                    (!movie && !offline_media_kind(item, "episode"))) continue;
                char show[128] = "", season[128] = "";
                if (!movie) {
                    offline_media_folder(item, 1, show, sizeof(show));
                    offline_media_folder(item, 0, season, sizeof(season));
                    if (!show[0]) snprintf(show, sizeof(show), "Downloaded Episodes");
                    if (!season[0]) snprintf(season, sizeof(season), "Episodes");
                    if (!show_list && strcmp(show, wanted_show[0] ? wanted_show : "Downloaded Episodes")) continue;
                    if (!show_list && !season_list &&
                        strcmp(season, wanted_season[0] ? wanted_season : "Episodes")) continue;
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
                    Row *row = add(OFFLINE_PLAY, item->title, path, "Offline video", "");
                    if (row) { row->number = i; row->playstate = item->metadata; }
                }
            }
        }
        if (!count) add(INFO, "Nothing available offline", "", "Sync items or install games in Game Center.", "");
    } else if (page->action == OFFLINE_CLEAR) {
        reset_rows();
        add(OFFLINE_CLEAR, "Clear offline data", "", "Remove videos and selections. Games and saves stay installed.", "");
        add(SKIP, "Cancel", "", "Keep offline data.", "");
    } else if (page->action == GAMES || page->action == TUBE_TV) {
        reset_rows();
        if (page->action == GAMES) {
            append_menu_row(&xbox_games);
            append_menu_row(&arcade_games);
            append_menu_row(&indie_games);
            bool have_salvia = salvia_available();
            for (unsigned i = 0; i < XBOX_EMULATOR_COUNT; ++i) {
                if (have_salvia)
                    add(SYSTEM_LIST, xbox_emulators[i].title, xbox_emulators[i].id,
                        "ROMs from your server", "");
            }
        } else {
            for (unsigned i = 0; i < ARRAY_COUNT(tv_rows); ++i)
                append_menu_row(&tv_rows[i]);
        }
    } else {
        const char *title = page->action == STREAM_FILES ? "Preparing Stream" :
                            refresh ? "Refreshing library" : "Opening library";
        begin_work(title, page->title, true);
        if (page->action == XBOX360_INDIE) {
            reset_rows();
            game_drives = god_mounted_drives();
            game_drives_checked = true;
            content_append(page->action, game_drives);
        } else if (page->action == FILE_BROWSER) {
            browse_files(page->path);
        } else if (page->action == FILE_ACTIONS) {
            reset_rows();
            if (!file_folder(page->path)) {
                const char *ext = strrchr(page->path, '.');
                if (ext && !strcasecmp(ext, ".xex"))
                    add(FILE_LAUNCH, "Launch Xbox 360 app", page->path, "Start this executable.", "");
            }
            add(FILE_COPY, "Copy", page->path, "Paste this item into another folder.", "");
            add(FILE_DELETE, "Delete", page->path, "Remove this item from the drive.", "");
        } else if (page->action == FILE_DELETE) {
            reset_rows();
            add(FILE_DELETE, "Confirm delete", page->path,
                file_folder(page->path) ? "Delete this folder and all its contents." : "Delete this file.", "");
            add(SKIP, "Cancel", "", "Keep this item.", "");
        } else {
            char rom_path[URL_SIZE];
            const char *path = page->path;
            if (page->action == SYSTEM_LIST) {
                snprintf(rom_path, sizeof(rom_path), GAME_URL "?xbox_browse=1&system=%.64s",
                         page->context);
                path = rom_path;
            }
            bool ok = page->action == STREAM_FILES
                ? server_stream_files(&server, &response, page->title, page->path, work_progress)
                : server_browse_context(&server, &response, page->action == TV_MODE ? CHANNELS : page->action,
                                        path, page->context, refresh, work_progress);
            if (page->action == XBOX360_LIST || page->action == XBOX360_ARCADE) {
                game_drives = god_mounted_drives();
                game_drives_checked = true;
                content_append(page->action, game_drives);
            }
            if (!ok && !canceled) {
                if (response.status == 401 || response.status == 403)
                    message("Pair again in Settings > Tater Tube Server.");
                else if ((page->action == XBOX360_LIST || page->action == XBOX360_ARCADE) && response.status == 404)
                    message("Update Tater Tube Server to browse Xbox 360 games.");
                else if (page->action == AIR && response.status == 404)
                    message("Update Tater Tube Server for Over The Air.");
                else if (page->action == AIR && (response.status == 502 || response.status == 503))
                    message("Check Over The Air in Tater Tube Server settings.");
                else
                    message(response.error);
            }
        }
    }
    if (omitted && !*status)
        message("Some entries were too large to display.");
    if (page->action == PICKS) {
        page->pick_watch = page->pick_play = -1;
        for (int i = 0; i < count; ++i) {
            if (rows[i].pick_game) {
                if (page->pick_play < 0)
                    page->pick_play = i;
            } else if (page->pick_watch < 0)
                page->pick_watch = i;
        }
        page->selected = page->pick_watch >= 0 ? page->pick_watch : page->pick_play;
    }
    if (choosing_offline() && page->action != OFFLINE_SYNC)
        for (int i = 0; i < count; ++i)
            if (offline_selected(&offline_items, &rows[i]))
                rows[i].detail = "Selected for offline sync";
    move_selection(0, &page->selected, count, 0);
    clamp_scroll(page);
    update_catalog_preview();
}

static void push_page(Action action, const char *title, const char *path, const char *context, UiArt art)
{
    if (depth == PAGE_LIMIT) {
        message("This folder is too deeply nested.");
        return;
    }
    if (action == PICKS)
        clear_pick_cache();
    Page *page = &pages[depth++];
    *page = (Page){.action = action, .art = art};
    snprintf(page->title, sizeof(page->title), "%s", title);
    snprintf(page->path, sizeof(page->path), "%s", path ? path : "");
    snprintf(page->context, sizeof(page->context), "%s", context);
    load_page(false);
}

static void pop_page(void)
{
    if (pages[depth - 1].action == PICKS)
        clear_pick_cache();
    if (--depth)
        load_page(false);
    else
        update_catalog_preview();
}

static void sync_offline(void)
{
    unsigned chosen = 0;
    for (unsigned i = 0; i < offline_items.count; ++i)
        if (offline_chosen(&offline_items.items[i])) ++chosen;
    if (!chosen) { message("Choose movies, episodes or games first."); return; }
    if (!server.token[0]) { message("Pair Tater Tube Server before syncing."); return; }
    unsigned completed = 0;
    bool games_changed = false;
    const char *error = NULL;
    canceled = false;
    for (unsigned i = 0; i < offline_items.count && !canceled; ++i) {
        OfflineItem *item = &offline_items.items[i];
        if (!offline_chosen(item)) continue;
        begin_work("Syncing offline", item->title, true);
        if (item->type == 'M') {
            error = offline_download_video(server.address, server.token, "xbox360",
                                           OFFLINE_MEDIA, item, &response, work_progress,
                                           god_make_offline_space);
        } else {
            char url[256];
            Action action = item->type == 'A' ? XBOX360_ARCADE :
                            item->type == 'R' ? SYSTEM_LIST : XBOX360_LIST;
            if (item->type == 'R')
                snprintf(url, sizeof(url), GAME_URL "?xbox_browse=1&system=%.24s", item->system);
            else snprintf(url, sizeof(url), "%s", item->type == 'A' ?
                          "/api/v1/player/games/xbox360/arcade/catalog" :
                          "/api/v1/player/games/xbox360/catalog");
            if (!server_browse_context(&server, &response, action, url,
                                       item->type == 'R' ? item->system : "", true, work_progress)) {
                error = "Could not load a selected game from the server.";
                break;
            }
            Row *match = NULL;
            for (int row = 0; row < count; ++row)
                if (rows[row].link && !strcmp(rows[row].link, item->id) &&
                    ((item->type == 'R' && rows[row].action == ROM) ||
                     (item->type == 'G' && rows[row].action == XBOX360_INSTALL) ||
                     (item->type == 'A' && rows[row].action == XBOX360_ARCADE_INSTALL))) {
                    match = &rows[row]; break;
                }
            if (!match) { error = "A selected game is no longer on the server."; break; }
            if (item->type == 'R') {
                char launch_data[512];
                error = salvia_prepare(&server, &response, (const Download *)(const void *)match->link,
                                       match->number, work_progress, launch_data);
                if (!error) snprintf(item->metadata, sizeof(item->metadata), "%s", launch_data);
            } else {
                char package[GOD_PACKAGE_PATH_SIZE];
                error = item->type == 'A' ?
                    arcade_install(&server, &response, item->id, match->installed,
                                   work_progress, game_progress, &install_destination, package) :
                    god_install(&server, &response, item->id, match->installed,
                                work_progress, game_progress, &install_destination, package);
                if (!error) snprintf(item->metadata, sizeof(item->metadata), "%s", package);
            }
            if (!error) item->complete = true;
            if (!error) games_changed = true;
        }
        if (error || canceled) break;
        if (!offline_save(OFFLINE_INDEX, &offline_items)) {
            error = "Could not save the offline library.";
            break;
        }
        ++completed;
    }
    bool was_canceled = canceled;
    if (games_changed) guide_library_start();
    char failure[160] = "";
    if (error) snprintf(failure, sizeof(failure), "%s", error);
    load_page(false);
    if (was_canceled) message("Offline sync canceled. Completed items remain available.");
    else if (error) message(failure);
    else {
        char text[120];
        snprintf(text, sizeof(text), "Offline sync complete: %u items ready.", completed);
        message(text);
    }
}

static void draw_track(void)
{
    const void *pixels = ui_tape(now_playing, pages[depth - 1].selected, count,
                                 music_seconds, music_levels, paused, clock_text,
                                 update_checked &&
                                 xbox360_update_newer(available_update.version, XBOX360_VERSION));
    if (!blit_present(&menu_blit, width, height, pixels))
        canceled = true;
}

static void music_frame(unsigned seconds, const unsigned levels[TAPE_BANDS])
{
    music_seconds = seconds;
    if (levels)
        memcpy(music_levels, levels, sizeof(music_levels));
    else
        memset(music_levels, 0, sizeof(music_levels));
    draw_track();
}

static void playback_buttons(bool can_switch)
{
    uint32_t pressed = queued_buttons | pressed_buttons();
    queued_buttons = 0;
    if (pressed & (INPUT_GAMEPAD_B | INPUT_GAMEPAD_BACK)) {
        canceled = true;
    } else if (can_switch && ((pressed & (INPUT_GAMEPAD_DPAD_UP | INPUT_GAMEPAD_LEFT_SHOULDER)) ||
                              (now_playing && (pressed & INPUT_GAMEPAD_DPAD_LEFT)))) {
        playback_step = -1;
    } else if (can_switch && ((pressed & (INPUT_GAMEPAD_DPAD_DOWN | INPUT_GAMEPAD_RIGHT_SHOULDER)) ||
                              (now_playing && (pressed & INPUT_GAMEPAD_DPAD_RIGHT)))) {
        playback_step = 1;
    } else if (seekable && (pressed & (INPUT_GAMEPAD_DPAD_LEFT | INPUT_GAMEPAD_DPAD_RIGHT))) {
        playback_seek = pressed & INPUT_GAMEPAD_DPAD_LEFT ? -30 : 30;
    } else if (pressed & INPUT_GAMEPAD_A) {
        paused = !paused;
        playback_pause(paused);
        if (now_playing)
            draw_track();
    }
}

static bool poll_playback(bool can_switch)
{
    do {
        playback_buttons(can_switch);
        if (canceled || playback_step || playback_seek)
            return false;
        if (paused) {
            const struct timespec delay = {.tv_nsec = 20000000};
            nanosleep(&delay, NULL);
        }
    } while (paused);
    return true;
}

static bool playback_control(size_t received, size_t total)
{
    (void)received;
    (void)total;
    return poll_playback(false);
}

static bool channel_control(size_t received, size_t total)
{
    (void)received;
    (void)total;
    return poll_playback(true);
}

static void reset_playback(void)
{
    playback_step = 0;
    playback_seek = 0;
    paused = false;
    playback_pause(false);
}

static bool send_offline_history(const char *body)
{
    if (!server.token[0]) return false;
    static Response pending_response;
    const bool sent = post_wait(&pending_response, server.address, server.token,
                                "/api/tater/playstate", body, 500, NULL) ||
                      pending_response.status == 204;
    disconnect(&pending_response);
    return sent;
}

static void flush_offline_history(void)
{
    char path[160];
    if (offline_event_path(OFFLINE_EVENTS, server.address, server.token,
                           path, sizeof(path)))
        (void)offline_event_flush(path, send_offline_history, 8);
}

static void save_position(Page *page, Row *row, VideoResult result)
{
    if (!row->playstate || (!result.seconds && !result.completed))
        return;
    unsigned seconds = row->number + result.seconds;
    char body[2800];
    const int body_size = snprintf(body, sizeof(body), "%s\"positionMs\":%llu,\"completed\":%s,"
             "\"playbackActive\":false,\"viewingEventId\":\"x360-%u-%u\","
             "\"watchedMs\":%llu}",
             row->playstate, (unsigned long long)seconds * 1000, result.completed ? "true" : "false",
             (unsigned)time(NULL), SDL_GetTicks(), (unsigned long long)result.seconds * 1000);
    if (body_size < 0 || (size_t)body_size >= sizeof(body)) {
        message("Could not save playback history on this Xbox 360.");
        return;
    }
    row->number = result.completed ? 0 : seconds;
    char path[160];
    if (!offline_event_path(OFFLINE_EVENTS, server.address, server.token,
                            path, sizeof(path)) || !offline_event_append(path, body))
        message("Could not save playback history on this Xbox 360.");
    else flush_offline_history();
    forget_cached_rows(MEDIA, "/api/tater/playstate/continue", "");
    if (page->action != STREAM_FILES)
        cache_rows(page->action, page->path, page->context);
}

static void play_item(Page *page)
{
    menu_sound_stop();
    Row *row = &rows[page->selected];
    Row video = *row;
    VideoResult result;
    const char *error;
    seekable = row->action == MOVIE && row->playstate;
    do {
        reset_playback();
        begin_work("Opening video", row->title, true);
        error = play_video(&server, &response, &video, width, height, playback_control, &result);
        if (!canceled && playback_seek) {
            int64_t target = (int64_t)video.number + result.seconds + playback_seek;
            unsigned limit = row->duration_seconds && row->duration_seconds < 86400
                           ? row->duration_seconds - 1 : 86399;
            video.number = target < 0 ? 0 : target > limit ? limit : (unsigned)target;
        }
    } while (!canceled && playback_seek);
    seekable = false;
    if (!canceled && error)
        message(error);
    if (row->action == MOVIE && (result.completed || result.seconds)) {
        row->number = video.number;
        save_position(page, row, result);
    }
    reset_playback();
}

static void play_channels(Page *page)
{
    menu_sound_stop();
    bool public_tv = page->action == PUBLIC_TV;
    bool over_the_air = page->action == AIR;
    PublicTvPlaylist station;
    int tuned = -1;
    unsigned program = 0;
    unsigned short_ends = 0;
    const char *error = NULL;
    do {
        const Row *row = &rows[page->selected];
        reset_playback();
        begin_work("Tuning in", row->title, true);
        Row video = *row;
        char path[sizeof(PUBLIC_URL) + 166];
        if (public_tv) {
            if (tuned != page->selected) {
                if (!server_public_station(&server, &response, row->link, &station, work_progress)) {
                    error = *response.error ? response.error : "This playlist has no playable videos.";
                    break;
                }
                tuned = page->selected;
                program = 0;
            }
            snprintf(path, sizeof(path), PUBLIC_URL "/%.128s/%s/stream?quality=360",
                     row->link, station.videos[program].id);
            video.link = path;
            video.action = CLIP;
            video.number = 0;
        }
        VideoResult result;
        error = play_video(&server, &response, &video, width, height, channel_control, &result);
        if (canceled)
            break;
        if (playback_step) {
            page->selected = (page->selected + playback_step + count) % count;
            short_ends = 0;
        } else if (public_tv && result.completed) {
            program = (program + 1) % station.count;
        } else if (over_the_air && result.started && (result.completed || result.interrupted)) {
            if (result.seconds >= 3)
                short_ends = 0;
            else if (++short_ends >= 4) {
                error = "The Over The Air feed keeps ending. Check the tuner and server.";
                break;
            }
            const struct timespec delay = {.tv_nsec = 500000000};
            nanosleep(&delay, NULL);
            continue;
        } else {
            break;
        }
    } while (true);
    if (!canceled && error)
        message(error);
    reset_playback();
    clamp_scroll(page);
    update_catalog_preview();
}

static void tape_deck(Page *page)
{
    menu_sound_stop();
    for (;;) {
        begin_work("Opening Tape Deck", rows[page->selected].title, true);
        reset_playback();
        if (art_pending)
            load_cover();
        now_playing = &rows[page->selected];
        music_frame(0, NULL);
        const char *error = play_track(&server, &response, now_playing, channel_control, music_frame);
        now_playing = NULL;
        if (canceled)
            break;
        if (!playback_step && error) {
            message(error);
            break;
        }
        int next = page->selected + (playback_step ? playback_step : 1);
        if (next < 0 || next >= count)
            break;
        page->selected = next;
        update_catalog_preview();
    }
    reset_playback();
    clamp_scroll(page);
}

static bool pick_navigation(Page *page, uint32_t pressed);

static bool narration_progress(size_t received, size_t total)
{
    (void)received;
    (void)total;
    if (!depth || pages[depth - 1].action != PICKS || canceled)
        return false;
    if (!xsdk_system_ui_open()) {
        uint32_t pressed = pressed_buttons();
        const uint32_t navigate = INPUT_GAMEPAD_DPAD_UP | INPUT_GAMEPAD_DPAD_DOWN |
                                  INPUT_GAMEPAD_DPAD_LEFT | INPUT_GAMEPAD_DPAD_RIGHT |
                                  INPUT_GAMEPAD_LEFT_SHOULDER | INPUT_GAMEPAD_RIGHT_SHOULDER |
                                  FAST_PAGE_UP | FAST_PAGE_DOWN;
        if (pressed & navigate)
            pick_navigation(&pages[depth - 1], pressed);
        if (pressed & INPUT_GAMEPAD_A) {
            queued_buttons |= INPUT_GAMEPAD_A;
            canceled = true;
            return false;
        }
        if (pressed & (INPUT_GAMEPAD_B | INPUT_GAMEPAD_X)) {
            canceled = true;
            return false;
        }
    }
    static uint32_t drawn;
    if (SDL_GetTicks() - drawn >= 100) {
        drawn = SDL_GetTicks();
        if (!draw_menu(true)) {
            canceled = true;
            return false;
        }
    }
    return true;
}

static bool pick_navigation(Page *page, uint32_t pressed)
{
    if (!count)
        return false;
    int previous = page->selected;
    bool on_play = page->selected == page->pick_play && page->pick_play >= 0;
    if (pressed & (INPUT_GAMEPAD_DPAD_LEFT | INPUT_GAMEPAD_LEFT_SHOULDER)) {
        if (page->pick_watch >= 0)
            page->selected = page->pick_watch;
    } else if (pressed & (INPUT_GAMEPAD_DPAD_RIGHT | INPUT_GAMEPAD_RIGHT_SHOULDER)) {
        if (page->pick_play >= 0)
            page->selected = page->pick_play;
    } else if (pressed & (INPUT_GAMEPAD_DPAD_UP | INPUT_GAMEPAD_DPAD_DOWN |
                           FAST_PAGE_UP | FAST_PAGE_DOWN)) {
        int direction = pressed & (INPUT_GAMEPAD_DPAD_UP | FAST_PAGE_UP) ? -1 : 1;
        int steps = pressed & (FAST_PAGE_UP | FAST_PAGE_DOWN) ? 3 : 1;
        for (int step = 0; step < steps; ++step) {
            int next = page->selected;
            do {
                next = (next + direction + count) % count;
            } while (next != page->selected && rows[next].pick_game != on_play);
            if (rows[next].pick_game == on_play)
                page->selected = next;
        }
    }
    if (page->selected == previous)
        return false;
    if (rows[page->selected].pick_game)
        page->pick_play = page->selected;
    else
        page->pick_watch = page->selected;
    update_catalog_preview();
    return true;
}

static void narrate_picks(void)
{
    if (!depth || pages[depth - 1].action != PICKS || !count ||
        (!picks_meta.watch_id[0] && !picks_meta.game_id[0]))
        return;
    canceled = false;
    menu_sound_stop();
    preload_pick_art();
    if (queued_buttons)
        return;
    message("Preparing Tater's voice...  B or X to stop");
    Response voice = {0};
    bool ready = voice_prepare(server.address, server.token, picks_meta.batch_id,
                               picks_meta.watch_id, picks_meta.game_id, &voice, narration_progress);
    if (ready) {
        message("Speaking...  B or X to stop");
        ready = play_narration(&voice, narration_progress);
    } else
        disconnect(&voice);
    if (!canceled)
        message(ready ? "" : "Voice unavailable. Press X to retry.");
    else
        message("");
}

static void enter_row(const Row *row, UiArt art)
{
    switch (row->action) {
    case TV_MODE:
    case PUBLIC_TV: {
        unsigned before = depth;
        push_page(row->action, row->title, row->link, "", art);
        if (depth == before)
            return;
        if (count)
            play_channels(&pages[depth - 1]);
        else if (!*status && !canceled)
            message("No live channels are available.");
        pop_page();
        break;
    }
    case STREAM_MENU:
        push_page(STREAM_MENU, row->title, CATALOG_URL,
                  row->link && strcmp(row->link, CATALOG_URL) ? row->link : "", art);
        break;
    case FILE_BROWSER:
        push_page(FILE_BROWSER, row->title, "", "", art);
        break;
    case OFFLINE_SYNC:
        push_page(row->action, row->title, "", "", UI_ART_LOCAL);
        break;
    case OFFLINE_LIBRARY:
        push_page(OFFLINE_LIBRARY, row->title, "", row->link,
                  !strcmp(row->title, "Game Center") || !strncmp(row->link, "system:", 7)
                    ? UI_ART_GAMES : UI_ART_TUBE);
        break;
    case STREAM_SEARCH:
        if (row->link && *row->link) {
            char escaped[URL_SIZE], path[URL_SIZE + 40];
            if (!encode_query(escaped, sizeof(escaped), row->link)) {
                message("This search is too long.");
                return;
            }
            snprintf(path, sizeof(path), "/api/tater/usenet/search?q=%s", escaped);
            if (strlen(path) >= URL_SIZE) {
                message("This search is too long.");
                return;
            }
            push_page(STREAM_ITEMS, "Search results", path, "", art);
        } else {
            editing = EDIT_SEARCH;
            edit[0] = '\0';
            key_selection = 0;
        }
        break;
    case STREAM_RESULT: {
        unsigned before = depth;
        push_page(STREAM_FILES, row->title, row->link, "", art);
        if (depth > before && count == 1) {
            play_item(&pages[depth - 1]);
            pop_page();
        }
        break;
    }
    case VIDEOS: {
        char path[sizeof(PUBLIC_URL) + 140];
        snprintf(path, sizeof(path), PUBLIC_URL "/%.128s/items", row->link);
        push_page(VIDEOS, row->title, path, row->link, art);
        break;
    }
    case FILE_FOLDER:
        push_page(FILE_BROWSER, row->title, row->link, "", UI_ART_LOCAL);
        break;
    case FILE_LAUNCH:
    case FILE_ITEM:
        push_page(FILE_ACTIONS, row->title, row->link, "", UI_ART_LOCAL);
        break;
    case SYSTEM_LIST:
        push_page(SYSTEM_LIST, row->title, row->link, row->link, UI_ART_GAMES);
        break;
    case PICKS:
        push_page(PICKS, row->title, row->link, "", art);
        narrate_picks();
        break;
    default:
        push_page(row->action, row->title, row->link, "", art);
        break;
    }
}

static void browse_input(uint32_t pressed)
{
    Page *page = &pages[depth - 1];
    if (pressed & INPUT_GAMEPAD_B) {
        pop_page();
    } else if ((pressed & INPUT_GAMEPAD_Y) && choosing_offline()) {
        sync_offline();
    } else if ((pressed & INPUT_GAMEPAD_X) && page->action == OFFLINE_SYNC) {
        push_page(OFFLINE_CLEAR, "Clear Offline Data?", "", "", UI_ART_LOCAL);
    } else if ((pressed & INPUT_GAMEPAD_Y) && page->action == FILE_BROWSER && count &&
               rows[page->selected].action == FILE_FOLDER) {
        Row *row = &rows[page->selected];
        push_page(FILE_ACTIONS, row->title, row->link, "folder", UI_ART_LOCAL);
    } else if ((pressed & INPUT_GAMEPAD_X) && page->action == FILE_BROWSER && file_clipboard[0]) {
        const char *error = file_copy_into(file_clipboard, page->path);
        if (error) {
            message(error);
        } else {
            file_clipboard[0] = '\0';
            load_page(true);
            message("Copied to this folder.");
        }
    } else if ((pressed & INPUT_GAMEPAD_X) && page->action == PICKS) {
        narrate_picks();
    } else if ((pressed & INPUT_GAMEPAD_X) && page->action != STREAM_FILES) {
        load_page(true);
    } else if ((pressed & INPUT_GAMEPAD_A) && count) {
        Row *row = &rows[page->selected];
        if (page->action == OFFLINE_CLEAR) {
            if (row->action == OFFLINE_CLEAR) {
                bool ok = offline_clear(OFFLINE_INDEX, OFFLINE_MEDIA, &offline_items);
                pop_page();
                message(ok ? "Offline videos and selections cleared. Games remain installed." :
                             "Could not clear all offline data.");
            } else pop_page();
        } else if (choosing_offline() &&
                   (row->action == MOVIE || row->action == ROM ||
                    row->action == XBOX360_INSTALL || row->action == XBOX360_ARCADE_INSTALL)) {
            bool was_selected = offline_selected(&offline_items, row);
            if (!offline_toggle(OFFLINE_INDEX, &offline_items, row))
                message("Could not save this offline selection.");
            else {
                row->detail = was_selected ? "Not selected" : "Selected for offline sync";
                message(was_selected ? "Removed from offline sync." : "Added to offline sync. Press Y to sync.");
            }
        } else if (row->action == OFFLINE_PLAY) {
            const OfflineItem *item = row->number < offline_items.count ? &offline_items.items[row->number] : NULL;
            if (!item) message("Offline item is unavailable.");
            else if (item->type == 'M') {
                unsigned index = row->number;
                row->action = MOVIE;
                row->number = 0;
                play_item(page);
                row->action = OFFLINE_PLAY;
                row->number = index;
            }
            else if (item->type == 'R') {
                menu_sound_stop();
                show_game_launch(item->title, "ROM", "Starting emulator...");
                close_display();
                salvia_mark_played(item->metadata);
                xsdk_launch(salvia_executable(), item->metadata, strlen(item->metadata) + 1);
                if (open_display()) message("Salvia could not start this ROM.");
            } else launch_game(item->metadata, item->title);
        } else if (row->action == OFFLINE_INSTALLED) {
            if (row->number == 'R') {
                const char *executable = salvia_executable();
                if (!executable) message("Salvia is unavailable.");
                else {
                    menu_sound_stop();
                    show_game_launch(row->title, "ROM", "Starting emulator...");
                    close_display();
                    salvia_mark_played(row->link);
                    xsdk_launch(executable, row->link, strlen(row->link) + 1);
                    if (open_display()) message("Salvia could not start this ROM.");
                }
            } else if (row->number == 'I') launch_indie(row->link, row->title);
            else launch_game(row->link, row->title);
        } else if (page->action == FILE_ACTIONS) {
            if (row->action == FILE_LAUNCH)
                launch_app(page->path, page->title);
            else if (row->action == FILE_COPY) {
                snprintf(file_clipboard, sizeof(file_clipboard), "%s", page->path);
                pop_page();
                message("Copied. Open a destination folder and press X to paste.");
            } else if (row->action == FILE_DELETE)
                push_page(FILE_DELETE, "Delete item?", page->path, "", UI_ART_LOCAL);
        } else if (page->action == FILE_DELETE) {
            if (row->action == SKIP) {
                pop_page();
            } else {
                const char *error = file_delete_path(page->path);
                if (error)
                    message(error);
                else {
                    pop_page();
                    pop_page();
                    message("Item deleted.");
                }
            }
        } else if (row->action == MOVIE || row->action == CLIP) {
            play_item(page);
        } else if (row->action == LIVE) {
            play_channels(page);
        } else if (row->action == SONG) {
            tape_deck(page);
        } else if (row->action == ROM) {
            launch_rom(row);
        } else if (row->action == XBOX360_LOCAL) {
            if (page->action == XBOX360_INDIE)
                launch_indie(row->link, row->title);
            else
                launch_game(row->link, row->title);
        } else if (row->action == XBOX360_INSTALL || row->action == XBOX360_ARCADE_INSTALL) {
            bool arcade = row->action == XBOX360_ARCADE_INSTALL;
            if (row->local_package) {
                launch_game(row->local_package, row->title);
                return;
            }
            begin_work(row->installed ? "Checking game install" :
                       arcade ? "Preparing Arcade game" : "Preparing Xbox 360 game", row->title, true);
            char package[GOD_PACKAGE_PATH_SIZE];
            const char *error = arcade
                ? arcade_install(&server, &response, row->link, row->installed,
                                 work_progress, game_progress, &install_destination, package)
                : god_install(&server, &response, row->link, row->installed,
                              work_progress, game_progress, &install_destination, package);
            game_drives_checked = false;
            for (int i = 0; i < count; ++i) {
                rows[i].installed = false;
                rows[i].install_checked = false;
            }
            if (!error)
                row->installed = row->install_checked = true;
            if (!error) guide_library_start();
            update_catalog_preview();
            if (canceled)
                message("Download paused. Select the game again to resume.");
            else if (error)
                message(error);
            else
                launch_game(package, row->title);
        } else {
            enter_row(row, page->art);
        }
    } else {
        int previous = page->selected;
        if (page->action == PICKS) {
            pick_navigation(page, pressed);
        } else if (move_selection(pressed, &page->selected, count, UI_ROWS)) {
            int delta = page->selected - previous;
            if (delta < -1 || delta > 1)
                page->scroll += delta;
            clamp_scroll(page);
            update_catalog_preview();
        }
    }
}

static void menu_input(uint32_t pressed)
{
    switch (menu) {
    case MENU_HOME:
        if (pressed & INPUT_GAMEPAD_B) {
            settings_selection = 0;
            settings_scroll = 0;
            menu = MENU_SETTINGS;
        } else if (!server.token[0]) {
            if (pressed & INPUT_GAMEPAD_A) {
                if (unpaired_selection && !(options.hidden & HIDE_PC_LINK))
                    open_pc_link();
                else
                    open_pairing();
            } else {
                move_selection(pressed, &unpaired_selection,
                               options.hidden & HIDE_PC_LINK ? 1 : 2, UI_ROWS);
            }
        } else if (pressed & (INPUT_GAMEPAD_A | INPUT_GAMEPAD_X)) {
            int visible = home_count();
            if (pressed & INPUT_GAMEPAD_X) {
                bool found = false;
                for (int i = 0; i < visible; ++i)
                    if (visible_home[i].action == GAMES) {
                        home_selection = i;
                        found = true;
                        break;
                    }
                if (!found)
                    break;
            }
            if (!visible)
                break;
            const Row *row = &visible_home[home_selection];
            if (row->action == PC_LINK)
                open_pc_link();
            else if (row->action == TUBE)
                menu = MENU_TUBE;
            else
                enter_row(row, visible_home_art[home_selection]);
        } else {
            move_selection(pressed, &home_selection, home_count(), UI_ROWS);
        }
        break;
    case MENU_TUBE:
        if (pressed & INPUT_GAMEPAD_B) {
            menu = MENU_HOME;
        } else if (pressed & INPUT_GAMEPAD_A) {
            enter_row(&tube_rows[tube_selection], UI_ART_TUBE);
        } else {
            move_selection(pressed, &tube_selection, ARRAY_COUNT(tube_rows), UI_ROWS);
        }
        break;
    case MENU_SETTINGS:
        if (pressed & INPUT_GAMEPAD_B) {
            menu = MENU_HOME;
        } else if (pressed & INPUT_GAMEPAD_A) {
            const Row *row = &settings_rows[settings_selection];
            if (row->action == PAIR) {
                open_pairing();
            } else if (row->action == FILE_BROWSER || row->action == OFFLINE_SYNC ||
                       row->action == OFFLINE_LIBRARY) {
                enter_row(row, UI_ART_LOCAL);
            } else {
                switch (row->action) {
                case FTP_SETTINGS: menu = MENU_FTP; break;
                case UPDATE_SETTINGS: menu = MENU_UPDATES; break;
                case FEATURES: menu = MENU_FEATURES; break;
                case THEME: menu = MENU_COLORS; break;
                case SOUNDS: menu = MENU_SOUNDS; break;
                case DISPLAY_SETTINGS: menu = MENU_DISPLAY; break;
                case INSTALL_DRIVE_SETTINGS: menu = MENU_INSTALL_DRIVE; break;
                case INFO: menu = MENU_CONTROLS; break;
                case TATER_GUIDE_TOGGLE: {
                    bool previous = options.guide_enabled;
                    options.guide_enabled = !previous;
                    if (!options_set_guide(options.guide_enabled, OPTIONS_PATH)) {
                        options.guide_enabled = previous;
                        message("Could not save the Tater Guide setting.");
                    } else if (!options.guide_enabled) {
                        message("Tater Guide is Off. Power-cycle to unload it.");
                    } else if (!server.token[0]) {
                        message("Tater Guide is On. Pair a server to load it.");
                    } else if (!regular_file("game:/retro-presence4.xex")) {
                        message("Tater Guide is On. Copy the Guide plugin from the release ZIP.");
                    } else {
                        unsigned result = activity_probe_load();
                        xsdk_log_write("Retro Tater Guide setting load returned 0x%08X", result);
                        message(result == 0 ? "Tater Guide is On." :
                                "Tater Guide is On. Power-cycle to load it.");
                    }
                    break;
                }
                default: break;
                }
                option_selection = option_scroll = 0;
            }
        } else {
            move_selection(pressed, &settings_selection, ARRAY_COUNT(settings_rows), UI_ROWS);
        }
        break;
    case MENU_PAIR:
        pair_input(pressed);
        break;
    default:
        if (pressed & INPUT_GAMEPAD_B) {
            menu = menu == MENU_FORGET_SERVER ? MENU_PAIR :
                   menu == MENU_UPDATE_CONFIRM ? MENU_UPDATES : MENU_SETTINGS;
            break;
        }
        fill_options();
        if (pressed & INPUT_GAMEPAD_A && option_count) {
            const Row *row = &option_rows[option_selection];
            switch (row->action) {
            case TOGGLE:
                options.hidden ^= row->number;
                save_options();
                home_count();
                break;
            case COLOR:
                options.color = row->number;
                ui_set_color(options.color);
                save_options();
                break;
            case SOUND:
                menu_sound_stop();
                options.sound = row->number;
                save_options();
                menu_sound_play(options.sound, MENU_SOUND_SELECT);
                break;
            case DISPLAY_SELECT:
                if (options.display != row->number) {
                    unsigned previous = options.display;
                    menu_sound_stop();
                    close_display();
                    options.display = row->number;
                    if (!open_display()) {
                        options.display = previous;
                        open_display();
                        message("This display mode is unavailable.");
                    } else {
                        save_options();
                    }
                }
                break;
            case INSTALL_DRIVE_SELECT:
                if (options_set_install_drive(row->number, OPTIONS_PATH))
                    options.install_drive = row->number;
                else
                    message("Could not save the install drive setting.");
                break;
            case FTP_TOGGLE:
                options.ftp_enabled = !options.ftp_enabled;
                save_options();
                update_ftp();
                break;
            case UPDATE_CHECK: {
                if (update_check_running()) {
                    message("Checking GitHub in the background. Try again shortly.");
                    break;
                }
                (void)finish_update_check(SDL_GetTicks());
                begin_work("Checking GitHub", "Looking for an Xbox 360 release.", true);
                Xbox360Update candidate;
                const char *error = xbox360_check_update(&candidate, update_progress);
                if (!error)
                    available_update = candidate;
                if (!error)
                    update_checked = true;
                update_probe.next = SDL_GetTicks() +
                    (error ? 15u * 60u * 1000u : 6u * 60u * 60u * 1000u);
                message(error ? error :
                        xbox360_update_newer(available_update.version, XBOX360_VERSION) ?
                        "A new Xbox 360 build is available." : "Retro is up to date.");
                break;
            }
            case UPDATE_TEST:
                if (!regular_file("game:/default-test.xex")) {
                    message("Upload default-test.xex to Retro's folder first.");
                } else {
                    pending_update = 'I';
                    menu = MENU_UPDATE_CONFIRM;
                    option_selection = option_scroll = 0;
                }
                break;
            case UPDATE_RESTORE:
                pending_update = 'R';
                menu = MENU_UPDATE_CONFIRM;
                option_selection = option_scroll = 0;
                break;
            case UPDATE_INSTALL:
                if (update_check_running()) {
                    message("Checking GitHub in the background. Try again shortly.");
                    break;
                }
                if (menu == MENU_UPDATES) {
                    pending_update = 'G';
                    menu = MENU_UPDATE_CONFIRM;
                    option_selection = option_scroll = 0;
                } else if (pending_update == 'G') {
                    if (!regular_file("game:/retro-update.xex")) {
                        message("The updater is missing. Copy the Xbox 360 release into Retro's folder.");
                        menu = MENU_UPDATES;
                        break;
                    }
                    ftp_stop();
                    begin_work("Downloading Xbox 360 update", available_update.version, true);
                    const char *error = xbox360_download_update(&available_update, update_progress);
                    if (error) {
                        menu = MENU_UPDATES;
                        message(error);
                        update_ftp();
                    } else {
                        launch_update('G');
                    }
                } else {
                    launch_update(pending_update);
                }
                break;
            case UNPAIR:
                if (remove(SETTINGS_PATH) == 0) {
                    server = (Server){0};
                    picks_visible = false;
                    picks_checked_at = 0;
                    clear_cached_rows();
                    menu = MENU_HOME;
                    home_selection = 0;
                    message("Server pairing removed from this Xbox 360.");
                } else {
                    message("Could not remove the saved server pairing.");
                }
                break;
            case SKIP:
                menu = menu == MENU_UPDATE_CONFIRM ? MENU_UPDATES : MENU_PAIR;
                break;
            default:
                break;
            }
        } else {
            move_selection(pressed, &option_selection, option_count, UI_ROWS);
        }
        break;
    }
}

static bool install_staged_presence(void)
{
    static const char staged[] = "game:/retro-presence4-guide-test.xex";
    static const char current[] = "game:/retro-presence4.xex";
    static const char backup[] = "game:/retro-presence4-before-guide.xex";
    static const char original[] = "game:/retro-presence4-original.xex";
    struct stat info;
    if (stat(staged, &info)) return false;
    if (!S_ISREG(info.st_mode) || info.st_size < 4096 || info.st_size > 2 * 1024 * 1024) {
        xsdk_log_write("Retro Guide: staged plugin has an invalid size");
        return false;
    }
    FILE *file = fopen(staged, "rb");
    char magic[4];
    bool valid = file && fread(magic, 1, sizeof(magic), file) == sizeof(magic) &&
                 !memcmp(magic, "XEX2", sizeof(magic));
    if (file) fclose(file);
    if (!valid) {
        xsdk_log_write("Retro Guide: staged plugin is not a XEX");
        return false;
    }
    HANDLE loaded;
    if (!XexGetModuleHandle("retro-presence4.xex", &loaded)) {
        xsdk_log_write("Retro Guide: plugin update pending a cold reboot");
        return false;
    }
    if (!stat(backup, &info)) {
        // Keep the first known-good plugin and rotate the latest rollback copy.
        if (stat(original, &info)) {
            if (rename(backup, original)) {
                xsdk_log_write("Retro Guide: could not preserve original plugin (errno=%d)", errno);
                return false;
            }
        } else if (remove(backup)) {
            xsdk_log_write("Retro Guide: could not rotate plugin backup (errno=%d)", errno);
            return false;
        }
    }
    if (rename(current, backup)) {
        xsdk_log_write("Retro Guide: could not back up the current plugin (errno=%d)", errno);
        return false;
    }
    if (rename(staged, current)) {
        int error = errno;
        (void)rename(backup, current);
        xsdk_log_write("Retro Guide: could not install staged plugin (errno=%d)", error);
        return false;
    }
    xsdk_log_write("Retro Guide: staged plugin installed after cold boot");
    return true;
}

static void launch_guide_game(char *request)
{
    // The Guide plugin passes kind, display title, and an installed target.
    char kind = request[0];
    if (request[1] != '\t') { message("Guide game request is invalid."); return; }
    char *title = request + 2;
    char *tab = strchr(title, '\t');
    if (!tab || tab == title) { message("Guide game request is invalid."); return; }
    *tab = 0;
    const char *path = tab + 1;
    ui_clear_cover();
    if (kind == 'X') {
        const char *extension = strrchr(path, '.');
        if (strlen(path) >= GUIDE_GAME_PATH_SIZE || !extension ||
            strcasecmp(extension, ".xex") ||
            (strncasecmp(path, "hdd:/", 5) &&
             strncasecmp(path, "usb0:/", 6) &&
             strncasecmp(path, "usb1:/", 6) &&
             strncasecmp(path, "usb2:/", 6))) {
            message("Guide app request is invalid.");
            return;
        }
        launch_app(path, title);
    } else if (kind == 'R') {
        if (strncmp(path, "--core=", 7) ||
            !strstr(path, "|game:\\roms\\")) {
            message("Guide ROM request is invalid.");
            return;
        }
        guide_library_record('R', title, path);
        menu_sound_stop();
        show_game_launch(title, "ROM", "Starting emulator...");
        close_display();
        const char *executable = salvia_executable();
        if (!executable) {
            message("Install Salvia in Retro/salvia to play ROMs.");
            return;
        }
        salvia_mark_played(path);
        xsdk_launch(executable, path, strlen(path) + 1);
        if (open_display()) message("Salvia could not start this ROM.");
    } else if ((kind == 'G' || kind == 'A' || kind == 'I') &&
               strlen(path) < GOD_PACKAGE_PATH_SIZE &&
               strstr(path, GOD_CONTENT "/") &&
               (!strncmp(path, "hdd:/", 5) || !strncmp(path, "usb0:/", 6) ||
                !strncmp(path, "usb1:/", 6) || !strncmp(path, "usb2:/", 6))) {
        if (kind == 'I') launch_indie(path, title);
        else launch_game(path, title);
    } else {
        message("Guide game request is invalid.");
    }
}

int main(void)
{
    options_load(&options, OPTIONS_PATH);
    ui_set_color(options.color);
    if (!open_display())
        return 1;
    publish_guide_version();
    const void *startup_frame = ui_startup_logo(width, height);
    bool startup_logo = startup_frame && blit_present(&menu_blit, width, height, startup_frame);
    uint32_t startup_end = SDL_GetTicks() + 1850;
    bool presence_updated = install_staged_presence();
    server_load(&server, SETTINGS_PATH);
    if (!regular_file(GUIDE_CHOICE_PATH)) {
        // Existing paired installs loaded the Guide even if they never saved
        // a display or sound preference. Record the migrated choice before a
        // fresh install is paired, so later reboots do not turn it on.
        if (server.token[0]) options.guide_enabled = true;
        if (!options_set_guide(options.guide_enabled, OPTIONS_PATH))
            xsdk_log_write("Retro Tater Guide: could not save initial setting");
    }
    refresh_picks_visibility();
    if (server.token[0] && options.guide_enabled && regular_file("game:/retro-presence4.xex")) {
        unsigned result = activity_probe_load();
        xsdk_log_write("Retro presence plugin startup load returned 0x%08X", result);
    }
#ifndef XBOX360_DISABLE_APP_PRESENCE
    app_presence_start(SETTINGS_PATH);
#endif
    char launch_notice[768] = {0};
    size_t launch_bytes = xsdk_launch_data(launch_notice, sizeof(launch_notice));
    bool guide_file_browser = launch_bytes == sizeof("TT360:FILE_BROWSER") &&
                              !memcmp(launch_notice, "TT360:FILE_BROWSER", sizeof("TT360:FILE_BROWSER"));
    bool guide_game = launch_bytes > sizeof("TT360:PLAY:") &&
                      launch_bytes <= sizeof(launch_notice) &&
                      !memcmp(launch_notice, "TT360:PLAY:", sizeof("TT360:PLAY:") - 1) &&
                      launch_notice[launch_bytes - 1] == '\0';
    if (launch_bytes > 7 && launch_bytes <= sizeof(launch_notice) &&
        !memcmp(launch_notice, "TT360:", 6) && launch_notice[launch_bytes - 1] == '\0' &&
        !guide_file_browser && !guide_game)
        snprintf(status, sizeof(status), "%.159s", launch_notice + 6);
    pc_link = find_pc_link();
    if (presence_updated)
        message("Game activity plugin updated.");
    else if (regular_file("game:/retro-presence4-guide-test.xex"))
        message("Guide plugin staged. Power-cycle to finish installing it.");
    if (guide_file_browser) {
        menu = MENU_SETTINGS;
        for (unsigned i = 0; i < ARRAY_COUNT(settings_rows); ++i)
            if (settings_rows[i].action == FILE_BROWSER) {
                settings_selection = (int)i;
                settings_scroll = 0;
                enter_row(&settings_rows[i], UI_ART_LOCAL);
                break;
            }
    }
    xsdk_log_write("Tater Tube Retro: menu opened");
    guide_library_start();
    if (guide_game) launch_guide_game(launch_notice + sizeof("TT360:PLAY:") - 1);
    bool dirty = true;
    update_probe.next = SDL_GetTicks() + 3000;
    uint32_t update_probe_poll_at = update_probe.next;
    uint32_t history_next = SDL_GetTicks() + 5000;
    unsigned frame_failures = 0;
    while (display_ready) {
        if (!startup_logo && server.token[0] &&
            (int32_t)(SDL_GetTicks() - history_next) >= 0) {
            history_next = SDL_GetTicks() + 15000;
            flush_offline_history();
        }
        if (finish_picks_visibility())
            dirty = true;
        if (finish_update_check(SDL_GetTicks()))
            dirty = true;
        if (!startup_logo && (int32_t)(SDL_GetTicks() - update_probe_poll_at) >= 0) {
            update_probe_poll_at = SDL_GetTicks() + 5000;
            start_update_check(SDL_GetTicks());
        }
        if (menu == MENU_HOME && !depth && server.token[0] &&
            SDL_GetTicks() - picks_checked_at >= 60000) {
            refresh_picks_visibility();
        }
        if (SDL_GetTicks() - ftp_check_at >= 1000) {
            ftp_check_at = SDL_GetTicks();
            const char *previous = ftp_status;
            update_ftp();
            if (strcmp(previous, ftp_status))
                dirty = true;
        }
        if (update_clock())
            dirty = true;
        if (startup_logo) {
            if ((int32_t)(SDL_GetTicks() - startup_end) < 0 &&
                blit_present(&menu_blit, width, height, NULL)) {
                const struct timespec frame_delay = {.tv_nsec = 12000000};
                nanosleep(&frame_delay, NULL);
                continue;
            }
            startup_logo = false;
            dirty = true;
        }
        if (!draw_menu(dirty)) {
            xsdk_log_write("Retro menu: frame failed; guide=%u", (unsigned)xsdk_system_ui_open());
            // The Guide can hold its first frame for several seconds. Never
            // close the display while its system UI is still open.
            if (xsdk_system_ui_open() || ++frame_failures < 3) {
                dirty = true;
                continue;
            }
            break;
        }
        frame_failures = 0;
        dirty = false;
        // XAM owns controller input while its Guide is open. Let its UI
        // finish opening before Retro resumes polling the menu controller.
        uint32_t pressed = queued_buttons;
        if (!xsdk_system_ui_open())
            pressed |= pressed_buttons();
        queued_buttons = 0;
        if (pressed) {
            status[0] = '\0';
            if (pressed & INPUT_GAMEPAD_B)
                menu_sound_play(options.sound, MENU_SOUND_BACK);
            else if (pressed & INPUT_GAMEPAD_A)
                menu_sound_play(options.sound, MENU_SOUND_SELECT);
            else if (pressed & (FAST_PAGE_UP | FAST_PAGE_DOWN | INPUT_GAMEPAD_DPAD_LEFT |
                                INPUT_GAMEPAD_DPAD_RIGHT | INPUT_GAMEPAD_LEFT_SHOULDER |
                                INPUT_GAMEPAD_RIGHT_SHOULDER))
                menu_sound_play(options.sound, MENU_SOUND_PAGE);
            else
                menu_sound_play(options.sound, MENU_SOUND_MOVE);
            if (editing == EDIT_SEARCH)
                keyboard_input(pressed);
            else if (depth)
                browse_input(pressed);
            else
                menu_input(pressed);
            dirty = true;
        } else if (install_check_pending && SDL_GetTicks() - art_since >= ART_SETTLE_MS) {
            install_check_pending = false;
            art_since = SDL_GetTicks();
            Row *row = &rows[pages[depth - 1].selected];
            row->install_checked = god_check_install(&server, &response, row->link, art_progress, &row->installed);
            art_since -= ART_SETTLE_MS;
            dirty = row->install_checked;
        } else if (art_pending && SDL_GetTicks() - art_since >= ART_SETTLE_MS) {
            dirty = load_cover();
        } else if (pick_art_pending && (int32_t)(SDL_GetTicks() - pick_art_next_at) >= 0) {
            dirty = load_pick_art();
        }
    }
    clear_cached_rows();
    ftp_stop();
    menu_sound_stop();
    ui_close();
    close_display();
    return 0;
}
