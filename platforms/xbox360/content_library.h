#ifndef TATER_XBOX360_CONTENT_LIBRARY_H
#define TATER_XBOX360_CONTENT_LIBRARY_H

#include "catalog.h"
#include <stdint.h>

// Append installed packages to the current catalog, merging GoD packages
// into server rows by title ID and package filename.
void content_append(Action section, uint32_t mounted);

#endif
