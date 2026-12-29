// Guide integration for kernel 17559. The XUI hook pattern and ordinals are
// adapted from XSharper by bobber360 (MIT; see licenses/XSharper-MIT.txt).
// All UI changes run on XAM's Guide thread; network and launch work stay on
// the game activity plugin's system thread.
#include "guide_hook.h"
#include "guide_library.h"
#include "accent_palette.h"

#include <xsdk/plugin.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>
typedef uint16_t char16_t;

enum { HUD_BASE = 0x913E0000, HUD_VTABLE = 0x913E1578,
       HUD_DISPATCH = 0x913E5B08, HUD_ON_MESSAGE = 0x913E8D78,
       HUD_GAMES_ON_MESSAGE = 0x913E5CF0,
       XM_NOTIFY = 0x0E, XM_KEYDOWN = 0x24, KEY_B = 0x5801,
       KEY_UP = 0x5810, KEY_DOWN = 0x5811,
       KEY_STICK_UP = 0x5820, KEY_STICK_DOWN = 0x5821,
       XN_FOCUS_IN = 2, XN_PRESS = 7, BROWSER_ROWS = 7, BROWSER_VISIBLE = 6,
       BROWSER_LIMIT = 4096, GAMES_RECENT = 0, GAMES_INSTALLED = 1,
       GAMES_APPS = 2, SENSOR_COUNT = 4, FOOTER_COUNT = 5 };

typedef uint32_t XuiObject;
typedef int32_t (*XuiMessage)(void *, uint32_t *);
typedef int32_t (*XuiChild)(XuiObject, XuiObject *);
typedef int32_t (*XuiFromHandle)(XuiObject, void **);
typedef int32_t (*XuiCreate)(const char16_t *, XuiObject *);
typedef int32_t (*XuiAdd)(XuiObject, XuiObject);
typedef int32_t (*XuiById)(XuiObject, const char16_t *, XuiObject *);
typedef int32_t (*XuiGetId)(XuiObject, const char16_t **);
typedef int32_t (*XuiPropId)(XuiObject, const char16_t *, uint32_t *);
typedef int32_t (*XuiProp)(XuiObject, uint32_t, uint32_t, uint32_t *);
typedef void (*XuiValue)(uint32_t *);
typedef int32_t (*XuiString)(uint32_t *, const char16_t *);
typedef int32_t (*XuiAttach)(XuiObject);
typedef int32_t (*XuiFocus)(XuiObject);
typedef int32_t (*XuiVisual)(XuiObject, XuiObject *);

static struct {
    XuiChild first, next, parent;
    XuiFromHandle from_handle;
    XuiCreate create;
    XuiAdd add;
    XuiById by_id;
    XuiGetId get_id;
    XuiPropId prop_id;
    XuiProp get_prop, set_prop;
    XuiValue value_init, value_free;
    XuiString value_string;
    XuiAttach attach;
    XuiFocus focus;
    XuiVisual visual;
} xui;

static XuiObject scene_seen, home_button, files_button, tray_button,
                 sign_in_button, footer[FOOTER_COUNT], browser_rows[BROWSER_ROWS];
static bool hook_done, hook_ready;
static bool browser_open;
static bool games_open, games_ready;
static unsigned games_view;
static XuiObject games_host_seen, games_scene_seen, games_recent_button, games_my_button,
                 games_apps_button,
                 games_rows[BROWSER_ROWS], games_hidden[16];
static bool games_hidden_visible[16];
enum { ACCENT_LIMIT = 32 };
static struct { XuiObject button, overlay, text; } accent_entries[ACCENT_LIMIT];
static unsigned accent_count;
static XuiObject accent_focused;
static XuiObject accent_last_focused;
static volatile uint32_t accent_argb = 0xffff4a00u;
static uint32_t accent_applied_argb = 0xffff4a00u;
static unsigned games_hidden_count, games_scroll, games_focus, games_total;
static HANDLE games_file;
static XuiMessage games_original;
static char game_launch_request[768];
static volatile unsigned action_requested;
static unsigned guide_close_attempts, guide_close_wait;
static uint32_t (*send_guide_button)(uint32_t);
static volatile unsigned temperature[4]; // tenths of a Celsius degree
static const char browser_root[] = "\\Device\\Harddisk0\\Partition1\\";
static char browser_path[512] = "\\Device\\Harddisk0\\Partition1\\";
static char browser_launch_path[512];
typedef struct { char name[256]; bool folder; uint64_t size; } BrowserEntry;
static BrowserEntry browser_entries[BROWSER_LIMIT];
static unsigned browser_scroll, browser_focus, browser_total, browser_error;
static const char16_t *const browser_ids[BROWSER_ROWS] = {
    u"btnTaterBrowseUp", u"btnTaterBrowse1", u"btnTaterBrowse2",
    u"btnTaterBrowse3", u"btnTaterBrowse4", u"btnTaterBrowse5",
    u"btnTaterBrowse6"
};
static const char16_t *const game_ids[BROWSER_ROWS] = {
    u"btnTaterGameUp", u"btnTaterGame1", u"btnTaterGame2",
    u"btnTaterGame3", u"btnTaterGame4", u"btnTaterGame5",
    u"btnTaterGame6"
};
static const char game_library_path[] =
    "\\Device\\Harddisk0\\Partition1\\Apps\\Tater-Tube-Retro-Xbox360\\guide-library.bin";
static const char game_recent_path[] =
    "\\Device\\Harddisk0\\Partition1\\Apps\\Tater-Tube-Retro-Xbox360\\guide-recent.bin";
static const char game_apps_path[] =
    "\\Device\\Harddisk0\\Partition1\\Apps\\Tater-Tube-Retro-Xbox360\\guide-apps.bin";
static const char installed_version_path[] =
    "\\Device\\Harddisk0\\Partition1\\Apps\\Tater-Tube-Retro-Xbox360\\retro-version.txt";

static bool good(int32_t status) { return status >= 0; }

static bool read_installed_version(char version[24])
{
    unsigned length = 0;
    while (installed_version_path[length]) ++length;
    const ANSI_STRING name = {(uint16_t)length, (uint16_t)(length + 1), installed_version_path};
    const OBJECT_ATTRIBUTES attributes = {0, &name, 0};
    IO_STATUS_BLOCK io = {0};
    HANDLE file = 0;
    NTSTATUS status = NtCreateFile(&file, GENERIC_READ | SYNCHRONIZE,
                                   &attributes, &io, 0, FILE_ATTRIBUTE_NORMAL,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN,
                                   FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!good(status)) return false;
    char record[32] = {0};
    status = NtReadFile(file, 0, 0, 0, &io, record, sizeof(record), 0);
    (void)NtClose(file);
    unsigned bytes = (unsigned)io.information;
    static const char prefix[] = "TTRV1 ";
    if (!good(status) || bytes < sizeof(prefix) + 5 || bytes >= sizeof(record) ||
        record[bytes - 1] != '\n') return false;
    for (unsigned i = 0; i < sizeof(prefix) - 1; ++i)
        if (record[i] != prefix[i]) return false;
    unsigned dots = 0, digits = 0, used = 0;
    for (unsigned i = sizeof(prefix) - 1; i + 1 < bytes; ++i) {
        char c = record[i];
        if (c >= '0' && c <= '9') {
            if (++digits > 6) return false;
        } else if (c == '.' && digits && dots < 2) {
            ++dots;
            digits = 0;
        } else return false;
        if (used + 1 >= 24) return false;
        version[used++] = c;
    }
    if (dots != 2 || !digits) return false;
    version[used] = 0;
    return true;
}

static void *xam_export(HANDLE xam, uint32_t ordinal)
{
    void *address = 0;
    if (!good(XexGetProcedureAddress(xam, ordinal, &address))) return 0;
    return address;
}

static void u16_from_ascii(char16_t *out, unsigned capacity, const char *source)
{
    unsigned i = 0;
    while (i + 1 < capacity && source[i]) { out[i] = (uint8_t)source[i]; ++i; }
    out[i] = 0;
}

static void u16_from_utf8(char16_t *out, unsigned capacity, const char *source)
{
    unsigned used = 0;
    while (*source && used + 1 < capacity) {
        unsigned char first = (unsigned char)*source++;
        unsigned code = first;
        if (first >= 0xC2 && first <= 0xDF &&
            ((unsigned char)source[0] & 0xC0) == 0x80) {
            code = ((first & 31u) << 6) | ((unsigned char)*source++ & 63u);
        } else if (first >= 0xE0 && first <= 0xEF && source[0] && source[1] &&
                   ((unsigned char)source[0] & 0xC0) == 0x80 &&
                   ((unsigned char)source[1] & 0xC0) == 0x80) {
            code = ((first & 15u) << 12) | (((unsigned char)source[0] & 63u) << 6) |
                   ((unsigned char)source[1] & 63u);
            source += 2;
        } else if (first >= 0x80) code = '?';
        if (code >= 0xD800 && code <= 0xDFFF) code = '?';
        out[used++] = (char16_t)code;
    }
    out[used] = 0;
}

