#include "video_player.hpp"
#include "switch_ui_bridge.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace tater {
namespace {

constexpr int kWidth = 1280;
constexpr int kHeight = 720;
constexpr int kAudioRate = 48000;
constexpr Uint32 kMaxQueuedAudio = kAudioRate * 4 * 3 / 4;

void log_video(const char *stage, int error = 0) {
    FILE *file = std::fopen("sdmc:/switch/tater-tube-retro/video.log", "ab");
    if (!file) return;
    char detail[128]{};
    if (error < 0) av_strerror(error, detail, sizeof(detail));
    std::fprintf(file, "%s %d %s\n", stage, error, detail);
    std::fclose(file);
}

void loading(SDL_Renderer *renderer, const std::string &title) {
    SwitchUiScreen screen{};
    screen.heading = "Now Playing";
    screen.back = "Back";
    SwitchUiOverlay work{};
    work.kind = SWITCH_UI_OVERLAY_BUSY;
    work.title = title.c_str();
    work.detail = "Preparing video...";
    SDL_Texture *frame = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32,
                                            SDL_TEXTUREACCESS_STATIC, kWidth, kHeight);
    const void *pixels = switch_ui_render(&screen, &work);
    if (frame && pixels && SDL_UpdateTexture(frame, nullptr, pixels, kWidth * 4) == 0) {
        SDL_RenderClear(renderer);
        SDL_RenderCopy(renderer, frame, nullptr, nullptr);
    }
    SDL_RenderPresent(renderer);
    if (frame) SDL_DestroyTexture(frame);
}

AVPixelFormat pick_hardware_format(AVCodecContext *, const AVPixelFormat *formats) {
    for (const AVPixelFormat *format = formats; *format != AV_PIX_FMT_NONE; ++format)
        if (*format == AV_PIX_FMT_NVTEGRA) return *format;
    return formats[0];
}

struct Session {
    AVFormatContext *format = nullptr;
    AVCodecContext *video = nullptr;
    AVCodecContext *audio = nullptr;
    AVBufferRef *hardware = nullptr;
    AVPacket *packet = nullptr;
    AVFrame *frame = nullptr;
    AVFrame *transfer = nullptr;
    AVFrame *yuv = nullptr;
    SwsContext *scaler = nullptr;
    SwrContext *resampler = nullptr;
    SDL_Texture *texture = nullptr;
    SDL_Texture *overlay = nullptr;
    SDL_AudioDeviceID device = 0;
    int video_stream = -1;
    int audio_stream = -1;
    int width = 0;
    int height = 0;
    int64_t first_pts = AV_NOPTS_VALUE;
    double audio_end_seconds = 0;
    bool audio_clock_valid = false;
    uint32_t clock_start = 0;
    uint32_t pause_started = 0;
    uint32_t overlay_until = 0;
    double position = 0;
    bool paused = false;
    bool overlay_ready = false;
    bool overlay_paused = false;

    ~Session() {
        if (device) { SDL_ClearQueuedAudio(device); SDL_CloseAudioDevice(device); }
        if (texture) SDL_DestroyTexture(texture);
        if (overlay) SDL_DestroyTexture(overlay);
        sws_freeContext(scaler);
        swr_free(&resampler);
        av_frame_free(&yuv);
        av_frame_free(&transfer);
        av_frame_free(&frame);
        av_packet_free(&packet);
        avcodec_free_context(&audio);
        avcodec_free_context(&video);
        av_buffer_unref(&hardware);
        avformat_close_input(&format);
    }
};

