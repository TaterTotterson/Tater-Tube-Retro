#include <xsdk/plugin.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdbool.h>
#include "guide_hook.h"

static const char log_path[] =
    "\\Device\\Harddisk0\\Partition1\\Apps\\Tater-Tube-Retro-Xbox360\\retro-presence.log";
static const char config_path[] =
    "\\Device\\Harddisk0\\Partition1\\Apps\\Tater-Tube-Retro-Xbox360\\retro360.cfg";
static const char queue_path[] =
    "\\Device\\Harddisk0\\Partition1\\Apps\\Tater-Tube-Retro-Xbox360\\retro-activity-queue.bin";
enum { caller = 1, family_ipv4 = 2, stream_socket = 1, tcp = 6,
       socket_level = 0xffff, insecure_option = 0x5801,
       send_timeout_option = 0x1005, receive_timeout_option = 0x1006 };

typedef uint32_t (*CurrentTitleId)(void);
typedef struct { uint16_t family, port; uint8_t address[4], zero[8]; } Ipv4Address;
typedef struct { Ipv4Address address; char host[24], token[65]; } Server;

static unsigned length(const char *s)
{
    unsigned n = 0;
    while (s[n]) ++n;
    return n;
}

static bool format(char *out, unsigned size, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int32_t n = _vsnprintf(out, size, fmt, args);
    va_end(args);
    if (n < 0 || (unsigned)n >= size) return false;
    out[n] = 0;
    return true;
}

static bool read_config(char *buffer, unsigned capacity)
{
    ANSI_STRING name = {(uint16_t)length(config_path), (uint16_t)(length(config_path) + 1), config_path};
    OBJECT_ATTRIBUTES attributes = {0, &name, 0};
    IO_STATUS_BLOCK io = {0};
    HANDLE file = 0;
    NTSTATUS status = NtCreateFile(&file, GENERIC_READ | SYNCHRONIZE, &attributes, &io, 0,
                                   FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   FILE_OPEN, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(status)) {
        xsdk_plugin_log("presence: config open status=%08X", (unsigned)status);
        return false;
    }
    status = NtReadFile(file, 0, 0, 0, &io, buffer, capacity - 1, 0);
    (void)NtClose(file);
    if (!NT_SUCCESS(status) || !io.information || io.information >= capacity - 1) return false;
    buffer[io.information] = 0;
    return true;
}

