#ifndef TATER_XBOX_VIDEO_PLAYBACK_H
#define TATER_XBOX_VIDEO_PLAYBACK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct SDL_Surface SDL_Surface;

enum { XBOX_VIDEO_WIDTH = 320, XBOX_VIDEO_HEIGHT = 240, XBOX_XVID_PADDING = 64 };
typedef enum {
    XBOX_VIDEO_LEGACY,
    XBOX_VIDEO_DVD_STANDARD,
    XBOX_VIDEO_DVD_WIDE,
    XBOX_VIDEO_XVID_STANDARD,
    XBOX_VIDEO_XVID_WIDE,
} XboxVideoFormat;
typedef enum { XBOX_FRAME_ERROR, XBOX_FRAME_BUFFERED, XBOX_FRAME_SHOWN } XboxVideoFrame;
enum {
    CHANNEL_LOGO_ENABLED = 1u << 2,
    CHANNEL_LOGO_TOP_LEFT = 0,
    CHANNEL_LOGO_TOP_RIGHT = 1,
    CHANNEL_LOGO_BOTTOM_LEFT = 2,
    CHANNEL_LOGO_BOTTOM_RIGHT = 3,
};
static inline bool xbox_video_is_xvid(XboxVideoFormat format)
{
    return format == XBOX_VIDEO_XVID_STANDARD || format == XBOX_VIDEO_XVID_WIDE;
}
bool xbox_video_can_xvid(void);
bool xbox_video_open(XboxVideoFormat format);
bool xbox_video_frame(const uint16_t *pixels);
bool xbox_video_jpeg(const void *bytes, size_t size);
XboxVideoFrame xbox_video_xvid(void *bytes, size_t size);
void xbox_video_channel_hud(SDL_Surface *badge, SDL_Surface *logo, unsigned placement);
void xbox_video_draw_channel_hud(void);
bool xbox_video_reset(void);
void xbox_video_blank(void);
void xbox_video_close(void);

#endif
