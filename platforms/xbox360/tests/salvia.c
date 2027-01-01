#include "salvia.h"
#include "managed_space.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const GodDrive app_drive = {".", NULL, "Retro"};
bool managed_game_add(ManagedGame **list, size_t *count, const ManagedGame *game)
{
    ManagedGame *grown = realloc(*list, (*count + 1) * sizeof(**list));
    if (!grown) return false;
    *list = grown;
    (*list)[(*count)++] = *game;
    return true;
}
const GodDrive *managed_app_drive(void) { return &app_drive; }

bool token_valid(const char *value) { return strlen(value) == 64; }
bool request(Response *r, const char *address, const char *token, const char *path,
             const char *body, Progress progress)
{
    (void)r; (void)address; (void)token; (void)body; (void)progress;
    assert(!strcmp(path, GAME_FILES "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"));
    return true;
}
void disconnect(Response *r) { (void)r; }
bool save_game_file(Response *r, const char *version, unsigned size, const char *path)
{
    (void)r;
    assert(!strcmp(version, "v2") && size == 4);
    FILE *file = fopen(path, "wb");
    assert(file);
    assert(fwrite("ROM!", 1, 4, file) == 4);
    assert(!fclose(file));
    return true;
}

int main(void)
{
#ifdef TEST_SALVIA_LOCATIONS
    assert(!mkdir("game:", 0700));
    assert(!mkdir("game:/salvia", 0700));
    FILE *bundled = fopen("game:/salvia/default.xex", "wb");
    assert(bundled && !fclose(bundled));
    const char *executable = salvia_executable();
    assert(executable && !strcmp(executable, "game:/salvia/default.xex"));
    assert(emulator_installed(&xbox_emulators[0]));
    assert(!mkdir("hdd:", 0700));
    assert(!mkdir("hdd:/Apps", 0700));
    assert(!mkdir("hdd:/Apps/Salvia", 0700));
    FILE *external = fopen("hdd:/Apps/Salvia/default.xex", "wb");
    assert(external && !fclose(external));
    executable = salvia_executable();
    assert(executable && !strcmp(executable, "game:/salvia/default.xex"));
    assert(!remove("game:/salvia/default.xex"));
    assert(!salvia_available());
    assert(!emulator_installed(&xbox_emulators[0]));
    puts("Bundled Salvia is the only executable path");
#else
    assert(!mkdir("salvia", 0700));
    FILE *file = fopen("salvia/default.xex", "wb");
    assert(file && !fclose(file));
    assert(salvia_available());
    Download rom = {0};
    strcpy(rom.id, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    strcpy(rom.file, "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
    strcpy(rom.version, "v2");
    strcpy(rom.name, "Sample.sfc");
    strcpy(rom.extension, ".sfc");
    rom.size = 4;
    assert(!salvia_cached(&rom, 0));
    Server server = {0};
    Response response = {0};
    char data[512];
    assert(!salvia_prepare(&server, &response, &rom, 0, NULL, data));
    assert(salvia_cached(&rom, 0));
    assert(!strcmp(data, "--core=Snes9x2010|game:\\roms\\snes\\aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\\Sample.sfc"));
    strcpy(rom.version, "v3");
    assert(!salvia_cached(&rom, 0));
    strcpy(rom.version, "v2");
    strcpy(rom.name, "Bugs Bunny Crazy Castle, The (USA).nes");
    strcpy(rom.extension, ".nes");
    assert(!salvia_prepare(&server, &response, &rom, 1, NULL, data));
    assert(strstr(data, "Bugs Bunny Crazy Castle_ The (USA).nes"));
    assert(salvia_cached(&rom, 1));
    const char *rom_folder = "./salvia/roms/snes/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    char foreign[256];
    snprintf(foreign, sizeof(foreign), "%s/user-save.srm", rom_folder);
    FILE *save = fopen(foreign, "wb");
    assert(save && fputs("keep", save) >= 0 && !fclose(save));
    ManagedGame *found = NULL;
    size_t found_count = 0;
    assert(salvia_managed_collect(&app_drive, NULL, 4096, &found, &found_count));
    assert(found_count == 2);
    assert(salvia_managed_remove(&found[0]));
    assert(!access(foreign, F_OK));
    assert(access("./salvia/roms/snes/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/Sample.sfc", F_OK));
    free(found);
    puts("Salvia ROM install and launch data passed");
#endif
    return 0;
}
