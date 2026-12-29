#include "display.h"
#include "ftp.h"

#ifndef HOST
#include <hal/video.h>
#include <hal/xbox.h>
#include <xboxkrnl/xboxkrnl.h>
#include <stdint.h>
#include <string.h>
#endif

const DisplayMode display_modes[DISPLAY_COUNT] = {
    [DISPLAY_SD] = {640, 480, 32, "480 (Standard)"},
    [DISPLAY_720P] = {1280, 720, 16, "720p"},
    [DISPLAY_1080I] = {1920, 1080, 16, "1080i"},
    [DISPLAY_AUTO] = {0, 0, 0, "Automatic"},
};

unsigned display_choose(unsigned preferred, unsigned available)
{
    if (preferred == DISPLAY_AUTO) {
        if (available & (1u << DISPLAY_720P))
            return DISPLAY_720P;
        if (available & (1u << DISPLAY_1080I))
            return DISPLAY_1080I;
        return DISPLAY_SD;
    }
    if (preferred < DISPLAY_AUTO && (available & (1u << preferred)))
        return preferred;
    return DISPLAY_SD;
}

DisplayBoot display_plan(unsigned saved, unsigned request, unsigned available)
{
    DisplayBoot boot = {display_choose(saved, available), DISPLAY_SAVED};
    if (request == DISPLAY_SAFE) {
        boot.active = DISPLAY_SD;
    } else if (request < DISPLAY_COUNT &&
               (request == DISPLAY_AUTO || (available & (1u << request)))) {
        boot.active = display_choose(request, available);
        boot.trial = request;
    }
    return boot;
}

unsigned display_available(void)
{
    unsigned available = 1u << DISPLAY_SD;
#ifndef HOST
    VIDEO_MODE mode;
    void *position = NULL;
    while (XVideoListModes(&mode, 16, REFRESH_DEFAULT, &position)) {
        for (unsigned id = DISPLAY_720P; id < DISPLAY_AUTO; ++id)
            if (mode.width == display_modes[id].width && mode.height == display_modes[id].height)
                available |= 1u << id;
    }
#else
    available |= (1u << DISPLAY_720P) | (1u << DISPLAY_1080I);
#endif
    return available;
}

#ifndef HOST
typedef struct {
    char signature[12];
    uint32_t choice;
    unsigned char reserved[3056];
} DisplayLaunch;
_Static_assert(sizeof(DisplayLaunch) == 3072, "Xbox launch data size");

static const char signature[12] = "TATER-VIDEO1";

static unsigned requested_mode(void)
{
    const unsigned char *data = NULL;
    unsigned long type;
    if (XGetLaunchInfo(&type, &data) || type != LDT_TITLE || !data ||
        memcmp(data, signature, sizeof(signature)))
        return DISPLAY_SAVED;
    const DisplayLaunch *launch = (const DisplayLaunch *)data;
    return launch->choice <= DISPLAY_SAFE ? launch->choice : DISPLAY_SAVED;
}

bool display_start(unsigned preferred, DisplayBoot *boot)
{
    *boot = display_plan(preferred, requested_mode(), display_available());
    const DisplayMode *mode = &display_modes[boot->active];
    if (XVideoSetMode(mode->width, mode->height, mode->depth, REFRESH_DEFAULT) && XVideoGetFB())
        return true;

    boot->active = DISPLAY_SD;
    boot->trial = DISPLAY_SAVED;
    mode = &display_modes[DISPLAY_SD];
    return XVideoSetMode(mode->width, mode->height, mode->depth, REFRESH_DEFAULT) && XVideoGetFB();
}

void display_restart(unsigned choice)
{
    // The nxdk SDL driver fixes its window and framebuffer to the video
    // mode at startup, so changing either requires a fresh app instance.
    char path[380];
    if (!XeImageFileName->Length || XeImageFileName->Length >= sizeof(path))
        return;
    memcpy(path, XeImageFileName->Buffer, XeImageFileName->Length);
    path[XeImageFileName->Length] = 0;

    ftp_stop();
    if (choice == DISPLAY_SAVED) {
        XLaunchXBE(path);
    } else {
        DisplayLaunch launch = {.choice = choice};
        memcpy(launch.signature, signature, sizeof(signature));
        XLaunchXBEEx(path, &launch);
    }
}
#endif
