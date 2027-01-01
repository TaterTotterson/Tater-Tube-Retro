#include "ui.h"
#include "ftp.h"
#include "launch.h"
#include <SDL_image.h>
#include <SDL_ttf.h>
#include <string.h>
#include <time.h>
#ifndef HOST
#include <hal/video.h>
#include <windows.h>
#include "assets.h"
#endif
#include "icons.h"

enum { BG = 0x101015, PANEL = 0x22222b, INK = 0xfaf7ed, GRAY = 0xb5b2bc, RULE = 0x494853 };
static const unsigned palette[] = {0xff4a00, 0x33dfee, 0x89ec6a, 0xff67b4,
                                   0xff5050, 0x699cff, 0xffbb27, 0xffffff};
const char *colors[] = {"Orange", "Cyan", "Green", "Pink", "Red", "Blue", "Amber", "White"};
const char *sounds[] = {"Sunset Arcade", "Channel 03", "Haunted Tape", "Rental Night",
                        "Soft Touch",    "Star Cadet", "Off"};
static const char *packs[] = {"sunset-arcade", "channel-03", "haunted-tape",
                              "rental-night",  "soft-touch", "star-cadet"};
#define ACCENT palette[prefs.color]
static TTF_Font *small, *normal, *big, *logo;
static SDL_Texture *sky, *sprite, *extra, *icon_atlas;
static char current[32];
SDL_Texture *cover;
static SDL_Texture *pick_art[2];
SDL_Renderer *screen;
SDL_AudioDeviceID audio;
static SDL_Window *window;
enum {
    MENU_CUE_STOP = -1, MENU_CUE_COUNT = 4,
    MENU_CUE_BITS = 5, MENU_CUE_MASK = (1 << MENU_CUE_BITS) - 1,
    MENU_TICK_MASK = 0x7fffffff >> MENU_CUE_BITS, MENU_CUE_MAX_AGE = 70,
    AUDIO_RATE = 48000, AUDIO_BUFFER_FRAMES = 1024, AUDIO_BYTES_PER_MS = AUDIO_RATE * 4 / 1000,
    AUDIO_TAIL_MS = (AUDIO_BUFFER_FRAMES * 2000 + AUDIO_RATE - 1) / AUDIO_RATE
};
_Static_assert(SDL_arraysize(packs) * MENU_CUE_COUNT <= MENU_CUE_MASK, "Menu request field");
static Uint8 *clips[MENU_CUE_COUNT];
static Uint32 lengths[MENU_CUE_COUNT];
static unsigned loaded = SDL_arraysize(packs);
static SDL_Thread *menu_audio_thread;
static SDL_sem *menu_audio_ready;
static SDL_atomic_t menu_cue, menu_audio_done;
static SDL_atomic_t audio_stalled;
static bool menu_audio_stopping;
static int canvas_width = UI_SD_WIDTH;
static int output_width = UI_SD_WIDTH;
static int output_height = UI_HEIGHT;

static SDL_RWops *open_asset(const char *path)
{
#ifndef HOST
    for (size_t i = 0; i < sizeof(xbox_assets) / sizeof(*xbox_assets); ++i)
        if (!strcmp(path, xbox_assets[i].name))
            return SDL_RWFromConstMem(xbox_assets[i].bytes, xbox_assets[i].size);
#endif
    return SDL_RWFromFile(path, "rb");
}

int ui_width(void)
{
    return canvas_width;
}

static int center_offset(void)
{
    return (canvas_width - UI_SD_WIDTH) / 2;
}

static int native_font_size(int size)
{
    return (size * output_height + UI_HEIGHT / 2) / UI_HEIGHT;
}

static int logical_pixels(int pixels)
{
    return (pixels * UI_HEIGHT + output_height - 1) / output_height;
}

// Keep the layout in 480-line units and draw directly in output pixels.
static SDL_Rect output_rect(int x, int y, int w, int h)
{
    int left = (x * output_width + canvas_width / 2) / canvas_width;
    int right = ((x + w) * output_width + canvas_width / 2) / canvas_width;
    int top = native_font_size(y);
    return (SDL_Rect){left, top, right - left, native_font_size(y + h) - top};
}

typedef enum {
    ICON_PICKS, ICON_TUBE, ICON_GAMES, ICON_PUBLIC, ICON_TAPE,
    ICON_AIR, ICON_PC, ICON_LOCAL, ICON_RIGHT, ICON_BACK, ICON_COUNT
} MenuIcon;

enum { ICON_SIZE = 24, ICON_TEXTURE_SIZE = ICON_SIZE * 2 };
static const unsigned *const icon_rows[ICON_COUNT] = {
    [ICON_PICKS] = icon_picks, [ICON_TUBE] = icon_tube, [ICON_GAMES] = icon_games,
    [ICON_PUBLIC] = icon_public, [ICON_TAPE] = icon_tape, [ICON_AIR] = icon_air,
    [ICON_PC] = icon_pc, [ICON_LOCAL] = icon_local, [ICON_RIGHT] = icon_right,
    [ICON_BACK] = icon_back,
};

static bool init_icons(void)
{
    icon_atlas = SDL_CreateTexture(screen, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC,
                                   ICON_TEXTURE_SIZE, ICON_TEXTURE_SIZE * ICON_COUNT);
    if (!icon_atlas)
        return false;
    if (SDL_SetTextureBlendMode(icon_atlas, SDL_BLENDMODE_BLEND))
        return false;
    for (int icon = 0; icon < ICON_COUNT; ++icon) {
        Uint32 pixels[ICON_TEXTURE_SIZE][ICON_TEXTURE_SIZE];
        const unsigned *rows = icon_rows[icon];
        for (int y = 0; y < ICON_SIZE; ++y) {
            for (int x = 0; x < ICON_SIZE; ++x) {
                Uint32 center = (rows[y] & (1u << x)) ? 0xffffffffu : 0;
                Uint32 up = (rows[SDL_max(y - 1, 0)] & (1u << x)) ? 0xffffffffu : 0;
                Uint32 down = (rows[SDL_min(y + 1, ICON_SIZE - 1)] & (1u << x)) ? 0xffffffffu : 0;
                Uint32 left = (rows[y] & (1u << SDL_max(x - 1, 0))) ? 0xffffffffu : 0;
                Uint32 right = (rows[y] & (1u << SDL_min(x + 1, ICON_SIZE - 1))) ? 0xffffffffu : 0;
                // Scale2x retains the pixel outlines and gives corners finer steps.
                bool corner = up != down && left != right;
                pixels[2 * y][2 * x] = corner && left == up ? left : center;
                pixels[2 * y][2 * x + 1] = corner && right == up ? right : center;
                pixels[2 * y + 1][2 * x] = corner && left == down ? left : center;
                pixels[2 * y + 1][2 * x + 1] = corner && right == down ? right : center;
            }
        }
        SDL_Rect slot = {0, icon * ICON_TEXTURE_SIZE, ICON_TEXTURE_SIZE, ICON_TEXTURE_SIZE};
        if (SDL_UpdateTexture(icon_atlas, &slot, pixels, sizeof(pixels[0])))
            return false;
    }
    return true;
}

bool init_ui(int width, int height)
{
    if (SDL_Init(SDL_INIT_VIDEO) ||
        SDL_CreateWindowAndRenderer(width, height, SDL_WINDOW_SHOWN, &window, &screen) ||
        SDL_GetRendererOutputSize(screen, &width, &height) || width <= 0 || height <= 0)
        return false;
    output_width = width;
    output_height = height;
    canvas_width = (width * UI_HEIGHT + height / 2) / height;
    if (TTF_Init())
        return false;
    small = TTF_OpenFontRW(open_asset("font.ttf"), 1, native_font_size(16));
    normal = TTF_OpenFontRW(open_asset("font.ttf"), 1, native_font_size(21));
    big = TTF_OpenFontRW(open_asset("font.ttf"), 1, native_font_size(25));
    logo = TTF_OpenFontRW(open_asset("font.ttf"), 1, native_font_size(30));
    if (!normal || !small || !big || !logo)
        return false;
    TTF_SetFontStyle(logo, TTF_STYLE_BOLD | TTF_STYLE_ITALIC);
    return init_icons();
}

