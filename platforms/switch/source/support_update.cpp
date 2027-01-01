#include "support_update.hpp"

#include "boot_logo.hpp"
#include "home_boot.hpp"

#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace tater {
namespace {

constexpr const char *kRoot = "sdmc:/switch/tater-tube-retro";
constexpr const char *kVersion = "sdmc:/switch/tater-tube-retro/support-version.txt";

bool exists(const std::string &path, bool directory = false) {
    struct stat info{};
    return stat(path.c_str(), &info) == 0 &&
        (directory ? S_ISDIR(info.st_mode) : S_ISREG(info.st_mode));
}

bool make_folder(const std::string &path) {
    if (exists(path, true)) return true;
    const auto slash = path.rfind('/');
    if (slash != std::string::npos && slash > 5 && !make_folder(path.substr(0, slash))) return false;
    return mkdir(path.c_str(), 0755) == 0 || exists(path, true);
}

bool remove_tree(const std::string &path) {
    DIR *directory = opendir(path.c_str());
    if (!directory) return false;
    bool okay = true;
    while (dirent *item = readdir(directory)) {
        if (!std::strcmp(item->d_name, ".") || !std::strcmp(item->d_name, "..")) continue;
        const std::string child = path + "/" + item->d_name;
        struct stat info{};
        if (stat(child.c_str(), &info) != 0 ||
            (S_ISDIR(info.st_mode) ? !remove_tree(child) :
             !S_ISREG(info.st_mode) || std::remove(child.c_str()) != 0)) okay = false;
    }
    closedir(directory);
    return okay && rmdir(path.c_str()) == 0;
}

bool copy_file(const std::string &source, const std::string &target) {
    FILE *in = std::fopen(source.c_str(), "rb");
    FILE *out = in ? std::fopen(target.c_str(), "wb") : nullptr;
    if (!in || !out) {
        if (in) std::fclose(in);
        if (out) std::fclose(out);
        return false;
    }
    char buffer[32768];
    bool okay = true;
    while (okay) {
        const size_t count = std::fread(buffer, 1, sizeof(buffer), in);
        if (count && std::fwrite(buffer, 1, count, out) != count) okay = false;
        if (count < sizeof(buffer)) {
            if (std::ferror(in)) okay = false;
            break;
        }
    }
    if (std::fclose(in) != 0) okay = false;
    if (std::fclose(out) != 0) okay = false;
    if (!okay) std::remove(target.c_str());
    return okay;
}

bool copy_tree(const std::string &source, const std::string &target) {
    if (!make_folder(target)) return false;
    DIR *directory = opendir(source.c_str());
    if (!directory) return false;
    bool okay = true;
    while (okay) {
        dirent *item = readdir(directory);
        if (!item) break;
        if (!std::strcmp(item->d_name, ".") || !std::strcmp(item->d_name, "..")) continue;
        const std::string from = source + "/" + item->d_name;
        const std::string to = target + "/" + item->d_name;
        struct stat info{};
        if (stat(from.c_str(), &info) != 0) okay = false;
        else if (S_ISDIR(info.st_mode)) okay = copy_tree(from, to);
        else if (S_ISREG(info.st_mode)) okay = copy_file(from, to);
        else okay = false;
    }
    closedir(directory);
    return okay;
}

bool replace_support_folder(const std::string &name) {
    const std::string target = std::string(kRoot) + "/" + name;
    const std::string source = std::string(kSwitchSupportStage) + "/" + name;
    const std::string next = target + ".tater-new";
    const std::string previous = target + ".tater-prev";
    if (!exists(target, true) && exists(previous, true) &&
        std::rename(previous.c_str(), target.c_str()) != 0) return false;
    if (exists(next, true) && !remove_tree(next)) return false;
    if (!copy_tree(source, next)) {
        if (exists(next, true)) remove_tree(next);
        return false;
    }
    if (exists(previous, true) && !remove_tree(previous)) return false;
    const bool replacing = exists(target, true);
    if (replacing && std::rename(target.c_str(), previous.c_str()) != 0) return false;
    if (std::rename(next.c_str(), target.c_str()) != 0) {
        if (replacing) std::rename(previous.c_str(), target.c_str());
        return false;
    }
    if (replacing) remove_tree(previous);
    return true;
}

bool write_version(const std::string &version) {
    if (version.empty() || version.size() > 32) return false;
    const std::string temporary = std::string(kVersion) + ".part";
    FILE *file = std::fopen(temporary.c_str(), "wb");
    if (!file) return false;
    const bool wrote = std::fprintf(file, "%s\n", version.c_str()) == int(version.size() + 1);
    const bool closed = std::fclose(file) == 0;
    if (!wrote || !closed) { std::remove(temporary.c_str()); return false; }
    std::remove(kVersion);
    if (std::rename(temporary.c_str(), kVersion) == 0) return true;
    std::remove(temporary.c_str());
    return false;
}

} // namespace

bool switch_support_needs_update(const std::string &version) {
    FILE *file = std::fopen(kVersion, "rb");
    if (!file) return true;
    char found[64]{};
    const size_t length = std::fread(found, 1, sizeof(found) - 1, file);
    const bool complete = std::feof(file) && !std::ferror(file);
    std::fclose(file);
    return !complete || std::string(found, length) != version + "\n";
}

std::string finish_switch_support_update(const std::string &version) {
    if (!exists(kSwitchSupportStage, true)) return {};
    for (const char *part : {"activity-support", "home-support", "boot-logo"}) {
        if (!exists(std::string(kSwitchSupportStage) + "/" + part, true) ||
            !replace_support_folder(part))
            return "Could not finish the Switch support update. It will retry after restart.";
    }
    // These marker files record the user's choices. Refresh only components
    // already enabled; support files for disabled components remain ready.
    if (exists(std::string(kRoot) + "/home-enabled.flag")) {
        const std::string result = set_home_boot_enabled(true);
        if (result.find("Boot to Retro is On.") != 0)
            return "Could not refresh Retro HOME. It will retry after restart: " + result;
    }
    if (exists("sdmc:/atmosphere/contents/4200000000005452/flags/boot2.flag")) {
        const std::string result = set_game_activity_enabled(true);
        if (result.find("Game Activity is On.") != 0)
            return "Could not refresh Game Activity. It will retry after restart: " + result;
    }
    if (exists(std::string(kRoot) + "/boot-logo-enabled.flag")) {
        const std::string result = set_boot_logo_enabled(true);
        if (result.find("Boot Logo is On.") != 0 && result != "Boot Logo is already On.")
            return "Could not refresh Boot Logo. It will retry after restart: " + result;
    }
    if (!write_version(version)) return "Could not save the Switch support version. It will retry after restart.";
    remove_tree(kSwitchSupportStage);
    return {};
}

} // namespace tater
