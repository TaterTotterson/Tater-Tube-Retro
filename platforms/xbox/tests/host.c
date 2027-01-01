// Run from a temporary copy of the package. Never use real pairing data.
#include <assert.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../main.c"
#include "../media.c"
#include <SDL_image.h>
#include <SDL_ttf.h>

static int offline_events_received;
static bool receive_offline_event(const char *body)
{
    if (strcmp(body, "{\"positionMs\":12000}")) return false;
    ++offline_events_received;
    return true;
}
static bool reject_offline_event(const char *body)
{
    (void)body;
    return false;
}

const char *launch_pc(void)
{
    return "launch";
}
const char *launch_game(const Game *g)
{
    (void)g;
    return "launch";
}
static void ignore_launch_checkpoint(const char *stage)
{
    (void)stage;
}
void write_app_checkpoint(const char *filename, const char *stage)
{
    (void)filename;
    (void)stage;
}
const char *launch_rom(const Game *g, const char *system, const char *id)
{
    (void)id;
    (void)g;
    (void)system;
    return "launch";
}
const char *launch_cached_xbox(const char *path, const char *id, const char *title)
{
    (void)id;
    (void)title;
    (void)path;
    return NULL;
}

const char *launch_shortcut(const char *path, const char *title)
{
    (void)title;
    (void)path;
    return "launch";
}

const char *launch_xbe(const char *path, const char *absolute)
{
    return !strcmp(path, absolute) && exists(path) ? "launch" : "missing";
}

static Response fixture;
static void json_reply(const char *payload)
{
    memset(&fixture, 0, sizeof(fixture));
    fixture.known = true;
    fixture.fill = fixture.total = strlen(payload);
    assert(fixture.fill < sizeof(fixture.buffer));
    memcpy(fixture.buffer, payload, fixture.fill);
}
static Uint32 rgb_at(SDL_Surface *surface, int x, int y)
{
    const Uint32 *row = (const Uint32 *)((const char *)surface->pixels + y * surface->pitch);
    return row[x] & 0xffffff;
}

static void check_home_art(SDL_Surface *surface)
{
    const double scale = (double)surface->h / UI_HEIGHT;
    const double scale_x = (double)surface->w / ui_width();
    const int tape_x = (int)((ui_width() == UI_SD_WIDTH ? 38.0 : 39.0) * scale_x);
    const int tube_x = (int)((ui_width() == UI_SD_WIDTH ? 46.0 : 47.0) * scale_x);

    // Both cassette and TV glyphs have a continuous two-pixel vertical
    // border. Check the interior so fractional-scale gaps fail here.
    for (int y = (int)(52 * scale); y < (int)(61 * scale); ++y)
        assert(rgb_at(surface, tape_x, y) == 0xff4a00);
    for (int y = (int)(140 * scale); y < (int)(149 * scale); ++y)
        assert(rgb_at(surface, tube_x, y) == 0x101015);

    TTF_Font *logo = TTF_OpenFont("font.ttf", (int)(30 * scale + 0.5));
    assert(logo);
    TTF_SetFontStyle(logo, TTF_STYLE_BOLD | TTF_STYLE_ITALIC);
    int title_width;
    assert(!TTF_SizeUTF8(logo, "TATER TUBE", &title_width, NULL));
    TTF_CloseFont(logo);

    const int title_x = (int)(70 * scale_x + .5);
    const int clock_x = (int)((ui_width() - 116) * scale_x + .5);
    int text_right = title_x, badge_left = clock_x;
    for (int y = (int)(37 * scale); y < (int)(70 * scale); ++y) {
        for (int x = title_x; x < clock_x; ++x) {
            Uint32 pixel = rgb_at(surface, x, y);
            if (pixel == 0xfaf7ed && x > text_right)
                text_right = x;
            if (pixel == 0xff4a00 && x < badge_left)
                badge_left = x;
        }
    }

    assert(text_right >= title_x + title_width - (int)(8 * scale));
    assert(badge_left < clock_x && badge_left - text_right >= (int)(8 * scale));

    int first_band[2];
    for (int i = 0; i < 2; ++i) {
        const int y = (int)((i ? 66 : 43) * scale + .5);
        int x = text_right + 1;
        while (x < clock_x && rgb_at(surface, x, y) != 0xff4a00)
            ++x;
        first_band[i] = x;
        assert(x < clock_x && rgb_at(surface, x + (int)(2 * scale_x), y) == 0xff4a00);
        assert(rgb_at(surface, x + (int)(6 * scale_x), y) == 0x101015);
        assert(rgb_at(surface, x + (int)(11 * scale_x), y) == 0xff4a00);
    }
    assert(first_band[0] - first_band[1] >= (int)(3 * scale_x));
}

static void capture(const char *name)
{
    draw();
    int width, height;
    assert(!SDL_GetRendererOutputSize(screen, &width, &height));
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, width, height, 32, SDL_PIXELFORMAT_ARGB8888);
    assert(!SDL_RenderReadPixels(screen, NULL, s->format->format, s->pixels, s->pitch));
    if (!strcmp(name, "home.png"))
        check_home_art(s);
    assert(!IMG_SavePNG(s, name));
    SDL_FreeSurface(s);
}

#define ID "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff"
#define FILEID "aabbccddeeff0011223344556677889900112233445566778899aabbccddeeff"

static unsigned bundle_transfers;

static void check_large_stream_length(void)
{
    const uint64_t boundary = UINT64_C(1) << 32;
    Response stream = {.fd = -1, .known = true, .total = boundary + 1,
                       .received = boundary - 1, .fill = 3, .buffer = {10, 20, 30}};
    unsigned char data[3];
    assert(receive(&stream, data, sizeof(data)) == 2);
    assert(data[0] == 10 && data[1] == 20 && stream.received == boundary + 1);
    assert(!receive(&stream, data, sizeof(data)));
}
static bool fixture_transfer(const char *id, const char *version, unsigned size, const char *path)
{
    (void)version;
    static const char cue[] = "FILE \"Long named directory/Disc long track name.bin\" BINARY\n"
                              "  TRACK 01 MODE1/2352\n"
                              "    INDEX 01 00:00:00\n";
    const char *data = !strcmp(id, FILEID) ? cue : "demo";
    assert(strlen(data) == size);
    FILE *file = fopen(path, "wb");
    assert(file && fputs(data, file) != EOF && !fclose(file));
    bundle_transfers++;
    return true;
}

