#pragma once

#include <string>
#include <vector>

namespace tater {

struct HomebrewApp {
    std::string name;
    std::string path;
};

struct HomebrewScan {
    std::vector<HomebrewApp> apps;
    bool opened = false;
    bool truncated = false;
};

HomebrewScan scan_homebrew_apps(const std::string &root,
                               const std::string &exclude_path = {});

} // namespace tater
