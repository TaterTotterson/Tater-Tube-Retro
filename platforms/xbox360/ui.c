#include "ui.h"
#include "accent_palette.h"

#include <stdio.h>
#include <string.h>
#include <stb_image.h>

enum { BG = 0x101015, PANEL = 0x22222b, INK = 0xfaf7ed, GRAY = 0xb5b2bc,
       RULE = 0x494853 };
static unsigned accent = 0xff4a00;
#define ACCENT accent
enum { LEFT = 32, RIGHT = 1248, TOP = 104, BOTTOM = 620,
       LIST_WIDTH = 611, PANEL_X = 664, PANEL_WIDTH = 584, ART_HEIGHT = 388 };

typedef struct {
    int step, width, height;
    const unsigned char *pixels;
} UiFont;

typedef struct {
    unsigned char *rgba;
    int width, height;
} Picture;

#include "ui_assets.h"
#include "icons.h"

static uint32_t canvas[UI_HEIGHT][UI_WIDTH];
static Picture cover, artwork[UI_ART_COUNT], pick_scene[2];

#ifdef TATER_SWITCH_UI
static struct {
    int network, wifi_bars, battery_percent, controller_level;
    bool charging;
} switch_status = {0, -1, -1, -1, false};

void ui_set_switch_status(int network, int wifi_bars, int battery_percent,
                          bool charging, int controller_level)
{
    switch_status.network = network;
    switch_status.wifi_bars = wifi_bars < 0 ? -1 : wifi_bars > 3 ? 3 : wifi_bars;
    switch_status.battery_percent = battery_percent < 0 ? -1 :
                                    battery_percent > 100 ? 100 : battery_percent;
    switch_status.controller_level = controller_level < 0 ? -1 :
                                     controller_level > 4 ? 4 : controller_level;
    switch_status.charging = charging;
}
#endif

void ui_set_color(unsigned index)
{
    if (index < sizeof(retro_accent_rgb) / sizeof(retro_accent_rgb[0]))
        accent = retro_accent_rgb[index];
}

static void clear_picture(Picture *picture)
{
    stbi_image_free(picture->rgba);
    *picture = (Picture){0};
}

void ui_clear_cover(void)
{
    clear_picture(&cover);
}

bool ui_set_cover(const unsigned char *data, size_t size)
{
    ui_clear_cover();
    if (data && size)
        cover.rgba = stbi_load_from_memory(data, (int)size, &cover.width, &cover.height, NULL, 4);
    return cover.rgba != NULL;
}

void ui_clear_pick_art(void)
{
    clear_picture(&pick_scene[0]);
    clear_picture(&pick_scene[1]);
}

bool ui_set_pick_art(bool play, const unsigned char *data, size_t size)
{
    Picture *picture = &pick_scene[play ? 1 : 0];
    clear_picture(picture);
    if (data && size)
        picture->rgba = stbi_load_from_memory(data, (int)size, &picture->width,
                                               &picture->height, NULL, 4);
    return picture->rgba != NULL;
}

void ui_close(void)
{
    ui_clear_cover();
    ui_clear_pick_art();
    for (int i = 0; i < UI_ART_COUNT; ++i)
        clear_picture(&artwork[i]);
}

static void illustration(UiArt art, int y)
{
    static const struct { const unsigned char *data; int size; } images[] = {
        [UI_ART_TUBE] = {art_tube_png, sizeof(art_tube_png)},
        [UI_ART_GAMES] = {art_games_png, sizeof(art_games_png)},
        [UI_ART_PC] = {art_pc_png, sizeof(art_pc_png)},
        [UI_ART_PICKS] = {art_picks_png, sizeof(art_picks_png)},
        [UI_ART_AIR] = {art_air_png, sizeof(art_air_png)},
        [UI_ART_PUBLIC] = {art_public_png, sizeof(art_public_png)},
        [UI_ART_TAPE] = {art_tape_png, sizeof(art_tape_png)},
        [UI_ART_LOCAL] = {art_local_png, sizeof(art_local_png)},
    };
    if (!art)
        return;
    Picture *picture = &artwork[art];
    if (!picture->rgba)
        picture->rgba = stbi_load_from_memory(images[art].data, images[art].size,
                                               &picture->width, &picture->height, NULL, 4);
    if (picture->rgba && picture->width == PANEL_WIDTH && picture->height == ART_HEIGHT)
        for (int row = 0; row < ART_HEIGHT; ++row)
            memcpy(&canvas[y + row][PANEL_X], picture->rgba + (size_t)row * PANEL_WIDTH * 4,
                   PANEL_WIDTH * 4);
}

static uint32_t pixel(unsigned rgb)
{
    uint32_t rgba = (rgb << 8) | 0xffu;
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return __builtin_bswap32(rgba);
#else
    return rgba;
#endif
}

