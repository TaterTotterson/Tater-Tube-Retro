#include "game_storage.hpp"
#include "offline_sync.hpp"

#include <switch.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <sys/stat.h>
#include <vector>

namespace tater {
namespace {

constexpr const char *kIndex = "sdmc:/switch/tater-tube-retro/managed-games.txt";
constexpr const char *kRomRoot = "sdmc:/switch/tater-tube-retro/roms/";
constexpr uint64_t kReserve = 16ull * 1024 * 1024;

struct Game {
    char type = 0;
    std::string key;
    uint64_t order = 0;
};

std::mutex index_mutex;

std::string app_key(uint64_t id) {
    char key[17]{};
    std::snprintf(key, sizeof(key), "%016llX", static_cast<unsigned long long>(id));
    return key;
}

bool valid_rom(const std::string &path) {
    if (path.compare(0, std::strlen(kRomRoot), kRomRoot) != 0 || path.size() > 240)
        return false;
    const std::string relative = path.substr(std::strlen(kRomRoot));
    const auto slash = relative.find('/');
    if (slash == std::string::npos || !slash || slash + 1 == relative.size() ||
        relative.find('/', slash + 1) != std::string::npos ||
        relative.find("..") != std::string::npos) return false;
    for (unsigned char c : relative)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_' ||
              c == '.' || c == '/')) return false;
    return true;
}

bool regular(const std::string &path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool load(std::vector<Game> &games) {
    FILE *file = std::fopen(kIndex, "rb");
    if (!file && errno == ENOENT) {
        // A power loss during FAT's two-step replace leaves the previous copy.
        const std::string previous = std::string(kIndex) + ".previous";
        if (regular(previous) && std::rename(previous.c_str(), kIndex) == 0)
            file = std::fopen(kIndex, "rb");
    }
    if (!file) return errno == ENOENT;
    char line[320];
    while (std::fgets(line, sizeof(line), file)) {
        char type = 0, key[256]{}, extra = 0;
        unsigned long long order = 0;
        char *newline = std::strchr(line, '\n');
        if (!newline) { std::fclose(file); return false; }
        *newline = 0;
        if (std::sscanf(line, "%c\t%255[^\t]\t%llu%c", &type, key, &order, &extra) != 3 ||
            (type != 'R' && type != 'A') || !order ||
            (type == 'R' && !valid_rom(key)) ||
            (type == 'A' && (std::strlen(key) != 16 ||
             std::strspn(key, "0123456789ABCDEF") != 16))) {
            std::fclose(file);
            return false;
        }
        games.push_back({type, key, uint64_t(order)});
        if (games.size() > 10000) { std::fclose(file); return false; }
    }
    const bool ok = !std::ferror(file);
    std::fclose(file);
    return ok;
}

bool save(const std::vector<Game> &games) {
    const std::string part = std::string(kIndex) + ".part";
    const std::string previous = std::string(kIndex) + ".previous";
    FILE *file = std::fopen(part.c_str(), "wb");
    if (!file) return false;
    bool ok = true;
    for (const auto &game : games)
        if (std::fprintf(file, "%c\t%s\t%llu\n", game.type, game.key.c_str(),
                         static_cast<unsigned long long>(game.order)) <= 0) ok = false;
    if (std::fclose(file) != 0) ok = false;
    if (!ok) { std::remove(part.c_str()); return false; }
    std::remove(previous.c_str());
    const bool had_index = regular(kIndex);
    if (had_index && std::rename(kIndex, previous.c_str()) != 0) {
        std::remove(part.c_str());
        return false;
    }
    if (std::rename(part.c_str(), kIndex) != 0) {
        if (had_index) std::rename(previous.c_str(), kIndex);
        std::remove(part.c_str());
        return false;
    }
    std::remove(previous.c_str());
    return true;
}

bool upsert(char type, const std::string &key, bool touch) {
    std::lock_guard<std::mutex> lock(index_mutex);
    std::vector<Game> games;
    if (!load(games)) return false;
    auto found = std::find_if(games.begin(), games.end(), [&](const Game &g) {
        return g.type == type && g.key == key;
    });
    if (found != games.end() && !touch) return true;
    uint64_t newest = 0;
    for (const auto &game : games) newest = std::max(newest, game.order);
    if (newest == UINT64_MAX) return false;
    if (found == games.end()) games.push_back({type, key, newest + 1});
    else found->order = newest + 1;
    return save(games);
}

bool sd_free(uint64_t &bytes) {
    FsFileSystem *sd = fsdevGetDeviceFileSystem("sdmc");
    s64 available = -1;
    if (!sd || R_FAILED(fsFsGetFreeSpace(sd, "/", &available)) || available < 0)
        return false;
    bytes = uint64_t(available);
    return true;
}

} // namespace

