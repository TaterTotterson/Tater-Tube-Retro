#include "ui.h"
#include "video_playback.h"
#include "offline.h"
#include <SDL_image.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static Response stream;
static bool paused, playing, music, back_requested, playback_audio, decode_failed, playback_stopped;
static int skip, seek, previous_public_channel;
static Uint32 start, frame, paused_at, playback_input_since;
static const char *title;

static struct {
    TapeDeckView view;
    int *order, next, wind;
    unsigned start_seconds, wind_ms;
    uint64_t submitted;
    unsigned underruns;
    unsigned worst_draw_ms, worst_read_ms;
    Uint32 wind_at, last_draw, last_meter;
    bool seek_pending, resume_paused, audio_primed;
    const char *cover_path;
    SDL_Texture *cover;
} deck;

static bool tape_button(const SDL_ControllerButtonEvent *button);
static void refresh_tape(bool force);

static bool control(size_t received, size_t total)
{
    (void)received;
    (void)total;
    SDL_Event event;
    do {
        if (dashboard_reset_requested())
            return false;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_CONTROLLERDEVICEREMOVED) {
                strcpy(message, "Playback stopped after the controller disconnected.");
                playback_stopped = true;
                return false;
            }
            if (event.type == SDL_QUIT) {
                playback_stopped = true;
                return false;
            }
            if (event.type != SDL_CONTROLLERBUTTONDOWN && !(music && event.type == SDL_CONTROLLERBUTTONUP))
                continue;
            if (event.cbutton.timestamp && !SDL_TICKS_PASSED(event.cbutton.timestamp, playback_input_since))
                continue;
            if (music) {
                if (!tape_button(&event.cbutton))
                    return false;
                continue;
            }
            switch (event.cbutton.button) {
            case SDL_CONTROLLER_BUTTON_BACK:
            case SDL_CONTROLLER_BUTTON_B:
                back_requested = true;
                return false;
            case SDL_CONTROLLER_BUTTON_X:
            case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
            case SDL_CONTROLLER_BUTTON_DPAD_UP:
                if (rows[page->selected].action != MOVIE && (page->action != PUBLIC_TV || count > 1)) {
                    skip = event.cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_UP ? -1 : 1;
                    return false;
                }
                break;
            case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
            case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
                if (page->action == PUBLIC_TV && event.cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_LEFT &&
                    previous_public_channel >= 0 && previous_public_channel != page->selected) {
                    skip = previous_public_channel - page->selected;
                    return false;
                }
                if (rows[page->selected].action == MOVIE &&
                    strncmp(rows[page->selected].link, APP_FILE("offline"),
                            strlen(APP_FILE("offline")))) {
                    seek = event.cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_RIGHT ? 30 : -30;
                    return false;
                }
                break;
            case SDL_CONTROLLER_BUTTON_A:
            case SDL_CONTROLLER_BUTTON_START:
                if (!playing)
                    break;
                paused = !paused;
                if (playback_audio)
                    SDL_PauseAudioDevice(audio, paused);
                if (paused)
                    paused_at = SDL_GetTicks();
                else
                    start += SDL_GetTicks() - paused_at;
                break;
            }
        }
        if (music)
            refresh_tape(false);
        if (paused)
            SDL_Delay(15);
    } while (paused);
    return true;
}

static Uint32 playback_art_deadline;
enum { PLAYBACK_ART_LIMIT = 1024 * 1024, PLAYBACK_ART_TIMEOUT = 1500 };

static bool playback_art_progress(size_t received, size_t total)
{
    return !SDL_TICKS_PASSED(SDL_GetTicks(), playback_art_deadline) && received <= PLAYBACK_ART_LIMIT &&
           total <= PLAYBACK_ART_LIMIT && control(0, 0);
}

static SDL_Surface *load_playback_art(const char *path)
{
    if (!*path)
        return NULL;
    unsigned char *image = malloc(PLAYBACK_ART_LIMIT + 1);
    if (!image)
        return NULL;
    size_t used = 0;
    SDL_Surface *logo = NULL;
    playback_art_deadline = SDL_GetTicks() + PLAYBACK_ART_TIMEOUT;
    if (request_wait(&stream, prefs.address, prefs.token, path, PLAYBACK_ART_TIMEOUT, playback_art_progress)) {
        while (used <= PLAYBACK_ART_LIMIT && playback_art_progress(used, stream.total)) {
            int n = receive(&stream, image + used, PLAYBACK_ART_LIMIT + 1 - used);
            if (n <= 0) {
                if (n == 0 && used) {
                    SDL_RWops *input = SDL_RWFromConstMem(image, (int)used);
                    if (input)
                        logo = IMG_Load_RW(input, 1);
                }
                break;
            }
            used += (size_t)n;
        }
    }
    disconnect(&stream);
    free(image);
    return logo;
}

