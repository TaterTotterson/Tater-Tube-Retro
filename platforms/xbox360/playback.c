#include "playback.h"
#include "avi.h"
#include "blit.h"
#include "platform_libc.h"
#include "voice.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <xvid.h>
#include <xsdk/audio.h>

enum {
    VIDEO_WIDTH = 720,
    VIDEO_HEIGHT = 480,
    VIDEO_FPS = 24,
    XVID_PADDING = 64,
    AUDIO_RING = 8192,
    AUDIO_PREFILL = 1024,
};

typedef struct {
    pthread_t thread;
    atomic_uint written, read;
    atomic_bool finishing, stop, paused;
    int16_t pcm[AUDIO_RING][2];
} Audio;

static Audio audio;
static unsigned char packet[AVI_PACKET_LIMIT + XVID_PADDING];
static unsigned char video_pixels[VIDEO_WIDTH * VIDEO_HEIGHT * 4];

static bool xvid_reset(void **decoder)
{
    if (*decoder) {
        xvid_decore(*decoder, XVID_DEC_DESTROY, NULL, NULL);
        *decoder = NULL;
    }
    xvid_dec_create_t create = {
        .version = XVID_VERSION, .width = VIDEO_WIDTH, .height = VIDEO_HEIGHT, .num_threads = 1,
    };
    if (xvid_decore(NULL, XVID_DEC_CREATE, &create, NULL) < 0)
        return false;
    *decoder = create.handle;
    return *decoder != NULL;
}

static bool xvid_frame(void *decoder, size_t length, bool *shown)
{
    *shown = false;
    memset(packet + length, 0, XVID_PADDING);
    xvid_dec_frame_t frame = {
        .version = XVID_VERSION, .general = XVID_LOWDELAY,
        .bitstream = packet, .length = (int)length,
    };
    frame.output.csp = XVID_CSP_RGBA;
    frame.output.plane[0] = video_pixels;
    frame.output.stride[0] = VIDEO_WIDTH * 4;
    while (frame.length > 0) {
        xvid_dec_stats_t stats = {.version = XVID_VERSION};
        int consumed = xvid_decore(decoder, XVID_DEC_DECODE, &frame, &stats);
        if (consumed <= 0 || consumed > frame.length)
            return false;
        if (stats.type > 0) {
            for (size_t i = 3; i < sizeof(video_pixels); i += 4)
                video_pixels[i] = 255;
            *shown = true;
            return true;
        }
        frame.bitstream = (unsigned char *)frame.bitstream + consumed;
        frame.length -= consumed;
    }
    return true;
}

static void delay_ms(unsigned ms)
{
    struct timespec delay = {0, 1000000L * ms};
    nanosleep(&delay, NULL);
}

static void *audio_thread(void *unused)
{
    (void)unused;
    while (!atomic_load(&audio.stop)) {
        unsigned read = atomic_load(&audio.read);
        unsigned ready = atomic_load(&audio.written) - read;
        if (ready < AUDIO_PREFILL && !atomic_load(&audio.finishing)) {
            delay_ms(2);
            continue;
        }
        break;
    }
    while (!atomic_load(&audio.stop)) {
        unsigned read = atomic_load(&audio.read);
        unsigned ready = atomic_load(&audio.written) - read;
        if (!ready && atomic_load(&audio.finishing))
            break;
        float *frame;
        NTSTATUS result = xsdk_audio_next_frame(40, &frame);
        if (result == STATUS_IO_TIMEOUT)
            continue;
        if (!NT_SUCCESS(result))
            break;
        memset(frame, 0, XSDK_AUDIO_FRAME_FLOATS * sizeof(float));
        unsigned samples = ready < XSDK_AUDIO_FRAME_SAMPLES ? ready : XSDK_AUDIO_FRAME_SAMPLES;
        if (atomic_load(&audio.paused))
            samples = 0;
        for (unsigned i = 0; i < samples; ++i) {
            const int16_t *pcm = audio.pcm[(read + i) % AUDIO_RING];
            frame[XSDK_AUDIO_FRONT_LEFT * XSDK_AUDIO_FRAME_SAMPLES + i] = pcm[0] / 32768.0f;
            frame[XSDK_AUDIO_FRONT_RIGHT * XSDK_AUDIO_FRAME_SAMPLES + i] = pcm[1] / 32768.0f;
        }
        xsdk_audio_queue_frame();
        atomic_store(&audio.read, read + samples);
    }
    atomic_store(&audio.stop, true);
    return NULL;
}

static bool audio_open(void)
{
    if (!NT_SUCCESS(xsdk_audio_open(0)))
        return false;
    atomic_store(&audio.read, 0);
    atomic_store(&audio.written, 0);
    atomic_store(&audio.finishing, false);
    atomic_store(&audio.stop, false);
    if (!pthread_create(&audio.thread, NULL, audio_thread, NULL))
        return true;
    xsdk_audio_close();
    return false;
}

