#include "menu_sound.h"
#include "platform_libc.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <xsdk/audio.h>

#include "menu_sounds.h"

static pthread_t worker;
static bool started;
static atomic_bool finished, stopping;
static atomic_int requested;

static void *play_cues(void *unused)
{
    (void)unused;
    if (!NT_SUCCESS(xsdk_audio_open(0))) {
        atomic_store(&finished, true);
        return NULL;
    }
    int current = -1;
    unsigned offset = 0;
    uint32_t idle_since = SDL_GetTicks();
    while (!atomic_load(&stopping)) {
        int next = atomic_exchange(&requested, -1);
        if (next >= 0 && next < 24) {
            current = next;
            offset = 0;
        }
        if (current < 0 && SDL_GetTicks() - idle_since > 300)
            break;
        float *frame;
        if (!NT_SUCCESS(xsdk_audio_next_frame(40, &frame)))
            continue;
        memset(frame, 0, XSDK_AUDIO_FRAME_FLOATS * sizeof(float));
        if (current >= 0) {
            const unsigned pack = (unsigned)current / 4, cue = (unsigned)current % 4;
            unsigned remaining = menu_clips[pack][cue].count - offset;
            unsigned samples = remaining < XSDK_AUDIO_FRAME_SAMPLES ? remaining : XSDK_AUDIO_FRAME_SAMPLES;
            for (unsigned i = 0; i < samples; ++i) {
                float sample = menu_clips[pack][cue].data[offset + i] / 32768.0f;
                frame[XSDK_AUDIO_FRONT_LEFT * XSDK_AUDIO_FRAME_SAMPLES + i] = sample;
                frame[XSDK_AUDIO_FRONT_RIGHT * XSDK_AUDIO_FRAME_SAMPLES + i] = sample;
            }
            offset += samples;
            if (offset == menu_clips[pack][cue].count) {
                current = -1;
                idle_since = SDL_GetTicks();
            }
        }
        xsdk_audio_queue_frame();
    }
    xsdk_audio_close();
    atomic_store(&finished, true);
    return NULL;
}

void menu_sound_stop(void)
{
    if (!started)
        return;
    atomic_store(&stopping, true);
    pthread_join(worker, NULL);
    started = false;
    atomic_store(&requested, -1);
}

void menu_sound_play(unsigned pack, unsigned cue)
{
    if (pack >= 6 || cue >= 4)
        return;
    if (started && atomic_load(&finished)) {
        pthread_join(worker, NULL);
        started = false;
    }
    atomic_store(&requested, (int)(pack * 4 + cue));
    if (!started) {
        atomic_store(&stopping, false);
        atomic_store(&finished, false);
        started = pthread_create(&worker, NULL, play_cues, NULL) == 0;
    }
}
