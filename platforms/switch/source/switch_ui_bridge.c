#include "switch_ui_bridge.h"

#include <string.h>

/* Share Retro's exact 1280x720 menu rasterizer, font, icons and section art. */
#define TATER_SWITCH_UI 1
#include "../../xbox360/ui.c"

static Action row_action(SwitchUiRowKind kind)
{
    switch (kind) {
    case SWITCH_UI_ROW_PICKS: return PICKS;
    case SWITCH_UI_ROW_TUBE: return TUBE;
    case SWITCH_UI_ROW_CHANNEL: return AIR;
    case SWITCH_UI_ROW_MUSIC: return MUSIC;
    case SWITCH_UI_ROW_GAMES: return GAMES;
    case SWITCH_UI_ROW_ROM: return ROM;
    case SWITCH_UI_ROW_INSTALL: return XBOX360_INSTALL;
    case SWITCH_UI_ROW_PAIR: return PAIR;
    case SWITCH_UI_ROW_FILE: return FILE_BROWSER;
    case SWITCH_UI_ROW_HOMEBREW: return PC_LINK;
    case SWITCH_UI_ROW_PUBLIC: return PUBLIC;
    case SWITCH_UI_ROW_PC: return PC_LINK;
    default: return INFO;
    }
}

const void *switch_ui_render(const SwitchUiScreen *screen, const SwitchUiOverlay *overlay)
{
    static Row rows[512];
    if (!screen) return NULL;
    int count = screen->count;
    if (count < 0) count = 0;
    if (count > 512) count = 512;
    for (int index = 0; index < count; ++index) {
        const SwitchUiRow *source = &screen->rows[index];
        rows[index] = (Row){0};
        rows[index].title = source->title ? source->title : "";
        rows[index].detail = source->detail ? source->detail : "";
        rows[index].action = row_action(source->kind);
        rows[index].installed = source->installed;
        rows[index].install_checked = source->install_checked;
        rows[index].pick_game = source->pick_game;
    }
    UiView view = {0};
    view.heading = screen->heading;
    view.update_available = screen->update_available;
    view.list = rows;
    view.count = count;
    view.selected = count ? screen->selected : 0;
    if (view.selected < 0) view.selected = 0;
    if (view.selected >= count && count) view.selected = count - 1;
    view.scroll = screen->scroll;
    if (view.scroll < 0) view.scroll = 0;
    const int visible = screen->library ? UI_ROWS : SWITCH_UI_SECTION_ROWS;
    if (view.scroll > count - visible) view.scroll = count > visible ? count - visible : 0;
    view.library = screen->library;
    view.section_panel = screen->section_panel;
    view.picks = screen->picks;
    view.pick_watch = screen->pick_watch;
    view.pick_play = screen->pick_play;
    view.panel = (UiPanel){screen->panel_title, screen->panel_detail, (UiArt)screen->art};
    view.notice = screen->notice;
    view.action = screen->action;
    view.shortcut = screen->shortcut;
    view.extra = screen->extra;
    view.back = screen->back;
    if (overlay && overlay->kind == SWITCH_UI_OVERLAY_BUSY) {
        static unsigned pulse;
        UiProgress progress = {0};
        progress.title = overlay->title;
        progress.detail = overlay->detail;
        progress.received = overlay->received;
        progress.total = overlay->total;
        progress.pulse = ++pulse / 3;
        progress.cancel = overlay->cancel;
        return ui_draw(&view, &progress, screen->clock);
    }
    const void *frame = ui_draw(&view, NULL, screen->clock);
    if (overlay && overlay->kind == SWITCH_UI_OVERLAY_CONFIRM) {
        fill(164, 170, 952, 378, BG);
        fill(173, 179, 934, 360, PANEL);
        fill(173, 179, 934, 5, ACCENT);
        label(&font_36, 210, 207, 856, INK, overlay->title, true, false);
        wrap(210, 274, 840, 3, GRAY, overlay->detail, false);
        if (overlay->total) {
            unsigned percent = overlay->received >= overlay->total ? 100u :
                (unsigned)(overlay->received * 100u / overlay->total);
            fill(210, 408, 850, 22, BG);
            fill(210, 408, 850 * (int)percent / 100, 22, ACCENT);
            char progress[24];
            snprintf(progress, sizeof(progress), "%u%%", percent);
            label(&font_24, 210, 443, 180, ACCENT, progress, false, false);
        }
        label(&font_24, 210, 488, 850, INK, overlay->footer, false, false);
    }
    return frame;
}

const void *switch_ui_startup_frame(void) { return ui_startup_logo(1280, 720); }

const void *switch_ui_launch(const char *title, const char *detail,
                             const char *badge, unsigned pulse)
{
    return ui_launch(title, detail, badge, pulse);
}

const void *switch_ui_video_overlay(const char *title, bool paused, bool live)
{
    memset(canvas, 0, sizeof(canvas));
    uint32_t translucent = pixel(BG);
    ((unsigned char *)&translucent)[3] = 224;
    for (int y = 0; y < 112; ++y)
        for (int x = 0; x < UI_WIDTH; ++x)
            canvas[y][x] = translucent;
    for (int y = 638; y < UI_HEIGHT; ++y)
        for (int x = 0; x < UI_WIDTH; ++x)
            canvas[y][x] = translucent;
    fill(32, 106, 1216, 2, RULE);
    fill(32, 638, 1216, 2, RULE);
    label(&font_36, 32, 26, 1210, INK, title, false, false);
    label(&font_24, 32, 75, 1210, ACCENT, paused ? "PAUSED" : live ? "LIVE TV" : "PLAYING", false, false);
    int x = hint(LEFT, "A", paused ? "Resume" : "Pause", true, false);
    if (live) hint(x, "Up/Down", "Channel", false, false);
    else hint(x, "Left/Right", "Seek 15s", false, false);
    hint(RIGHT, "B", "Back", false, true);
    return canvas;
}

const void *switch_ui_tape(const char *title, const char *artist, const char *album,
                           int index, int count, unsigned seconds, unsigned duration,
                           const unsigned levels[14], bool paused, const char *clock,
                           bool update_available)
{
    Row track = {0};
    track.title = title ? title : "";
    track.detail = artist ? artist : "";
    track.album = album ? album : "";
    track.duration_seconds = duration;
    return ui_tape(&track, index, count, seconds, levels, paused, clock, update_available);
}

void switch_ui_set_accent(unsigned index) { ui_set_color(index); }
void switch_ui_set_status(int network, int wifi_bars, int battery_percent,
                          bool charging, int controller_level)
{
    ui_set_switch_status(network, wifi_bars, battery_percent, charging, controller_level);
}
void switch_ui_clear_cover(void) { ui_clear_cover(); }
bool switch_ui_set_cover(const unsigned char *bytes, size_t size) { return ui_set_cover(bytes, size); }
bool switch_ui_set_pick_art(bool play, const unsigned char *bytes, size_t size)
{ return ui_set_pick_art(play, bytes, size); }
void switch_ui_clear_pick_art(void) { ui_clear_pick_art(); }
void switch_ui_close(void) { ui_close(); }