static void fill(int x, int y, int w, int h, unsigned rgb)
{
    uint32_t color = pixel(rgb);
    for (int row = y; row < y + h; ++row)
        for (int col = x; col < x + w; ++col)
            canvas[row][col] = color;
}

static void blend(int x, int y, unsigned rgb, unsigned alpha)
{
    if (alpha == 255) {
        canvas[y][x] = pixel(rgb);
    } else if (alpha) {
        unsigned char *dst = (unsigned char *)&canvas[y][x];
        for (int channel = 0; channel < 3; ++channel) {
            unsigned src = (rgb >> (16 - 8 * channel)) & 255u;
            dst[channel] = (src * alpha + dst[channel] * (255u - alpha) + 127u) / 255u;
        }
    }
}

static void picture_fit(const Picture *picture, int left, int top, int width, int height)
{
    if (!picture->rgba || picture->width <= 0 || picture->height <= 0)
        return;
    int w = width;
    int h = (int)((int64_t)w * picture->height / picture->width);
    if (h > height) {
        h = height;
        w = (int)((int64_t)h * picture->width / picture->height);
    }
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    int x = left + (width - w) / 2, y = top + (height - h) / 2;
    for (int row = 0; row < h; ++row) {
        const unsigned char *pixels = picture->rgba +
                                      (size_t)(row * picture->height / h) * picture->width * 4;
        for (int col = 0; col < w; ++col) {
            const unsigned char *p = pixels + (col * picture->width / w) * 4;
            blend(x + col, y + row, (unsigned)p[0] << 16 | (unsigned)p[1] << 8 | p[2], p[3]);
        }
    }
}

static void poster(int left, int top, int width, int height)
{
    picture_fit(&cover, left, top, width, height);
}

static void picture_area(const Picture *picture, int left, int top, int width, int height)
{
    if (!picture->rgba || picture->width <= 0 || picture->height <= 0)
        return;
    int source_width = picture->width, source_height = picture->height;
    int source_left = 0, source_top = 0;
    if ((int64_t)source_width * height > (int64_t)source_height * width) {
        source_width = source_height * width / height;
        source_left = (picture->width - source_width) / 2;
    } else {
        source_height = source_width * height / width;
        source_top = (picture->height - source_height) / 2;
    }
    for (int row = 0; row < height; ++row) {
        int source_y = source_top + row * source_height / height;
        for (int col = 0; col < width; ++col) {
            int source_x = source_left + col * source_width / width;
            const unsigned char *p = picture->rgba +
                                     ((size_t)source_y * picture->width + source_x) * 4;
            blend(left + col, top + row, (unsigned)p[0] << 16 | (unsigned)p[1] << 8 | p[2], p[3]);
        }
    }
}

const void *ui_startup_logo(unsigned output_width, unsigned output_height)
{
    if (!output_width || !output_height)
        return NULL;
    int width = 0, height = 0;
    unsigned char *image = stbi_load_from_memory(startup_png, sizeof(startup_png),
                                                 &width, &height, NULL, 4);
    if (!image || width <= 0 || height <= 0) {
        stbi_image_free(image);
        return NULL;
    }
    int crop_width = width, crop_height = height;
    int crop_left = 0, crop_top = 0;
    if ((uint64_t)width * output_height > (uint64_t)height * output_width) {
        crop_width = (int)((uint64_t)height * output_width / output_height);
        crop_left = (width - crop_width) / 2;
    } else {
        crop_height = (int)((uint64_t)width * output_height / output_width);
        crop_top = (height - crop_height) / 2;
    }
    fill(0, 0, UI_WIDTH, UI_HEIGHT, 0);
    for (int y = 0; y < UI_HEIGHT; ++y) {
        int source_y = crop_top + y * crop_height / UI_HEIGHT;
        for (int x = 0; x < UI_WIDTH; ++x) {
            int source_x = crop_left + x * crop_width / UI_WIDTH;
            const unsigned char *p = image + ((size_t)source_y * width + source_x) * 4;
            canvas[y][x] = pixel((unsigned)p[0] << 16 | (unsigned)p[1] << 8 | p[2]);
        }
    }
    stbi_image_free(image);
    return canvas;
}

static unsigned glyph(const char **cursor, bool uppercase)
{
    const unsigned char *s = (const unsigned char *)*cursor;
    unsigned value = *s++;
    if (value >= 0x80) {
        if (value >= 0xc2 && value <= 0xc3 && (*s & 0xc0) == 0x80) {
            value = ((value & 0x1f) << 6) | (*s++ & 0x3f);
        } else {
            value = '?';
            while ((*s & 0xc0) == 0x80)
                ++s;
        }
    } else if (value < 32) {
        value = ' ';
    }
    *cursor = (const char *)s;
    if (uppercase && ((value >= 'a' && value <= 'z') ||
                      (value >= 0xe0 && value <= 0xfe && value != 0xf7)))
        value -= 32;
    return value;
}

