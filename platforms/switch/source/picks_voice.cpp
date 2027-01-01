#include "picks_voice.hpp"
#include "client.hpp"

#include <SDL2/SDL.h>

#include <cstdio>
#include <vector>

namespace tater {

namespace {
void voice_log(const char *stage, const char *detail = "") {
    FILE *log = std::fopen("sdmc:/switch/tater-tube-retro/picks-voice.log", "ab");
    if (!log) return;
    std::fprintf(log, "%.48s %.120s\n", stage, detail);
    std::fclose(log);
}
}

std::string speak_picks(const std::string &address, const std::string &token,
                        const std::string &batch_id, const std::string &watch_id,
                        const std::string &game_id, const std::atomic_bool &cancel) {
    voice_log("request");
    std::string failure;
    const std::vector<unsigned char> wav = fetch_picks_voice(address, token,
        batch_id, watch_id, game_id, cancel, &failure);
    if (cancel) return {};
    if (wav.empty()) {
        voice_log("fetch failed", failure.c_str());
        return failure.empty() ? "Voice audio is unavailable" : failure;
    }
    char size[32];
    std::snprintf(size, sizeof(size), "%zu bytes", wav.size());
    voice_log("audio received", size);
    SDL_RWops *source = SDL_RWFromConstMem(wav.data(), static_cast<int>(wav.size()));
    SDL_AudioSpec input{};
    Uint8 *samples = nullptr;
    Uint32 length = 0;
    if (!source) {
        voice_log("open WAV failed", SDL_GetError());
        return "Could not open Tater's voice audio";
    }
    if (!SDL_LoadWAV_RW(source, 1, &input, &samples, &length)) {
        voice_log("decode WAV failed", SDL_GetError());
        return "Could not decode Tater's voice audio";
    }
    SDL_AudioCVT conversion{};
    if (SDL_BuildAudioCVT(&conversion, input.format, input.channels, input.freq,
                          AUDIO_S16SYS, 2, 48000) < 0) {
        voice_log("convert WAV failed", SDL_GetError());
        SDL_FreeWAV(samples);
        return "Could not convert Tater's voice audio";
    }
    conversion.len = static_cast<int>(length);
    conversion.buf = static_cast<Uint8 *>(SDL_malloc(length * conversion.len_mult));
    if (!conversion.buf) {
        voice_log("voice memory unavailable");
        SDL_FreeWAV(samples);
        return "Not enough memory for Tater's voice";
    }
    SDL_memcpy(conversion.buf, samples, length);
    SDL_FreeWAV(samples);
    if (SDL_ConvertAudio(&conversion) < 0 || cancel) {
        if (!cancel) voice_log("audio conversion failed", SDL_GetError());
        SDL_free(conversion.buf);
        return cancel ? std::string{} : "Could not convert Tater's voice audio";
    }
    SDL_AudioSpec wanted{}, actual{};
    wanted.freq = 48000;
    wanted.format = AUDIO_S16SYS;
    wanted.channels = 2;
    wanted.samples = 1024;
    const SDL_AudioDeviceID device = SDL_OpenAudioDevice(nullptr, 0, &wanted, &actual, 0);
    if (!device || actual.freq != wanted.freq || actual.channels != wanted.channels ||
        actual.format != wanted.format) {
        voice_log("audio device unavailable", SDL_GetError());
        if (device) SDL_CloseAudioDevice(device);
        SDL_free(conversion.buf);
        return "Could not open the Switch audio output";
    }
    if (SDL_QueueAudio(device, conversion.buf, static_cast<Uint32>(conversion.len_cvt)) < 0) {
        voice_log("audio queue failed", SDL_GetError());
        SDL_CloseAudioDevice(device);
        SDL_free(conversion.buf);
        return "Could not play Tater's voice audio";
    }
    SDL_free(conversion.buf);
    SDL_PauseAudioDevice(device, 0);
    voice_log("playing");
    while (!cancel && SDL_GetQueuedAudioSize(device)) SDL_Delay(20);
    SDL_ClearQueuedAudio(device);
    SDL_CloseAudioDevice(device);
    voice_log(cancel ? "canceled" : "finished");
    return {};
}

} // namespace tater
