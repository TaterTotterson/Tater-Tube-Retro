#ifndef TATER_XBOX_VIDEO_XVID_H
#define TATER_XBOX_VIDEO_XVID_H

#include "video_playback.h"
#include <stddef.h>

bool video_xvid_supported(void);
bool video_xvid_open(bool widescreen);
bool video_xvid_reset(void);
XboxVideoFrame video_xvid_frame(void *bytes, size_t size);
void video_xvid_close(void);

#endif