static void label(const UiFont *font, int x, int y, int limit, unsigned color,
                  const char *text, bool uppercase, bool slanted)
{
    if (!text)
        return;
    int columns = (limit - 3 - (slanted ? font->height / 5 : 0)) / font->step;
    if (columns < 1)
        return;
    const char *end = text;
    for (int i = 0; *end && i < columns; ++i)
        glyph(&end, uppercase);
    bool elide = *end != '\0';
    for (int i = 0; text < end; ++i, x += font->step) {
        unsigned code = glyph(&text, uppercase);
        if (elide && i >= columns - 3)
            code = '.';
        const unsigned char *bitmap = font->pixels + (code - 32) * font->width * font->height;
        for (int row = 0; row < font->height; ++row) {
            int shift = slanted ? (font->height - 1 - row) / 5 : 0;
            for (int col = 0; col < font->width; ++col)
                blend(x + shift + col, y + row, color, *bitmap++);
        }
    }
}

static void wrap(int x, int y, int width, int lines, unsigned color, const char *text, bool uppercase)
{
    if (!text)
        return;
    for (int row = 0; *text && row < lines; ++row) {
        if (row == lines - 1) {
            label(&font_24, x, y, width, color, text, uppercase, false);
            break;
        }
        const char *end = text, *word = NULL;
        int columns = (width - 3) / font_24.step;
        for (int i = 0; *end && i < columns; ++i) {
            if (*end == ' ')
                word = end;
            glyph(&end, false);
        }
        if (*end && *end != ' ' && word && word > text)
            end = word;
        char line[128];
        size_t bytes = (size_t)(end - text);
        if (bytes >= sizeof(line))
            break;
        memcpy(line, text, bytes);
        line[bytes] = '\0';
        label(&font_24, x, y, width, color, line, uppercase, false);
        text = end;
        while (*text == ' ')
            ++text;
        y += 26;
    }
}

const void *ui_launch(const char *title, const char *detail, const char *kind, unsigned pulse)
{
    if (!title || !*title) title = "Starting game";
    if (!detail || !*detail) detail = "Preparing your game...";
    if (!kind || !*kind) kind = "GAME";
    fill(0, 0, UI_WIDTH, UI_HEIGHT, BG);
    fill(72, 72, 5, 30, ACCENT);
    label(&font_24, 92, 76, 620, INK, "TATER TUBE RETRO", true, false);

    fill(72, 145, 1136, 486, RULE);
    fill(74, 147, 1132, 482, PANEL);
    fill(74, 147, 1132, 5, ACCENT);

    label(&font_24, 112, 205, 620, ACCENT, kind, true, false);
    const char *end = title, *word = NULL;
    int columns = (620 - 3) / font_38.step;
    for (int index = 0; *end && index < columns; ++index) {
        if (*end == ' ') word = end;
        glyph(&end, false);
    }
    if (*end && word && word > title) end = word;
    char line[160];
    size_t bytes = (size_t)(end - title);
    if (bytes >= sizeof(line)) bytes = sizeof(line) - 1;
    memcpy(line, title, bytes);
    line[bytes] = 0;
    label(&font_38, 112, 267, 620, INK, line, true, false);
    while (*end == ' ') ++end;
    if (*end) label(&font_38, 112, 323, 620, INK, end, true, false);

    label(&font_24, 112, 467, 620, GRAY, detail, false, false);
    fill(112, 525, 580, 8, RULE);
    fill(112 + (int)((pulse / 5) % 5) * 116, 525, 100, 8, ACCENT);

    fill(800, 178, 354, 414, BG);
    fill(802, 180, 350, 410, RULE);
    fill(804, 182, 346, 406, BG);
    if (cover.rgba) picture_fit(&cover, 812, 190, 330, 390);
    else {
        fill(886, 362, 180, 5, ACCENT);
        label(&font_24, 870, 391, 280, GRAY, "READY TO PLAY", true, false);
    }
    return canvas;
}

static void icon(const unsigned *bits, int x, int y, int size, unsigned color)
{
    for (int row = 0; row < size; ++row)
        for (int col = 0; col < size; ++col)
            if (bits[row * 24 / size] & (1u << (col * 24 / size)))
                canvas[y + row][x + col] = pixel(color);
}

static const unsigned *symbol(Action action)
{
    switch (action) {
    case PICKS:
        return icon_picks;
    case AIR:
        return icon_air;
    case PUBLIC:
    case PUBLIC_TV:
    case VIDEOS:
    case CLIP:
        return icon_public;
    case MUSIC:
    case ALBUMS:
    case TRACKS:
    case SONG:
        return icon_tape;
    case FILE_BROWSER:
    case FILE_FOLDER:
    case FILE_ITEM:
    case FILE_LAUNCH:
        return icon_local;
    case TUBE:
    case MOVIE:
    case CATEGORIES:
    case CHANNELS:
    case TUBE_TV:
    case TV_MODE:
        return icon_tube;
    case GAMES:
    case XBOX360_LIST:
    case XBOX360_INSTALL:
    case XBOX360_ARCADE:
    case XBOX360_ARCADE_INSTALL:
    case XBOX360_INDIE:
    case XBOX360_LOCAL:
    case SYSTEM_LIST:
    case ROM:
        return icon_games;
    case PAIR:
    case PC_LINK:
    case CONNECT:
        return icon_pc;
    default:
        return icon_right;
    }
}

