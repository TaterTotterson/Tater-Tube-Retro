#include "homebrew_apps.hpp"

#include <algorithm>
#include <cctype>
#include <dirent.h>
#include <sys/stat.h>
#include <utility>

namespace tater {

HomebrewScan scan_homebrew_apps(const std::string &root,
                               const std::string &exclude_path) {
    HomebrewScan result;
    constexpr size_t kMaxApps = 512;
    constexpr size_t kMaxFolders = 1024;
    constexpr unsigned kMaxDepth = 12;
    std::vector<std::pair<std::string, unsigned>> pending{{root, 0}};
    size_t folders = 0;
    while (!pending.empty()) {
        const auto [folder, depth] = std::move(pending.back());
        pending.pop_back();
        DIR *dir = opendir(folder.c_str());
        if (!dir) continue;
        if (folder == root) result.opened = true;
        ++folders;
        while (const dirent *item = readdir(dir)) {
            const std::string name = item->d_name;
            // macOS creates AppleDouble ._*.nro files on FAT SD cards. They
            // are metadata, not runnable homebrew apps.
            if (name.empty() || name[0] == '.' || name.size() > 160) continue;
            const std::string path = folder + (folder.back() == '/' ? "" : "/") + name;
            if (path.size() >= 512) continue;
            struct stat info{};
            // Skip links, including links back to a parent folder.
            if (lstat(path.c_str(), &info) != 0) continue;
            if (S_ISDIR(info.st_mode)) {
                if (depth < kMaxDepth && folders + pending.size() < kMaxFolders)
                    pending.emplace_back(path, depth + 1);
                else result.truncated = true;
            } else if (S_ISREG(info.st_mode) && name.size() > 4 &&
                       name.compare(name.size() - 4, 4, ".nro") == 0 &&
                       path != exclude_path) {
                if (result.apps.size() < kMaxApps)
                    result.apps.push_back({name.substr(0, name.size() - 4), path});
                else result.truncated = true;
            }
        }
        closedir(dir);
    }
    std::sort(result.apps.begin(), result.apps.end(), [](const HomebrewApp &a,
                                                         const HomebrewApp &b) {
        auto lower = [](const std::string &text) {
            std::string value = text;
            for (char &c : value)
                c = char(std::tolower(static_cast<unsigned char>(c)));
            return value;
        };
        const auto left = lower(a.name), right = lower(b.name);
        return left == right ? a.path < b.path : left < right;
    });
    return result;
}

} // namespace tater
