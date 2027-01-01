#ifndef TATER_XBOX_INSTALL_H
#define TATER_XBOX_INSTALL_H

#include "http.h"

typedef struct {
    char id[65], version[80];
} XboxGame;

typedef bool (*InstallProgress)(uint64_t received, uint64_t total);

typedef struct {
    char drive;
    uint64_t bytes, last_played;
    unsigned index;
    bool paused;
} XboxInstallCandidate;

enum { XBOX_ROM_INDEX_FLAG = 1u << 31, XBOX_DISC_INDEX_FLAG = 1u << 30,
       XBOX_ARCADE_INDEX_FLAG = 1u << 29, XBOX_ROM_CANDIDATE_LIMIT = 48 };
unsigned xbox_rom_candidates(XboxInstallCandidate out[XBOX_ROM_CANDIDATE_LIMIT], char drive,
                             uint64_t cluster);
bool xbox_rom_remove(unsigned index);
void xbox_rom_played(const char *relative);

bool xbox_install_path_valid(const char *path);
bool xbox_install_version_valid(const char *version);
char xbox_install_drive(const uint64_t available[3], const uint64_t required[3],
                        XboxInstallCandidate *candidates, unsigned count, unsigned *through);
void add_xbox_game(const XboxGame *game, const char *title, const char *detail, const char *cover);
void scan_xbox_cache(void);
bool xbox_cached_game(const XboxGame *game, char path[256]);
bool xbox_make_offline_space(uint64_t bytes);
const char *install_xbox_game(const XboxGame *game, const char *title, Response *response, char path[256],
                             Progress connecting, InstallProgress progress);

#endif
