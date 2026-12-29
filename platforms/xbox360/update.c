#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <xsdk/log.h>
#include <xsdk/xam.h>

static bool valid_xex(const char *path)
{
    struct stat info;
    if (stat(path, &info) || !S_ISREG(info.st_mode) || info.st_size < 4096 || info.st_size > 32 * 1024 * 1024)
        return false;
    FILE *file = fopen(path, "rb");
    if (!file)
        return false;
    char magic[4];
    bool valid = fread(magic, 1, sizeof(magic), file) == sizeof(magic) && !memcmp(magic, "XEX2", 4);
    fclose(file);
    return valid;
}

static void resume_retro(const char *notice)
{
    xsdk_log_write("Retro updater: %s", notice);
    char data[160];
    snprintf(data, sizeof(data), "TT360:%s", notice);
    xsdk_launch("game:/default.xex", data, strlen(data) + 1);
}

int main(void)
{
    char operation = 0;
    if (xsdk_launch_data(&operation, 1) != 1 || (operation != 'I' && operation != 'R')) {
        resume_retro("Update request was invalid.");
        return 1;
    }
    const char *source = operation == 'I' ? "game:/default-test.xex" : "game:/default-backup.xex";
    const char *previous = operation == 'I' ? "game:/default-backup.xex" : "game:/default-replaced.xex";
    if (!valid_xex(source) || !valid_xex("game:/default.xex")) {
        resume_retro("The update file is missing or invalid.");
        return 1;
    }
    if (rename("game:/default.xex", previous)) {
        resume_retro("Could not back up the current build.");
        return 1;
    }
    if (rename(source, "game:/default.xex")) {
        rename(previous, "game:/default.xex");
        resume_retro("Could not install the update. The previous build was restored.");
        return 1;
    }
    resume_retro(operation == 'I' ? "Test build installed." : "Previous build restored.");
    return 0;
}
