#ifndef TATER_XBOX_REPLACE_H
#define TATER_XBOX_REPLACE_H
#include <stdbool.h>

// Atomically replace a file with a completed file on the same volume.
bool replace_file(const char *source, const char *destination);
#endif
