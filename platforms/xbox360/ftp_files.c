#include "ftp_files.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static const struct { const char *name, *path; } shares[] = {
    {"Retro", "game:/"}, {"Hdd1", "hdd:/"}, {"Usb0", "usb0:/"},
    {"Usb1", "usb1:/"}, {"Usb2", "usb2:/"},
};

static bool component(const char *name, size_t length)
{
    if (!length || length > 42 || name[length - 1] == ' ' || name[length - 1] == '.' ||
        (length >= 11 && !strncasecmp(name, ".tater-ftp-", 11)))
        return false;
    for (size_t i = 0; i < length; ++i)
        if ((unsigned char)name[i] < 32 || name[i] == 127 || strchr("\"<>|?*:+;,=[]\\", name[i]))
            return false;
    return true;
}

bool ftp_path(const char *cwd, const char *name, unsigned roots,
              char remote[FTP_PATH_SIZE], char local[FTP_PATH_SIZE])
{
    size_t used = strlen(*name == '/' ? "/" : cwd);
    if (used >= FTP_PATH_SIZE)
        return false;
    memcpy(remote, *name == '/' ? "/" : cwd, used + 1);
    while (*name) {
        if (*name == '/') { ++name; continue; }
        size_t length = strcspn(name, "/");
        if (length == 1 && *name == '.') {
            // Stay in the current folder.
        } else if (length == 2 && !strncmp(name, "..", 2)) {
            char *parent = strrchr(remote, '/');
            used = parent == remote ? 1u : (size_t)(parent - remote);
            remote[used] = '\0';
        } else {
            if (!component(name, length) || used + length + 1 >= FTP_PATH_SIZE)
                return false;
            if (used > 1)
                remote[used++] = '/';
            memcpy(remote + used, name, length);
            used += length;
            remote[used] = '\0';
        }
        name += length;
    }
    local[0] = '\0';
    if (used == 1)
        return true;
    const char *tail = strchr(remote + 1, '/');
    size_t share_length = tail ? (size_t)(tail - remote - 1) : used - 1;
    for (unsigned i = 0; i < sizeof(shares) / sizeof(shares[0]); ++i) {
        if (!(roots & (1u << i)) || strlen(shares[i].name) != share_length ||
            strncasecmp(remote + 1, shares[i].name, share_length))
            continue;
        memcpy(remote + 1, shares[i].name, share_length);
        int length = snprintf(local, FTP_PATH_SIZE, "%s%s", shares[i].path, tail ? tail + 1 : "");
        return length >= 0 && length < FTP_PATH_SIZE;
    }
    return false;
}

bool ftp_stat(const char *path, FtpFile *file)
{
    *file = (FtpFile){.directory = true};
    if (!*path)
        return true;
    struct stat info;
    if (stat(path, &info) || (!S_ISDIR(info.st_mode) && !S_ISREG(info.st_mode)))
        return false;
    file->directory = S_ISDIR(info.st_mode);
    file->size = (uint64_t)info.st_size;
    return true;
}

unsigned ftp_available_roots(void)
{
    unsigned roots = 0;
    for (unsigned i = 0; i < sizeof(shares) / sizeof(shares[0]); ++i) {
        FtpFile file;
        if (ftp_stat(shares[i].path, &file) && file.directory)
            roots |= 1u << i;
    }
    return roots;
}

bool ftp_list(const char *path, unsigned roots, FtpListEntry entry, void *context)
{
    if (!*path) {
        for (unsigned i = 0; i < sizeof(shares) / sizeof(shares[0]); ++i)
            if ((roots & (1u << i)) && !entry(context, shares[i].name, (FtpFile){.directory = true}))
                return false;
        return true;
    }
    DIR *directory = opendir(path);
    if (!directory)
        return false;
    bool ok = true;
    struct dirent *item;
    while (ok && (item = readdir(directory))) {
        size_t length = strlen(item->d_name);
        if (!component(item->d_name, length))
            continue;
        char local[FTP_PATH_SIZE];
        int size = snprintf(local, sizeof(local), "%s%s%s", path,
                            path[strlen(path) - 1] == '/' ? "" : "/", item->d_name);
        FtpFile file;
        if (size > 0 && size < FTP_PATH_SIZE && ftp_stat(local, &file))
            ok = entry(context, item->d_name, file);
    }
    closedir(directory);
    return ok;
}

bool ftp_make_dir(const char *path) { return !mkdir(path, 0700); }
bool ftp_remove_dir(const char *path) { return !rmdir(path); }
