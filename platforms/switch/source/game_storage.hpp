#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace tater {

// Only Retro-installed content is recorded here. A missing or damaged record
// never authorizes deletion of other software on the console.
bool record_managed_rom(const std::string &path);
bool record_managed_application(uint64_t application_id);
void mark_rom_played(const std::string &path);
void mark_application_played(uint64_t application_id);

// Reclaims SD space from the least recently launched Retro install. The
// requested game and the Switch's running application are protected.
bool ensure_game_space(uint64_t required, const std::string &protected_rom,
                       uint64_t protected_application, const std::atomic_bool &cancel,
                       const std::function<void(const std::string &)> &progress,
                       std::string &error);

// Uses NS application management; implemented by the NSP installer.
bool uninstall_managed_application(uint64_t application_id);

} // namespace tater
