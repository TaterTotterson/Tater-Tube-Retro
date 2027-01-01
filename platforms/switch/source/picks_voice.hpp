#pragma once

#include <atomic>
#include <string>

namespace tater {

// Called on a worker thread. Navigation remains on the UI thread.
// Returns an empty string after playback or cancellation, or a short failure
// message that the menu can show without exposing a player token.
std::string speak_picks(const std::string &address, const std::string &token,
                        const std::string &batch_id, const std::string &watch_id,
                        const std::string &game_id, const std::atomic_bool &cancel);

} // namespace tater