static bool disable_stalled_audio(void)
{
    playback_audio = false;
    mark_audio_stalled();
    SDL_ClearQueuedAudio(audio);
    write_app_checkpoint("playback.log", music ? "Xbox audio stalled during music"
                                              : "Xbox audio stalled; video continued muted");
    if (music)
        strcpy(message, "Xbox audio stopped. Try playing the track again.");
    return !music;
}

static bool wait_audio_queue(Uint32 limit)
{
    if (!playback_audio)
        return true;
    Uint32 previous = SDL_GetQueuedAudioSize(audio);
    Uint32 last_progress = SDL_GetTicks();
    while (previous > limit) {
        Uint32 before_control = SDL_GetTicks();
        if (!control(0, 0))
            return false;
        SDL_Delay(5);
        Uint32 now = SDL_GetTicks();
        Uint32 pending = SDL_GetQueuedAudioSize(audio);
        if (pending < previous || now - before_control > 150)
            last_progress = now;
        else if (now - last_progress >= 350)
            return disable_stalled_audio();
        previous = pending;
    }
    return true;
}

static bool queue(const void *data, size_t n)
{
    // The Tape Deck draws its meter on the same thread that receives PCM.
    // Keep enough audio ahead to cover a slow network read or render frame.
    if (!wait_audio_queue(music ? 576000 : 24000))
        return false;
    if (!playback_audio)
        return true;
    if (SDL_QueueAudio(audio, data, (Uint32)n))
        return disable_stalled_audio();
    if (!playing) {
        start = SDL_GetTicks();
        playing = true;
    }
    return true;
}

enum { TAPE_BYTES_PER_MS = 192, TAPE_METER_INTERVAL = 120,
       TAPE_START_BUFFER = 288000, TAPE_DRAW_RESERVE = 192000 };

static unsigned tape_position(void)
{
    Uint32 queued = playback_audio && audio ? SDL_GetQueuedAudioSize(audio) : 0;
    uint64_t heard = deck.submitted > queued ? deck.submitted - queued : 0;
    return deck.start_seconds * 1000u + (unsigned)(heard / TAPE_BYTES_PER_MS);
}

static void tape_order(bool shuffle)
{
    deck.view.count = 0;
    deck.view.current = 0;
    if (shuffle)
        deck.order[deck.view.count++] = page->selected;
    for (int i = 0; i < count; ++i) {
        if (rows[i].action != SONG || (shuffle && i == page->selected))
            continue;
        if (i == page->selected)
            deck.view.current = deck.view.count;
        deck.order[deck.view.count++] = i;
    }
    if (shuffle) {
        for (int i = deck.view.count - 1; i > 1; --i) {
            int j = 1 + rand() % i;
            int row = deck.order[i];
            deck.order[i] = deck.order[j];
            deck.order[j] = row;
        }
    }
    deck.view.shuffled = shuffle;
    deck.view.cursor = deck.view.current;
}

static bool step_tape(int direction, bool natural)
{
    int next = deck.view.current + direction;
    if (natural && deck.view.repeat == TAPE_REPEAT_ONE)
        next = deck.view.current;
    if (natural && next >= deck.view.count && deck.view.repeat == TAPE_REPEAT_OFF)
        return false;
    deck.next = (next + deck.view.count) % deck.view.count;
    return true;
}

static void tape_wind(Uint32 now)
{
    unsigned duration = rows[page->selected].duration_seconds * 1000u;
    if (!deck.wind || deck.view.loading || duration <= 1000 || !SDL_TICKS_PASSED(now, deck.wind_at))
        return;
    if (!deck.view.winding)
        deck.wind_ms = tape_position();
    int64_t position = (int64_t)deck.wind_ms + deck.wind * 2000;
    deck.wind_ms = (unsigned)SDL_min(SDL_max(position, 0), duration - 1000u);
    deck.view.winding = true;
    deck.wind_at = now + 100;
}

static void refresh_tape(bool force)
{
    if (!deck.order)
        return;
    Uint32 now = SDL_GetTicks();
    tape_wind(now);
    if (!force && now - deck.last_draw < TAPE_METER_INTERVAL)
        return;
    // Receiving PCM and drawing share a thread. Let the stream refill before
    // spending another frame on the visualizer when audio is running low.
    if (!force && deck.audio_primed && !paused && playback_audio &&
        SDL_GetQueuedAudioSize(audio) < TAPE_DRAW_RESERVE)
        return;
    deck.last_draw = now;
    deck.view.position_ms = deck.view.winding ? deck.wind_ms : tape_position();
    deck.view.paused = paused;
    Uint32 draw_started = SDL_GetTicks();
    mixtape(&deck.view);
    deck.worst_draw_ms = SDL_max(deck.worst_draw_ms, SDL_GetTicks() - draw_started);
}

