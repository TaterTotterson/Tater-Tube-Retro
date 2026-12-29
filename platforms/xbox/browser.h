#ifndef TATER_XBOX_BROWSER_H
#define TATER_XBOX_BROWSER_H

#include "ftp_files.h"
#include "http.h"

typedef struct {
    char source[FTP_PATH_SIZE], destination[FTP_PATH_SIZE];
    FtpFile info;
    bool replace;
} BrowserCopy;

bool browser_is_xbe(const char *name);
const char *browser_copy_plan(unsigned roots, const char *source, const char *directory,
                              BrowserCopy *copy);
const char *browser_copy(const BrowserCopy *copy, Progress progress);
const char *browser_delete(unsigned roots, const char *path);
const char *browser_launch(unsigned roots, const char *path);

#endif
