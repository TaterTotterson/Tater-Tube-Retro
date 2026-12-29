#include "file_ops.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { FILE_PATH_LIMIT = 2048, FILE_DEPTH_LIMIT = 24 };

bool file_folder(const char *path)
{
    struct stat info;
    return !stat(path, &info) && S_ISDIR(info.st_mode);
}

static bool child(char dest[FILE_PATH_LIMIT], const char *folder, const char *name)
{
    if (!*name || !strcmp(name, ".") || !strcmp(name, "..") || strpbrk(name, ":/\\"))
        return false;
    int length = snprintf(dest, FILE_PATH_LIMIT, "%s%s%s", folder,
                          folder[strlen(folder) - 1] == '/' ? "" : "/", name);
    return length > 0 && length < FILE_PATH_LIMIT;
}

static bool delete_node(const char *path, unsigned depth)
{
    if (depth > FILE_DEPTH_LIMIT)
        return false;
    struct stat info;
    if (stat(path, &info))
        return false;
    if (!S_ISDIR(info.st_mode))
        return S_ISREG(info.st_mode) && !remove(path);
    DIR *directory = opendir(path);
    if (!directory)
        return false;
    bool ok = true;
    struct dirent *entry;
    while (ok && (entry = readdir(directory))) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
            continue;
        char path_child[FILE_PATH_LIMIT];
        ok = child(path_child, path, entry->d_name) && delete_node(path_child, depth + 1);
    }
    closedir(directory);
    return ok && !rmdir(path);
}

static bool copy_node(const char *source, const char *dest, unsigned depth)
{
    if (depth > FILE_DEPTH_LIMIT)
        return false;
    struct stat info, existing;
    if (stat(source, &info) || !stat(dest, &existing))
        return false;
    if (S_ISDIR(info.st_mode)) {
        if (mkdir(dest, 0700))
            return false;
        DIR *directory = opendir(source);
        bool ok = directory != NULL;
        struct dirent *entry;
        while (ok && (entry = readdir(directory))) {
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
                continue;
            char from[FILE_PATH_LIMIT], to[FILE_PATH_LIMIT];
            ok = child(from, source, entry->d_name) && child(to, dest, entry->d_name) &&
                 copy_node(from, to, depth + 1);
        }
        if (directory)
            closedir(directory);
        if (!ok)
            delete_node(dest, depth);
        return ok;
    }
    if (!S_ISREG(info.st_mode))
        return false;
    FILE *input = fopen(source, "rb");
    if (!input)
        return false;
    char staging[FILE_PATH_LIMIT];
    int length = snprintf(staging, sizeof(staging), "%s.tater-copy.part", dest);
    FILE *output = length > 0 && length < FILE_PATH_LIMIT && stat(staging, &existing)
                   ? fopen(staging, "wb") : NULL;
    bool ok = output != NULL;
    char buffer[65536];
    while (ok) {
        size_t read = fread(buffer, 1, sizeof(buffer), input);
        if (read && fwrite(buffer, 1, read, output) != read)
            ok = false;
        if (read < sizeof(buffer)) {
            if (ferror(input))
                ok = false;
            break;
        }
    }
    fclose(input);
    if (output && fclose(output))
        ok = false;
    if (ok && rename(staging, dest))
        ok = false;
    if (!ok && output)
        remove(staging);
    return ok;
}

const char *file_copy_into(const char *source, const char *folder)
{
    const char *name = strrchr(source, '/');
    if (!name || !name[1] || !file_folder(folder))
        return "Choose a file and destination folder.";
    char dest[FILE_PATH_LIMIT];
    if (!child(dest, folder, name + 1))
        return "The destination path is too long.";
    struct stat source_info, folder_info, exists;
    if (stat(source, &source_info) || stat(folder, &folder_info))
        return "The source or destination is unavailable.";
    if (S_ISDIR(source_info.st_mode) && source_info.st_dev == folder_info.st_dev &&
        source_info.st_ino == folder_info.st_ino)
        return "A folder cannot be copied into itself.";
    if (!stat(dest, &exists))
        return "A file or folder with that name already exists here.";
    if (S_ISDIR(source_info.st_mode) && !strncmp(folder, source, strlen(source)) &&
        (folder[strlen(source)] == '/' || !folder[strlen(source)]))
        return "A folder cannot be copied into itself.";
    return copy_node(source, dest, 0) ? NULL : "Copy failed. Check the drive and free space.";
}

const char *file_delete_path(const char *path)
{
    const char *name = strrchr(path, '/');
    if (!name || !name[1])
        return "A drive root cannot be deleted.";
    return delete_node(path, 0) ? NULL : "Delete failed. Check the drive or file permissions.";
}