static int hint(int x, const char *button, const char *text, bool primary, bool align_right)
{
    if (!text)
        return x;
    int cap = strlen(button) <= 1 ? 38 : (int)strlen(button) * font_24.step + 20;
    int width = cap + 8 + (int)strlen(text) * font_24.step;
    if (align_right)
        x -= width;
    for (int row = 0; row < 38; ++row)
        for (int col = 0; col < cap; ++col) {
            int corner = col < 19 ? 18 - col : col >= cap - 19 ? col - (cap - 19) : 0;
            int dy = row < 19 ? 18 - row : row - 19;
            if (corner * corner + dy * dy <= 18 * 18)
                canvas[660 + row][x + col] = pixel(primary ? ACCENT : INK);
        }
    int key_width = (int)strlen(button) * font_24.step;
    label(&font_24, x + (cap - key_width) / 2, 666, key_width + 3, BG, button, false, false);
    label(&font_24, x + cap + 8, 666, width - cap - 5, INK, text, true, false);
    return x + width + 22;
}

#ifdef TATER_SWITCH_UI
static void status_battery(int x, int y, int percent, bool charging)
{
    fill(x, y, 29, 18, GRAY);
    fill(x + 2, y + 2, 25, 14, BG);
    fill(x + 29, y + 5, 3, 8, GRAY);
    if (percent > 0)
        fill(x + 4, y + 4, 21 * percent / 100, 10,
             percent <= 20 ? ACCENT : INK);
    if (charging) {
        fill(x + 13, y + 4, 3, 10, ACCENT);
        fill(x + 9, y + 8, 11, 3, ACCENT);
    }
}

static void status_network(int x, int y)
{
    if (switch_status.network == 2) {
        fill(x + 4, y + 3, 24, 17, INK);
        fill(x + 6, y + 5, 20, 13, BG);
        fill(x + 13, y + 20, 6, 5, INK);
        fill(x + 9, y + 25, 14, 2, INK);
        return;
    }
    const int bars = switch_status.network == 1 ? switch_status.wifi_bars : -1;
    const unsigned color = bars < 0 ? GRAY : INK;
    fill(x + 13, y + 23, 6, 5, color);
    for (int band = 1; band <= (bars < 0 ? 3 : bars); ++band) {
        const int radius = 4 * band + 3;
        for (int dy = -radius; dy <= 0; ++dy)
            for (int dx = -radius; dx <= radius; ++dx) {
                const int distance = dx * dx + dy * dy;
                if (distance <= radius * radius &&
                    distance >= (radius - 2) * (radius - 2))
                    canvas[y + 21 + dy][x + 16 + dx] = pixel(color);
            }
    }
    if (bars < 0)
        for (int step = 0; step < 24; ++step)
            fill(x + 4 + step, y + 3 + step, 2, 2, ACCENT);
}

static int status_console_width(void)
{
    if (switch_status.battery_percent < 0) return 0;
    char percent[16];
    snprintf(percent, sizeof(percent), "%d%%", switch_status.battery_percent);
    return 37 + (int)strlen(percent) * font_24.step;
}

static int status_icons(int clock_left, int clock_right)
{
    int x = clock_left - 18;
    x -= 32;
    status_network(x, 29);
    if (switch_status.controller_level >= 0) {
        x -= 18;
        x -= 62;
        icon(icon_games, x, 29, 25, GRAY);
        status_battery(x + 30, 35, switch_status.controller_level * 25, false);
    }
    if (switch_status.battery_percent >= 0) {
        char percent[16];
        snprintf(percent, sizeof(percent), "%d%%", switch_status.battery_percent);
        const int battery_x = clock_right + 18;
        status_battery(battery_x, 34, switch_status.battery_percent,
                       switch_status.charging);
        label(&font_24, battery_x + 37, 30, status_console_width() - 34,
              INK, percent, false, false);
    }
    return x;
}
#endif