static void check_new_systems(void)
{
    assert(emulator_file_type(emulator_for("gba"), ".GBA"));
    assert(!emulator_file_type(emulator_for("psx"), ".m3u"));
    assert(!emulator_file_type(emulator_for("nes"), ".xbe"));

    reset_rows();
    char catalog[1200];
    snprintf(catalog, sizeof(catalog), "{\"data\":{\"games\":[{\"id\":\"%s\",\"title\":\"Disc\","
             "\"system\":\"psx\",\"files\":[{\"id\":\"%s\",\"name\":\"Disc.cue\","
             "\"size\":%u,\"version\":\"v1\"},{\"id\":\"%s\","
             "\"name\":\"Long named directory/Disc long track name.bin\",\"size\":4,"
             "\"version\":\"v2\"}]}]}}", ID, FILEID, 91u, ID);
    json_reply(catalog);
    assert(read_rows(&fixture, SYSTEM_LIST, "psx") && count == 1);
    Download *disc = (Download *)(void *)rows[0].link;
    assert(disc->track_count == 1);
    const char *cue = "FILE \"Long named directory/Disc long track name.bin\" BINARY\n"
                      "  TRACK 01 MODE1/2352\n"
                      "    INDEX 01 00:00:00\n";
    disc->size = (unsigned)strlen(cue);
    Game game = {.system = SNES};
    assert(!prepare_game_bundle(disc, &game, fixture_transfer));
    assert(bundle_transfers == 2 && strstr(game.path, "/tt-0011223344556677"));
    FILE *file = fopen(game.path, "rb");
    assert(file);
    char line[100] = "";
    assert(fgets(line, sizeof(line), file));
    fclose(file);
    assert(!strcmp(line, "FILE \"track-01.bin\" BINARY\r\n"));
    assert(!prepare_game_bundle(disc, &game, fixture_transfer) && bundle_transfers == 2);
    assert(!remove("roms/disc/track-01.bin"));
    assert(!prepare_game_bundle(disc, &game, fixture_transfer) && bundle_transfers == 4);

    FILE *bad = tmpfile(), *out = tmpfile();
    assert(bad && out);
    fputs("FILE \"../outside.bin\" BINARY\n", bad);
    rewind(bad);
    assert(!rewrite_cue(bad, out, disc));
    fclose(bad);
    fclose(out);

    EmulatorLaunch launch;
    assert(emulator_launch_data(&launch, &game,
           "\\Device\\Harddisk0\\Partition1\\apps\\Tater-Emu-Test\\default.xbe"));
    assert(strstr(launch.rom, "\\roms\\disc\\tt-"));

    unsigned char header[64] = {0x80, 0x37, 0x12, 0x40};
    memcpy(&header[16], "\x12\x34\x56\x78", 4);
    for (unsigned swap = 0; swap <= 3; swap += swap ? 2 : 1) {
        FILE *n64 = tmpfile();
        assert(n64);
        for (unsigned i = 0; i < sizeof(header); ++i)
            fputc(header[i ^ swap], n64);
        rewind(n64);
        char key[9];
        assert(n64_header_key(n64, key) && !strcmp(key, "12345678"));
        fclose(n64);
    }

    FILE *profile = tmpfile(), *updated = tmpfile(), *repeat = tmpfile();
    assert(profile && updated && repeat);
    fputs("\xef\xbb\xbf[Settings]\r\nskinname=Default\r\nPathRoms=D:\\Roms\\\r\n"
          "PathSaves=D:\\Saves\\\r\nEnableBGMusic=false\r\n", profile);
    rewind(profile);
    const char rom_dir[] = "E:\\apps\\Tater-Emu-Test\\roms\\";
    assert(surreal_profile(profile, updated, rom_dir, "64 Crew HD"));
    rewind(updated);
    assert(surreal_profile(updated, repeat, rom_dir, "64 Crew HD"));
    const char expected[] = "[Settings]\r\nPathRoms=E:\\apps\\Tater-Emu-Test\\roms\\\r\n"
                            "skinname=64 Crew HD\r\nPathSaves=D:\\Saves\\\r\nEnableBGMusic=false\r\n";
    char ini[512] = "";
    rewind(repeat);
    assert(fread(ini, 1, sizeof(ini), repeat) == strlen(expected));
    assert(!strcmp(ini, expected));
    fclose(profile);
    fclose(updated);
    fclose(repeat);

    reset_rows();
    json_reply("{\"data\":{\"games\":[{\"id\":\"" ID "\",\"title\":\"Arcade\","
               "\"system\":\"fbneo\",\"files\":[{\"id\":\"" FILEID "\",\"name\":\"sf2.zip\","
               "\"size\":4,\"version\":\"v1\"}]}]}}");
    assert(read_rows(&fixture, SYSTEM_LIST, "fbneo") && count == 1);
    const Download *arcade = (const Download *)(const void *)rows[0].link;
    assert(!strcmp(arcade->arcade_name, "sf2.zip"));
}

static void check_default_display(void)
{
    const unsigned all = (1u << DISPLAY_SD) | (1u << DISPLAY_720P) | (1u << DISPLAY_1080I);
    assert(!prefs.setup && prefs.display == DISPLAY_SD);
    DisplayBoot boot = display_plan(prefs.display, DISPLAY_SAVED, all);
    assert(boot.active == DISPLAY_SD && boot.trial == DISPLAY_SAVED);

    boot = display_plan(DISPLAY_720P, DISPLAY_SAVED, all);
    assert(boot.active == DISPLAY_720P && boot.trial == DISPLAY_SAVED);
    boot = display_plan(DISPLAY_1080I, DISPLAY_SAVED, all);
    assert(boot.active == DISPLAY_1080I && boot.trial == DISPLAY_SAVED);
    boot = display_plan(DISPLAY_1080I, DISPLAY_SAFE, all);
    assert(boot.active == DISPLAY_SD && boot.trial == DISPLAY_SAVED);
    boot = display_plan(DISPLAY_SD, DISPLAY_720P, all);
    assert(boot.active == DISPLAY_720P && boot.trial == DISPLAY_720P);
    boot = display_plan(DISPLAY_SD, DISPLAY_AUTO, all);
    assert(boot.active == DISPLAY_720P && boot.trial == DISPLAY_AUTO);

    assert(save_display_settings(DISPLAY_720P));
    memset(&prefs, 0, sizeof(prefs));
    read_settings();
    assert(prefs.display == DISPLAY_720P && !prefs.setup && !*prefs.token);
    assert(!prefs.ftp_disabled);
    assert(save_ftp_settings(false) && prefs.ftp_disabled);
    memset(&prefs, 0, sizeof(prefs));
    read_settings();
    assert(prefs.ftp_disabled && prefs.display == DISPLAY_720P && !prefs.setup);
    assert(save_ftp_settings(true) && !prefs.ftp_disabled);
}

static void check_xbox_update(void)
{
    XboxUpdate update;
    const char manifest[] = "{\"target\":\"xbox-original\",\"app_version\":\"2.10.1\",\"binary_bytes\":10000,"
                            "\"binary_sha256\":\"" ID "\"}";
    assert(xbox_update_manifest(manifest, strlen(manifest), &update));
    assert(update.bytes == 10000 && !strcmp(update.version, "2.10.1"));
    assert(xbox_update_newer(update.version, "2.9.20"));
    assert(!xbox_update_newer(update.version, "2.10.1"));
    assert(!xbox_update_newer(update.version, "3.0.0"));
    assert(!xbox_update_newer("2.10.2-rc.1", update.version));
    assert(!xbox_update_manifest(manifest, strlen(manifest) - 2, &update));
    char bad[sizeof(manifest)];
    strcpy(bad, manifest);
    *strstr(bad, "xbox-original") = 'p';
    assert(!xbox_update_manifest(bad, strlen(bad), &update));
    strcpy(bad, manifest);
    *strstr(bad, ID) = 'g';
    assert(!xbox_update_manifest(bad, strlen(bad), &update));

    assert(xbox_read_test_manifest(&update));
    FILE *file = fopen(XBOX_TEST_MANIFEST, "wb");
    assert(file && fputs(bad, file) >= 0 && !fclose(file));
    assert(xbox_read_test_manifest(&update));
    file = fopen(XBOX_TEST_MANIFEST, "wb");
    assert(file && fputs(manifest, file) >= 0 && !fclose(file));
    assert(!xbox_read_test_manifest(&update));
    assert(update.bytes == 10000 && !strcmp(update.version, "2.10.1"));
    assert(!remove(XBOX_TEST_MANIFEST));
}

