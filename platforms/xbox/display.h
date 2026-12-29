#ifndef TATER_XBOX_DISPLAY_H
#define TATER_XBOX_DISPLAY_H

#include <stdbool.h>

enum {
    DISPLAY_SD,
    DISPLAY_720P,
    DISPLAY_1080I,
    DISPLAY_AUTO,
    DISPLAY_COUNT,
    DISPLAY_SAVED = DISPLAY_COUNT,
    DISPLAY_SAFE
};

typedef struct {
    int width, height, depth;
    const char *name;
} DisplayMode;

typedef struct {
    unsigned active, trial;
} DisplayBoot;

extern const DisplayMode display_modes[DISPLAY_COUNT];

unsigned display_choose(unsigned preferred, unsigned available);
unsigned display_available(void);
DisplayBoot display_plan(unsigned saved, unsigned request, unsigned available);

#ifndef HOST
bool display_start(unsigned preferred, DisplayBoot *boot);
void display_restart(unsigned choice);
#endif

#endif