static void ascii_from_u16(char *out, unsigned capacity, const char16_t *source)
{
    unsigned i = 0;
    if (source) while (i + 1 < capacity && source[i]) {
        out[i] = source[i] < 128 ? (char)source[i] : '?';
        ++i;
    }
    out[i] = 0;
}

static int ascii_format(char *out, unsigned size, const char *pattern, ...)
{
    va_list args;
    va_start(args, pattern);
    int result = _vsnprintf(out, size, pattern, args);
    va_end(args);
    return result;
}

static unsigned integer_from_float_bits(uint32_t bits)
{
    if (bits & 0x80000000u) return 0;
    unsigned exponent = (bits >> 23) & 255u;
    if (exponent < 127 || exponent > 150) return 0;
    return ((bits & 0x7fffffu) | 0x800000u) >> (150u - exponent);
}

static uint32_t float_bits_from_integer(unsigned value)
{
    if (!value) return 0;
    unsigned highest = 31u - (unsigned)__builtin_clz(value);
    if (highest > 23) return 0;
    return ((highest + 127u) << 23) | ((value << (23u - highest)) & 0x7fffffu);
}

static bool get_property(XuiObject object, const char16_t *name, uint32_t value[8])
{
    uint32_t id = 0;
    xui.value_init(value);
    return good(xui.prop_id(object, name, &id)) &&
           good(xui.get_prop(object, id, 0, value));
}

static bool set_property(XuiObject object, const char16_t *name, uint32_t value[8])
{
    uint32_t id = 0;
    return good(xui.prop_id(object, name, &id)) &&
           good(xui.set_prop(object, id, 0, value));
}

static bool set_string(XuiObject object, const char16_t *name, const char16_t *text)
{
    uint32_t value[8];
    xui.value_init(value);
    bool ok = good(xui.value_string(value, text)) && set_property(object, name, value);
    xui.value_free(value);
    return ok;
}

static void refresh_version_label(void)
{
    if (!footer[4]) return;
    char installed[24];
    const char *version = read_installed_version(installed) ? installed : TATER_RETRO_VERSION;
    char label[80];
    char16_t wide[80];
    if (!ascii_format(label, sizeof(label), "Tater Tube Retro %s", version)) return;
    u16_from_ascii(wide, 80, label);
    (void)set_string(footer[4], u"Text", wide);
}

static bool copy_property(XuiObject from, XuiObject to, const char16_t *name)
{
    uint32_t value[8];
    bool ok = get_property(from, name, value);
    if (ok) ok = set_property(to, name, value);
    xui.value_free(value);
    return ok;
}

static bool show(XuiObject object, bool visible)
{
    uint32_t value[8];
    bool ok = get_property(object, u"Show", value);
    if (ok) { value[1] = visible ? 1u : 0u; ok = set_property(object, u"Show", value); }
    xui.value_free(value);
    return ok;
}

static bool move_to(XuiObject object, unsigned y)
{
    uint32_t position[8];
    bool ok = get_property(object, u"Position", position);
    if (ok) {
        position[2] = float_bits_from_integer(y);
        ok = set_property(object, u"Position", position);
    }
    xui.value_free(position);
    return ok;
}

static bool move_x(XuiObject object, unsigned x)
{
    uint32_t position[8];
    bool ok = get_property(object, u"Position", position);
    if (ok) {
        position[1] = float_bits_from_integer(x);
        ok = set_property(object, u"Position", position);
    }
    xui.value_free(position);
    return ok;
}

static bool set_number(XuiObject object, const char16_t *name, uint32_t bits)
{
    uint32_t value[8];
    bool ok = get_property(object, name, value);
    if (ok) { value[1] = bits; ok = set_property(object, name, value); }
    xui.value_free(value);
    return ok;
}

static bool accent_has_button(XuiObject button)
{
    if (!button) return false;
    if (button == home_button || button == files_button || button == tray_button ||
        button == sign_in_button || button == games_recent_button ||
        button == games_my_button || button == games_apps_button) return true;
    for (unsigned i = 0; i < BROWSER_ROWS; ++i)
        if (button == browser_rows[i] || button == games_rows[i]) return true;
    return false;
}

static bool expand_accent_image(XuiObject overlay, bool cover_bottom)
{
    uint32_t width[8], height[8], position[8];
    bool have_width = get_property(overlay, u"Width", width);
    bool have_height = get_property(overlay, u"Height", height);
    bool have_position = get_property(overlay, u"Position", position);
    unsigned w = have_width ? integer_from_float_bits(width[1]) : 0;
    unsigned h = have_height ? integer_from_float_bits(height[1]) : 0;
    unsigned x = have_position ? integer_from_float_bits(position[1]) : 0;
    bool ok = have_width && have_height && have_position &&
              w >= 20 && w < 1024 && h >= 16 && h < 128;
    if (ok) {
        width[1] = float_bits_from_integer(w + 4);
        height[1] = float_bits_from_integer(h + (cover_bottom ? 2 : 0));
        position[1] = x >= 2 ? float_bits_from_integer(x - 2) :
                      x == 1 ? 0xbf800000u : 0xc0000000u;
        ok = set_property(overlay, u"Width", width) &&
             set_property(overlay, u"Height", height) &&
             set_property(overlay, u"Position", position);
    }
    xui.value_free(width);
    xui.value_free(height);
    xui.value_free(position);
    xsdk_plugin_log("guide: accent bounds width=%u height=%u x=%u bottom=%u expanded=%u",
                    w, h, x, cover_bottom, ok);
    return ok;
}

static bool accent_attach(XuiObject button)
{
    if (!xui.visual || !button || accent_count >= ACCENT_LIMIT) return false;
    XuiObject visual = 0;
    if (!good(xui.visual(button, &visual)) || !visual) return false;
    XuiObject green = 0;
    if (!good(xui.by_id(visual, u"GreenHighlight", &green)) || !green) return false;
    XuiObject label = 0;
    if (!good(xui.by_id(visual, u"text_Label", &label)) || !label) return false;
    XuiObject green_parent = 0, label_parent = 0;
    int32_t green_parent_result = xui.parent ? xui.parent(green, &green_parent) : -1;
    int32_t label_parent_result = xui.parent ? xui.parent(label, &label_parent) : -1;
    if (!good(green_parent_result) || !good(label_parent_result) ||
        !green_parent || green_parent != label_parent) return false;
    XuiObject overlay = 0;
    if (!good(xui.create(u"XuiImage", &overlay)) || !overlay) return false;
    bool dimensions = set_string(overlay, u"Id", u"TaterAccent") &&
                      copy_property(green, overlay, u"Width") &&
                      copy_property(green, overlay, u"Height") &&
                      copy_property(green, overlay, u"Position");
    if (!dimensions) return false;
    bool cover_bottom = button == files_button || button == tray_button ||
                        button == sign_in_button || button == games_apps_button;
    if (!expand_accent_image(overlay, cover_bottom)) return false;
    bool image = set_string(overlay, u"ImagePath",
                            cover_bottom ?
                            u"file://\\Device\\Harddisk0\\Partition1\\Apps\\Tater-Tube-Retro-Xbox360\\guide-accent-white-tall.png" :
                            u"file://\\Device\\Harddisk0\\Partition1\\Apps\\Tater-Tube-Retro-Xbox360\\guide-accent-white.png");
    bool sizing = set_number(overlay, u"SizeMode", 16u);
    bool tint = sizing && image && set_number(overlay, u"ColorFactor", accent_argb);
    int32_t image_add = tint ? xui.add(visual, overlay) : -1;
    if (!good(image_add)) return false;
    XuiObject text = 0;
    bool text_ready = good(xui.create(u"XuiText", &text)) && text &&
                      set_string(text, u"Id", u"TaterAccentText") &&
                      copy_property(label, text, u"Width") &&
                      copy_property(label, text, u"Height") &&
                      copy_property(label, text, u"Position") &&
                      copy_property(button, text, u"Text");
    if (text_ready) {
        (void)copy_property(label, text, u"PointSize");
        (void)copy_property(label, text, u"TextStyle");
        (void)set_number(text, u"TextColor", 0xffffffffu);
        text_ready = good(xui.add(visual, text));
    }
    if (!text_ready) { (void)show(overlay, false); return false; }
    accent_entries[accent_count].button = button;
    accent_entries[accent_count].overlay = overlay;
    accent_entries[accent_count].text = text;
    ++accent_count;
    accent_last_focused = 0;
    xsdk_plugin_log("guide: accent attached button=%08X visual=%08X count=%u",
                    button, visual, accent_count);
    return true;
}

