#include "boot_logo.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace tater {
namespace {

constexpr const char *kSupport = "sdmc:/switch/tater-tube-retro/boot-logo/patches";
constexpr const char *kSupportManifest = "sdmc:/switch/tater-tube-retro/boot-logo/patch-manifest.json";
constexpr const char *kInstalled = "sdmc:/atmosphere/exefs_patches/TaterTubeRetroBootLogo";
constexpr const char *kOwned = "sdmc:/switch/tater-tube-retro/boot-logo-enabled.flag";
constexpr const char *kInstalledManifest = "sdmc:/switch/tater-tube-retro/boot-logo-installed-manifest.json";

bool is_file(const std::string &path) {
    struct stat info{};
    return stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode);
}

bool is_folder(const std::string &path) {
    struct stat info{};
    return stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

bool make_folder(const std::string &path) {
    if (is_folder(path)) return true;
    const size_t slash = path.rfind('/');
    if (slash != std::string::npos && slash > 5 &&
        !make_folder(path.substr(0, slash))) return false;
    return mkdir(path.c_str(), 0755) == 0 || is_folder(path);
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

bool same_file(const std::string &left, const std::string &right) {
    struct stat a{}, b{};
    if (stat(left.c_str(), &a) != 0 || stat(right.c_str(), &b) != 0 ||
        !S_ISREG(a.st_mode) || !S_ISREG(b.st_mode) || a.st_size != b.st_size) return false;
    FILE *in = std::fopen(left.c_str(), "rb"), *out = std::fopen(right.c_str(), "rb");
    if (!in || !out) {
        if (in) std::fclose(in);
        if (out) std::fclose(out);
        return false;
    }
    unsigned char x[16384], y[16384];
    bool equal = true;
    while (equal) {
        const size_t nx = std::fread(x, 1, sizeof(x), in);
        const size_t ny = std::fread(y, 1, sizeof(y), out);
        if (nx != ny || std::memcmp(x, y, nx)) equal = false;
        if (nx < sizeof(x)) break;
    }
    if (std::ferror(in) || std::ferror(out)) equal = false;
    std::fclose(in);
    std::fclose(out);
    return equal;
}

bool copy_file(const std::string &source, const std::string &target) {
    FILE *in = std::fopen(source.c_str(), "rb"), *out = std::fopen(target.c_str(), "wb");
    if (!in || !out) {
        if (in) std::fclose(in);
        if (out) std::fclose(out);
        return false;
    }
    unsigned char buffer[16384];
    bool okay = true;
    while (okay) {
        const size_t count = std::fread(buffer, 1, sizeof(buffer), in);
        if (count && std::fwrite(buffer, 1, count, out) != count) okay = false;
        if (count < sizeof(buffer)) {
            if (std::ferror(in)) okay = false;
            break;
        }
    }
    if (std::fclose(out) != 0) okay = false;
    std::fclose(in);
    return okay && same_file(source, target);
}

bool patch_name(const char *name) {
    if (std::strlen(name) != 44 || std::strcmp(name + 40, ".ips")) return false;
    for (unsigned index = 0; index < 40; ++index)
        if (!std::isxdigit(static_cast<unsigned char>(name[index]))) return false;
    return true;
}

bool valid_patch(const std::string &path) {
    struct stat info{};
    if (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_size < 8 || info.st_size > 2 * 1024 * 1024) return false;
    FILE *file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    char header[5]{}, ending[3]{};
    const bool okay = std::fread(header, 1, 5, file) == 5 &&
                      std::memcmp(header, "PATCH", 5) == 0 &&
                      std::fseek(file, -3, SEEK_END) == 0 &&
                      std::fread(ending, 1, 3, file) == 3 &&
                      std::memcmp(ending, "EOF", 3) == 0;
    std::fclose(file);
    return okay;
}

std::vector<std::string> patches_in(const std::string &path) {
    DIR *directory = opendir(path.c_str());
    if (!directory) return {};
    std::vector<std::string> names;
    bool valid = true;
    while (dirent *item = readdir(directory)) {
        if (!std::strcmp(item->d_name, ".") || !std::strcmp(item->d_name, "..")) continue;
        if (item->d_name[0] == '.') continue;
        if (!patch_name(item->d_name) || !valid_patch(path + "/" + item->d_name)) {
            valid = false;
            break;
        }
        names.emplace_back(item->d_name);
        if (names.size() > 128) { valid = false; break; }
    }
    closedir(directory);
    if (!valid) return {};
    std::sort(names.begin(), names.end());
    return names;
}

bool patches_match(const std::vector<std::string> &source) {
    const auto installed = patches_in(kInstalled);
    if (installed != source) return false;
    for (const auto &name : source)
        if (!same_file(std::string(kSupport) + "/" + name,
                       std::string(kInstalled) + "/" + name)) return false;
    return true;
}

bool mark_owned() {
    FILE *file = std::fopen(kOwned, "wb");
    return file && std::fclose(file) == 0;
}

}  // namespace

bool boot_logo_enabled() {
    return is_file(kOwned) && !patches_in(kInstalled).empty();
}

bool boot_logo_update_available() {
    return boot_logo_enabled() && is_file(kSupportManifest) &&
           !same_file(kSupportManifest, kInstalledManifest);
}

std::string set_boot_logo_enabled(bool enabled) {
    if (!enabled) {
        if (!is_file(kOwned)) return "Boot Logo is already Off.";
        if (is_folder(kInstalled) && !remove_tree(kInstalled))
            return "Could not remove the Retro boot logo patches.";
        std::remove(kInstalledManifest);
        if (std::remove(kOwned) != 0) return "Could not save the Boot Logo setting.";
        return "Boot Logo is Off. Fully restart the Switch to apply.";
    }

    const auto names = patches_in(kSupport);
    if (names.empty() || !is_file(kSupportManifest))
        return "Boot Logo support is missing from this Switch package.";
    const bool owned = is_file(kOwned);
    if (is_folder(kInstalled) && !owned)
        return "Another boot logo is installed. Leave its files unchanged.";
    if (owned && patches_match(names) && same_file(kSupportManifest, kInstalledManifest))
        return "Boot Logo is already On.";
    const std::string parent = "sdmc:/atmosphere/exefs_patches";
    const std::string stage = std::string(kInstalled) + ".tater-part";
    const std::string previous = std::string(kInstalled) + ".tater-prev";
    if (!make_folder(parent)) return "Could not open Atmosphere's patch folder.";
    if (!owned && !mark_owned()) return "Could not save the Boot Logo setting.";
    if ((is_folder(stage) && !remove_tree(stage)) ||
        (is_folder(previous) && !remove_tree(previous)) || !make_folder(stage)) {
        if (!owned) std::remove(kOwned);
        return "Could not prepare the Boot Logo patch folder.";
    }
    for (const auto &name : names) {
        if (!copy_file(std::string(kSupport) + "/" + name, stage + "/" + name)) {
            remove_tree(stage);
            if (!owned) std::remove(kOwned);
            return "Could not copy the Boot Logo patches.";
        }
    }
    const bool replacing = is_folder(kInstalled);
    if (replacing && std::rename(kInstalled, previous.c_str()) != 0) {
        remove_tree(stage);
        return "Could not replace the installed Boot Logo patches.";
    }
    if (std::rename(stage.c_str(), kInstalled) != 0) {
        if (replacing) std::rename(previous.c_str(), kInstalled);
        remove_tree(stage);
        if (!owned) std::remove(kOwned);
        return "Could not finish installing the Boot Logo patches.";
    }
    if (replacing) remove_tree(previous);
    copy_file(kSupportManifest, kInstalledManifest);
    return "Boot Logo is On. Fully restart the Switch to apply.";
}

}  // namespace tater
