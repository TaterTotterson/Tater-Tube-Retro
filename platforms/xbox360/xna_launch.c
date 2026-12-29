#include "xna_launch.h"
#include "god_storage.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <xsdk/kernel.h>
#include <xsdk/log.h>
#include <xsdk/xam.h>

enum { XNA_TITLE_ID = 0x584E07D2, XNA_UPDATE_TYPE = 0x000B0000,
       XNA_DEVICE_HDD = 1, XNA_DEVICE_USB = 0x10, XNA_MAX_DEVICES = 16 };
static const char launcher[] = "SysExt:/32000100/Xna_TitleLauncher.xex";
static const char system_extension[] = "\\Device\\Harddisk0\\SystemExtPartition";
static const char system_extension_link[] = "\\??\\SysExt:";

// Aurora's successful Indie launch uses CAFEBABE, a package filename, then
// the XAM content-device ID. This is the 0x34-byte XNA launcher payload.
typedef struct {
    uint32_t marker;
    char file_name[44];
    uint32_t device_id;
} XnaLaunchData;
_Static_assert(sizeof(XnaLaunchData) == 0x34, "XNA launch data size");

static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static int regular(const char *path)
{
    struct stat info;
    return !stat(path, &info) && S_ISREG(info.st_mode);
}

static int xna_launcher_available(void)
{
    if (regular(launcher))
        return 1;
    const ANSI_STRING link = {sizeof(system_extension_link) - 1,
                              sizeof(system_extension_link), system_extension_link};
    const ANSI_STRING target = {sizeof(system_extension) - 1,
                                sizeof(system_extension), system_extension};
    NTSTATUS status = ObCreateSymbolicLink(&link, &target);
    if (!NT_SUCCESS(status))
        xsdk_log_write("Indie Games: SysExt drive link status 0x%08X", (unsigned)status);
    if (regular(launcher))
        return 1;
    xsdk_log_write("Indie Games: XNA launcher not found at %s", launcher);
    return 0;
}

static int xna_update_on(const GodDrive *drive)
{
    char folder[192];
    snprintf(folder, sizeof(folder), "%s" GOD_CONTENT "/584E07D2/000B0000", drive->root);
    DIR *dir = opendir(folder);
    if (!dir)
        return 0;
    int found = 0;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (entry->d_name[0] == '.')
            continue;
        char path[256];
        int n = snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name);
        if (n < 0 || (size_t)n >= sizeof(path))
            continue;
        unsigned char header[0x364];
        FILE *file = fopen(path, "rb");
        if (!file)
            continue;
        int read = fread(header, 1, sizeof(header), file) == sizeof(header);
        fclose(file);
        if (read && (!memcmp(header, "LIVE", 4) || !memcmp(header, "CON ", 4) ||
                     !memcmp(header, "PIRS", 4)) &&
            be32(header + 0x344) == XNA_UPDATE_TYPE &&
            be32(header + 0x360) == XNA_TITLE_ID) {
            found = 1;
            break;
        }
    }
    closedir(dir);
    return found;
}

static int xna_update_installed(void)
{
    for (unsigned i = 0; i < GOD_DRIVE_COUNT; ++i)
        if (xna_update_on(&god_drives[i]))
            return 1;
    return 0;
}

static uint64_t difference(uint64_t a, uint64_t b)
{
    return a > b ? a - b : b - a;
}

static uint32_t usb_device_id(const GodDrive *drive)
{
    struct statvfs fs;
    if (statvfs(drive->root, &fs))
        return 0;
    const uint64_t total = (uint64_t)fs.f_blocks * fs.f_frsize;
    const uint64_t free_bytes = (uint64_t)fs.f_bavail * fs.f_frsize;
    uint32_t bytes = 0;
    HANDLE enumerator = 0;
    if (XamContentCreateDeviceEnumerator(2, 0, XNA_MAX_DEVICES, &bytes, &enumerator) != ERROR_SUCCESS)
        return 0;
    CONTENT_DEVICE_DATA devices[XNA_MAX_DEVICES];
    uint32_t usb_count = 0, only_id = 0, best_id = 0;
    uint64_t best = UINT64_MAX, second = UINT64_MAX;
    uint32_t count = 0;
    while (XamEnumerate(enumerator, 0, devices, sizeof(devices), &count, NULL) == ERROR_SUCCESS && count) {
        for (uint32_t i = 0; i < count && i < XNA_MAX_DEVICES; ++i) {
            if (devices[i].device_type != XNA_DEVICE_USB)
                continue;
            ++usb_count;
            only_id = devices[i].device_id;
            uint64_t score = difference(total, devices[i].total_bytes) +
                             difference(free_bytes, devices[i].free_bytes);
            if (score < best) {
                second = best;
                best = score;
                best_id = devices[i].device_id;
            } else if (score < second) {
                second = score;
            }
        }
    }
    (void)NtClose(enumerator);
    if (usb_count == 1)
        return only_id;
    // Capacity and free space must identify one USB device unambiguously.
    return best < (uint64_t)512 * 1024 * 1024 && second > best + 64 * 1024 * 1024
           ? best_id : 0;
}

const char *xna_launch(const char *package)
{
    if (!package || !regular(package))
        return "Indie game package is missing.";
    const GodDrive *drive = NULL;
    const char *file_name = NULL;
    for (unsigned i = 0; i < GOD_DRIVE_COUNT; ++i) {
        char folder[128];
        snprintf(folder, sizeof(folder), "%s" GOD_CONTENT "/584E07D2/00000002/", god_drives[i].root);
        size_t length = strlen(folder);
        if (!strncasecmp(package, folder, length)) {
            drive = &god_drives[i];
            file_name = package + length;
            break;
        }
    }
    if (!drive || !file_name || !*file_name || strlen(file_name) >= sizeof(((XnaLaunchData *)0)->file_name) ||
        strchr(file_name, '/') || strchr(file_name, '\\'))
        return "Indie game is outside the Xbox 360 Content folder.";
    if (!xna_launcher_available())
        return "XNA Title Launcher is missing from this console.";
    if (!xna_update_installed())
        return "XNA Indie Player title update is missing.";

    uint32_t device_id = 0;
    if (drive == &god_drives[0]) {
        if (xsdk_save_device(&device_id) != ERROR_SUCCESS)
            return "Could not identify the Xbox 360 hard drive.";
    } else {
        device_id = usb_device_id(drive);
        if (!device_id)
            return "Could not identify this USB content device.";
    }
    XnaLaunchData data = {.marker = 0xCAFEBABE, .device_id = device_id};
    snprintf(data.file_name, sizeof(data.file_name), "%s", file_name);
    xsdk_log_write("Indie Games: XNA launcher package %s, device 0x%08X", data.file_name,
                   (unsigned)device_id);
    if (xsdk_launch(launcher, &data, sizeof(data)) != 0)
        return "XNA Title Launcher could not start this game.";
    return "XNA Title Launcher returned unexpectedly.";
}
