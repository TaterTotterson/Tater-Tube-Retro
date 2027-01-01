#pragma once

#include "client.hpp"

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace tater {

struct OfflineSelection {
    Entry entry;
    bool complete = false;
    uint64_t bytes = 0;
};

std::vector<OfflineSelection> offline_selections();
bool offline_selected(const Entry &entry);
bool offline_chosen(const OfflineSelection &item);
bool offline_toggle(const Entry &entry);
bool offline_clear_all();
bool offline_complete(const Entry &entry, uint64_t bytes);
bool offline_record_installed_game(const Entry &entry);
bool offline_pinned_rom(const std::string &path);
bool offline_pinned_application(uint64_t application_id);
std::string offline_media_file(const Entry &entry);
void offline_cache_media_artwork(const std::string &address, const std::string &token,
                                 const Entry &entry);
void offline_cache_missing_artwork(const std::string &address, const std::string &token,
                                   const std::atomic_bool &cancel);
std::vector<Entry> offline_library();
std::vector<Entry> offline_library_items();

struct OfflineTransfer {
    bool ok = false;
    std::string message;
    uint64_t bytes = 0;
};

OfflineTransfer offline_download_media(const std::string &address, const std::string &token,
                                       const Entry &entry, const std::atomic_bool &cancel,
                                       const std::function<void(const std::string &, uint64_t, uint64_t)> &progress);

} // namespace tater
