#ifndef TATER_XBOX360_UI_H
#define TATER_XBOX360_UI_H

#include "playback.h"

enum { UI_WIDTH = 1280, UI_HEIGHT = 720, UI_ROWS = 9 };

typedef enum {
    UI_ART_NONE, UI_ART_TUBE, UI_ART_GAMES, UI_ART_PC, UI_ART_PICKS, UI_ART_AIR,
    UI_ART_PUBLIC, UI_ART_TAPE, UI_ART_LOCAL, UI_ART_COUNT
} UiArt;

typedef struct {
    const char *title;
    const char *detail;
    UiArt art;
} UiPanel;

typedef struct {
    const char *heading;
    const Row *list;
    int count, selected, scroll;
    bool library, section_panel;
    bool picks, speaking;
    bool update_available;
    int pick_watch, pick_play;
    UiPanel panel;
    const char *keys, *entry;
    int key_selection, key_columns;
    const char *action, *shortcut, *extra, *back, *notice;
} UiView;

typedef struct {
    const char *title, *detail;
    uint64_t received, total;
    unsigned pulse;
    bool cancel;
} UiProgress;

static inline const char *ui_install_action(const Row *row)
{
    return row->installed ? "Play" : "Download & Install";
}

bool ui_set_cover(const unsigned char *data, size_t size);
const void *ui_startup_logo(unsigned output_width, unsigned output_height);
const void *ui_launch(const char *title, const char *detail, const char *kind, unsigned pulse);
bool ui_set_pick_art(bool play, const unsigned char *data, size_t size);
void ui_clear_pick_art(void);
void ui_set_color(unsigned index);
void ui_clear_cover(void);
void ui_close(void);
const void *ui_draw(const UiView *view, const UiProgress *progress, const char *clock);
const void *ui_tape(const Row *track, int index, int track_count, unsigned seconds,
                    const unsigned levels[TAPE_BANDS], bool paused, const char *clock,
                    bool update_available);

#endif
