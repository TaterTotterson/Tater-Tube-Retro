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
    if (file) {
        Options read = {0};
        unsigned ftp = 0;
        char magic[16], extra;
        bool valid = fscanf(file, "%15s %u %u %u %u %u", magic, &read.color,
                            &read.sound, &read.hidden, &read.display, &ftp) == 6 &&
                     !strcmp(magic, "TT360OPT1") && fscanf(file, " %c", &extra) == EOF &&
                     feof(file) && !ferror(file);
        fclose(file);
        if (valid && read.color < COLOR_COUNT && read.sound < SOUND_COUNT &&
            read.display < DISPLAY_COUNT && !(read.hidden & ~((1u << 7) - 1)) &&
            ftp <= 1) {
            read.ftp_enabled = ftp != 0;
            // Preserve the Guide on existing installations. Keep the choice
            // separate so Restore Previous Build reads the old options format.
            read.guide_enabled = true;
            *options = read;
        }
    }
    char guide_path[128];
    int size = snprintf(guide_path, sizeof(guide_path), "%s.guide", path);
    if (size < 0 || (size_t)size >= sizeof(guide_path)) return;
    file = fopen(guide_path, "rb");
    if (file) {
        int state = fgetc(file), end = fgetc(file);
        if ((state == '0' || state == '1') && end == '\n' && fgetc(file) == EOF)
            options->guide_enabled = state == '1';
        fclose(file);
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
    if (wrote && closed && !rename(staging, path)) return true;
    remove(staging);
    return false;
}

bool options_set_guide(bool enabled, const char *path)
{
    char guide_path[128], staging[128];
    int size = snprintf(guide_path, sizeof(guide_path), "%s.guide", path);
    if (size < 0 || (size_t)size >= sizeof(guide_path)) return false;
    size = snprintf(staging, sizeof(staging), "%s.part", guide_path);
    if (size < 0 || (size_t)size >= sizeof(staging)) return false;
    FILE *file = fopen(staging, "wb");
    if (!file) return false;
    bool wrote = fputc(enabled ? '1' : '0', file) != EOF && fputc('\n', file) != EOF;
    bool closed = fclose(file) == 0;
    if (wrote && closed && !rename(staging, guide_path)) return true;
    remove(staging);
    return false;
}
