#include "video_xvid.h"
#include "video_gpu.h"

#include <hal/video.h>
#include <stdint.h>
#include <xvid.h>

enum { DVD_WIDTH = 720, DVD_HEIGHT = 480 };
static void *decoder;

bool video_xvid_supported(void)
{
    VIDEO_MODE mode = XVideoGetMode();
    return mode.width > 0 && mode.width <= 1280 && mode.height > 0 && mode.height <= 720 &&
           (mode.bpp == 16 || mode.bpp == 32);
}

bool video_xvid_reset(void)
{
    if (decoder) {
        xvid_decore(decoder, XVID_DEC_DESTROY, NULL, NULL);
        decoder = NULL;
    }
    xvid_dec_create_t create = {
        .version = XVID_VERSION, .width = DVD_WIDTH, .height = DVD_HEIGHT, .num_threads = 1,
    };
    if (xvid_decore(NULL, XVID_DEC_CREATE, &create, NULL) < 0)
        return false;
    decoder = create.handle;
    return decoder != NULL;
}

bool video_xvid_open(bool widescreen)
{
    xvid_gbl_init_t init = {.version = XVID_VERSION, .cpu_flags = XVID_CPU_FORCE};
    if (!video_xvid_supported() || xvid_global(NULL, XVID_GBL_INIT, &init, NULL) < 0 ||
        !video_gpu_open(DVD_WIDTH, DVD_HEIGHT, widescreen ? 16 : 4, widescreen ? 9 : 3))
        return false;

    if (video_xvid_reset())
        return true;

    video_gpu_close();
    return false;
}

XboxVideoFrame video_xvid_frame(void *bytes, size_t size)
{
    if (!decoder || !size || size > 1024 * 1024)
        return XBOX_FRAME_ERROR;

    unsigned pitch;
    uint16_t *pixels = video_gpu_pixels(&pitch);
    xvid_dec_frame_t frame = {
        .version = XVID_VERSION, .general = XVID_LOWDELAY,
        .bitstream = bytes, .length = (int)size,
    };
    frame.output.csp = XVID_CSP_RGB565;
    frame.output.plane[0] = pixels;
    frame.output.stride[0] = pitch;

    // The first packet of a GOP can contain a volume header before its frame.
    while (frame.length > 0) {
        xvid_dec_stats_t stats = {.version = XVID_VERSION};
        int consumed = xvid_decore(decoder, XVID_DEC_DECODE, &frame, &stats);
        if (consumed <= 0 || consumed > frame.length)
            return XBOX_FRAME_ERROR;
        if (stats.type > 0) {
            xbox_video_draw_channel_hud();
            return video_gpu_present() ? XBOX_FRAME_SHOWN : XBOX_FRAME_ERROR;
        }
        frame.bitstream = (unsigned char *)frame.bitstream + consumed;
        frame.length -= consumed;
    }
    return XBOX_FRAME_BUFFERED;
}

void video_xvid_close(void)
{
    if (decoder) {
        xvid_decore(decoder, XVID_DEC_DESTROY, NULL, NULL);
        decoder = NULL;
    }
    video_gpu_close();
}
