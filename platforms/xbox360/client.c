#include "client.h"

#include <stdio.h>
#include <string.h>

bool server_load(Server *server, const char *path)
{
    FILE *file = fopen(path, "rb");
    if (!file)
        return false;
    Server saved = {0};
    bool valid = fscanf(file, "%23s %64s", saved.address, saved.token) == 2;
    char extra;
    valid = valid && fscanf(file, " %c", &extra) == EOF && feof(file) && !ferror(file);
    fclose(file);
    if (!valid || !address_valid(saved.address) || !token_valid(saved.token))
        return false;
    *server = saved;
    return true;
}

bool server_save(const Server *server, const char *path)
{
    char staging[128];
    int length = snprintf(staging, sizeof(staging), "%s.part", path);
    if (length < 0 || (size_t)length >= sizeof(staging))
        return false;
    FILE *file = fopen(staging, "wb");
    if (!file)
        return false;
    bool wrote = fprintf(file, "%s\n%s\n", server->address, server->token) > 0;
    bool closed = fclose(file) == 0;
    if (wrote && closed && rename(staging, path) == 0)
        return true;
    remove(staging);
    return false;
}

static bool server_error(Response *response, const char *message)
{
    snprintf(response->error, sizeof(response->error), "%s", message);
    return false;
}

bool server_pair(Server *server, Response *response, const char *address, const char *pin,
                 Progress progress)
{
    if (!address_valid(address) || strlen(pin) != 6 || strspn(pin, "0123456789") != 6)
        return server_error(response, "Enter the server IPv4 address, port, and six-digit code.");
    char body[96];
    snprintf(body, sizeof(body), "{\"pin\":\"%s\",\"name\":\"Tater Tube Retro Xbox 360\"}", pin);
    Server paired = {0};
    bool ok = request(response, address, "", "/api/tater/players/pair", body, progress) &&
              read_token(response, paired.token);
    disconnect(response);
    if (!ok)
        return response->error[0] ? false : server_error(response, "The server did not return a player token.");
    snprintf(paired.address, sizeof(paired.address), "%s", address);
    *server = paired;
    clear_cached_rows();
    return true;
}

static bool read_catalog(const Server *server, Response *response, Action section, const char *path,
                         const char *context, Progress progress)
{
    char url[URL_SIZE + sizeof("&xbox_browse=1")];
    bool lightweight = section == CATEGORIES || section == MEDIA || section == RECENT_PICKS;
    int length = lightweight ? snprintf(url, sizeof(url), "%s%cxbox_browse=1", path,
                                        strchr(path, '?') ? '&' : '?')
                             : snprintf(url, sizeof(url), "%s", path);
    if (length < 0 || (size_t)length >= sizeof(url))
        return server_error(response, "This library link is too long.");
    bool fetched = request(response, server->address, server->token, url, NULL, progress);
    bool outdated_arcade = fetched && section == XBOX360_ARCADE && response->html;
    bool ok = fetched && !outdated_arcade && read_rows(response, section, context);
    if (outdated_arcade)
        (void)server_error(response, "Update Tater Tube Server to browse Xbox 360 Arcade games.");
    disconnect(response);
    return ok;
}

static bool fill_picks(const Server *server, Response *response, const char *path, Progress progress)
{
    if (!read_catalog(server, response, PICKS, path, "", progress))
        return false;
    if (!picks_meta.link_known)
        picks_meta.linked = server_tater_linked(response, server->address, server->token, progress);
    if (!picks_meta.linked) {
        reset_rows();
        return server_error(response, "Tater Link is not connected on the server.");
    }
    if (picks_meta.legacy_game_count) {
        // Older servers omit GoD install metadata from recommendations. Match
        // their game IDs against the same catalogs used by Game Center.
        const int original_count = count;
        Row matched[6] = {{0}};
        bool found[6] = {0};
        const char *catalogs[] = {
            "/api/v1/player/games/xbox360/catalog",
            "/api/v1/player/games/xbox360/arcade/catalog",
        };
        const Action sections[] = {XBOX360_LIST, XBOX360_ARCADE};
        for (unsigned source = 0; source < 2; ++source) {
            bool missing = false;
            for (unsigned i = 0; i < picks_meta.legacy_game_count; ++i)
                missing |= !found[i];
            if (!missing)
                break;
            int start = count;
            bool ok = read_catalog(server, response, sections[source], catalogs[source], "", progress);
            if (ok) {
                for (unsigned i = 0; i < picks_meta.legacy_game_count; ++i) {
                    if (found[i])
                        continue;
                    for (int row = start; row < count; ++row) {
                        if (!rows[row].xbox360_install ||
                            strcmp(rows[row].link, picks_meta.legacy_games[i].id))
                            continue;
                        matched[i] = rows[row];
                        const char *reason = catalog_store(picks_meta.legacy_games[i].reason);
                        if (reason)
                            matched[i].detail = reason;
                        found[i] = true;
                        break;
                    }
                }
            }
        }
        count = original_count;
        for (unsigned i = 0; i < picks_meta.legacy_game_count; ++i)
            if (found[i])
                rows[count++] = matched[i];
    }
    return true;
}

