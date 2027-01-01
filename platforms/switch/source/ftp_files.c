#include "ftp_files.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef TATER_FTP_ROOT
#define TATER_FTP_ROOT "sdmc:/switch/tater-tube-retro/"
#endif
#ifndef TATER_FTP_SD_ROOT
#define TATER_FTP_SD_ROOT "sdmc:/"
#endif

static int ftp_safe_stat(const char *path, struct stat *info)
{
#ifdef __SWITCH__
    // The Switch SD filesystem has no symlinks; fsdev's stat is the supported
    // path query there. Host tests use lstat to catch link escapes.
    return stat(path, info);
#else
    return lstat(path, info);
#endif
}

static const struct { const char *name, *path; } shares[] = {
    {"SD", TATER_FTP_SD_ROOT},
    {"Retro", TATER_FTP_ROOT},
};

static bool in_retro_folder(const char *path)
{
    const size_t length = strlen(TATER_FTP_ROOT);
    return !strncasecmp(path, TATER_FTP_ROOT, length);
}

static bool private_file(const char *path)
{
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    return in_retro_folder(path) &&
           (!strcasecmp(name, "pairing.txt") || !strcasecmp(name, "options.txt") ||
            !strcasecmp(name, "install-pending.txt") || !strcasecmp(name, "install-pending.txt.part"));
}

bool ftp_mutable(const char *path)
{
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    return *name && !private_file(path) &&
           strcasecmp(name, "tater-tube-retro-switch.nro") &&
           strcasecmp(name, "tater-tube-retro-switch-backup.nro") &&
           strcasecmp(name, "tater-tube-retro-switch-backup.nro.bak") &&
           strncasecmp(name, "tater-tube-retro-switch-older-", 30) &&
           strcasecmp(name, "tater-tube-retro-switch-replaced.nro") &&
           strcasecmp(name, "tater-tube-retro-switch-replaced.nro.bak");
}

static bool component(const char *name, size_t length)
{
    if (!length || length > 240 || name[length - 1] == ' ' || name[length - 1] == '.' ||
        (length >= 11 && !strncasecmp(name, ".tater-ftp-", 11)))
        return false;
    for (size_t i = 0; i < length; ++i)
        if ((unsigned char)name[i] < 32 || name[i] == 127 || strchr("\"<>|?*:+\\", name[i]))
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
        if (length < 0 || length >= FTP_PATH_SIZE)
            return false;
        // Existing links under Retro must not turn a virtual FTP path into an
        // SD path outside the app folder.
        if (tail) {
            char probe[FTP_PATH_SIZE];
            size_t probe_len = strlen(shares[i].path);
            memcpy(probe, shares[i].path, probe_len + 1);
            const char *segment = tail + 1;
            while (*segment) {
                size_t part = strcspn(segment, "/");
                if (probe_len + part + 2 >= sizeof(probe)) return false;
                memcpy(probe + probe_len, segment, part);
                probe_len += part;
                probe[probe_len] = '\0';
                struct stat info;
                if (!ftp_safe_stat(probe, &info) && S_ISLNK(info.st_mode)) return false;
                if (!segment[part]) break;
                probe[probe_len++] = '/';
                probe[probe_len] = '\0';
                segment += part + 1;
            }
        }
        return true;
    }
    return false;
}

bool ftp_stat(const char *path, FtpFile *file)
{
    *file = (FtpFile){.directory = true};
    if (!*path)
        return true;
    if (private_file(path))
        return false;
    struct stat info;
    if (ftp_safe_stat(path, &info) || (!S_ISDIR(info.st_mode) && !S_ISREG(info.st_mode)))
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