void playback_pause(bool paused)
{
    atomic_store(&audio.paused, paused);
}

static int16_t sample_le(const unsigned char *p)
{
    return (int16_t)(p[0] | (p[1] << 8));
}

static bool audio_packet(size_t length, Progress progress)
{
    unsigned frames = length / 4;
    for (unsigned copied = 0; copied < frames;) {
        unsigned written = atomic_load(&audio.written);
        unsigned room = AUDIO_RING - (written - atomic_load(&audio.read));
        if (atomic_load(&audio.stop) || !progress(0, 0))
            return false;
        if (!room) {
            delay_ms(3);
            continue;
        }
        unsigned samples = frames - copied < room ? frames - copied : room;
        for (unsigned i = 0; i < samples; ++i) {
            unsigned dest = (written + i) % AUDIO_RING;
            const unsigned char *p = packet + 4 * (copied + i);
            audio.pcm[dest][0] = sample_le(p);
            audio.pcm[dest][1] = sample_le(p + 2);
        }
        atomic_store(&audio.written, written + samples);
        copied += samples;
    }
    return true;
}

static void audio_close(bool drain, Progress progress)
{
    if (drain) {
        atomic_store(&audio.finishing, true);
        uint32_t start = SDL_GetTicks();
        while (!atomic_load(&audio.stop) && SDL_GetTicks() - start < 250 && progress(0, 0))
            delay_ms(3);
        // The feeder has submitted the last slot, which the driver still has to play.
        start = SDL_GetTicks();
        while (SDL_GetTicks() - start < 50 && progress(0, 0))
            delay_ms(3);
    }
    atomic_store(&audio.stop, true);
    pthread_join(audio.thread, NULL);
    xsdk_audio_close();
}

static const char *play_avi(Response *response, bool wide, uint32_t width, uint32_t height,
                            Progress progress, VideoResult *result)
{
    Blit video = {0};
    if (!blit_open(&video, VIDEO_WIDTH, VIDEO_HEIGHT, wide)) {
        blit_close(&video);
        return "Could not open the Xbox 360 video renderer.";
    }
    xvid_gbl_init_t init = {.version = XVID_VERSION, .cpu_flags = XVID_CPU_FORCE};
    void *decoder = NULL;
    if (xvid_global(NULL, XVID_GBL_INIT, &init, NULL) < 0 || !xvid_reset(&decoder)) {
        blit_close(&video);
        return "Could not open the Xbox 360 Xvid decoder.";
    }
    AviReader reader = {.response = response};
    bool audio_active = false;
    uint32_t start = 0, frames = 0;
    unsigned active_stream = 0;
    const char *error = NULL;
    for (;;) {
        size_t length;
        AviPacket next = avi_read(&reader, packet, &length);
        if (next == AVI_END) {
            result->completed = frames != 0;
            break;
        }
        if (!progress(0, 0))
            break;
        if (next == AVI_ERROR) {
            result->interrupted = true;
            error = response->error[0] ? response->error : "The server sent an incomplete AVI stream.";
            break;
        }
        if (next == AVI_AUDIO) {
            if (!audio_active && !(audio_active = audio_open())) {
                error = "Could not open Xbox 360 audio.";
                break;
            }
            if (!audio_packet(length, progress))
                break;
            continue;
        }
        if (reader.streams != active_stream) {
            if (active_stream && !xvid_reset(&decoder)) {
                error = "Could not reset the Xbox 360 Xvid decoder.";
                break;
            }
            active_stream = reader.streams;
        }
        bool shown = false;
        if (!xvid_frame(decoder, length, &shown)) {
            error = "The server sent an invalid Xvid video frame.";
            break;
        }
        if (!shown)
            continue;
        uint32_t now = SDL_GetTicks();
        if (!frames)
            start = now;
        uint32_t due = start + (uint32_t)((uint64_t)frames * 1000u / VIDEO_FPS);
        if ((int32_t)(now - due) > 220) {
            start += now - due;
            due = now;
        }
        while ((int32_t)(SDL_GetTicks() - due) < 0 && progress(0, 0))
            delay_ms(2);
        bool displayed = progress(0, 0) && blit_present(&video, width, height, video_pixels);
        if (!displayed) {
            error = "Could not present the video frame.";
            break;
        }
        ++frames;
    }
    if (audio_active)
        audio_close(frames && !error, progress);
    xvid_decore(decoder, XVID_DEC_DESTROY, NULL, NULL);
    blit_close(&video);
    result->started = frames != 0;
    result->seconds = frames / VIDEO_FPS;
    return error ? error : frames ? NULL : "The stream contained no video frames.";
}