static void header(const char *heading, const char *clock, bool update_available)
{
    const int clock_width = clock && *clock ? (int)strlen(clock) * font_24.step : 0;
#ifdef TATER_SWITCH_UI
    const int clock_right = RIGHT - (status_console_width() ?
                                    status_console_width() + 18 : 0);
#else
    const int clock_right = RIGHT;
#endif
    const int clock_x = clock_right - clock_width;
    int status_left = clock_x;
#ifdef TATER_SWITCH_UI
    status_left = status_icons(clock_x, clock_right);
#endif
    if (!heading) {
        icon(icon_tape, LEFT, 17, 62, ACCENT);
        label(&font_36, 113, 24, 222, INK, "Tater Tube", true, true);
        for (int row = 0; row < 34; ++row) {
            int shift = (33 - row) / 5;
            fill(330 + shift, 27 + row, 7, 1, ACCENT);
            fill(341 + shift, 27 + row, 9, 1, ACCENT);
            fill(354 + shift, 27 + row, 89, 1, ACCENT);
        }
        label(&font_24, 365, 31, 84, BG, "Retro", true, true);
    } else {
        icon(icon_back, LEFT, 21, 52, ACCENT);
        int heading_width = update_available ? 805 : 945;
#ifdef TATER_SWITCH_UI
        if (heading_width > status_left - 114)
            heading_width = status_left - 114;
#endif
        label(&font_38, 96, 23, heading_width, INK, heading, true, false);
    }
    if (clock && *clock) {
        label(&font_24, clock_x, 30, clock_width + 3, INK, clock, true, false);
        if (update_available) {
            int badge_width = 112;
            int badge_x = status_left - badge_width - 20;
            fill(badge_x, 28, badge_width, 30, ACCENT);
            label(&font_24, badge_x + 7, 31, badge_width - 14, BG, "UPDATE", true, false);
        }
    }
    fill(LEFT, 86, RIGHT - LEFT, 2, RULE);
    fill(LEFT, 638, RIGHT - LEFT, 2, RULE);
}

static void panel(const UiView *view)
{
    const UiPanel *p = &view->panel;
    fill(PANEL_X, TOP, PANEL_WIDTH, BOTTOM - TOP, PANEL);
    if (view->library && !view->section_panel && cover.rgba)
        poster(PANEL_X + 16, TOP + 12, PANEL_WIDTH - 32, ART_HEIGHT - 24);
    else
        illustration(p->art, TOP);
    if (!p->title || !view->count)
        return;
    icon(symbol(view->list[view->selected].action), PANEL_X + 18, 514, 26, ACCENT);
    label(&font_24, PANEL_X + 54, 514, PANEL_WIDTH - 72, ACCENT, p->title, true, false);
    wrap(PANEL_X + 18, 550, PANEL_WIDTH - 36, 2, INK, p->detail, false);
}

static void pick_card(const UiView *view, bool play, int index, int x)
{
    if (index < 0 || index >= view->count)
        return;
    const Row *row = &view->list[index];
    int number = 0, total = 0;
    for (int i = 0; i < view->count; ++i)
        if (view->list[i].pick_game == play) {
            ++total;
            if (i <= index)
                ++number;
        }
    bool active = index == view->selected;
    const int y = 240, width = 592, height = 310;
    fill(x, y, width, height, active ? ACCENT : RULE);
    fill(x + 3, y + 3, width - 6, height - 6, PANEL);
    fill(x + 4, y + 4, width - 8, 226, BG);
    const Picture *scene = &pick_scene[play ? 1 : 0];
    if (scene->rgba)
        picture_fit(scene, x + 4, y + 4, width - 8, 226);
    else if (active && cover.rgba)
        picture_fit(&cover, x + 4, y + 4, width - 8, 226);
    else
        icon(play ? icon_games : icon_tube, x + (width - 112) / 2, y + 58, 112, ACCENT);
    label(&font_36, x + 16, y + 242, width - 32, active ? ACCENT : INK,
          row->title, true, false);
    const char *kind = play ? row->action == ROM ? "ROM" :
#ifdef TATER_SWITCH_UI
                       "SWITCH GAME" :
#else
                       "XBOX 360 GAME" :
#endif
                       row->action == MOVIE ? "MOVIE" : "WATCH";
    char footer[64];
    snprintf(footer, sizeof(footer), "%s %d/%d  %s", play ? "PLAY" : "WATCH",
             number, total, kind);
    label(&font_24, x + 16, y + 278, width - 32, active ? ACCENT : GRAY,
          footer, true, false);
}

static void picks(const UiView *view)
{
    const Row *watch = view->pick_watch >= 0 && view->pick_watch < view->count
                       ? &view->list[view->pick_watch] : NULL;
    const Row *game = view->pick_play >= 0 && view->pick_play < view->count
                      ? &view->list[view->pick_play] : NULL;
    const Row *selected = view->selected >= 0 && view->selected < view->count
                          ? &view->list[view->selected] : NULL;
    label(&font_24, LEFT, 112, 400, ACCENT,
          view->notice && *view->notice ? view->notice : "TATER SAYS", false, false);
    char summary[400];
    if (watch && game)
        snprintf(summary, sizeof(summary), "Watch %s or play %s.", watch->title, game->title);
    else if (watch)
        snprintf(summary, sizeof(summary), "How about watching %s?", watch->title);
    else if (game)
        snprintf(summary, sizeof(summary), "How about playing %s?", game->title);
    else
        snprintf(summary, sizeof(summary), "No picks are available yet.");
    wrap(LEFT, 150, 1120, 2, INK, summary, false);
    pick_card(view, false, view->pick_watch, 32);
    pick_card(view, true, view->pick_play, 656);
    if (selected && selected->detail && *selected->detail) {
        label(&font_24, LEFT, 573, 220, ACCENT, "WHY THIS PICK", true, false);
        wrap(LEFT + 206, 573, 1020, 2, GRAY, selected->detail, false);
    }
}

