#include "offline_history.hpp"
#include "client.hpp"

#include <switch.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <vector>
#include <ctime>

namespace tater {
namespace {

constexpr const char *kDirectory = "sdmc:/switch/tater-tube-retro/history-events";
constexpr const char *kRomMarker = "sdmc:/switch/tater-tube-retro/rom-session.bin";
std::mutex history_mutex;
unsigned sequence = 0;

unsigned long long token_hash(const std::string &token) {
    unsigned long long value = 14695981039346656037ull;
    for (unsigned char byte : token) { value ^= byte; value *= 1099511628211ull; }
    return value;
}

std::vector<std::string> files() {
    std::vector<std::string> result;
    DIR *dir = opendir(kDirectory);
    if (!dir) return result;
    for (dirent *entry = readdir(dir); entry; entry = readdir(dir)) {
        const std::string name = entry->d_name;
        if (name.size() > 5 && name.compare(name.size() - 5, 5, ".json") == 0)
            result.push_back(name);
    }
    closedir(dir);
    std::sort(result.begin(), result.end());
    return result;
}

} // namespace

std::string history_json_string(const std::string &value) {
    std::string escaped = "\"";
    static const char hex[] = "0123456789abcdef";
    for (unsigned char c : value) {
        if (c == '"' || c == '\\') { escaped += '\\'; escaped += char(c); }
        else if (c < 32) {
            escaped += "\\u00";
            escaped += hex[c >> 4]; escaped += hex[c & 15];
        } else escaped += char(c);
    }
    return escaped + '"';
}

bool queue_history(const std::string &address, const std::string &token,
                   const std::string &route, const std::string &json) {
    if (!valid_address(address) || !valid_token(token) || route.empty() || route[0] != '/' ||
        route.find('\n') != std::string::npos || json.empty() || json.size() > 4096) return false;
    std::lock_guard<std::mutex> lock(history_mutex);
    mkdir("sdmc:/switch/tater-tube-retro", 0755);
    mkdir(kDirectory, 0755);
    if (files().size() >= 2048) return false;
    char name[160];
    std::snprintf(name, sizeof(name), "%s/%016llx-%016llx-%04x.json", kDirectory,
                  static_cast<unsigned long long>(time(nullptr)),
                  static_cast<unsigned long long>(svcGetSystemTick()), ++sequence & 0xffffu);
    const std::string part = std::string(name) + ".part";
    FILE *file = std::fopen(part.c_str(), "wb");
    if (!file) return false;
    const std::string body = address + "\n" + std::to_string(token_hash(token)) + "\n" + route + "\n" + json;
    bool ok = std::fwrite(body.data(), 1, body.size(), file) == body.size();
    if (std::fclose(file) != 0) ok = false;
    if (ok && std::rename(part.c_str(), name) == 0) return true;
    std::remove(part.c_str());
    return false;
}

unsigned flush_history(const std::string &address, const std::string &token, unsigned limit) {
    if (!valid_address(address) || !valid_token(token)) return 0;
    unsigned delivered = 0;
    const std::string identity = address + "\n" + std::to_string(token_hash(token)) + "\n";
    for (const std::string &name : files()) {
        if (delivered >= limit) break;
        const std::string path = std::string(kDirectory) + "/" + name;
        std::string event;
        {
            std::lock_guard<std::mutex> lock(history_mutex);
            FILE *file = std::fopen(path.c_str(), "rb");
            if (!file) continue;
            char buffer[8192];
            const size_t size = std::fread(buffer, 1, sizeof(buffer), file);
            std::fclose(file);
            if (size == sizeof(buffer)) continue;
            event.assign(buffer, size);
        }
        if (event.compare(0, identity.size(), identity) != 0) continue;
        const size_t route_start = identity.size();
        const size_t split = event.find('\n', route_start);
        if (split == std::string::npos) continue;
        const std::string route = event.substr(route_start, split - route_start);
        const std::string body = event.substr(split + 1);
        if (!post_event(address, token, route, body)) break;
        {
            std::lock_guard<std::mutex> lock(history_mutex);
            std::remove(path.c_str());
        }
        ++delivered;
    }
    return delivered;
}

bool mark_rom_launch(const std::string &address, const std::string &token,
                     const std::string &game_id, const std::string &system,
                     const std::string &title) {
    if (!valid_address(address) || !valid_token(token) || game_id.empty() ||
        system.empty() || title.empty()) return false;
    const std::string data = std::string("TTROM01") + '\0' + address + '\0' +
        std::to_string(token_hash(token)) + '\0' + game_id + '\0' + system + '\0' +
        title + '\0' + std::to_string(time(nullptr)) + '\0' +
        std::to_string(svcGetSystemTick()) + '\0';
    if (data.size() > 4096) return false;
    const std::string part = std::string(kRomMarker) + ".part";
    FILE *file = std::fopen(part.c_str(), "wb");
    if (!file) return false;
    bool ok = std::fwrite(data.data(), 1, data.size(), file) == data.size();
    if (std::fclose(file) != 0) ok = false;
    if (ok && std::rename(part.c_str(), kRomMarker) == 0) return true;
    std::remove(part.c_str());
    return false;
}

void clear_rom_launch() { std::remove(kRomMarker); }

void finish_rom_launch(const std::string &address, const std::string &token, bool returned_from_game) {
    FILE *file = std::fopen(kRomMarker, "rb");
    if (!file) return;
    char bytes[4096];
    const size_t size = std::fread(bytes, 1, sizeof(bytes), file);
    std::fclose(file);
    if (!returned_from_game || size == sizeof(bytes)) { clear_rom_launch(); return; }
    const std::string data(bytes, size);
    std::vector<std::string> fields;
    size_t pos = 0;
    while (pos < data.size() && fields.size() < 8) {
        const size_t end = data.find('\0', pos);
        if (end == std::string::npos) break;
        fields.push_back(data.substr(pos, end - pos));
        pos = end + 1;
    }
    if (fields.size() != 8 || fields[0] != "TTROM01" || fields[1] != address ||
        fields[2] != std::to_string(token_hash(token))) { clear_rom_launch(); return; }
    const long long started = std::strtoll(fields[6].c_str(), nullptr, 10);
    const long long elapsed = static_cast<long long>(time(nullptr)) - started;
    if (started <= 0 || elapsed < 0 || elapsed > 12 * 3600) { clear_rom_launch(); return; }
    const std::string session = "switch-rom-" + fields[7];
    const std::string json = "{\"session_id\":" + history_json_string(session) +
        ",\"started_at_ms\":" + std::to_string(started * 1000) +
        ",\"state\":\"stopped\",\"game_id\":" + history_json_string(fields[3]) +
        ",\"title\":" + history_json_string(fields[5]) +
        ",\"system\":" + history_json_string(fields[4]) +
        ",\"elapsed_seconds\":" + std::to_string(elapsed) + "}";
    if (queue_history(address, token, "/api/v1/player/games/playback", json)) clear_rom_launch();
}

} // namespace tater
