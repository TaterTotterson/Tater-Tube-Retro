#include "browser.h"
#include "launch.h"
#include "replace.h"

#include <SDL.h>
#include <stdio.h>
#include <string.h>
#ifndef HOST
#include <hal/fileio.h>
#include <xboxkrnl/xboxkrnl.h>
#endif

enum { ABSOLUTE_SIZE = 3 * FTP_PATH_SIZE };

static bool resolve(unsigned roots, const char *path, char local[FTP_PATH_SIZE])
{
    char remote[FTP_PATH_SIZE];
    return *path == '/' && ftp_path("/", path, roots, remote, local) &&
           !strcmp(path, remote);
}

static bool absolute(const char *local, char result[ABSOLUTE_SIZE])
{
    if (!*local)
        return false;
#ifdef HOST
    SDL_strlcpy(result, local, ABSOLUTE_SIZE);
#else
    // D: is the running app's folder. Use its kernel path so aliases compare equal.
    const char *input = local;
    char relative[FTP_PATH_SIZE];
    if (local[0] == 'D') {
        if (XeImageFileName->Length >= ABSOLUTE_SIZE - FTP_PATH_SIZE)
            return false;
        snprintf(relative, sizeof(relative), ".\\%s", local + 3);
        input = relative;
    }
    if (XConvertDOSFilenameToXBOX(input, result))
        return false;
#endif
    size_t length = strlen(result);
    if (length && (result[length - 1] == '/' || result[length - 1] == '\\'))
        result[length - 1] = 0;
    return true;
}

static bool same_or_under(const char *path, const char *parent)
{
    size_t length = strlen(parent);
    return !SDL_strncasecmp(path, parent, length) &&
           (path[length] == 0 || path[length] == '/' || path[length] == '\\');
}

static bool protects_retro(const char *path)
{
#ifdef HOST
    return same_or_under("F/Apps/Renamed Retro/default.xbe", path);
#else
    char current[ABSOLUTE_SIZE];
    if (XeImageFileName->Length >= sizeof(current))
        return true;
    memcpy(current, XeImageFileName->Buffer, XeImageFileName->Length);
    current[XeImageFileName->Length] = 0;
    return same_or_under(current, path);
#endif
}

bool browser_is_xbe(const char *name)
{
    size_t length = strlen(name);
    return length > 4 && !SDL_strcasecmp(name + length - 4, ".xbe");
}

const char *browser_copy_plan(unsigned roots, const char *source, const char *directory,
                              BrowserCopy *copy)
{
    char remote[FTP_PATH_SIZE], source_path[ABSOLUTE_SIZE], target_path[ABSOLUTE_SIZE];
    if (!resolve(roots, source, copy->source) || !strrchr(source + 1, '/') ||
        !ftp_stat(copy->source, &copy->info))
        return "The copied item is no longer available.";
    const char *name = strrchr(source, '/') + 1;
    if (!strcmp(directory, "/"))
        return "Open a drive or folder before pasting.";
    FtpFile folder;
    if (!resolve(roots, directory, copy->destination) ||
        !ftp_stat(copy->destination, &folder) || !folder.directory)
        return "The destination folder is no longer available.";
    if (!ftp_path(directory, name, roots, remote, copy->destination) ||
        !absolute(copy->source, source_path) || !absolute(copy->destination, target_path))
        return "The destination path is too long.";
    if (same_or_under(target_path, source_path))
        return "Choose a different folder for this copy.";
    if (protects_retro(target_path))
        return "This item is part of the running Retro installation.";
    FtpFile existing;
    copy->replace = ftp_stat(copy->destination, &existing);
    if (copy->replace && (existing.directory || copy->info.directory))
        return "That name is already in use. Choose a different folder.";
    return NULL;
}

typedef struct {
    char source[FTP_PATH_SIZE], destination[FTP_PATH_SIZE];
    Progress progress;
    const char *problem;
    bool canceled;
} FileWalk;

static bool append(char path[FTP_PATH_SIZE], const char *name)
{
    size_t length = strlen(path), extra = strlen(name);
    if (!length || length + extra + 1 >= FTP_PATH_SIZE)
        return false;
#ifdef HOST
    path[length++] = '/';
#else
    path[length++] = '\\';
#endif
    memcpy(path + length, name, extra + 1);
    return true;
}

static bool walk_remove(FileWalk *walk, FtpFile item);

static bool remove_child(void *context, const char *name, FtpFile item)
{
    FileWalk *walk = context;
    size_t length = strlen(walk->source);
    bool ok = append(walk->source, name) && walk_remove(walk, item);
    walk->source[length] = 0;
    return ok;
}

