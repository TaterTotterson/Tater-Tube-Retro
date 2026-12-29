#!/usr/bin/env python3
"""Allow the nxdk SDL audio thread to exit when its DMA notification has stalled."""

from pathlib import Path
import sys


def replace_once(source, original, replacement):
    if source.count(original) != 1:
        raise SystemExit("Xbox SDL audio source differs from the pinned SDK")
    return source.replace(original, replacement)


root = Path(sys.argv[1]) / "src/audio"
backend = root / "xbox/SDL_xboxaudio.c"
core = root / "SDL_audio.c"

backend_source = replace_once(
    backend.read_text(),
    "static void\nXBOXAUDIO_WaitDevice(_THIS)",
    """void
SDL_XboxWakeAudioForClose(_THIS)
{
    if (_this->hidden && _this->hidden->playsem) {
        SDL_SemPost(_this->hidden->playsem);
    }
}

static void
XBOXAUDIO_WaitDevice(_THIS)""",
)
core_source = replace_once(
    core.read_text(),
    "static void\nclose_audio_device(SDL_AudioDevice * device)",
    """#if SDL_AUDIO_DRIVER_XBOX
extern void SDL_XboxWakeAudioForClose(SDL_AudioDevice *device);
#endif

static void
close_audio_device(SDL_AudioDevice * device)""",
)
core_source = replace_once(
    core_source,
    "    if (device->thread != NULL) {\n        SDL_WaitThread(device->thread, NULL);",
    """    if (device->thread != NULL) {
#if SDL_AUDIO_DRIVER_XBOX
        /* The playback thread may still be waiting for an AC97 interrupt. */
        if (SDL_strcmp(current_audio.name, "xbox") == 0) {
            SDL_XboxWakeAudioForClose(device);
        }
#endif
        SDL_WaitThread(device->thread, NULL);""",
)
backend.write_text(backend_source)
core.write_text(core_source)
