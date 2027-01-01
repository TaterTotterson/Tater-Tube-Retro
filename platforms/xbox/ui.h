#ifndef TATER_UI_H
#define TATER_UI_H
#include "storage.h"
#include <SDL.h>

typedef struct {
    Action action;
    char title[144], url[URL_SIZE], context[PATH_SIZE];
    int selected;
    int pick_watch, pick_play;
} Page;

extern Page *page;
extern SDL_Renderer *screen;
extern SDL_AudioDeviceID audio;
extern char host[24], pin[7], edit[65];
extern Action field;
extern int keypos;
extern const char *keys;
extern const char *colors[8], *sounds[7];
extern SDL_Texture *cover;
extern char message[240];
extern int scroll;
extern const char *question, *confirm_label;
extern char file_clipboard[];
enum { UI_SD_WIDTH = 640, UI_HEIGHT = 480 };
bool init_ui(int width, int height);
SDL_Surface *channel_badge(const char *title);
bool draw_startup_logo(void);
int ui_width(void);
void draw_display_preview(const char *mode, unsigned seconds);
void draw(void);
bool choosing_offline(void);
void ui_set_update_available(bool available);
bool prepare_launch(void);
void prepare_game_handoff(void (*checkpoint)(const char *));
void draw_stellar_loading(const char *title);
void draw_game_launch(const char *title, const char *kind, const char *detail);
bool dashboard_reset_requested(void);
void busy(const char *what, const char *pending, uint64_t pos, uint64_t total);
void draw_channel_error(const char *section, const char *title, const char *detail);
enum { TAPE_BANDS = 14 };
typedef enum { TAPE_REPEAT_OFF, TAPE_REPEAT_ALL, TAPE_REPEAT_ONE } TapeRepeat;
typedef struct {
    const int *order;
    int count, current, cursor;
    SDL_Texture *artwork, *background, *sprite;
    unsigned position_ms;
    unsigned levels[TAPE_BANDS];
    bool paused, loading, winding, queue_open, shuffled;
    TapeRepeat repeat;
} TapeDeckView;
void tape_fallback_art(TapeDeckView *view);
void mixtape(const TapeDeckView *view);
bool open_audio(void);
bool audio_output_ready(void);
bool restart_audio(void);
void mark_audio_stalled(void);
void start_menu_audio(void);
bool stop_menu_audio(void);
void play_media(void);
void sound(int which);
void set_cover(const unsigned char *data, size_t size);
void set_pick_art(bool play, const unsigned char *data, size_t size);
#endif
