#include "god.h"
#include "god_storage.h"

#include <string.h>
#include <sys/stat.h>
#include <xsdk/kernel.h>
#include <xsdk/log.h>

enum { XAM_LAUNCH_CONTENT_FILE = 0x257, XAM_FILE_NOT_FOUND = 2, XAM_PATH_NOT_FOUND = 3 };
typedef uint32_t (*LaunchContentFile)(const char *path, const char *image, uint32_t options);

static uint32_t launch_from_path(LaunchContentFile launch, const char *path)
{
    xsdk_log_write("Xbox 360 Games: XAM package path %s", path);
    uint32_t result = launch(path, "default.xex", 0);
    xsdk_log_write("Xbox 360 Games: XAM returned 0x%08X", (unsigned)result);
    return result;
}

uint32_t god_launch(const char *package)
{
    static const char link_name[] = "\\??\\ttgod:";

    const GodDrive *drive = NULL;
    const char *suffix = NULL;
    for (unsigned i = 0; i < GOD_DRIVE_COUNT; ++i) {
        size_t prefix = strlen(god_drives[i].root);
        if (!strncmp(package, god_drives[i].root, prefix) &&
            !strncmp(package + prefix, GOD_CONTENT "/", sizeof(GOD_CONTENT "/") - 1)) {
            drive = &god_drives[i];
            suffix = package + prefix;
            break;
        }
    }
    struct stat info;
    if (!drive || stat(package, &info) || !S_ISREG(info.st_mode)) {
        xsdk_log_write("Xbox 360 Games: installed package header is unavailable at %s", package);
        return (uint32_t)STATUS_OBJECT_NAME_NOT_FOUND;
    }

    HANDLE xam;
    void *entry = NULL;
    uint32_t result = XexGetModuleHandle("xam.xex", &xam);
    if (result != ERROR_SUCCESS)
        return result;

    // XamContentLaunchImageFromFileInternal, as listed in Xenia's xam_table.inc.
    // XAM opens the original package and its data set and launches its image.
    NTSTATUS status = XexGetProcedureAddress(xam, XAM_LAUNCH_CONTENT_FILE, &entry);
    if (!NT_SUCCESS(status))
        return (uint32_t)status;
    if (!entry)
        return (uint32_t)STATUS_NOT_IMPLEMENTED;

    char relative[GOD_PACKAGE_PATH_SIZE];
    int length = snprintf(relative, sizeof(relative), "%s", suffix);
    if (length < 0 || (size_t)length >= sizeof(relative))
        return ERROR_INVALID_PARAMETER;
    for (char *p = relative; *p; ++p)
        if (*p == '/')
            *p = '\\';

    // XAM's content-file APIs open object-manager paths. The full DOS device
    // prefix makes the same link visible to the package open.
    const ANSI_STRING link = {sizeof(link_name) - 1, sizeof(link_name), link_name};
    size_t device_length = strlen(drive->device);
    const ANSI_STRING target = {(uint16_t)device_length, (uint16_t)(device_length + 1), drive->device};
    (void)ObDeleteSymbolicLink(&link);
    status = ObCreateSymbolicLink(&link, &target);
    if (NT_SUCCESS(status)) {
        char linked_path[GOD_PACKAGE_PATH_SIZE + sizeof(link_name)];
        snprintf(linked_path, sizeof(linked_path), "%s%s", link_name, relative);
        result = launch_from_path((LaunchContentFile)entry, linked_path);
        if (result == ERROR_SUCCESS)
            return result;
        (void)ObDeleteSymbolicLink(&link);
        if (result != XAM_FILE_NOT_FOUND && result != XAM_PATH_NOT_FOUND)
            return result;
    } else {
        xsdk_log_write("Xbox 360 Games: could not map the launch drive (0x%08X)", (unsigned)status);
    }

    char device_path[GOD_PACKAGE_PATH_SIZE + 64];
    snprintf(device_path, sizeof(device_path), "%s%s", drive->device, relative);
    return launch_from_path((LaunchContentFile)entry, device_path);
}