static void accent_tick(void)
{
    if (!accent_has_button(accent_focused)) accent_focused = 0;
    bool attached = false;
    if (accent_focused) {
        bool known = false;
        for (unsigned i = 0; i < accent_count; ++i)
            if (accent_entries[i].button == accent_focused) { known = true; break; }
        if (!known) attached = accent_attach(accent_focused);
    }
    uint32_t color = accent_argb;
    bool recolor = color != accent_applied_argb;
    for (unsigned i = 0; i < accent_count; ++i)
        if (accent_entries[i].button == accent_focused) {
            (void)copy_property(accent_focused, accent_entries[i].text, u"Text");
            break;
        }
    if (!attached && !recolor && accent_focused == accent_last_focused) return;
    for (unsigned i = 0; i < accent_count; ++i) {
        if (recolor) (void)set_number(accent_entries[i].overlay, u"ColorFactor", color);
        bool selected = accent_entries[i].button == accent_focused;
        (void)show(accent_entries[i].overlay, selected);
        (void)show(accent_entries[i].text, selected);
    }
    if (recolor) xsdk_plugin_log("guide: accent color=%08X", color);
    accent_applied_argb = color;
    accent_last_focused = accent_focused;
}

static XuiObject make_button(XuiObject parent, XuiObject model, unsigned y,
                             const char16_t *id, const char16_t *label)
{
    XuiObject object = 0;
    if (!good(xui.create(u"XuiButton", &object)) || !object) return 0;
    bool ok = set_string(object, u"Id", id) &&
              copy_property(model, object, u"Visual");
    if (ok) ok = good(xui.attach(object));
    ok = ok && copy_property(model, object, u"Width") &&
         copy_property(model, object, u"Height");
    uint32_t position[8];
    bool has_position = get_property(model, u"Position", position);
    if (has_position) {
        position[2] = float_bits_from_integer(y);
        ok = ok && set_property(object, u"Position", position);
    } else ok = false;
    xui.value_free(position);
    ok = ok && set_string(object, u"Text", label) && good(xui.add(parent, object));
    return ok ? object : 0;
}

static XuiObject make_text(XuiObject parent, XuiObject model, unsigned y,
                           const char16_t *id, const char16_t *label)
{
    XuiObject object = 0;
    if (!good(xui.create(u"XuiText", &object)) || !object) return 0;
    bool ok = set_string(object, u"Id", id) &&
              copy_property(model, object, u"Width") &&
              copy_property(model, object, u"Height") &&
              copy_property(model, object, u"Position") &&
              move_to(object, y) &&
              set_string(object, u"Text", label) &&
              good(xui.add(parent, object));
    return ok ? object : 0;
}

static void refresh_temperature_labels(void)
{
    static const char *const format_text[SENSOR_COUNT] = {
        "CPU %u.%u C", "GPU %u.%u C", "MEM %u.%u C", "CASE %u.%u C"
    };
    for (unsigned i = 0; i < SENSOR_COUNT; ++i) {
        if (!footer[i]) continue;
        unsigned value = temperature[i];
        char ascii[32];
        char16_t label[32];
        int count = ascii_format(ascii, sizeof(ascii), format_text[i],
                                 value / 10, value % 10);
        if (count < 0 || (unsigned)count >= sizeof(ascii)) continue;
        u16_from_ascii(label, 32, ascii);
        for (unsigned j = 0; label[j]; ++j) {
            if (label[j] == ' ' && label[j + 1] == 'C' &&
                j && label[j - 1] >= '0' && label[j - 1] <= '9')
                label[j] = 0x00B0;
        }
        (void)set_string(footer[i], u"Text", label);
    }
}

static unsigned ascii_length(const char *value)
{
    unsigned length = 0;
    while (value[length]) ++length;
    return length;
}

static int browser_compare(const BrowserEntry *left, const BrowserEntry *right)
{
    if (left->folder != right->folder) return left->folder ? -1 : 1;
    for (unsigned i = 0;; ++i) {
        unsigned a = (uint8_t)left->name[i], b = (uint8_t)right->name[i];
        if (a >= 'A' && a <= 'Z') a += 'a' - 'A';
        if (b >= 'A' && b <= 'Z') b += 'a' - 'A';
        if (a != b) return a < b ? -1 : 1;
        if (!a) return 0;
    }
}

static void browser_swap(unsigned a, unsigned b)
{
    volatile uint8_t *left = (volatile uint8_t *)&browser_entries[a];
    volatile uint8_t *right = (volatile uint8_t *)&browser_entries[b];
    for (unsigned i = 0; i < sizeof(BrowserEntry); ++i) {
        uint8_t byte = left[i];
        left[i] = right[i];
        right[i] = byte;
    }
}

static void browser_sift(unsigned root, unsigned end)
{
    while (root * 2 + 1 < end) {
        unsigned child = root * 2 + 1;
        if (child + 1 < end && browser_compare(&browser_entries[child], &browser_entries[child + 1]) < 0)
            ++child;
        if (browser_compare(&browser_entries[root], &browser_entries[child]) >= 0) return;
        browser_swap(root, child);
        root = child;
    }
}

static void sort_browser_entries(void)
{
    if (browser_total < 2) return;
    for (unsigned start = browser_total / 2; start > 0; --start)
        browser_sift(start - 1, browser_total);
    for (unsigned end = browser_total; end > 1; --end) {
        browser_swap(0, end - 1);
        browser_sift(0, end - 1);
    }
}

// Keep the directory's names in memory so moving through the Guide list never
// waits on the hard drive. The scan runs only when a folder is opened.
static void scan_browser_directory(void)
{
    browser_total = 0;
    browser_error = 0;
    browser_scroll = 0;
    unsigned path_length = ascii_length(browser_path);
    xsdk_plugin_log("guide: scanning folder %s", browser_path);
    const ANSI_STRING name = {(uint16_t)path_length, (uint16_t)(path_length + 1), browser_path};
    const OBJECT_ATTRIBUTES attributes = {0, &name, 0};
    IO_STATUS_BLOCK io = {0};
    HANDLE directory = 0;
    NTSTATUS status = NtCreateFile(&directory, GENERIC_READ | SYNCHRONIZE,
                                   &attributes, &io, 0, FILE_ATTRIBUTE_DIRECTORY,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN,
                                   FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!good(status)) {
        browser_error = (unsigned)status;
        xsdk_plugin_log("guide: folder open failed %08X", browser_error);
        return;
    }
    static const char wildcard[] = "*";
    const ANSI_STRING all = {1, 2, wildcard};
    static uint64_t buffer[64];
    bool first = true;
    for (unsigned queried = 0; queried < BROWSER_LIMIT && browser_total < BROWSER_LIMIT; ++queried) {
        for (unsigned i = 0; i < 64; ++i) buffer[i] = 0;
        status = NtQueryDirectoryFile(directory, 0, 0, 0, &io,
                                      (FILE_DIRECTORY_INFORMATION *)buffer, sizeof(buffer),
                                      first ? &all : 0, first ? 1 : 0);
        first = false;
        if (status == STATUS_NO_MORE_FILES || status == STATUS_NO_SUCH_FILE) break;
        if (!good(status)) { browser_error = (unsigned)status; break; }
        unsigned offset = 0;
        for (;;) {
            if (offset + sizeof(FILE_DIRECTORY_INFORMATION) > sizeof(buffer)) break;
            const FILE_DIRECTORY_INFORMATION *item =
                (const FILE_DIRECTORY_INFORMATION *)((const uint8_t *)buffer + offset);
            unsigned bytes = item->file_name_length;
            if (bytes && bytes <= 255 &&
                offset + sizeof(FILE_DIRECTORY_INFORMATION) + bytes <= sizeof(buffer) &&
                !(bytes == 1 && item->file_name[0] == '.') &&
                !(bytes == 2 && item->file_name[0] == '.' && item->file_name[1] == '.')) {
                unsigned slot = browser_total++;
                for (unsigned i = 0; i < bytes; ++i)
                    browser_entries[slot].name[i] = item->file_name[i];
                browser_entries[slot].name[bytes] = 0;
                browser_entries[slot].folder = !!(item->attributes & FILE_ATTRIBUTE_DIRECTORY);
                browser_entries[slot].size = item->end_of_file;
                if (browser_total == BROWSER_LIMIT) break;
            }
            unsigned next = item->next_entry_offset;
            if (!next || next < sizeof(FILE_DIRECTORY_INFORMATION) ||
                offset + next >= sizeof(buffer)) break;
            offset += next;
        }
    }
    (void)NtClose(directory);
    sort_browser_entries();
    xsdk_plugin_log("guide: folder scan complete entries=%u status=%08X",
                    browser_total, browser_error);
}