static bool tape_button(const SDL_ControllerButtonEvent *event)
{
    int direction = event->button == SDL_CONTROLLER_BUTTON_DPAD_LEFT ? -1 :
                    event->button == SDL_CONTROLLER_BUTTON_DPAD_RIGHT ? 1 : 0;
    if (event->type == SDL_CONTROLLERBUTTONUP) {
        if (!direction || direction != deck.wind)
            return true;
        tape_wind(SDL_GetTicks());
        deck.wind = 0;
        if (deck.view.winding) {
            deck.view.winding = false;
            deck.seek_pending = true;
            return false;
        }
        return !step_tape(direction, false);
    }
    if (direction && !deck.view.queue_open) {
        if (!deck.wind) {
            deck.wind = direction;
            deck.wind_at = SDL_GetTicks() + 330;
        }
        return true;
    }
    if (deck.wind) {
        deck.wind = 0;
        deck.view.winding = false;
    }
    switch (event->button) {
    case SDL_CONTROLLER_BUTTON_BACK:
        back_requested = true;
        return false;
    case SDL_CONTROLLER_BUTTON_B:
        if (!deck.view.queue_open) {
            back_requested = true;
            return false;
        }
        deck.view.queue_open = false;
        break;
    case SDL_CONTROLLER_BUTTON_X:
        deck.view.queue_open = !deck.view.queue_open;
        deck.view.cursor = deck.view.current;
        break;
    case SDL_CONTROLLER_BUTTON_DPAD_UP:
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
        if (!deck.view.queue_open) {
            deck.view.queue_open = true;
            deck.view.cursor = deck.view.current;
        } else {
            int delta = event->button == SDL_CONTROLLER_BUTTON_DPAD_UP ? -1 : 1;
            deck.view.cursor = SDL_min(SDL_max(deck.view.cursor + delta, 0), deck.view.count - 1);
        }
        break;
    case SDL_CONTROLLER_BUTTON_Y:
        if (deck.view.queue_open)
            deck.view.repeat = (deck.view.repeat + 1) % 3;
        else
            tape_order(!deck.view.shuffled);
        break;
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:
        if (!deck.view.queue_open)
            return !step_tape(event->button == SDL_CONTROLLER_BUTTON_LEFTSHOULDER ? -1 : 1, false);
        deck.view.cursor = SDL_min(SDL_max(deck.view.cursor +
            (event->button == SDL_CONTROLLER_BUTTON_LEFTSHOULDER ? -7 : 7), 0), deck.view.count - 1);
        break;
    case SDL_CONTROLLER_BUTTON_A:
    case SDL_CONTROLLER_BUTTON_START:
        if (deck.view.queue_open && event->button == SDL_CONTROLLER_BUTTON_A) {
            deck.view.queue_open = false;
            if (deck.view.cursor != deck.view.current) {
                deck.next = deck.view.cursor;
                return false;
            }
        } else if (playing) {
            paused = !paused;
            SDL_PauseAudioDevice(audio, paused);
        }
        break;
    }
    refresh_tape(true);
    return true;
}

static void tape_spectrum(const int16_t *pcm, unsigned frames, unsigned levels[TAPE_BANDS])
{
    // Q14 Goertzel coefficients for 14 fixed bands from 47 Hz to 10.7 kHz.
    // Average pairs of stereo frames to run the meter at 24 kHz.
    static const int coefficient[TAPE_BANDS] = {
        32766, 32758, 32746, 32706, 32610, 32413, 31972,
        30986, 28899, 24279, 16151, 3212, -17190, -30853,
    };
    int samples[512] = {0};
    unsigned groups = SDL_min(frames / 2, SDL_arraysize(samples));
    for (unsigned i = 0; i < groups; ++i) {
        int sum = 0;
        for (int j = 0; j < 4; ++j)
            sum += pcm[i * 4 + j];
        int weight = SDL_min(i, 511 - i);
        samples[i] = sum * weight / 65536;
    }
    for (unsigned band = 0; band < TAPE_BANDS; ++band) {
        int32_t previous = 0, before = 0;
        for (unsigned i = 0; i < SDL_arraysize(samples); ++i) {
            int32_t next = samples[i] + ((int64_t)coefficient[band] * previous / 16384) - before;
            before = previous;
            previous = next;
        }
        int64_t power = (int64_t)previous * previous + (int64_t)before * before -
                        ((int64_t)coefficient[band] * previous / 16384) * before;
        unsigned level = 0;
        for (int64_t threshold = 2048; level < 12 && power > threshold; threshold *= 2)
            ++level;
        levels[band] = SDL_max(level, levels[band] > 0 ? levels[band] - 1 : 0);
    }
}

