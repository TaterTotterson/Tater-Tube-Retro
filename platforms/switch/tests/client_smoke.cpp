#include "../source/client.hpp"
#include "../source/game_storage.hpp"

#include <cassert>
#include <atomic>
#include <cstdio>
#include <string>
#include <sys/stat.h>

// Network smoke tests do not access the Switch title database or SD reclaim path.
namespace tater {
bool record_managed_rom(const std::string &) { return true; }
bool ensure_game_space(uint64_t, const std::string &, uint64_t,
                       const std::atomic_bool &, const std::function<void(const std::string &)> &,
                       std::string &) { return true; }
bool offline_complete(const Entry &, uint64_t) { return true; }
std::string offline_media_file(const Entry &) { return {}; }
}

int main(int argc, char **argv) {
    assert(argc == 2);
    const std::string address = std::string("127.0.0.1:") + argv[1];
    assert(tater::valid_address(address));
    assert(!tater::valid_address("127.0.0.1:0"));
    assert(tater::encode_query("local:movie") == "local%3Amovie");

    std::string token;
    auto paired = tater::pair_server(address, "123456", token);
    assert(paired.ok);
    assert(tater::valid_token(token));
    const std::string movie = tater::media_playback_url(address, token,
        "/api/tater/local/stream?category_id=movies&path=clip.mp4");
    assert(movie.find("http://" + address + "/api/tater/local/stream?") == 0);
    assert(movie.find("player_token=" + token) != std::string::npos);
    assert(movie.find("profile=hdmi_720p") != std::string::npos);
    assert(tater::media_playback_url(address, token,
        "http://192.0.2.1/api/tater/local/stream?path=clip.mp4").empty());
    assert(tater::media_playback_url(address, token,
        "http://" + address + "/api/tater/tv/channel/01/playlist.m3u8?player_token=" + token)
        .find("profile=hdmi_720p") != std::string::npos);
    const std::string ota_url = tater::media_playback_url(address, token,
        "/api/tater/ota/stream?channel=4.1");
    assert(ota_url.find("player_token=" + token) != std::string::npos);
    assert(ota_url.find("retro_output=switch-mpegts-v1") != std::string::npos);
    const std::string public_path = "/api/v1/player/public-access/PL_sample_123/aBCd_ef-gh1/stream?quality=480";
    assert(tater::media_playback_url(address, token, public_path) ==
        "http://" + address + public_path + "&retro_output=switch-mpegts-v1");
    assert(tater::media_playback_url(address, token,
        "http://192.0.2.1" + public_path).empty());
    const std::string music = tater::music_playback_url(address, token,
        "http://" + address + "/api/tater/local/stream?path=track.flac");
    assert(music.find("transcode=1&profile=audio_sync") != std::string::npos);
    assert(music.find("player_token=" + token) != std::string::npos);
    assert(tater::music_playback_url(address, token,
        "http://192.0.2.1/api/tater/local/stream?path=track.flac").empty());

    auto categories = tater::fetch_catalog(address, token,
        "/api/tater/usenet/catalog?xbox_browse=1", "categories");
    assert(categories.ok);
    assert(categories.entries.size() == 2);
    assert(categories.entries[0].title == "Tube TV");
    assert(categories.entries[0].path == "/api/tater/tv/lineup?summary=1");
    assert(categories.entries[0].array == "channels");
    assert(categories.entries[1].title == "Local media");
    assert(categories.entries[1].children.size() == 1);
    assert(categories.entries[1].children[0].path.find("category_id=local%3Amovies") != std::string::npos);
    auto local_sections = tater::fetch_catalog(address, token,
        "/api/tater/usenet/catalog?xbox_browse=1", "local_categories");
    assert(local_sections.ok && local_sections.entries.size() == 1);
    assert(local_sections.entries[0].title == "Movies");
    auto stream_sections = tater::fetch_catalog(address, token,
        "/api/tater/usenet/catalog", "stream_categories");
    assert(stream_sections.ok && stream_sections.entries.size() == 5);
    assert(stream_sections.entries[0].array == "stream_search");
    assert(stream_sections.entries[1].path.find("watch-again") != std::string::npos);
    assert(stream_sections.entries[2].children[0].path ==
           "/api/tater/usenet/discover?catalog=movie%3Atop");
    assert(stream_sections.entries[3].children[0].path ==
           "/api/tater/usenet/trending?category=movie&period=today");
    assert(stream_sections.entries[4].title == "Movies");
    auto discovery = tater::fetch_catalog(address, token,
        stream_sections.entries[2].children[0].path, "items");
    assert(discovery.ok && discovery.entries.size() == 1);
    assert(discovery.entries[0].path == "/api/tater/usenet/search?q=Discovery%20Movie");
    auto stream_items = tater::fetch_catalog(address, token,
        stream_sections.entries[4].path, "items");
    assert(stream_items.ok && stream_items.entries.size() == 1);
    assert(stream_items.entries[0].nzb_url == "https://indexer.example/get?id=7");
    std::atomic_bool stream_cancel{false};
    auto prepared = tater::prepare_stream(address, token, stream_items.entries[0], stream_cancel);
    assert(prepared.ok && prepared.entries.size() == 1);
    assert(prepared.entries[0].playstate_id == "nzb-7");
    const std::string stream_url = tater::media_playback_url(address, token,
        prepared.entries[0].stream_url);
    assert(stream_url.find("/api/files/stream?path=movie.mkv") != std::string::npos);
    assert(stream_url.find("transcode=1&profile=hdmi_720p&codec=h264") != std::string::npos);
    assert(tater::media_playback_url(address, token,
        "/api/files/stream?path=movie.mkv&player_token=wrong").empty());

    auto movies = tater::fetch_catalog(address, token,
        "/api/tater/usenet/items?category_id=local%3Amovies&xbox_browse=1", "items");
    assert(movies.ok && movies.entries.size() == 1);
    assert(movies.entries[0].path.find("path=Season%201") != std::string::npos);
    assert(movies.entries[0].art_url == "/api/test-art.png");
    auto episodes = tater::fetch_catalog(address, token, movies.entries[0].path, "items");
    assert(episodes.ok && episodes.entries.size() == 1);
    assert(episodes.entries[0].path.empty());
    assert(!episodes.entries[0].stream_url.empty());

    // Lightweight browse rows have mediaType but no type=localFolder.
    auto shows = tater::fetch_catalog(address, token,
        "/api/tater/usenet/items?category_id=local-discover%3Aseries&xbox_browse=1&full=1", "items");
    assert(shows.ok && shows.entries.size() == 1);
    assert(shows.entries[0].path ==
        "/api/tater/usenet/items?category_id=local%3Atv&source=1&path=Example%20Show&xbox_browse=1");
    auto seasons = tater::fetch_catalog(address, token, shows.entries[0].path, "items");
    assert(seasons.ok && seasons.entries.size() == 1);
    assert(seasons.entries[0].path ==
        "/api/tater/usenet/items?category_id=local%3Atv&source=1&path=Example%20Show%2FSeason%201&xbox_browse=1");
    auto show_episodes = tater::fetch_catalog(address, token, seasons.entries[0].path, "items");
    assert(show_episodes.ok && show_episodes.entries.size() == 1);
    assert(show_episodes.entries[0].path.empty() && !show_episodes.entries[0].stream_url.empty());

    auto channels = tater::fetch_catalog(address, token,
        "/api/tater/tv/lineup?summary=1", "channels");
    assert(channels.ok && channels.entries.size() == 1);
    assert(channels.entries[0].title == "01  Test Channel");
    assert(channels.entries[0].art_url == "/api/test-art.png");
    assert(tater::fetch_artwork(address, token, channels.entries[0].art_url) ==
           std::vector<unsigned char>({'a','r','t','-','b','y','t','e','s'}));
    assert(tater::fetch_artwork(address, token, "http://192.0.2.1/api/test-art.png").empty());
    auto ota = tater::fetch_catalog(address, token, "/api/tater/ota/lineup", "channels");
    assert(ota.ok && ota.entries.size() == 1);
    assert(ota.entries[0].title == "4.1  Local News");
    assert(tater::media_playback_url(address, token, ota.entries[0].stream_url) == ota_url);
    auto playlists = tater::fetch_catalog(address, token,
        "/api/v1/player/public-access", "playlists");
    assert(playlists.ok && playlists.entries.size() == 1);
    assert(playlists.entries[0].title == "Community Videos");
    auto public_items = tater::fetch_catalog(address, token,
        playlists.entries[0].path, playlists.entries[0].array);
    assert(public_items.ok && public_items.entries.size() == 1);
    assert(public_items.entries[0].title == "Community Film");
    assert(public_items.entries[0].stream_url == public_path);
    auto tracks = tater::fetch_catalog(address, token,
        "/api/tater/music/tracks?album_id=album-1", "tracks");
    assert(tracks.ok && tracks.entries.size() == 1);
    assert(tracks.entries[0].album == "Album" && tracks.entries[0].duration_seconds == 91);
    auto albums = tater::fetch_catalog(address, token,
        "/api/tater/music/albums?category_id=local%3Aswitch-music-test", "albums");
    assert(albums.ok && albums.entries.size() == 1);
    assert(albums.entries[0].title == "Retro Test");
    assert(albums.entries[0].path ==
        "/api/tater/music/tracks?album_id=music%3Ac3dpdGNoLW11c2ljLXRlc3Q%3A0%3AUmV0cm8gVGVzdA");
    auto live_shape_tracks = tater::fetch_catalog(address, token, albums.entries[0].path, "tracks");
    assert(live_shape_tracks.ok && live_shape_tracks.entries.size() == 1);
    assert(live_shape_tracks.entries[0].path.empty());
    assert(!live_shape_tracks.entries[0].stream_url.empty());
    assert(tater::tater_linked(address, token));
    const auto link = tater::tater_link_status(address, token);
    assert(link.available && link.linked);
    auto picks = tater::fetch_picks(address, token);
    assert(picks.ok && picks.linked && picks.entries.size() == 2);
    assert(picks.batch_id == "batch-1" && picks.watch_id == "watch-1" && picks.game_id == "game-1");
    assert(!picks.entries[0].pick_game && picks.entries[0].title == "Test Film");
    assert(picks.entries[1].pick_game && picks.entries[1].application_id == 0x0100D870045B6000);
    auto pick_art = tater::fetch_pick_art(address, token, picks.batch_id,
                                          picks.watch_id, picks.game_id);
    assert(pick_art.watch == std::vector<unsigned char>({'w','a','t','c','h','-','a','r','t'}));
    assert(pick_art.play == std::vector<unsigned char>({'p','l','a','y','-','a','r','t'}));
    std::atomic_bool voice_cancel{false};
    auto voice = tater::fetch_picks_voice(address, token, picks.batch_id,
        picks.watch_id, picks.game_id, voice_cancel);
    assert(voice.size() == 5 * 1024 * 1024 + 4 && voice[0] == 'R');

    auto games = tater::fetch_catalog(address, token,
        "/api/v1/player/games/catalog?system=switch&xbox_browse=1&switch_base=1", "games");
    assert(games.ok);
    assert(games.entries.size() == 1);
    assert(games.entries[0].title == "Sample Game");
    assert(games.entries[0].children.empty());
    assert(games.entries[0].file_id == "file-1");
    assert(games.entries[0].file_size == 4096);
    assert(games.entries[0].application_id == 0x0100D870045B6000);
    assert(games.entries[0].companions.size() == 1);
    auto bundle = tater::fetch_switch_bundle(address, token, games.entries[0]);
    assert(bundle.ok && bundle.packages.size() == 2);
    assert(bundle.packages[0].role == "base" && bundle.packages[1].role == "update");
    assert(bundle.packages[1].title_version == 65536);
    auto block = tater::read_package_range(address, token, games.entries[0], 64, 16);
    assert(block.ok && block.bytes.size() == 16);
    auto inspected = tater::inspect_nsp(address, token, games.entries[0]);
    assert(inspected.ok && inspected.files == 1);
    assert(inspected.contents.size() == 1);
    assert(inspected.contents[0].name == "0123456789abcdef0123456789abcdef.cnmt.nca");
    assert(inspected.contents[0].size == 64);
    auto content = tater::read_nsp_file_range(address, token,
        games.entries[0], inspected.contents[0], 0, 16);
    assert(content.ok && content.bytes.size() == 16);
    for (unsigned i = 0; i < content.bytes.size(); ++i) assert(content.bytes[i] == i);
    assert(!tater::read_nsp_file_range(address, token,
        games.entries[0], inspected.contents[0], 60, 16).ok);
    auto changed = games.entries[0];
    changed.file_version = "old-version";
    assert(!tater::read_package_range(address, token, changed, 64, 16).ok);

    auto roms = tater::fetch_catalog(address, token,
        "/api/v1/player/games/catalog?system=nes&xbox_browse=1", "games");
    assert(roms.ok && roms.entries.size() == 1);
    assert(roms.entries[0].system == "nes");
    assert(!roms.entries[0].installed);
    assert(tater::rom_core_path(roms.entries[0]) ==
           "sdmc:/retroarch/cores/fceumm_libretro_libnx.nro");
    auto gbc = roms.entries[0];
    gbc.system = "gbc";
    gbc.file_name = "Game Boy game.gb";
    assert(!tater::rom_file_path(gbc).empty());
    assert(tater::rom_core_path(gbc) == "sdmc:/retroarch/cores/mgba_libretro_libnx.nro");
    std::atomic_bool cancel{false};
    auto downloaded = tater::download_rom(address, token, roms.entries[0], cancel, {});
    assert(downloaded.ok && tater::rom_installed(roms.entries[0]));
    struct stat st{};
    assert(stat(downloaded.path.c_str(), &st) == 0 && st.st_size == 64);
    auto canceled = roms.entries[0];
    canceled.file_version = "rom-v2";
    cancel = true;
    assert(!tater::download_rom(address, token, canceled, cancel, {}).ok);
    assert(!tater::rom_installed(canceled));

    auto forbidden = tater::fetch_catalog(address, "bad", "/api/test", "items");
    assert(!forbidden.ok);
    std::puts("Switch pairing and library client passed");
}