static void browser_label(unsigned index, const char *text)
{
    if (!browser_rows[index]) return;
    char16_t label[80];
    u16_from_ascii(label, 80, text);
    (void)set_string(browser_rows[index], u"Text", u"");
    (void)set_string(browser_rows[index], u"Text", label);
}

static void browser_entry_label(unsigned row, bool folder, const char *name)
{
    if (!browser_rows[row]) return;
    char16_t label[80];
    // Filled and outlined symbols are supported by the Guide font.
    label[0] = folder ? 0x25A0 : 0x25A1;
    label[1] = ' ';
    u16_from_ascii(label + 2, 78, name);
    (void)set_string(browser_rows[row], u"Text", u"");
    (void)set_string(browser_rows[row], u"Text", label);
}

static void refresh_browser_rows(void)
{
    char ascii[80];
    const char *suffix = browser_path + sizeof(browser_root) - 1;
    unsigned suffix_length = ascii_length(suffix);
    if (suffix_length > 29) suffix += suffix_length - 29;
    (void)ascii_format(ascii, sizeof(ascii), "<  Hdd1:\\%s%s",
                       suffix_length > 29 ? "..." : "", suffix);
    browser_label(0, ascii);
    unsigned visible = browser_error || !browser_total ? 1 : browser_total - browser_scroll;
    if (visible > BROWSER_VISIBLE) visible = BROWSER_VISIBLE;
    for (unsigned i = 0; i < BROWSER_VISIBLE; ++i) {
        (void)show(browser_rows[i + 1], i < visible);
        if (i < visible) {
            unsigned next = i + 1 < visible ? i + 2 :
                            browser_scroll + visible < browser_total ? 0 : i + 1;
            (void)set_string(browser_rows[i + 1], u"NavDown", browser_ids[next]);
            if (i == 0)
                (void)set_string(browser_rows[1], u"NavUp",
                                 browser_ids[browser_scroll ? BROWSER_VISIBLE : 0]);
        }
        unsigned index = browser_scroll + i;
        if (browser_error) {
            (void)ascii_format(ascii, sizeof(ascii), "Folder error %08X", browser_error);
            browser_label(i + 1, i ? " " : ascii);
        } else if (index < browser_total) {
            const char *name = browser_entries[index].name;
            browser_entry_label(i + 1, browser_entries[index].folder, name);
        } else {
            browser_label(i + 1, i || browser_total ? " " : "Empty folder");
        }
    }
}

static void close_browser(void)
{
    browser_open = false;
    for (unsigned i = 0; i < BROWSER_ROWS; ++i)
        if (browser_rows[i]) (void)show(browser_rows[i], false);
    if (home_button) (void)show(home_button, true);
    if (files_button) { (void)show(files_button, true); (void)xui.focus(files_button); }
    if (tray_button) (void)show(tray_button, true);
    if (sign_in_button) (void)show(sign_in_button, true);
    for (unsigned i = 0; i < FOOTER_COUNT; ++i)
        if (footer[i]) (void)show(footer[i], true);
}

static void open_browser(void)
{
    for (unsigned i = 0; i < BROWSER_ROWS; ++i)
        if (!browser_rows[i]) return;
    browser_open = true;
    if (home_button) (void)show(home_button, false);
    if (files_button) (void)show(files_button, false);
    if (tray_button) (void)show(tray_button, false);
    if (sign_in_button) (void)show(sign_in_button, false);
    for (unsigned i = 0; i < FOOTER_COUNT; ++i)
        if (footer[i]) (void)show(footer[i], false);
    for (unsigned i = 0; i < BROWSER_ROWS; ++i)
        (void)show(browser_rows[i], true);
    for (unsigned i = 0; i < sizeof(browser_root); ++i)
        browser_path[i] = browser_root[i];
    scan_browser_directory();
    refresh_browser_rows();
    browser_focus = 1;
    (void)xui.focus(browser_rows[1]);
    xsdk_plugin_log("guide: opening Hdd1 file browser");
}

static void browser_up(void)
{
    unsigned length = ascii_length(browser_path);
    if (length <= sizeof(browser_root) - 1) { close_browser(); return; }
    --length; // skip the current folder's trailing separator
    while (length > sizeof(browser_root) - 1 && browser_path[length - 1] != '\\')
        --length;
    browser_path[length] = 0;
    scan_browser_directory();
    refresh_browser_rows();
    browser_focus = 1;
    (void)xui.focus(browser_rows[1]);
}

static bool browser_press(unsigned row)
{
    if (row == 0) { browser_up(); return false; }
    unsigned index = browser_scroll + row - 1;
    if (index >= browser_total) return false;
    const char *name = browser_entries[index].name;
    unsigned base = ascii_length(browser_path), size = ascii_length(name);
    if (base + size + 2 >= sizeof(browser_path)) {
        browser_label(row, "Path is too long");
        return false;
    }
    if (browser_entries[index].folder) {
        for (unsigned i = 0; i < size; ++i) browser_path[base + i] = name[i];
        browser_path[base + size] = '\\';
        browser_path[base + size + 1] = 0;
        scan_browser_directory();
        refresh_browser_rows();
        browser_focus = 1;
        (void)xui.focus(browser_rows[1]);
        return false;
    }
    bool xex = size >= 4 && name[size - 4] == '.' &&
               (name[size - 3] == 'x' || name[size - 3] == 'X') &&
               (name[size - 2] == 'e' || name[size - 2] == 'E') &&
               (name[size - 1] == 'x' || name[size - 1] == 'X');
    if (!xex) {
        unsigned kb = (unsigned)(browser_entries[index].size / 1024u);
        char detail[80];
        (void)ascii_format(detail, sizeof(detail), "File: %u KB  (.xex apps launch)", kb);
        browser_label(row, detail);
        return false;
    }
    for (unsigned i = 0; i < base; ++i) browser_launch_path[i] = browser_path[i];
    for (unsigned i = 0; i <= size; ++i) browser_launch_path[base + i] = name[i];
    guide_close_attempts = guide_close_wait = 0;
    __sync_synchronize();
    action_requested = GUIDE_ACTION_LAUNCH_FILE;
    close_browser();
    xsdk_plugin_log("guide: selected XEX; closing browser for launch");
    return true;
}

static void close_game_index(void)
{
    if (games_file) (void)NtClose(games_file);
    games_file = 0;
    games_total = 0;
}

static bool open_game_index(unsigned view)
{
    close_game_index();
    const char *path = view == GAMES_RECENT ? game_recent_path :
                       view == GAMES_APPS ? game_apps_path : game_library_path;
    unsigned length = ascii_length(path);
    const ANSI_STRING name = {(uint16_t)length, (uint16_t)(length + 1), path};
    const OBJECT_ATTRIBUTES attributes = {0, &name, 0};
    IO_STATUS_BLOCK io = {0};
    NTSTATUS status = NtCreateFile(&games_file, GENERIC_READ | SYNCHRONIZE,
                                   &attributes, &io, 0, FILE_ATTRIBUTE_NORMAL,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN,
                                   FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!good(status)) { games_file = 0; return false; }
    GuideGameHeader header;
    status = NtReadFile(games_file, 0, 0, 0, &io, &header, sizeof(header), 0);
    static const char library_magic[] = "TTGLB2";
    static const char recent_magic[] = "TTRCB2";
    static const char apps_magic[] = "TTAPB1";
    const char *magic = view == GAMES_RECENT ? recent_magic :
                        view == GAMES_APPS ? apps_magic : library_magic;
    unsigned limit = view == GAMES_RECENT ? GUIDE_RECENT_LIMIT :
                     view == GAMES_APPS ? GUIDE_APP_LIMIT : GUIDE_GAME_LIMIT;
    bool valid = good(status) && io.information == sizeof(header) &&
                 header.count <= limit;
    for (unsigned i = 0; valid && i < 6; ++i)
        if (header.magic[i] != magic[i]) valid = false;
    if (!valid) { close_game_index(); return false; }
    games_total = header.count;
    xsdk_plugin_log("guide: %s index opened count=%u",
                    view == GAMES_RECENT ? "recent" :
                    view == GAMES_APPS ? "apps" : "installed", games_total);
    return true;
}