static bool tape(void)
{
    static int16_t pcm[2048];
    for (;;) {
        size_t got = 0;
        while (got < sizeof(pcm)) {
            Uint32 read_started = SDL_GetTicks();
            int n = receive(&stream, (unsigned char *)pcm + got, sizeof(pcm) - got);
            deck.worst_read_ms = SDL_max(deck.worst_read_ms, SDL_GetTicks() - read_started);
            if (n < 0)
                return false;
            if (!n)
                break;
            got += n;
        }
        if (!got) {
            if (deck.submitted && !deck.audio_primed) {
                deck.audio_primed = true;
                paused = deck.resume_paused;
                deck.resume_paused = false;
                SDL_PauseAudioDevice(audio, paused);
            }
            return deck.submitted > 0;
        }
        if (deck.audio_primed && !paused && !SDL_GetQueuedAudioSize(audio))
            ++deck.underruns;
        if ((got & 3) || !queue(pcm, got))
            return false;
        deck.submitted += got;
        deck.view.loading = false;
        if (!deck.audio_primed && deck.submitted >= TAPE_START_BUFFER) {
            deck.audio_primed = true;
            paused = deck.resume_paused;
            deck.resume_paused = false;
            SDL_PauseAudioDevice(audio, paused);
        }
        Uint32 now = SDL_GetTicks();
        if (now - deck.last_meter >= TAPE_METER_INTERVAL) {
            tape_spectrum(pcm, (unsigned)got / 4u, deck.view.levels);
            deck.last_meter = now;
        }
        if (!control(0, 0))
            return false;
    }
}

static void play_tape_deck(void)
{
    memset(&deck, 0, sizeof(deck));
    deck.order = malloc((size_t)count * sizeof(*deck.order));
    if (!deck.order) {
        strcpy(message, "Could not open the play queue.");
        return;
    }
    deck.view.order = deck.order;
    tape_fallback_art(&deck.view);
    deck.cover_path = "";
    srand((unsigned)time(NULL) ^ SDL_GetTicks());
    tape_order(false);
    frame = 0;
    back_requested = playback_stopped = false;
    for (;;) {
        page->selected = deck.order[deck.view.current];
        const Row *track = &rows[page->selected];
        deck.next = -1;
        deck.seek_pending = false;
        deck.submitted = 0;
        deck.underruns = 0;
        deck.worst_draw_ms = deck.worst_read_ms = 0;
        deck.audio_primed = false;
        deck.view.loading = true;
        deck.view.winding = false;
        deck.wind = 0;
        deck.last_meter = 0;
        memset(deck.view.levels, 0, sizeof(deck.view.levels));
        paused = playing = false;
        SDL_ClearQueuedAudio(audio);
        SDL_PauseAudioDevice(audio, 1);
        refresh_tape(true);

        if (strcmp(deck.cover_path, track->art)) {
            deck.view.artwork = NULL;
            SDL_DestroyTexture(deck.cover);
            deck.cover = NULL;
            deck.cover_path = "";
            SDL_Surface *art = load_playback_art(track->art);
            if (art)
                deck.cover = SDL_CreateTextureFromSurface(screen, art);
            SDL_FreeSurface(art);
            if (!back_requested && !playback_stopped && deck.next < 0)
                deck.cover_path = track->art;
        }
        deck.view.artwork = deck.cover;
        char path[URL_SIZE + 96];
        snprintf(path, sizeof(path), "%s%cretro_output=xbox-pcm-v1&retro_start=%u",
                 track->link, strchr(track->link, '?') ? '&' : '?', deck.start_seconds);
        bool ok = !back_requested && !playback_stopped && deck.next < 0 &&
                  stream_request(&stream, prefs.address, prefs.token, path, control);
        if (ok && strcmp(stream.output, "xbox-pcm-v1")) {
            strcpy(message, "Update Tater Tube Server for native Xbox audio.");
            ok = false;
        }
        if (ok)
            ok = tape() && wait_audio_queue(0);
        disconnect(&stream);
        char tape_note[128];
        snprintf(tape_note, sizeof(tape_note),
                 "buffer_empty=%u max_draw_ms=%u max_read_ms=%u submitted=%llu",
                 deck.underruns, deck.worst_draw_ms, deck.worst_read_ms,
                 (unsigned long long)deck.submitted);
        write_app_checkpoint("tape.log", tape_note);
        if (deck.underruns) {
            char note[96];
            snprintf(note, sizeof(note), "Tape Deck buffer emptied %u times", deck.underruns);
            write_app_checkpoint("playback.log", note);
        }
        if (dashboard_reset_requested() || back_requested || playback_stopped)
            break;
        if (deck.seek_pending) {
            deck.start_seconds = deck.wind_ms / 1000u;
            deck.resume_paused = paused;
            continue;
        }
        if (ok)
            step_tape(1, true);
        if (deck.next < 0) {
            if (!ok && !*message)
                SDL_strlcpy(message, *stream.error ? stream.error : "Could not play this song.", 240);
            break;
        }
        deck.view.current = deck.view.cursor = deck.next;
        deck.start_seconds = 0;
        deck.resume_paused = false;
    }
    SDL_DestroyTexture(deck.cover);
    SDL_DestroyTexture(deck.view.background);
    SDL_DestroyTexture(deck.view.sprite);
    free(deck.order);
    deck.order = NULL;
    SDL_ClearQueuedAudio(audio);
    SDL_PauseAudioDevice(audio, 0);
}

