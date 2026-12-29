#include "ui.h"
#include "video_playback.h"

#include <SDL_image.h>
#include <string.h>
#ifndef HOST
#include <hal/video.h>
#include "video_gpu.h"
#include "video_xvid.h"
#endif

static SDL_Rect source, target;
static unsigned frames;
static bool fitted;
static int display_width, display_height;
static XboxVideoFormat video_format;
static SDL_Surface *hud_badge, *hud_logo;
static unsigned hud_placement;
static Uint32 hud_visible_until;
enum { DVD_WIDTH = 720, DVD_HEIGHT = 480 };
#ifdef HOST
static SDL_Texture *texture;
static SDL_Texture *badge_texture, *logo_texture;
static XboxVideoFormat texture_format;
#else
enum { MAX_OUTPUT_WIDTH = 1920 };
static unsigned char *framebuffer;
static SDL_Surface *hud_target;
static int depth, pitch;
static uint16_t columns[MAX_OUTPUT_WIDTH];
static union {
    uint16_t rgb565[MAX_OUTPUT_WIDTH];
    uint32_t argb[MAX_OUTPUT_WIDTH];
} scanline;
#endif

static void clear_channel_hud(void)
{
#ifdef HOST
    if (badge_texture) SDL_DestroyTexture(badge_texture);
    if (logo_texture) SDL_DestroyTexture(logo_texture);
    badge_texture = logo_texture = NULL;
#else
    SDL_FreeSurface(hud_target);
    hud_target = NULL;
#endif
    SDL_FreeSurface(hud_badge);
    SDL_FreeSurface(hud_logo);
    hud_badge = hud_logo = NULL;
    hud_visible_until = 0;
}

static SDL_Surface *scaled_overlay(SDL_Surface *image, int width, int height)
{
    if (!image || width < 1 || height < 1)
        return NULL;
    SDL_Surface *source = SDL_ConvertSurfaceFormat(image, SDL_PIXELFORMAT_ARGB8888, 0);
    if (!source)
        return NULL;
    SDL_Surface *scaled = SDL_CreateRGBSurfaceWithFormat(0, width, height, 32, SDL_PIXELFORMAT_ARGB8888);
    if (scaled) {
        SDL_SetSurfaceBlendMode(source, SDL_BLENDMODE_NONE);
        if (SDL_BlitScaled(source, NULL, scaled, NULL)) {
            SDL_FreeSurface(scaled);
            scaled = NULL;
        } else
            SDL_SetSurfaceBlendMode(scaled, SDL_BLENDMODE_BLEND);
    }
    SDL_FreeSurface(source);
    return scaled;
}

void xbox_video_channel_hud(SDL_Surface *badge, SDL_Surface *logo, unsigned placement)
{
    clear_channel_hud();
    if (!badge && !logo)
        return;
    int shown_width, shown_height;
    if (SDL_GetRendererOutputSize(screen, &shown_width, &shown_height) || shown_width < 1 || shown_height < 1)
        return;
    int raster_width = shown_width, raster_height = shown_height;
#ifndef HOST
    if (xbox_video_is_xvid(video_format)) {
        unsigned texture_pitch;
        uint16_t *pixels = video_gpu_pixels(&texture_pitch);
        int aspect_width = video_format == XBOX_VIDEO_XVID_WIDE ? 16 : 4;
        int aspect_height = video_format == XBOX_VIDEO_XVID_WIDE ? 9 : 3;
        shown_width = SDL_min(shown_width, shown_height * aspect_width / aspect_height);
        shown_height = shown_width * aspect_height / aspect_width;
        raster_width = DVD_WIDTH;
        raster_height = DVD_HEIGHT;
        hud_target = SDL_CreateRGBSurfaceWithFormatFrom(pixels, raster_width, raster_height, 16,
                                                         (int)texture_pitch, SDL_PIXELFORMAT_RGB565);
    } else {
        hud_target = SDL_CreateRGBSurfaceWithFormatFrom(framebuffer, display_width, display_height, depth,
                                                         pitch, depth == 16 ? SDL_PIXELFORMAT_RGB565 : SDL_PIXELFORMAT_ARGB8888);
    }
    if (!hud_target)
        return;
#endif
    hud_placement = placement & 3;
    if (badge)
        hud_badge = scaled_overlay(badge, badge->w * raster_width / shown_width, badge->h * raster_height / shown_height);
    if (logo && logo->w > 0 && logo->h > 0) {
        int width = SDL_min(shown_width * 12 / 100, (shown_height / 8) * logo->w / logo->h);
        int height = width * logo->h / logo->w;
        hud_logo = scaled_overlay(logo, width * raster_width / shown_width, height * raster_height / shown_height);
    }
#ifdef HOST
    if (hud_badge) badge_texture = SDL_CreateTextureFromSurface(screen, hud_badge);
    if (hud_logo) logo_texture = SDL_CreateTextureFromSurface(screen, hud_logo);
#endif
}

