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

static void roll_back_switch(const char *source, const char *previous)
{
    // Preserve the staged build so a failed plugin switch can be retried.
    rename("game:/default.xex", source);
    rename(previous, "game:/default.xex");
}

int main(void)
{
    char operation = 0;
    if (xsdk_launch_data(&operation, 1) != 1 ||
        (operation != 'I' && operation != 'R' && operation != 'G')) {
        resume_retro("Update request was invalid.");
        return 1;
    }
    const char *source = operation == 'R' ? "game:/default-backup.xex" :
                         operation == 'G' ? "game:/default-update.xex" : "game:/default-test.xex";
    const char *previous = operation == 'R' ? "game:/default-replaced.xex" : "game:/default-backup.xex";
    if (!valid_xex(source) || !valid_xex("game:/default.xex") ||
        (operation == 'G' && !valid_xex("game:/retro-presence4-update.xex"))) {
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
    if (operation == 'G' || operation == 'R') {
        const char *plugin_current = "game:/retro-presence4.xex";
        const char *plugin_backup = "game:/retro-presence4-backup.xex";
        const char *plugin_source = operation == 'G' ? "game:/retro-presence4-update.xex" : plugin_backup;
        bool switch_plugin = operation == 'G' || valid_xex(plugin_backup);
        if (switch_plugin) {
            const char *plugin_previous = operation == 'G' ? plugin_backup :
                                          "game:/retro-presence4-replaced.xex";
            bool moved = valid_xex(plugin_current);
            if (moved && rename(plugin_current, plugin_previous)) {
                roll_back_switch(source, previous);
                resume_retro("Could not back up the Guide plugin. The previous build was restored.");
                return 1;
            }
            if (rename(plugin_source, plugin_current)) {
                if (moved)
                    rename(plugin_previous, plugin_current);
                roll_back_switch(source, previous);
                resume_retro("Could not install the Guide plugin. The previous build was restored.");
                return 1;
            }
        }
    } else {
        // A test build keeps the current plugin; its rollback must do the same.
        remove("game:/retro-presence4-backup.xex");
    }
    // The next launcher publishes its own version; an older restored build
    // can fall back to the version compiled into its matching plugin.
    remove("game:/retro-version.txt");
    resume_retro(operation == 'R' ? "Previous build restored." :
                 operation == 'G' ? "Update installed. Power-cycle to refresh the Guide plugin." :
                                    "Test build installed.");
    return 0;
}