int open_decoder(Session &session, int stream_index, bool video) {
    AVStream *stream = session.format->streams[stream_index];
    const AVCodec *decoder = avcodec_find_decoder(stream->codecpar->codec_id);
    if (!decoder) return AVERROR_DECODER_NOT_FOUND;
    AVCodecContext *context = avcodec_alloc_context3(decoder);
    if (!context) return AVERROR(ENOMEM);
    int error = avcodec_parameters_to_context(context, stream->codecpar);
    if (error >= 0 && video) {
        // The Switch's NVDEC path is preferred, with FFmpeg's software path
        // available if the homebrew environment cannot open the service.
        if (av_hwdevice_ctx_create(&session.hardware, AV_HWDEVICE_TYPE_NVTEGRA,
                                   nullptr, nullptr, 0) >= 0) {
            context->hw_device_ctx = av_buffer_ref(session.hardware);
            context->get_format = pick_hardware_format;
            log_video("nvtegra available");
        } else log_video("nvtegra unavailable");
    }
    if (error >= 0) error = avcodec_open2(context, decoder, nullptr);
    if (error < 0) { avcodec_free_context(&context); return error; }
    if (video) session.video = context;
    else session.audio = context;
    return 0;
}

bool prepare_video(Session &session, SDL_Renderer *renderer, int width, int height) {
    if (width <= 0 || height <= 0 || width > 4096 || height > 2160) return false;
    if (session.width == width && session.height == height && session.texture) return true;
    if (session.texture) SDL_DestroyTexture(session.texture);
    av_frame_free(&session.yuv);
    session.texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_IYUV,
                                        SDL_TEXTUREACCESS_STREAMING, width, height);
    session.yuv = av_frame_alloc();
    if (!session.texture || !session.yuv) return false;
    session.yuv->format = AV_PIX_FMT_YUV420P;
    session.yuv->width = width;
    session.yuv->height = height;
    if (av_frame_get_buffer(session.yuv, 32) < 0) return false;
    session.width = width;
    session.height = height;
    return true;
}

void draw_frame(Session &session, SDL_Renderer *renderer, const std::string &title, bool live) {
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    const float ratio = std::min(float(kWidth) / session.width, float(kHeight) / session.height);
    const int width = std::max(1, int(session.width * ratio));
    const int height = std::max(1, int(session.height * ratio));
    SDL_Rect destination{(kWidth - width) / 2, (kHeight - height) / 2, width, height};
    SDL_RenderCopy(renderer, session.texture, nullptr, &destination);
    if (session.paused || SDL_GetTicks() < session.overlay_until) {
        if (!session.overlay) {
            session.overlay = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32,
                SDL_TEXTUREACCESS_STATIC, kWidth, kHeight);
            if (session.overlay) SDL_SetTextureBlendMode(session.overlay, SDL_BLENDMODE_BLEND);
        }
        if (session.overlay && (!session.overlay_ready || session.overlay_paused != session.paused)) {
            const void *pixels = switch_ui_video_overlay(title.c_str(), session.paused, live);
            session.overlay_ready = pixels && SDL_UpdateTexture(session.overlay, nullptr,
                pixels, kWidth * 4) == 0;
            session.overlay_paused = session.paused;
        }
        if (session.overlay_ready) SDL_RenderCopy(renderer, session.overlay, nullptr, nullptr);
    }
    SDL_RenderPresent(renderer);
}

enum class Control { None, Exit, Seek, Channel };

Control controls(Session &session, PadState &pad, bool seekable, bool browse_channels,
                 int &seek_by, int &channel_step) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) if (event.type == SDL_QUIT) return Control::Exit;
    padUpdate(&pad);
    const u64 pressed = padGetButtonsDown(&pad);
    if (pressed & (HidNpadButton_B | HidNpadButton_Plus)) return Control::Exit;
    if (pressed & HidNpadButton_A) {
        session.paused = !session.paused;
        if (session.device) SDL_PauseAudioDevice(session.device, session.paused ? 1 : 0);
        if (session.paused) session.pause_started = SDL_GetTicks();
        else if (session.clock_start) session.clock_start += SDL_GetTicks() - session.pause_started;
        session.overlay_until = SDL_GetTicks() + 5000;
    }
    if (seekable && (pressed & (HidNpadButton_AnyLeft | HidNpadButton_AnyRight))) {
        seek_by = (pressed & HidNpadButton_AnyRight) ? 15 : -15;
        return Control::Seek;
    }
    if (browse_channels && (pressed & (HidNpadButton_AnyUp | HidNpadButton_AnyDown))) {
        channel_step = (pressed & HidNpadButton_AnyDown) ? 1 : -1;
        return Control::Channel;
    }
    return Control::None;
}

