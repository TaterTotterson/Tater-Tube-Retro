#include "emulators.h"

#include <string.h>
#include <strings.h>
#include <sys/stat.h>

// Keep this order in sync with the server's system count and catalog rows.
const Emulator xbox_emulators[XBOX_EMULATOR_COUNT] = {
    {"snes", "Super Nintendo", "snes", ".sfc .smc .zip", CARTRIDGE},
    {"nes", "Nintendo Entertainment System", "nes", ".nes .fds .zip", CARTRIDGE},
    {"gb", "Game Boy", "gb", ".gb .zip", CARTRIDGE},
    {"gbc", "Game Boy Color", "gb", ".gbc .gb .zip", CARTRIDGE},
    {"gba", "Game Boy Advance", "gba", ".gba .zip", CARTRIDGE},
    {"genesis", "Sega Genesis", "Genesis", ".md .gen .bin .smd .zip", CARTRIDGE},
    {"sms", "Master System", "sms", ".sms .zip", CARTRIDGE},
    {"gamegear", "Game Gear", "gg", ".gg .zip", CARTRIDGE},
    {"pce", "TurboGrafx-16", "pce", ".pce .sgx .zip", CARTRIDGE},
    {"atari2600", "Atari 2600", "atari2600", ".a26 .bin .rom .zip", CARTRIDGE},
    {"lynx", "Atari Lynx", "atarilynx", ".lnx .zip", CARTRIDGE},
    {"ngp", "Neo Geo Pocket", "ngp-beetle", ".ngp .ngc .zip", CARTRIDGE},
    {"wswan", "WonderSwan", "wonderswan", ".ws .wsc .zip", CARTRIDGE},
    {"psx", "PlayStation", "psx", ".cue .chd .pbp", DISC_IMAGE},
    {"segacd", "Sega CD", "megacd", ".cue .iso", DISC_IMAGE},
    {"n64", "Nintendo 64", "n64", ".z64 .n64 .v64", NINTENDO64},
    {"fbneo", "Arcade", "fbneo", ".zip", ARCADE_SET},
    {"neogeo", "Neo Geo", "fbneo", ".zip", ARCADE_SET},
};

const Emulator *emulator_for(const char *system)
{
    for (unsigned i = 0; i < XBOX_EMULATOR_COUNT; ++i)
        if (!strcmp(xbox_emulators[i].id, system))
            return &xbox_emulators[i];
    return NULL;
}

bool emulator_file_type(const Emulator *emu, const char *extension)
{
    size_t length = strlen(extension);
    for (const char *allowed = emu->extensions; *allowed;) {
        size_t n = strcspn(allowed, " ");
        if (n == length && !strncasecmp(allowed, extension, n))
            return true;
        allowed += n;
        if (*allowed)
            ++allowed;
    }
    return false;
}

bool emulator_installed(const Emulator *emu)
{
    (void)emu;
    struct stat st;
    return !stat("hdd:/Apps/Salvia/default.xex", &st) && S_ISREG(st.st_mode);
}

bool pcsxbox_v25_installed(void)
{
    return true; // Salvia's bundled PSX core accepts CHD and PBP.
}

bool safe_path(const char *path)
{
    for (const char *part = path, *p = path;; ++p) {
        if (*p == '/' || !*p) {
            if (p == part || *part == '.' || p[-1] == ' ' || p[-1] == '.' ||
                (size_t)(p - part) > 42)
                return false;
            if (!*p)
                return true;
            part = p + 1;
        } else if ((unsigned char)*p < 32 || (unsigned char)*p == 127 ||
                   strchr("\\:*?\"<>|;=", *p))
            return false;
    }
}
