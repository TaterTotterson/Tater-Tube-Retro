#pragma once

#include <cstdint>
#include <string>

namespace tater {

bool home_boot_enabled();
bool home_boot_active();
bool game_activity_enabled();
std::string set_game_activity_enabled(bool enabled);
bool home_request_launch(uint64_t application_id);
bool home_request_homebrew(const std::string &nro_path, const std::string &argv,
                           bool close_on_home = false);
std::string home_launch_error();
std::string home_launch_status();
std::string set_home_boot_enabled(bool enabled);

}
