#ifndef TATER_CATALOG_H
#define TATER_CATALOG_H
#include "http.h"
#include "emulators.h"
#include "library.h"
#define URL_SIZE 2048
#define GAME_FILES "/api/v1/player/games/files/"
#define PUBLIC_URL "/api/v1/player/public-access"
#define GAME_URL "/api/v1/player/games/catalog"

typedef enum {
    HOME,
    SETTINGS,
    PAIR,
    FEATURES,
    THEME,
    SOUNDS,
    GAMES,
    XBOX_LIST,
    SNES_LIST,
    TUBE,
    CATEGORIES,
    MEDIA,
    CHANNELS,
    ALBUMS,
    TRACKS,
    MUSIC,
    PUBLIC,
    VIDEOS,
    PICKS,
    ENTER_HOST,
    ENTER_PIN,
    CONNECT,
    SKIP,
    UNPAIR,
    TOGGLE,
    COLOR,
    SOUND,
    ROM,
    XBOX_INSTALL,
    SHORTCUT,
    MOVIE,
    SONG,
    LIVE,
    CLIP,
    INFO,
    GAME_PICK,
    SYSTEM_LIST,
    AIR,
    PC_LINK,
    EXTERNAL,
    DISPLAY_SETTINGS,
    DISPLAY_SELECT,
    INSTALL_DRIVE_SETTINGS,
    INSTALL_DRIVE_SELECT,
    FTP_SETTINGS,
    FTP_TOGGLE,
    FTP_DETAIL,
    LIVE_GAME_REPORTING,
    LIVE_REPORT_TOGGLE,
    TATER_GUIDE_TOGGLE,
    UPDATE_SETTINGS,
    UPDATE_CHECK,
    UPDATE_INSTALL,
    UPDATE_TEST,
    UPDATE_RESTORE,
    FILE_BROWSER,
    FILE_FOLDER,
    FILE_ITEM,
    FILE_ACTIONS,
    FILE_COPY,
    FILE_DELETE,
    FILE_LAUNCH,
    XBOX360_LIST,
    XBOX360_INSTALL,
    XBOX360_ARCADE,
    XBOX360_ARCADE_INSTALL,
    XBOX360_INDIE,
    XBOX360_LOCAL,
    TUBE_TV,
    TV_MODE,
    STREAM_MENU,
    STREAM_ITEMS,
    STREAM_SEARCH,
    STREAM_RESULT,
    STREAM_FILES,
    RECENT_PICKS,
    PUBLIC_TV,
    OFFLINE_SYNC, OFFLINE_LIBRARY, OFFLINE_PLAY, OFFLINE_INSTALLED, OFFLINE_CLEAR
} Action;

enum { XBOX360_MAX_MEMBERS = 512 };
typedef struct Xbox360Install {
    char title[9], header[43];
    unsigned count;
    uint32_t sizes[];
} Xbox360Install;

typedef struct {
    const char *title, *link, *detail, *art;
    const char *pick_id;
    Action action;
    unsigned number;
    bool favorite;
    const char *playstate;
    unsigned duration_seconds;
    const char *album;
    const Xbox360Install *xbox360_install;
    const char *local_package;
    bool installed, install_checked;
    bool pick_game;
} Row;

enum { PUBLIC_TV_MAX_VIDEOS = 500 };
typedef struct {
    char id[12];
    unsigned seconds;
} PublicTvVideo;
typedef struct {
    PublicTvVideo videos[PUBLIC_TV_MAX_VIDEOS];
    unsigned count;
} PublicTvPlaylist;

enum {
    MAX_CART_BYTES = 32 * 1024 * 1024,
    MAX_N64_BYTES = 64 * 1024 * 1024,
    MAX_DISC_BYTES = 1024 * 1024 * 1024,
    MAX_DISC_TRACKS = 99,
};

typedef struct {
    char file[65], version[80], name[PATH_SIZE];
    unsigned size;
} DownloadTrack;

typedef struct {
    char id[65], file[65], version[80], extension[6], name[PATH_SIZE];
    unsigned size, track_count;
    char arcade_name[43];
    DownloadTrack tracks[];
} Download;

enum { MAX_ROWS = 24000 };
extern Row rows[MAX_ROWS];
extern int count;
extern int omitted;
typedef struct {
    bool linked;
    bool link_known;
    unsigned legacy_game_count;
    struct {
        char id[65], reason[241];
    } legacy_games[6];
    char batch_id[65];
    char assistant_name[64];
    char watch_id[65];
    char game_id[65];
} PicksMeta;
extern PicksMeta picks_meta;
enum { PICK_ART_BYTES = 64 * 1024 };
typedef struct {
    unsigned char watch[PICK_ART_BYTES], play[PICK_ART_BYTES];
    size_t watch_size, play_size;
    bool enabled, pending;
} PickArt;
bool read_pick_art(Response *response, PickArt *art);
void reset_rows(void);
bool restore_cached_rows(Action section, const char *path, const char *context);
void cache_rows(Action section, const char *path, const char *context);
void forget_cached_rows(Action section, const char *path, const char *context);
void clear_cached_rows(void);
Row *add(Action action, const char *title, const char *link, const char *detail, const char *art);
const char *catalog_store(const char *value);
bool read_rows(Response *response, Action section, const char *context);
bool read_public_tv_playlist(Response *response, PublicTvPlaylist *playlist);
bool read_stream_files(Response *response);
bool encode_query(char *dest, size_t capacity, const char *source);
bool json_escape(char *dest, size_t capacity, const char *source);
bool read_game_counts(Response *response, unsigned totals[XBOX_EMULATOR_COUNT]);
bool read_token(Response *response, char token[65]);
bool read_data_field(Response *response, const char *name, char *value, size_t capacity);
bool server_tater_linked(Response *response, const char *address, const char *token,
                         Progress progress);
bool token_valid(const char *token);
bool read_activity(Response *response);
bool valid_disc(const char *path);
bool safe_path(const char *path);
bool save_game_file(Response *response, const char *version, unsigned size, const char *file);
bool save_rom(Response *response, const Download *game, const char *file);
#endif