static bool read_game(unsigned index, GuideGameRecord *record)
{
    if (!games_file || index >= games_total) return false;
    uint64_t offset = sizeof(GuideGameHeader) + (uint64_t)index * sizeof(*record);
    IO_STATUS_BLOCK io = {0};
    NTSTATUS status = NtReadFile(games_file, 0, 0, 0, &io, record, sizeof(*record), &offset);
    if (!good(status) || io.information != sizeof(*record)) return false;
    bool title_end = false, path_end = false;
    for (unsigned i = 0; i < sizeof(record->title); ++i)
        if (!record->title[i]) { title_end = true; break; }
    for (unsigned i = 0; i < sizeof(record->path); ++i)
        if (!record->path[i]) { path_end = true; break; }
    return title_end && path_end &&
           (record->kind == 'G' || record->kind == 'A' ||
            record->kind == 'I' || record->kind == 'R' ||
            record->kind == 'X');
}

static void game_row_label(unsigned row, const char *text)
{
    if (!games_rows[row]) return;
    char16_t label[80];
    u16_from_utf8(label, 80, text);
    (void)set_string(games_rows[row], u"Text", u"");
    (void)set_string(games_rows[row], u"Text", label);
}

static void refresh_game_rows(void)
{
    game_row_label(0, games_view == GAMES_RECENT ? "<  Recent" :
                      games_view == GAMES_APPS ? "<  My Apps" : "<  My Games");
    unsigned visible = games_total > games_scroll ? games_total - games_scroll : 1;
    if (visible > BROWSER_VISIBLE) visible = BROWSER_VISIBLE;
    for (unsigned i = 0; i < BROWSER_VISIBLE; ++i) {
        (void)show(games_rows[i + 1], i < visible);
        if (i < visible) {
            unsigned next = i + 1 < visible ? i + 2 :
                            games_scroll + visible < games_total ? 0 : i + 1;
            (void)set_string(games_rows[i + 1], u"NavDown", game_ids[next]);
            if (!i)
                (void)set_string(games_rows[1], u"NavUp",
                                 game_ids[games_scroll ? BROWSER_VISIBLE : 0]);
        }
        if (games_scroll + i < games_total) {
            GuideGameRecord record;
            game_row_label(i + 1, read_game(games_scroll + i, &record)
                                  ? record.title : "Could not read game");
        } else {
            game_row_label(i + 1, i ? " " : games_view == GAMES_RECENT ?
                           "No recent games yet" : games_file ?
                           games_view == GAMES_APPS ? "No installed apps" :
                           "No installed games" : "Indexing installed items");
        }
    }
}

static void close_games(void)
{
    games_open = false;
    close_game_index();
    for (unsigned i = 0; i < BROWSER_ROWS; ++i)
        if (games_rows[i]) (void)show(games_rows[i], false);
    for (unsigned i = 0; i < games_hidden_count; ++i)
        (void)show(games_hidden[i], games_hidden_visible[i]);
    XuiObject focus = games_view == GAMES_RECENT ? games_recent_button :
                      games_view == GAMES_APPS ? games_apps_button : games_my_button;
    if (focus) (void)xui.focus(focus);
}

static void open_games(unsigned view)
{
    if (!games_ready) return;
    games_view = view;
    games_scroll = 0;
    games_focus = 1;
    (void)open_game_index(view);
    games_hidden_count = 0;
    XuiObject child = 0;
    if (good(xui.first(games_scene_seen, &child))) for (; child; ) {
        bool ours = false;
        for (unsigned i = 0; i < BROWSER_ROWS; ++i)
            if (child == games_rows[i]) { ours = true; break; }
        const char16_t *id = 0;
        if (!ours && games_hidden_count < 16 &&
            good(xui.get_id(child, &id)) && id &&
            id[0] == 'b' && id[1] == 't' && id[2] == 'n') {
            uint32_t value[8];
            bool visible = get_property(child, u"Show", value) && value[1];
            xui.value_free(value);
            games_hidden[games_hidden_count] = child;
            games_hidden_visible[games_hidden_count++] = visible;
            (void)show(child, false);
        }
        XuiObject next = 0;
        if (!good(xui.next(child, &next))) break;
        child = next;
    }
    games_open = true;
    for (unsigned i = 0; i < BROWSER_ROWS; ++i)
        (void)show(games_rows[i], true);
    refresh_game_rows();
    (void)xui.focus(games_rows[1]);
    xsdk_plugin_log("guide: opened %s list count=%u",
                    view == GAMES_RECENT ? "Recent" :
                    view == GAMES_APPS ? "My Apps" : "My Games", games_total);
}

static bool game_press(unsigned row)
{
    if (!row) { close_games(); return false; }
    unsigned index = games_scroll + row - 1;
    GuideGameRecord record;
    if (!read_game(index, &record)) return false;
    int bytes = ascii_format(game_launch_request, sizeof(game_launch_request),
                             "TT360:PLAY:%c\t%s\t%s", record.kind, record.title, record.path);
    if (bytes < 0 || (unsigned)bytes >= sizeof(game_launch_request)) return false;
    guide_close_attempts = guide_close_wait = 0;
    __sync_synchronize();
    action_requested = GUIDE_ACTION_PLAY_GAME;
    close_games();
    xsdk_plugin_log("guide: selected installed %c game; closing Guide for Retro launch", record.kind);
    return true;
}

static void insert_games_tab(XuiObject scene, XuiObject recent, XuiObject mine)
{
    games_scene_seen = scene;
    games_recent_button = games_my_button = games_apps_button = 0;
    games_ready = false;
    games_open = false;
    close_game_index();
    XuiObject downloads = 0, redeem = 0;
    (void)xui.by_id(scene, u"btnActiveDownloads", &downloads);
    (void)xui.by_id(scene, u"btnRedeemCode", &redeem);
    unsigned top = 0, step = 28;
    uint32_t value[8];
    if (get_property(recent, u"Position", value))
        top = integer_from_float_bits(value[2]);
    xui.value_free(value);
    if (get_property(recent, u"Height", value)) {
        unsigned measured = integer_from_float_bits(value[1]);
        if (measured >= 20 && measured <= 40) step = measured;
    }
    xui.value_free(value);
    unsigned mine_y = top + step;
    if (get_property(mine, u"Position", value))
        mine_y = integer_from_float_bits(value[2]);
    xui.value_free(value);
    unsigned apps_y = mine_y + step;
    if (downloads && get_property(downloads, u"Position", value))
        apps_y = integer_from_float_bits(value[2]);
    xui.value_free(value);
    games_recent_button = make_button(scene, recent, top,
                                      u"btnTaterRecent", u"Recent");
    games_my_button = make_button(scene, mine, mine_y,
                                  u"btnTaterMyGames", u"My Games");
    games_apps_button = make_button(scene, downloads ? downloads : mine, apps_y,
                                    u"btnTaterMyApps", u"My Apps");
    if (!games_recent_button || !games_my_button || !games_apps_button) return;
    (void)set_string(games_recent_button, u"NavDown", u"btnTaterMyGames");
    (void)set_string(games_my_button, u"NavUp", u"btnTaterRecent");
    (void)set_string(games_my_button, u"NavDown", u"btnTaterMyApps");
    (void)set_string(games_apps_button, u"NavUp", u"btnTaterMyGames");
    (void)copy_property(recent, games_recent_button, u"NavLeft");
    (void)copy_property(recent, games_recent_button, u"NavRight");
    (void)copy_property(mine, games_my_button, u"NavLeft");
    (void)copy_property(mine, games_my_button, u"NavRight");
    (void)copy_property(mine, games_apps_button, u"NavLeft");
    (void)copy_property(mine, games_apps_button, u"NavRight");
    (void)show(recent, false);
    (void)show(mine, false);
    if (downloads) (void)show(downloads, false);
    if (redeem) (void)show(redeem, false);
    for (unsigned i = 0; i < BROWSER_ROWS; ++i) {
        games_rows[i] = make_button(scene, recent, top + step * i, game_ids[i], u" ");
        if (!games_rows[i]) return;
        (void)set_string(games_rows[i], u"NavUp", game_ids[i ? i - 1 : 0]);
        (void)set_string(games_rows[i], u"NavDown",
                         game_ids[i + 1 < BROWSER_ROWS ? i + 1 : i]);
        (void)show(games_rows[i], false);
    }
    games_ready = true;
    (void)xui.focus(games_recent_button);
    accent_focused = games_recent_button;
    xsdk_plugin_log("guide: Games tab ready scene=%08X recent=%08X mine=%08X apps=%08X",
                    scene, recent, mine, games_apps_button);
}

