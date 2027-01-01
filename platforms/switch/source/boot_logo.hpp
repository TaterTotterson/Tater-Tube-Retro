#pragma once

#include <string>

namespace tater {

bool boot_logo_enabled();
bool boot_logo_update_available();
std::string set_boot_logo_enabled(bool enabled);

}  // namespace tater
