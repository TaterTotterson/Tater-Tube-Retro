#ifndef TATER_XBOX360_SALVIA_H
#define TATER_XBOX360_SALVIA_H

#include "client.h"

bool salvia_available(void);
const char *salvia_executable(void);
const char *salvia_core_for_system(unsigned system);
bool salvia_cached(const Download *rom, unsigned system);
void salvia_mark_played(const char *launch_data);
const char *salvia_prepare(const Server *server, Response *response, const Download *rom,
                           unsigned system, Progress progress, char launch_data[512]);

#endif
