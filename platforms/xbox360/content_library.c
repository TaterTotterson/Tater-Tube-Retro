#include "content_library.h"
#include "god_storage.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

enum { HEADER_SIZE = 0x511, PACKAGE_PATH = 192 };

static bool hex8(const char *s)
{
    return strlen(s) == 8 && strspn(s, "0123456789abcdefABCDEF") == 8;
}

static bool regular(const char *path)
{
    struct stat st;
    return !stat(path, &st) && S_ISREG(st.st_mode);
}

static bool directory(const char *path)
{
    struct stat st;
    return !stat(path, &st) && S_ISDIR(st.st_mode);
}

static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void display_name(const unsigned char *header, char title[160])
{
    size_t used = 0;
    for (size_t i = 0x411; i + 1 < HEADER_SIZE && used + 4 < 160; i += 2) {
        unsigned code = (unsigned)header[i] << 8 | header[i + 1];
        if (!code)
            break;
        if (code < 32 || (code >= 0xd800 && code <= 0xdfff))
            code = ' ';
        if (code < 0x80)
            title[used++] = (char)code;
        else if (code < 0x800) {
            title[used++] = (char)(0xc0 | code >> 6);
            title[used++] = (char)(0x80 | (code & 63));
        } else {
            title[used++] = (char)(0xe0 | code >> 12);
            title[used++] = (char)(0x80 | ((code >> 6) & 63));
            title[used++] = (char)(0x80 | (code & 63));
        }
    }
    title[used] = 0;
}

static bool package_info(const char *path, const char *title_id, uint32_t type, char title[160])
{
    unsigned char header[HEADER_SIZE];
    FILE *file = fopen(path, "rb");
    if (!file)
        return false;
    bool complete = fread(header, 1, sizeof(header), file) == sizeof(header);
    fclose(file);
    if (!complete || (memcmp(header, "LIVE", 4) && memcmp(header, "CON ", 4) &&
                      memcmp(header, "PIRS", 4)) || be32(header + 0x344) != type)
        return false;
    char actual[9];
    snprintf(actual, sizeof(actual), "%08X", be32(header + 0x360));
    if (strcasecmp(actual, title_id))
        return false;
    display_name(header, title);
    if (!*title)
        snprintf(title, 160, "%s", title_id);
    return true;
}

static bool merge_server(Action section, const char *title_id, const char *filename, const char *path)
{
    for (int i = 0; i < count; ++i) {
        Row *row = &rows[i];
        const Xbox360Install *install = row->xbox360_install;
        if (row->action != (section == XBOX360_ARCADE ? XBOX360_ARCADE_INSTALL : XBOX360_INSTALL) || !install ||
            strcasecmp(install->title, title_id) || strcasecmp(install->header, filename))
            continue;
        const char *stored = catalog_store(path);
        if (!stored)
            return false;
        row->local_package = stored;
        row->installed = row->install_checked = true;
        return true;
    }
    return false;
}

static bool already_listed(const char *path)
{
    const char *key = strstr(path, GOD_CONTENT "/");
    if (!key)
        return false;
    for (int i = 0; i < count; ++i) {
        if (rows[i].action != XBOX360_LOCAL)
            continue;
        const char *existing = strstr(rows[i].link, GOD_CONTENT "/");
        if (existing && !strcasecmp(existing, key))
            return true;
    }
    return false;
}

static void scan_type(const GodDrive *drive, Action section, const char *title_id,
                      const char *type_dir, uint32_t type)
{
    char folder[PACKAGE_PATH];
    int n = snprintf(folder, sizeof(folder), "%s" GOD_CONTENT "/%s/%s", drive->root,
                     title_id, type_dir);
    if (n < 0 || (size_t)n >= sizeof(folder))
        return;
    DIR *dir = opendir(folder);
    if (!dir)
        return;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (entry->d_name[0] == '.' ||
            (section == XBOX360_LIST && strlen(entry->d_name) > 37))
            continue;
        char path[PACKAGE_PATH], title[160];
        n = snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name);
        if (n < 0 || (size_t)n >= sizeof(path) || !regular(path) ||
            !package_info(path, title_id, type, title))
            continue;
        if (section == XBOX360_LIST) {
            char data[PACKAGE_PATH + sizeof(".data")];
            snprintf(data, sizeof(data), "%s.data", path);
            if (!directory(data))
                continue;
        }
        if ((section == XBOX360_LIST || section == XBOX360_ARCADE) &&
            merge_server(section, title_id, entry->d_name, path))
            continue;
        if (already_listed(path))
            continue;
        Row *row = add(XBOX360_LOCAL, title, path,
                       section == XBOX360_ARCADE ? "Installed Arcade game" :
                       section == XBOX360_INDIE ? "Installed Indie game" : "Installed Xbox 360 game", "");
        if (row) {
            row->number = section;
            row->installed = row->install_checked = true;
        }
    }
    closedir(dir);
}

void content_append(Action section, uint32_t mounted)
{
    const char *type_dir = section == XBOX360_ARCADE ? "000D0000" :
                           section == XBOX360_INDIE ? "00000002" : "00007000";
    uint32_t type = section == XBOX360_ARCADE ? 0x000D0000 :
                    section == XBOX360_INDIE ? 0x00000002 : 0x00007000;
    for (unsigned drive = 0; drive < GOD_DRIVE_COUNT; ++drive) {
        if (!(mounted & 1u << drive))
            continue;
        if (section == XBOX360_INDIE) {
            scan_type(&god_drives[drive], section, "584E07D2", type_dir, type);
            continue;
        }
        char content[PACKAGE_PATH];
        snprintf(content, sizeof(content), "%s" GOD_CONTENT, god_drives[drive].root);
        if (!directory(content))
            continue;
        DIR *dir = opendir(content);
        if (!dir)
            continue;
        struct dirent *entry;
        while ((entry = readdir(dir))) {
            if (!hex8(entry->d_name) || !strcmp(entry->d_name, "00000000"))
                continue;
            char title_id[9];
            memcpy(title_id, entry->d_name, sizeof(title_id));
            scan_type(&god_drives[drive], section, title_id, type_dir, type);
        }
        closedir(dir);
    }
}
