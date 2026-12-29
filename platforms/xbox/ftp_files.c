#ifdef HOST
#define _POSIX_C_SOURCE 200809L
#endif

#include "ftp_files.h"
#include "launch.h"
#include "storage.h"

#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef HOST
#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <windows.h>
#endif

static bool valid_component(const char *name, size_t length)
{
    if (!length || length > 42 || name[length - 1] == ' ' || name[length - 1] == '.' ||
        (length >= 11 && !SDL_strncasecmp(name, ".tater-ftp-", 11)))
        return false;
    for (size_t i = 0; i < length; ++i)
        if ((unsigned char)name[i] < 32 || name[i] == 127 || strchr("\"<>|?*:+;,=[]\\", name[i]))
            return false;
    return true;
}

bool ftp_path(const char *cwd, const char *name, unsigned roots,
              char remote[FTP_PATH_SIZE], char local[FTP_PATH_SIZE])
{
    SDL_strlcpy(remote, *name == '/' ? "/" : cwd, FTP_PATH_SIZE);
    size_t used = strlen(remote);
    while (*name) {
        if (*name == '/') {
            name++;
            continue;
        }
        size_t length = strcspn(name, "/");
        if (length == 1 && *name == '.') {
            // The current directory.
        } else if (length == 2 && !strncmp(name, "..", 2)) {
            char *parent = strrchr(remote, '/');
            used = parent == remote ? 1u : (size_t)(parent - remote);
            remote[used] = 0;
        } else {
            if (!valid_component(name, length) || used + length + 1 >= FTP_PATH_SIZE - 1)
                return false;
            if (used > 1)
                remote[used++] = '/';
            memcpy(remote + used, name, length);
            used += length;
            remote[used] = 0;
        }
        name += length;
    }
    local[0] = 0;
    if (used == 1)
        return true;
    if (!SDL_strncasecmp(remote + 1, "Retro", 5) && (used == 6 || remote[6] == '/')) {
        if (!(roots & FTP_RETRO_ROOT))
            return false;
        memcpy(remote + 1, "Retro", 5);
        const char *tail = used > 6 ? remote + 7 : "";
#ifdef HOST
        const char *install = "F/Apps/Renamed Retro/";
#else
        // The Xbox maps D: to the directory of the running executable.
        const char *install = APP_FILE("");
#endif
        int length = snprintf(local, FTP_PATH_SIZE, "%s%s", install, tail);
        if (length < 0 || (size_t)length >= FTP_PATH_SIZE)
            return false;
    } else {
        char drive = (char)SDL_toupper(remote[1]);
        if (drive < 'E' || drive > 'G' || (remote[2] && remote[2] != '/') ||
            !(roots & (1u << (drive - 'E'))))
            return false;
        remote[1] = drive;
#ifdef HOST
        SDL_strlcpy(local, remote + 1, FTP_PATH_SIZE);
#else
        snprintf(local, FTP_PATH_SIZE, "%c:\\%s", drive, used > 2 ? remote + 3 : "");
#endif
    }
#ifdef HOST
    // FATX has no filesystem symlinks. Keep host fixtures inside their drives too.
    for (char *next = local; next; next = strchr(next + 1, '/')) {
        char keep = *next;
        if (next != local)
            *next = 0;
        struct stat status;
        bool link = !lstat(local, &status) && S_ISLNK(status.st_mode);
        *next = keep;
        if (link)
            return false;
    }
#else
    for (char *p = local + 3; *p; ++p)
        if (*p == '/')
            *p = '\\';
#endif
    return true;
}

bool ftp_stat(const char *path, FtpFile *file)
{
    *file = (FtpFile){.directory = true};
    if (!*path)
        return true;
#ifdef HOST
    struct stat status;
    if (lstat(path, &status) || (!S_ISDIR(status.st_mode) && !S_ISREG(status.st_mode)))
        return false;
    file->directory = S_ISDIR(status.st_mode);
    file->size = (uint64_t)status.st_size;
#else
    WIN32_FILE_ATTRIBUTE_DATA status;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &status))
        return false;
    file->directory = !!(status.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    file->size = (uint64_t)status.nFileSizeHigh << 32 | status.nFileSizeLow;
#endif
    return true;
}

unsigned ftp_available_roots(void)
{
    unsigned roots = 0;
    char remote[FTP_PATH_SIZE], local[FTP_PATH_SIZE];
    FtpFile root;
    if (ftp_path("/", "Retro", FTP_RETRO_ROOT, remote, local) && ftp_stat(local, &root) &&
        root.directory)
        roots |= FTP_RETRO_ROOT;
    for (char drive = 'E'; drive <= 'G'; ++drive) {
        if (!mount_game_drive(drive))
            continue;
        unsigned bit = 1u << (drive - 'E');
        char name[] = {'/', drive, 0};
        if (ftp_path("/", name, bit, remote, local) && ftp_stat(local, &root) && root.directory)
            roots |= bit;
    }
    return roots;
}

bool ftp_list(const char *path, unsigned roots, FtpListEntry entry, void *context)
{
    if (!*path) {
        for (char drive = 'E'; drive <= 'G'; ++drive) {
            char name[] = {drive, 0};
            if ((roots & (1u << (drive - 'E'))) &&
                !entry(context, name, (FtpFile){.directory = true}))
                return false;
        }
        return !(roots & FTP_RETRO_ROOT) ||
               entry(context, "Retro", (FtpFile){.directory = true});
    }

    bool ok = true;
#ifdef HOST
    DIR *directory = opendir(path);
    if (!directory)
        return false;
    while (ok) {
        errno = 0;
        struct dirent *item = readdir(directory);
        if (!item) {
            ok = !errno;
            break;
        }
        char local[FTP_PATH_SIZE + 44];
        if (!valid_component(item->d_name, strlen(item->d_name)))
            continue;
        snprintf(local, sizeof(local), "%s/%s", path, item->d_name);
        FtpFile file;
        if (ftp_stat(local, &file))
            ok = entry(context, item->d_name, file);
    }
    closedir(directory);
#else
    // The file browser can walk the whole tree on the Xbox's small main stack.
    struct {
        char pattern[FTP_PATH_SIZE + 3];
        WIN32_FIND_DATAA item;
    } *search = malloc(sizeof(*search));
    if (!search)
        return false;
    snprintf(search->pattern, sizeof(search->pattern), "%s%s*", path,
             path[strlen(path) - 1] == '\\' ? "" : "\\");
    HANDLE search_handle = FindFirstFileA(search->pattern, &search->item);
    if (search_handle == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        free(search);
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_NO_MORE_FILES;
    }
    WIN32_FIND_DATAA *item = &search->item;
    do {
        if (valid_component(item->cFileName, strlen(item->cFileName))) {
            FtpFile file = {
                .directory = !!(item->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY),
                .size = (uint64_t)item->nFileSizeHigh << 32 | item->nFileSizeLow,
            };
            ok = entry(context, item->cFileName, file);
        }
    } while (ok && FindNextFileA(search_handle, item));
    if (ok)
        ok = GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(search_handle);
    free(search);
#endif
    return ok;
}

bool ftp_make_dir(const char *path)
{
#ifdef HOST
    return !mkdir(path, 0700);
#else
    return !!CreateDirectoryA(path, NULL);
#endif
}

bool ftp_remove_dir(const char *path)
{
#ifdef HOST
    return !rmdir(path);
#else
    return !!RemoveDirectoryA(path);
#endif
}
