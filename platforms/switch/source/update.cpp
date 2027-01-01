#include "update.hpp"
#include "home_boot.hpp"

#include <switch.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace tater {
namespace {

std::string sibling(const std::string &path, const char *suffix) {
    return path.substr(0, path.size() - 4) + suffix;
}

bool size_of(FILE *file, uint64_t &size) {
    if (std::fseek(file, 0, SEEK_END)) return false;
    const long end = std::ftell(file);
    if (end < 0 || std::fseek(file, 0, SEEK_SET)) return false;
    size = uint64_t(end);
    return true;
}

bool valid_nro(const char *path, uint64_t &size, std::array<uint8_t, 32> *digest) {
    FILE *file = std::fopen(path, "rb");
    if (!file) return false;
    uint8_t header[0x20]{};
    bool valid = size_of(file, size) && size >= 64 * 1024 && size <= 64 * 1024 * 1024 &&
                 std::fread(header, 1, sizeof(header), file) == sizeof(header) &&
                 std::memcmp(header + 0x10, "NRO0", 4) == 0;
    const uint32_t image_size = uint32_t(header[0x18]) | uint32_t(header[0x19]) << 8 |
                                uint32_t(header[0x1a]) << 16 | uint32_t(header[0x1b]) << 24;
    valid = valid && image_size >= 64 * 1024 && image_size <= size;
    if (valid && digest) {
        Sha256Context sha{};
        sha256ContextCreate(&sha);
        std::rewind(file);
        std::array<uint8_t, 64 * 1024> buffer{};
        uint64_t left = size;
        while (left) {
            const size_t want = size_t(left < buffer.size() ? left : buffer.size());
            const size_t got = std::fread(buffer.data(), 1, want, file);
            if (got != want) { valid = false; break; }
            sha256ContextUpdate(&sha, buffer.data(), got);
            left -= got;
        }
        if (valid) sha256ContextGetHash(&sha, digest->data());
    }
    if (std::fclose(file)) valid = false;
    return valid;
}

bool valid_nso(const char *path, uint64_t &size, std::array<uint8_t, 32> *digest) {
    FILE *file = std::fopen(path, "rb");
    if (!file) return false;
    uint8_t header[4]{};
    bool valid = size_of(file, size) && size >= 64 * 1024 && size <= 32 * 1024 * 1024 &&
                 std::fread(header, 1, sizeof(header), file) == sizeof(header) &&
                 std::memcmp(header, "NSO0", 4) == 0;
    if (valid && digest) {
        Sha256Context sha{};
        sha256ContextCreate(&sha);
        std::rewind(file);
        std::array<uint8_t, 64 * 1024> buffer{};
        uint64_t left = size;
        while (left) {
            const size_t want = size_t(left < buffer.size() ? left : buffer.size());
            const size_t got = std::fread(buffer.data(), 1, want, file);
            if (got != want) { valid = false; break; }
            sha256ContextUpdate(&sha, buffer.data(), got);
            left -= got;
        }
        if (valid) sha256ContextGetHash(&sha, digest->data());
    }
    if (std::fclose(file)) valid = false;
    return valid;
}

bool read_manifest(uint64_t &size, std::string &sha,
                   uint64_t &home_size, std::string &home_sha) {
    FILE *file = std::fopen(kSwitchTestManifest, "rb");
    if (!file) return false;
    char body[512]{};
    const size_t length = std::fread(body, 1, sizeof(body) - 1, file);
    const bool ended = std::feof(file) && !std::ferror(file);
    const bool complete = std::fclose(file) == 0 && ended;
    if (!complete || length < 20) return false;
    const std::string data(body, length);
    auto read_size = [&](const char *key, uint64_t &value) {
        size_t at = data.find(std::string("\"") + key + "\"");
        if (at == std::string::npos || (at = data.find(':', at)) == std::string::npos) return false;
        ++at;
        while (at < data.size() && data[at] == ' ') ++at;
        value = 0;
        size_t digits = 0;
        while (at < data.size() && data[at] >= '0' && data[at] <= '9') {
            if (value > (UINT64_MAX - 9) / 10) return false;
            value = value * 10 + unsigned(data[at++] - '0');
            ++digits;
        }
        return digits != 0;
    };
    auto read_hash = [&](const char *key, std::string &value) {
        size_t at = data.find(std::string("\"") + key + "\"");
        if (at == std::string::npos || (at = data.find(':', at)) == std::string::npos) return false;
        at = data.find('"', at + 1);
        if (at == std::string::npos || at + 65 >= data.size() || data[at + 65] != '"') return false;
        value = data.substr(at + 1, 64);
        for (char &c : value) {
            if (c >= 'A' && c <= 'F') c = char(c - 'A' + 'a');
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
        }
        return true;
    };
    if (!read_size("size", size) || size < 64 * 1024 || size > 64 * 1024 * 1024 ||
        !read_hash("sha256", sha)) return false;
    const bool has_home = data.find("\"homeSize\"") != std::string::npos ||
                          data.find("\"homeSha256\"") != std::string::npos;
    home_size = 0;
    home_sha.clear();
    return !has_home || (read_size("homeSize", home_size) &&
                         home_size >= 64 * 1024 && home_size <= 32 * 1024 * 1024 &&
                         read_hash("homeSha256", home_sha));
}

std::string hex(const std::array<uint8_t, 32> &bytes) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string result(64, '0');
    for (size_t i = 0; i < bytes.size(); ++i) {
        result[2 * i] = digits[bytes[i] >> 4];
        result[2 * i + 1] = digits[bytes[i] & 15];
    }
    return result;
}

