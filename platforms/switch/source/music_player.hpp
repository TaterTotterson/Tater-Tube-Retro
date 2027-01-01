#pragma once

#include "client.hpp"

#include <SDL2/SDL.h>
#include <switch.h>

#include <string>
#include <vector>

namespace tater {

// Keeps Tape Deck on Retro's renderer while streaming album tracks from the server.
std::string play_music(SDL_Renderer *renderer, SDL_Texture *texture, PadState &pad,
                       const std::string &address, const std::string &token,
                       const std::vector<Entry> &tracks, int first, bool update_available);

} // namespace tater
