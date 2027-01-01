#include "storage.h"
#include "display.h"
#include <SDL.h>
#include <stdlib.h>
#include <string.h>
#ifndef HOST
#include <windows.h>
#include <nxdk/mount.h>
#else
#include <sys/stat.h>
#endif

Settings prefs;
bool exists(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    fclose(f);
    return true;
}
void slash(char *path)
{
#ifndef HOST
    for (; *path; path++)
        if (*path == '/')
            *path = '\\';
#else
    (void)path;
#endif
}

static bool read_line(FILE *f, char *out, size_t cap)
{
    char buf[512];
    if (!fgets(buf, sizeof(buf), f))
        return false;
    buf[strcspn(buf, "\r\n")] = 0;
    return SDL_strlcpy(out, buf, cap) < cap;
}

static bool load(const char *path)
{
    Settings s = {0};
    unsigned setup = 1, ftp_disabled = 0; // Legacy settings imply setup is complete.
    unsigned retired_snes;
    char line[PATH_SIZE];
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return false;
    bool ok = read_line(fp, line, sizeof(line)) && !strcmp(line, "TATER-XBOX-1") &&
              read_line(fp, s.address, sizeof(s.address)) &&
              read_line(fp, s.token, sizeof(s.token)) &&
              read_line(fp, line, sizeof(line)) && // Discard the retired folder field.
              read_line(fp, line, sizeof(line)) &&
              SDL_sscanf(line, "%u %u %u %u %u %u %u %u", &s.color, &s.sound, &s.hidden,
                         &retired_snes, &s.display, &setup, &ftp_disabled, &s.install_drive) >= 3 &&
              s.color < 8 && s.sound < 7 && (!*s.token || (address_valid(s.address) && token_valid(s.token)));
    fclose(fp);
    if (ok) {
        if (s.display >= DISPLAY_COUNT)
            s.display = DISPLAY_SD;
        if (s.install_drive > 3) s.install_drive = 0;
        s.setup = setup != 0;
        s.ftp_disabled = ftp_disabled != 0;
        prefs = s;
    }
    return ok;
}

void read_settings(void)
{
    if (!load(APP_FILE("retro.cfg")))
        load(APP_FILE("retro.bak"));
}

static bool write_settings(void)
{
    const char *tmp = APP_FILE("retro.tmp"), *bak = APP_FILE("retro.bak"),
               *cfg = APP_FILE("retro.cfg");
    FILE *fp = fopen(tmp, "wb");
    if (!fp)
        return false;
    // Keep the retired SNES field in place so older builds can still read this file.
    bool ok = fprintf(fp, "TATER-XBOX-1\n%s\n%s\n\n%u %u %u 0 %u %u %u %u\n", prefs.address, prefs.token,
                      prefs.color, prefs.sound, prefs.hidden, prefs.display,
                      (unsigned)prefs.setup, (unsigned)prefs.ftp_disabled, prefs.install_drive) > 0;
    if (fclose(fp) || !ok)
        return false;
    if (exists(cfg)) {
        remove(bak);
        if (rename(cfg, bak))
            return false;
    }
    if (rename(tmp, cfg)) {
        rename(bak, cfg);
        return false;
    }
    remove(bak);
    return true;
}

bool save_settings(void)
{
    bool setup = prefs.setup;
    prefs.setup = true;
    if (write_settings())
        return true;
    prefs.setup = setup;
    return false;
}

bool save_display_settings(unsigned display)
{
    unsigned previous = prefs.display;
    prefs.display = display;
    if (write_settings())
        return true;
    prefs.display = previous;
    return false;
}

bool save_ftp_settings(bool enabled)
{
    bool previous = prefs.ftp_disabled;
    prefs.ftp_disabled = !enabled;
    if (write_settings())
        return true;
    prefs.ftp_disabled = previous;
    return false;
}

static bool listed(const char *name)
{
    for (int i = 0; i < count; i++)
        if (!SDL_strcasecmp(rows[i].title, name))
            return true;
    return false;
}

void scan_manifest(void)
{
    FILE *fp = fopen(APP_FILE("games.tsv"), "rb");
    if (!fp)
        return;
    Library *lib = malloc(sizeof(*lib));
    if (lib && library_read(fp, lib)) {
        for (int i = 0; i < lib->count; i++) {
            Game *g = &lib->games[i];
            if (!listed(g->title))
                add(EXTERNAL, g->title, g->path, "On disk", "");
        }
    }
    free(lib);
    fclose(fp);
}

bool mount_game_drive(char drive)
{
    if (drive < 'E' || drive > 'G')
        return false;
#ifndef HOST
    return nxIsDriveMounted(drive) ||
           nxMountDrive(drive, drive == 'E' ? "\\Device\\Harddisk0\\Partition1"
                              : drive == 'F' ? "\\Device\\Harddisk0\\Partition6"
                                             : "\\Device\\Harddisk0\\Partition7");
#else
    struct stat st;
    char path[] = {drive, 0};
    return !stat(path, &st) && S_ISDIR(st.st_mode);
#endif
}

void scan_installed(void)
{
#ifndef HOST
    for (char drive = 'E'; drive <= 'G'; drive++) {
        if (!mount_game_drive(drive))
            continue;
        char path[260];
        snprintf(path, sizeof(path), "%c:\\Games\\*", drive);
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA(path, &fd);
        if (h == INVALID_HANDLE_VALUE)
            continue;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !safe_path(fd.cFileName))
                continue;
            int n =
                snprintf(path, sizeof(path), "%c:\\Games\\%s\\default.xbe", drive, fd.cFileName);
            if (n > 0 && n < (int)sizeof(path) && exists(path))
                add(SHORTCUT, fd.cFileName, path, "HDD XBE", "");
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#endif
}