struct FileSwap {
    std::string staged;
    std::string current;
    std::string backup;
};

bool rollback_swaps(const std::vector<FileSwap> &swaps, size_t completed) {
    bool okay = true;
    while (completed) {
        const FileSwap &swap = swaps[--completed];
        const bool moved = std::rename(swap.current.c_str(), swap.staged.c_str()) == 0;
        const bool restored = std::rename(swap.backup.c_str(), swap.current.c_str()) == 0;
        if (!moved || !restored) okay = false;
    }
    return okay;
}

bool apply_swaps(const std::vector<FileSwap> &swaps) {
    size_t completed = 0;
    for (const FileSwap &swap : swaps) {
        std::remove(swap.backup.c_str());
        if (std::rename(swap.current.c_str(), swap.backup.c_str()) != 0) break;
        if (std::rename(swap.staged.c_str(), swap.current.c_str()) != 0) {
            std::rename(swap.backup.c_str(), swap.current.c_str());
            break;
        }
        ++completed;
    }
    if (completed == swaps.size()) return true;
    rollback_swaps(swaps, completed);
    return false;
}

bool copy_and_check_nso(const char *source, const std::string &target,
                        uint64_t expected_size, const std::string &expected_hash) {
    FILE *in = std::fopen(source, "rb"), *out = std::fopen(target.c_str(), "wb");
    if (!in || !out) {
        if (in) std::fclose(in);
        if (out) std::fclose(out);
        return false;
    }
    std::array<uint8_t, 64 * 1024> buffer{};
    bool okay = true;
    while (okay) {
        const size_t count = std::fread(buffer.data(), 1, buffer.size(), in);
        if (count && std::fwrite(buffer.data(), 1, count, out) != count) okay = false;
        if (count < buffer.size()) {
            if (std::ferror(in)) okay = false;
            break;
        }
    }
    if (std::fclose(out) != 0) okay = false;
    std::fclose(in);
    uint64_t size = 0;
    std::array<uint8_t, 32> digest{};
    if (!okay || !valid_nso(target.c_str(), size, &digest) ||
        size != expected_size || hex(digest) != expected_hash) {
        std::remove(target.c_str());
        return false;
    }
    return true;
}

bool write_hash_file(const std::string &path, const std::string &hash) {
    FILE *file = std::fopen(path.c_str(), "wb");
    if (!file) return false;
    const bool wrote = std::fprintf(file, "%s\n", hash.c_str()) == 65;
    const bool closed = std::fclose(file) == 0;
    if (!wrote || !closed) std::remove(path.c_str());
    return wrote && closed;
}

bool regular_file(const std::string &path) {
    FILE *file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    return std::fclose(file) == 0;
}

bool supported() { return envHasNextLoad(); }

} // namespace

bool supported_switch_nro_path(const std::string &path) {
    return path == kSwitchNro || path == kSwitchAlternateNro;
}

void hide_legacy_switch_backup(const std::string &current_path) {
    if (!supported_switch_nro_path(current_path)) return;
    const std::string legacy = sibling(current_path, "-backup.nro");
    FILE *file = std::fopen(legacy.c_str(), "rb");
    if (!file) return;
    std::fclose(file);
    const std::string backup = sibling(current_path, "-backup.nro.bak");
    file = std::fopen(backup.c_str(), "rb");
    if (file) {
        std::fclose(file);
        for (unsigned i = 1; i <= 16; ++i) {
            const std::string older = sibling(current_path,
                ("-older-" + std::to_string(i) + ".nro.bak").c_str());
            file = std::fopen(older.c_str(), "rb");
            if (file) { std::fclose(file); continue; }
            (void)std::rename(legacy.c_str(), older.c_str());
            break;
        }
    } else (void)std::rename(legacy.c_str(), backup.c_str());
}

