#pragma once

#include "client.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace tater {

struct InstallProgress {
    std::string phase;
    uint64_t done = 0;
    uint64_t total = 0;
};

struct InstallResult {
    bool ok = false;
    std::string message;
};

// Installs a matched base, newest update and DLC set to SD. Packages are
// streamed from Game Library, including NSPs reconstructed from TaterPaks.
InstallResult install_switch_bundle(const std::string &address, const std::string &token,
                                    const BundleResult &bundle, std::atomic_bool &cancel,
                                    const std::function<void(const InstallProgress &)> &progress);

// Reads the Switch's installed application records and annotates Game Center
// rows with Play/Install and missing update/DLC counts.
bool refresh_switch_game_status(std::vector<Entry> &games);

} // namespace tater
