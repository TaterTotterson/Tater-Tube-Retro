#ifndef TATER_SWITCH_UI_BRIDGE_H
#define TATER_SWITCH_UI_BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { SWITCH_UI_SECTION_ROWS = 7 };

typedef enum {
    SWITCH_UI_ROW_DEFAULT,
    SWITCH_UI_ROW_PICKS,
    SWITCH_UI_ROW_TUBE,
    SWITCH_UI_ROW_CHANNEL,
    SWITCH_UI_ROW_MUSIC,
    SWITCH_UI_ROW_GAMES,
    SWITCH_UI_ROW_ROM,
    SWITCH_UI_ROW_INSTALL,
    SWITCH_UI_ROW_PAIR,
    SWITCH_UI_ROW_FILE,
    SWITCH_UI_ROW_HOMEBREW,
    SWITCH_UI_ROW_PUBLIC,
    SWITCH_UI_ROW_PC
} SwitchUiRowKind;

typedef enum {
    SWITCH_UI_ART_NONE,
    SWITCH_UI_ART_TUBE,
    SWITCH_UI_ART_GAMES,
    SWITCH_UI_ART_PC,
    SWITCH_UI_ART_PICKS,
    SWITCH_UI_ART_AIR,
    SWITCH_UI_ART_PUBLIC,
    SWITCH_UI_ART_TAPE,
    SWITCH_UI_ART_LOCAL
} SwitchUiArt;

typedef struct {
    const char *title;
    const char *detail;
    SwitchUiRowKind kind;
    bool installed;
    bool install_checked;
    bool pick_game;
} SwitchUiRow;

typedef struct {
    const char *heading;
    const char *panel_title;
    const char *panel_detail;
    const char *notice;
    const char *action;
    const char *shortcut;
    const char *extra;
    const char *back;
    const char *clock;
    bool update_available;
    const SwitchUiRow *rows;
    int count;
    int selected;
    int scroll;
    SwitchUiArt art;
    bool library;
    bool section_panel;
    bool picks;
    int pick_watch, pick_play;
} SwitchUiScreen;

typedef enum {
    SWITCH_UI_OVERLAY_NONE,
    SWITCH_UI_OVERLAY_BUSY,
    SWITCH_UI_OVERLAY_CONFIRM
} SwitchUiOverlayKind;

typedef struct {
    SwitchUiOverlayKind kind;
    const char *title;
    const char *detail;
    const char *footer;
    uint64_t received;
    uint64_t total;
    bool cancel;
} SwitchUiOverlay;

const void *switch_ui_render(const SwitchUiScreen *screen, const SwitchUiOverlay *overlay);
const void *switch_ui_startup_frame(void);
const void *switch_ui_launch(const char *title, const char *detail,
                             const char *badge, unsigned pulse);
const void *switch_ui_video_overlay(const char *title, bool paused, bool live);
const void *switch_ui_tape(const char *title, const char *artist, const char *album,
                           int index, int count, unsigned seconds, unsigned duration,
                           const unsigned levels[14], bool paused, const char *clock,
                           bool update_available);
void switch_ui_set_accent(unsigned index);
void switch_ui_set_status(int network, int wifi_bars, int battery_percent,
                          bool charging, int controller_level);
void switch_ui_clear_cover(void);
bool switch_ui_set_cover(const unsigned char *bytes, size_t size);
bool switch_ui_set_pick_art(bool play, const unsigned char *bytes, size_t size);
void switch_ui_clear_pick_art(void);
void switch_ui_close(void);

#ifdef __cplusplus
}
#endif

#endif