bool server_browse_context(const Server *server, Response *response, Action section, const char *path,
                           const char *context, bool refresh, Progress progress)
{
    response->status = 0;
    response->error[0] = '\0';
    if (section != PICKS && !refresh && restore_cached_rows(section, path, context))
        return true;
    reset_rows();
    if (section == PUBLIC)
        add(PUBLIC_TV, "Start TV Mode", PUBLIC_URL, "Surf your YouTube playlists", "");
    bool ok = section == PICKS ? fill_picks(server, response, path, progress)
                              : read_catalog(server, response, section, path, context, progress);
    if (ok) {
        if (section != PICKS)
            cache_rows(section, path, context);
        return true;
    }
    reset_rows();
    return response->error[0] ? false : server_error(response, "The server sent an incomplete library.");
}

bool server_browse(const Server *server, Response *response, Action section, const char *path,
                   bool refresh, Progress progress)
{
    return server_browse_context(server, response, section, path, "", refresh, progress);
}

bool server_stream_files(const Server *server, Response *response, const char *title, const char *nzb,
                         Progress progress)
{
    reset_rows();
    char label[320], link[URL_SIZE * 2], body[sizeof(label) + sizeof(link) + 80];
    if (!json_escape(label, sizeof(label), title) || !json_escape(link, sizeof(link), nzb))
        return server_error(response, "This Stream result is too long.");
    snprintf(body, sizeof(body), "{\"title\":\"%s\",\"nzb_url\":\"%s\",\"timeout\":300}", label, link);
    bool ok = post_wait(response, server->address, server->token, "/api/tater/usenet/play", body,
                         305000, progress) && read_stream_files(response);
    disconnect(response);
    if (!ok || !count) {
        reset_rows();
        return response->error[0] ? false : server_error(response, "The server returned no playable streams.");
    }
    return true;
}

bool server_public_station(const Server *server, Response *response, const char *id,
                           PublicTvPlaylist *station, Progress progress)
{
    char path[sizeof(PUBLIC_URL) + 140];
    snprintf(path, sizeof(path), PUBLIC_URL "/%.128s/items", id);
    bool ok = request(response, server->address, server->token, path, NULL, progress) &&
              read_public_tv_playlist(response, station);
    disconnect(response);
    return ok && station->count;
}

bool server_media(const Server *server, Response *response, const Row *row, Progress progress)
{
    char path[URL_SIZE + 128];
    char separator = strchr(row->link, '?') ? '&' : '?';
    int n = row->action == SONG
          ? snprintf(path, sizeof(path), "%s%cretro_output=xbox-pcm-v1", row->link, separator)
          : snprintf(path, sizeof(path),
                     "%s%cretro_output=xbox-avi-v1&retro_quality=dvd&retro_display=wide&retro_codec=mpeg4&retro_start=%u",
                     row->link, separator, row->action == MOVIE ? row->number : 0);
    if (n < 0 || (size_t)n >= sizeof(path))
        return server_error(response, "This media link is too long.");
    return stream_request(response, server->address, server->token, path, progress);
}

const unsigned char *server_cover(const Server *server, Response *response, const char *path,
                                  size_t *size, Progress progress)
{
    static unsigned char image[1536 * 1024 + 1];
    *size = 0;
    if (request_wait(response, server->address, server->token, path, 650, progress)) {
        while (*size < sizeof(image)) {
            int length = receive(response, image + *size, sizeof(image) - *size);
            if (!length) {
                disconnect(response);
                return *size ? image : NULL;
            }
            if (length < 0)
                break;
            *size += (size_t)length;
        }
    }
    disconnect(response);
    *size = 0;
    return NULL;
}
