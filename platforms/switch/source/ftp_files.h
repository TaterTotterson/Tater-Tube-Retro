#ifndef TATER_SWITCH_FTP_FILES_H
#define TATER_SWITCH_FTP_FILES_H

#include <stdbool.h>
#include <stdint.h>

enum { FTP_PATH_SIZE = 768 };
typedef struct { bool directory; uint64_t size; } FtpFile;
typedef bool (*FtpListEntry)(void *context, const char *name, FtpFile file);

bool ftp_path(const char *cwd, const char *name, unsigned roots,
              char remote[FTP_PATH_SIZE], char local[FTP_PATH_SIZE]);
bool ftp_stat(const char *path, FtpFile *file);
unsigned ftp_available_roots(void);
bool ftp_list(const char *path, unsigned roots, FtpListEntry entry, void *context);
bool ftp_make_dir(const char *path);
bool ftp_remove_dir(const char *path);
bool ftp_mutable(const char *path);

#endif