bool open_audio(void)
{
    if (audio)
        return true;
    if (SDL_InitSubSystem(SDL_INIT_AUDIO))
        return false;
    SDL_AudioSpec spec = {.freq = AUDIO_RATE, .channels = 2, .format = AUDIO_S16LSB,
                          .samples = AUDIO_BUFFER_FRAMES};
    audio = SDL_OpenAudioDevice(NULL, 0, &spec, NULL, 0);
    if (!audio) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return false;
    }
    SDL_PauseAudioDevice(audio, 0);
    return true;
}

static void release_audio(void)
{
    if (audio) {
        SDL_CloseAudioDevice(audio);
        audio = 0;
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
}

void mark_audio_stalled(void)
{
    SDL_AtomicSet(&audio_stalled, 1);
}

bool audio_output_ready(void)
{
    if (!audio)
        return false;
    static const Uint8 silence[4096];
    SDL_ClearQueuedAudio(audio);
    SDL_PauseAudioDevice(audio, 0);
    if (SDL_QueueAudio(audio, silence, sizeof(silence)))
        return false;
    Uint32 began = SDL_GetTicks();
    while (SDL_GetQueuedAudioSize(audio) && SDL_GetTicks() - began < 200)
        SDL_Delay(4);
    if (!SDL_GetQueuedAudioSize(audio))
        return true;
    SDL_ClearQueuedAudio(audio);
    return false;
}

bool restart_audio(void)
{
    write_app_checkpoint("menu-audio.log", "Restarting a stalled Xbox audio device");
    release_audio();
    bool ready = open_audio() && audio_output_ready();
    SDL_AtomicSet(&audio_stalled, ready ? 0 : 1);
    write_app_checkpoint("menu-audio.log", ready ? "Xbox audio restarted and drained the test buffer"
                                                : "Xbox audio did not play after restarting");
    return ready;
}

static void load_menu_sounds(unsigned pack)
{
    static const char *names[] = {"move", "select", "back", "page"};
    for (int i = 0; i < MENU_CUE_COUNT; i++) {
        SDL_free(clips[i]);
        clips[i] = NULL;
        char path[100];
        snprintf(path, sizeof(path), "sounds/%s/%s.wav", packs[pack], names[i]);
        SDL_AudioSpec src;
        Uint8 *buf;
        Uint32 len;
        if (!SDL_LoadWAV_RW(open_asset(path), 1, &src, &buf, &len))
            continue;
        SDL_AudioCVT cvt;
        if (SDL_BuildAudioCVT(&cvt, src.format, src.channels, src.freq, AUDIO_S16LSB, 2,
                              AUDIO_RATE) >= 0) {
            cvt.buf = SDL_malloc(len * cvt.len_mult);
            if (cvt.buf) {
                memcpy(cvt.buf, buf, len);
                cvt.len = (int)len;
                if (SDL_ConvertAudio(&cvt) == 0) {
                    clips[i] = cvt.buf;
                    lengths[i] = cvt.len_cvt;
                } else
                    SDL_free(cvt.buf);
            }
        }
        SDL_FreeWAV(buf);
    }
    loaded = pack;
}

static int SDLCALL play_menu_cues(void *unused)
{
    (void)unused;
    Uint32 retry_at = 0;
    Uint32 busy_until = 0;
    while (!SDL_SemWait(menu_audio_ready)) {
        int request = SDL_AtomicSet(&menu_cue, 0);
        if (request == MENU_CUE_STOP)
            break;
        if (request <= 0)
            continue;
        Uint32 before_open = SDL_GetTicks();
        bool can_retry = !retry_at || SDL_TICKS_PASSED(before_open, retry_at);
        if (can_retry && SDL_AtomicGet(&audio_stalled)) {
            restart_audio();
            retry_at = SDL_GetTicks() + 1500;
        }
        bool opening = !audio && can_retry && !SDL_AtomicGet(&audio_stalled);
        // Opening the hardware can be slow after a warm reboot.
        if (opening) {
            write_app_checkpoint("menu-audio.log", "Opening Xbox audio");
            open_audio();
            retry_at = SDL_GetTicks() + 1500;
        }
        Uint32 before_load = SDL_GetTicks();
        if (SDL_AtomicGet(&menu_cue) == MENU_CUE_STOP)
            continue;
        unsigned command = ((unsigned)request & MENU_CUE_MASK) - 1;
        unsigned pack = command / MENU_CUE_COUNT;
        bool loading = audio && loaded != pack;
        if (loading)
            load_menu_sounds(pack);
        Uint32 armed = SDL_GetTicks();
        if (opening && SDL_AtomicGet(&menu_cue) != MENU_CUE_STOP) {
            char log[128];
            snprintf(log, sizeof(log), "Audio device %s in %u ms\nMenu pack prepared in %u ms\n",
                     audio ? "opened" : "failed to open",
                     (unsigned)(before_load - before_open), (unsigned)(armed - before_load));
            write_app_checkpoint("menu-audio.log", log);
        }
        if (!audio || SDL_AtomicGet(&menu_cue))
            continue;
        Uint32 pending = SDL_GetQueuedAudioSize(audio);
        Uint32 now = SDL_GetTicks();
        if (pending) {
            // Stalled software buffers must not play on top of later cues.
            if (busy_until && SDL_TICKS_PASSED(now, busy_until + MENU_CUE_MAX_AGE)) {
                mark_audio_stalled();
                SDL_ClearQueuedAudio(audio);
                if (!retry_at || SDL_TICKS_PASSED(now, retry_at)) {
                    restart_audio();
                    retry_at = SDL_GetTicks() + 1500;
                }
                busy_until = SDL_GetTicks() + AUDIO_TAIL_MS;
            }
            continue;
        }
        Uint32 age = (now - ((unsigned)request >> MENU_CUE_BITS)) & MENU_TICK_MASK;
        unsigned cue = command % MENU_CUE_COUNT;
        if (SDL_AtomicGet(&menu_cue) || !clips[cue] || age > MENU_CUE_MAX_AGE ||
            (busy_until && !SDL_TICKS_PASSED(now, busy_until)))
            continue;
        if (SDL_QueueAudio(audio, clips[cue], lengths[cue]) == 0)
            busy_until = now + (lengths[cue] + AUDIO_BYTES_PER_MS - 1) / AUDIO_BYTES_PER_MS + AUDIO_TAIL_MS;
    }
    SDL_AtomicSet(&menu_audio_done, 1);
    return 0;
}

void start_menu_audio(void)
{
    if (prefs.sound >= SDL_arraysize(packs))
        return;
    if (menu_audio_thread && (!menu_audio_stopping || !SDL_AtomicGet(&menu_audio_done)))
        return;
    if (menu_audio_thread && !stop_menu_audio())
        return;
    menu_audio_ready = SDL_CreateSemaphore(0);
    if (!menu_audio_ready)
        return;
    SDL_AtomicSet(&menu_cue, 0);
    SDL_AtomicSet(&menu_audio_done, 0);
    menu_audio_stopping = false;
    menu_audio_thread = SDL_CreateThread(play_menu_cues, "Menu audio", NULL);
    if (!menu_audio_thread) {
        SDL_DestroySemaphore(menu_audio_ready);
        menu_audio_ready = NULL;
    }
}

bool stop_menu_audio(void)
{
    if (!menu_audio_thread)
        return true;
    if (!menu_audio_stopping) {
        menu_audio_stopping = true;
        if (!SDL_AtomicSet(&menu_cue, MENU_CUE_STOP))
            SDL_SemPost(menu_audio_ready);
    }
    // An unfinished hardware reset must not hold up the menu or a game launch.
    Uint32 started = SDL_GetTicks();
    while (!SDL_AtomicGet(&menu_audio_done)) {
        if (SDL_GetTicks() - started >= 200)
            return false;
        SDL_Delay(2);
    }
    SDL_WaitThread(menu_audio_thread, NULL);
    menu_audio_thread = NULL;
    SDL_DestroySemaphore(menu_audio_ready);
    menu_audio_ready = NULL;
    if (audio)
        SDL_ClearQueuedAudio(audio);
    return true;
}

static void post_menu_cue(unsigned command)
{
    int request = (int)(((SDL_GetTicks() & MENU_TICK_MASK) << MENU_CUE_BITS) | command);
    if (!SDL_AtomicSet(&menu_cue, request))
        SDL_SemPost(menu_audio_ready);
}

void sound(int which)
{
    if (!menu_audio_thread || menu_audio_stopping)
        start_menu_audio();
    if (!menu_audio_thread || menu_audio_stopping || prefs.sound >= SDL_arraysize(packs))
        return;
    post_menu_cue(prefs.sound * MENU_CUE_COUNT + (unsigned)which + 1);
}

static void rect(int x, int y, int w, int h, unsigned c)
{
    SDL_Rect box = output_rect(x, y, w, h);
    SDL_SetRenderDrawColor(screen, c >> 16, c >> 8, c, 255);
    SDL_RenderFillRect(screen, &box);
}

static void text(TTF_Font *font, const char *s, int x, int y, int limit, unsigned c)
{
    if (!s || !*s || limit < 12)
        return;
    char line[200];
    SDL_strlcpy(line, s, sizeof(line));
    int width = 0;
    if (TTF_SizeUTF8(font, line, &width, NULL))
        return;
    int physical_limit = output_rect(x, y, limit, 0).w;
    if (width > physical_limit) {
        size_t n = strlen(line);
        while (n && width > physical_limit - native_font_size(20)) {
            do
                --n;
            while (n && (line[n] & 0xc0) == 0x80);
            line[n] = 0;
            TTF_SizeUTF8(font, line, &width, NULL);
        }
        SDL_strlcat(line, "..", sizeof(line));
    }
    SDL_Color fg = {c >> 16, c >> 8, c, 255};
    SDL_Surface *srf = TTF_RenderUTF8_Blended(font, line, fg);
    if (!srf)
        return;
    SDL_Texture *t = SDL_CreateTextureFromSurface(screen, srf);
    if (t) {
        SDL_Rect origin = output_rect(x, y, 0, 0);
        SDL_Rect dst = {origin.x, origin.y, srf->w, srf->h};
        SDL_RenderCopy(screen, t, NULL, &dst);
        SDL_DestroyTexture(t);
    }
    SDL_FreeSurface(srf);
}

static void wrap(const char *s, int x, int y, int width, int lines, unsigned color)
{
    int chars = width / 10;
    for (int row = 0; *s && row < lines; ++row) {
        char buf[100];
        if ((int)strlen(s) <= chars || row == lines - 1) {
            text(small, s, x, y, width, color);
            break;
        }
        int n = chars;
        while (n > 0 && s[n] != ' ')
            --n;
        if (!n)
            n = chars;
        memcpy(buf, s, n);
        buf[n] = 0;
        text(small, buf, x, y, width, color);
        s += n;
        while (*s == ' ')
            s++;
        y += 20;
    }
}

static void icon(MenuIcon glyph, int x, int y, unsigned color)
{
    int size = canvas_width == UI_SD_WIDTH ? ICON_SIZE : 22;
    int inset = (ICON_SIZE - size) / 2;
    SDL_Rect source = {0, glyph * ICON_TEXTURE_SIZE, ICON_TEXTURE_SIZE, ICON_TEXTURE_SIZE};
    SDL_Rect target = output_rect(x + inset, y + inset, size, size);
    SDL_SetTextureColorMod(icon_atlas, color >> 16, color >> 8, color);
    SDL_RenderCopy(screen, icon_atlas, &source, &target);
}

static MenuIcon symbol(Action a)
{
    switch (a) {
    case GAMES:
    case SNES_LIST:
    case XBOX_LIST:
    case SYSTEM_LIST:
        return ICON_GAMES;
    case PICKS:
        return ICON_PICKS;
    case AIR:
        return ICON_AIR;
    case PC_LINK:
        return ICON_PC;
    case PUBLIC:
    case VIDEOS:
        return ICON_PUBLIC;
    case TUBE:
    case CHANNELS:
    case MEDIA:
        return ICON_TUBE;
    case MUSIC:
    case SOUNDS:
    case TRACKS:
        return ICON_TAPE;
    case PAIR:
    case CONNECT:
        return ICON_PC;
    case CATEGORIES:
    case FILE_BROWSER:
        return ICON_LOCAL;
    case SKIP:
        return ICON_BACK;
    default:
        return ICON_RIGHT;
    }
}

static void button_cap(int x, int y, const char *button, unsigned background, unsigned foreground)
{
    rect(x + 3, y, 17, 23, background);
    rect(x, y + 3, 23, 17, background);
    text(small, button, x + 7, y + 3, 17, foreground);
}

static void hint_at(int x, int y, const char *button, const char *label, int width)
{
    button_cap(x, y, button, ACCENT, BG);
    text(small, label, x + 32, y + 3, width, INK);
}

static void hint(int x, const char *button, const char *label)
{
    hint_at(x, 416, button, label, 145);
}

static int label_width(TTF_Font *font, const char *label)
{
    int width;
    return TTF_SizeUTF8(font, label, &width, NULL) ? 0 : logical_pixels(width);
}

static void badge_band(int x, int width)
{
    SDL_Rect band = output_rect(x, 41, width, 28);
    int slant = output_rect(x, 41, 5, 0).w;
    for (int row = 0; row < band.h; ++row) {
        int left = band.x - slant * row / band.h;
        SDL_RenderDrawLine(screen, left, band.y + row, left + band.w - 1, band.y + row);
    }
}

static void wordmark(void)
{
    static const char title[] = "TATER TUBE";
    static const char badge[] = "RETRO";
    const int title_x = 70;
    const int badge_padding = 9;
    const int badge_width = label_width(normal, badge) + badge_padding * 2;
    const int badge_offset = 42;
    const int available = canvas_width - 116 - title_x - badge_offset - badge_width;
    TTF_Font *font = logo;
    int width = label_width(font, title);
    if (width > available) {
        font = big;
        width = label_width(font, title);
    }

    icon(ICON_TAPE, 35, 44, ACCENT);
    text(font, title, title_x, font == logo ? 37 : 40, available, INK);
    int badge_x = title_x + width + badge_offset;
    SDL_SetRenderDrawColor(screen, (Uint8)(ACCENT >> 16), (Uint8)(ACCENT >> 8), (Uint8)ACCENT, 255);
    badge_band(badge_x - 21, 5);
    badge_band(badge_x - 12, 8);
    badge_band(badge_x, badge_width);
    text(normal, badge, badge_x + badge_padding, 44, badge_width - badge_padding, BG);
}

static bool update_available;

void ui_set_update_available(bool available)
{
    update_available = available;
}

static void header_clock(int right, int y)
{
    char clock[20] = "--:--";
#ifdef HOST
    time_t now = time(NULL);
    struct tm *local = localtime(&now);
    unsigned hour = local ? (unsigned)local->tm_hour : 24;
    unsigned minute = local ? (unsigned)local->tm_min : 60;
#else
    SYSTEMTIME local;
    GetLocalTime(&local);
    unsigned hour = local.wHour;
    unsigned minute = local.wMinute;
#endif
    if (hour < 24 && minute < 60) {
        unsigned twelve = hour % 12;
        snprintf(clock, sizeof(clock), "%u:%02u %s", twelve ? twelve : 12, minute,
                 hour < 12 ? "AM" : "PM");
    }
    int clock_width = label_width(small, clock);
    text(small, clock, right - clock_width, y, clock_width + 2, INK);
    if (update_available) {
        const char *badge = "UPDATE";
        int badge_width = label_width(small, badge) + 14;
        int badge_x = right - clock_width - badge_width - 14;
        rect(badge_x, y - 2, badge_width, 23, ACCENT);
        text(small, badge, badge_x + 7, y, badge_width - 12, BG);
    }
}

static void header(const char *title)
{
    SDL_SetRenderDrawColor(screen, (Uint8)(BG >> 16), (Uint8)(BG >> 8), (Uint8)BG, 255);
    SDL_RenderClear(screen);
    if (!title) {
        wordmark();
    } else {
        icon(ICON_BACK, 34, 42, ACCENT);
        text(big, title, 69, 40, canvas_width - 215, INK);
    }
    header_clock(canvas_width - 35, 46);
    rect(34, 80, canvas_width - 68, 2, RULE);
    rect(34, 400, canvas_width - 68, 2, RULE);
}

static SDL_Texture *asset(const char *name, const char *suffix)
{
    char file[90];
    snprintf(file, sizeof(file), "art/%s%s.png", name, suffix);
    return IMG_LoadTexture_RW(screen, open_asset(file), 1);
}

SDL_Surface *channel_badge(const char *title)
{
    size_t digits = strcspn(title, " ");
    if (!digits || digits > 8)
        return NULL;
    char label[16];
    snprintf(label, sizeof(label), "CH %.*s", (int)digits, title);
    SDL_Color ink = {250, 247, 237, 255};
    SDL_Surface *text_surface = TTF_RenderUTF8_Blended(normal, label, ink);
    if (!text_surface)
        return NULL;
    int padding = native_font_size(8);
    SDL_Surface *badge = SDL_CreateRGBSurfaceWithFormat(0, text_surface->w + 3 * padding,
                                                        text_surface->h + padding, 32, SDL_PIXELFORMAT_ARGB8888);
    if (badge) {
        SDL_FillRect(badge, NULL, SDL_MapRGB(badge->format, 16, 16, 21));
        SDL_Rect edge = {0, 0, padding / 2, badge->h};
        SDL_FillRect(badge, &edge, SDL_MapRGB(badge->format, ACCENT >> 16, ACCENT >> 8, ACCENT));
        SDL_Rect text_area = {padding + padding / 2, padding / 2, text_surface->w, text_surface->h};
        SDL_BlitSurface(text_surface, NULL, badge, &text_area);
    }
    SDL_FreeSurface(text_surface);
    return badge;
}

static void fit(SDL_Texture *t, int x, int y, int width, int height)
{
    int w, h;
    if (!t || SDL_QueryTexture(t, NULL, NULL, &w, &h) || !w || !h)
        return;
    SDL_Rect area = output_rect(x, y, width, height);
    int dw = area.w, dh = area.w * h / w;
    if (dh > area.h) {
        dh = area.h;
        dw = area.h * w / h;
    }
    SDL_Rect dst = {area.x + (area.w - dw) / 2, area.y + (area.h - dh) / 2, dw, dh};
    SDL_RenderCopy(screen, t, NULL, &dst);
}

static void fill_art(SDL_Texture *art, SDL_Rect area)
{
    int width, height;
    if (SDL_QueryTexture(art, NULL, NULL, &width, &height) || width < 1 || height < 1)
        return;
    SDL_Rect crop = {0, 0, width, height};
    if (width * area.h > height * area.w) {
        crop.w = height * area.w / area.h;
        crop.x = (width - crop.w) / 2;
    } else {
        crop.h = width * area.h / area.w;
        crop.y = (height - crop.h) / 2;
    }
    SDL_RenderCopy(screen, art, &crop, &area);
}

bool draw_startup_logo(void)
{
    SDL_Texture *art = asset("startup", "");
    if (!art)
        return false;

    // Match the shared startup screen. Keep the center on a 4:3 CRT and
    // show the rest of the skyline as the display gets wider.
    int width = SDL_min(output_width, output_height * 16 / 9);
    int height = SDL_min(output_height, output_width * 3 / 4);
    SDL_Rect area = {(output_width - width) / 2, (output_height - height) / 2, width, height};
    SDL_SetRenderDrawColor(screen, 0, 0, 0, 255);
    SDL_RenderClear(screen);
    fill_art(art, area);
    SDL_RenderPresent(screen);
    SDL_DestroyTexture(art);
    return true;
}

void set_cover(const unsigned char *data, size_t size)
{
    if (cover)
        SDL_DestroyTexture(cover);
    cover = NULL;
    if (data && size) {
        SDL_RWops *stream = SDL_RWFromConstMem(data, (int)size);
        if (stream)
            cover = IMG_LoadTexture_RW(screen, stream, 1);
    }
}

void set_pick_art(bool play, const unsigned char *data, size_t size)
{
    SDL_Texture **target = &pick_art[play ? 1 : 0];
    SDL_DestroyTexture(*target);
    *target = NULL;
    if (data && size) {
        SDL_RWops *input = SDL_RWFromConstMem(data, (int)size);
        if (input)
            *target = IMG_LoadTexture_RW(screen, input, 1);
    }
}

static void pick_card(bool play, int index, int x, int width)
{
    if (index < 0 || index >= count)
        return;
    const Row *r = &rows[index];
    int number = 0, total = 0;
    for (int i = 0; i < count; ++i)
        if (rows[i].pick_game == play) {
            ++total;
            if (i <= index)
                ++number;
        }
    bool selected = page->selected == index;
    const int top = 176, height = 195;
    rect(x, top, width, height, selected ? ACCENT : RULE);
    rect(x + 3, top + 3, width - 6, height - 6, PANEL);
    rect(x + 4, top + 4, width - 8, 112, BG);
    SDL_Texture *art = pick_art[play ? 1 : 0];
    if (art)
        fit(art, x + 4, top + 4, width - 8, 112);
    else
        icon(play ? ICON_GAMES : ICON_TUBE, x + width / 2 - 12, top + 45, ACCENT);
    wrap(r->title, x + 13, top + 126, width - 26, 2, selected ? ACCENT : INK);
    const char *kind = play ? r->action == ROM ? "ROM" : "XBOX GAME" :
                       r->action == MOVIE ? "MOVIE" : "WATCH";
    char footer[64];
    snprintf(footer, sizeof(footer), "%s %d/%d  %s", play ? "PLAY" : "WATCH",
             number, total, kind);
    text(small, footer, x + 13, top + 170, width - 26, selected ? ACCENT : GRAY);
}

static void picks(void)
{
    const Row *selected = count ? &rows[page->selected] : NULL;
    text(small, "TATER SAYS", 35, 107, canvas_width - 70, ACCENT);
    char summary[420];
    int watch = page->pick_watch, play = page->pick_play;
    if (watch >= 0 && play >= 0)
        snprintf(summary, sizeof(summary), "Watch %.140s or play %.140s.",
                 rows[watch].title, rows[play].title);
    else if (watch >= 0)
        snprintf(summary, sizeof(summary), "How about watching %.140s?", rows[watch].title);
    else if (play >= 0)
        snprintf(summary, sizeof(summary), "How about playing %.140s?", rows[play].title);
    else
        snprintf(summary, sizeof(summary), "No picks are available yet. Press X to check again.");
    wrap(summary, 35, 131, canvas_width - 70, 2, INK);
    const int gap = 16, left = 35, width = (canvas_width - 70 - gap) / 2;
    pick_card(false, watch, left, width);
    pick_card(true, play, left + width + gap, width);
    if (selected && selected->detail && *selected->detail) {
        text(small, "WHY THIS PICK", 35, 382, 145, ACCENT);
        wrap(selected->detail, 170, 382, canvas_width - 205, 2, GRAY);
    }
    hint(35, "A", "Open");
    hint(160, "X", "Speak again");
    hint(canvas_width - 219, "B", "Back");
}

static void panel(Row *r)
{
    const char *name = r->link;
    int x = 331 + center_offset();
    int width = canvas_width - 34 - x;
    rect(x, 96, width, 290, PANEL);
    if (page->action == HOME && *name) {
        if (strcmp(name, current)) {
            SDL_strlcpy(current, name, sizeof(current));
            if (sky)
                SDL_DestroyTexture(sky);
            if (sprite)
                SDL_DestroyTexture(sprite);
            if (extra)
                SDL_DestroyTexture(extra);
            sky = asset(name, "-sky");
            sprite = asset(r->action == PICKS ? "tube" : name, "");
            extra = r->action == PICKS ? asset("games", "") : NULL;
        }
        if (sky)
            fill_art(sky, output_rect(x, 96, width, 183));
        if (extra) {
            fit(sprite, x + 16, 108, width * 161 / 275, 147);
            fit(extra, x + width * 119 / 275, 165, width * 142 / 275, 110);
        } else
            fit(sprite, x + 19, 105, width - 38, 160);
        rect(x, 277, width, 3, ACCENT);
        text(normal, r->title, x + 16, 292, width - 29, ACCENT);
        wrap(r->detail, x + 16, 322, width - 31, 3, INK);
    } else {
        fit(cover, x + 10, 106, width - 20, 214);
        text(small, r->title, x + 11, 334, width - 21, INK);
        text(small, r->detail, x + 11, 358, width - 21, ACCENT);
    }
}

static void popup(const char *heading, const char *line)
{
    int x = center_offset();
    rect(x + 62, 170, 516, 140, ACCENT);
    rect(x + 65, 173, 510, 134, PANEL);
    text(normal, heading, x + 86, 190, 468, ACCENT);
    wrap(line, x + 86, 229, 466, 3, INK);
}

static void draw_confirmation(const char *prompt, const char *action, const char *cancel,
                              const char *detail)
{
    const int x = (canvas_width - 500) / 2, y = 160;
    SDL_SetRenderDrawBlendMode(screen, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(screen, 0, 0, 0, 168);
    SDL_RenderFillRect(screen, NULL);
    SDL_SetRenderDrawBlendMode(screen, SDL_BLENDMODE_NONE);

    rect(x + 5, y + 7, 500, 160, 0x000000);
    rect(x, y, 500, 160, RULE);
    rect(x + 2, y + 4, 496, 154, PANEL);
    rect(x, y, 500, 4, ACCENT);
    text(normal, prompt, x + 24, y + (detail ? 18 : 29), 452, INK);
    if (detail)
        text(small, detail, x + 24, y + 46, 452, GRAY);
    rect(x + 24, y + 74, 452, 1, RULE);

    const int buttons_y = y + 94;
    rect(x + 24, buttons_y, 218, 43, ACCENT);
    button_cap(x + 39, buttons_y + 10, "A", BG, ACCENT);
    text(normal, action, x + 74, buttons_y + 9, 153, BG);

    rect(x + 258, buttons_y, 218, 43, RULE);
    rect(x + 260, buttons_y + 2, 214, 39, BG);
    button_cap(x + 273, buttons_y + 10, "B", RULE, INK);
    text(normal, cancel, x + 308, buttons_y + 9, 153, INK);
}

void draw(void)
{
    bool home = page->action == HOME;
    header(home ? NULL : page->title);
    if (field) {
        int left = center_offset();
        bool search = field == STREAM_SEARCH;
        const char *label = search ? "Search Stream" : field == ENTER_PIN ? "Six-digit pairing code" : "Server IP and port";
        text(normal, label, left + 94, 106, 480, INK);
        rect(left + 94, 142, 452, 40, PANEL);
        text(big, edit, left + 110, 150, 427, ACCENT);
        int cols = search ? 8 : 4, step = search ? 57 : 115;
        for (int i = 0; keys[i]; i++) {
            int x = left + 94 + (i % cols) * step, y = 197 + (i / cols) * (search ? 33 : 48);
            char key[2] = {keys[i] == ' ' ? '_' : keys[i], 0};
            rect(x, y, step - 6, search ? 29 : 40, i == keypos ? ACCENT : PANEL);
            text(search ? normal : big, key, x + (search ? 18 : 45), y + (search ? 3 : 7),
                 search ? 25 : 40, i == keypos ? BG : INK);
        }
        text(small, search ? "Press Start to search" : "Press Start to accept", left + 94, search ? 371 : 357, 450, GRAY);
        hint(35, "A", "Type");
        hint(208 + center_offset(), "X", "Erase");
        hint(canvas_width - 209, "B", "Cancel");
    } else if (page->action == PICKS) {
        picks();
    } else {
        int top = 96, visible = 9;
        if (page->action == FILE_BROWSER || page->action == FILE_ACTIONS) {
            text(small, !strcmp(page->url, "/") ? "Xbox drives" : page->url, 37, 101,
                 canvas_width - 74, GRAY);
            top = 128;
            visible = 8;
        } else if (page->action == PAIR || page->action == FTP_SETTINGS) {
            const char *help = page->action == PAIR
                                   ? "Open Players in Tater Tube Server and create a pairing code for this Xbox."
                                   : "Use passive FTP on your local network. Transfers are unencrypted.";
            wrap(help, 37,
                 102, 548, 3, GRAY);
            top = 177;
            visible = 6;
        }
        int active = page->selected;
        if (active >= count)
            active = page->selected = count ? count - 1 : 0;
        if (active < scroll)
            scroll = active;
        if (active >= scroll + visible)
            scroll = active - visible + 1;
        scroll = SDL_max(0, SDL_min(scroll, count - visible));
        bool split = count && (home || cover);
        int width = split ? 281 + center_offset() : canvas_width - 71;
        for (int i = scroll; i < count && i < scroll + visible; i++) {
            Row *r = rows + i;
            bool on = i == active;
            int y = top + (i - scroll) * 33;
            unsigned fg = on ? BG : INK;
            if (on)
                rect(34, y, width, 31, ACCENT);
            else if ((i - scroll) % 2 == 0)
                rect(34, y, width, 31, PANEL);
            if (home || page->action == SETTINGS || page->action == GAMES)
                icon(symbol(r->action), 43, y + 3, fg);
            else if (r->favorite)
                icon(ICON_PICKS, 43, y + 3, on ? BG : ACCENT);
            bool indent = home || page->action == SETTINGS || page->action == GAMES || r->favorite;
            int x = indent ? 77 : 46;
            bool detail = !split && *r->detail;
            int space = detail ? ((int)strlen(r->detail) * 10 + 18) : 0;
            if (space > 221)
                space = 221;
            text(normal, r->title, x, y + 5, width - (x - 34) - 10 - space, fg);
            if (detail)
                text(small, r->detail, 34 + width - space, y + 7, space - 6, on ? BG : GRAY);
        }
        if (!count) {
            const char *empty = "Nothing here yet. Press X to refresh.";
            switch (page->action) {
            case FILE_BROWSER: empty = "This folder is empty."; break;
            case PICKS: empty = "No picks are available yet. Press X to check again."; break;
            case STREAM_MENU: empty = "Enable Newznab Stream on Tater Tube Server, then press X to refresh."; break;
            case STREAM_ITEMS: empty = "No matching streams. Press B to go back."; break;
            case STREAM_FILES: empty = "The server did not find a playable video."; break;
            case AIR: empty = "No stations. Check Over The Air in server settings."; break;
            case CHANNELS: empty = "No live channels. Check Tube TV on the server."; break;
            default: break;
            }
            wrap(empty, 42, 145, 540, 3, GRAY);
        }
        if (split)
            panel(&rows[active]);
        if (count > visible) {
            int length = visible * 33;
            int thumb = length * visible / count;
            if (thumb < 8)
                thumb = 8;
            rect(36 + width, top, 3, length, RULE);
            rect(36 + width, top + (length - thumb) * scroll / (count - visible), 3, thumb, ACCENT);
        }
        hint(35, "A", page->action == FILE_ACTIONS ? "Select" : "Open");
        if (page->action == FILE_BROWSER) {
            hint(160, "X", *file_clipboard && strcmp(page->url, "/") ? "Paste" : "Refresh");
            if (count && strcmp(page->url, "/"))
                hint(307 + center_offset(), "Y", "Actions");
        } else if (page->action == AIR) {
            hint(187 + center_offset(), "X", "Refresh");
        } else if (home && !(prefs.hidden & HIDE_GAMES))
            hint(195 + center_offset(), "X", "Games");
        else if (!choosing_offline() && count && rows[active].action == ROM)
            hint(187 + center_offset(), "Y", "Favorite");
        else if ((page->action >= XBOX_LIST && page->action <= PICKS) || page->action == STREAM_MENU)
            hint(187 + center_offset(), "X", "Refresh");
        hint(canvas_width - (page->action == FILE_BROWSER ? 126 : 219), "B", home ? "Settings" : "Back");
        if (choosing_offline()) {
            if (page->action == OFFLINE_SYNC)
                hint_at(35, 445, "X", "Clear offline data", 200);
            hint_at(page->action == OFFLINE_SYNC ? 323 : 35, 445,
                    "Y", "Sync selected", 170);
        }
    }
    if (*message)
        popup("Tater Tube Retro", message);
    if (question)
        draw_confirmation(question, confirm_label, "Cancel", NULL);
    SDL_RenderPresent(screen);
}

void draw_display_preview(const char *mode, unsigned seconds)
{
    char heading[80], line[64];
    snprintf(heading, sizeof(heading), "Keep %s?", mode);
    snprintf(line, sizeof(line), "Reverting in %u second%s", seconds, seconds == 1 ? "" : "s");
    header("Display");
    draw_confirmation(heading, "Keep", "Revert", line);
    SDL_RenderPresent(screen);
}

static void present_launch_frame(void)
{
#ifndef HOST
    XVideoWaitForVBlank();
#endif
    SDL_RenderPresent(screen);
#ifndef HOST
    XVideoWaitForVBlank();
#endif
}

static bool stop_launch_audio(void)
{
    if (!stop_menu_audio())
        return false;
    // Close the device before reboot so audio DMA has finished.
    release_audio();
    return true;
}

static void clear_launch_frame(void)
{
    SDL_SetRenderDrawColor(screen, 0, 0, 0, 255);
    SDL_RenderClear(screen);
}

bool prepare_launch(void)
{
    ftp_stop();
    bool audio_stopped = stop_launch_audio();
    clear_launch_frame();
    present_launch_frame();
    return audio_stopped;
}

void prepare_game_handoff(void (*checkpoint)(const char *))
{
    checkpoint("Presenting the final black frame");
    clear_launch_frame();
    SDL_RenderPresent(screen);
    // Give the blank frame time to scan out without waiting on a vblank IRQ.
    SDL_Delay(50);
    checkpoint("Stopping the FTP service");
    ftp_stop();
    checkpoint("Stopping Xbox menu audio");
    stop_launch_audio();
}

void draw_stellar_loading(const char *title)
{
    draw_game_launch(title, "XBOX GAME", "Starting your game...");
}

static void uppercase_ascii(char *value)
{
    for (; *value; ++value)
        if (*value >= 'a' && *value <= 'z') *value -= 'a' - 'A';
}

void draw_game_launch(const char *title, const char *kind, const char *detail)
{
    const int x = center_offset();
    const char *name = title && *title ? title : "Starting game";
    SDL_SetRenderDrawColor(screen, BG >> 16, BG >> 8, BG, 255);
    SDL_RenderClear(screen);
    rect(x + 36, 38, 3, 19, ACCENT);
    text(normal, "TATER TUBE RETRO", x + 48, 37, 340, INK);
    rect(x + 36, 96, 568, 324, RULE);
    rect(x + 37, 97, 566, 322, PANEL);
    rect(x + 37, 97, 566, 3, ACCENT);
    text(small, kind && *kind ? kind : "GAME", x + 56, 130, 320, ACCENT);
    const char *end = name, *word = NULL;
    for (int i = 0; *end && i < 23; ++i) {
        if (*end == ' ') word = end;
        ++end;
        while (*end && ((unsigned char)*end & 0xc0) == 0x80) ++end;
    }
    if (*end && word && word > name) end = word;
    char first[128];
    size_t length = (size_t)(end - name);
    if (length >= sizeof(first)) length = sizeof(first) - 1;
    memcpy(first, name, length);
    first[length] = 0;
    uppercase_ascii(first);
    text(big, first, x + 56, 177, 314, INK);
    while (*end == ' ') ++end;
    if (*end) {
        char second[200];
        SDL_strlcpy(second, end, sizeof(second));
        uppercase_ascii(second);
        text(big, second, x + 56, 210, 314, INK);
    }
    text(normal, detail && *detail ? detail : "Preparing your game...",
         x + 56, 315, 310, GRAY);
    rect(x + 56, 361, 286, 4, RULE);
    rect(x + 56 + (SDL_GetTicks() / 110 % 5) * 57, 361, 47, 4, ACCENT);
    rect(x + 402, 118, 174, 270, BG);
    rect(x + 403, 119, 172, 268, RULE);
    rect(x + 404, 120, 170, 266, BG);
    if (cover) fit(cover, x + 409, 125, 160, 256);
    else text(small, "READY TO PLAY", x + 421, 250, 147, GRAY);
    SDL_RenderPresent(screen);
    SDL_Delay(250);
}

void busy(const char *what, const char *pending, uint64_t pos, uint64_t total)
{
    int x = center_offset();
    header("Tater Tube Retro");
    rect(x + 66, 143, 508, 188, PANEL);
    icon(ICON_GAMES, x + 90, 172, ACCENT);
    text(big, what, x + 128, 169, 433, INK);
    rect(x + 91, 226, 457, 18, BG);
    int chunks = total ? (int)(30.0 * pos / total) : 0;
    int moving = SDL_GetTicks() / 80 % 30;
    for (int i = 0; i < 30; i++)
        rect(x + 95 + 15 * i, 230, 12, 10,
             (total ? i < chunks : ((moving - i + 30) % 30 < 5)) ? ACCENT : RULE);
    char label[80];
    if (total >= (100u << 20))
        snprintf(label, sizeof(label), "%u MB / %u MB   %d%%", (unsigned)(pos >> 20),
                 (unsigned)(total >> 20), (int)(100.0 * pos / total));
    else if (total)
        snprintf(label, sizeof(label), "%u KB / %u KB   %d%%", (unsigned)(pos / 1024),
                 (unsigned)(total / 1024), (int)(100.0 * pos / total));
    else if (pos)
        snprintf(label, sizeof(label), "%u KB received", (unsigned)(pos / 1024));
    else
        SDL_strlcpy(label, pending, sizeof(label));
    text(small, label, x + 92, 269, 443, GRAY);
    hint(canvas_width - 212, "B", "Cancel");
    SDL_RenderPresent(screen);
}

void draw_channel_error(const char *section, const char *title, const char *detail)
{
    header(section);
    popup(title, detail);
    hint(35, "A", "Retry");
    hint(196 + center_offset(), "D-PAD", "Channel");
    hint(canvas_width - 135, "B", "Back");
    SDL_RenderPresent(screen);
}

void tape_fallback_art(TapeDeckView *view)
{
    view->background = asset("tape", "-sky");
    view->sprite = asset("tape", "");
}

static void tape_time(char text[20], unsigned ms)
{
    unsigned seconds = ms / 1000;
    snprintf(text, 20, "%u:%02u", seconds / 60, seconds % 60);
}

static void tape_disk(int x, int y, int radius, unsigned color)
{
    for (int dy = -radius; dy <= radius; ++dy) {
        int dx = radius;
        while (dx * dx + dy * dy > radius * radius)
            --dx;
        rect(x - dx, y + dy, 2 * dx + 1, 1, color);
    }
}

static void tape_cassette_body(int x, int y, int width, const char *album, char side)
{
    static const unsigned stripes[] = {0xffb735, 0xff7900, 0xf04223, 0xbc2934};
    const unsigned paper = 0xffefd2, ink = 0x231e28;
    rect(x, y, width, 146, 0x6d6972);
    rect(x + 2, y + 2, width - 4, 142, 0x34313a);
    for (int i = 5; i < width - 4; i += 4)
        rect(x + i, y + 5, 1, 137, 0x25232c);
    rect(x + 13, y + 9, width - 26, 111, ink);
    rect(x + 16, y + 12, width - 32, 105, paper);
    for (unsigned i = 0; i < SDL_arraysize(stripes); ++i)
        rect(x + 17, y + 46 + i * 13, width - 34, 13, stripes[i]);
    char side_text[] = {side, 0};
    rect(x + 23, y + 18, 24, 25, ink);
    text(normal, side_text, x + 29, y + 18, 15, paper);
    int title_width = SDL_min(label_width(normal, album), width - 114);
    text(normal, album, x + (width - title_width) / 2, y + 17, title_width, ink);
    rect(x + 55, y + 40, width - 111, 1, 0xa79378);
    text(small, "C60", x + width - 52, y + 21, 34, ink);

    int window = width * 5 / 8;
    int window_x = x + (width - window) / 2;
    rect(window_x + 8, y + 47, window - 16, 49, ink);
    tape_disk(window_x + 19, y + 71, 24, ink);
    tape_disk(window_x + window - 19, y + 71, 24, ink);
    rect(x + width * 3 / 8, y + 53, width / 4, 36, 0xac9579);
    rect(x + width * 3 / 8, y + 62, width / 4, 24, 0x877560);
    for (int i = 0; i < 9; ++i)
        rect(x + width * 3 / 8 + 6 + i * (width / 43), y + 55, 2, i % 4 == 0 ? 8 : 4, paper);
    for (int reel = 0; reel < 2; ++reel) {
        int cx = x + (reel ? 3 : 1) * width / 4, cy = y + 71;
        tape_disk(cx, cy, 21, 0x65616a);
        tape_disk(cx, cy, 18, 0x16141b);
        tape_disk(cx, cy, 15, paper);
        tape_disk(cx, cy, 8, 0x211d26);
    }

    text(small, "TYPE I", x + 25, y + 100, 69, ink);
    text(small, "NORMAL BIAS", x + width - 135, y + 100, 116, ink);
    for (int i = 0; i < 7; ++i)
        rect(x + width / 2 - 35 + i * 10, y + 106, 8, 6, i < 3 ? 0x514943 : stripes[i - 3]);
    rect(x + width / 5, y + 123, width * 3 / 5, 20, 0x222028);
    for (int i = 0; i < 5; ++i)
        rect(x + width / 5 + 6, y + 125 + i * 3, width * 3 / 5 - 12, 1, RULE);
    for (int i = 0; i < 4; ++i) {
        tape_disk(x + width / 4 + i * width / 6, y + 135, 5, BG);
        int screw_x = x + ((i & 1) ? width - 8 : 8);
        int screw_y = y + ((i & 2) ? 137 : 9);
        tape_disk(screw_x, screw_y, 3, 0xa29c91);
        rect(screw_x - 2, screw_y, 5, 1, ink);
    }
}

static void tape_cassette_spokes(int x, int y, int width, unsigned phase)
{
    static const int spokes[12][2] = {{0,-13}, {7,-11}, {11,-7}, {13,0}, {11,7}, {7,11},
                                      {0,13}, {-7,11}, {-11,7}, {-13,0}, {-11,-7}, {-7,-11}};
    for (int reel = 0; reel < 2; ++reel) {
        int cx = x + (reel ? 3 : 1) * width / 4, cy = y + 71;
        for (int spoke = 0; spoke < 6; ++spoke) {
            const int *point = spokes[(phase + reel + spoke * 2) % 12];
            rect(cx + point[0] - 2, cy + point[1] - 2, 5, 5, 0x231e28);
        }
    }
}

static struct {
    SDL_Texture *cassette, *meter;
    int track, cassette_width, meter_span;
    char side;
    char album[200];
    bool cassette_failed, meter_failed;
} tape_cache = {.track = -1};

static SDL_Texture *tape_render_cache(int width, int height, bool cassette,
                                      const char *album, char side)
{
    SDL_Rect bounds = output_rect(0, 0, width, height);
    SDL_Texture *texture = SDL_CreateTexture(screen, SDL_PIXELFORMAT_ARGB8888,
                                             SDL_TEXTUREACCESS_TARGET, bounds.w, bounds.h);
    if (!texture)
        return NULL;
    SDL_Texture *previous = SDL_GetRenderTarget(screen);
    if (SDL_SetRenderTarget(screen, texture)) {
        SDL_DestroyTexture(texture);
        return NULL;
    }
    SDL_SetRenderDrawColor(screen, 0, 0, 0, 0);
    SDL_RenderClear(screen);
    if (cassette)
        tape_cassette_body(0, 0, width, album, side);
    else {
        enum { columns = (TAPE_BANDS - 1) * 3 + 1 };
        for (int i = 0; i < columns; ++i) {
            int left = width * i / columns;
            int right = width * (i + 1) / columns;
            for (int step = 0; step < 12; ++step)
                rect(left, 55 - step * 5, SDL_max(1, right - left - 2), 3, 0x282733);
        }
    }
    SDL_SetRenderTarget(screen, previous);
    SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
    return texture;
}

static void tape_cassette(int x, int y, int width, int track, const char *album,
                          char side, unsigned phase)
{
    if (tape_cache.track != track || tape_cache.cassette_width != width ||
        tape_cache.side != side || strcmp(tape_cache.album, album)) {
        SDL_DestroyTexture(tape_cache.cassette);
        tape_cache.cassette = NULL;
        tape_cache.cassette_failed = false;
        tape_cache.track = track;
        tape_cache.cassette_width = width;
        tape_cache.side = side;
        SDL_strlcpy(tape_cache.album, album, sizeof(tape_cache.album));
    }
    if (!tape_cache.cassette && !tape_cache.cassette_failed) {
        tape_cache.cassette = tape_render_cache(width, 146, true, album, side);
        tape_cache.cassette_failed = !tape_cache.cassette;
    }
    if (tape_cache.cassette) {
        SDL_Rect area = output_rect(x, y, width, 146);
        SDL_RenderCopy(screen, tape_cache.cassette, NULL, &area);
    } else
        tape_cassette_body(x, y, width, album, side);
    tape_cassette_spokes(x, y, width, phase);
}

static void tape_meter_grid(int x, int span)
{
    if (tape_cache.meter_span != span) {
        SDL_DestroyTexture(tape_cache.meter);
        tape_cache.meter = NULL;
        tape_cache.meter_failed = false;
        tape_cache.meter_span = span;
    }
    if (!tape_cache.meter && !tape_cache.meter_failed) {
        tape_cache.meter = tape_render_cache(span, 60, false, NULL, 0);
        tape_cache.meter_failed = !tape_cache.meter;
    }
    if (tape_cache.meter) {
        SDL_Rect area = output_rect(x, 295, span, 60);
        SDL_RenderCopy(screen, tape_cache.meter, NULL, &area);
    } else {
        enum { columns = (TAPE_BANDS - 1) * 3 + 1 };
        for (int i = 0; i < columns; ++i) {
            int left = x + span * i / columns;
            int right = x + span * (i + 1) / columns;
            for (int step = 0; step < 12; ++step)
                rect(left, 350 - step * 5, SDL_max(1, right - left - 2), 3, 0x282733);
        }
    }
}

static void tape_line(int x1, int y1, int x2, int y2, unsigned color)
{
    SDL_Rect start = output_rect(x1, y1, 1, 1), end = output_rect(x2, y2, 1, 1);
    SDL_SetRenderDrawColor(screen, color >> 16, color >> 8, color, 255);
    SDL_RenderDrawLine(screen, start.x, start.y, end.x, end.y);
    SDL_RenderDrawLine(screen, start.x, start.y + 1, end.x, end.y + 1);
}

static void tape_transport_icon(int x, int y, int symbol, unsigned color)
{
    if (symbol == 1 || symbol == 2) {
        bool next = symbol == 2;
        rect(x + (next ? 15 : 0), y + 2, 3, 14, color);
        for (int row = 0; row < 14; ++row) {
            int width = 2 + 2 * SDL_min(row, 13 - row);
            rect(x + (next ? 0 : 19 - width), y + 2 + row, width, 1, color);
        }
    } else if (symbol == 3) {
        tape_line(x, y + 4, x + 22, y + 15, color);
        tape_line(x, y + 15, x + 22, y + 4, color);
        tape_line(x + 17, y, x + 22, y + 4, color);
        tape_line(x + 17, y + 11, x + 22, y + 15, color);
    } else if (symbol == 4) {
        tape_line(x + 2, y + 5, x + 21, y + 5, color);
        tape_line(x + 21, y + 5, x + 21, y + 13, color);
        tape_line(x + 21, y + 13, x + 2, y + 13, color);
        tape_line(x + 2, y + 13, x + 2, y + 6, color);
        tape_line(x + 17, y + 1, x + 21, y + 5, color);
        tape_line(x + 6, y + 17, x + 2, y + 13, color);
    }
}

static void tape_button_card(int x, int width, const char *key, const char *label,
                             int symbol, bool primary, bool selected)
{
    unsigned foreground = primary ? BG : selected ? ACCENT : INK;
    rect(x, 416, width, 52, primary ? ACCENT : selected ? 0x3e2a2a : PANEL);
    rect(x, 416, width, 3, primary ? 0xe95b28 : 0x353440);
    rect(x, 464, width, 4, primary ? 0xa73513 : 0x19181f);
    int label_size = *label ? label_width(normal, label) : 0;
    int size = (*key ? 29 : 0) + (symbol ? 23 : 0) + label_size;
    int left = x + (width - size) / 2;
    if (*key) {
        tape_disk(left + 12, 442, 12, foreground);
        text(small, key, left + 7, 432, 13, primary ? ACCENT : BG);
        left += 29;
    }
    if (symbol) {
        tape_transport_icon(left, 433, symbol, foreground);
    } else if (*label) {
        text(normal, label, left, 429, width - (left - x) - 3, foreground);
    }
}

void mixtape(const TapeDeckView *view)
{
    const Row *track = &rows[view->order[view->current]];
    int span = canvas_width == UI_SD_WIDTH ? UI_SD_WIDTH - 42 : canvas_width * 5 / 6;
    int x = (canvas_width - span) / 2;
    SDL_SetRenderDrawColor(screen, 0x15, 0x14, 0x1c, 255);
    SDL_RenderClear(screen);
    SDL_Rect glyph = {0, ICON_TAPE * ICON_TEXTURE_SIZE, ICON_TEXTURE_SIZE, ICON_TEXTURE_SIZE};
    SDL_Rect glyph_area = output_rect(x + 2, 12, 36, 33);
    SDL_SetTextureColorMod(icon_atlas, ACCENT >> 16, ACCENT >> 8, ACCENT);
    SDL_RenderCopy(screen, icon_atlas, &glyph, &glyph_area);
    text(logo, "TAPE DECK", x + 48, 10, span - 140, INK);
    header_clock(x + span, 20);
    rect(x, 54, span, 2, RULE);

    if (view->queue_open) {
        static const char *const repeats[] = {"[Y] Repeat Off", "[Y] Repeat All", "[Y] Repeat One"};
        const char *repeat = repeats[view->repeat];
        text(normal, "Play Queue", x, 67, span - 160, INK);
        int repeat_width = label_width(small, repeat);
        text(small, repeat, x + span - repeat_width, 70, repeat_width + 2,
             view->repeat == TAPE_REPEAT_OFF ? GRAY : ACCENT);
        enum { visible = 6 };
        int first = SDL_max(0, SDL_min(view->cursor - 2, view->count - visible));
        for (int i = first; i < view->count && i < first + visible; ++i) {
            int y = 103 + (i - first) * 42;
            bool selected = i == view->cursor;
            const Row *item = &rows[view->order[i]];
            if (selected || i % 2 == 0)
                rect(x, y, span, 40, selected ? ACCENT : 0x222229);
            char index[12], length[20];
            snprintf(index, sizeof(index), "%02d", i + 1);
            if (i == view->current)
                text(small, ">", x + 10, y + 10, 20, selected ? BG : ACCENT);
            else
                text(small, index, x + 8, y + 11, 48, selected ? BG : GRAY);
            text(normal, item->title, x + 51, y + 8, span - 129, selected ? BG : INK);
            if (item->duration_seconds) {
                tape_time(length, item->duration_seconds * 1000u);
                int time_width = label_width(small, length);
                text(small, length, x + span - time_width - 9, y + 11, time_width + 1, selected ? BG : GRAY);
            }
        }
    } else {
        enum { art_size = 216, art_top = 68 };
        rect(x, art_top, art_size, art_size, PANEL);
        if (view->artwork)
            fill_art(view->artwork, output_rect(x, art_top, art_size, art_size));
        else if (view->background && view->sprite) {
            fill_art(view->background, output_rect(x, art_top, art_size, art_size));
            fit(view->sprite, x, art_top, art_size, art_size);
        } else
            icon(ICON_TAPE, x + 96, 164, ACCENT);
        int details = x + art_size + 19, available = span - art_size - 19;
        text(big, track->title, details, 69, available, INK);
        char position[24];
        snprintf(position, sizeof(position), "%02d / %02d", view->current + 1, view->count);
        const char *state = view->loading ? "Loading" : view->winding ? "Seeking" : position;
        int state_width = label_width(small, state);
        text(small, state, x + span - state_width, 105, state_width + 2, view->winding ? ACCENT : GRAY);
        text(normal, *track->detail ? track->detail : "Unknown artist",
             details, 101, available - state_width - 14, ACCENT);
        const char *album = track->album && *track->album ? track->album : page->title;
        unsigned phase = view->position_ms / (view->winding ? 37 : 80) + 120;
        tape_cassette(details, 138, SDL_min(408, available), view->order[view->current], album,
                      view->order[view->current] < (view->count + 1) / 2 ? 'A' : 'B', phase);
        enum { columns = (TAPE_BANDS - 1) * 3 + 1 };
        tape_meter_grid(x, span);
        for (int i = 0; i < columns; ++i) {
            unsigned band = i / 3, part = i % 3;
            unsigned level = view->levels[band];
            if (part)
                level = (level * (3 - part) + view->levels[band + 1] * part) / 3;
            if (view->paused || view->winding || view->loading)
                level = 0;
            int left = x + span * i / columns;
            int right = x + span * (i + 1) / columns;
            for (unsigned step = 0; step < level; ++step) {
                unsigned ink = step >= 9 ? 0xffefd2 : step < 3 && prefs.color == 0 ? 0xc83916 : ACCENT;
                rect(left, 350 - step * 5, SDL_max(1, right - left - 2), 3, ink);
            }
        }
    }

    char elapsed[20], duration[20] = "--:--";
    unsigned total_ms = track->duration_seconds * 1000u;
    tape_time(elapsed, view->position_ms);
    if (total_ms)
        tape_time(duration, total_ms);
    int elapsed_width = label_width(small, elapsed), duration_width = label_width(small, duration);
    text(small, elapsed, x, 371, elapsed_width + 2, INK);
    text(small, duration, x + span - duration_width, 371, duration_width + 2, GRAY);
    int track_left = x + elapsed_width + 13, track_width = span - elapsed_width - duration_width - 26;
    rect(track_left, 379, track_width, 5, RULE);
    if (total_ms) {
        int progress = (int)((uint64_t)track_width * SDL_min(view->position_ms, total_ms) / total_ms);
        rect(track_left, 379, progress, 5, ACCENT);
        rect(track_left + SDL_min(progress, track_width - 5), 373, 5, 17, INK);
    }
    rect(x, 406, span, 2, RULE);

    const int shuffle_width = span * 16 / 100;
    const int skip_width = span * 14 / 100;
    const int play_width = span * 29 / 100;
    int left = x;
    tape_button_card(left, shuffle_width - 6, "Y", "", view->queue_open ? 4 : 3, false,
                     view->queue_open ? view->repeat != TAPE_REPEAT_OFF : view->shuffled);
    left += shuffle_width;
    tape_button_card(left, skip_width - 6, "", "", 1, false, false);
    left += skip_width;
    tape_button_card(left, play_width - 6, "A", view->queue_open ? "Pick" : view->paused ? "Play" : "Pause",
                     0, true, true);
    left += play_width;
    tape_button_card(left, skip_width - 6, "", "", 2, false, false);
    left += skip_width;
    tape_button_card(left, x + span - left, "X", view->queue_open ? "Deck" : "Queue", 0, false, view->queue_open);
    SDL_RenderPresent(screen);
}
