#include "emulators.h"
#include "storage.h"

#include <SDL.h>
#include <string.h>

const Emulator xbox_emulators[] = {
    {"snes", "Super Nintendo", "snes", ".sfc .smc .zip", CARTRIDGE},
    {"nes", "Nintendo Entertainment System", "nes", ".nes .fds .zip", CARTRIDGE},
    {"gb", "Game Boy", "gb", ".gb .zip", CARTRIDGE},
    {"gbc", "Game Boy Color", "gbc", ".gbc .gb .zip", CARTRIDGE},
    {"gba", "Game Boy Advance", "gba", ".gba .zip", CARTRIDGE},
    {"genesis", "Sega Genesis", "genesis", ".md .gen .bin .smd .zip", CARTRIDGE},
    {"sms", "Master System", "sms", ".sms .zip", CARTRIDGE},
    {"gamegear", "Game Gear", "gamegear", ".gg .zip", CARTRIDGE},
    {"pce", "TurboGrafx-16", "pce", ".pce .sgx .zip", CARTRIDGE},
    {"atari2600", "Atari 2600", "atari2600", ".a26 .bin .rom .zip", CARTRIDGE},
    {"lynx", "Atari Lynx", "lynx", ".lnx .zip", CARTRIDGE},
    {"ngp", "Neo Geo Pocket", "ngp", ".ngp .ngc .zip", CARTRIDGE},
    {"wswan", "WonderSwan", "wswan", ".ws .wsc .zip", CARTRIDGE},
    {"psx", "PlayStation", "psx", ".cue .chd .pbp", DISC_IMAGE},
    {"segacd", "Sega CD", "segacd", ".cue .iso", DISC_IMAGE},
    {"n64", "Nintendo 64", "n64", ".z64 .n64 .v64", NINTENDO64},
    {"fbneo", "Arcade", "fbl", ".zip", ARCADE_SET},
    {"neogeo", "Neo Geo", "fbl", ".zip", ARCADE_SET},
};

const Emulator *emulator_for(const char *system)
{
    for (unsigned i = 0; i < XBOX_EMULATOR_COUNT; ++i)
        if (!strcmp(xbox_emulators[i].id, system))
            return &xbox_emulators[i];
    return NULL;
}

bool emulator_file_type(const Emulator *emulator, const char *extension)
{
    size_t length = strlen(extension);
    for (const char *allowed = emulator->extensions; *allowed;) {
        size_t count = strcspn(allowed, " ");
        if (count == length && !SDL_strncasecmp(allowed, extension, count))
            return true;
        allowed += count;
        if (*allowed)
            allowed++;
    }
    return false;
}

bool pcsxbox_v25_installed(void)
{
    char path[] = APP_FILE("psx25/default.xbe");
    slash(path);
    return exists(path);
}

bool emulator_installed(const Emulator *emulator)
{
    char path[100];
    snprintf(path, sizeof(path), APP_FILE("%s/default.xbe"), emulator->folder);
    slash(path);
    return exists(path) || (!strcmp(emulator->id, "psx") && pcsxbox_v25_installed());
}
