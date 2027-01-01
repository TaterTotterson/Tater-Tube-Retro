#include "music_player.hpp"
#include "switch_ui_bridge.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>
}

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <vector>

namespace tater {
namespace {

constexpr int kRate = 48000;
constexpr Uint32 kQueueLimit = kRate * 4 / 2;
enum class Command { None, Stop, Previous, Next };

struct Session {
    AVFormatContext *format = nullptr;
    AVCodecContext *decoder = nullptr;
    AVPacket *packet = nullptr;
    AVFrame *frame = nullptr;
    SwrContext *resampler = nullptr;
    SDL_AudioDeviceID audio = 0;
    int stream = -1;
    uint64_t queued_frames = 0;
    unsigned levels[14]{};
    bool paused = false;
    ~Session() {
        if (audio) { SDL_ClearQueuedAudio(audio); SDL_CloseAudioDevice(audio); }
        swr_free(&resampler);
        av_frame_free(&frame);
        av_packet_free(&packet);
        avcodec_free_context(&decoder);
        avformat_close_input(&format);
    }
};

std::string clock_text() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    char text[20]{};
    if (!localtime_r(&now, &local) || !std::strftime(text, sizeof(text), "%I:%M %p", &local)) return "--:--";
    return text[0] == '0' ? text + 1 : text;
}

void meter(const int16_t *pcm, size_t frames, unsigned levels[14]) {
    static constexpr int coeff[14] = {
        32766, 32758, 32746, 32706, 32610, 32413, 31972,
        30986, 28899, 24279, 16151, 3212, -17190, -30853
    };
    int values[512]{};
    const size_t groups = std::min<size_t>(frames, 512);
    for (size_t i = 0; i < groups; ++i) {
        const size_t pos = frames > 512 ? i * frames / 512 : i;
        const int sample = (int(pcm[pos * 2]) + int(pcm[pos * 2 + 1])) / 2;
        const unsigned weight = i < 512 - i ? unsigned(i) : 511u - unsigned(i);
        values[i] = sample * int(weight) / 16384;
    }
    for (unsigned band = 0; band < 14; ++band) {
        int32_t previous = 0, before = 0;
        for (int sample : values) {
            const int32_t next = sample + int32_t(int64_t(coeff[band]) * previous / 16384) - before;
            before = previous;
            previous = next;
        }
        const int64_t power = int64_t(previous) * previous + int64_t(before) * before -
            (int64_t(coeff[band]) * previous / 16384) * before;
        unsigned level = 0;
        for (int64_t threshold = 2048; level < 12 && power > threshold; threshold *= 2) ++level;
        levels[band] = std::max(level, levels[band] ? levels[band] - 1 : 0u);
    }
}

void draw(SDL_Renderer *renderer, SDL_Texture *texture, const Entry &track,
          int index, int count, unsigned seconds, const unsigned levels[14], bool paused,
          bool update_available) {
    const std::string clock = clock_text();
    const void *pixels = switch_ui_tape(track.title.c_str(), track.detail.c_str(),
        track.album.c_str(), index, count, seconds, track.duration_seconds,
        levels, paused, clock.c_str(), update_available);
    if (!pixels || SDL_UpdateTexture(texture, nullptr, pixels, 1280 * 4) < 0) return;
    SDL_RenderClear(renderer);
    SDL_RenderCopy(renderer, texture, nullptr, nullptr);
    SDL_RenderPresent(renderer);
}

Command controls(PadState &pad, Session &session) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) if (event.type == SDL_QUIT) return Command::Stop;
    padUpdate(&pad);
    const u64 pressed = padGetButtonsDown(&pad);
    if (pressed & (HidNpadButton_B | HidNpadButton_Plus)) return Command::Stop;
    if (pressed & HidNpadButton_AnyLeft) return Command::Previous;
    if (pressed & HidNpadButton_AnyRight) return Command::Next;
    if (pressed & HidNpadButton_A) {
        session.paused = !session.paused;
        SDL_PauseAudioDevice(session.audio, session.paused ? 1 : 0);
    }
    return Command::None;
}

