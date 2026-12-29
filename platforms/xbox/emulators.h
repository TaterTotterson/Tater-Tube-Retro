#ifndef TATER_XBOX_EMULATORS_H
#define TATER_XBOX_EMULATORS_H
#include <stddef.h>
#include <stdbool.h>

typedef enum { CARTRIDGE, NINTENDO64, DISC_IMAGE, ARCADE_SET } EmulatorMedia;
typedef struct {
    const char *id, *title, *folder, *extensions;
    EmulatorMedia media;
} Emulator;

enum { XBOX_EMULATOR_COUNT = 18 };
extern const Emulator xbox_emulators[XBOX_EMULATOR_COUNT];
const Emulator *emulator_for(const char *system);
bool emulator_file_type(const Emulator *emulator, const char *extension);
bool emulator_installed(const Emulator *emulator);
bool pcsxbox_v25_installed(void);

#endif