static uint32_t u32(const unsigned char *b)
{
    return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24;
}

static unsigned video_frame_rate(XboxVideoFormat format)
{
    (void)format;
    return 24u;
}

// The server sends video frames and stereo S16 samples in AVI chunks.
// Each Tube TV schedule segment starts a fresh RIFF header.
static bool avi(XboxVideoFormat format)
{
    enum { PACKET_LIMIT = 1024 * 1024 };
    static union {
        unsigned char packet[PACKET_LIMIT + XBOX_XVID_PADDING];
        uint16_t pixels[XBOX_VIDEO_WIDTH * XBOX_VIDEO_HEIGHT];
    } data;
    unsigned fps = video_frame_rate(format);
    unsigned char hdr[8];
    bool header = false;
    for (;;) {
        int n = receive(&stream, hdr, 8);
        if (!n)
            return frame > 0;
        if (n < 0 || !exact(&stream, hdr + n, 8 - n))
            return false;
        if (!memcmp(hdr, "RIFF", 4)) {
            unsigned matched = 0;
            for (size_t i = 0; i < 65536 && matched < 4; i++) {
                unsigned char c;
                if (!exact(&stream, &c, 1))
                    return false;
                matched = (c == "movi"[matched]) ? matched + 1 : (c == 'm');
            }
            if (matched != 4)
                return false;
            if (header && !xbox_video_reset()) {
                decode_failed = true;
                return false;
            }
            header = true;
            continue;
        }
        unsigned len = u32(hdr + 4);
        if (!header || len > PACKET_LIMIT - (len & 1) ||
            !exact(&stream, data.packet, len + (len & 1)))
            return false;
        if (!memcmp(hdr, "01wb", 4)) {
            if ((len & 3) || !queue(data.packet, len))
                return false;
        } else if (!memcmp(hdr, "00dc", 4) || !memcmp(hdr, "00db", 4)) {
            // A dropped-frame AVI chunk holds the previous picture. FFmpeg
            // emits these when it starts or converts a variable-rate source.
            if (!len) {
                if (frame)
                    ++frame;
                continue;
            }
            if (!xbox_video_is_xvid(format) && len != sizeof(data.pixels))
                return false;
            if (!playing) {
                start = SDL_GetTicks();
                playing = true;
            }
            Uint32 due = start + (Uint32)((uint64_t)frame * 1000 / fps);
            if ((Sint32)(SDL_GetTicks() - due) > 200) {
                start += SDL_GetTicks() - due;
                due = SDL_GetTicks();
            }
            while (!SDL_TICKS_PASSED(SDL_GetTicks(), due)) {
                if (!control(0, 0))
                    return false;
                SDL_Delay(2);
            }
            bool drawn;
            if (xbox_video_is_xvid(format)) {
                memset(data.packet + len, 0, XBOX_XVID_PADDING);
                XboxVideoFrame result = xbox_video_xvid(data.packet, len);
                if (result == XBOX_FRAME_BUFFERED)
                    continue;
                drawn = result == XBOX_FRAME_SHOWN;
            } else {
                drawn = xbox_video_frame(data.pixels);
            }
            if (!drawn) {
                decode_failed = true;
                strcpy(message, "Could not draw this Xbox video stream.");
                return false;
            }
            ++frame;
        }
    }
}

static bool report_progress(size_t n, size_t total)
{
    (void)n;
    (void)total;
    return !dashboard_reset_requested() && SDL_GetTicks() - start < 2500;
}

