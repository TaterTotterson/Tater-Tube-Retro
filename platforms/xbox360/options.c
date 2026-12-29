#include "options.h"

#include <stdio.h>
#include <string.h>

const char *const option_colors[COLOR_COUNT] = {
    "Orange", "Cyan", "Green", "Pink", "Red", "Blue", "Amber", "White"
};
const char *const option_sounds[SOUND_COUNT] = {
    "Sunset Arcade", "Channel 03", "Haunted Tape", "Rental Night",
    "Soft Touch", "Star Cadet", "Off"
};
const char *const option_displays[DISPLAY_COUNT] = {"720p (recommended)", "Console output"};

void options_load(Options *options, const char *path)
{
    *options = (Options){.sound = SOUND_OFF};
    FILE *file = fopen(path, "rb");
    if (!file)
        return;
    Options read = {0};
    unsigned ftp = 0;
    char magic[16], extra;
    bool valid = fscanf(file, "%15s %u %u %u %u %u", magic, &read.color,
                        &read.sound, &read.hidden, &read.display, &ftp) == 6 &&
                 !strcmp(magic, "TT360OPT1") && fscanf(file, " %c", &extra) == EOF &&
                 feof(file) && !ferror(file);
    fclose(file);
    if (valid && read.color < COLOR_COUNT && read.sound < SOUND_COUNT &&
        read.display < DISPLAY_COUNT && !(read.hidden & ~((1u << 7) - 1)) && ftp <= 1) {
        read.ftp_enabled = ftp != 0;
        *options = read;
    }
}

bool options_save(const Options *options, const char *path)
{
    char staging[128];
    int length = snprintf(staging, sizeof(staging), "%s.part", path);
    if (length < 0 || (size_t)length >= sizeof(staging))
        return false;
    FILE *file = fopen(staging, "wb");
    if (!file)
        return false;
    bool wrote = fprintf(file, "TT360OPT1 %u %u %u %u %u\n", options->color,
                         options->sound, options->hidden, options->display,
                         options->ftp_enabled ? 1u : 0u) > 0;
    bool closed = fclose(file) == 0;
    if (wrote && closed && !rename(staging, path))
        return true;
    remove(staging);
    return false;
}