static void list(const UiView *view)
{
    int step = view->library ? 57 : 74;
#ifdef TATER_SWITCH_UI
    int visible = view->library ? UI_ROWS : SWITCH_UI_SECTION_ROWS;
#else
    int visible = UI_ROWS;
#endif
    bool split = view->section_panel || (view->library && cover.rgba);
    int edge = split ? LEFT + LIST_WIDTH : RIGHT;
    int width = edge - LEFT;
    for (int i = view->scroll; i < view->count && i < view->scroll + visible; ++i) {
        const Row *row = &view->list[i];
        bool active = i == view->selected;
        unsigned ink = active ? BG : INK;
        int y = TOP + (i - view->scroll) * step;
        if (active)
            fill(LEFT, y + 1, width, step - 2, ACCENT);
        else if ((i - view->scroll) % 2 == 0)
            fill(LEFT, y + 1, width, step - 2, PANEL);
        if (active)
            icon(icon_right, edge - 44, y + (step - 32) / 2, 32, BG);
        bool with_icon = !view->library;
        if (with_icon)
            icon(symbol(row->action), LEFT + 14, y + (step - 40) / 2, 40, ink);
        const UiFont *font = view->library ? &font_24 : &font_36;
        int inset = with_icon ? 72 : 18;
        int text_end = edge - 50;
        const char *detail = row->action == XBOX360_LOCAL
                             ? "Play" :
                           (row->action == XBOX360_INSTALL || row->action == XBOX360_ARCADE_INSTALL || row->action == ROM) && row->install_checked ? ui_install_action(row)
                           : !split && !view->library ? row->detail : NULL;
        if (detail && *detail) {
            int detail_width = (int)strlen(detail) * font_24.step + 3;
            if (detail_width <= width / 2) {
                text_end -= detail_width;
                label(&font_24, text_end, y + (step - font_24.height) / 2 + 1,
                      detail_width, active ? BG : GRAY, detail, false, false);
                text_end -= 16;
            }
        }
        label(font, LEFT + inset, y + (step - font->height) / 2 + 1,
              text_end - LEFT - inset, ink, row->title, true, false);
    }
    if (!view->count) {
        label(&font_24, LEFT + 18, TOP + 34, width - 36, GRAY,
              view->shortcut ? "Nothing here yet. Press X to refresh." : "Nothing here yet.",
              false, false);
    } else if (view->count > visible) {
        int length = visible * step;
        int thumb = length * visible / view->count;
        if (thumb < 14)
            thumb = 14;
        int scrollbar = split ? PANEL_X - 13 : RIGHT + 8;
        fill(scrollbar, TOP, 4, length, RULE);
        fill(scrollbar, TOP + (length - thumb) * view->scroll / (view->count - visible),
             4, thumb, ACCENT);
    }
    if (split)
        panel(view);
}

static void keypad(const UiView *view)
{
    int columns = view->key_columns > 0 ? view->key_columns : 3;
    int left = columns == 3 ? 302 : 184;
    int span = UI_WIDTH - 2 * left;
    fill(left, 120, span, 68, PANEL);
    fill(left, 186, span, 2, ACCENT);
    label(&font_38, left + 22, 134, span - 44, INK, view->entry, false, false);
    int step = (span + 8) / columns;
    for (int i = 0; view->keys[i]; ++i) {
        int x = left + i % columns * step, y = 213 + i / columns * 94;
        bool selected = i == view->key_selection;
        char key[] = {view->keys[i], '\0'};
        if (key[0] == ' ')
            strcpy(key, "_");
        fill(x, y, step - 8, 78, selected ? ACCENT : PANEL);
        label(&font_38, x + (step - 8 - font_38.step) / 2, y + 19, 32,
              selected ? BG : INK, key, false, false);
    }
}