static bool send_offline_history(const char *body)
{
    if (!*prefs.token) return false;
    static Response reply;
    start = SDL_GetTicks() - 2000;
    const bool sent = post_wait(&reply, prefs.address, prefs.token,
                                "/api/tater/playstate", body, 500, report_progress);
    disconnect(&reply);
    return sent;
}

void xbox_sync_offline_history(void)
{
    char path[160];
    if (offline_event_path(APP_FILE("offline-events"), prefs.address, prefs.token,
                           path, sizeof(path)))
        (void)offline_event_flush(path, send_offline_history, 8);
}

static void report(Row *row, unsigned seconds, unsigned long long watched_ms, bool done)
{
    if (!row->playstate)
        return;
    static char body[2800];
    int size = snprintf(body, sizeof(body), "%s\"positionMs\":%u,\"completed\":%s,"
             "\"playbackActive\":false,\"watchedMs\":%llu,"
             "\"viewingEventId\":\"xbox-%lu-%u\"}",
             row->playstate, seconds * 1000u, done ? "true" : "false",
             watched_ms, (unsigned long)time(NULL), SDL_GetTicks());
    if (size <= 0 || (size_t)size >= sizeof(body)) return;
    row->number = done ? 0 : seconds;
    char path[160];
    if (!offline_event_path(APP_FILE("offline-events"), prefs.address, prefs.token,
                            path, sizeof(path)) || !offline_event_append(path, body)) {
        if (!*message) SDL_strlcpy(message, "Could not save playback history on this Xbox.", 240);
    } else {
        xbox_sync_offline_history();
    }
}

typedef struct {
    PublicTvVideo *videos;
    unsigned count, duration, current, offset;
    Uint32 started;
} PublicTvStation;

static bool load_public_station(PublicTvStation *station, const char *playlist, Uint32 started)
{
    char path[sizeof(PUBLIC_URL) + 140];
    snprintf(path, sizeof(path), PUBLIC_URL "/%.128s/items", playlist);
    PublicTvPlaylist list;
    bool ok = request(&stream, prefs.address, prefs.token, path, NULL, control) &&
              read_public_tv_playlist(&stream, &list);
    disconnect(&stream);
    if (!ok)
        return false;
    if (!list.count) {
        strcpy(message, "This channel has no playable videos.");
        return false;
    }
    station->videos = malloc(list.count * sizeof(*station->videos));
    if (!station->videos) {
        strcpy(message, "This playlist could not fit in memory.");
        return false;
    }
    memcpy(station->videos, list.videos, list.count * sizeof(*station->videos));
    station->count = list.count;
    station->started = started;
    for (unsigned i = list.count - 1; i; --i) {
        unsigned j = (unsigned)rand() % (i + 1);
        PublicTvVideo swap = station->videos[i];
        station->videos[i] = station->videos[j];
        station->videos[j] = swap;
    }
    for (unsigned i = 0; i < list.count; ++i)
        station->duration += station->videos[i].seconds;
    return true;
}

static void select_public_program(PublicTvStation *station, bool advance, Uint32 now)
{
    if (advance) {
        station->offset = (station->offset + station->videos[station->current].seconds) % station->duration;
        station->current = (station->current + 1) % station->count;
    } else {
        unsigned live = (station->offset + (now - station->started) / 1000u) % station->duration;
        station->offset = 0;
        station->current = 0;
        while (live - station->offset >= station->videos[station->current].seconds) {
            station->offset += station->videos[station->current].seconds;
            ++station->current;
        }
    }
    station->started = now;
}

static bool wait_for_channel(bool public_tv, bool over_the_air)
{
    draw_channel_error(public_tv ? "Public Access" : over_the_air ? "Over The Air" : "Tube TV",
                       title, message);
    while (!dashboard_reset_requested()) {
        SDL_Event event;
        if (!SDL_WaitEventTimeout(&event, 30))
            continue;
        if (event.type == SDL_QUIT || event.type == SDL_CONTROLLERDEVICEREMOVED)
            break;
        if (event.type != SDL_CONTROLLERBUTTONDOWN)
            continue;
        switch (event.cbutton.button) {
        case SDL_CONTROLLER_BUTTON_BACK:
        case SDL_CONTROLLER_BUTTON_B:
            message[0] = 0;
            return false;
        case SDL_CONTROLLER_BUTTON_A:
            return true;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
            if (public_tv && previous_public_channel >= 0) {
                page->selected = previous_public_channel;
                return true;
            }
            break;
        case SDL_CONTROLLER_BUTTON_DPAD_UP:
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: {
            int direction = event.cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_UP ? -1 : 1;
            page->selected = (page->selected + direction + count) % count;
            return true;
        }
        }
    }
    return false;
}

