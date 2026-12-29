#ifndef TATER_VOICE_H
#define TATER_VOICE_H

#include "http.h"
#include <stdint.h>

typedef bool (*VoicePcm)(const int16_t *stereo, unsigned frames, void *context);

bool voice_prepare(const char *address, const char *token, const char *batch_id,
                   const char *watch_id, const char *game_id, Response *audio, Progress progress);
bool voice_wav(Response *audio, VoicePcm output, void *context, Progress progress);

#endif
