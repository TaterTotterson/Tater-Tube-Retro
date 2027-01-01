#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "arcade_install.h"
#include "god_storage.h"

static Response response;
static uint64_t pause_at;
static bool simulate_low_space;
static bool impossible_space;

static int fixture_statvfs(const char *path, struct statvfs *disk)
{
    if (statvfs(path, disk))
        return -1;
    if (simulate_low_space && !strcmp(path, ".")) {
        disk->f_frsize = 4096;
        disk->f_bavail = impossible_space ? 1024 : 4097;
        if (access("Tater360/Arcade/584109D8/BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB/package.part", F_OK))
            disk->f_bavail += 300;
    }
    return 0;
}

#define statvfs(path, info) fixture_statvfs(path, info)
#include "../arcade_install.c"
#include "../managed_space.c"
#undef statvfs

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
    error = arcade_install(&server, &response, id, false, NULL, progress, &destination, package);
    if (error) fprintf(stderr, "Arcade resume: %s\n", error);
    assert(!error);
    assert(!strcmp(destination, "Internal hard drive") && !strcmp(package, final));
    assert(!stat(final, &info) && info.st_size == (1u << 20) + 123);
    assert(access(stage, F_OK));
    assert(!arcade_install(&server, &response, id, true, NULL, progress, &destination, package));
    assert(!strcmp(package, final));
    assert(!unlink(final));
    ArcadeManifest older = {0};
    strcpy(older.title, "584109D8");
    memset(older.name, 'B', 42);
    memset(older.version, '8', 64);
    older.size = BLOCK + 123;
    ArcadeTarget paused;
    paths(&paused, god_drives, &older);
    assert(mkdir_tree(paused.cache) && write_record(&paused, &older));
    FILE *partial = fopen(paused.stage, "wb");
    assert(partial && !ftruncate(fileno(partial), BLOCK) && !fclose(partial));
    ArcadeManifest checked;
    uint64_t age, bytes;
    assert(paused_arcade(&paused, &checked, &age, &bytes, 4096));
    simulate_low_space = true;
    impossible_space = true;
    assert(arcade_install(&server, &response, id, false, NULL, progress, &destination, package));
    assert(!absent(paused.stage));
    impossible_space = false;
    error = arcade_install(&server, &response, id, false, NULL, progress, &destination, package);
    if (error)
        fprintf(stderr, "arcade reclaim failed: %s\n", error);
    assert(!error);
    assert(!strcmp(package, final) && absent(paused.cache));
    assert(!mkdir("game:", 0700));
    FILE *drive_choice = fopen("game:/retro360-options.cfg.drive", "wb");
    assert(drive_choice && fputs("2\n", drive_choice) >= 0 && !fclose(drive_choice));
    assert(!mkdir("./usb0", 0700));
    assert(!arcade_install(&server, &response, id, false, NULL, progress, &destination, package));
    assert(!strcmp(destination, "USB 0") && !strncmp(package, "./usb0/", 7));
    assert(!arcade_install(&server, &response, id, true, NULL, progress, &destination, package));
    assert(!strcmp(package, final));
    puts("Arcade package verified, resumed, and installed");
    return 0;
}