static void check_dashboard_reset(void)
{
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    assert(!SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER));
    int index = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,
                                         SDL_CONTROLLER_AXIS_MAX, SDL_CONTROLLER_BUTTON_MAX, 0);
    assert(index >= 0);
    pad = SDL_GameControllerOpen(index);
    assert(pad);
    SDL_Joystick *joystick = SDL_GameControllerGetJoystick(pad);
    assert(!SDL_JoystickSetVirtualButton(joystick, SDL_CONTROLLER_BUTTON_BACK, 1));
    assert(!SDL_JoystickSetVirtualButton(joystick, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, 1));
    assert(!SDL_JoystickSetVirtualAxis(joystick, SDL_CONTROLLER_AXIS_TRIGGERLEFT, 32767));
    assert(!SDL_JoystickSetVirtualAxis(joystick, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, 20000));
    assert(!dashboard_reset_requested());

    assert(!SDL_JoystickSetVirtualAxis(joystick, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, 32767));
    assert(dashboard_reset_requested());
    // A reset request cancels media and transfer loops before the main loop exits.
    assert(!control(0, 0));
    last_progress = SDL_GetTicks() - 100;
    assert(!progress(0, 0));
    assert(!SDL_JoystickSetVirtualButton(joystick, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, 0));
    assert(dashboard_reset_requested());

    reset_pending = false;
    assert(!dashboard_reset_requested());
    assert(!SDL_JoystickSetVirtualButton(joystick, SDL_CONTROLLER_BUTTON_START, 1));
    assert(dashboard_reset_requested());
    reset_pending = false;
    SDL_GameControllerClose(pad);
    pad = NULL;
    assert(!SDL_JoystickDetachVirtual(index));
    SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
    SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
}

static void check_video_fit(int width, int height)
{
    static uint16_t pixels[XBOX_VIDEO_WIDTH * XBOX_VIDEO_HEIGHT];
    SDL_Rect edge = {width / 12, height / 2, 1, 1};
    Uint32 color;
    for (size_t i = 0; i < sizeof(pixels) / sizeof(pixels[0]); ++i)
        pixels[i] = 0x03e0;
    assert(xbox_video_open(XBOX_VIDEO_LEGACY) && xbox_video_frame(pixels));
    assert(!SDL_RenderReadPixels(screen, &edge, SDL_PIXELFORMAT_ARGB8888, &color, 4));
    assert((color & 0xffffff) == (height == 480 ? 0x00ff00 : 0));

    memset(pixels, 0, 30 * XBOX_VIDEO_WIDTH * sizeof(pixels[0]));
    memset(pixels + 210 * XBOX_VIDEO_WIDTH, 0, 30 * XBOX_VIDEO_WIDTH * sizeof(pixels[0]));
    assert(xbox_video_open(XBOX_VIDEO_LEGACY) && xbox_video_frame(pixels));
    assert(!SDL_RenderReadPixels(screen, &edge, SDL_PIXELFORMAT_ARGB8888, &color, 4));
    assert((color & 0xffffff) == 0x00ff00);
}

static void check_channel_playback(int width, int height)
{
    static uint16_t picture[XBOX_VIDEO_WIDTH * XBOX_VIDEO_HEIGHT];
    SDL_Surface *logo = SDL_CreateRGBSurfaceWithFormat(0, 16, 16, 32, SDL_PIXELFORMAT_ARGB8888);
    SDL_Surface *badge = channel_badge("03  Test Channel");
    assert(logo && badge);
    for (size_t i = 0; i < SDL_arraysize(picture); ++i)
        picture[i] = 0x03e0;
    assert(!SDL_FillRect(logo, NULL, SDL_MapRGB(logo->format, 255, 0, 0)));
    assert(xbox_video_open(XBOX_VIDEO_LEGACY));
    xbox_video_channel_hud(badge, logo, CHANNEL_LOGO_TOP_LEFT);
    assert(xbox_video_frame(picture));
    int picture_width = height * 4 / 3;
    int left = (width - picture_width) / 2;
    SDL_Rect sample = {left + picture_width / 18 + 1, height / 16 + 1, 1, 1};
    Uint32 pixel;
    assert(!SDL_RenderReadPixels(screen, &sample, SDL_PIXELFORMAT_ARGB8888, &pixel, 4));
    assert((pixel & 0xffffff) == 0xff0000);
    sample.x = left + picture_width - picture_width / 18 - badge->w + 1;
    assert(!SDL_RenderReadPixels(screen, &sample, SDL_PIXELFORMAT_ARGB8888, &pixel, 4));
    assert((pixel & 0xffffff) == 0xff4a00);
    xbox_video_blank();
    xbox_video_close();
    assert(!SDL_RenderReadPixels(screen, &sample, SDL_PIXELFORMAT_ARGB8888, &pixel, 4));
    assert(!(pixel & 0xffffff));
    sample.x = width / 2;
    sample.y = height / 2;
    assert(!SDL_RenderReadPixels(screen, &sample, SDL_PIXELFORMAT_ARGB8888, &pixel, 4));
    assert(!(pixel & 0xffffff));
    SDL_FreeSurface(badge);
    SDL_FreeSurface(logo);
}

static int SDLCALL stop_test_video(void *button)
{
    SDL_Delay(250);
    SDL_Event event = {.type = SDL_CONTROLLERBUTTONDOWN};
    event.cbutton.button = *(const Uint8 *)button;
    return SDL_PushEvent(&event) == 1 ? 0 : 1;
}

static void check_tape_deck(void)
{
    int previous_selection = page->selected;
    int16_t pcm[2048];
    unsigned bands[TAPE_BANDS] = {0};
    for (unsigned i = 0; i < SDL_arraysize(pcm); ++i)
        pcm[i] = ((i / 4 * 5) % 512 < 256) ? 650 : -650;
    tape_spectrum(pcm, SDL_arraysize(pcm) / 2, bands);
    assert(bands[3] > bands[11]);
    memset(bands, 0, sizeof(bands));
    for (unsigned i = 0; i < SDL_arraysize(pcm); ++i)
        pcm[i] = ((i / 4 * 120) % 512 < 256) ? 650 : -650;
    tape_spectrum(pcm, SDL_arraysize(pcm) / 2, bands);
    assert(bands[11] > bands[3]);

    reset_rows();
    json_reply("{\"data\":{\"tracks\":[{\"title\":\"First\",\"artist\":\"Artist\",\"album\":\"Album\","
               "\"durationSeconds\":183.5,\"poster\":\"/api/cover\",\"streamUrl\":\"/api/first\"},"
               "{\"title\":\"Second\",\"streamUrl\":\"/api/second\"}]}}");
    assert(read_rows(&fixture, TRACKS, "") && count == 2);
    assert(rows[0].action == SONG && rows[0].duration_seconds == 183);
    assert(!strcmp(rows[0].album, "Album") && !strcmp(rows[0].detail, "Artist") && !strcmp(rows[0].art, "/api/cover"));

    int order[2];
    deck.order = order;
    page->selected = 1;
    tape_order(false);
    assert(deck.view.current == 1 && !step_tape(1, true));
    deck.view.repeat = TAPE_REPEAT_ALL;
    assert(step_tape(1, true) && deck.next == 0);
    deck.view.repeat = TAPE_REPEAT_ONE;
    assert(step_tape(1, true) && deck.next == 1);
    tape_order(true);
    assert(deck.view.shuffled && deck.view.current == 0 && order[0] == 1 && order[1] == 0);
    memset(&deck, 0, sizeof(deck));
    reset_rows();
    page->selected = previous_selection;
}

static void check_video_back(Uint8 button, Action action)
{
    reset_rows();
    page->selected = 0;
    add(action, "First video", "/api/stream", "", "");
    add(action, "Next video", "/api/stream", "", "");
    SDL_Thread *controller = SDL_CreateThread(stop_test_video, "Back button", &button);
    assert(controller);
    play_media();
    int result;
    SDL_WaitThread(controller, &result);
    assert(!result && back_requested && playing && frame > 0 && frame < 15);
    assert(page->selected == 0 && !*message && !SDL_GetQueuedAudioSize(audio));

    int width, height;
    Uint32 pixel;
    assert(!SDL_GetRendererOutputSize(screen, &width, &height));
    SDL_Rect menu_rule = {width / 2, 81 * height / UI_HEIGHT, 1, 1};
    assert(!SDL_RenderReadPixels(screen, &menu_rule, SDL_PIXELFORMAT_ARGB8888, &pixel, 4));
    assert((pixel & 0xffffff) == 0x494853);
}