const char *play_video(const Server *server, Response *response, const Row *row,
                       uint32_t width, uint32_t height, Progress progress, VideoResult *result)
{
    *result = (VideoResult){0};
    const char *error;
    if (!strncmp(row->link, "game:/offline/", sizeof("game:/offline/") - 1) ?
        !local_file_response(response, row->link, "xbox-xvid-16x9-v1") :
        !server_media(server, response, row, progress))
        error = response->error;
    else if (!strcmp(response->output, "xbox-xvid-16x9-v1"))
        error = play_avi(response, true, width, height, progress, result);
    else if (!strcmp(response->output, "xbox-xvid-4x3-v1"))
        error = play_avi(response, false, width, height, progress, result);
    else
        error = "Update Tater Tube Server for Xbox 360 Xvid playback.";
    disconnect(response);
    return error;
}

static const char *play_pcm(Response *response, Progress progress, MusicFrame render)
{
    if (!audio_open())
        return "Could not open Xbox 360 audio.";
    size_t remainder = 0;
    bool any = false;
    const char *error = NULL;
    uint32_t last_frame = SDL_GetTicks();
    unsigned levels[TAPE_BANDS] = {0};
    while (progress(0, 0)) {
        int n = receive(response, packet + remainder, 8192 - remainder);
        if (n <= 0) {
            if (n < 0)
                error = response->error;
            else if (remainder)
                error = "The server sent an incomplete audio stream.";
            break;
        }
        size_t bytes = (size_t)n + remainder;
        size_t samples = bytes & ~(size_t)3;
        if (!audio_packet(samples, progress))
            break;
        any |= samples != 0;
        uint32_t now = SDL_GetTicks();
        if (now - last_frame >= 100) {
            static const int coefficients[TAPE_BANDS] = {
                32766, 32758, 32746, 32706, 32610, 32413, 31972,
                30986, 28899, 24279, 16151, 3212, -17190, -30853,
            };
            int values[512] = {0};
            size_t groups = samples / 8 < 512 ? samples / 8 : 512;
            for (size_t i = 0; i < groups; ++i) {
                int sum = 0;
                for (unsigned j = 0; j < 4; ++j)
                    sum += sample_le(packet + i * 8 + j * 2);
                unsigned weight = i < 512 - i ? (unsigned)i : 511u - (unsigned)i;
                values[i] = sum * (int)weight / 65536;
            }
            for (unsigned band = 0; band < TAPE_BANDS; ++band) {
                int32_t previous = 0, before = 0;
                for (unsigned i = 0; i < 512; ++i) {
                    int32_t next = values[i] + (int32_t)((int64_t)coefficients[band] * previous / 16384) - before;
                    before = previous;
                    previous = next;
                }
                int64_t power = (int64_t)previous * previous + (int64_t)before * before -
                                ((int64_t)coefficients[band] * previous / 16384) * before;
                unsigned level = 0;
                for (int64_t threshold = 2048; level < 12 && power > threshold; threshold *= 2)
                    ++level;
                unsigned decay = levels[band] ? levels[band] - 1 : 0;
                levels[band] = level > decay ? level : decay;
            }
            render(atomic_load(&audio.read) / 48000, levels);
            last_frame = now;
        }
        remainder = bytes - samples;
        memmove(packet, packet + samples, remainder);
    }
    audio_close(any && !error, progress);
    return error ? error : any ? NULL : "The stream contained no audio samples.";
}

const char *play_track(const Server *server, Response *response, const Row *row,
                       Progress progress, MusicFrame render)
{
    const char *error;
    if (!server_media(server, response, row, progress))
        error = response->error;
    else if (strcmp(response->output, "xbox-pcm-v1"))
        error = "Update Tater Tube Server for Tape Deck playback.";
    else
        error = play_pcm(response, progress, render);
    disconnect(response);
    return error;
}

static bool voice_audio_frames(const int16_t *pcm, unsigned frames, void *context)
{
    Progress progress = *(Progress *)context;
    while (frames) {
        unsigned written = atomic_load(&audio.written);
        unsigned room = AUDIO_RING - (written - atomic_load(&audio.read));
        if (atomic_load(&audio.stop) || (progress && !progress(0, 0)))
            return false;
        if (!room) {
            delay_ms(2);
            continue;
        }
        unsigned take = frames < room ? frames : room;
        for (unsigned i = 0; i < take; ++i) {
            int16_t *dest = audio.pcm[(written + i) % AUDIO_RING];
            dest[0] = pcm[i * 2];
            dest[1] = pcm[i * 2 + 1];
        }
        atomic_store(&audio.written, written + take);
        pcm += take * 2;
        frames -= take;
    }
    return true;
}

bool play_narration(Response *response, Progress progress)
{
    if (!audio_open()) {
        disconnect(response);
        return false;
    }
    bool played = voice_wav(response, voice_audio_frames, &progress, progress);
    disconnect(response);
    audio_close(played, progress);
    return played;
}
