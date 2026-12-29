#ifndef TATER_XBOX_OTA_LAUNCH_H
#define TATER_XBOX_OTA_LAUNCH_H

#include <stdbool.h>
#include <stdint.h>

#define XBOX_UPDATE_HELPER "retro-update.xbe"
#define XBOX_UPDATE_PENDING "retro-next.xbe"
#define XBOX_UPDATE_BACKUP "retro-prev.xbe"
#define XBOX_TEST_BUILD "retro-test.xbe"
#define XBOX_TEST_MANIFEST "retro-test.json"
#define XBOX_UPDATE_MARKER UINT32_C(0x31525454)

enum { XBOX_UPDATE_MIN = 8192, XBOX_UPDATE_LIMIT = 16 * 1024 * 1024 };

typedef struct {
    uint32_t marker;
    uint32_t bytes;
    unsigned char digest[32];
    char target[43];
    char reserved[2989];
} UpdateLaunch;
_Static_assert(sizeof(UpdateLaunch) == 3072, "Xbox launch data size");

bool xbox_update_payload(const char *path, uint32_t size, const unsigned char digest[32]);
bool xbox_update_fingerprint(const char *path, uint32_t *size, unsigned char digest[32]);
bool xbox_update_target(const char *name);
#endif