void xbox_video_draw_channel_hud(void)
{
    if (!hud_badge && !hud_logo)
        return;
    SDL_Rect viewport = xbox_video_is_xvid(video_format) ? (SDL_Rect){0, 0, DVD_WIDTH, DVD_HEIGHT} : target;
    int mx = viewport.w / 18, my = viewport.h / 16;
    if (hud_logo) {
        bool right = (hud_placement & 1) != 0, bottom = (hud_placement & 2) != 0;
        SDL_Rect at = {viewport.x + (right ? viewport.w - mx - hud_logo->w : mx),
                       viewport.y + (bottom ? viewport.h - my - hud_logo->h : my), hud_logo->w, hud_logo->h};
#ifdef HOST
        if (logo_texture) SDL_RenderCopy(screen, logo_texture, NULL, &at);
#else
        SDL_BlitSurface(hud_logo, NULL, hud_target, &at);
#endif
    }
    if (hud_badge) {
        Uint32 now = SDL_GetTicks();
        if (!hud_visible_until)
            hud_visible_until = now + 3000;
        if (SDL_TICKS_PASSED(now, hud_visible_until))
            return;
        bool right = hud_logo && hud_placement == CHANNEL_LOGO_TOP_LEFT;
        SDL_Rect at = {viewport.x + (right ? viewport.w - mx - hud_badge->w : mx),
                       viewport.y + my, hud_badge->w, hud_badge->h};
#ifdef HOST
        if (badge_texture) SDL_RenderCopy(screen, badge_texture, NULL, &at);
#else
        SDL_BlitSurface(hud_badge, NULL, hud_target, &at);
#endif
    }
}

static void fit(void)
{
    int aspect_width = source.w, aspect_height = source.h;
    if (video_format == XBOX_VIDEO_DVD_STANDARD) {
        aspect_width = 4;
        aspect_height = 3;
    } else if (video_format == XBOX_VIDEO_DVD_WIDE) {
        aspect_width = 16;
        aspect_height = 9;
    }
    target.w = SDL_min(display_width, display_height * aspect_width / aspect_height);
    target.h = target.w * aspect_height / aspect_width;
    target.x = (display_width - target.w) / 2;
    target.y = (display_height - target.h) / 2;
#ifdef HOST
    SDL_SetRenderDrawColor(screen, 0, 0, 0, 255);
    SDL_RenderClear(screen);
#else
    for (int x = 0; x < target.w; ++x)
        columns[x] = (uint16_t)(x * source.w / target.w);
    memset(framebuffer, 0, (size_t)pitch * display_height);
#endif
}

bool xbox_video_open(XboxVideoFormat format)
{
    clear_channel_hud();
    if (xbox_video_is_xvid(format)) {
#ifdef HOST
        return false;
#else
        video_format = format;
        return video_xvid_open(format == XBOX_VIDEO_XVID_WIDE);
#endif
    }
    bool dvd = format != XBOX_VIDEO_LEGACY;
    int width = dvd ? DVD_WIDTH : XBOX_VIDEO_WIDTH;
    int height = dvd ? DVD_HEIGHT : XBOX_VIDEO_HEIGHT;
#ifdef HOST
    if (!texture || texture_format != format) {
        if (texture)
            SDL_DestroyTexture(texture);
        texture = SDL_CreateTexture(screen, dvd ? SDL_PIXELFORMAT_RGB24 : SDL_PIXELFORMAT_RGB555,
                                    SDL_TEXTUREACCESS_STREAMING, width, height);
        texture_format = format;
    }
    if (!texture)
        return false;
    if (SDL_GetRendererOutputSize(screen, &display_width, &display_height))
        return false;
#else
    VIDEO_MODE mode = XVideoGetMode();
    framebuffer = XVideoGetFB();
    if (!framebuffer || mode.width <= 0 || mode.width > MAX_OUTPUT_WIDTH ||
        mode.height <= 0 || (mode.bpp != 16 && mode.bpp != 32))
        return false;
    display_width = mode.width;
    display_height = mode.height;
    depth = mode.bpp;
    pitch = display_width * (depth / 8);
#endif
    video_format = format;
    source = (SDL_Rect){0, 0, width, height};
    frames = 0;
    fitted = false;
    fit();
    return true;
}

