#pragma once

#include <SDL2/SDL.h>
#include <switch.h>

#include <string>
#include <vector>

namespace tater {

struct VideoChannel {
    std::string title;
    std::string url;
    int entry_index = -1;
};

struct VideoPlaybackResult {
    unsigned position_seconds = 0;
    unsigned watched_seconds = 0;
    bool completed = false;
};

// Plays on Retro's existing SDL renderer; B returns to the library.
std::string play_video(SDL_Renderer *renderer, PadState &pad,
                       const std::string &url, const std::string &title, bool live,
                       const std::string &bearer_token = {},
                       const std::vector<VideoChannel> &channels = {},
                       int *selected_channel = nullptr,
                       VideoPlaybackResult *result = nullptr);

} // namespace tater
