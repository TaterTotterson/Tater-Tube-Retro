#include "../launch.h"
#include "../ota_launch.h"
#include "../replace.h"

#include <hal/debug.h>
#include <hal/xbox.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>

static int restart(const char *path, const char *problem)
{
    if (problem) {
        debugClearScreen();
        debugPrint("Tater Tube Retro\n\n%s\n\nRestarting Retro...", problem);
        Sleep(3500);
    }
    XLaunchXBE(path);
    XLaunchXBE(NULL);
    return 1;
}

int main(void)
{
    unsigned long type;
    const unsigned char *data;
    if (XGetLaunchInfo(&type, &data) || type != LDT_TITLE || !data)
        return restart(NULL, "Start updates from Retro's Settings menu.");
    const UpdateLaunch *update = (const UpdateLaunch *)data;
    if (update->marker != XBOX_UPDATE_MARKER || update->target[42] ||
        !xbox_update_target(update->target))
        return restart(NULL, "Start updates from Retro's Settings menu.");

    char path[380], destination[48];
    if (XeImageFileName->Length >= sizeof(path) - sizeof(update->target))
        return restart(NULL, "The Retro install path is too long.");
    memcpy(path, XeImageFileName->Buffer, XeImageFileName->Length);
    path[XeImageFileName->Length] = 0;
    char *filename = strrchr(path, '\\');
    if (!filename)
        return restart(NULL, "Could not locate the Retro folder.");
    strcpy(filename + 1, update->target);
    snprintf(destination, sizeof(destination), APP_FILE("%s"), update->target);

    const char *pending = APP_FILE(XBOX_UPDATE_PENDING);
    const char *backup = APP_FILE(XBOX_UPDATE_BACKUP);
    const char *temporary = APP_FILE("retro-backup.tmp");
    const char *error = NULL;
    if (!xbox_update_payload(pending, update->bytes, update->digest))
        error = "Could not verify the staged launcher.";
    else if (!CopyFileA(destination, temporary, FALSE) || !replace_file(temporary, backup))
        error = "Could not back up the current launcher.";
    else if (!replace_file(pending, destination))
        error = "Could not install the update.";

    if (error) {
        remove(pending);
        remove(temporary);
    }
    return restart(path, error);
}