static void insert_home_tab(XuiObject tab, XuiObject tray)
{
    XuiObject home = 0, files = 0, profile = 0, create = 0, sign_in = 0;
    char16_t home_id[48];
    home_id[0] = 0;
    uint32_t tray_position[8];
    unsigned tray_y = 10000;
    if (get_property(tray, u"Position", tray_position))
        tray_y = integer_from_float_bits(tray_position[2]);
    xui.value_free(tray_position);
    (void)xui.by_id(tab, u"btnHome", &home);
    unsigned best_y = 10000;
    XuiObject child = 0;
    if (good(xui.first(tab, &child))) for (; child; ) {
        const char16_t *id = 0;
        if (good(xui.get_id(child, &id)) && id && id[0]) {
            uint32_t item_position[8];
            unsigned y = 10000;
            if (get_property(child, u"Position", item_position))
                y = integer_from_float_bits(item_position[2]);
            xui.value_free(item_position);
            char ascii_id[48];
            ascii_from_u16(ascii_id, sizeof(ascii_id), id);
            xsdk_plugin_log("guide: Home tab child %s y=%u", ascii_id, y);
            if (!home && child != tray && y < tray_y && y < best_y &&
                id[0] == 'b' && id[1] == 't' && id[2] == 'n') {
                home = child;
                best_y = y;
            }
        }
        XuiObject next = 0;
        if (!good(xui.next(child, &next))) break;
        child = next;
    }
    if (!home) {
        xsdk_plugin_log("guide: Home row unavailable, tray y=%u", tray_y);
        return;
    }
    const char16_t *found_id = 0;
    if (good(xui.get_id(home, &found_id)) && found_id)
        for (unsigned i = 0; i + 1 < 48 && found_id[i]; ++i) {
            home_id[i] = found_id[i];
            home_id[i + 1] = 0;
        }
    if (!home_id[0]) return;
    uint32_t position[8], height[8];
    unsigned top = 0, step = 28;
    if (get_property(home, u"Position", position))
        top = integer_from_float_bits(position[2]);
    xui.value_free(position);
    if (get_property(home, u"Height", height)) {
        unsigned measured = integer_from_float_bits(height[1]);
        if (measured >= 20 && measured <= 40) step = measured;
    }
    xui.value_free(height);

    (void)xui.by_id(tab, u"btnFileBrowser", &files);
    (void)xui.by_id(tab, u"btnRecoverGamertag", &profile);
    (void)xui.by_id(tab, u"btnCreateNewGamertag", &create);
    (void)xui.by_id(tab, u"btnSignIn", &sign_in);
    bool created_files = !files;
    if (!files)
        files = make_button(tab, home, top + step, u"btnTaterFiles", u"File Browser");
    if (!files) {
        xsdk_plugin_log("guide: could not add File Browser button");
        return;
    }
    home_button = home;
    files_button = files;
    tray_button = tray;
    sign_in_button = sign_in;
    (void)set_string(home, u"Text", u"Tater Tube Home");
    (void)set_string(files, u"Text", u"File Browser");
    (void)show(files, true);
    (void)move_to(home, top);
    (void)move_to(files, top + step);
    (void)move_to(tray, top + step * 2);
    if (profile) (void)show(profile, false);
    if (create) (void)show(create, false);

    const char16_t *file_id = created_files ? u"btnTaterFiles" : u"btnFileBrowser";
    (void)set_string(home, u"NavDown", file_id);
    (void)set_string(files, u"NavUp", home_id);
    (void)set_string(files, u"NavDown", u"btnDiscInTray");
    (void)set_string(tray, u"NavUp", file_id);
    unsigned footer_y = top + step * 3 + 8;
    if (sign_in) {
        (void)move_to(sign_in, top + step * 3);
        (void)set_string(tray, u"NavDown", u"btnSignIn");
        (void)set_string(sign_in, u"NavUp", u"btnDiscInTray");
        (void)set_string(sign_in, u"NavDown", u"btnSignIn");
        footer_y += step;
    } else {
        (void)set_string(tray, u"NavDown", u"btnDiscInTray");
    }
    static const char16_t *const sensor_ids[SENSOR_COUNT] = {
        u"txtTaterCpu", u"txtTaterGpu", u"txtTaterMem", u"txtTaterCase"
    };
    uint32_t home_width[8];
    unsigned panel_width = 323;
    if (get_property(home, u"Width", home_width)) {
        unsigned measured = integer_from_float_bits(home_width[1]);
        if (measured >= 256 && measured <= 500) panel_width = measured;
    }
    xui.value_free(home_width);
    const unsigned column_width = 120, column_gap = 16;
    unsigned left_x = panel_width > column_width * 2 + column_gap ?
                      (panel_width - column_width * 2 - column_gap) / 2 : 0;
    for (unsigned i = 0; i < SENSOR_COUNT; ++i) {
        unsigned x = left_x + (i % 2 ? column_width + column_gap : 0);
        unsigned y = footer_y + (i >= 2 ? 24 : 0);
        footer[i] = make_text(tab, home, y, sensor_ids[i], u"");
        if (!footer[i]) continue;
        (void)move_x(footer[i], x);
        (void)set_number(footer[i], u"Width", float_bits_from_integer(column_width));
        (void)set_number(footer[i], u"Height", float_bits_from_integer(20));
        (void)set_number(footer[i], u"TextColor", 0xff586066u);
        (void)set_number(footer[i], u"TextStyle", 0x110u); // left aligned within each column
    }
    footer[4] = make_text(tab, home, 182, u"txtTaterVersion", u"");
    if (footer[4]) {
        (void)set_number(footer[4], u"Height", float_bits_from_integer(16));
        (void)set_number(footer[4], u"PointSize", 0x41200000u); // 10 pt
        (void)set_number(footer[4], u"TextStyle", 1040u); // centered
    }
    refresh_version_label();
    refresh_temperature_labels();
    for (unsigned i = 0; i < BROWSER_ROWS; ++i) {
        browser_rows[i] = make_button(tab, home, top + step * i, browser_ids[i], u" ");
        if (!browser_rows[i]) continue;
        (void)set_string(browser_rows[i], u"NavUp", browser_ids[i ? i - 1 : 0]);
        (void)set_string(browser_rows[i], u"NavDown",
                         browser_ids[i + 1 < BROWSER_ROWS ? i + 1 : i]);
        (void)show(browser_rows[i], false);
    }
    xsdk_plugin_log("guide: Home tab customized home=%08X files=%08X footer=%u",
                    home, files, !!footer[0] + !!footer[1] + !!footer[2] +
                    !!footer[3] + !!footer[4]);
}

static void update_guide_chrome(XuiObject host)
{
    if (!xui.parent) return;
    XuiObject chrome = 0, header = 0, y_button = 0;
    XuiObject current = host;
    for (unsigned depth = 0; current && depth < 7; ++depth) {
        if (!header) {
            (void)xui.by_id(current, u"Header", &header);
            if (header) chrome = current;
        }
        if (!y_button) (void)xui.by_id(current, u"btnY", &y_button);
        if (header && y_button) break;
        XuiObject parent = 0;
        if (!good(xui.parent(current, &parent)) || parent == current) break;
        current = parent;
    }
    bool title = false, button = false, legend = false;
    if (header) title = set_string(header, u"Text", u"Tater Tube Guide");
    if (y_button) button = set_string(y_button, u"Text", u"Tater Tube Home");
    if (chrome) legend = set_string(chrome, u"LegendY", u"Tater Tube Home");
    xsdk_plugin_log("guide: chrome scene=%08X legend=%u title=%08X/%u Y=%08X/%u",
                    chrome, legend, header, title, y_button, button);
}

static void log_guide_tabs(XuiObject host)
{
    static XuiObject seen[32];
    static unsigned seen_count;
    XuiObject tab = 0;
    if (!good(xui.first(host, &tab))) return;
    for (unsigned i = 0; tab && i < 8; ++i) {
        bool known = false;
        for (unsigned j = 0; j < seen_count; ++j)
            if (seen[j] == tab) { known = true; break; }
        if (known) goto next_tab;
        if (seen_count < sizeof(seen) / sizeof(seen[0])) seen[seen_count++] = tab;
        const char16_t *id = 0;
        char name[64] = "(unnamed)";
        if (good(xui.get_id(tab, &id)) && id && id[0])
            ascii_from_u16(name, sizeof(name), id);
        xsdk_plugin_log("guide: tab %u id=%s object=%08X", i, name, tab);
        XuiObject child = 0;
        if (good(xui.first(tab, &child))) for (unsigned j = 0; child && j < 12; ++j) {
            const char16_t *child_id = 0;
            char child_name[64] = "(unnamed)";
            if (good(xui.get_id(child, &child_id)) && child_id && child_id[0])
                ascii_from_u16(child_name, sizeof(child_name), child_id);
            xsdk_plugin_log("guide: tab %u child %u id=%s", i, j, child_name);
            XuiObject next_child = 0;
            if (!good(xui.next(child, &next_child))) break;
            child = next_child;
        }
next_tab:;
        XuiObject next = 0;
        if (!good(xui.next(tab, &next))) break;
        tab = next;
    }
}

