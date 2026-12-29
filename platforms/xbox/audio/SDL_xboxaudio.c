/* SDL 2 adapter for nxdk-audio. The DSP streams stereo PCM on original Xbox. */
#include "SDL_internal.h"

#if SDL_AUDIO_DRIVER_XBOX
#include "SDL_audio.h"
#include "SDL_timer.h"
#include "SDL_sysaudio.h"
#include "SDL_audio_c.h"
#include <nxaudio.h>
#include <xboxkrnl/xboxkrnl.h>

enum { XBOX_AUDIO_BUFFERS = 2, XBOX_AUDIO_FRAMES = 1024 };

struct SDL_PrivateAudioData {
    nxAudioVoice voice;
    nxAudioBuffer buffers[XBOX_AUDIO_BUFFERS];
    Uint8 *samples[XBOX_AUDIO_BUFFERS];
    KSEMAPHORE completed;
    unsigned next;
    SDL_bool driver_ready;
    SDL_bool voice_ready;
    SDL_bool running;
    SDL_bool queue_failed;
};

static void buffer_finished(nxAudioVoice *voice, void *context)
{
    (void)voice;
    struct SDL_PrivateAudioData *state = context;
    KeReleaseSemaphore(&state->completed, IO_SOUND_INCREMENT, 1, FALSE);
}

static void close_device(SDL_AudioDevice *device)
{
    struct SDL_PrivateAudioData *state = device->hidden;
    if (!state)
        return;
    if (state->voice_ready)
        nxAudioVoiceDestroy(&state->voice);
    if (state->driver_ready)
        nxAudioShutdown();
    for (unsigned i = 0; i < XBOX_AUDIO_BUFFERS; ++i) {
        if (state->samples[i])
            MmFreeContiguousMemory(state->samples[i]);
    }
    SDL_free(state);
    device->hidden = NULL;
}

static int open_device(SDL_AudioDevice *device, void *handle, const char *name, int capture)
{
    (void)handle;
    (void)name;
    (void)capture;
    struct SDL_PrivateAudioData *state = SDL_calloc(1, sizeof(*state));
    if (!state)
        return SDL_OutOfMemory();
    device->hidden = state;
    device->spec.freq = 48000;
    device->spec.channels = 2;
    device->spec.format = AUDIO_S16LSB;
    device->spec.samples = XBOX_AUDIO_FRAMES;
    SDL_CalculateAudioSpec(&device->spec);

    const nxAudioInitParams settings = {0};
    const nxAudioFormat format = {
        .sample_rate = 48000,
        .channels = 2,
        .bytes_per_sample = 2,
        .codec = NX_AUDIO_CODEC_PCM,
        .type = NX_VOICE_TYPE_2D_STREAM,
    };
    if (!(state->driver_ready = nxAudioInit(&settings)) ||
        !(state->voice_ready = nxAudioVoiceCreate(&state->voice, &format))) {
        close_device(device);
        return SDL_SetError("Could not initialize the Xbox DSP audio voice");
    }
    nxAudioVoiceSetMasterGain(&state->voice, 1.0f);
    for (unsigned i = 0; i < XBOX_AUDIO_BUFFERS; ++i) {
        state->samples[i] = MmAllocateContiguousMemory(device->spec.size);
        if (!state->samples[i] ||
            !nxAudioBufferInitialize(&state->buffers[i], state->samples[i], device->spec.size)) {
            close_device(device);
            return SDL_SetError("Could not allocate Xbox DSP audio buffers");
        }
    }
    KeInitializeSemaphore(&state->completed, 0, XBOX_AUDIO_BUFFERS);
    nxAudioBufferSetCallback(&state->voice, buffer_finished, state);
    SDL_memset(state->samples[0], device->spec.silence, device->spec.size);
    if (!nxAudioBufferQueue(&state->voice, &state->buffers[0])) {
        close_device(device);
        return SDL_SetError("Could not prime Xbox DSP audio output");
    }
    state->next = 1;
    return 0;
}

static Uint8 *get_buffer(SDL_AudioDevice *device)
{
    return device->hidden->samples[device->hidden->next];
}

static void play_device(SDL_AudioDevice *device)
{
    struct SDL_PrivateAudioData *state = device->hidden;
    if (!nxAudioBufferQueue(&state->voice, &state->buffers[state->next])) {
        state->queue_failed = SDL_TRUE;
        return;
    }
    state->next = (state->next + 1) % XBOX_AUDIO_BUFFERS;
    // Start after both descriptors are valid. The first holds silence.
    if (!state->running) {
        state->running = nxAudioVoiceStart(&state->voice);
        state->queue_failed = !state->running;
    }
}

static void wait_device(SDL_AudioDevice *device)
{
    struct SDL_PrivateAudioData *state = device->hidden;
    LARGE_INTEGER timeout;
    timeout.QuadPart = -200000;
    // SDL must be able to join this thread even if the hardware stops.
    // While waiting, leave both buffers owned by the DSP untouched.
    while (!SDL_AtomicGet(&device->shutdown)) {
        if (state->queue_failed) {
            SDL_Delay(20);
        } else if (KeWaitForSingleObject(&state->completed, Executive, KernelMode, FALSE,
                                         &timeout) == STATUS_SUCCESS) {
            return;
        }
    }
}

static int init_driver(SDL_AudioDriverImpl *driver)
{
    driver->OpenDevice = open_device;
    driver->CloseDevice = close_device;
    driver->GetDeviceBuf = get_buffer;
    driver->PlayDevice = play_device;
    driver->WaitDevice = wait_device;
    driver->OnlyHasDefaultOutputDevice = 1;
    return 1;
}

AudioBootStrap XBOXAUDIO_bootstrap = {
    "xbox", "Original Xbox DSP audio driver", init_driver, 0
};
#endif
