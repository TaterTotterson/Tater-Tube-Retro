// Standalone Xport launch target. This executable never needs server credentials.
#include <SDL.h>
#include <libretro.h>
#include <hal/debug.h>
#include <hal/video.h>
#include <hal/xbox.h>
#include <nxdk/mount.h>
#include <windows.h>
#include <zlib.h>
#include "../library.h"
#include <stdlib.h>
#include <string.h>

static SDL_Renderer *renderer;
static SDL_Texture *screen;
static SDL_AudioDeviceID audio;
static SDL_GameController *pads[2];
static SDL_AudioStream *samples;
static char destination[450];
static bool quitting;

static bool option(unsigned cmd, void *data)
{
    switch (cmd) {
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        return *(enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_RGB565;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
        *(bool *)data = true;
        return true;
    case RETRO_ENVIRONMENT_SHUTDOWN:
        quitting = true;
        return true;
    default:
        return false;
    }
}

static void video(const void *data, unsigned w, unsigned h, size_t stride)
{
    if (!data || !w || !h || w > 512 || h > 512)
        return;
    SDL_Rect rect = {0, 0, w, h};
    SDL_UpdateTexture(screen, &rect, data, stride);
    SDL_RenderCopy(renderer, screen, &rect, NULL);
    SDL_RenderPresent(renderer);
}

static size_t sound(const int16_t *pcm, size_t frames)
{
    if (!samples || !audio)
        return frames;
    SDL_AudioStreamPut(samples, pcm, (int)frames * 4);
    static int16_t out[4096];
    int n;
    while ((n = SDL_AudioStreamGet(samples, out, sizeof(out))) > 0) {
        if (SDL_GetQueuedAudioSize(audio) < 19200)
            SDL_QueueAudio(audio, out, n);
    }
    return frames;
}

static void sample(int16_t l, int16_t r)
{
    int16_t pair[] = {l, r};
    sound(pair, 1);
}

static void poll(void)
{
    SDL_PumpEvents();
    for (int i = 0; i < 2; i++) {
        if (pads[i] && !SDL_GameControllerGetAttached(pads[i])) {
            SDL_GameControllerClose(pads[i]);
            pads[i] = NULL;
        }
        if (!pads[i] && i < SDL_NumJoysticks())
            pads[i] = SDL_GameControllerOpen(i);
    }
    if (pads[0] && SDL_GameControllerGetButton(pads[0], SDL_CONTROLLER_BUTTON_BACK) &&
        SDL_GameControllerGetButton(pads[0], SDL_CONTROLLER_BUTTON_START))
        quitting = true;
}

static int16_t button(unsigned port, unsigned device, unsigned index, unsigned id)
{
    (void)index;
    if (port >= 2 || !pads[port] || device != RETRO_DEVICE_JOYPAD || id >= 12)
        return 0;
    static const unsigned map[] = {SDL_CONTROLLER_BUTTON_A,
                                   SDL_CONTROLLER_BUTTON_X,
                                   SDL_CONTROLLER_BUTTON_BACK,
                                   SDL_CONTROLLER_BUTTON_START,
                                   SDL_CONTROLLER_BUTTON_DPAD_UP,
                                   SDL_CONTROLLER_BUTTON_DPAD_DOWN,
                                   SDL_CONTROLLER_BUTTON_DPAD_LEFT,
                                   SDL_CONTROLLER_BUTTON_DPAD_RIGHT,
                                   SDL_CONTROLLER_BUTTON_B,
                                   SDL_CONTROLLER_BUTTON_Y,
                                   SDL_CONTROLLER_BUTTON_LEFTSHOULDER,
                                   SDL_CONTROLLER_BUTTON_RIGHTSHOULDER};
    SDL_GameController *pad = pads[port];
    if (SDL_GameControllerGetButton(pad, map[id]))
        return 1;
    if (id == 10 || id == 11)
        return SDL_GameControllerGetAxis(pad, id == 10 ? SDL_CONTROLLER_AXIS_TRIGGERLEFT
                                                       : SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 12000;
    int x = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX);
    int y = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
    return (id == 4 && y < -16000) || (id == 5 && y > 16000) || (id == 6 && x < -16000) ||
           (id == 7 && x > 16000);
}

static unsigned short le16(const unsigned char *p)
{
    return p[0] | p[1] << 8;
}
static unsigned le32(const unsigned char *p)
{
    return le16(p) | (unsigned)le16(p + 2) << 16;
}

// ZIP central directory handles data descriptors. Never extract archive paths.
static void *read_rom(FILE *fp, size_t *size, bool zip)
{
    enum { MAX_ROM = 8 * 1024 * 1024 + 512 };
    fseek(fp, 0, SEEK_END);
    long end = ftell(fp);
    if (end < 1024 || end > 16 * 1024 * 1024)
        return NULL;
    unsigned length = end, offset = 0, method = 0, packed = end, crc = 0;
    if (zip) {
        static unsigned char hdr[65557];
        int tail = end < (long)sizeof(hdr) ? end : (long)sizeof(hdr);
        fseek(fp, end - tail, SEEK_SET);
        if (fread(hdr, 1, tail, fp) != (size_t)tail)
            return NULL;
        int i = tail - 22;
        while (i >= 0 && le32(hdr + i) != 0x06054b50)
            --i;
        if (i < 0)
            return NULL;
        unsigned count = le16(hdr + i + 10), next = le32(hdr + i + 16);
        for (unsigned j = 0; j < count && j < 256; j++) {
            if (next >= (unsigned)end || fseek(fp, next, SEEK_SET) || fread(hdr, 1, 46, fp) != 46 ||
                le32(hdr) != 0x02014b50)
                return NULL;
            unsigned name = le16(hdr + 28);
            next += 46 + name + le16(hdr + 30) + le16(hdr + 32);
            if (name < 4 || name > 1024 || fread(hdr + 46, 1, name, fp) != name)
                continue;
            hdr[46 + name] = 0;
            char *ext = (char *)hdr + 46 + name - 4;
            if (SDL_strcasecmp(ext, ".sfc") && SDL_strcasecmp(ext, ".smc"))
                continue;
            method = le16(hdr + 10);
            crc = le32(hdr + 16);
            length = le32(hdr + 24);
            packed = le32(hdr + 20);
            unsigned pos = le32(hdr + 42);
            if (pos >= (unsigned)end || fseek(fp, pos, SEEK_SET) || fread(hdr, 1, 30, fp) != 30 ||
                le32(hdr) != 0x04034b50)
                return NULL;
            offset = pos + 30 + le16(hdr + 26) + le16(hdr + 28);
            break;
        }
        if (!offset)
            return NULL;
    }
    if (length < 1024 || length > MAX_ROM || offset >= (unsigned)end ||
        packed > (unsigned)end - offset || fseek(fp, offset, SEEK_SET))
        return NULL;
    void *buf = malloc(length);
    if (!buf)
        return NULL;
    bool ok = false;
    if (method == 0 && length == packed)
        ok = fread(buf, 1, length, fp) == length;
    if (method == 8) {
        z_stream stream = {0};
        stream.next_out = buf;
        stream.avail_out = length;
        if (inflateInit2(&stream, -MAX_WBITS) == Z_OK) {
            static unsigned char chunk[16384];
            while (packed) {
                unsigned take = packed > sizeof(chunk) ? sizeof(chunk) : packed;
                if (fread(chunk, 1, take, fp) != take)
                    break;
                packed -= take;
                stream.next_in = chunk;
                stream.avail_in = take;
                int status = inflate(&stream, Z_NO_FLUSH);
                if (status == Z_STREAM_END) {
                    ok = stream.total_out == length;
                    break;
                }
                if (status != Z_OK)
                    break;
            }
            inflateEnd(&stream);
        }
    }
    if (!ok || (zip && crc32(0, buf, length) != crc)) {
        free(buf);
        return NULL;
    }
    *size = length;
    return buf;
}

static bool battery(const char *stem, bool write)
{
    char path[128], tmp[128], old[128];
    snprintf(path, sizeof(path), "D:\\%.42s.srm", stem);
    snprintf(tmp, sizeof(tmp), "D:\\%.42s.tmp", stem);
    snprintf(old, sizeof(old), "D:\\%.42s.bak", stem);
    size_t n = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    void *data = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
    if (!n || !data)
        return true;
    if (!write) {
        FILE *f = fopen(path, "rb");
        if (!f)
            f = fopen(old, "rb");
        if (!f)
            return true;
        bool ok = fread(data, 1, n, f) == n;
        fclose(f);
        return ok;
    }
    FILE *f = fopen(tmp, "wb");
    if (!f)
        return false;
    bool ok = fwrite(data, 1, n, f) == n;
    if (fclose(f) || !ok)
        return false;
    remove(old);
    rename(path, old);
    if (rename(tmp, path)) {
        rename(old, path);
        return false;
    }
    return true;
}

static int finish(const char *message)
{
    if (message) {
        debugClearScreen();
        debugPrint("Tater Tube Retro\n\n%s\n", message);
        Sleep(4500);
    }
    XLaunchXBE(*destination ? destination : NULL);
    return 0;
}

int main(void)
{
    if (!XVideoSetMode(640, 480, 32, REFRESH_DEFAULT))
        return finish(NULL);
    const unsigned char *raw = NULL;
    unsigned long type;
    if (XGetLaunchInfo(&type, &raw) || !raw)
        return finish("Open a game from Game Center.");
    const EmulatorLaunch *launch = (const EmulatorLaunch *)raw;
    if (launch->marker != 0xEE456777 || launch->rom[299] || launch->return_xbe[99] ||
        launch->return_directory[349] || !strchr("EFG", launch->rom[0]) ||
        strncmp(launch->rom + 1, ":\\", 2) || strstr(launch->rom, ".."))
        return finish("Open a game from Game Center.");
    snprintf(destination, sizeof(destination), "%s%s", launch->return_directory,
             launch->return_xbe);
    char drive = launch->rom[0];
    if (!nxIsDriveMounted(drive))
        nxMountDrive(drive, drive == 'E'   ? "\\Device\\Harddisk0\\Partition1"
                            : drive == 'F' ? "\\Device\\Harddisk0\\Partition6"
                                           : "\\Device\\Harddisk0\\Partition7");
    FILE *fp = fopen(launch->rom, "rb");
    if (!fp)
        return finish("Cannot read the game on disk.");
    const char *dot = strrchr(launch->rom, '.');
    struct retro_game_info info = {.path = launch->rom};
    void *rom = read_rom(fp, &info.size, dot && !SDL_strcasecmp(dot, ".zip"));
    fclose(fp);
    if (!rom)
        return finish("Use an SFC, SMC or ZIP with a supported ROM.");
    info.data = rom;
    SDL_Window *window;
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) ||
        SDL_CreateWindowAndRenderer(640, 480, SDL_WINDOW_SHOWN, &window, &renderer))
        return finish("Cannot start the SNES display.");
    screen =
        SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, 512, 512);
    if (!screen)
        return finish("Cannot allocate the SNES screen.");
    retro_set_environment(option);
    retro_set_video_refresh(video);
    retro_set_audio_sample_batch(sound);
    retro_set_audio_sample(sample);
    retro_set_input_poll(poll);
    retro_set_input_state(button);
    retro_init();
    if (!retro_load_game(&info))
        return finish("This game could not be opened.");
    free(rom);
    struct retro_system_av_info av;
    retro_get_system_av_info(&av);
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        SDL_AudioSpec spec = {
            .freq = 48000, .format = AUDIO_S16LSB, .channels = 2, .samples = 1024};
        audio = SDL_OpenAudioDevice(NULL, 0, &spec, NULL, 0);
        samples =
            SDL_NewAudioStream(AUDIO_S16LSB, 2, av.timing.sample_rate, AUDIO_S16LSB, 2, 48000);
        if (audio)
            SDL_PauseAudioDevice(audio, 0);
    }
    char stem[40];
    snprintf(stem, sizeof(stem), "game-%08lx",
             (unsigned long)crc32(0, (const unsigned char *)strrchr(launch->rom, '\\'),
                                  strlen(strrchr(launch->rom, '\\'))));
    if (!battery(stem, false))
        return finish("Could not load your save. Original kept.");
    double next = SDL_GetTicks();
    while (!quitting) {
        retro_run();
        next += 1000.0 / av.timing.fps;
        double delay = next - SDL_GetTicks();
        if (delay >= 1)
            SDL_Delay((Uint32)delay);
        if (delay < -80)
            next = SDL_GetTicks();
    }
    bool saved = battery(stem, true);
    retro_unload_game();
    retro_deinit();
    SDL_Quit();
    return finish(saved ? NULL : "Could not write save RAM. Check free space.");
}