static int32_t on_games_message(void *self, uint32_t *message);

static void log_games_tab_handler(XuiObject host)
{
    if (!xui.parent || !xui.from_handle) return;
    XuiObject current = host;
    for (unsigned depth = 0; current && depth < 5; ++depth) {
        const char16_t *id = 0;
        char name[64] = "(unnamed)";
        if (good(xui.get_id(current, &id)) && id && id[0])
            ascii_from_u16(name, sizeof(name), id);
        XuiObject games = 0;
        (void)xui.by_id(current, u"Tab1", &games);
        xsdk_plugin_log("guide: ancestor %u id=%s handle=%08X games=%08X",
                        depth, name, current, games);
        if (games) {
            void *object = 0;
            int32_t result = xui.from_handle(games, &object);
            uint32_t vtable = object ? *(const uint32_t *)object : 0;
            xsdk_plugin_log("guide: GamesTab object status=%08X pointer=%08X vtable=%08X",
                            (unsigned)result, (unsigned)(uintptr_t)object, vtable);
            if (good(result) && vtable >= HUD_BASE && vtable < 0x91480000u) {
                volatile uint32_t *slots = (volatile uint32_t *)(uintptr_t)vtable;
                xsdk_plugin_log("guide: GamesTab handlers dispatch=%08X message=%08X",
                                slots[0], slots[1]);
                if (!games_original && slots[0] == HUD_DISPATCH &&
                    slots[1] == HUD_GAMES_ON_MESSAGE) {
                    games_original = (XuiMessage)(uintptr_t)slots[1];
                    slots[1] = (uint32_t)(uintptr_t)on_games_message;
                    uintptr_t line = (uintptr_t)&slots[1] & ~(uintptr_t)127;
                    __asm__ volatile("dcbst 0,%0; sync" : : "r"(line) : "memory");
                    xsdk_plugin_log("guide: Games & Apps handler installed");
                }
            }
            return;
        }
        XuiObject parent = 0;
        if (!good(xui.parent(current, &parent)) || parent == current) break;
        current = parent;
    }
}

static int32_t on_games_message(void *self, uint32_t *message)
{
    uint32_t *data = message[0] == 0x14 ? (uint32_t *)(uintptr_t)message[4] : 0;
    if (data && message[1] == XM_NOTIFY && data[0] == XN_FOCUS_IN)
        accent_focused = data[1];
    if (games_open && data && message[1] == XM_NOTIFY && data[0] == XN_FOCUS_IN) {
        for (unsigned row = 0; row < BROWSER_ROWS; ++row) {
            if (data[1] != games_rows[row]) continue;
            if (row == 0 && games_focus == BROWSER_VISIBLE &&
                games_scroll + BROWSER_VISIBLE < games_total) {
                ++games_scroll;
                refresh_game_rows();
                games_focus = BROWSER_VISIBLE;
                (void)xui.focus(games_rows[BROWSER_VISIBLE]);
            } else if (row == BROWSER_VISIBLE && games_focus == 1 && games_scroll) {
                --games_scroll;
                refresh_game_rows();
                games_focus = 1;
                (void)xui.focus(games_rows[1]);
            } else games_focus = row;
            break;
        }
    }
    if (games_open && data && message[1] == XM_KEYDOWN) {
        if (data[0] == KEY_B) {
            close_games();
            message[2] = 1;
            return 0;
        }
        bool down = data[0] == KEY_DOWN || data[0] == KEY_STICK_DOWN;
        bool up = data[0] == KEY_UP || data[0] == KEY_STICK_UP;
        if (down && games_focus == BROWSER_VISIBLE &&
            games_scroll + BROWSER_VISIBLE < games_total) {
            ++games_scroll;
            refresh_game_rows();
            message[2] = 1;
            return 0;
        }
        if (up && games_focus == 1 && games_scroll) {
            --games_scroll;
            refresh_game_rows();
            message[2] = 1;
            return 0;
        }
        unsigned last = games_total - games_scroll;
        if (!last) last = 1;
        if (last > BROWSER_VISIBLE) last = BROWSER_VISIBLE;
        if (down && games_focus < last) ++games_focus;
        if (up && games_focus) --games_focus;
    }
    if (data && message[1] == XM_NOTIFY && data[0] == XN_PRESS) {
        if (games_open) for (unsigned row = 0; row < BROWSER_ROWS; ++row)
            if (data[1] == games_rows[row]) {
                (void)game_press(row);
                message[2] = 1;
                return 0;
            }
        if (games_ready && data[1] == games_recent_button) {
            open_games(GAMES_RECENT);
            message[2] = 1;
            return 0;
        }
        if (games_ready && data[1] == games_my_button) {
            open_games(GAMES_INSTALLED);
            message[2] = 1;
            return 0;
        }
        if (games_ready && data[1] == games_apps_button) {
            open_games(GAMES_APPS);
            message[2] = 1;
            return 0;
        }
    }
    int32_t result = games_original(self, message);
    XuiObject host = *(XuiObject *)((uint8_t *)self + 4);
    if (host && host != games_host_seen) {
        XuiObject recent = 0, mine = 0, scene = host;
        (void)xui.by_id(scene, u"btnQuickLaunch", &recent);
        (void)xui.by_id(scene, u"btnGamesLibrary", &mine);
        if (!recent || !mine) {
            XuiObject child = 0;
            if (good(xui.first(host, &child))) for (; child; ) {
                XuiObject candidate_recent = 0, candidate_mine = 0;
                (void)xui.by_id(child, u"btnQuickLaunch", &candidate_recent);
                (void)xui.by_id(child, u"btnGamesLibrary", &candidate_mine);
                if (candidate_recent && candidate_mine) {
                    scene = child;
                    recent = candidate_recent;
                    mine = candidate_mine;
                    break;
                }
                XuiObject next = 0;
                if (!good(xui.next(child, &next))) break;
                child = next;
            }
        }
        if (recent && mine) {
            games_host_seen = host;
            insert_games_tab(scene, recent, mine);
        }
    }
    accent_tick();
    return result;
}

