#include "../source/boot_logo.hpp"

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

namespace fs = std::filesystem;

void write(const fs::path &path, const std::string &bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file << bytes;
    assert(file.good());
}

std::string read(const fs::path &path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

int main() {
    char temporary[] = "/tmp/tater-boot-logo-XXXXXX";
    assert(mkdtemp(temporary));
    const fs::path old = fs::current_path();
    fs::current_path(temporary);
    const fs::path support = "sdmc:/switch/tater-tube-retro/boot-logo";
    const fs::path installed = "sdmc:/atmosphere/exefs_patches/TaterTubeRetroBootLogo";
    const fs::path other = "sdmc:/atmosphere/exefs_patches/Other/keep.ips";
    const std::string name(40, 'A');
    assert(!tater::boot_logo_enabled());
    assert(tater::set_boot_logo_enabled(true).find("missing") != std::string::npos);

    write(support / "patch-manifest.json", "first\n");
    write(support / "patches" / (name + ".ips"), "PATCHfirstEOF");
    write(support / "patches" / ".DS_Store", "Mac metadata");
    write(other, "leave this alone");
    assert(tater::set_boot_logo_enabled(true).find("On") != std::string::npos);
    assert(tater::boot_logo_enabled());
    assert(read(installed / (name + ".ips")) == "PATCHfirstEOF");
    assert(!tater::boot_logo_update_available());
    assert(tater::set_boot_logo_enabled(true) == "Boot Logo is already On.");

    write(support / "patch-manifest.json", "second\n");
    write(support / "patches" / (name + ".ips"), "PATCHsecondEOF");
    assert(tater::boot_logo_update_available());
    assert(tater::set_boot_logo_enabled(true).find("On") != std::string::npos);
    assert(read(installed / (name + ".ips")) == "PATCHsecondEOF");
    assert(!tater::boot_logo_update_available());

    assert(tater::set_boot_logo_enabled(false).find("Off") != std::string::npos);
    assert(!tater::boot_logo_enabled());
    assert(!fs::exists(installed));
    assert(read(other) == "leave this alone");

    write(installed / (name + ".ips"), "PATCHuserEOF");
    assert(tater::set_boot_logo_enabled(true).find("Another") != std::string::npos);
    assert(read(installed / (name + ".ips")) == "PATCHuserEOF");

    fs::current_path(old);
    fs::remove_all(temporary);
    std::puts("Switch boot logo toggle passed");
}