static void busy(const UiProgress *work)
{
    const int x = 234, y = 230, w = 812;
    fill(x, y, w, 262, PANEL);
    fill(x, y, w, 4, ACCENT);
    label(&font_36, x + 36, y + 33, w - 72, INK, work->title, true, false);
    wrap(x + 36, y + 93, w - 72, 2, GRAY, work->detail, false);
    fill(x + 36, y + 162, 740, 25, BG);
    unsigned filled = work->total ? (unsigned)(work->received * 30 / work->total) : 0;
    for (unsigned i = 0; i < 30; ++i) {
        bool on = work->total ? i < filled : (work->pulse + 30 - i) % 30 < 5;
        fill(x + 42 + 24 * (int)i, y + 167, 21, 15, on ? ACCENT : RULE);
    }
    if (work->total) {
        char label_text[60];
        snprintf(label_text, sizeof(label_text), "%llu / %llu MB   %u%%",
                 (unsigned long long)(work->received >> 20),
                 (unsigned long long)(work->total >> 20),
                 (unsigned)(work->received * 100 / work->total));
        label(&font_24, x + 36, y + 206, w - 72, ACCENT, label_text, false, false);
    }
    if (work->cancel)
        hint(RIGHT, "B", "Cancel", false, true);
}

const void *ui_draw(const UiView *view, const UiProgress *work, const char *clock)
{
    fill(0, 0, UI_WIDTH, UI_HEIGHT, BG);
    header(view->heading, clock, view->update_available);
    if (work) {
        busy(work);
        return canvas;
    }
    if (view->keys)
        keypad(view);
    else if (view->picks)
        picks(view);
    else
        list(view);

    if (view->picks) {
        int x = hint(LEFT, "A", view->action, true, false);
        x = hint(x, "Left/Right", "Watch/Play", false, false);
        x = hint(x, "Up/Down", "Next", false, false);
        hint(x, "X", "Listen", false, false);
    } else if (view->notice && *view->notice)
        wrap(LEFT, 650, 960, 2, ACCENT, view->notice, false);
    else {
        int x = hint(LEFT, "A", view->action, true, false);
        if (view->library && view->count > UI_ROWS) {
            x = hint(x, "Left/Right", "Page", false, false);
#ifdef TATER_SWITCH_UI
            x = hint(x, "ZL/ZR", "Fast Page", false, false);
#else
            x = hint(x, "LT/RT", "Fast Page", false, false);
#endif
        }
        x = hint(x, "X", view->shortcut, false, false);
        x = hint(x, "Y", view->extra, false, false);
        if (view->keys)
            hint(x, "Start", "Done", false, false);
    }
    hint(RIGHT, "B", view->back, false, true);
    return canvas;
}

static void tape_disc(int cx, int cy, int radius, unsigned color)
{
    for (int dy = -radius; dy <= radius; ++dy) {
        int dx = radius;
        while (dx * dx + dy * dy > radius * radius)
            --dx;
        fill(cx - dx, cy + dy, 2 * dx + 1, 1, color);
    }
}

static void tape_cassette(int x, int y, int width, const char *album, char side, unsigned seconds)
{
    static const unsigned stripes[] = {0xffb735, 0xff7900, 0xf04223, 0xbc2934};
    const unsigned paper = 0xffefd2, dark = 0x231e28;
    fill(x, y, width, 158, 0x77717b);
    fill(x + 3, y + 3, width - 6, 152, 0x35323d);
    for (int line = 8; line < width - 7; line += 5)
        fill(x + line, y + 5, 1, 146, 0x28252f);
    fill(x + 18, y + 12, width - 36, 111, dark);
    fill(x + 21, y + 15, width - 42, 116, paper);
    for (unsigned i = 0; i < 4; ++i)
        fill(x + 22, y + 54 + (int)i * 13, width - 44, 13, stripes[i]);
    fill(x + 28, y + 22, 30, 28, dark);
    char side_text[] = {side, '\0'};
    label(&font_24, x + 36, y + 24, 20, paper, side_text, false, false);
    label(&font_24, x + 72, y + 21, width - 152, dark, album, true, false);
    label(&font_24, x + width - 77, y + 22, 54, dark, "C60", false, false);
    fill(x + 72, y + 47, width - 144, 2, 0xb4a18a);
    int left = x + width / 4, right = x + width * 3 / 4;
    fill(left - 32, y + 47, right - left + 64, 53, dark);
    fill(left + 22, y + 55, right - left - 44, 37, 0x9a886e);
    for (int reel = 0; reel < 2; ++reel) {
        int cx = reel ? right : left, cy = y + 73;
        tape_disc(cx, cy, 26, 0x67636d);
        tape_disc(cx, cy, 22, 0x17151c);
        tape_disc(cx, cy, 18, paper);
        tape_disc(cx, cy, 9, dark);
        unsigned phase = seconds * 3 + (unsigned)reel * 2;
        for (unsigned spoke = 0; spoke < 6; ++spoke) {
            static const int offsets[8][2] = {{0,-13},{9,-9},{13,0},{9,9},
                                               {0,13},{-9,9},{-13,0},{-9,-9}};
            const int *point = offsets[(phase + spoke * 8 / 6) % 8];
            fill(cx + point[0] - 2, cy + point[1] - 2, 5, 5, dark);
        }
    }
    label(&font_24, x + 30, y + 102, 110, dark, "TYPE I", false, false);
    label(&font_24, x + width - 240, y + 102, 216, dark, "NORMAL BIAS", false, false);
    fill(x + width / 5, y + 136, width * 3 / 5, 18, 0x211f27);
    for (int screw = 0; screw < 4; ++screw) {
        int sx = x + ((screw & 1) ? width - 11 : 11);
        int sy = y + ((screw & 2) ? 145 : 12);
        tape_disc(sx, sy, 4, 0xa8a2a3);
        fill(sx - 2, sy, 5, 1, dark);
    }
}