UpdateResult install_test_build(const std::string &current_path) {
    if (!supported_switch_nro_path(current_path))
        return {false, false, "Launch Retro from its NRO under /switch before updating."};
    const bool update_home = home_boot_enabled();
    if (!supported() && !update_home)
        return {false, false, "This homebrew loader cannot restart into an updated NRO."};
    uint64_t expected = 0, actual = 0, current_size = 0, home_expected = 0, home_actual = 0;
    std::string expected_hash, home_hash;
    std::array<uint8_t, 32> digest{};
    if (!read_manifest(expected, expected_hash, home_expected, home_hash) ||
        !valid_nro(kSwitchTestNro, actual, &digest) || actual != expected ||
        hex(digest) != expected_hash)
        return {false, false, "Test NRO is incomplete or does not match its JSON manifest."};
    if (update_home && (home_hash.empty() ||
        !valid_nso(kSwitchTestHomeNso, home_actual, &digest) ||
        home_actual != home_expected || hex(digest) != home_hash ||
        !valid_nso(kSwitchHomeNso, home_actual, nullptr) ||
        !valid_nso(kSwitchHomeSupportNso, home_actual, nullptr) ||
        !regular_file(kSwitchHomeSupportHash)))
        return {false, false, "Test HOME applet is incomplete or does not match the manifest."};
    if (!valid_nro(current_path.c_str(), current_size, nullptr))
        return {false, false, "The installed Retro NRO is missing or invalid."};
    hide_legacy_switch_backup(current_path);
    const std::string backup = sibling(current_path, "-backup.nro.bak");
    std::vector<FileSwap> swaps{{kSwitchTestNro, current_path, backup}};
    const std::string support_stage = std::string(kSwitchHomeSupportNso) + ".tater-staged";
    const std::string hash_stage = std::string(kSwitchHomeSupportHash) + ".tater-staged";
    if (update_home) {
        if (!copy_and_check_nso(kSwitchTestHomeNso, support_stage, home_expected, home_hash) ||
            !write_hash_file(hash_stage, home_hash)) {
            std::remove(support_stage.c_str());
            std::remove(hash_stage.c_str());
            return {false, false, "Could not stage the HOME support files."};
        }
        swaps.push_back({kSwitchTestHomeNso, kSwitchHomeNso,
                         std::string(kSwitchHomeNso) + ".tater-backup"});
        swaps.push_back({support_stage, kSwitchHomeSupportNso,
                         std::string(kSwitchHomeSupportNso) + ".tater-backup"});
        swaps.push_back({hash_stage, kSwitchHomeSupportHash,
                         std::string(kSwitchHomeSupportHash) + ".tater-backup"});
    }
    if (!apply_swaps(swaps))
        return {false, false, "Could not install the test build. Current build restored."};
    if (supported() && R_FAILED(envSetNextLoad(current_path.c_str(), current_path.c_str()))) {
        rollback_swaps(swaps, swaps.size());
        return {false, false, "Homebrew loader refused the restart. Current build restored."};
    }
    std::remove(kSwitchTestManifest);
    return {true, true, update_home ? "Retro and HOME applet installed. Restarting..." :
                                    "Test build installed. Restarting Retro..."};
}

UpdateResult restore_previous_build(const std::string &current_path) {
    if (!supported_switch_nro_path(current_path))
        return {false, false, "Launch Retro from its NRO under /switch before restoring."};
    const bool restore_home = home_boot_enabled();
    if (!supported() && !restore_home)
        return {false, false, "This homebrew loader cannot restart into a restored NRO."};
    uint64_t backup_size = 0, current_size = 0;
    const std::string backup = sibling(current_path, "-backup.nro.bak");
    const std::string legacy = sibling(current_path, "-backup.nro");
    const std::string replaced = sibling(current_path, "-replaced.nro.bak");
    const bool modern_valid = valid_nro(backup.c_str(), backup_size, nullptr);
    if (!modern_valid)
        if (!valid_nro(legacy.c_str(), backup_size, nullptr))
            return {false, false, "No valid previous build is saved."};
    const std::string source = modern_valid ? backup : legacy;
    if (!valid_nro(current_path.c_str(), current_size, nullptr))
        return {false, false, "The installed Retro NRO is missing or invalid."};
    std::vector<FileSwap> swaps{{source, current_path, replaced}};
    if (restore_home) {
        const std::string home_backup = std::string(kSwitchHomeNso) + ".tater-backup";
        const std::string support_backup = std::string(kSwitchHomeSupportNso) + ".tater-backup";
        const std::string hash_backup = std::string(kSwitchHomeSupportHash) + ".tater-backup";
        if (!valid_nso(home_backup.c_str(), backup_size, nullptr) ||
            !valid_nso(kSwitchHomeNso, current_size, nullptr) ||
            !valid_nso(support_backup.c_str(), backup_size, nullptr) ||
            !valid_nso(kSwitchHomeSupportNso, current_size, nullptr) ||
            !regular_file(hash_backup) || !regular_file(kSwitchHomeSupportHash))
            return {false, false, "No matching previous HOME applet is saved."};
        swaps.push_back({home_backup, kSwitchHomeNso,
                         std::string(kSwitchHomeNso) + ".tater-replaced"});
        swaps.push_back({support_backup, kSwitchHomeSupportNso,
                         std::string(kSwitchHomeSupportNso) + ".tater-replaced"});
        swaps.push_back({hash_backup, kSwitchHomeSupportHash,
                         std::string(kSwitchHomeSupportHash) + ".tater-replaced"});
    }
    if (!apply_swaps(swaps))
        return {false, false, "Could not restore the previous build."};
    if (supported() && R_FAILED(envSetNextLoad(current_path.c_str(), current_path.c_str()))) {
        rollback_swaps(swaps, swaps.size());
        return {false, false, "Homebrew loader refused the restart. Current build restored."};
    }
    return {true, true, "Previous build restored. Restarting Retro..."};
}

} // namespace tater