static int32_t on_message(void *self, uint32_t *message)
{
    uint32_t *data = message[0] == 0x14 ? (uint32_t *)(uintptr_t)message[4] : 0;
    if (data && message[1] == XM_NOTIFY && data[0] == XN_FOCUS_IN)
        accent_focused = data[1];
    if (browser_open && data && message[1] == XM_NOTIFY && data[0] == XN_FOCUS_IN) {
        for (unsigned row = 0; row < BROWSER_ROWS; ++row) {
            if (data[1] != browser_rows[row]) continue;
            if (row == 0 && browser_focus == BROWSER_VISIBLE &&
                browser_scroll + BROWSER_VISIBLE < browser_total) {
                ++browser_scroll;
                refresh_browser_rows();
                browser_focus = BROWSER_VISIBLE;
                (void)xui.focus(browser_rows[BROWSER_VISIBLE]);
                xsdk_plugin_log("guide: browser scrolled down to %u/%u", browser_scroll, browser_total);
            } else if (row == BROWSER_VISIBLE && browser_focus == 1 && browser_scroll) {
                --browser_scroll;
                refresh_browser_rows();
                browser_focus = 1;
                (void)xui.focus(browser_rows[1]);
                xsdk_plugin_log("guide: browser scrolled up to %u/%u", browser_scroll, browser_total);
            } else browser_focus = row;
            break;
        }
    }
    if (browser_open && data && message[1] == XM_KEYDOWN) {
        xsdk_plugin_log("guide: browser key=%08X focus=%u scroll=%u count=%u",
                        data[0], browser_focus, browser_scroll, browser_total);
        if (data[0] == KEY_B) {
            browser_up();
            message[2] = 1;
            return 0;
        }
        bool down = data[0] == KEY_DOWN || data[0] == KEY_STICK_DOWN;
        bool up = data[0] == KEY_UP || data[0] == KEY_STICK_UP;
        if (down && browser_focus == BROWSER_VISIBLE &&
            browser_scroll + BROWSER_VISIBLE < browser_total) {
            ++browser_scroll;
            refresh_browser_rows();
            message[2] = 1;
            return 0;
        }
        if (up && browser_focus == 1 && browser_scroll) {
            --browser_scroll;
            refresh_browser_rows();
            message[2] = 1;
            return 0;
        }
        unsigned last = browser_total - browser_scroll;
        if (!last) last = 1;
        if (last > BROWSER_VISIBLE) last = BROWSER_VISIBLE;
        if (down && browser_focus < last) ++browser_focus;
        if (up && browser_focus) --browser_focus;
    }
    if (data && message[1] == XM_NOTIFY && data[0] == XN_PRESS) {
        if (browser_open) for (unsigned i = 0; i < BROWSER_ROWS; ++i)
            if (data[1] == browser_rows[i]) {
                (void)browser_press(i);
                message[2] = 1;
                return 0;
            }
        if (scene_seen && data[1] == files_button) {
            xsdk_plugin_log("guide: File Browser pressed");
            if (!browser_open) open_browser();
            message[2] = 1;
            return 0;
        }
        if (scene_seen && data[1] == home_button) {
            action_requested = GUIDE_ACTION_HOME;
            message[2] = 1;
            return 0;
        }
    }
    if (data && message[1] == XM_NOTIFY && data[0] == XN_FOCUS_IN)
        refresh_version_label();
    int32_t result = ((XuiMessage)(uintptr_t)HUD_ON_MESSAGE)(self, message);
    XuiObject host = *(XuiObject *)((uint8_t *)self + 4);
    if (host) log_guide_tabs(host);
    XuiObject tab = 0;
    if (!good(xui.first(host, &tab))) return result;
    for (; tab; ) {
        XuiObject tray = 0;
        if (good(xui.by_id(tab, u"btnDiscInTray", &tray)) && tray) {
            if (tab != scene_seen) {
                scene_seen = tab;
                home_button = files_button = tray_button = sign_in_button = 0;
                browser_open = false;
                accent_count = 0;
                accent_last_focused = 0;
                for (unsigned i = 0; i < FOOTER_COUNT; ++i) footer[i] = 0;
                for (unsigned i = 0; i < BROWSER_ROWS; ++i) browser_rows[i] = 0;
                insert_home_tab(tab, tray);
                accent_focused = home_button;
                update_guide_chrome(host);
                log_games_tab_handler(host);
            }
            break;
        }
        XuiObject next = 0;
        if (!good(xui.next(tab, &next))) break;
        tab = next;
    }
    accent_tick();
    return result;
}

static bool resolve_xui(HANDLE xam)
{
#define RESOLVE(member, ordinal) do { \
    xui.member = (void *)xam_export(xam, ordinal); \
    if (!xui.member) return false; \
} while (0)
    RESOLVE(first, 0x32B); RESOLVE(next, 0x330);
    RESOLVE(create, 0x325);
    RESOLVE(add, 0x328); RESOLVE(by_id, 0x32A); RESOLVE(get_id, 0x32E);
    RESOLVE(prop_id, 0x348); RESOLVE(get_prop, 0x347); RESOLVE(set_prop, 0x37C);
    RESOLVE(value_init, 0x379); RESOLVE(value_free, 0x37A);
    RESOLVE(value_string, 0x37B); RESOLVE(attach, 0x38A); RESOLVE(focus, 0x337);
    xui.visual = (void *)xam_export(xam, 0x395);
    xui.parent = (void *)xam_export(xam, 0x331);
    xui.from_handle = (void *)xam_export(xam, 0x346);
#undef RESOLVE
    return true;
}

static void sample_temperatures(void)
{
    static int (*send_smc)(uint8_t *, uint8_t *);
    if (!send_smc) {
        HANDLE kernel = 0;
        if (!good(XexGetModuleHandle("xboxkrnl.exe", &kernel))) return;
        send_smc = (void *)xam_export(kernel, 0x29);
        if (!send_smc) return;
    }
    uint8_t command[16] = {7}, response[16] = {0};
    if (send_smc(command, response)) return;
    for (unsigned i = 0; i < 4; ++i) {
        unsigned raw = response[i * 2 + 1] | ((unsigned)response[i * 2 + 2] << 8);
        temperature[i] = raw * 10u / 256u;
    }
}

static void sample_accent_color(void)
{
    static const char path[] =
        "\\Device\\Harddisk0\\Partition1\\Apps\\Tater-Tube-Retro-Xbox360\\retro360-options.cfg";
    const ANSI_STRING name = {(uint16_t)(sizeof(path) - 1),
                              (uint16_t)sizeof(path), path};
    const OBJECT_ATTRIBUTES attributes = {0, &name, 0};
    IO_STATUS_BLOCK io = {0};
    HANDLE file = 0;
    NTSTATUS status = NtCreateFile(&file, GENERIC_READ | SYNCHRONIZE,
                                   &attributes, &io, 0, FILE_ATTRIBUTE_NORMAL,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN,
                                   FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!good(status)) return;
    char contents[32] = {0};
    status = NtReadFile(file, 0, 0, 0, &io, contents, sizeof(contents) - 1, 0);
    (void)NtClose(file);
    static const char magic[] = "TT360OPT1 ";
    bool valid = good(status);
    for (unsigned i = 0; i < sizeof(magic) - 1 && valid; ++i)
        valid = contents[i] == magic[i];
    if (valid && contents[10] >= '0' && contents[10] <= '7' &&
        contents[11] == ' ')
        accent_argb = 0xff000000u | retro_accent_rgb[contents[10] - '0'];
}

void guide_hook_poll(void)
{
    static unsigned seconds;
    if (seconds++ % 10u == 0) sample_temperatures();
    sample_accent_color();
    if (hook_done) return;
    HANDLE module = 0, xam = 0;
    if (!good(XexGetModuleHandle("hud.xex", &module)) || !module) return;
    hook_done = true;
    uint32_t base = ((uint32_t *)module)[6];
    volatile uint32_t *const vtable = (volatile uint32_t *)(uintptr_t)HUD_VTABLE;
    if (XboxKrnlVersion->build != 17559 || base != HUD_BASE) {
        xsdk_plugin_log("guide: unsupported HUD base=%08X kernel=%u", base,
                        (unsigned)XboxKrnlVersion->build);
        return;
    }
    if (vtable[0] != HUD_DISPATCH || vtable[1] != HUD_ON_MESSAGE) {
        xsdk_plugin_log("guide: HUD handlers differ: %08X %08X", vtable[0], vtable[1]);
        return;
    }
    if (!good(XexGetModuleHandle("xam.xex", &xam)) || !resolve_xui(xam)) {
        xsdk_plugin_log("guide: XAM XUI exports unavailable");
        return;
    }
    send_guide_button = (void *)xam_export(xam, 0x506); // XamInputSendXenonButtonPress
    vtable[1] = (uint32_t)(uintptr_t)on_message;
    uintptr_t line = (uintptr_t)&vtable[1] & ~(uintptr_t)127;
    __asm__ volatile("dcbst 0,%0; sync" : : "r"(line) : "memory");
    hook_ready = true;
    xsdk_plugin_log("guide: Tater Tube Guide hook installed");
}

unsigned guide_hook_take_action(char *path, unsigned capacity)
{
    unsigned action = action_requested;
    if ((action == GUIDE_ACTION_LAUNCH_FILE || action == GUIDE_ACTION_PLAY_GAME) &&
        XamIsUIActive()) {
        if (send_guide_button && guide_close_attempts < 3 &&
            (!guide_close_attempts || ++guide_close_wait >= 2)) {
            ++guide_close_attempts;
            guide_close_wait = 0;
            uint32_t result = send_guide_button(0); // controller 1
            xsdk_plugin_log("guide: Guide close attempt=%u status=%08X",
                            guide_close_attempts, result);
        }
        return GUIDE_ACTION_NONE;
    }
    action_requested = GUIDE_ACTION_NONE;
    guide_close_attempts = guide_close_wait = 0;
    if (action == GUIDE_ACTION_LAUNCH_FILE || action == GUIDE_ACTION_PLAY_GAME) {
        __sync_synchronize();
        const char *selected = action == GUIDE_ACTION_LAUNCH_FILE ?
                               browser_launch_path : game_launch_request;
        unsigned i = 0;
        if (!path || !capacity) return GUIDE_ACTION_NONE;
        while (i + 1 < capacity && selected[i]) {
            path[i] = selected[i];
            ++i;
        }
        path[i] = 0;
        if (selected[i]) return GUIDE_ACTION_NONE;
    } else if (path && capacity) path[0] = 0;
    return hook_ready ? action : GUIDE_ACTION_NONE;
}
