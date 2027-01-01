#include "../source/game_storage.hpp"
#include "storage_stub/switch.h"

#include <cassert>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>

namespace fs = std::filesystem;
namespace {
FsFileSystem sd;
std::set<uint64_t> installed;
uint64_t running = 0;
constexpr uint64_t capacity = 64ull * 1024 * 1024;
constexpr const char *root = "sdmc:/switch/tater-tube-retro/roms/nes/";

std::string make_rom(const char *name, size_t bytes) {
    const std::string path = std::string(root) + name + ".nes";
    std::ofstream out(path, std::ios::binary);
    out.seekp(bytes - 1);
    out.put('x');
    out.close();
    std::ofstream(path + ".version") << "test\n";
    return path;
}
}

FsFileSystem *fsdevGetDeviceFileSystem(const char *name) {
    return std::strcmp(name, "sdmc") == 0 ? &sd : nullptr;
}
Result fsFsGetFreeSpace(FsFileSystem *, const char *, s64 *out) {
    uint64_t used = installed.size() * 12ull * 1024 * 1024;
    for (const auto &entry : fs::directory_iterator(root))
        if (entry.is_regular_file()) used += entry.file_size();
    *out = s64(capacity - used);
    return 0;
}
AppletType appletGetAppletType() { return AppletType_LibraryApplet; }
Result appletGetCurrentApplicationId(u64 *id) { *id = running; return 0; }

namespace tater {
bool uninstall_managed_application(uint64_t id) {
    return installed.erase(id) != 0;
}
}

int main() {
    const fs::path temp = fs::temp_directory_path() / "tater-switch-storage-test";
    fs::remove_all(temp);
    fs::create_directories(temp / root);
    fs::current_path(temp);
    auto older = make_rom("older", 12 * 1024 * 1024);
    auto newer = make_rom("newer", 12 * 1024 * 1024);
    assert(tater::record_managed_rom(older));
    assert(tater::record_managed_rom(newer));
    tater::mark_rom_played(older);
    std::atomic_bool cancel{false};
    std::string error;
    assert(tater::ensure_game_space(30 * 1024 * 1024, older, 0, cancel, {}, error));
    assert(fs::exists(older) && !fs::exists(newer));

    installed.insert(0x0100000000001111);
    installed.insert(0x0100000000002222);
    assert(tater::record_managed_application(0x0100000000001111));
    running = 0x0100000000001111;
    assert(!tater::ensure_game_space(30 * 1024 * 1024, {}, 0, cancel, {}, error));
    assert(installed.size() == 2);
    running = 0;
    assert(tater::ensure_game_space(30 * 1024 * 1024, {}, 0, cancel, {}, error));
    assert(!installed.count(0x0100000000001111));
    assert(installed.count(0x0100000000002222));

    auto protected_rom = make_rom("protected", 12 * 1024 * 1024);
    auto unmanaged_rom = make_rom("unmanaged", 12 * 1024 * 1024);
    assert(tater::record_managed_rom(protected_rom));
    assert(!tater::ensure_game_space(30 * 1024 * 1024, protected_rom,
                                     0x0100000000002222, cancel, {}, error));
    assert(fs::exists(protected_rom) && fs::exists(unmanaged_rom));
    cancel = true;
    assert(!tater::ensure_game_space(30 * 1024 * 1024, {}, 0, cancel, {}, error));
    assert(fs::exists(protected_rom));
    cancel = false;

    auto damaged = make_rom("damaged", 12 * 1024 * 1024);
    assert(tater::record_managed_rom(damaged));
    std::ofstream("sdmc:/switch/tater-tube-retro/managed-games.txt") << "invalid\n";
    assert(!tater::ensure_game_space(30 * 1024 * 1024, {}, 0, cancel, {}, error));
    assert(fs::exists(damaged));
    fs::current_path(fs::temp_directory_path());
    fs::remove_all(temp);
}
