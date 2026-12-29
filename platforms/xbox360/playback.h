#ifndef TATER_XBOX360_PLAYBACK_H
#define TATER_XBOX360_PLAYBACK_H

#include "client.h"

typedef struct { unsigned seconds; bool started, completed, interrupted; } VideoResult;
enum { TAPE_BANDS = 14 };
typedef void (*MusicFrame)(unsigned seconds, const unsigned levels[TAPE_BANDS]);

void playback_pause(bool paused);
const char *play_video(const Server *server, Response *response, const Row *row,
                       uint32_t width, uint32_t height, Progress progress, VideoResult *result);
const char *play_track(const Server *server, Response *response, const Row *row,
                       Progress progress, MusicFrame render);
bool play_narration(Response *response, Progress progress);

#endif
