#ifndef TATER_XBOX360_GOD_H
#define TATER_XBOX360_GOD_H

#include "client.h"

typedef struct Xbox360Install Xbox360Install;

typedef bool (*GameProgress)(uint64_t received, uint64_t total);

enum { GOD_PACKAGE_PATH_SIZE = 192 };

uint32_t god_mounted_drives(void);
bool god_package_installed(const Xbox360Install *install, uint32_t mounted);
bool god_check_install(const Server *server, Response *response, const char *id,
                       Progress connecting, bool *installed);

// On success, package receives the final GoD header path.
const char *god_install(const Server *server, Response *response, const char *id,
                        bool play_existing, Progress connecting, GameProgress progress, const char **destination,
                        char package[GOD_PACKAGE_PATH_SIZE]);

uint32_t god_launch(const char *package);
bool god_make_offline_space(uint64_t bytes);

#endif
