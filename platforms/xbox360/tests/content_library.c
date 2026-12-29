#include "content_library.h"
#include "god_storage.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char first[256], second[256];
const GodDrive god_drives[GOD_DRIVE_COUNT] = {
    {first, NULL, "HDD"}, {second, NULL, "USB"}, {"/missing", NULL, "USB1"},
    {"/missing", NULL, "USB2"},
};
Row rows[MAX_ROWS];
int count, omitted;

const char *catalog_store(const char *value)
{
    char *copy = malloc(strlen(value) + 1);
    assert(copy);
    strcpy(copy, value);
    return copy;
}

Row *add(Action action, const char *title, const char *link, const char *detail, const char *art)
{
    (void)detail;
    (void)art;
    assert(count < MAX_ROWS);
    Row *row = &rows[count++];
    *row = (Row){.action = action, .title = catalog_store(title), .link = catalog_store(link)};
    return row;
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    snprintf(first, sizeof(first), "%s", argv[1]);
    snprintf(second, sizeof(second), "%s", argv[2]);
    Xbox360Install *install = calloc(1, sizeof(*install));
    assert(install);
    strcpy(install->title, "4D530A87");
    strcpy(install->header, "315B4575");
    Row *server = add(XBOX360_INSTALL, "Fable Anniversary", "server-id", "", "");
    server->xbox360_install = install;
    content_append(XBOX360_LIST, 3);
    assert(count == 2);
    assert(server->installed && server->install_checked && server->local_package);
    assert(rows[1].action == XBOX360_LOCAL);
    assert(!strcmp(rows[1].title, "Local GoD"));
    count = 0;
    Xbox360Install *arcade = calloc(1, sizeof(*arcade) + sizeof(uint32_t));
    assert(arcade);
    strcpy(arcade->title, "584109D8");
    strcpy(arcade->header, "ARCADE123");
    Row *server_arcade = add(XBOX360_ARCADE_INSTALL, "Arcade Sample", "arcade-id", "", "");
    server_arcade->xbox360_install = arcade;
    content_append(XBOX360_ARCADE, 3);
    assert(count == 1 && server_arcade->installed && server_arcade->local_package &&
           !strcmp(server_arcade->title, "Arcade Sample"));
    count = 0;
    content_append(XBOX360_INDIE, 3);
    assert(count == 1 && rows[0].number == XBOX360_INDIE &&
           !strcmp(rows[0].title, "Indie Sample"));
    free(install);
    free(arcade);
    puts("content library scanner passed");
    return 0;
}