static bool cancel_file_copy(size_t copied, size_t total)
{
    (void)total;
    return !copied;
}

static void check_file_browser(void)
{
    assert(!mkdir("E", 0700));
    assert(!mkdir("E/Apps", 0700));
    assert(!mkdir("E/Incoming", 0700));
    FILE *file = fopen("E/Apps/Demo.XBE", "wb");
    assert(file && fputs("XBEHtest", file) != EOF && !fclose(file));

    home();
    button(SDL_CONTROLLER_BUTTON_B);
    assert(page->action == SETTINGS);
    assert(rows[3].action == FILE_BROWSER);
    page->selected = 3;
    button(SDL_CONTROLLER_BUTTON_A);
    assert(page->action == FILE_BROWSER && !strcmp(rows[0].link, "/E"));
    button(SDL_CONTROLLER_BUTTON_A);
    assert(count == 2 && !strcmp(rows[0].title, "Apps"));
    button(SDL_CONTROLLER_BUTTON_A);
    assert(count == 1 && rows[0].action == FILE_ITEM);
    button(SDL_CONTROLLER_BUTTON_A);
    assert(page->action == FILE_ACTIONS && rows[0].action == FILE_LAUNCH);
    button(SDL_CONTROLLER_BUTTON_A);
    assert(!strcmp(message, "launch"));
    button(SDL_CONTROLLER_BUTTON_B);
    page->selected = 1;
    button(SDL_CONTROLLER_BUTTON_A);
    assert(!strcmp(file_clipboard, "/E/Apps/Demo.XBE"));
    button(SDL_CONTROLLER_BUTTON_B);
    button(SDL_CONTROLLER_BUTTON_B);
    page->selected = 1;
    button(SDL_CONTROLLER_BUTTON_A);
    button(SDL_CONTROLLER_BUTTON_X);
    assert(exists("E/Incoming/Demo.XBE") && !strcmp(message, "Copy complete."));
    capture("file-browser.png");
    button(SDL_CONTROLLER_BUTTON_B);
    button(SDL_CONTROLLER_BUTTON_X);
    assert(question && !strcmp(question, "Replace the existing file?"));
    assert(!strcmp(confirm_label, "Replace"));
    button(SDL_CONTROLLER_BUTTON_B);
    assert(!question && exists("E/Incoming/Demo.XBE"));

    BrowserCopy copy;
    assert(!browser_copy_plan(file_roots, file_clipboard, page->url, &copy) && copy.replace);
    assert(!strcmp(browser_copy(&copy, cancel_file_copy), "Copy canceled."));
    char content[9] = {0};
    file = fopen("E/Incoming/Demo.XBE", "rb");
    assert(file && fread(content, 1, 8, file) == 8 && !strcmp(content, "XBEHtest") && !fclose(file));
    assert(!browser_copy_plan(file_roots, "/E/Apps", page->url, &copy) && !copy.replace);
    assert(!browser_copy(&copy, NULL) && exists("E/Incoming/Apps/Demo.XBE"));
    assert(browser_copy_plan(file_roots, "/E/Apps", "/E/Apps/Nested", &copy));
    assert(browser_delete(file_roots, "/E"));

    load_page();
    assert(rows[0].action == FILE_FOLDER);
    button(SDL_CONTROLLER_BUTTON_Y);
    assert(page->action == FILE_ACTIONS && count == 2);
    page->selected = 1;
    button(SDL_CONTROLLER_BUTTON_A);
    assert(question && exists("E/Incoming/Apps/Demo.XBE"));
    assert(!strcmp(confirm_label, "Delete"));
    capture("confirm.png");
    button(SDL_CONTROLLER_BUTTON_B);
    assert(!question && exists("E/Incoming/Apps/Demo.XBE"));
    button(SDL_CONTROLLER_BUTTON_A);
    assert(question);
    button(SDL_CONTROLLER_BUTTON_A);
    assert(!exists("E/Incoming/Apps/Demo.XBE") && !strcmp(message, "Deleted."));
    assert(!browser_delete(file_roots, "/E/Incoming"));
    assert(!browser_delete(file_roots, "/E/Apps"));
    assert(ftp_remove_dir("E"));
    *file_clipboard = *message = 0;
    home();
}

