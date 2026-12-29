#ifndef TATER_XBOX360_ARCADE_INSTALL_H
#define TATER_XBOX360_ARCADE_INSTALL_H

#include "god.h"

// On success, package receives the installed Arcade STFS path. The caller
// launches it with the normal Xbox 360 content launcher.
const char *arcade_install(const Server *server, Response *response, const char *id,
                           bool play_existing, Progress connecting, GameProgress progress,
                           const char **destination, char package[GOD_PACKAGE_PATH_SIZE]);

#endif
