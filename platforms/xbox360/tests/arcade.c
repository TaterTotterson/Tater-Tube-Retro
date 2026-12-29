#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "arcade_install.h"
#include "god_storage.h"

const GodDrive god_drives[GOD_DRIVE_COUNT] = {
    {".", NULL, "Internal hard drive"}, {"./usb0", NULL, "USB 0"},
    {"./usb1", NULL, "USB 1"}, {"./usb2", NULL, "USB 2"},
};

static Response response;
static uint64_t pause_at;

static bool progress(uint64_t received, uint64_t total)
{
    assert(received <= total);
    return !pause_at || received < pause_at;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    Server server = {0};
    snprintf(server.address, sizeof(server.address), "%s", argv[1]);
    memset(server.token, '8', 64);
    const char *id = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    const char *final = "." GOD_CONTENT "/584109D8/000D0000/AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
    const char *stage = "." GOD_CACHE "/Arcade/584109D8/AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA/package.part";
    char package[GOD_PACKAGE_PATH_SIZE];
    const char *destination = NULL;

    const char *error = arcade_install(&server, &response, id, false, NULL, progress, &destination, package);
    assert(error && strstr(error, "could not be verified") && !*package);
    assert(access(final, F_OK));

    pause_at = 1u << 20;
    error = arcade_install(&server, &response, id, false, NULL, progress, &destination, package);
    assert(error && strstr(error, "paused") && !*package);
    struct stat info;
    assert(!stat(stage, &info) && info.st_size == 1u << 20);
    assert(access(final, F_OK));

    pause_at = 0;
    assert(!arcade_install(&server, &response, id, false, NULL, progress, &destination, package));
    assert(!strcmp(destination, "Internal hard drive") && !strcmp(package, final));
    assert(!stat(final, &info) && info.st_size == (1u << 20) + 123);
    assert(access(stage, F_OK));
    assert(!arcade_install(&server, &response, id, true, NULL, progress, &destination, package));
    assert(!strcmp(package, final));
    puts("Arcade package verified, resumed, and installed");
    return 0;
}
