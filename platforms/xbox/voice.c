#include "voice.h"
#include "catalog.h"
#include "platform_libc.h"

#include <stdio.h>
#include <string.h>
#include <time.h>
#if !defined(HOST) && !defined(__XSDK__)
#include <windows.h>
#endif

static uint16_t le16(const unsigned char *p)
{
    return (uint16_t)p[0] | (uint16_t)p[1] << 8;
}

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static bool safe_id(const char *id)
{
    if (!id || strlen(id) > 64)
        return false;
    for (const char *p = id; *p; ++p)
        if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || *p == '-'))
            return false;
    return true;
}

static void pause_poll(void)
{
#if defined(TATER_MEDIA_ONLY) && !defined(HOST)
    const struct timespec delay = {.tv_sec = 0, .tv_nsec = 250000000};
    nanosleep(&delay, NULL);
#else
    SDL_Delay(250);
#endif
}

bool voice_prepare(const char *address, const char *token, const char *batch_id,
                   const char *watch_id, const char *game_id, Response *audio, Progress progress)
{
    if (!*token || (!*watch_id && !*game_id) || !safe_id(batch_id) ||
        !safe_id(watch_id) || !safe_id(game_id))
        return false;
#if defined(HOST) || defined(__XSDK__)
    time_t now = time(NULL);
    struct tm *local = localtime(&now);
    int hour = local ? local->tm_hour : 12;
#else
    SYSTEMTIME local;
    GetLocalTime(&local);
    int hour = local.wHour < 24 ? local.wHour : 12;
#endif
    char body[360];
    snprintf(body, sizeof(body),
             "{\"profile_id\":\"household\",\"briefing_kind\":\"watch_play\","
             "\"batch_id\":\"%s\",\"recommendation_id\":\"%s\","
             "\"game_id\":\"%s\",\"local_hour\":%d}",
             *watch_id ? batch_id : "", watch_id, game_id, hour);
    // A Response contains a 32 KiB receive buffer. Keep it off the Xbox's
    // 64 KiB main-thread stack; the caller also holds the audio response.
    static Response response;
    char id[65] = {0};
    bool ok = request(&response, address, token, "/api/tater/tts/requests", body, progress) &&
              read_data_field(&response, "id", id, sizeof(id)) && safe_id(id);
    disconnect(&response);
    if (!ok || !*id)
        return false;
    uint32_t started = SDL_GetTicks();
    char path[160];
    snprintf(path, sizeof(path), "/api/tater/tts/requests/%s", id);
    while (SDL_GetTicks() - started < 90000 && (!progress || progress(0, 0))) {
        char status[24] = {0};
        ok = request_wait(&response, address, token, path, 4000, progress) &&
             read_data_field(&response, "status", status, sizeof(status));
        disconnect(&response);
        if (ok && !strcmp(status, "ready")) {
            snprintf(path, sizeof(path), "/api/tater/tts/requests/%s/audio", id);
            return stream_request(audio, address, token, path, progress) && !audio->html;
        }
        if (ok && (strcmp(status, "pending") && strcmp(status, "processing")))
            break;
        pause_poll();
    }
    return false;
}

static bool skip(Response *audio, uint32_t bytes)
{
    unsigned char discard[1024];
    while (bytes) {
        size_t take = bytes < sizeof(discard) ? bytes : sizeof(discard);
        if (!exact(audio, discard, take))
            return false;
        bytes -= (uint32_t)take;
    }
    return true;
}

bool voice_wav(Response *audio, VoicePcm output, void *context, Progress progress)
{
    unsigned char header[12];
    if (!exact(audio, header, sizeof(header)) || memcmp(header, "RIFF", 4) ||
        memcmp(header + 8, "WAVE", 4))
        return false;
    uint32_t rate = 0;
    unsigned channels = 0;
    for (;;) {
        unsigned char chunk[8];
        if (!exact(audio, chunk, sizeof(chunk)))
            return false;
        uint32_t length = le32(chunk + 4);
        if (!memcmp(chunk, "fmt ", 4)) {
            unsigned char format[16];
            if (length < sizeof(format) || length > 65536 || !exact(audio, format, sizeof(format)))
                return false;
            channels = le16(format + 2);
            rate = le32(format + 4);
            if (le16(format) != 1 || (channels != 1 && channels != 2) ||
                rate < 8000 || rate > 96000 || le16(format + 14) != 16 ||
                le16(format + 12) != channels * 2)
                return false;
            if (!skip(audio, length - sizeof(format) + (length & 1u)))
                return false;
        } else if (!memcmp(chunk, "data", 4)) {
            if (!rate || !length || length > 8u * 1024u * 1024u || length % (channels * 2))
                return false;
            const unsigned frame_bytes = channels * 2;
            unsigned char input[4096];
            int16_t converted[1024][2];
            unsigned buffered = 0;
            uint32_t phase = 0;
            while (length) {
                size_t take = length < sizeof(input) ? length : sizeof(input);
                take -= take % frame_bytes;
                if (!take || (progress && !progress(0, 0)) || !exact(audio, input, take))
                    return false;
                length -= (uint32_t)take;
                for (size_t i = 0; i < take; i += frame_bytes) {
                    int16_t left = (int16_t)le16(input + i);
                    int16_t right = channels == 2 ? (int16_t)le16(input + i + 2) : left;
                    phase += 48000;
                    while (phase >= rate) {
                        phase -= rate;
                        converted[buffered][0] = left;
                        converted[buffered++][1] = right;
                        if (buffered == 1024) {
                            if (!output(&converted[0][0], buffered, context))
                                return false;
                            buffered = 0;
                        }
                    }
                }
            }
            return !buffered || output(&converted[0][0], buffered, context);
        } else if (length > 65536 || !skip(audio, length + (length & 1u))) {
            return false;
        }
    }
}
