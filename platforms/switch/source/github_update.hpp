#pragma once

#include "update.hpp"

#include <array>
#include <cstdint>
#include <string>

namespace tater {

struct GithubUpdate {
    bool checked = false;
    bool published = false;
    bool newer = false;
    std::string version;
    std::string message;
    uint64_t nro_bytes = 0;
    uint64_t home_bytes = 0;
    uint64_t archive_bytes = 0;
    std::array<uint8_t, 32> nro_hash{};
    std::array<uint8_t, 32> home_hash{};
    std::array<uint8_t, 32> archive_hash{};
    bool has_archive = false;
};

bool switch_version_newer(const std::string &candidate, const std::string &installed);
GithubUpdate check_github_update(const std::string &installed);
UpdateResult download_github_update(const GithubUpdate &update);
UpdateResult download_github_support(const GithubUpdate &update);

} // namespace tater