bool xbox_video_can_xvid(void)
{
#ifdef HOST
    return false;
#else
    return video_xvid_supported();
#endif
}

XboxVideoFrame xbox_video_xvid(void *bytes, size_t size)
{
#ifdef HOST
    (void)bytes;
    (void)size;
    return XBOX_FRAME_ERROR;
#else
    return video_xvid_frame(bytes, size);
#endif
}

bool xbox_video_reset(void)
{
#ifdef HOST
    return true;
#else
    return !xbox_video_is_xvid(video_format) || video_xvid_reset();
#endif
}

void xbox_video_blank(void)
{
#ifdef HOST
    SDL_SetRenderDrawColor(screen, 0, 0, 0, 255);
    SDL_RenderClear(screen);
    SDL_RenderPresent(screen);
#else
    // Xvid restores this framebuffer when its GPU renderer closes.
    VIDEO_MODE mode = XVideoGetMode();
    unsigned char *pixels = XVideoGetFB();
    if (pixels && mode.width > 0 && mode.height > 0 && (mode.bpp == 16 || mode.bpp == 32)) {
        memset(pixels, 0, (size_t)mode.width * mode.height * (mode.bpp / 8));
        XVideoFlushFB();
    }
#endif
}

void xbox_video_close(void)
{
    clear_channel_hud();
#ifndef HOST
    if (xbox_video_is_xvid(video_format))
        video_xvid_close();
#endif
}

static bool black_row(const uint16_t *pixels)
{
    for (int x = 0; x < XBOX_VIDEO_WIDTH; ++x)
        if (pixels[x] & 0x7fff)
            return false;
    return true;
}

static void fit_letterboxed_frame(const uint16_t *pixels)
{
    // The server puts widescreen pictures in a 4:3 frame with black padding.
    // Find its matching top and bottom borders on an early, visible frame.
    int top = 0, bottom = 0;
    while (top < 61 && black_row(pixels + top * XBOX_VIDEO_WIDTH))
        ++top;
    while (bottom < 61 && black_row(pixels + (XBOX_VIDEO_HEIGHT - 1 - bottom) * XBOX_VIDEO_WIDTH))
        ++bottom;
    if (top >= 24 && top <= 60 && bottom >= 24 && bottom <= 60 && SDL_abs(top - bottom) <= 2) {
        source.y = SDL_min(top, bottom);
        source.h = XBOX_VIDEO_HEIGHT - 2 * source.y;
        fitted = true;
        fit();
    }
}

#ifndef HOST
static void expand_legacy_row(const uint16_t *input)
{
    if (depth == 16) {
        uint16_t converted[XBOX_VIDEO_WIDTH];
        for (int x = 0; x < source.w; ++x) {
            unsigned pixel = input[x];
            // RGB555 to RGB565, repeating the high green bit.
            converted[x] = ((pixel & 0x7fe0) << 1) | ((pixel & 0x0200) >> 4) | (pixel & 0x001f);
        }
        for (int x = 0; x < target.w; ++x)
            scanline.rgb565[x] = converted[columns[x]];
    } else {
        uint32_t converted[XBOX_VIDEO_WIDTH];
        for (int x = 0; x < source.w; ++x) {
            unsigned pixel = input[x];
            unsigned red = (pixel >> 10) & 31, green = (pixel >> 5) & 31, blue = pixel & 31;
            converted[x] = 0xff000000u | (red << 19) | ((red >> 2) << 16) |
                           (green << 11) | ((green >> 2) << 8) | (blue << 3) | (blue >> 2);
        }
        for (int x = 0; x < target.w; ++x)
            scanline.argb[x] = converted[columns[x]];
    }
}