static bool walk_remove(FileWalk *walk, FtpFile item)
{
    if (item.directory)
        return ftp_list(walk->source, 0, remove_child, walk) && ftp_remove_dir(walk->source);
    return remove(walk->source) == 0;
}

static bool walk_copy(FileWalk *walk, FtpFile item);

static bool copy_child(void *context, const char *name, FtpFile item)
{
    FileWalk *walk = context;
    size_t from = strlen(walk->source), to = strlen(walk->destination);
    bool ok = append(walk->source, name) && append(walk->destination, name);
    if (ok)
        ok = walk_copy(walk, item);
    else
        walk->problem = "A file path in this folder is too long.";
    walk->source[from] = walk->destination[to] = 0;
    return ok;
}

static bool walk_copy(FileWalk *walk, FtpFile item)
{
    if (walk->progress && !walk->progress(0, item.directory ? 0 : item.size)) {
        walk->canceled = true;
        return false;
    }
    if (item.directory) {
        if (!ftp_make_dir(walk->destination)) {
            walk->problem = "Could not create a folder on the destination drive.";
            return false;
        }
        bool ok = ftp_list(walk->source, 0, copy_child, walk);
        if (!ok && !walk->problem)
            walk->problem = "Could not read the source folder.";
        return ok;
    }

    FILE *input = fopen(walk->source, "rb");
    if (!input) {
        walk->problem = "Could not open a file in the copy.";
        return false;
    }
    FILE *output = fopen(walk->destination, "wb");
    bool ok = output != NULL;
    static unsigned char buffer[65536];
    uint64_t written = 0;
    while (ok && written < item.size) {
        size_t bytes = (size_t)SDL_min(item.size - written, sizeof(buffer));
        ok = fread(buffer, 1, bytes, input) == bytes && fwrite(buffer, 1, bytes, output) == bytes;
        if (ok) {
            written += bytes;
            if (walk->progress && !walk->progress(written, item.size))
                walk->canceled = true;
        }
        if (walk->canceled)
            ok = false;
    }
    ok = ok && fgetc(input) == EOF && !ferror(input);
    fclose(input);
    ok = output && !fclose(output) && ok;
    if (!ok)
        walk->problem = "Could not read or write a file. Check the drive and free space.";
    return ok;
}

const char *browser_copy(const BrowserCopy *copy, Progress progress)
{
    FileWalk walk = {.progress = progress};
    SDL_strlcpy(walk.source, copy->source, sizeof(walk.source));
    size_t directory = strlen(copy->destination);
    while (directory && copy->destination[directory - 1] != '/' &&
           copy->destination[directory - 1] != '\\')
        --directory;
    FtpFile temporary;
    for (unsigned attempt = 0; ; ++attempt) {
        int length = snprintf(walk.destination, sizeof(walk.destination), "%.*s.tater-copy-%08x-%02x.tmp",
                              (int)directory, copy->destination, (unsigned)SDL_GetTicks(), attempt);
        if (length < 0 || length >= FTP_PATH_SIZE || attempt == 32)
            return "Could not create a temporary copy in this folder.";
        if (!ftp_stat(walk.destination, &temporary))
            break;
    }
    bool ok = walk_copy(&walk, copy->info);
    if (ok) {
        ok = copy->replace ? replace_file(walk.destination, copy->destination)
                           : !ftp_stat(copy->destination, &temporary) &&
                                 rename(walk.destination, copy->destination) == 0;
        if (!ok)
            walk.problem = "Could not move the completed copy into place.";
    }
    if (ok)
        return NULL;
    if (ftp_stat(walk.destination, &temporary)) {
        SDL_strlcpy(walk.source, walk.destination, sizeof(walk.source));
        if (!walk_remove(&walk, temporary))
            return "Copy stopped. A temporary copy remains in this folder.";
    }
    return walk.canceled ? "Copy canceled." : walk.problem;
}

const char *browser_delete(unsigned roots, const char *path)
{
    FileWalk walk = {0};
    char target[ABSOLUTE_SIZE];
    FtpFile item;
    if (!resolve(roots, path, walk.source) || !strrchr(path + 1, '/') ||
        !ftp_stat(walk.source, &item) || !absolute(walk.source, target))
        return "This item could not be found.";
    if (protects_retro(target))
        return "This item is part of the running Retro installation.";
    if (!walk_remove(&walk, item))
        return item.directory ? "Delete stopped. Some contents may have been removed."
                              : "Could not delete this file.";
    return NULL;
}

const char *browser_launch(unsigned roots, const char *path)
{
    char local[FTP_PATH_SIZE], target[ABSOLUTE_SIZE];
    if (!browser_is_xbe(path) || !resolve(roots, path, local) || !absolute(local, target))
        return "Choose an Xbox executable (.xbe).";
    return launch_xbe(local, target);
}
