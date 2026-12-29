#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/statvfs.h>
#include <unistd.h>

static bool simulate_low_space;
static bool internal_available = true;

static int fixture_statvfs(const char *path, struct statvfs *disk)
{
    if (!strncmp(path, "./usb", 5)) {
        if (statvfs(path, disk))
            return -1;
        *disk = (struct statvfs){.f_frsize = 4096, .f_bavail =
            !strcmp(path, "./usb1/") ? UINT64_C(3221225472) : 65536};
        return 0;
    }
    if (!internal_available)
        return -1;
    if (!simulate_low_space)
        return statvfs(path, disk);
    *disk = (struct statvfs){.f_frsize = 4096, .f_bavail = 4096};
    if (access("Content/0000000000000000/11223344/00007000/B1B2C3D4", F_OK))
        disk->f_bavail += 300;
    return 0;
}

#define statvfs(path, info) fixture_statvfs(path, info)
#include "../god.c"
#undef statvfs

static Response response;
static uint64_t pause_at;

static bool progress(uint64_t received, uint64_t total)
{
    assert(received <= total);
    return !pause_at || received < pause_at;
}

static void write_fixture(const char *path)
{
    FILE *file = fopen(path, "wb");
    assert(file && fputs("manual content", file) >= 0 && !fclose(file));
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    Server server = {0};
    snprintf(server.address, sizeof(server.address), "%s", argv[1]);
    memset(server.token, '8', 64);
    char ids[6][65] = {{0}};
    for (unsigned i = 0; i < 6; ++i)
        memset(ids[i], 'a' + i, 64);
    const char *content = "." GOD_CONTENT "/11223344";
    const char *older = "." GOD_CONTENT "/11223344/00007000/A1B2C3D4";
    const char *newer = "." GOD_CONTENT "/11223344/00007000/B1B2C3D4";
    const char *current = "." GOD_CONTENT "/11223344/00007000/C1B2C3D4";
    const char *foreign = "." GOD_CONTENT "/11223344/00007000/FF123456";
    const char *save = "." GOD_CONTENT "/11223344/00000001/example";
    const char *on_usb = "./usb1" GOD_CONTENT "/11223344/00007000/E1B2C3D4";
    char package[GOD_PACKAGE_PATH_SIZE];
    const char *destination;
    Xbox360Install *install = calloc(1, sizeof(*install) + 2 * sizeof(uint32_t));
    assert(install);
    strcpy(install->title, "11223344");
    strcpy(install->header, "A1B2C3D4");
    install->count = 2;
    install->sizes[0] = 0xb000;
    install->sizes[1] = CHUNK + 16;
    assert(!god_package_installed(install, god_mounted_drives()));

    const char *bad = god_install(&server, &response, ids[0], false, NULL, progress, NULL, package);
    assert(bad && strstr(bad, "could not be verified"));
    assert(!package[0]);
    assert(absent(older) && !file_bytes("." GOD_CACHE "/11223344/A1B2C3D4/header"));

    bad = god_install(&server, &response, ids[0], false, NULL, progress, NULL, package);
    assert(bad && strstr(bad, "unexpected block size"));
    assert(absent(older) && !file_bytes("." GOD_CACHE "/11223344/A1B2C3D4/header"));

    pause_at = 0xb000 + CHUNK;
    assert(god_install(&server, &response, ids[0], false, NULL, progress, NULL, package));
    assert(!package[0]);
    assert(absent(older));
    assert(file_bytes("." GOD_CACHE "/11223344/A1B2C3D4/data/Data0000") == CHUNK);
    assert(!god_package_installed(install, god_mounted_drives()));
    pause_at = 0;
    assert(!god_install(&server, &response, ids[0], false, NULL, progress, &destination, package));
    assert(!strcmp(destination, "Internal hard drive"));
    assert(!strcmp(package, older));
    assert(file_bytes(older) == 0xb000);
    assert(god_package_installed(install, god_mounted_drives()));
    bool installed = false;
    assert(god_check_install(&server, &response, ids[0], NULL, &installed) && installed);
    assert(!god_install(&server, &response, ids[1], false, NULL, progress, NULL, package));
    assert(!strcmp(package, newer));
    assert(file_bytes(newer) == 0xb000);

    // Opening an already-installed game updates the cache order without downloading it again.
    Paths paths;
    Key key = {.title = "11223344", .package = "A1B2C3D4"};
    make_paths(&paths, god_drives, &key);
    Record record;
    assert(record_read(&paths, &key, &record));

    // Recover a title interrupted after its data was moved but before its
    // header was published. Only the final header path may reach the launcher.
    assert(!rename(paths.header, paths.staged_header));
    assert(!god_package_installed(install, god_mounted_drives()));
    record.phase = PUBLISHING;
    assert(record_write(&paths, &record));
    assert(!god_install(&server, &response, ids[0], false, NULL, progress, NULL, package));
    assert(!strcmp(package, older) && !absent(package));
    assert(record_read(&paths, &key, &record));
    assert(record.phase == INSTALLED);

    record.last_use = 1;
    assert(record_write(&paths, &record));
    strcpy(key.package, "B1B2C3D4");
    make_paths(&paths, god_drives, &key);
    assert(record_read(&paths, &key, &record));
    record.last_use = 2;
    assert(record_write(&paths, &record));
    assert(!god_install(&server, &response, ids[0], true, NULL, progress, NULL, package));
    assert(!strcmp(package, older));

    assert(mkdirs(content));
    assert(mkdirs("." GOD_CONTENT "/11223344/00000001"));
    write_fixture(save);
    write_fixture(foreign);

    simulate_low_space = true;
    assert(god_install(&server, &response, ids[3], false, NULL, progress, NULL, package));
    assert(!package[0]);
    assert(file_bytes(older) == 0xb000 && file_bytes(newer) == 0xb000);
    assert(mkdirs("./usb0") && mkdirs("./usb1"));
    pause_at = 0xb000 + CHUNK;
    assert(god_install(&server, &response, ids[4], false, NULL, progress, &destination, package));
    assert(destination && !strcmp(destination, "USB 1") && !package[0]);
    assert(file_bytes("./usb1" GOD_CACHE "/11223344/E1B2C3D4/data/Data0000") == CHUNK);
    assert(file_bytes(newer) == 0xb000); // The USB drive fit before any eviction.
    pause_at = 0;
    simulate_low_space = false;
    assert(!god_install(&server, &response, ids[4], false, NULL, progress, &destination, package));
    assert(!strcmp(destination, "USB 1") && !strcmp(package, on_usb));
    strcpy(install->header, "E1B2C3D4");
    assert(god_package_installed(install, god_mounted_drives()));
    assert(god_check_install(&server, &response, ids[4], NULL, &installed) && installed);
    internal_available = false;
    assert(!god_install(&server, &response, ids[5], false, NULL, progress, &destination, package));
    assert(!strcmp(destination, "USB 1") && !strncmp(package, "./usb1/", 7));
    assert(!god_install(&server, &response, ids[4], true, NULL, progress, NULL, package));
    assert(!strcmp(package, on_usb));
    internal_available = true;
    assert(!rename("./usb0", "./detached-usb0") && !rename("./usb1", "./detached-usb1"));
    assert(!god_package_installed(install, god_mounted_drives()));
    assert(god_install(&server, &response, ids[4], true, NULL, progress, NULL, package));
    assert(!package[0] && absent("." GOD_CACHE "/11223344/E1B2C3D4"));
    assert(!rename("./detached-usb1", "./usb2"));
    assert(god_package_installed(install, god_mounted_drives()));
    assert(!god_install(&server, &response, ids[4], true, NULL, progress, NULL, package));
    assert(!strcmp(package, "./usb2" GOD_CONTENT "/11223344/00007000/E1B2C3D4"));
    assert(!rename("./usb2", "./detached-usb2"));

    simulate_low_space = true;
    assert(!god_install(&server, &response, ids[2], false, NULL, progress, NULL, package));
    assert(!strcmp(package, current));
    assert(absent(newer) && absent("." GOD_CONTENT "/11223344/00007000/B1B2C3D4.data"));
    strcpy(install->header, "B1B2C3D4");
    assert(!god_package_installed(install, god_mounted_drives()));
    free(install);
    assert(file_bytes(older) == 0xb000 && file_bytes(current) == 0xb000);
    assert(file_bytes(foreign) > 0 && file_bytes(save) > 0);
    puts("Xbox 360 install, USB fallback and resume, detached drive, and eviction passed");
    return 0;
}
