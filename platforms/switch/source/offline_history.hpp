#pragma once

#include <string>

namespace tater {

// Events remain on the SD card until the paired server accepts them.
bool queue_history(const std::string &address, const std::string &token,
                   const std::string &route, const std::string &json);
unsigned flush_history(const std::string &address, const std::string &token, unsigned limit = 8);
std::string history_json_string(const std::string &value);
bool mark_rom_launch(const std::string &address, const std::string &token,
                     const std::string &game_id, const std::string &system,
                     const std::string &title);
void clear_rom_launch();
void finish_rom_launch(const std::string &address, const std::string &token, bool returned_from_game);

} // namespace tater
