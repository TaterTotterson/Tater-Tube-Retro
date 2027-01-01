#pragma once

#include <cstdint>
#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace tater {

struct CompanionRef {
    std::string role;
    uint64_t title_id = 0;
    uint32_t version = 0;
};

struct Entry {
    std::string title;
    std::string detail;
    std::string path;
    std::string array;
    std::string stream_url;
    std::string art_url;
    std::string game_id;
    std::string system;
    std::string file_id;
    std::string file_name;
    std::string file_version;
    std::string album;
    std::string pick_id;
	std::string category_id;
	std::string media_path;
	std::string media_type;
	std::string nzb_url;
	std::string playstate_id;
	int source_index = 0;
    unsigned duration_seconds = 0;
    bool pick_game = false;
    uint64_t file_size = 0;
    uint64_t application_id = 0;
    bool status_known = false;
    bool installed = false;
    unsigned pending_updates = 0;
    unsigned pending_dlc = 0;
    std::vector<CompanionRef> companions;
    std::vector<Entry> children;
};

struct Result {
    bool ok = false;
    std::string message;
    std::vector<Entry> entries;
};

struct PicksResult {
    bool ok = false;
    bool linked = false;
    std::string message;
    std::string batch_id, watch_id, game_id;
    std::vector<Entry> entries;
};

struct PickArtResult {
    bool pending = false;
    std::vector<unsigned char> watch, play;
};

struct RangeResult {
    bool ok = false;
    std::string message;
    std::vector<unsigned char> bytes;
};

struct PackageInfo {
    bool ok = false;
    std::string message;
    unsigned files = 0;
    struct File {
        std::string name;
        uint64_t offset = 0;
        uint64_t size = 0;
    };
    std::vector<File> contents;
};

struct SwitchPackage {
    Entry entry;
    std::string role;
    uint64_t title_id = 0;
    uint32_t title_version = 0;
};

struct BundleResult {
    bool ok = false;
    std::string message;
    uint64_t application_id = 0;
    std::vector<SwitchPackage> packages;
};

struct RomSystem {
    const char *id;
    const char *title;
    const char *core;
    const char *extensions;
};

struct RomDownload {
    bool ok = false;
    std::string message;
    std::string path;
};

const std::vector<RomSystem> &rom_systems();
std::string rom_core_path(const Entry &entry);
std::string rom_file_path(const Entry &entry);
bool rom_installed(const Entry &entry);
RomDownload download_rom(const std::string &address, const std::string &token,
                         const Entry &entry, const std::atomic_bool &cancel,
                         const std::function<void(uint64_t, uint64_t)> &progress);

bool valid_address(const std::string &address);
bool valid_token(const std::string &token);
bool post_event(const std::string &address, const std::string &token,
                const std::string &route, const std::string &body);
std::string encode_query(const std::string &value);
std::string media_playback_url(const std::string &address, const std::string &token,
                               const std::string &stream_url, unsigned start_seconds = 0);
std::string music_playback_url(const std::string &address, const std::string &token,
                              const std::string &stream_url);
bool tater_linked(const std::string &address, const std::string &token);
struct TaterLinkStatus {
    bool available = false;
    bool linked = false;
};
TaterLinkStatus tater_link_status(const std::string &address, const std::string &token);
PicksResult fetch_picks(const std::string &address, const std::string &token);
PickArtResult fetch_pick_art(const std::string &address, const std::string &token,
                             const std::string &batch_id, const std::string &watch_id,
                             const std::string &game_id);
std::vector<unsigned char> fetch_picks_voice(const std::string &address, const std::string &token,
                                             const std::string &batch_id,
                                             const std::string &watch_id,
                                             const std::string &game_id,
                                             const std::atomic_bool &cancel,
                                             std::string *failure = nullptr);
Result pair_server(const std::string &address, const std::string &pin, std::string &token);
Result fetch_catalog(const std::string &address, const std::string &token,
                     const std::string &path, const std::string &array);
Result prepare_stream(const std::string &address, const std::string &token,
                      const Entry &item, const std::atomic_bool &cancel);
std::vector<unsigned char> fetch_artwork(const std::string &address, const std::string &token,
                                         const std::string &url);
RangeResult read_package_range(const std::string &address, const std::string &token,
                               const Entry &package, uint64_t offset, size_t size);
PackageInfo inspect_nsp(const std::string &address, const std::string &token,
                        const Entry &package);
BundleResult fetch_switch_bundle(const std::string &address, const std::string &token,
                                 const Entry &selected);
RangeResult read_nsp_file_range(const std::string &address, const std::string &token,
                               const Entry &package, const PackageInfo::File &file,
                               uint64_t offset, size_t size);

} // namespace tater
