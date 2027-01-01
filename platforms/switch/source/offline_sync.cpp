#include "offline_sync.hpp"
#include "installer.hpp"

#include <switch.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <mutex>
#include <memory>
#include <set>
#include <sys/stat.h>

namespace tater {
namespace {

constexpr const char *kIndex = "sdmc:/switch/tater-tube-retro/offline-selections.bin";
constexpr const char *kMediaRoot = "sdmc:/switch/tater-tube-retro/offline-media";
constexpr const char *kArtRoot = "sdmc:/switch/tater-tube-retro/offline-art";
std::mutex index_mutex;

bool number(FILE *file, uint64_t &value) {
    unsigned char bytes[8];
    if (std::fread(bytes, 1, sizeof(bytes), file) != sizeof(bytes)) return false;
    value = 0;
    for (int i = 7; i >= 0; --i) value = (value << 8) | bytes[i];
    return true;
}

bool write_number(FILE *file, uint64_t value) {
    unsigned char bytes[8];
    for (auto &byte : bytes) { byte = static_cast<unsigned char>(value); value >>= 8; }
    return std::fwrite(bytes, 1, sizeof(bytes), file) == sizeof(bytes);
}

bool string(FILE *file, std::string &value) {
    uint64_t length = 0;
    if (!number(file, length) || length > 4096) return false;
    value.resize(static_cast<size_t>(length));
    return length == 0 || std::fread(&value[0], 1, value.size(), file) == value.size();
}

bool write_string(FILE *file, const std::string &value) {
    return value.size() <= 4096 && write_number(file, value.size()) &&
           (value.empty() || std::fwrite(value.data(), 1, value.size(), file) == value.size());
}

std::string key(const Entry &entry) {
    if (!entry.category_id.empty() && !entry.media_path.empty())
        return "M:" + entry.category_id + ":" + std::to_string(entry.source_index) + ":" + entry.media_path;
    if (!entry.game_id.empty() && !entry.system.empty())
        return "G:" + entry.system + ":" + entry.game_id;
    return {};
}

bool valid(const Entry &entry) {
    if (!entry.category_id.empty())
        return entry.category_id.compare(0, 6, "local:") == 0 &&
               !entry.media_path.empty() && !entry.stream_url.empty() &&
               (entry.media_type == "movie" || entry.media_type == "episode");
    return !entry.game_id.empty() && !entry.system.empty() && !entry.file_id.empty();
}

bool load(std::vector<OfflineSelection> &items) {
    FILE *file = std::fopen(kIndex, "rb");
	if (!file && errno == ENOENT) {
		const std::string previous = std::string(kIndex) + ".previous";
		if (std::rename(previous.c_str(), kIndex) == 0)
			file = std::fopen(kIndex, "rb");
	}
    if (!file) return errno == ENOENT;
    char magic[8]{};
    uint64_t count = 0;
    bool ok = std::fread(magic, 1, 8, file) == 8 &&
              std::memcmp(magic, "TTOFF01\n", 8) == 0 &&
              number(file, count) && count <= 512;
    for (uint64_t i = 0; ok && i < count; ++i) {
        OfflineSelection selected;
        Entry &entry = selected.entry;
        ok = string(file, entry.title) && string(file, entry.detail) &&
             string(file, entry.category_id) && string(file, entry.media_path) &&
             string(file, entry.media_type) && string(file, entry.system) &&
             string(file, entry.game_id) && string(file, entry.file_id) &&
             string(file, entry.file_name) && string(file, entry.file_version) &&
             string(file, entry.stream_url) && string(file, entry.art_url);
        uint64_t source = 0, size = 0, application = 0, duration = 0, complete = 0, bytes = 0;
        ok = ok && number(file, source) && number(file, size) &&
             number(file, application) && number(file, duration) &&
             number(file, complete) && number(file, bytes);
        if (!ok || source > 10000 || size > 1ull << 45 || duration > 1ull << 32 ||
            complete > 1 || !valid(entry) || key(entry).size() > 4096) { ok = false; break; }
        entry.source_index = static_cast<int>(source);
        entry.file_size = size;
        entry.application_id = application;
        entry.duration_seconds = static_cast<unsigned>(duration);
        selected.complete = complete != 0;
        selected.bytes = bytes;
        items.push_back(std::move(selected));
    }
    char extra = 0;
    if (ok) ok = std::fread(&extra, 1, 1, file) == 0 && std::feof(file);
    std::fclose(file);
    if (!ok) items.clear();
    return ok;
}

bool save(const std::vector<OfflineSelection> &items) {
    const std::string part = std::string(kIndex) + ".part";
    FILE *file = std::fopen(part.c_str(), "wb");
    if (!file) return false;
    bool ok = std::fwrite("TTOFF01\n", 1, 8, file) == 8 && write_number(file, items.size());
    for (const auto &selected : items) {
        const Entry &entry = selected.entry;
        ok = ok && write_string(file, entry.title) && write_string(file, entry.detail) &&
             write_string(file, entry.category_id) && write_string(file, entry.media_path) &&
             write_string(file, entry.media_type) && write_string(file, entry.system) &&
             write_string(file, entry.game_id) && write_string(file, entry.file_id) &&
             write_string(file, entry.file_name) && write_string(file, entry.file_version) &&
             write_string(file, entry.stream_url) && write_string(file, entry.art_url) &&
             write_number(file, static_cast<uint64_t>(entry.source_index)) &&
             write_number(file, entry.file_size) && write_number(file, entry.application_id) &&
             write_number(file, entry.duration_seconds) &&
             write_number(file, selected.complete ? 1 : 0) && write_number(file, selected.bytes);
        if (!ok) break;
    }
    if (std::fclose(file) != 0) ok = false;
	if (ok) {
		const std::string previous = std::string(kIndex) + ".previous";
		std::remove(previous.c_str());
		const bool had_index = std::rename(kIndex, previous.c_str()) == 0;
		if (std::rename(part.c_str(), kIndex) == 0) {
			std::remove(previous.c_str());
			return true;
		}
		if (had_index) std::rename(previous.c_str(), kIndex);
	}
    std::remove(part.c_str());
    return false;
}

uint64_t hash_key(const std::string &value) {
    uint64_t hash = 14695981039346656037ull;
    for (unsigned char byte : value) { hash ^= byte; hash *= 1099511628211ull; }
    return hash;
}

std::string artwork_path(const Entry &entry, const char *kind) {
    std::string path = entry.media_path;
    std::replace(path.begin(), path.end(), '\\', '/');
    if (std::strcmp(kind, "series-poster") == 0) {
        const size_t slash = path.find('/');
        if (slash == std::string::npos) return {};
        path.resize(slash);
    } else if (std::strcmp(kind, "season-poster") == 0) {
        const size_t first = path.find('/');
        if (first == std::string::npos) return {};
        const size_t second = path.find('/', first + 1);
        if (second == std::string::npos) return {};
        path.resize(second);
    }
    if (path.empty()) return {};
    const std::string identity = entry.category_id + ':' +
        std::to_string(entry.source_index) + ':' + kind + ':' + path;
    char name[32];
    std::snprintf(name, sizeof(name), "%016llx.art",
                  static_cast<unsigned long long>(hash_key(identity)));
    return std::string(kArtRoot) + '/' + name;
}

bool cached_art(const std::string &path) {
    struct stat info{};
    return !path.empty() && stat(path.c_str(), &info) == 0 &&
           S_ISREG(info.st_mode) && info.st_size > 0 && info.st_size <= 3 * 1024 * 1024;
}

void cache_art(const std::string &address, const std::string &token,
               const Entry &entry, const char *kind) {
    const std::string target = artwork_path(entry, kind);
    if (target.empty() || cached_art(target)) return;
    std::string path = entry.media_path;
    std::replace(path.begin(), path.end(), '\\', '/');
    if (std::strcmp(kind, "series-poster") == 0)
        path.resize(path.find('/'));
    else if (std::strcmp(kind, "season-poster") == 0)
        path.resize(path.find('/', path.find('/') + 1));
    const std::string url = std::strcmp(kind, "poster") == 0 && !entry.art_url.empty() ?
        entry.art_url : "/api/v1/player/artwork/local?category_id=" + encode_query(entry.category_id) +
        "&source=" + std::to_string(entry.source_index) + "&path=" + encode_query(path) +
        "&kind=" + kind + "&thumbnail=poster";
    const auto bytes = fetch_artwork(address, token, url);
    const bool image = bytes.size() >= 8 &&
        ((bytes[0] == 0xff && bytes[1] == 0xd8) ||
         (bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' && bytes[3] == 'G'));
    if (!image) return;
    mkdir(kArtRoot, 0755);
    const std::string part = target + ".part";
    FILE *file = std::fopen(part.c_str(), "wb");
    if (!file) return;
    const bool written = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    const bool closed = std::fclose(file) == 0;
    if (!written || !closed || std::rename(part.c_str(), target.c_str()) != 0)
        std::remove(part.c_str());
}

} // namespace

std::vector<OfflineSelection> offline_selections() {
    std::lock_guard<std::mutex> lock(index_mutex);
    std::vector<OfflineSelection> items;
    (void)load(items);
    return items;
}

bool offline_chosen(const OfflineSelection &item) {
    return !(!item.entry.system.empty() && item.complete && item.bytes == UINT64_MAX);
}

bool offline_selected(const Entry &entry) {
    const std::string wanted = key(entry);
    if (wanted.empty()) return false;
    for (const auto &selected : offline_selections())
        if (offline_chosen(selected) && key(selected.entry) == wanted) return true;
    return false;
}

bool offline_toggle(const Entry &entry) {
    if (!valid(entry)) return false;
    std::lock_guard<std::mutex> lock(index_mutex);
    std::vector<OfflineSelection> items;
    if (!load(items)) return false;
    const std::string wanted = key(entry);
    const auto existing = std::find_if(items.begin(), items.end(), [&](const auto &item) {
        return key(item.entry) == wanted;
    });
    if (existing != items.end()) {
        if (!offline_chosen(*existing)) existing->bytes = 0;
        else if (existing->entry.system.size() && existing->complete) existing->bytes = UINT64_MAX;
        else items.erase(existing);
    }
    else if (items.size() < 512) items.push_back({entry, false, 0});
    else return false;
    return save(items);
}

bool offline_clear_all() {
    std::lock_guard<std::mutex> lock(index_mutex);
    DIR *directory = opendir(kMediaRoot);
    if (directory) {
        bool ok = true;
        for (dirent *item = readdir(directory); item; item = readdir(directory)) {
            const std::string name = item->d_name;
            const bool generated = name.size() == 20 && name.substr(16) == ".mp4" &&
                std::all_of(name.begin(), name.begin() + 16, [](unsigned char ch) {
                    return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
                });
            if (generated && std::remove((std::string(kMediaRoot) + "/" + name).c_str()) != 0)
                ok = false;
        }
        closedir(directory);
        if (!ok) return false;
    } else if (errno != ENOENT) return false;
    DIR *art = opendir(kArtRoot);
    if (art) {
        bool ok = true;
        for (dirent *item = readdir(art); item; item = readdir(art)) {
            const std::string name = item->d_name;
            const bool generated = name.size() == 20 && name.substr(16) == ".art" &&
                std::all_of(name.begin(), name.begin() + 16, [](unsigned char ch) {
                    return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
                });
            if (generated && std::remove((std::string(kArtRoot) + "/" + name).c_str()) != 0)
                ok = false;
        }
        closedir(art);
        if (!ok) return false;
    } else if (errno != ENOENT) return false;
    std::vector<OfflineSelection> items;
    if (!load(items)) return false;
    std::vector<OfflineSelection> retained;
    for (auto &item : items) {
        if (item.entry.system.empty() || !item.complete) continue;
        item.bytes = UINT64_MAX;
        retained.push_back(std::move(item));
    }
    return save(retained);
}

bool offline_complete(const Entry &entry, uint64_t bytes) {
    std::lock_guard<std::mutex> lock(index_mutex);
    std::vector<OfflineSelection> items;
    if (!load(items)) return false;
    const std::string wanted = key(entry);
    for (auto &item : items)
        if (key(item.entry) == wanted) {
            item.complete = true;
            item.bytes = bytes;
            return save(items);
        }
    return false;
}

bool offline_record_installed_game(const Entry &entry) {
    if (!valid(entry) ||
        (entry.system == "switch" && !entry.application_id) ||
        (entry.system != "switch" && !rom_installed(entry))) return false;
    std::lock_guard<std::mutex> lock(index_mutex);
    std::vector<OfflineSelection> items;
    if (!load(items)) return false;
    const std::string wanted = key(entry);
    for (auto &item : items) {
        if (key(item.entry) != wanted) continue;
        // A current Sync Offline choice owns its selection state. Refresh its
        // display metadata, but do not silently mark a new selection complete.
        if (entry.title.empty() || item.entry.title == entry.title) return true;
        item.entry.title = entry.title;
        return save(items);
    }
    if (items.size() >= 512) return false;
    items.push_back({entry, true, UINT64_MAX});
    return save(items);
}

bool offline_pinned_rom(const std::string &path) {
    for (const auto &item : offline_selections())
        if (offline_chosen(item) && !item.entry.system.empty() && item.entry.system != "switch" &&
            rom_file_path(item.entry) == path) return true;
    return false;
}

bool offline_pinned_application(uint64_t application_id) {
    for (const auto &item : offline_selections())
        if (offline_chosen(item) && item.entry.application_id && item.entry.application_id == application_id) return true;
    return false;
}

std::string offline_media_file(const Entry &entry) {
    if (entry.category_id.empty() || entry.media_path.empty()) return {};
    char name[32];
    std::snprintf(name, sizeof(name), "%016llx.mp4",
                  static_cast<unsigned long long>(hash_key(key(entry))));
    return std::string(kMediaRoot) + "/" + name;
}

void offline_cache_media_artwork(const std::string &address, const std::string &token,
                                 const Entry &entry) {
    if (entry.category_id.empty() || entry.media_path.empty() ||
        (entry.media_type != "movie" && entry.media_type != "episode")) return;
    cache_art(address, token, entry, "poster");
    if (entry.media_type == "episode") {
        cache_art(address, token, entry, "series-poster");
        cache_art(address, token, entry, "season-poster");
    }
}

void offline_cache_missing_artwork(const std::string &address, const std::string &token,
                                   const std::atomic_bool &cancel) {
    unsigned checked = 0;
    for (const auto &selected : offline_selections()) {
        if (cancel || checked >= 12) break;
        if (!selected.complete || selected.entry.category_id.empty() ||
            !cached_art(artwork_path(selected.entry, "poster")) ||
            (selected.entry.media_type == "episode" &&
             (!cached_art(artwork_path(selected.entry, "series-poster")) ||
              !cached_art(artwork_path(selected.entry, "season-poster"))))) {
            if (!selected.complete || selected.entry.category_id.empty()) continue;
            offline_cache_media_artwork(address, token, selected.entry);
            ++checked;
        }
    }
}

std::vector<Entry> offline_library_items() {
    std::vector<Entry> rows;
    std::set<uint64_t> applications;
    std::set<std::string> roms;
    for (const auto &selected : offline_selections()) {
        Entry entry = selected.entry;
        if (!entry.category_id.empty()) {
            const std::string path = offline_media_file(entry);
            struct stat info{};
            if (!selected.complete || path.empty() || stat(path.c_str(), &info) != 0 ||
                !S_ISREG(info.st_mode) || static_cast<uint64_t>(info.st_size) != selected.bytes)
                continue;
            entry.stream_url = path;
            const std::string art = artwork_path(entry, "poster");
            entry.art_url = cached_art(art) ? art : std::string{};
            entry.detail = entry.media_type == "episode" ? "Offline episode" : "Offline movie";
        } else if (entry.system == "switch") {
            if (!entry.application_id || (entry.application_id & 0xfff)) continue;
            std::vector<Entry> one{entry};
            if (!refresh_switch_game_status(one) || !one[0].installed) continue;
            entry = std::move(one[0]);
            applications.insert(entry.application_id);
        } else if (!rom_installed(entry)) continue;
        else {
            entry.installed = true; entry.status_known = true; entry.detail = "Offline ROM";
            roms.insert(rom_file_path(entry));
        }
        rows.push_back(std::move(entry));
    }
    // Native titles can have been installed before Retro was paired. Read the
    // console's actual application records rather than the sync selection list.
    if (R_SUCCEEDED(nsInitialize())) {
        std::array<NsApplicationRecord, 128> batch{};
        std::unique_ptr<NsApplicationControlData> control(new NsApplicationControlData{});
        for (s32 offset = 0; offset < 2048; offset += s32(batch.size())) {
            s32 count = 0;
            if (R_FAILED(nsListApplicationRecord(batch.data(), batch.size(), offset, &count)) ||
                count < 0 || count > s32(batch.size())) break;
            for (s32 i = 0; i < count; ++i) {
                const uint64_t id = batch[i].application_id;
                // Application IDs end in 000. Update IDs end in 800 and DLC
                // IDs use another suffix; neither is a separate playable row.
                if (!id || (id & 0xfff) || !applications.insert(id).second) continue;
                Entry game;
                game.system = "switch";
                game.application_id = id;
                game.installed = game.status_known = true;
                game.detail = "Installed Switch game";
                char fallback[32];
                std::snprintf(fallback, sizeof(fallback), "%016llX",
                              static_cast<unsigned long long>(id));
                game.title = fallback;
                game.game_id = game.file_id = fallback;
                u64 actual = 0;
                if (R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_Storage,
                    id, control.get(), sizeof(*control), &actual))) {
                    NacpLanguageEntry *language = nullptr;
                    if (R_SUCCEEDED(nacpGetLanguageEntry(&control->nacp, &language)) &&
                        language && language->name[0])
                        game.title.assign(language->name,
                                          strnlen(language->name, sizeof(language->name)));
                }
                rows.push_back(std::move(game));
            }
            if (count < s32(batch.size())) break;
        }
        nsExit();
    }
    // ROMs downloaded by Game Center before Sync Offline existed still have a
    // ROM file and verified version marker. Show them even without a selection.
    for (const auto &system : rom_systems()) {
        const std::string folder = std::string("sdmc:/switch/tater-tube-retro/roms/") + system.id;
        DIR *directory = opendir(folder.c_str());
        if (!directory) continue;
        for (dirent *item = readdir(directory); item; item = readdir(directory)) {
            const std::string name = item->d_name;
            const size_t dot = name.rfind('.');
            if (dot == std::string::npos || !dot || name.size() > 90 ||
                name.substr(dot) == ".version" || name.substr(dot) == ".part") continue;
            const std::string path = folder + '/' + name;
            if (roms.count(path)) continue;
            struct stat info{};
            if (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode) || info.st_size <= 0) continue;
            FILE *marker = std::fopen((path + ".version").c_str(), "rb");
            if (!marker) continue;
            char version[128]{};
            const bool marked = std::fgets(version, sizeof(version), marker) != nullptr;
            std::fclose(marker);
            if (!marked) continue;
            const size_t length = std::strlen(version);
            if (!length || version[length - 1] != '\n') continue;
            Entry game;
            game.system = system.id;
            game.game_id = game.file_id = name.substr(0, dot);
            game.file_name = name;
            game.file_version.assign(version, length - 1);
            game.file_size = uint64_t(info.st_size);
            game.title = game.file_id;
            game.detail = "Offline ROM";
            game.installed = game.status_known = true;
            if (rom_file_path(game) != path) continue;
            roms.insert(path);
            rows.push_back(std::move(game));
        }
        closedir(directory);
    }
    return rows;
}

