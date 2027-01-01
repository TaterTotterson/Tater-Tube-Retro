#ifndef TATER_XBOX_FILE_AGE_H
#define TATER_XBOX_FILE_AGE_H

#include <stdbool.h>
#include <stdint.h>
#ifdef HOST
#include <sys/stat.h>
#include <utime.h>
static bool xbox_file_info(const char *path, uint64_t *size, uint64_t *age)
{
    struct stat st;
    if (stat(path, &st) || !S_ISREG(st.st_mode) || st.st_size < 0) return false;
    *size = (uint64_t)st.st_size;
    *age = st.st_mtime > 0 ? (uint64_t)st.st_mtime : 0;
    return true;
}
static void xbox_file_touch(const char *path) { (void)utime(path, NULL); }
#else
#include <windows.h>
static bool xbox_file_info(const char *path, uint64_t *size, uint64_t *age)
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &data) ||
        (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    *size = ((uint64_t)data.nFileSizeHigh << 32) | data.nFileSizeLow;
    uint64_t ticks = ((uint64_t)data.ftLastWriteTime.dwHighDateTime << 32) |
                     data.ftLastWriteTime.dwLowDateTime;
    *age = ticks > 116444736000000000ULL ?
           (ticks - 116444736000000000ULL) / 10000000ULL : 0;
    return true;
}
static void xbox_file_touch(const char *path)
{
    HANDLE file = CreateFileA(path, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    (void)SetFileTime(file, NULL, NULL, &now);
    CloseHandle(file);
}
#endif
#endif
