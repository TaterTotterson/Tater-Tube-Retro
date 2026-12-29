#ifndef TATER_XBOX360_OTA_H
#define TATER_XBOX360_OTA_H

#include "http.h"

typedef struct {
    char version[24];
    unsigned bytes;
    unsigned char digest[32];
    unsigned plugin_bytes;
    unsigned char plugin_digest[32];
} Xbox360Update;

bool xbox360_update_manifest(const char *json, size_t length, Xbox360Update *update);
bool xbox360_update_newer(const char *candidate, const char *installed);
const char *xbox360_check_update(Xbox360Update *update, Progress progress);
const char *xbox360_download_update(const Xbox360Update *update, Progress progress);

#endif