std::vector<Entry> offline_library() {
    auto available = offline_library_items();
    Entry tube, movies, shows, games;
    tube.title = "The Tube";
    tube.detail = "Downloaded movies and episodes";
    movies.title = "Movies";
    shows.title = "TV Shows";
    games.title = "Game Center";
    games.detail = "Games installed on this Switch";
    auto child = [](Entry &parent, const std::string &title) -> Entry & {
        for (auto &row : parent.children)
            if (row.title == title) return row;
        Entry row;
        row.title = title;
        parent.children.push_back(std::move(row));
        return parent.children.back();
    };
    auto folder = [](const std::string &path, unsigned level) {
        size_t end = path.find_last_of("/\\");
        while (level-- && end != std::string::npos)
            end = path.find_last_of("/\\", end ? end - 1 : 0);
        if (end == std::string::npos) return std::string();
        const size_t previous = end ? path.find_last_of("/\\", end - 1) : std::string::npos;
        return path.substr(previous == std::string::npos ? 0 : previous + 1,
                           end - (previous == std::string::npos ? 0 : previous + 1));
    };
    for (auto &entry : available) {
        if (entry.media_type == "movie") movies.children.push_back(std::move(entry));
        else if (entry.media_type == "episode") {
            const std::string season = folder(entry.media_path, 0);
            const std::string show = folder(entry.media_path, 1);
            Entry &series = child(shows, show.empty() ? "Downloaded Episodes" : show);
            const std::string series_art = artwork_path(entry, "series-poster");
            if (series.art_url.empty() && cached_art(series_art)) series.art_url = series_art;
            series.media_type = "show";
            Entry &season_row = child(series, season.empty() ? "Episodes" : season);
            const std::string season_art = artwork_path(entry, "season-poster");
            if (season_row.art_url.empty() && cached_art(season_art)) season_row.art_url = season_art;
            season_row.media_type = "season";
            season_row.children.push_back(std::move(entry));
        } else if (!entry.system.empty()) {
            std::string title = entry.system == "switch" ? "Switch Games" : entry.system;
            if (entry.system != "switch")
                for (const auto &system : rom_systems())
                    if (entry.system == system.id) { title = system.title; break; }
            child(games, title).children.push_back(std::move(entry));
        }
    }
    std::vector<Entry> root;
    if (!movies.children.empty()) tube.children.push_back(std::move(movies));
    if (!shows.children.empty()) tube.children.push_back(std::move(shows));
    if (!tube.children.empty()) root.push_back(std::move(tube));
    std::stable_sort(games.children.begin(), games.children.end(),
                     [](const Entry &left, const Entry &right) {
                         return left.title == "Switch Games" && right.title != "Switch Games";
                     });
    if (!games.children.empty()) root.push_back(std::move(games));
    return root;
}

} // namespace tater
