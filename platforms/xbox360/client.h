#ifndef TATER_XBOX360_CLIENT_H
#define TATER_XBOX360_CLIENT_H

#include "catalog.h"

typedef struct {
    char address[24];
    char token[65];
} Server;

#define PICKS_URL "/api/tater/recommendations?profile_id=household&retro=1&xbox_systems=xbox360"
#define RECENT_URL "/api/tater/usenet/items?category_id=local-discover%3Arecent"
#define CATALOG_URL "/api/tater/usenet/catalog"
#define LINEUP_URL "/api/tater/tv/lineup?summary=1"

bool server_load(Server *server, const char *path);
bool server_save(const Server *server, const char *path);
bool server_pair(Server *server, Response *response, const char *address, const char *pin,
                 Progress progress);
bool server_browse(const Server *server, Response *response, Action section, const char *path,
                   bool refresh, Progress progress);
bool server_browse_context(const Server *server, Response *response, Action section, const char *path,
                           const char *context, bool refresh, Progress progress);
bool server_stream_files(const Server *server, Response *response, const char *title, const char *nzb,
                         Progress progress);
bool server_public_station(const Server *server, Response *response, const char *id,
                           PublicTvPlaylist *station, Progress progress);
bool server_media(const Server *server, Response *response, const Row *row, Progress progress);
const unsigned char *server_cover(const Server *server, Response *response, const char *path,
                                  size_t *size, Progress progress);

#endif