std::pair<Command, std::string> play_one(SDL_Renderer *renderer, SDL_Texture *texture,
    PadState &pad, const std::string &url, const Entry &track, int index, int count,
    bool update_available) {
    Session session;
    draw(renderer, texture, track, index, count, 0, session.levels, false, update_available);
    session.format = avformat_alloc_context();
    if (!session.format) return {Command::Stop, "Could not allocate the music stream."};
    AVDictionary *options = nullptr;
    av_dict_set(&options, "rw_timeout", "5000000", 0);
    av_dict_set(&options, "user_agent", "Tater-Tube-Retro-Switch/0.1", 0);
    const int opened = avformat_open_input(&session.format, url.c_str(), nullptr, &options);
    av_dict_free(&options);
    if (opened < 0 || avformat_find_stream_info(session.format, nullptr) < 0)
        return {Command::Stop, "Could not open this music stream."};
    session.stream = av_find_best_stream(session.format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (session.stream < 0) return {Command::Stop, "This track has no supported audio."};
    const AVCodecParameters *parameters = session.format->streams[session.stream]->codecpar;
    const AVCodec *codec = avcodec_find_decoder(parameters->codec_id);
    session.decoder = codec ? avcodec_alloc_context3(codec) : nullptr;
    if (!session.decoder || avcodec_parameters_to_context(session.decoder, parameters) < 0 ||
        avcodec_open2(session.decoder, codec, nullptr) < 0)
        return {Command::Stop, "Could not decode this track."};
    SDL_AudioSpec want{}, have{};
    want.freq = kRate;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    session.audio = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (!session.audio || have.freq != kRate || have.format != AUDIO_S16SYS || have.channels != 2)
        return {Command::Stop, "Could not open Switch audio."};
    session.packet = av_packet_alloc();
    session.frame = av_frame_alloc();
    if (!session.packet || !session.frame) return {Command::Stop, "Could not allocate audio buffers."};
    SDL_PauseAudioDevice(session.audio, 0);
    uint32_t last_draw = 0;
    bool finished = false;
    while (appletMainLoop()) {
        const Command command = controls(pad, session);
        if (command != Command::None) return {command, {}};
        const uint32_t now = SDL_GetTicks();
        const uint64_t pending = SDL_GetQueuedAudioSize(session.audio) / 4;
        const unsigned seconds = unsigned((session.queued_frames > pending ?
            session.queued_frames - pending : 0) / kRate);
        if (now - last_draw >= 100) {
            draw(renderer, texture, track, index, count, seconds, session.levels,
                 session.paused, update_available);
            last_draw = now;
        }
        if (session.paused || pending * 4 >= kQueueLimit) { SDL_Delay(8); continue; }
        if (finished) {
            if (!pending) return {Command::Next, {}};
            SDL_Delay(8);
            continue;
        }
        int error = av_read_frame(session.format, session.packet);
        if (error == AVERROR(EAGAIN)) { SDL_Delay(8); continue; }
        if (error < 0) {
            avcodec_send_packet(session.decoder, nullptr);
            finished = true;
        } else if (session.packet->stream_index == session.stream) {
            avcodec_send_packet(session.decoder, session.packet);
        }
        av_packet_unref(session.packet);
        while (avcodec_receive_frame(session.decoder, session.frame) == 0) {
            const AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
            if (!session.resampler &&
                (swr_alloc_set_opts2(&session.resampler, &stereo, AV_SAMPLE_FMT_S16, kRate,
                    &session.frame->ch_layout, static_cast<AVSampleFormat>(session.frame->format),
                    session.frame->sample_rate, 0, nullptr) < 0 || swr_init(session.resampler) < 0))
                return {Command::Stop, "Could not resample this track."};
            const int capacity = av_rescale_rnd(swr_get_delay(session.resampler, session.frame->sample_rate) +
                session.frame->nb_samples, kRate, session.frame->sample_rate, AV_ROUND_UP) + 32;
            if (capacity > 0 && capacity < kRate * 3) {
                std::vector<uint8_t> samples(size_t(capacity) * 4);
                uint8_t *output = samples.data();
                const int produced = swr_convert(session.resampler, &output, capacity,
                    const_cast<const uint8_t **>(session.frame->extended_data), session.frame->nb_samples);
                if (produced > 0) {
                    SDL_QueueAudio(session.audio, samples.data(), Uint32(produced * 4));
                    session.queued_frames += unsigned(produced);
                    meter(reinterpret_cast<const int16_t *>(samples.data()), size_t(produced), session.levels);
                }
            }
            av_frame_unref(session.frame);
        }
    }
    return {Command::Stop, {}};
}

} // namespace

std::string play_music(SDL_Renderer *renderer, SDL_Texture *texture, PadState &pad,
                       const std::string &address, const std::string &token,
                       const std::vector<Entry> &tracks, int first, bool update_available) {
    if (!renderer || !texture || first < 0 || first >= int(tracks.size())) return "Track unavailable.";
    avformat_network_init();
    av_log_set_level(AV_LOG_ERROR);
    for (int index = first; index >= 0 && index < int(tracks.size());) {
        const std::string url = music_playback_url(address, token, tracks[index].stream_url);
        if (url.empty()) return "This server music URL is unavailable.";
        auto [command, error] = play_one(renderer, texture, pad, url, tracks[index], index,
                                         int(tracks.size()), update_available);
        if (!error.empty()) return error;
        if (command == Command::Stop) return {};
        index += command == Command::Previous ? -1 : 1;
    }
    return {};
}

} // namespace tater
