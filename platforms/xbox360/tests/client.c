#include "avi.h"
#include "client.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static Response response;
static unsigned char packet[AVI_PACKET_LIMIT];

static void check_stream(const Server *server, const char *path, bool truncated)
{
    assert(stream_request(&response, server->address, server->token, path, NULL));
    assert(!strcmp(response.output, "xbox-xvid-16x9-v1"));
    AviReader reader = {.response = &response};
    unsigned frames = 0;
    size_t samples = 0;
    for (;;) {
        size_t size;
        AviPacket kind = avi_read(&reader, packet, &size);
        if (kind == AVI_VIDEO) {
            assert(size > 4 && packet[0] == 0x00 && packet[1] == 0x00);
            ++frames;
        } else if (kind == AVI_AUDIO) {
            samples += size / 4;
        } else {
            assert(kind == (truncated ? AVI_ERROR : AVI_END));
            break;
        }
    }
    if (!truncated) {
        assert(frames == 24);
        assert(samples == 48000);
    }
    disconnect(&response);
}

static void check_modules(const Server *server)
{
    char created[65];
    assert(request(&response, server->address, server->token, "/api/test/created", "{}", NULL));
    assert(read_data_field(&response, "id", created, sizeof(created)) && !strcmp(created, "created"));
    disconnect(&response);
    assert(request(&response, server->address, server->token, "/api/tater/retro/pick-art",
                   "{\"watch_ids\":[\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\"],"
                   "\"game_ids\":[\"8888888888888888888888888888888888888888888888888888888888888888\"]}",
                   NULL));
    static PickArt art;
    assert(read_pick_art(&response, &art) && art.enabled && !art.pending);
    assert(art.watch_size == 12 && art.play_size == 12);
    disconnect(&response);
    assert(server_browse(server, &response, PICKS, PICKS_URL, false, NULL));
    assert(count == 1 && rows[0].action == XBOX360_INSTALL && rows[0].xbox360_install);
    assert(rows[0].pick_game && rows[0].pick_id && strlen(rows[0].pick_id) == 64 &&
           strspn(rows[0].pick_id, "b") == 64);
    assert(!strcmp(rows[0].title, "Game Pick") && !strcmp(rows[0].detail, "A library pick"));
    assert(picks_meta.linked);
    assert(server_browse(server, &response, PICKS, "/api/test/short-pick-id", true, NULL));
    assert(count == 1 && !rows[0].pick_game && rows[0].pick_id &&
           !strcmp(rows[0].pick_id, "abcdef0123456789abcdef01"));
    assert(!server_browse(server, &response, PICKS, "/api/test/unlinked-picks", true, NULL));
    assert(!picks_meta.linked && count == 0);
    bool legacy = server_browse(server, &response, PICKS, "/api/test/legacy-picks", true, NULL);
    if (!legacy)
        fprintf(stderr, "legacy picks: %s (linked=%d, known=%d)\n", response.error,
                picks_meta.linked, picks_meta.link_known);
    assert(legacy);
    assert(picks_meta.linked && !picks_meta.link_known && count == 3);
    assert(!strcmp(rows[0].title, "Video Pick") && rows[0].action == MOVIE);
    assert(!strcmp(rows[1].title, "With cover") && rows[1].action == XBOX360_INSTALL);
    assert(!strcmp(rows[1].detail, "A legacy pick"));
    assert(!strcmp(rows[2].title, "Arcade Sample") && rows[2].action == XBOX360_ARCADE_INSTALL);
    assert(server_browse(server, &response, PICKS, "/api/test/legacy-empty-picks", true, NULL));
    assert(picks_meta.linked && count == 0);

    assert(server_browse(server, &response, AIR, "/api/tater/ota/lineup", false, NULL));
    assert(count == 1 && rows[0].action == LIVE);
    assert(!strcmp(rows[0].link, "/api/tater/ota/stream?channel=4.1"));
    assert(server_browse(server, &response, CHANNELS, LINEUP_URL, false, NULL));
    assert(count == 1 && rows[0].action == LIVE && rows[0].number);
    assert(!strcmp(rows[0].detail, "Afternoon Feature"));
    assert(server_media(server, &response, &rows[0], NULL));
    assert(!strcmp(response.output, "xbox-xvid-16x9-v1"));
    /* Read to the end before closing, as the real player does. */
    AviReader reader = {.response = &response};
    size_t size;
    AviPacket next;
    do {
        next = avi_read(&reader, packet, &size);
    } while (next == AVI_AUDIO || next == AVI_VIDEO);
    assert(next == AVI_END);
    disconnect(&response);

    assert(server_browse(server, &response, PUBLIC, PUBLIC_URL, false, NULL));
    assert(count == 2 && rows[0].action == PUBLIC_TV && rows[1].action == VIDEOS);
    assert(server_browse_context(server, &response, VIDEOS, PUBLIC_URL "/PL_sample/items",
                                 "PL_sample", false, NULL));
    assert(count == 1 && rows[0].action == CLIP);
    assert(!strcmp(rows[0].link, PUBLIC_URL "/PL_sample/aBCd_ef-gh1/stream?quality=360"));
    PublicTvPlaylist station;
    assert(server_public_station(server, &response, "PL_sample", &station, NULL));
    assert(station.count == 1 && station.videos[0].seconds == 30);

    char path[URL_SIZE];
    assert(server_browse(server, &response, MUSIC, "/api/tater/music/libraries", false, NULL));
    assert(count == 1 && rows[0].action == ALBUMS);
    snprintf(path, sizeof(path), "%s", rows[0].link);
    assert(server_browse(server, &response, ALBUMS, path, false, NULL));
    assert(count == 1 && rows[0].action == TRACKS);
    snprintf(path, sizeof(path), "%s", rows[0].link);
    assert(server_browse(server, &response, TRACKS, path, false, NULL));
    assert(count == 1 && rows[0].action == SONG && rows[0].duration_seconds == 42);
    assert(!strcmp(rows[0].album, "Album"));
    assert(server_media(server, &response, &rows[0], NULL));
    assert(!strcmp(response.output, "xbox-pcm-v1") && exact(&response, packet, 16));
    assert(receive(&response, packet, 1) == 0);
    disconnect(&response);

    assert(server_browse(server, &response, STREAM_MENU, CATALOG_URL, false, NULL));
    assert(count == 2 && rows[0].action == STREAM_SEARCH && rows[1].action == STREAM_MENU);
    assert(server_browse_context(server, &response, STREAM_MENU, CATALOG_URL, "genres", false, NULL));
    assert(count == 1 && !strcmp(rows[0].link, "/api/tater/usenet/discover?catalog=movie%3Adrama"));
    assert(server_browse(server, &response, STREAM_ITEMS, "/api/tater/usenet/search?q=Example", false, NULL));
    assert(count == 1 && rows[0].action == STREAM_RESULT);
    assert(server_stream_files(server, &response, "Example", rows[0].link, NULL));
    assert(count == 1 && rows[0].action == MOVIE && !strcmp(rows[0].link, "/api/files/stream?id=x"));
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    reset_rows();
    Row *nullable = add(SKIP, "Nullable", NULL, NULL, NULL);
    assert(nullable && !*nullable->link && !*nullable->detail && !*nullable->art);
    Server server = {0}, loaded;
    assert(!server_load(&loaded, argv[2]));
    assert(!server_pair(&server, &response, argv[1], "12345x", NULL));
    assert(server_pair(&server, &response, argv[1], "123456", NULL));
    assert(!server_pair(&server, &response, argv[1], "654321", NULL));
    assert(server_save(&server, argv[2]));
    assert(server_load(&loaded, argv[2]));
    assert(!strcmp(loaded.address, server.address) && !strcmp(loaded.token, server.token));
    assert(server_save(&server, argv[2]));

    assert(server_browse(&server, &response, CATEGORIES, "/api/tater/usenet/catalog", false, NULL));
    assert(count == 1 && rows[0].action == MEDIA && !strcmp(rows[0].title, "Movies"));
    char path[URL_SIZE];
    snprintf(path, sizeof(path), "%s", rows[0].link);
    assert(server_browse(&server, &response, MEDIA, path, false, NULL));
    assert(count == 1 && rows[0].action == MOVIE && !strcmp(rows[0].title, "Test & Picture"));
    assert(server_browse(&server, &response, CATEGORIES, "/api/tater/usenet/catalog", false, NULL));
    assert(count == 1 && !strcmp(rows[0].title, "Movies"));

    assert(server_browse(&server, &response, XBOX360_LIST, "/api/v1/player/games/xbox360/catalog", false, NULL));
    assert(count == 2 && rows[0].action == XBOX360_INSTALL && !*rows[1].art);
    const Xbox360Install *install = rows[0].xbox360_install;
    assert(install && !rows[1].xbox360_install && install->count == 2);
    assert(!strcmp(install->title, "11223344") && !strcmp(install->header, "ABCDEF01"));
    assert(install->sizes[0] == 45056 && install->sizes[1] == 128);
    assert(server_browse(&server, &response, XBOX360_ARCADE,
                         "/api/v1/player/games/xbox360/arcade/catalog", false, NULL));
    assert(count == 1 && rows[0].action == XBOX360_ARCADE_INSTALL);
    install = rows[0].xbox360_install;
    assert(install && install->count == 1 && install->sizes[0] == 65536);
    assert(!strcmp(install->title, "584109D8") && strlen(install->header) == 42);
    assert(server_browse_context(&server, &response, SYSTEM_LIST,
                                 GAME_URL "?xbox_browse=1&system=snes", "snes", false, NULL));
    assert(count == 1 && rows[0].action == ROM && rows[0].number == 0);
    const Download *rom = (const Download *)(const void *)rows[0].link;
    assert(!strcmp(rom->name, "Sample.sfc") && !strcmp(rom->extension, ".sfc"));
    assert(!strcmp(rom->file, "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"));
    assert(server_browse(&server, &response, XBOX360_LIST, "/api/v1/player/games/xbox360/catalog", false, NULL));
    size_t cover_size;
    const unsigned char *cover = server_cover(&server, &response, rows[0].art, &cover_size, NULL);
    assert(cover && cover_size == strlen("sample cover") && !memcmp(cover, "sample cover", cover_size));

    check_stream(&server, "/api/test/movie", false);
    check_stream(&server, "/api/test/truncated", true);
    check_modules(&server);
    clear_cached_rows();
    puts("Xbox 360 pairing, module catalogs, stream negotiation and Xvid AVI demux passed");
    return 0;
}