static bool parse_server(Server *server)
{
    char config[128];
    if (!read_config(config, sizeof(config))) return false;
    unsigned i = 0;
    while (config[i] && config[i] != '\r' && config[i] != '\n' && i < sizeof(server->host) - 1) {
        server->host[i] = config[i]; ++i;
    }
    server->host[i] = 0;
    if (config[i] != '\r' && config[i] != '\n') return false;
    const char *p = server->host;
    for (unsigned octet = 0; octet < 4; ++octet) {
        unsigned value = 0, digits = 0;
        while (*p >= '0' && *p <= '9' && digits < 3) {
            value = value * 10 + (unsigned)(*p++ - '0'); ++digits;
        }
        char separator = octet == 3 ? ':' : '.';
        if (!digits || value > 255 || *p != separator) return false;
        server->address.address[octet] = (uint8_t)value;
        ++p;
    }
    unsigned port = 0, digits = 0;
    while (*p >= '0' && *p <= '9' && digits < 5) {
        port = port * 10 + (unsigned)(*p++ - '0'); ++digits;
    }
    if (!digits || !port || port > 65535 || *p) return false;
    server->address.family = family_ipv4;
    // PowerPC is big-endian, matching the network byte order used by Winsock.
    server->address.port = (uint16_t)port;
    if (config[i] == '\r') ++i;
    if (config[i] == '\n') ++i;
    for (unsigned t = 0; t < 64; ++t, ++i) {
        char c = config[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
        server->token[t] = c;
    }
    server->token[64] = 0;
    return config[i] == 0 || config[i] == '\r' || config[i] == '\n';
}

static bool network_start(void)
{
    uint8_t params[13] = {13}; // Match xSDK's default XNet socket limits.
    uint8_t wsadata[400];
    int start = NetDll_XNetStartup(caller, params);
    int wsa = start == 0 ? NetDll_WSAStartup(caller, 0x0202, wsadata) : start;
    if (wsa) xsdk_plugin_log("presence: network startup status=%d", wsa);
    return wsa == 0;
}

static bool winsock_resume(void)
{
    uint8_t wsadata[400];
    int error = NetDll_WSAStartup(caller, 0x0202, wsadata);
    if (error) xsdk_plugin_log("presence: Winsock resume status=%d", error);
    return error == 0;
}

static int send_all(int socket, const char *buffer)
{
    unsigned total = length(buffer), sent = 0;
    while (sent < total) {
        int result = NetDll_send(caller, socket, buffer + sent, (int)(total - sent), 0);
        if (result <= 0) return result ? -NetDll_WSAGetLastError() : -1;
        sent += (unsigned)result;
    }
    return 0;
}

static int report(const Server *server, uint32_t title, uint32_t session,
                  uint32_t started, unsigned elapsed, bool playing)
{
    char body[256], request[512], response[64];
    if (!format(body, sizeof(body),
                "{\"session_id\":\"x360-%08X-%08X\",\"started_at_ms\":%u,"
                "\"state\":\"%s\",\"system\":\"xbox360\","
                "\"xbox_title_id\":\"%08X\",\"elapsed_seconds\":%u}",
                title, session, started, playing ? "playing" : "stopped", title, elapsed)) return -2;
    if (!format(request, sizeof(request),
                "POST /api/v1/player/games/playback HTTP/1.1\r\nHost: %s\r\n"
                "Authorization: Bearer %s\r\nContent-Type: application/json\r\n"
                "Content-Length: %u\r\nConnection: close\r\n\r\n%s",
                server->host, server->token, length(body), body)) return -3;
    int socket = NetDll_socket(caller, family_ipv4, stream_socket, tcp);
    if (socket < 0) return -NetDll_WSAGetLastError();
    uint32_t yes = 1, timeout = 3000;
    int error = 0;
    if (NetDll_setsockopt(caller, socket, socket_level, insecure_option, &yes, sizeof(yes)) ||
        NetDll_setsockopt(caller, socket, socket_level, send_timeout_option, &timeout, sizeof(timeout)) ||
        NetDll_setsockopt(caller, socket, socket_level, receive_timeout_option, &timeout, sizeof(timeout))) {
        error = -NetDll_WSAGetLastError();
    } else if (NetDll_connect(caller, socket, &server->address, sizeof(server->address))) {
        error = -NetDll_WSAGetLastError();
    } else if ((error = send_all(socket, request)) == 0) {
        int received = NetDll_recv(caller, socket, response, sizeof(response) - 1, 0);
        if (received < 12) error = received < 0 ? -NetDll_WSAGetLastError() : -4;
        else {
            response[received] = 0;
            error = response[9] >= '0' && response[9] <= '9' &&
                    response[10] >= '0' && response[10] <= '9' &&
                    response[11] >= '0' && response[11] <= '9'
                    ? (response[9]-'0')*100+(response[10]-'0')*10+(response[11]-'0') : -5;
        }
    }
    (void)NetDll_closesocket(caller, socket);
    return error;
}

static int report_retry(const Server *server, uint32_t title, uint32_t session,
                        uint32_t started, unsigned elapsed, bool playing)
{
    int code = report(server, title, session, started, elapsed, playing);
    // XAM can reset Winsock while switching titles. Reinitialize on that
    // transition and resend the same idempotent session update once.
    if (code == -10093 && winsock_resume())
        code = report(server, title, session, started, elapsed, playing);
    return code;
}

typedef struct {
    uint32_t title, session, started, elapsed;
    char host[24];
    uint32_t token_hash;
} PendingStop;
static struct {
    uint32_t magic, count;
    PendingStop items[256];
} stop_queue;

static uint32_t hash_token(const char *token)
{
    uint32_t hash = 2166136261u;
    for (unsigned i = 0; token[i]; ++i) { hash ^= (uint8_t)token[i]; hash *= 16777619u; }
    return hash;
}

static bool open_queue(HANDLE *file, uint32_t access, uint32_t disposition)
{
    ANSI_STRING name = {(uint16_t)length(queue_path), (uint16_t)(length(queue_path) + 1), queue_path};
    OBJECT_ATTRIBUTES attributes = {0, &name, 0};
    IO_STATUS_BLOCK io = {0};
    NTSTATUS status = NtCreateFile(file, access | SYNCHRONIZE, &attributes, &io, 0,
                                   FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   disposition, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    return NT_SUCCESS(status);
}

static void load_stops(void)
{
    stop_queue.magic = 0x54545251u;
    stop_queue.count = 0;
    HANDLE file = 0;
    if (!open_queue(&file, GENERIC_READ, FILE_OPEN)) return;
    IO_STATUS_BLOCK io = {0};
    NTSTATUS status = NtReadFile(file, 0, 0, 0, &io, &stop_queue, sizeof(stop_queue), 0);
    (void)NtClose(file);
    if (!NT_SUCCESS(status) || io.information != sizeof(stop_queue) ||
        stop_queue.magic != 0x54545251u || stop_queue.count > 256) {
        stop_queue.magic = 0x54545251u;
        stop_queue.count = 0;
    }
}

static bool save_stops(void)
{
    HANDLE file = 0;
    if (!open_queue(&file, GENERIC_WRITE, FILE_OPEN_IF)) return false;
    IO_STATUS_BLOCK io = {0};
    uint64_t offset = 0;
    NTSTATUS status = NtWriteFile(file, 0, 0, 0, &io, &stop_queue, sizeof(stop_queue), &offset);
    (void)NtClose(file);
    return NT_SUCCESS(status) && io.information == sizeof(stop_queue);
}

static bool queue_stop(const Server *server, uint32_t title, uint32_t session,
                       uint32_t started, uint32_t elapsed)
{
    if (stop_queue.count >= 256) return false;
    PendingStop *item = &stop_queue.items[stop_queue.count++];
    *item = (PendingStop){title, session, started, elapsed, {0}, hash_token(server->token)};
    for (unsigned i = 0; server->host[i] && i < sizeof(item->host) - 1; ++i)
        item->host[i] = server->host[i];
    if (save_stops()) return true;
    --stop_queue.count;
    return false;
}

static void flush_stops(const Server *server)
{
    for (unsigned i = 0; i < stop_queue.count; ++i) {
        PendingStop *item = &stop_queue.items[i];
        if (hash_token(server->token) != item->token_hash) continue;
        bool same = true;
        for (unsigned j = 0; j < sizeof(item->host); ++j)
            if (item->host[j] != server->host[j]) { same = false; break; }
        if (!same) continue;
        int code = report_retry(server, item->title, item->session, item->started,
                                item->elapsed, false);
        if (code < 200 || code >= 300) return;
        for (unsigned j = i + 1; j < stop_queue.count; ++j) stop_queue.items[j - 1] = stop_queue.items[j];
        --stop_queue.count;
        (void)save_stops();
        return; // One report per stable loop, away from a title transition.
    }
}

static uint32_t title_id(CurrentTitleId get_id)
{
    uint32_t id = get_id();
    return id == 0x54545236 || id == 0xfffe07d1 ? 0 : id;
}

#ifdef XBOX360_TRACE_TITLE_DISPLAY
static void trace_title_display(uint32_t current)
{
    static uint32_t previous_title = UINT32_MAX;
    static uint16_t previous_width, previous_height;
    static uint32_t previous_device, previous_xam;
    static unsigned seconds_in_title;
    DISPLAY_INFO info;
    VdGetCurrentDisplayInformation(&info);
    uint32_t device = VdGlobalDevice ? *VdGlobalDevice : 0;
    uint32_t xam = VdGlobalXamDevice ? *VdGlobalXamDevice : 0;
    bool changed = current != previous_title ||
                   info.front_buffer_width != previous_width ||
                   info.front_buffer_height != previous_height ||
                   device != previous_device || xam != previous_xam;
    if (current != previous_title) seconds_in_title = 0;
    if (changed || seconds_in_title <= 10)
        xsdk_plugin_log("guide-state: title=%08X sec=%u image=%s front=%ux%u output=%ux%u device=%08X xam=%08X",
                        current, seconds_in_title, ExLoadedImageName ? ExLoadedImageName : "(none)",
                        (unsigned)info.front_buffer_width, (unsigned)info.front_buffer_height,
                        (unsigned)info.display_width, (unsigned)info.display_height,
                        (unsigned)device, (unsigned)xam);
    previous_title = current;
    previous_width = info.front_buffer_width;
    previous_height = info.front_buffer_height;
    previous_device = device;
    previous_xam = xam;
    if (seconds_in_title < 11) ++seconds_in_title;
}
#endif

static void launch_from_guide(unsigned action, const char *selected)
{
    // XAM's title launcher accepts a mapped drive. The plugin runs on a
    // system thread, so place the mapping in the global DOS device namespace
    // that the next title can see, rather than the caller's local \?? view.
    static const char link_name[] = "\\System??\\launch:";
    static const char retro_folder[] =
        "\\Device\\Harddisk0\\Partition1\\Apps\\Tater-Tube-Retro-Xbox360";
    static const char retro_xex[] =
        "\\Device\\Harddisk0\\Partition1\\Apps\\Tater-Tube-Retro-Xbox360\\default.xex";
    const char *image_path = retro_xex, *folder_path = retro_folder;
    const char *file_name = "default.xex";
    char selected_folder[512];
    if (action == GUIDE_ACTION_LAUNCH_FILE) {
        static const char disk_prefix[] = "\\Device\\Harddisk0\\Partition1\\";
        unsigned bytes = length(selected);
        if (bytes <= sizeof(disk_prefix) - 1) return;
        for (unsigned i = 0; i < sizeof(disk_prefix) - 1; ++i)
            if (selected[i] != disk_prefix[i]) return;
        unsigned slash = bytes;
        while (slash && selected[slash - 1] != '\\') --slash;
        if (!slash || slash >= bytes || slash > sizeof(selected_folder)) return;
        for (unsigned i = 0; i < slash - 1; ++i) selected_folder[i] = selected[i];
        selected_folder[slash - 1] = 0;
        image_path = selected;
        folder_path = selected_folder;
        file_name = selected + slash;
    }
    unsigned image_bytes = length(image_path);
    const ANSI_STRING image_name = {(uint16_t)image_bytes, (uint16_t)(image_bytes + 1), image_path};
    const OBJECT_ATTRIBUTES image_attributes = {0, &image_name, 0};
    IO_STATUS_BLOCK image_io = {0};
    HANDLE image = 0;
    NTSTATUS status = NtCreateFile(&image, GENERIC_READ | SYNCHRONIZE,
                                   &image_attributes, &image_io, 0,
                                   FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   FILE_OPEN, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(status)) {
        xsdk_plugin_log("guide: Retro XEX unavailable %08X", (unsigned)status);
        return;
    }
    (void)NtClose(image);
    const ANSI_STRING link = {sizeof(link_name) - 1, sizeof(link_name), link_name};
    unsigned folder_bytes = length(folder_path);
    const ANSI_STRING target = {(uint16_t)folder_bytes, (uint16_t)(folder_bytes + 1), folder_path};
    (void)ObDeleteSymbolicLink(&link);
    status = ObCreateSymbolicLink(&link, &target);
    if (!NT_SUCCESS(status)) {
        xsdk_plugin_log("guide: Retro drive mapping failed %08X", (unsigned)status);
        return;
    }
    char linked_xex[300], launch_xex[280];
    if (!format(linked_xex, sizeof(linked_xex), "\\System??\\launch:\\%s", file_name) ||
        !format(launch_xex, sizeof(launch_xex), "launch:\\%s", file_name)) return;
    unsigned linked_bytes = length(linked_xex);
    const ANSI_STRING mapped_name = {(uint16_t)linked_bytes, (uint16_t)(linked_bytes + 1), linked_xex};
    const OBJECT_ATTRIBUTES mapped_attributes = {0, &mapped_name, 0};
    HANDLE mapped = 0;
    status = NtCreateFile(&mapped, GENERIC_READ | SYNCHRONIZE,
                          &mapped_attributes, &image_io, 0, FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN,
                          FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(status)) {
        xsdk_plugin_log("guide: mapped Retro XEX unavailable %08X", (unsigned)status);
        return;
    }
    (void)NtClose(mapped);
    HANDLE xam = 0;
    void *launch_address = 0, *data_address = 0;
    status = XexGetModuleHandle("xam.xex", &xam);
    if (NT_SUCCESS(status)) status = XexGetProcedureAddress(xam, 0x1A4, &launch_address);
    if (NT_SUCCESS(status) && (action == GUIDE_ACTION_FILES || action == GUIDE_ACTION_PLAY_GAME))
        status = XexGetProcedureAddress(xam, 0x1A6, &data_address);
    if (!NT_SUCCESS(status) || !launch_address ||
        ((action == GUIDE_ACTION_FILES || action == GUIDE_ACTION_PLAY_GAME) && !data_address)) {
        xsdk_plugin_log("guide: launch exports unavailable %08X", (unsigned)status);
        return;
    }
    if (action == GUIDE_ACTION_FILES) {
        static const char data[] = "TT360:FILE_BROWSER";
        uint32_t result = ((uint32_t (*)(const void *, uint32_t))data_address)(data, sizeof(data));
        if (result) {
            xsdk_plugin_log("guide: file browser launch data failed %08X", result);
            return;
        }
    }
    if (action == GUIDE_ACTION_PLAY_GAME) {
        uint32_t result = ((uint32_t (*)(const void *, uint32_t))data_address)(selected, length(selected) + 1);
        if (result) {
            xsdk_plugin_log("guide: game launch data failed %08X", result);
            return;
        }
    }
    xsdk_plugin_log("guide: launching action=%u path=%s", action, image_path);
    ((void (*)(const char *, uint32_t))launch_address)(launch_xex, 0);
    xsdk_plugin_log("guide: title launcher returned unexpectedly");
}

void plugin_main(HANDLE module)
{
    (void)module;
    xsdk_plugin_log_open(log_path);
    xsdk_plugin_log("presence: loaded; kernel=%u", (unsigned)XboxKrnlVersion->build);
    HANDLE xam = 0;
    CurrentTitleId get_id = 0;
    NTSTATUS status = XexGetModuleHandle("xam.xex", &xam);
    if (NT_SUCCESS(status)) status = XexGetProcedureAddress(xam, 463, (void **)&get_id);
    if (!NT_SUCCESS(status) || !get_id) {
        xsdk_plugin_log("presence: title ID lookup status=%08X", (unsigned)status);
        return;
    }
    static Server server;
    if (!parse_server(&server)) {
        xsdk_plugin_log("presence: paired server config unavailable");
        return;
    }
    if (!network_start()) return;
    load_stops();
    uint64_t time = 0;
    KeQuerySystemTime(&time);
    uint32_t serial = (uint32_t)(time >> 16);
    uint32_t active = 0, session = 0, started = 0, elapsed = 0;
    const int64_t interval = -10000000; // one second
    // A loaded system DLL follows title transitions until the console reboots.
    for (unsigned second = 0; ; ++second) {
        guide_hook_poll();
        char guide_path[768];
        unsigned guide_action = guide_hook_take_action(guide_path, sizeof(guide_path));
        if (guide_action) launch_from_guide(guide_action, guide_path);
        if (second && second % 30 == 0 && !parse_server(&server)) {
            xsdk_plugin_log("presence: pairing removed; unloading");
            return;
        }
        uint32_t current = title_id(get_id);
#ifdef XBOX360_TRACE_TITLE_DISPLAY
        trace_title_display(current);
#endif
        bool changed = current != active;
        if (changed) {
            if (active) {
                bool queued = queue_stop(&server, active, session, started, elapsed);
                xsdk_plugin_log("presence: left title=%08X queued=%u", active, queued);
            }
            active = current;
            elapsed = 0;
            if (active) {
                ++serial;
                session = serial;
                KeQuerySystemTime(&time);
                started = (uint32_t)(time >> 16);
                if (!started) started = 1;
                int code = report_retry(&server, active, session, started, 0, true);
                xsdk_plugin_log("presence: start title=%08X http=%d path=%s", active, code,
                                ExLoadedImageName ? ExLoadedImageName : "(none)");
            }
        } else if (active) {
            ++elapsed;
            if (second % 30 == 0) {
                int code = report_retry(&server, active, session, started, elapsed, true);
                xsdk_plugin_log("presence: heartbeat title=%08X http=%d", active, code);
            }
        }
        if (!changed && second % 5 == 0) flush_stops(&server);
        (void)KeDelayExecutionThread(0, 0, &interval);
    }
}
