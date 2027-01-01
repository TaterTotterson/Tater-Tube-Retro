#pragma once

#include <string>

namespace tater {

inline constexpr const char *kSwitchSupportStage =
    "sdmc:/switch/tater-tube-retro/ota-support-staged";

bool switch_support_needs_update(const std::string &version);
// Returns an error message on failure. An empty result means there was no
// pending support package or all three optional components were refreshed.
std::string finish_switch_support_update(const std::string &version);

} // namespace tater