int main(int argc, char **argv)
{
    check_large_stream_length();
    if (argc == 2 && !strcmp(argv[1], "--ftp")) {
        uint16_t port = 0;
        char address[16];
        uint32_t netmask;
        assert(!SDL_Init(0));
        assert(local_network_address(address, &netmask));
        assert(ftp_start(address, netmask, &port));
        printf("%u\n", port);
        fflush(stdout);
        getchar();
        ftp_stop();
        SDL_Quit();
        return 0;
    }
    check_xbox_update();
    int width = 640, height = 480;
    const char *size = SDL_getenv("TATER_XBOX_TEST_DISPLAY");
    if (size)
        assert(SDL_sscanf(size, "%dx%d", &width, &height) == 2);
    assert(init_ui(width, height));
    assert(draw_startup_logo());
    SDL_Rect center = {width / 2, height / 2, 1, 1};
    Uint32 startup_center;
    assert(!SDL_RenderReadPixels(screen, &center, SDL_PIXELFORMAT_ARGB8888, &startup_center, 4));
    // The orange dot in the shared logo stays centered in SD and widescreen.
    assert((startup_center & 0xff0000) >= 0xd00000 && (startup_center & 0x0000ff) < 0x40);
    check_dashboard_reset();
    check_video_fit(width, height);
    check_channel_playback(width, height);
    check_tape_deck();
    assert(ui_width() == (height == 480 ? 640 : 853));
    assert(display_choose(DISPLAY_AUTO, 1u << DISPLAY_1080I) == DISPLAY_1080I);
    assert(display_choose(DISPLAY_AUTO, (1u << DISPLAY_720P) | (1u << DISPLAY_1080I)) == DISPLAY_720P);
    assert(display_choose(DISPLAY_1080I, 1u << DISPLAY_720P) == DISPLAY_SD);
    draw_display_preview(display_modes[DISPLAY_720P].name, 12);
    check_file_browser();
    check_default_display();
    check_new_systems();
    assert(address_valid("192.168.0.1:1234"));
    assert(!address_valid("1.2.3.444:999"));
    assert(!address_valid("1.2.3.4:1\r\n"));
    assert(!address_valid("1.2.3.4:65536"));
    assert(valid_disc("Library/Good (USA).cso"));
    assert(!valid_disc("../odd.iso"));
    assert(!valid_disc("Games/evil.iso\nkey=bad.iso"));
    home();
    open_page(PAIR, "", "", "");
    COPY(page->title, "Welcome to Tater");
    capture("welcome.png");
    button(SDL_CONTROLLER_BUTTON_A);
    assert(field == ENTER_HOST);
    COPY(edit, "192.168.0.1:1234");
    capture("keyboard.png");
    button(SDL_CONTROLLER_BUTTON_START);
    assert(page->selected == 1);
    json_reply("{\"data\":{\"token\":\"" ID "\"}}");
    assert(read_token(&fixture, prefs.token));
    COPY(prefs.address, host);
    prefs.sound = 3;
    prefs.color = 1;
    prefs.display = DISPLAY_720P;
    prefs.install_drive = 2;
    assert(save_settings());
    memset(&prefs, 0, sizeof(prefs));
    read_settings();
    assert(prefs.setup && prefs.sound == 3 && prefs.color == 1 && !strcmp(prefs.token, ID));
    assert(prefs.display == DISPLAY_720P && prefs.install_drive == 2);
    FILE *capped = fopen("retro.cfg", "wb");
    assert(capped);
    fprintf(capped, "TATER-XBOX-1\n%s\n%s\n\n1 3 0 1 %u 1 1 24\n", host, ID, DISPLAY_720P);
    assert(!fclose(capped));
    memset(&prefs, 0, sizeof(prefs));
    read_settings();
    assert(prefs.display == DISPLAY_720P && prefs.ftp_disabled && !prefs.install_drive &&
           !strcmp(prefs.token, ID));
    // The old settings layout had a manual NetISO folder. Keep the pairing only.
    FILE *legacy = fopen("retro.cfg", "wb");
    assert(legacy);
    fprintf(legacy, "TATER-XBOX-1\n%s\n%s\nold/path\n1 3 0\n", host, ID);
    assert(!fclose(legacy));
    memset(&prefs, 0, sizeof(prefs));
    read_settings();
    assert(prefs.setup && prefs.color == 1 && !strcmp(prefs.token, ID) && !prefs.ftp_disabled);
    assert(prefs.display == DISPLAY_SD);
    legacy = fopen("games.tsv", "wb");
    assert(legacy);
    fputs("stellar\tManual entry\tFolder/Disc.cso\nsnes\tSNES game\troms/Test.sfc\n", legacy);
    assert(!fclose(legacy));
    reset_rows();
    scan_manifest();
    assert(count == 1 && rows[0].action == EXTERNAL);
    assert(!remove("games.tsv"));
    prefs.color = 0;
    picks_available = false;
    home();
    assert(count >= 2 && rows[0].action == TUBE && rows[1].action == AIR);
    picks_available = true;
    home();
    assert(count >= 2 && rows[0].action == PICKS && rows[1].action == TUBE);
    move(1);
    capture("home.png");
    button(SDL_CONTROLLER_BUTTON_A);
    assert(page->action == TUBE);
    capture("tube.png");
    const char *continue_url = "/api/tater/playstate/continue";
    reset_rows();
    add(MOVIE, "Recent movie", "/api/stream", "movie", "/api/poster");
    cache_rows(MEDIA, continue_url, "");
    open_page(MEDIA, "Continue Watching", continue_url, "");
    assert(count == 1 && !strcmp(rows[0].title, "Recent movie"));
    assert(!strcmp(rows[0].link, "/api/stream") && !strcmp(rows[0].art, "/api/poster"));
    forget_cached_rows(MEDIA, continue_url, "");
    assert(!restore_cached_rows(MEDIA, continue_url, ""));
    back();
    back();
    prefs.hidden = HIDE_PICKS | HIDE_PUBLIC;
    home();
    assert(count >= 2 && rows[0].action == TUBE && rows[1].action == AIR);
    open_page(FEATURES, "Features", "", "");
    assert(!strcmp(rows[0].detail, "Off") && !strcmp(rows[3].detail, "Off"));
    move(1);
    button(SDL_CONTROLLER_BUTTON_A);
    assert(prefs.hidden == (HIDE_PICKS | HIDE_PUBLIC | HIDE_TUBE));
    button(SDL_CONTROLLER_BUTTON_A);
    assert(prefs.hidden == (HIDE_PICKS | HIDE_PUBLIC));
    prefs.hidden = 0;
    picks_available = false;
    home();
    char paired_token[65];
    COPY(paired_token, prefs.token);
    prefs.token[0] = 0;
    home();
    assert(count && rows[0].action == TUBE);
    button(SDL_CONTROLLER_BUTTON_X);
    assert(page->action == GAMES);
    assert(count == 1 && rows[0].action == PAIR);
    COPY(prefs.token, paired_token);
    json_reply("{\"data\":{\"games\":[{\"id\":\"" ID "\",\"title\":\"N64 demo\",\"system\":\"n64\","
               "\"files\":[{\"id\":\"" FILEID "\",\"name\":\"demo.z64\",\"size\":64,\"version\":\"1\"}]},"
               "{\"id\":\"" ID "\",\"title\":\"Zip\",\"system\":\"n64\","
               "\"files\":[{\"id\":\"" FILEID "\",\"name\":\"demo.zip\",\"size\":64,\"version\":\"1\"}]}]}}");
    assert(read_game_counts(&fixture, system_counts));
    assert(system_counts[emulator_for("n64") - xbox_emulators] == 1);
    assert(system_counts[emulator_for("snes") - xbox_emulators] == 0);
    mkdir("n64", 0700);
    mkdir("snes9xbox", 0700);
    mkdir("snes", 0700);
    FILE *emulator = fopen("n64/default.xbe", "wb");
    assert(emulator && !fclose(emulator));
    emulator = fopen("snes9xbox/default.xbe", "wb");
    assert(emulator && !fclose(emulator));
    assert(!emulator_installed(emulator_for("snes")));
    emulator = fopen("snes/default.xbe", "wb");
    assert(emulator && !fclose(emulator));
    assert(emulator_installed(emulator_for("snes")));
    system_counts_loaded = true;
    xbox_count = 0;
    load_page();
    assert(count == 1 && !strcmp(rows[0].title, "Nintendo 64") && !strcmp(rows[0].detail, "1 game"));
    capture("games.png");
    open_page(SETTINGS, "Settings", "", "");
    assert(count >= 4 && rows[0].action == PAIR && rows[1].action == OFFLINE_LIBRARY &&
           rows[2].action == OFFLINE_SYNC && rows[3].action == FILE_BROWSER);
    bool install_setting = false;
    for (int i = 0; i < count; ++i)
        if (rows[i].action == INSTALL_DRIVE_SETTINGS) install_setting = true;
    assert(install_setting);
    assert(rows[count - 1].action == LIVE_GAME_REPORTING);
    assert(!strcmp(rows[count - 1].detail, "XBDM needed"));
    open_page(LIVE_GAME_REPORTING, "Live Game Reporting", "", "");
    assert(count == 1 && rows[0].action == INFO);
    button(SDL_CONTROLLER_BUTTON_A);
    assert(page->action == LIVE_GAME_REPORTING);
    assert(!xbox_presence_installed() && xbox_presence_set(true));
    assert(!mkdir("E", 0700));
    FILE *xbdm = fopen("E/xbdm.dll", "wb");
    assert(xbdm && !fclose(xbdm));
    load_page();
    assert(count == 1 && rows[0].action == LIVE_REPORT_TOGGLE);
    assert(!xbox_presence_set(true) && xbox_presence_installed());
    assert(exists("E/DEVKIT/dxt/tater-presence.dxt"));
    char presence_token[sizeof(prefs.token)];
    COPY(presence_token, prefs.token);
    prefs.token[0] = 0;
    assert(!xbox_presence_set(false) && !xbox_presence_installed());
    COPY(prefs.token, presence_token);
    assert(exists("E/xbdm.dll"));
    FILE *foreign = fopen("E/DEVKIT/dxt/tater-presence.dxt", "wb");
    assert(foreign && fputs("Other plugin", foreign) >= 0 && !fclose(foreign));
    assert(xbox_presence_set(true));
    assert(!xbox_presence_set(false) && exists("E/DEVKIT/dxt/tater-presence.dxt"));
    assert(!remove("E/DEVKIT/dxt/tater-presence.dxt"));
    assert(!remove("E/xbdm.dll"));
    assert(!rmdir("E/DEVKIT/dxt") && !rmdir("E/DEVKIT") && !rmdir("E"));
    back();
    for (int i = 0; i < count; ++i) {
        assert(strcmp(rows[i].title, "SNES Emulator"));
        assert(strcmp(rows[i].title, "Return to dashboard"));
    }
    open_page(DISPLAY_SETTINGS, "Display", "", "");
    assert(count == DISPLAY_COUNT && rows[DISPLAY_1080I].number == DISPLAY_1080I);
    assert(!strcmp(rows[DISPLAY_SD].detail, "Selected"));
    capture("display.png");
    back();
    back();
    reset_rows();
    json_reply("{\"data\":{\"tater_link\":true,\"batch\":{\"id\":\"batch-1\",\"assistant_name\":\"Tater\"},"
               "\"game_picks\":[{\"id\":\"" ID "\",\"reason\":\"Try an adventure\","
               "\"game\":{\"id\":\"" ID "\",\"title\":\"N64 pick\",\"system\":\"n64\","
               "\"files\":[{\"id\":\"" FILEID "\",\"name\":\"demo.z64\",\"size\":64,\"version\":\"1\"}]}},"
               "{\"game\":{\"id\":\"" ID "\",\"title\":\"Unavailable\",\"system\":\"nes\"}}],"
               "\"items\":[{\"title\":\"Watch this\",\"reason\":\"Tonight's pick\",\"launch\":"
               "{\"type\":\"localFile\",\"streamUrl\":\"/api/tater/local/stream?path=demo\"}}]}}");
    assert(read_rows(&fixture, PICKS, "") && count == 2 && picks_meta.linked);
    assert(!strcmp(picks_meta.batch_id, "batch-1"));
    assert(rows[0].action == ROM && rows[0].number == (unsigned)(emulator_for("n64") - xbox_emulators));
    assert(!strcmp(rows[0].detail, "Try an adventure"));
    assert(rows[1].action == MOVIE && !strcmp(rows[1].detail, "Tonight's pick"));
    reset_rows();
    json_reply("{\"data\":{\"tater_link\":false,\"items\":[{\"id\":\"old\",\"title\":\"Stale pick\"}]}}");
    assert(read_rows(&fixture, PICKS, "") && !picks_meta.linked);
    reset_rows();
    json_reply("{\"data\":{\"items\":[{\"title\":\"Fresh movie\",\"streamUrl\":\"/api/tater/local/stream?path=new\"}]}}");
    assert(read_rows(&fixture, RECENT_PICKS, "") && count == 1 && !strcmp(rows[0].detail, "Recently added"));
    const char *catalog = "{\"data\":{\"categories\":[{\"id\":\"stream\",\"children\":["
                          "{\"type\":\"search\",\"title\":\"Search\"},{\"id\":\"2000\",\"title\":\"Movies\","
                          "\"children\":[{\"id\":\"2000\",\"title\":\"All Movies\"}]}]}]}}";
    reset_rows();
    json_reply(catalog);
    assert(read_rows(&fixture, STREAM_MENU, "") && count == 2 && rows[0].action == STREAM_SEARCH);
    assert(rows[1].action == STREAM_MENU && !strcmp(rows[1].link, "2000"));
    reset_rows();
    json_reply(catalog);
    assert(read_rows(&fixture, STREAM_MENU, "2000") && count == 1 && rows[0].action == STREAM_ITEMS);
    assert(strstr(rows[0].link, "category_id=2000"));
    reset_rows();
    json_reply("{\"data\":{\"items\":[{\"title\":\"Demo\",\"nzbUrl\":\"https://example.invalid/item\"},"
               "{\"title\":\"Discover demo\",\"type\":\"discovery\",\"searchQuery\":\"Demo Movie\"}]}}");
    assert(read_rows(&fixture, STREAM_ITEMS, "") && count == 2 && rows[0].action == STREAM_RESULT);
    assert(rows[1].action == STREAM_SEARCH && !strcmp(rows[1].link, "Demo Movie"));
    reset_rows();
    json_reply("{\"streams\":[{\"url\":\"http://example/api/files/stream?path=demo\",\"title\":\"Playable\"},"
               "{\"url\":\"http://example/api/docker?path=wrong\"}]}");
    assert(read_stream_files(&fixture) && count == 1 && rows[0].action == MOVIE);
    assert(!strcmp(rows[0].link, "/api/files/stream?path=demo"));
    open_page(TUBE, "The Tube", "", "");
    assert(count == 5 && rows[0].action == TUBE_TV && rows[4].action == STREAM_MENU);
    activate();
    assert(count == 2 && rows[0].action == TV_MODE && rows[1].action == CHANNELS);
    back();
    back();
    reset_rows();
    json_reply("{\"data\":{\"games\":[{\"title\":\"Demo\",\"system\":\"xbox\",\"id\":\"" ID
               "\",\"files\":[{\"name\":\"Demo.iso\",\"version\":\"4e-212\"}]},"
               "{\"title\":\"Invalid\",\"system\":\"xbox\",\"id\":\"" ID
               "\",\"files\":[{\"name\":\"Demo.iso\",\"version\":\"../old\"}]},"
               "{\"title\":\"Other\",\"system\":\"xbox\",\"id\":\"" ID
               "\",\"files\":[{\"name\":\"file.xbe\",\"version\":\"4e-212\"}]}]}}");
    assert(read_rows(&fixture, XBOX_LIST, "") && count == 1 && !omitted);
    const XboxGame *install = (const void *)rows[0].link;
    assert(rows[0].action == XBOX_INSTALL && !strcmp(install->id, ID) &&
           !strcmp(install->version, "4e-212") && !strcmp(rows[0].detail, "Download & Play"));
    unsigned through;
    const uint64_t needed[] = {8, 8, 8};
    XboxInstallCandidate candidates[] = {
        {'E', 12, 900, 0, false}, // Played yesterday.
        {'G', 3, 100, 1, false},  // Played two months ago.
        {'G', 2, 400, 2, false},
    };
    assert(xbox_install_drive((uint64_t[]){2, 4, 16}, needed, candidates, 3, &through) == 'G');
    assert(through == 0); // A free drive wins even when other drives have games to evict.
    assert(xbox_install_drive((uint64_t[]){2, 4, 5}, needed, candidates, 3, &through) == 'G');
    assert(through == 1 && candidates[0].index == 1);
    assert(xbox_install_drive((uint64_t[]){2, 4, 3}, needed, candidates, 3, &through) == 'G');
    assert(through == 2 && candidates[1].index == 2);
    assert(!xbox_install_drive((uint64_t[]){2, 4, 0}, needed, candidates, 2, &through));
    assert(through == 0); // Deleting both G: installs still would not make the game fit.
    XboxInstallCandidate paused_installs[] = {
        {'G', 5, 900, 0, false},
        {'G', 2, 200, 1, true},
        {'G', 3, 100, 2, true},
    };
    assert(xbox_install_drive((uint64_t[]){0, 0, 3}, needed, paused_installs, 3, &through) == 'G');
    assert(through == 2 && paused_installs[0].index == 2 && paused_installs[1].index == 1);
    XboxInstallCandidate mixed_games[] = {
        {'E', 3, 1, XBOX_ROM_INDEX_FLAG, false},
        {'E', 3, 100, 7, false},
        {'G', 6, 2, 8, false},
    };
    assert(xbox_install_drive((uint64_t[]){2, 0, 2}, needed, mixed_games, 3, &through) == 'G');
    assert(through == 2 && mixed_games[0].index == XBOX_ROM_INDEX_FLAG &&
           mixed_games[1].index == 8);
    uint64_t e_only[] = {8, UINT64_MAX, UINT64_MAX};
    assert(xbox_install_drive((uint64_t[]){2, 0, 2}, e_only, mixed_games, 3, &through) == 'E');
    assert(through == 3 && mixed_games[2].index == 7);
    uint64_t g_only[] = {UINT64_MAX, UINT64_MAX, 8};
    assert(xbox_install_drive((uint64_t[]){2, 0, 2}, g_only, mixed_games, 3, &through) == 'G');
    assert(through == 2 && mixed_games[1].index == 8);
    assert(xbox_install_path_valid("Data/Map 01.bin"));
    assert(!xbox_install_path_valid("Data/../default.xbe"));
    assert(!xbox_install_path_valid("Data\\default.xbe"));
    reset_rows();
    json_reply("{\"data\":{\"games\":[]}}");
    assert(read_rows(&fixture, XBOX_LIST, "") && !count);
    reset_rows();
    json_reply("{\"success\":true,\"data\":{\"games\":[{\"id\":\"skip\",\"system\":\"nes\"},{"
               "\"title\":\"An \\\"example\\\" \\u0026 friends\","
               "\"art\":\"" FILEID "-libretro1\",\"id\":\"" ID
               "\",\"system\":\"snes\",\"files\":[{\"name\":\"x.sfc\",\"size\":4,\"id\":\"" FILEID
               "\",\"version\":\"1-a\"}]}],\"bios\":{}}}");
    assert(read_rows(&fixture, SNES_LIST, "snes") && count == 1);
    assert(!strcmp(rows[0].title, "An \"example\" & friends"));
    assert(!strcmp(rows[0].art, GAME_FILES FILEID));
    const Download *rom = (const Download *)rows[0].link;
    assert(!strcmp(rom->file, FILEID) && !strcmp(rom->version, "1-a"));
    json_reply("1234");
    strcpy(fixture.version, "wrong");
    assert(!save_rom(&fixture, rom, "test.sfc"));
    strcpy(fixture.version, "1-a");
    assert(save_rom(&fixture, rom, "test.sfc"));
    Game game = {.system = SNES};
    mkdir("roms", 0700);
    assert(!cached(rom, &game));
    assert(rename("test.sfc", game.path) == 0);
    remember(rom);
    assert(cached(rom, &game));
    Download replaced = *rom;
    strcpy(replaced.version, "2-a");
    assert(!cached(&replaced, &game));
    EmulatorLaunch block;
    assert(emulator_launch_data(&block, &game,
                                "\\Device\\Harddisk0\\Partition1\\apps\\Retro\\default.xbe"));
    assert(!strncmp(block.rom, "E:\\apps\\Retro\\roms\\tt-", 22));
    assert(!strcmp(block.return_xbe, "default.xbe"));
    assert(!strcmp(block.return_directory, "\\Device\\Harddisk0\\Partition1\\apps\\Retro\\"));
    FILE *ini = tmpfile();
    Game disc = {.system = STELLAR, .path = "Folder/Game.cso"};
    assert(ini && stellar_config(ini, &disc));
    rewind(ini);
    char entry[256];
    assert(fgets(entry, sizeof(entry), ini));
    assert(!strcmp(entry, "VIRTUAL_IMAGE_FILE_PATH=\\Device\\Network\\net0\\Folder\\Game.cso\r\n"));
    fclose(ini);
    json_reply("{\"data\":{\"" ID "\":{\"favorite\":true}}}");
    assert(read_activity(&fixture) && rows[0].favorite);
    reset_rows();
    json_reply("{\"data\":{\"categories\":[{\"title\":\"Local\",\"children\":[{\"id\":\"local:"
               "abc\",\"title\":\"Films\"}]}]}}");
    assert(read_rows(&fixture, CATEGORIES, "") && count == 1 &&
           strstr(rows[0].link, "local%3Aabc"));
    reset_rows();
    json_reply(
        "{\"data\":{\"items\":[{\"title\":\"Movie\",\"streamUrl\":\"http://example/api/tater/local/"
        "stream?path=abc\",\"viewOffsetSeconds\":42},{\"title\":\"Folder\",\"path\":\"Season "
        "1\",\"categoryId\":\"film\"}]}}");
    assert(read_rows(&fixture, MEDIA, "") && count == 2 && rows[0].action == MOVIE &&
           rows[0].number == 42);
    assert(strstr(rows[1].link, "Season%201"));
    assert(!strcmp(rows[0].link, "/api/tater/local/stream?path=abc"));
    reset_rows();
    json_reply("{\"data\":{\"channels\":[{\"number\":\"3.1\",\"title\":\"Local\"}]}}");
    assert(read_rows(&fixture, AIR, "") && count == 1 &&
           !strcmp(rows[0].link, "/api/tater/ota/stream?channel=3.1"));
    reset_rows();
    json_reply("{\"data\":{\"channels\":[{\"number\":\"03\",\"title\":\"Test Channel\","
               "\"logoUrl\":\"/api/channel-logo\",\"logoOverlayEnabled\":true,\"logoPosition\":\"top_left\"},"
               "{\"number\":\"04\",\"title\":\"No Overlay\",\"logoUrl\":\"/api/hidden-logo\","
               "\"logoOverlayEnabled\":false}]}}");
    assert(read_rows(&fixture, CHANNELS, "") && count == 2);
    assert(!strcmp(rows[0].art, "/api/channel-logo") &&
           rows[0].number == (CHANNEL_LOGO_ENABLED | CHANNEL_LOGO_TOP_LEFT));
    assert(!(rows[1].number & CHANNEL_LOGO_ENABLED));
    reset_rows();
    json_reply("{\"data\":{\"items\":[{\"id\":\"SomeVideoID\",\"title\":\"Playlist test\"}]}}");
    assert(read_rows(&fixture, VIDEOS, "SomePlaylist") && count == 1);
    assert(!strcmp(rows[0].link, PUBLIC_URL "/SomePlaylist/SomeVideoID/stream?quality=360"));
    reset_rows();
    json_reply("{\"data\":{\"playlists\":[{\"id\":\"FirstPlaylist\",\"title\":\"First\"},"
               "{\"id\":\"SecondPlaylist\",\"title\":\"Second\"}]}}");
    assert(read_rows(&fixture, PUBLIC_TV, "") && count == 2 && rows[0].action == LIVE);
    assert(!strcmp(rows[0].title, "02  First") && !strcmp(rows[1].title, "03  Second"));
    json_reply("{\"data\":{\"items\":[{\"id\":\"SomeVideoID\",\"duration\":89.6},"
               "{\"id\":\"OtherVideoX\"},{\"id\":\"invalid/id\",\"duration\":1}]}}");
    PublicTvPlaylist schedule;
    assert(read_public_tv_playlist(&fixture, &schedule) && schedule.count == 2 && count == 2);
    assert(!strcmp(schedule.videos[0].id, "SomeVideoID") && !strcmp(rows[0].link, "FirstPlaylist"));
    assert(schedule.videos[0].seconds == 90 && schedule.videos[1].seconds == 300);
    PublicTvStation station = {.videos = schedule.videos, .count = schedule.count, .duration = 390};
    select_public_program(&station, false, 96000);
    assert(station.current == 1 && station.offset == 90);
    select_public_program(&station, true, 396000);
    assert(station.current == 0 && station.offset == 0);
    json_reply("{\"data\":{\"items\":[{\"id\":\"SomeVideoID\",\"duration\":123},"
               "{\"id\":\"SomeVideoID\",\"duration\":123.49},{\"id\":\"SomeVideoID\",\"duration\":0.001},"
               "{\"id\":\"SomeVideoID\",\"duration\":86400.0},{\"id\":\"SomeVideoID\",\"duration\":86400.01},"
               "{\"id\":\"SomeVideoID\",\"duration\":0.0},{\"id\":\"SomeVideoID\",\"duration\":null},"
               "{\"id\":\"SomeVideoID\",\"duration\":\"12.5invalid\"}]}}");
    const unsigned durations[] = {123, 123, 5, 86400, 300, 300, 300, 300};
    assert(read_public_tv_playlist(&fixture, &schedule) && schedule.count == SDL_arraysize(durations));
    for (unsigned i = 0; i < schedule.count; ++i)
        assert(schedule.videos[i].seconds == durations[i]);
    reset_rows();
    json_reply(
        "{\"data\":{\"items\":[{\"title\":\"Box\",\"streamUrl\":\"http://other/api/tater/local/"
        "stream?player_token=secret\",\"categoryId\":\"local:movies\",\"duration\":1234,\"path\":\"stuff/"
        "a.mkv\"}]}}");
    assert(read_rows(&fixture, MEDIA, "") && count == 1);
    assert(rows[0].playstate && !strstr(rows[0].playstate, "secret"));
    assert(rows[0].duration_seconds == 1234 && strstr(rows[0].playstate, "\"durationMs\":1234000"));
    json_reply("{\"data\":{\"games\":[{\"nested\":");
    assert(!read_rows(&fixture, SNES_LIST, "snes"));
    const Action playback_actions[] = {MOVIE, LIVE, CLIP, SONG};
    char saved_address[sizeof(prefs.address)];
    COPY(saved_address, prefs.address);
    COPY(prefs.address, argc > 1 ? argv[1] : "");
    message[0] = 0;
    for (size_t i = 0; i < sizeof(playback_actions) / sizeof(playback_actions[0]); ++i) {
        Action action = playback_actions[i];
        reset_rows();
        page->selected = 0;
        add(action, "Playback test", "/api/stream", "", "");
        activate();
        assert(music == (action == SONG));
        if (argc > 1) {
            unsigned expected = action == SONG ? 0 : !strcmp(stream.output, "xbox-avi-v1") ? 24 : 15;
            assert(!*message && playing && frame == expected);
        } else {
            assert(!strcmp(message, "Enter the server IP and port."));
        }
        message[0] = 0;
    }
    if (argc > 1) {
        check_video_back(SDL_CONTROLLER_BUTTON_BACK, MOVIE);
        check_video_back(SDL_CONTROLLER_BUTTON_B, CLIP);
        check_video_back(SDL_CONTROLLER_BUTTON_B, LIVE);
        puts("Xbox video and Tape Deck playback passed with server fixtures");
    }
    COPY(prefs.address, saved_address);
    assert(open_audio());
    prefs.sound = 0;
    start_menu_audio();
    SDL_PauseAudioDevice(audio, 1);
    sound(0);
    for (int i = 0; i < 100 && !SDL_GetQueuedAudioSize(audio); ++i)
        SDL_Delay(5);
    assert(SDL_GetQueuedAudioSize(audio) > 4096);
    // The software queue can be empty while samples are still on the device.
    SDL_ClearQueuedAudio(audio);
    for (int i = 0; i < 20; ++i)
        sound(i % 4);
    SDL_Delay(45);
    assert(!SDL_GetQueuedAudioSize(audio));
    SDL_Delay(130);
    sound(0);
    for (int i = 0; i < 100 && !SDL_GetQueuedAudioSize(audio); ++i)
        SDL_Delay(5);
    assert(SDL_GetQueuedAudioSize(audio) > 4096);
    SDL_Delay(250);
    sound(1);
    SDL_Delay(35);
    assert(!SDL_GetQueuedAudioSize(audio));
    assert(stop_menu_audio());
    const Sint16 queued[] = {8192, 8192, 8192, 8192};
    assert(!SDL_QueueAudio(audio, queued, sizeof(queued)));
    Uint32 pixel = 0xffffff;
    SDL_Rect below_header = {width / 2, 286 * height / UI_HEIGHT, 1, 1};
    draw_stellar_loading("Crimson Skies");
    assert(!SDL_RenderReadPixels(screen, &below_header, SDL_PIXELFORMAT_ARGB8888, &pixel, 4));
    assert((pixel & 0xffffff) == 0x22222b);
    start_menu_audio();
    prepare_game_handoff(ignore_launch_checkpoint);
    assert(!audio && !SDL_WasInit(SDL_INIT_AUDIO));
    assert(!SDL_RenderReadPixels(screen, &below_header, SDL_PIXELFORMAT_ARGB8888, &pixel, 4));
    assert(!(pixel & 0xffffff));
    assert(!audio && !SDL_WasInit(SDL_INIT_AUDIO));
    sound(0);
    SDL_Delay(100);
    assert(stop_menu_audio());
    assert(audio && SDL_WasInit(SDL_INIT_AUDIO));
    SDL_PauseAudioDevice(audio, 1);
    playback_audio = true;
    music = paused = false;
    message[0] = 0;
    assert(!SDL_QueueAudio(audio, queued, sizeof(queued)));
    assert(wait_audio_queue(0));
    assert(!playback_audio && !SDL_GetQueuedAudioSize(audio) && !*message);
    static OfflineList offline_test;
    assert(!mkdir("offline", 0777));
    FILE *offline_video = fopen("offline/0123456789abcdef.avi", "wb");
    assert(offline_video && fputc('x', offline_video) != EOF && !fclose(offline_video));
    FILE *installed_game = fopen("installed-game.xbe", "wb");
    assert(installed_game && fputc('g', installed_game) != EOF && !fclose(installed_game));
    offline_test.count = 2;
    offline_test.items[0].type = 'M';
    strcpy(offline_test.items[0].id, "0123456789abcdef");
    offline_test.items[0].complete = true;
    offline_test.items[0].bytes = 1;
    offline_test.items[1].type = 'G';
    memset(offline_test.items[1].id, 'a', 64);
    offline_test.items[1].id[64] = 0;
    strcpy(offline_test.items[1].metadata, "installed-game.xbe");
    offline_test.items[1].complete = true;
    assert(offline_save("offline-selections.bin", &offline_test));
    assert(offline_clear("offline-selections.bin", "offline", &offline_test));
    assert(offline_test.count == 1 && !offline_chosen(&offline_test.items[0]));
    assert(access("offline/0123456789abcdef.avi", F_OK) && !access("installed-game.xbe", F_OK));
    assert(offline_load("offline-selections.bin", &offline_test) && offline_test.count == 1);
    Row offline_row = {.action = XBOX_INSTALL, .title = "Installed game", .link = offline_test.items[0].id};
    assert(!offline_selected(&offline_test, &offline_row));
    assert(offline_toggle("offline-selections.bin", &offline_test, &offline_row));
    assert(offline_selected(&offline_test, &offline_row));
    OfflineItem episode = {.type = 'M'};
    strcpy(episode.metadata, "{\"path\":\"Shows/Example/Season 2/Episode 3.mp4\",\"mediaType\":\"episode\",");
    char folder[64];
    assert(offline_media_kind(&episode, "episode"));
    assert(offline_media_folder(&episode, 0, folder, sizeof(folder)) && !strcmp(folder, "Season 2"));
    assert(offline_media_folder(&episode, 1, folder, sizeof(folder)) && !strcmp(folder, "Example"));
    assert(offline_event_append("offline-events.bin", "{\"positionMs\":12000}"));
    assert(offline_event_flush("offline-events.bin", reject_offline_event, 4) == 0);
    assert(offline_event_flush("offline-events.bin", receive_offline_event, 4) == 1);
    assert(offline_events_received == 1);
    assert(offline_event_flush("offline-events.bin", receive_offline_event, 4) == 0);
    char first_path[96], other_path[96];
    assert(offline_event_path("offline-events", "10.0.0.2:4229", "player-a",
                              first_path, sizeof(first_path)));
    assert(offline_event_path("offline-events", "10.0.0.2:4229", "player-b",
                              other_path, sizeof(other_path)));
    assert(strcmp(first_path, other_path));
    prepare_launch();
    SDL_Quit();
    puts("Xbox navigation, pairing, catalog, transfer and settings passed");
    return 0;
}