std::string playback_once(SDL_Renderer *renderer, PadState &pad, const std::string &url,
                          const std::string &title, bool live, bool seekable, unsigned start_seconds,
                          bool browse_channels, int &seek_by, int &channel_step,
                          double &last_position, const std::string &bearer_token) {
    Session session;
    session.position = start_seconds;
    loading(renderer, title);
    session.format = avformat_alloc_context();
    if (!session.format) return "Could not allocate the video stream.";
    AVDictionary *options = nullptr;
    // Tube TV waits for its first live segment window before sending a
    // playlist (up to 30 seconds on a cold channel). Give that startup time
    // without timing out FFmpeg's HTTP read after five seconds.
    av_dict_set(&options, "rw_timeout", "40000000", 0);
    av_dict_set(&options, "user_agent", "Tater-Tube-Retro-Switch/0.1", 0);
    // Public Access is a live transcode; its endpoint rejects byte ranges.
    // FFmpeg otherwise sends Range: bytes=0- even for the first request.
    if (url.find("retro_output=switch-mpegts-v1") != std::string::npos)
        av_dict_set(&options, "seekable", "0", 0);
    if (!bearer_token.empty()) {
        const std::string header = "Authorization: Bearer " + bearer_token + "\r\n";
        av_dict_set(&options, "headers", header.c_str(), 0);
    }
    int error = avformat_open_input(&session.format, url.c_str(), nullptr, &options);
    av_dict_free(&options);
    if (error < 0) { log_video("open stream", error); return "Could not open this video stream."; }
    error = avformat_find_stream_info(session.format, nullptr);
    if (error < 0) { log_video("inspect stream", error); return "Could not read the video format."; }
    session.video_stream = av_find_best_stream(session.format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (session.video_stream < 0) return "The stream has no supported video.";
    session.audio_stream = av_find_best_stream(session.format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    error = open_decoder(session, session.video_stream, true);
    if (error < 0) { log_video("open video decoder", error); return "Could not decode this video."; }
    if (session.audio_stream >= 0) {
        error = open_decoder(session, session.audio_stream, false);
        if (error < 0) { log_video("open audio decoder", error); session.audio_stream = -1; }
    }
    if (session.audio) {
        SDL_AudioSpec want{}, have{};
        want.freq = kAudioRate;
        want.format = AUDIO_S16SYS;
        want.channels = 2;
        want.samples = 1024;
        session.device = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
        if (!session.device) {
            log_video("open SDL audio");
            FILE *file = std::fopen("sdmc:/switch/tater-tube-retro/video.log", "ab");
            if (file) {
                std::fprintf(file, "SDL audio error: %s\n", SDL_GetError());
                std::fclose(file);
            }
        }
        else SDL_PauseAudioDevice(session.device, 0);
    }
    session.packet = av_packet_alloc();
    session.frame = av_frame_alloc();
    session.transfer = av_frame_alloc();
    if (!session.packet || !session.frame || !session.transfer) return "Could not allocate playback buffers.";
    session.overlay_until = SDL_GetTicks() + 5000;
    log_video("playing");
    bool finished = false;
    while (!finished) {
        const Control control = controls(session, pad, seekable, browse_channels, seek_by, channel_step);
        if (control == Control::Exit) { last_position = session.position; return {}; }
        if (control == Control::Seek || control == Control::Channel) {
            last_position = session.position;
            return {};
        }
        if (session.paused || (session.device && SDL_GetQueuedAudioSize(session.device) > kMaxQueuedAudio)) {
            SDL_Delay(10);
            continue;
        }
        error = av_read_frame(session.format, session.packet);
        if (error < 0) {
            if (error != AVERROR_EOF) log_video("read stream", error);
            finished = true;
            break;
        }
        AVCodecContext *decoder = session.packet->stream_index == session.video_stream ? session.video :
                                  session.packet->stream_index == session.audio_stream ? session.audio : nullptr;
        if (!decoder || avcodec_send_packet(decoder, session.packet) < 0) {
            av_packet_unref(session.packet);
            continue;
        }
        av_packet_unref(session.packet);
        while (avcodec_receive_frame(decoder, session.frame) == 0) {
            if (decoder == session.audio && session.device) {
                const AVChannelLayout output_layout = AV_CHANNEL_LAYOUT_STEREO;
                if (!session.resampler) {
                    if (swr_alloc_set_opts2(&session.resampler, &output_layout, AV_SAMPLE_FMT_S16,
                        kAudioRate, &session.frame->ch_layout,
                        static_cast<AVSampleFormat>(session.frame->format), session.frame->sample_rate,
                        0, nullptr) < 0 || swr_init(session.resampler) < 0) {
                        log_video("audio resample");
                        swr_free(&session.resampler);
                    }
                }
                if (session.resampler) {
                    const int capacity = av_rescale_rnd(swr_get_delay(session.resampler, session.frame->sample_rate) +
                        session.frame->nb_samples, kAudioRate, session.frame->sample_rate, AV_ROUND_UP) + 32;
                    if (capacity > 0 && capacity < kAudioRate * 3) {
                        std::vector<uint8_t> samples(size_t(capacity) * 4);
                        uint8_t *destination = samples.data();
                        const int produced = swr_convert(session.resampler, &destination, capacity,
                            const_cast<const uint8_t **>(session.frame->extended_data), session.frame->nb_samples);
                        if (produced > 0) {
                            const int64_t audio_pts = session.frame->best_effort_timestamp != AV_NOPTS_VALUE ?
                                session.frame->best_effort_timestamp : session.frame->pts;
                            if (audio_pts != AV_NOPTS_VALUE) {
                                session.audio_end_seconds = audio_pts *
                                    av_q2d(session.format->streams[session.audio_stream]->time_base) +
                                    double(produced) / kAudioRate;
                                session.audio_clock_valid = true;
                            } else if (session.audio_clock_valid) {
                                session.audio_end_seconds += double(produced) / kAudioRate;
                            }
                            SDL_QueueAudio(session.device, samples.data(), Uint32(produced * 4));
                        }
                    }
                }
            } else if (decoder == session.video) {
                AVFrame *source = session.frame;
                if (source->format == AV_PIX_FMT_NVTEGRA) {
                    av_frame_unref(session.transfer);
                    if (av_hwframe_transfer_data(session.transfer, source, 0) < 0) {
                        log_video("transfer video frame");
                        av_frame_unref(session.frame);
                        continue;
                    }
                    source = session.transfer;
                }
                if (!prepare_video(session, renderer, source->width, source->height)) {
                    log_video("create video texture");
                    return "Could not draw this video on Switch.";
                }
                session.scaler = sws_getCachedContext(session.scaler, source->width, source->height,
                    static_cast<AVPixelFormat>(source->format), source->width, source->height,
                    AV_PIX_FMT_YUV420P, SWS_BILINEAR, nullptr, nullptr, nullptr);
                if (!session.scaler || av_frame_make_writable(session.yuv) < 0) {
                    log_video("convert video frame");
                    return "Could not convert this video frame.";
                }
                sws_scale(session.scaler, source->data, source->linesize, 0, source->height,
                          session.yuv->data, session.yuv->linesize);
                const int64_t pts = session.frame->best_effort_timestamp;
                if (session.first_pts == AV_NOPTS_VALUE) {
                    session.first_pts = pts;
                    session.clock_start = SDL_GetTicks();
                }
                if (pts != AV_NOPTS_VALUE && session.first_pts != AV_NOPTS_VALUE) {
                    const double elapsed = (pts - session.first_pts) *
                        av_q2d(session.format->streams[session.video_stream]->time_base);
                    session.position = start_seconds + std::max(0.0, elapsed);
                    uint32_t target = session.clock_start + uint32_t(std::max(0.0, elapsed) * 1000);
                    if (live && session.device && session.audio_clock_valid) {
                        const double video_seconds = pts *
                            av_q2d(session.format->streams[session.video_stream]->time_base);
                        // SDL's queued bytes are audio that has not reached the
                        // speakers. Pace live pictures against that playhead,
                        // including the broadcast's audio/video PTS offset.
                        if (video_seconds <= session.audio_end_seconds + 0.05) {
                            const double queued = double(SDL_GetQueuedAudioSize(session.device)) /
                                (kAudioRate * 4);
                            const double delay = video_seconds - (session.audio_end_seconds - queued);
                            if (std::isfinite(delay) && delay < 2.0)
                                target = SDL_GetTicks() + uint32_t(std::max(0.0, delay) * 1000);
                        }
                    }
                    while (SDL_GetTicks() + 2 < target) {
                        const Control waiting = controls(session, pad, seekable, browse_channels,
                                                         seek_by, channel_step);
                        if (waiting == Control::Exit) { last_position = session.position; return {}; }
                        if (waiting == Control::Seek || waiting == Control::Channel) {
                            last_position = session.position;
                            return {};
                        }
                        if (session.paused) {
                            SDL_Delay(10);
                            continue;
                        }
                        SDL_Delay(std::min<uint32_t>(10, target - SDL_GetTicks()));
                    }
                }
                SDL_UpdateYUVTexture(session.texture, nullptr,
                    session.yuv->data[0], session.yuv->linesize[0],
                    session.yuv->data[1], session.yuv->linesize[1],
                    session.yuv->data[2], session.yuv->linesize[2]);
                draw_frame(session, renderer, title, live);
            }
            av_frame_unref(session.frame);
        }
    }
    last_position = session.position;
    return live ? "Channel stream ended. Select it to reconnect." : "Playback finished.";
}

} // namespace

std::string play_video(SDL_Renderer *renderer, PadState &pad,
                       const std::string &url, const std::string &title, bool live,
                       const std::string &bearer_token,
                       const std::vector<VideoChannel> &channels, int *selected_channel,
                       VideoPlaybackResult *result) {
    if (!renderer || url.empty()) return "Video URL is unavailable.";
    avformat_network_init();
    av_log_set_level(AV_LOG_ERROR);
    unsigned start_seconds = 0;
    const bool seekable = !live && url.find("retro_output=switch-mpegts-v1") == std::string::npos;
    const bool browse_channels = live && selected_channel && *selected_channel >= 0 && channels.size() > 1;
    std::string current_url = url;
    std::string current_title = title;
    unsigned watched_seconds = 0;
    for (;;) {
        int seek_by = 0;
        int channel_step = 0;
        double position = start_seconds;
        // FFmpeg parses `sdmc:` as a protocol name unless the local file is
        // explicitly routed through its file protocol. Newlib still receives
        // the original sdmc:/ path after FFmpeg removes the file: prefix.
        std::string playback_url = current_url.rfind("sdmc:/", 0) == 0 ?
            "file:" + current_url : current_url;
        if (start_seconds && !live && current_url.find("/api/tater/local/stream?") != std::string::npos)
            playback_url += "&start=" + std::to_string(start_seconds);
        const std::string message = playback_once(renderer, pad, playback_url,
            current_title, live, seekable, start_seconds, browse_channels,
            seek_by, channel_step, position, bearer_token);
        if (!live && position > start_seconds)
            watched_seconds += unsigned(std::min(position - start_seconds, 86400.0));
        if (channel_step && browse_channels) {
            const int count = static_cast<int>(channels.size());
            *selected_channel = (*selected_channel + channel_step + count) % count;
            current_url = channels[*selected_channel].url;
            current_title = channels[*selected_channel].title;
            start_seconds = 0;
            continue;
        }
        if (!seek_by) {
            if (result && !live) {
                result->position_seconds = unsigned(std::clamp(position, 0.0, 86400.0));
                result->watched_seconds = watched_seconds;
                result->completed = message == "Playback finished.";
            }
            return message;
        }
        start_seconds = unsigned(std::clamp(position + seek_by, 0.0, 86400.0));
    }
}

} // namespace tater
