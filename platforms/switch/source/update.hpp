#pragma once

#include <string>

namespace tater {

inline constexpr const char *kSwitchNro =
    "sdmc:/switch/tater-tube-retro-switch.nro";
inline constexpr const char *kSwitchAlternateNro =
    "sdmc:/switch/tater-tube-retro/tater-tube-retro-switch.nro";
inline constexpr const char *kSwitchTestNro =
    "sdmc:/switch/tater-tube-retro/tater-tube-retro-switch-test.nro";
inline constexpr const char *kSwitchTestManifest =
    "sdmc:/switch/tater-tube-retro/tater-tube-retro-switch-test.json";
inline constexpr const char *kSwitchTestHomeNso =
    "sdmc:/switch/tater-tube-retro/tater-tube-retro-home-test.nso";
inline constexpr const char *kSwitchHomeNso =
    "sdmc:/ulaunch/bin/uRetro/main";
inline constexpr const char *kSwitchHomeSupportNso =
    "sdmc:/switch/tater-tube-retro/home-support/ulaunch/bin/uRetro/main";
inline constexpr const char *kSwitchHomeSupportHash =
    "sdmc:/switch/tater-tube-retro/home-support/native-home.sha256";

struct UpdateResult {
    bool ok = false;
    bool restart = false;
    std::string message;
};

bool supported_switch_nro_path(const std::string &path);
void hide_legacy_switch_backup(const std::string &current_path);
UpdateResult install_test_build(const std::string &current_path = kSwitchNro);
UpdateResult restore_previous_build(const std::string &current_path = kSwitchNro);

} // namespace tater