void play_media(void)
{
    bool public_tv = page->action == PUBLIC_TV;
    int station_count = public_tv ? count : 0;
    PublicTvStation *stations = NULL;
    Uint32 tv_started = SDL_GetTicks();
    if (public_tv) {
        stations = calloc((size_t)station_count, sizeof(*stations));
        if (!stations) {
            strcpy(message, "Public Access TV Mode could not start.");
            return;
        }
        srand((unsigned)time(NULL) ^ tv_started);
    }
    previous_public_channel = -1;
    music = rows[page->selected].action == SONG;
    playback_input_since = SDL_GetTicks();
    write_app_checkpoint("playback.log", music ? "Opening Tape Deck playback" : "Opening Xbox video");
    playback_audio = false;
    bool owns_audio = stop_menu_audio();
    if (owns_audio && open_audio()) {
        playback_audio = audio_output_ready();
        if (!playback_audio)
            playback_audio = restart_audio();
    }
    if (!playback_audio) {
        if (owns_audio && audio) {
            mark_audio_stalled();
            SDL_ClearQueuedAudio(audio);
        }
        write_app_checkpoint("playback.log", music ? "Xbox audio did not become ready for music"
                                                  : "Xbox audio did not become ready; starting video muted");
    }
    if (music && !playback_audio) {
        strcpy(message, "Xbox audio is unavailable. Try the track again.");
        free(stations);
        return;
    }
    if (music) {
        play_tape_deck();
        free(stations);
        return;
    }
#ifndef HOST
    if (!xbox_video_can_xvid()) {
        strcpy(message, "Xvid playback is unavailable at this Xbox display mode.");
        free(stations);
        return;
    }
#endif
    unsigned position = rows[page->selected].action == MOVIE ? rows[page->selected].number : 0;
    unsigned long long watched_ms = 0;
    unsigned retries = 0;
    unsigned failed_programs = 0;
    bool first_attempt = true, advance_public_tv = false, show_public_badge = false;
    int hud_row = -1;
    SDL_Surface *badge = NULL, *logo = NULL;
    for (;;) {
        Row *row = rows + page->selected;
        bool tube_tv = row->action == LIVE && !strncmp(row->link, "/api/tater/tv/channel/", sizeof("/api/tater/tv/channel/") - 1);
        bool over_the_air = row->action == LIVE &&
                            !strncmp(row->link, "/api/tater/ota/stream", sizeof("/api/tater/ota/stream") - 1);
        bool channel_mode = tube_tv || over_the_air || public_tv;
        bool new_channel = page->selected != hud_row;
        title = row->title;
        paused = playing = back_requested = false;
        decode_failed = playback_stopped = false;
        skip = seek = 0;
        frame = 0;
        if (playback_audio) {
            SDL_ClearQueuedAudio(audio);
            SDL_PauseAudioDevice(audio, 0);
        }
        if (channel_mode && !first_attempt)
            xbox_video_blank();
        else
            busy(retries ? "Reconnecting" : "Tuning in",
                 row->action == LIVE ? row->title : "Connecting...", 0, 0);
        first_attempt = false;
        if (row->action == LIVE && new_channel) {
            if (public_tv) {
                previous_public_channel = hud_row;
                show_public_badge = true;
                failed_programs = 0;
            }
            SDL_FreeSurface(badge);
            SDL_FreeSurface(logo);
            badge = channel_badge(row->title);
            logo = (row->number & CHANNEL_LOGO_ENABLED) ? load_playback_art(row->art) : NULL;
            hud_row = page->selected;
        }
        PublicTvStation *station = public_tv ? &stations[page->selected] : NULL;
        char program_path[sizeof(PUBLIC_URL) + 170];
        const char *link = row->link;
        bool program_ready = true;
        if (station) {
            bool first_program = !station->videos;
            program_ready = !first_program || load_public_station(station, row->link, tv_started);
            if (program_ready) {
                if (advance_public_tv || new_channel || first_program)
                    select_public_program(station, advance_public_tv, SDL_GetTicks());
                snprintf(program_path, sizeof(program_path), PUBLIC_URL "/%.128s/%s/stream?quality=360",
                         row->link, station->videos[station->current].id);
                link = program_path;
            }
            advance_public_tv = false;
        }
        char path[URL_SIZE + 128];
        const char *format = "xbox-avi-v1";
        const char *quality = ui_width() > UI_SD_WIDTH ? "&retro_quality=dvd&retro_display=wide"
                                                       : "&retro_quality=dvd";
        snprintf(path, sizeof(path), "%s%cretro_output=%s&retro_start=%u%s&retro_codec=mpeg4", link,
                 strchr(link, '?') ? '&' : '?', format, position, quality);
        bool offline_video = !strncmp(link, APP_FILE("offline"), strlen(APP_FILE("offline")));
        bool ok = program_ready && !back_requested && !skip && !playback_stopped &&
                  (offline_video ? local_file_response(&stream, link, "xbox-xvid-16x9-v1") :
                   stream_request(&stream, prefs.address, prefs.token, path, control));
        XboxVideoFormat video_format = XBOX_VIDEO_XVID_STANDARD;
        bool unsupported_output = false;
        if (ok) {
            if (!strcmp(stream.output, "xbox-xvid-16x9-v1"))
                video_format = XBOX_VIDEO_XVID_WIDE;
            else if (strcmp(stream.output, "xbox-xvid-4x3-v1")) {
                strcpy(message, "Update Tater Tube Server for Xbox Xvid playback.");
                unsupported_output = true;
                ok = false;
            }
        }
        bool video_open = ok && xbox_video_open(video_format);
        if (ok && !video_open) {
            decode_failed = true;
            strcpy(message, "Could not open Xbox video.");
            ok = false;
        }
        if (video_open && row->action == LIVE)
            xbox_video_channel_hud(!public_tv || show_public_badge ? badge : NULL, logo, row->number);
        if (ok)
            ok = avi(video_format);
        if (ok)
            ok = wait_audio_queue(0);
        if (video_open) {
            if (channel_mode && !back_requested && !playback_stopped)
                xbox_video_blank();
            xbox_video_close();
        }
        if (frame)
            show_public_badge = false;
        disconnect(&stream);
        if (dashboard_reset_requested())
            break;
        unsigned at = position + frame / video_frame_rate(video_format);
        if (row->action == MOVIE)
            watched_ms += (unsigned long long)frame * 1000 / video_frame_rate(video_format);
        if (seek) {
            int sought = (int)at + seek;
            position = sought < 0 ? 0 : (unsigned)sought;
            retries = 0;
            continue;
        }
        if (back_requested) {
            if (playback_audio)
                SDL_ClearQueuedAudio(audio);
            draw();
        }
        bool ended_early = ok && row->action == MOVIE && row->duration_seconds > at && row->duration_seconds - at > 5;
        if (ended_early) {
            strcpy(message, "The video ended before the end of the program.");
            ok = false;
        }
        if (program_ready && !ok && !skip && !back_requested && !playback_stopped && !unsupported_output) {
            bool retryable = stream.status == 0 || stream.status >= 500 ||
                             (stream.status == 200 && (!decode_failed || ended_early));
            if (retryable && strcmp(stream.error, "Canceled.") && retries == 0) {
                retries++;
                position = row->action == MOVIE ? at : 0;
                message[0] = 0;
                continue;
            }
        }
        if (!ok && !skip && !back_requested && !*message && *stream.error && strcmp(stream.error, "Canceled."))
            SDL_strlcpy(message, stream.error, 240);
        if (!ok && !skip && !back_requested && !playback_stopped && !*message)
            strcpy(message, frame ? "Playback was interrupted." : "The server could not start this stream.");
        if (playing && row->action == MOVIE && at > 0)
            report(row, at, watched_ms, ok && !back_requested);
        if (back_requested || playback_stopped)
            break;
        if (!skip && ok && row->action == CLIP && page->selected + 1 < count)
            skip = 1;
        if (skip) {
            int next = (page->selected + skip + count) % count;
            if (rows[next].action != row->action)
                break;
            page->selected = next;
            position = 0;
            retries = 0;
            continue;
        }
        if ((tube_tv || over_the_air) && ok && frame) {
            retries = 0;
            if (over_the_air)
                SDL_Delay(500);
            continue;
        }
        if (station && program_ready && !unsupported_output && stream.status != 401 && stream.status != 403 &&
            ((ok && frame) || (stream.status && station->count > 1 && ++failed_programs < 3))) {
            if (ok)
                failed_programs = 0;
            advance_public_tv = true;
            retries = 0;
            message[0] = 0;
            continue;
        }
        if (!ok && *message)
            write_app_checkpoint("playback.log", message);
        if (channel_mode && stream.status != 401 && stream.status != 403 &&
            wait_for_channel(public_tv, over_the_air)) {
            failed_programs = 0;
            retries = 0;
            position = 0;
            message[0] = 0;
            continue;
        }
        break;
    }
    SDL_FreeSurface(badge);
    SDL_FreeSurface(logo);
    for (int i = 0; i < station_count; ++i)
        free(stations[i].videos);
    free(stations);
    if (playback_audio) {
        SDL_ClearQueuedAudio(audio);
        SDL_PauseAudioDevice(audio, 0);
    }
}
