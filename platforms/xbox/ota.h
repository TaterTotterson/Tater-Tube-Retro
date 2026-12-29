#ifndef TATER_XBOX_OTA_H
#define TATER_XBOX_OTA_H

#include "http.h"
#include "ota_launch.h"

#ifdef HOST
#define XBOX_APP_VERSION "0.0.0"
#else
#include "xbox_version.h"
#endif

typedef struct {
    char version[24];
    unsigned bytes;
    unsigned char digest[32];
} XboxUpdate;

bool xbox_update_manifest(const char *json, size_t length, XboxUpdate *update);
bool xbox_update_newer(const char *candidate, const char *installed);
const char *xbox_check_update(XboxUpdate *update, Progress progress);
const char *xbox_install_update(const XboxUpdate *update, Progress progress);
const char *xbox_read_test_manifest(XboxUpdate *update);
const char *xbox_install_local_update(bool restore);
#endif
