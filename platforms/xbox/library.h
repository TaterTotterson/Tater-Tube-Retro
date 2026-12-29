#ifndef TATER_XBOX_LIBRARY_H
#define TATER_XBOX_LIBRARY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

enum { TITLE_SIZE = 128, PATH_SIZE = 240, MAX_GAMES = 2048 };
typedef enum { SNES, STELLAR } System;

typedef struct {
    System system;
    char title[TITLE_SIZE];
    char path[PATH_SIZE];
} Game;

typedef struct {
    Game games[MAX_GAMES];
    int count;
    int skipped;
} Library;

// Launch block understood by Xport-style Xbox emulators.
typedef struct {
    uint32_t marker;
    char rom[300];
    char return_xbe[100];
    char return_directory[350];
    uint8_t country;
    uint8_t launch_media;
    uint8_t execution_type;
    uint8_t reserved[2315];
} EmulatorLaunch;
_Static_assert(sizeof(EmulatorLaunch) == 3072, "Xbox launch data size");

bool library_read(FILE *file, Library *library);
bool stellar_config(FILE *file, const Game *game);
bool n64_header_key(FILE *rom, char key[9]);
bool surreal_profile(FILE *previous, FILE *updated, const char *directory, const char *skin);
bool emulator_launch_data(EmulatorLaunch *data, const Game *game, const char *app_image);

#endif