bool record_managed_rom(const std::string &path) {
    return valid_rom(path) && regular(path) && regular(path + ".version") &&
           upsert('R', path, false);
}

bool record_managed_application(uint64_t application_id) {
    return application_id && upsert('A', app_key(application_id), false);
}

void mark_rom_played(const std::string &path) {
    if (valid_rom(path) && regular(path) && regular(path + ".version"))
        (void)upsert('R', path, true);
}

void mark_application_played(uint64_t application_id) {
    if (application_id) {
        // Playing a title installed elsewhere must not make it a Retro install.
        std::lock_guard<std::mutex> lock(index_mutex);
        std::vector<Game> games;
        if (!load(games)) return;
        const std::string key = app_key(application_id);
        auto found = std::find_if(games.begin(), games.end(), [&](const Game &g) {
            return g.type == 'A' && g.key == key;
        });
        if (found == games.end()) return;
        uint64_t newest = 0;
        for (const auto &game : games) newest = std::max(newest, game.order);
        if (newest != UINT64_MAX) { found->order = newest + 1; (void)save(games); }
    }
}

bool ensure_game_space(uint64_t required, const std::string &protected_rom,
                       uint64_t protected_application, const std::atomic_bool &cancel,
                       const std::function<void(const std::string &)> &progress,
                       std::string &error) {
    if (required > UINT64_MAX - kReserve) { error = "Game is too large for SD storage."; return false; }
    const uint64_t target = required + kReserve;
    std::lock_guard<std::mutex> lock(index_mutex);
    uint64_t available = 0;
    if (!sd_free(available)) { error = "Could not check SD free space."; return false; }
    if (available >= target) return true;
    std::vector<Game> games;
    if (!load(games)) { error = "Retro's game storage index is damaged; no games were removed."; return false; }
    uint64_t running = 0;
    // HOME can have a suspended game while Retro is in the foreground.
    if (appletGetAppletType() == AppletType_LibraryApplet &&
        R_FAILED(appletGetCurrentApplicationId(&running))) {
        error = "Could not identify the running Switch game; no games were removed.";
        return false;
    }
    std::sort(games.begin(), games.end(), [](const Game &a, const Game &b) {
        return a.order < b.order;
    });
    const auto candidates = games;
    for (const auto &game : candidates) {
        if (cancel) { error = "Installation canceled."; return false; }
        if (game.type == 'R' && (game.key == protected_rom || offline_pinned_rom(game.key))) continue;
        if (game.type == 'A') {
            const uint64_t id = std::strtoull(game.key.c_str(), nullptr, 16);
            if (!id || id == protected_application || id == running ||
                offline_pinned_application(id)) continue;
            if (progress) progress("Removing an older Retro-installed Switch game");
            if (!uninstall_managed_application(id)) continue;
        } else {
            if (!valid_rom(game.key) || !regular(game.key) || !regular(game.key + ".version"))
                continue;
            if (progress) progress("Removing an older Retro-downloaded ROM");
            if (std::remove(game.key.c_str()) != 0) continue;
            (void)std::remove((game.key + ".version").c_str());
        }
        auto found = std::find_if(games.begin(), games.end(), [&](const Game &g) {
            return g.type == game.type && g.key == game.key;
        });
        if (found != games.end()) games.erase(found);
        (void)save(games);
        if (!sd_free(available)) { error = "Could not recheck SD free space."; return false; }
        if (available >= target) return true;
    }
    error = "Not enough SD space. Only older games installed by Retro can be removed automatically.";
    return false;
}

} // namespace tater
