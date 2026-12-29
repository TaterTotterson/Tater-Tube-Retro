#ifndef HOST
#include "ota_launch.h"

#include <bearssl.h>
#include <stdio.h>
#include <string.h>

bool xbox_update_fingerprint(const char *path, uint32_t *size, unsigned char digest[32])
{
    FILE *file = fopen(path, "rb");
    if (!file)
        return false;
    if (fseek(file, 0, SEEK_END)) {
        fclose(file);
        return false;
    }
    long length = ftell(file);
    if (length < XBOX_UPDATE_MIN || length > XBOX_UPDATE_LIMIT || fseek(file, 0, SEEK_SET)) {
        fclose(file);
        return false;
    }
    static unsigned char data[XBOX_UPDATE_MIN];
    br_sha256_context sha;
    br_sha256_init(&sha);
    size_t total = 0;
    while (total < (size_t)length) {
        size_t want = (size_t)length - total < sizeof(data) ?
                      (size_t)length - total : sizeof(data);
        size_t bytes = fread(data, 1, want, file);
        if (bytes != want || (!total && memcmp(data, "XBEH", 4))) {
            fclose(file);
            return false;
        }
        br_sha256_update(&sha, data, bytes);
        total += bytes;
    }
    fclose(file);
    *size = (uint32_t)total;
    br_sha256_out(&sha, digest);
    return true;
}

bool xbox_update_payload(const char *path, uint32_t size, const unsigned char digest[32])
{
    uint32_t actual_size;
    unsigned char actual[32];
    return size >= XBOX_UPDATE_MIN && size <= XBOX_UPDATE_LIMIT &&
           xbox_update_fingerprint(path, &actual_size, actual) && actual_size == size &&
           !memcmp(actual, digest, sizeof(actual));
}

bool xbox_update_target(const char *name)
{
    size_t length = strlen(name);
    if (length < 5 || length > 42 || strpbrk(name, "/\\:\"<>|?*\r\n") || *name == '.')
        return false;
    char lower[43];
    for (size_t i = 0; i <= length; ++i) {
        char c = name[i];
        lower[i] = c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
    }
    return !strcmp(lower + length - 4, ".xbe") && strcmp(lower, XBOX_UPDATE_HELPER) &&
           strcmp(lower, XBOX_UPDATE_PENDING) && strcmp(lower, XBOX_UPDATE_BACKUP) &&
           strcmp(lower, XBOX_TEST_BUILD);
}
#endif
