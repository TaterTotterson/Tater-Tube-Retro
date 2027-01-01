#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "managed_space.h"

const GodDrive god_drives[GOD_DRIVE_COUNT] = {
    {"a:", NULL, "A"}, {"b:", NULL, "B"}, {"c:", NULL, "C"}, {"d:", NULL, "D"},
};
static uint64_t available[2];
static unsigned removed[4], removed_count;
static ManagedGame fixtures[4];
static size_t fixture_count;

static int fake_statvfs(const char *path, struct statvfs *disk)
{
    unsigned index = !strcmp(path, "a:") ? 0 : !strcmp(path, "b:") ? 1 : 2;
    if (index >= 2) return -1;
    *disk = (struct statvfs){.f_frsize = 1, .f_bavail = available[index],
                             .f_blocks = 1000, .f_bfree = available[index]};
    return 0;
}

#define statvfs(path, info) fake_statvfs(path, info)
#define INSTALL_DRIVE_PATH "install-drive-fixture"
#include "../managed_space.c"
#undef INSTALL_DRIVE_PATH
#undef statvfs

bool paused_cache_list(const GodDrive *drive, const char *exclude, uint64_t block,
                       PausedInstall **list, size_t *count)
{ (void)drive; (void)exclude; (void)block; *list = NULL; *count = 0; return true; }
bool paused_cache_remove(const GodDrive *drive, const PausedInstall *entry, uint64_t block)
{ (void)drive; (void)entry; (void)block; return false; }
bool god_managed_collect(const GodDrive *drive, const char *exclude, uint64_t block,
                         ManagedGame **list, size_t *count)
{
    (void)exclude; (void)block;
    for (size_t i = 0; i < fixture_count; ++i)
        if (fixtures[i].drive == drive && fixtures[i].kind == MANAGED_GOD &&
            !managed_game_add(list, count, &fixtures[i])) return false;
    return true;
}
bool god_managed_remove(const ManagedGame *game)
{
    unsigned id = (unsigned)(game->key.package.name[0] - '0');
    assert(id < fixture_count && removed_count < 4);
    removed[removed_count++] = id;
    available[game->drive == god_drives ? 0 : 1] += game->bytes;
    return true;
}
bool arcade_managed_collect(const GodDrive *drive, const char *exclude, uint64_t block,
                            ManagedGame **list, size_t *count)
{ (void)drive; (void)exclude; (void)block; (void)list; (void)count; return true; }
bool arcade_managed_remove(const ManagedGame *game) { (void)game; return false; }
bool salvia_managed_collect(const GodDrive *drive, const char *exclude, uint64_t block,
                            ManagedGame **list, size_t *count)
{
    (void)exclude; (void)block;
    for (size_t i = 0; i < fixture_count; ++i)
        if (fixtures[i].drive == drive && fixtures[i].kind == MANAGED_ROM &&
            !managed_game_add(list, count, &fixtures[i])) return false;
    return true;
}
bool salvia_managed_remove(const ManagedGame *game)
{
    unsigned id = (unsigned)(game->key.rom[0] - '0');
    assert(id < fixture_count && removed_count < 4);
    removed[removed_count++] = id;
    available[game->drive == god_drives ? 0 : 1] += game->bytes;
    return true;
}

int main(void)
{
    char directory[] = "/tmp/tater-drive-policy-XXXXXX";
    assert(mkdtemp(directory) && chdir(directory) == 0);
    assert(!managed_selected_drive());
    FILE *setting = fopen("install-drive-fixture", "wb");
    assert(setting && fputs("2\n", setting) >= 0 && fclose(setting) == 0);
    assert(managed_selected_drive() == god_drives + 1);
    assert(unlink("install-drive-fixture") == 0);
    ManagedTarget targets[] = {{god_drives, 8}, {god_drives + 1, 8}};
    available[0] = available[1] = 2;
    fixture_count = 3;
    fixtures[0] = (ManagedGame){.drive = god_drives, .kind = MANAGED_ROM, .age = 1, .bytes = 3};
    fixtures[1] = (ManagedGame){.drive = god_drives, .kind = MANAGED_GOD, .age = 100, .bytes = 3};
    fixtures[2] = (ManagedGame){.drive = god_drives + 1, .kind = MANAGED_GOD, .age = 2, .bytes = 6};
    fixtures[0].key.rom[0] = '0';
    for (unsigned i = 1; i < fixture_count; ++i) fixtures[i].key.package.name[0] = '0' + i;
    const GodDrive *chosen = NULL;
    assert(!managed_make_space(targets, 2, NULL, &chosen));
    assert(chosen == god_drives && removed_count == 2 && removed[0] == 0 && removed[1] == 1);
    available[0] = available[1] = 2;
    removed_count = 0;
    assert(!managed_make_space(targets + 1, 1, NULL, &chosen));
    assert(chosen == god_drives + 1 && removed_count == 1 && removed[0] == 2);
    available[0] = available[1] = 2;
    removed_count = 0;
    targets[0].need = targets[1].need = 100;
    assert(managed_make_space(targets, 2, NULL, &chosen));
    assert(!chosen && removed_count == 0);
    available[1] = 8;
    targets[0].need = targets[1].need = 8;
    assert(!managed_make_space(targets, 2, NULL, &chosen));
    assert(chosen == god_drives + 1 && removed_count == 0);
    puts("Install-drive-local oldest-first game cleanup passed");
}
