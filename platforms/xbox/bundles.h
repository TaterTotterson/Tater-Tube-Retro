#ifndef TATER_XBOX_BUNDLES_H
#define TATER_XBOX_BUNDLES_H
#include "catalog.h"

typedef bool (*GameTransfer)(const char *id, const char *version, unsigned size, const char *path);
const char *prepare_game_bundle(const Download *rom, Game *game, GameTransfer transfer);
bool rewrite_cue(FILE *source, FILE *target, const Download *rom);
#endif