static void expand_jpeg_row(const uint8_t *input)
{
    if (depth == 16) {
        uint16_t converted[DVD_WIDTH];
        for (int x = 0; x < source.w; ++x) {
            const uint8_t *pixel = input + x * 3;
            converted[x] = ((pixel[0] >> 3) << 11) | ((pixel[1] >> 2) << 5) | (pixel[2] >> 3);
        }
        for (int x = 0; x < target.w; ++x)
            scanline.rgb565[x] = converted[columns[x]];
    } else {
        uint32_t converted[DVD_WIDTH];
        for (int x = 0; x < source.w; ++x) {
            const uint8_t *pixel = input + x * 3;
            converted[x] = 0xff000000u | ((unsigned)pixel[0] << 16) |
                           ((unsigned)pixel[1] << 8) | pixel[2];
        }
        for (int x = 0; x < target.w; ++x)
            scanline.argb[x] = converted[columns[x]];
    }
}
#endif

static bool present(const uint8_t *pixels, int source_pitch)
{
#ifdef HOST
    if (SDL_UpdateTexture(texture, NULL, pixels, source_pitch) ||
        SDL_RenderCopy(screen, texture, &source, &target))
        return false;
    xbox_video_draw_channel_hud();
    SDL_RenderPresent(screen);
#else
    // Draw video directly to nxdk's framebuffer. SDL's Xbox renderer would
    // scale into a window surface and copy that entire surface every frame.
    int bytes = depth / 8;
    unsigned char *out = framebuffer + target.y * pitch + target.x * bytes;
    int previous = -1;
    for (int y = 0; y < target.h; ++y) {
        int row = source.y + y * source.h / target.h;
        if (row != previous) {
            const uint8_t *input = pixels + row * source_pitch;
            if (video_format == XBOX_VIDEO_LEGACY)
                expand_legacy_row((const uint16_t *)input);
            else
                expand_jpeg_row(input);
            previous = row;
        }
        memcpy(out, &scanline, (size_t)target.w * bytes);
        out += pitch;
    }
    xbox_video_draw_channel_hud();
    XVideoFlushFB();
#endif
    return true;
}

bool xbox_video_frame(const uint16_t *pixels)
{
    if (!fitted && frames < 96 && frames % 8 == 0)
        fit_letterboxed_frame(pixels);
    ++frames;
    return present((const uint8_t *)pixels, XBOX_VIDEO_WIDTH * sizeof(*pixels));
}

static bool dvd_jpeg_header(const uint8_t *bytes, size_t size)
{
    if (size < 4 || bytes[0] != 0xff || bytes[1] != 0xd8)
        return false;
    // Check the baseline JPEG raster before SDL_image allocates a surface.
    size_t pos = 2;
    while (pos < size && bytes[pos++] == 0xff) {
        while (pos < size && bytes[pos] == 0xff)
            ++pos;
        if (size - pos < 3)
            return false;
        uint8_t marker = bytes[pos++];
        unsigned length = (bytes[pos] << 8) | bytes[pos + 1];
        if (length < 2 || length > size - pos || marker == 0xda || marker == 0xd9)
            return false;
        if (marker == 0xc0)
            return length >= 8 && bytes[pos + 2] == 8 && bytes[pos + 7] == 3 &&
                   ((bytes[pos + 3] << 8) | bytes[pos + 4]) == DVD_HEIGHT &&
                   ((bytes[pos + 5] << 8) | bytes[pos + 6]) == DVD_WIDTH;
        pos += length;
    }
    return false;
}

bool xbox_video_jpeg(const void *bytes, size_t size)
{
    if (!dvd_jpeg_header(bytes, size))
        return false;
    SDL_RWops *input = SDL_RWFromConstMem(bytes, (int)size);
    if (!input)
        return false;
    SDL_Surface *image = IMG_LoadJPG_RW(input);
    SDL_RWclose(input);
    if (!image)
        return false;
    bool ok = image->w == DVD_WIDTH && image->h == DVD_HEIGHT &&
              image->format->format == SDL_PIXELFORMAT_RGB24 &&
              present(image->pixels, image->pitch);
    SDL_FreeSurface(image);
    return ok;
}