static void tape_control(int x, int y, int width, const char *key, const char *caption, bool primary)
{
    unsigned background = primary ? ACCENT : PANEL;
    unsigned ink = primary ? BG : INK;
    fill(x, y, width, 48, background);
    fill(x, y, width, 3, primary ? 0xffb47e : RULE);
    fill(x, y + 45, width, 3, primary ? 0x9f3617 : 0x19181f);
    fill(x + 14, y + 9, 45, 30, ink);
    label(&font_24, x + 19, y + 12, 36, background, key, true, false);
    label(&font_24, x + 72, y + 12, width - 87, ink, caption, true, false);
}

const void *ui_tape(const Row *track, int index, int track_count, unsigned seconds,
                    const unsigned levels[TAPE_BANDS], bool paused, const char *clock,
                    bool update_available)
{
    fill(0, 0, UI_WIDTH, UI_HEIGHT, BG);
    header("Tape Deck", clock, update_available);
    const int cover_x = 68, cover_y = 130, cover_size = 294;
    fill(cover_x - 4, cover_y - 4, cover_size + 8, cover_size + 8, RULE);
    fill(cover_x, cover_y, cover_size, cover_size, PANEL);
    if (cover.rgba)
        picture_area(&cover, cover_x, cover_y, cover_size, cover_size);
    else {
        Picture *fallback = &artwork[UI_ART_TAPE];
        if (!fallback->rgba)
            fallback->rgba = stbi_load_from_memory(art_tape_png, sizeof(art_tape_png),
                                                   &fallback->width, &fallback->height, NULL, 4);
        if (fallback->rgba)
            picture_area(fallback, cover_x, cover_y, cover_size, cover_size);
        else
            icon(icon_tape, cover_x + 99, cover_y + 99, 96, ACCENT);
    }

    const int details = 396, available = RIGHT - details;
    label(&font_38, details, 134, available, INK, track->title, true, false);
    label(&font_24, details, 186, available - 150, ACCENT,
          *track->detail ? track->detail : "Unknown artist", false, false);
    char position[32];
    snprintf(position, sizeof(position), "%02d / %02d", index + 1, track_count);
    label(&font_24, RIGHT - 130, 186, 130, GRAY, position, false, false);
    const char *album = track->album && *track->album ? track->album : "Tater Tube Mixtape";
    label(&font_24, details, 220, available, GRAY, album, true, false);
    tape_cassette(449, 258, 700, album,
                  index < (track_count + 1) / 2 ? 'A' : 'B', seconds);

    const int bands = (TAPE_BANDS - 1) * 3 + 1;
    for (int i = 0; i < bands; ++i) {
        int band = i / 3, part = i % 3;
        unsigned level = levels[band];
        if (part)
            level = (level * (3 - part) + levels[band + 1] * part) / 3;
        if (paused)
            level = 0;
        int x = 68 + i * 1144 / bands;
        int width = (68 + (i + 1) * 1144 / bands) - x - 2;
        for (unsigned step = 0; step < 12; ++step)
            fill(x, 515 - (int)step * 6, width, 4,
                 step < level ? (step >= 9 ? 0xffefd2 : ACCENT) : 0x34333d);
    }
    char elapsed[20], total[20] = "--:--";
    snprintf(elapsed, sizeof(elapsed), "%u:%02u", seconds / 60, seconds % 60);
    unsigned duration = track->duration_seconds;
    if (duration)
        snprintf(total, sizeof(total), "%u:%02u", duration / 60, duration % 60);
    label(&font_24, 68, 532, 90, INK, elapsed, false, false);
    label(&font_24, 1120, 532, 92, GRAY, total, false, false);
    const int progress_x = 165, progress_width = 942;
    fill(progress_x, 544, progress_width, 6, RULE);
    if (duration) {
        int progress = (int)((uint64_t)progress_width *
                             (seconds < duration ? seconds : duration) / duration);
        fill(progress_x, 544, progress, 6, ACCENT);
        fill(progress_x + (progress < progress_width - 7 ? progress : progress_width - 7),
             539, 7, 16, INK);
    }
    fill(68, 563, 1144, 2, RULE);
    tape_control(68, 573, 360, "<", "Previous Track", false);
    tape_control(440, 573, 400, "A", paused ? "Resume" : "Pause", true);
    tape_control(852, 573, 360, ">", "Next Track", false);
    hint(RIGHT, "B", "Stop", false, true);
    return canvas;
}
