#ifndef TATER_XBOX_PLATFORM_LIBC_H
#define TATER_XBOX_PLATFORM_LIBC_H

#ifdef __XSDK__
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <time.h>

// The shared Xbox HTTP and catalog code uses this small subset of SDL.
#define SDL_arraysize(array) (sizeof(array) / sizeof((array)[0]))
#define SDL_strcasecmp strcasecmp
#define SDL_strncasecmp strncasecmp
#define SDL_strlcpy strlcpy

static inline uint32_t SDL_GetTicks(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint32_t)now.tv_sec * 1000u + (uint32_t)now.tv_nsec / 1000000u;
}
#else
#include <SDL.h>
#endif

#endif
