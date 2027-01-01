#include <switch.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define PAIRING "sdmc:/switch/tater-tube-retro/pairing.txt"
#define RETRO_PID "sdmc:/switch/tater-tube-retro/activity-running.pid"
#define LOG_FILE "sdmc:/switch/tater-tube-retro/activity.log"
#define REPORT_PATH "/api/v1/player/games/playback"
#define PRESENCE_PATH "/api/v1/player/presence"
#define REPORT_QUEUE "sdmc:/switch/tater-tube-retro/activity-events"
#define INNER_HEAP_SIZE 0x200000

u32 __nx_applet_type = AppletType_None;
u32 __nx_fs_num_sessions = 1;
extern void __libnx_init_time(void);

static void log_event(const char *message, u64 value) {
    FILE *file = fopen(LOG_FILE, "ab");
    if (!file) return;
    fprintf(file, "%lld %s %016llX\n", (long long)time(NULL), message,
            (unsigned long long)value);
    fclose(file);
}

void __libnx_initheap(void) {
    static u8 heap[INNER_HEAP_SIZE];
    extern void *fake_heap_start, *fake_heap_end;
    fake_heap_start = heap;
    fake_heap_end = heap + sizeof(heap);
}

void __appInit(void) {
    Result rc = smInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);
    if (R_SUCCEEDED(setsysInitialize())) {
        SetSysFirmwareVersion fw;
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw)))
            hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
        setsysExit();
    }
    rc = fsInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);
    fsdevMountSdmc();
}

void __appExit(void) {
    fsdevUnmountAll();
    fsExit();
    smExit();
}

static bool parse_pairing(struct sockaddr_in *server, char token[65], char address[32]) {
    FILE *file = fopen(PAIRING, "rb");
    if (!file) return false;
    char extra;
    bool valid = fscanf(file, "%31s %64s", address, token) == 2 &&
                 fscanf(file, " %c", &extra) == EOF && feof(file);
    fclose(file);
    if (!valid || strlen(token) != 64) return false;
    for (int i = 0; i < 64; ++i)
        if (!((token[i] >= '0' && token[i] <= '9') ||
              (token[i] >= 'a' && token[i] <= 'f') ||
              (token[i] >= 'A' && token[i] <= 'F'))) return false;
    char host[32];
    strncpy(host, address, sizeof(host));
    host[sizeof(host)-1] = 0;
    char *colon = strrchr(host, ':');
    if (!colon || colon == host) return false;
    *colon++ = 0;
    char *end = NULL;
    long port = strtol(colon, &end, 10);
    if (!end || *end || port < 1 || port > 65535) return false;
    memset(server, 0, sizeof(*server));
    server->sin_family = AF_INET;
    server->sin_port = htons((u16)port);
    if (inet_pton(AF_INET, host, &server->sin_addr) != 1) return false;
    u32 ip = ntohl(server->sin_addr.s_addr);
    return (ip >> 24) > 0 && (ip >> 24) < 224;
}

static bool wait_socket(int fd, bool write_ready) {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    struct timeval timeout = {3, 0};
    return select(fd+1, write_ready ? NULL : &set, write_ready ? &set : NULL,
                  NULL, &timeout) > 0;
}

static bool post(const char *path, const char *json) {
    struct sockaddr_in server;
    char token[65] = {0}, address[32] = {0};
    if (!parse_pairing(&server, token, address)) return false;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) { close(fd); return false; }
    int rc = connect(fd, (struct sockaddr *)&server, sizeof(server));
    if (rc < 0 && errno != EINPROGRESS) { close(fd); return false; }
    if (rc < 0) {
        int error = 0;
        socklen_t size = sizeof(error);
        if (!wait_socket(fd, true) || getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) || error) {
            close(fd); return false;
        }
    }
    char request[2300];
    int len = snprintf(request, sizeof(request),
        "POST %s HTTP/1.1\r\nHost: %s\r\n"
        "Authorization: Bearer %s\r\nContent-Type: application/json\r\n"
        "Content-Length: %zu\r\nConnection: close\r\n\r\n%s",
        path, address, token, strlen(json), json);
    if (len <= 0 || (size_t)len >= sizeof(request)) { close(fd); return false; }
    int sent = 0;
    while (sent < len && wait_socket(fd, true)) {
        ssize_t n = send(fd, request+sent, len-sent, 0);
        if (n > 0) sent += (int)n;
        else if (n != -1 || (errno != EAGAIN && errno != EINTR)) break;
    }
    char response[80] = {0};
    ssize_t got = sent == len && wait_socket(fd, false) ? recv(fd, response, sizeof(response)-1, 0) : -1;
    close(fd);
    int status = 0;
    return got > 0 && sscanf(response, "HTTP/%*u.%*u %d", &status) == 1 &&
           status >= 200 && status < 300;
}

static bool retro_running(u64 application_pid, bool process_info_available) {
    FILE *file = fopen(RETRO_PID, "rb");
    if (!file) return false;
    unsigned long long marker = 0;
    bool valid = fscanf(file, "%llu", &marker) == 1;
    fclose(file);
    if (!valid || marker == 0) return false;
    if ((u64)marker == application_pid) return true;
    if (!process_info_available) return false;
    u64 program = 0;
    return R_SUCCEEDED(pminfoGetProgramId(&program, (u64)marker));
}

static void title_for(u64 application_id, char title[512]) {
    snprintf(title, 512, "Switch %016llX", (unsigned long long)application_id);
    NsApplicationControlData *data = malloc(sizeof(*data));
    if (!data) return;
    u64 size = 0;
    if (R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_Storage,
            application_id, data, sizeof(*data), &size)) && size >= sizeof(data->nacp)) {
        NacpLanguageEntry *entry = NULL;
        if (R_SUCCEEDED(nacpGetLanguageEntry(&data->nacp, &entry)) && entry && entry->name[0]) {
            size_t length = strnlen(entry->name, sizeof(entry->name));
            if (length > 511) length = 511;
            memcpy(title, entry->name, length);
            title[length] = 0;
        }
    }
    free(data);
}

static void json_escape(const char *source, char *dest, size_t capacity) {
    size_t out = 0;
    for (size_t i = 0; source[i] && out + 7 < capacity; ++i) {
        unsigned char c = source[i];
        if (c == '"' || c == '\\') { dest[out++] = '\\'; dest[out++] = (char)c; }
        else if (c < 0x20) {
            static const char hex[] = "0123456789abcdef";
            dest[out++]='\\'; dest[out++]='u'; dest[out++]='0'; dest[out++]='0';
            dest[out++]=hex[c>>4]; dest[out++]=hex[c&15];
        } else dest[out++] = (char)c;
    }
    dest[out] = 0;
}

typedef struct {
    u64 pid, application_id;
    time_t started;
    time_t last_report;
    time_t last_attempt;
    bool failed_logged;
    char title[512];
    char game_id[65];
    char session_id[40];
} GameSession;

static bool session_json(const GameSession *game, bool stopped, char json[1700]) {
    if (!game->pid) return false;
    char title[1024];
    json_escape(game->title, title, sizeof(title));
    time_t elapsed = time(NULL) - game->started;
    if (elapsed < 0) elapsed = 0;
    int len = snprintf(json, 1700,
        "{\"session_id\":\"%s\",\"started_at_ms\":%lld,\"state\":\"%s\","
        "\"game_id\":\"%s\",\"title\":\"%s\",\"system\":\"switch\","
        "\"elapsed_seconds\":%lld,\"switch_application_id\":\"%016llX\"}",
        game->session_id, (long long)game->started * 1000,
        stopped ? "stopped" : "playing", game->game_id, title,
        (long long)elapsed, (unsigned long long)game->application_id);
    return len > 0 && len < 1700;
}

static bool send_session(const GameSession *game, bool stopped) {
    char json[1700];
    return session_json(game, stopped, json) && post(REPORT_PATH, json);
}

static unsigned long long pairing_hash(const char *token) {
    unsigned long long hash = 14695981039346656037ull;
    for (const unsigned char *p = (const unsigned char *)token; *p; ++p) {
        hash ^= *p; hash *= 1099511628211ull;
    }
    return hash;
}

static bool queue_stop(const GameSession *game) {
    char json[1700], token[65] = {0}, address[32] = {0};
    struct sockaddr_in server;
    if (!session_json(game, true, json) || !parse_pairing(&server, token, address)) return false;
    mkdir(REPORT_QUEUE, 0755);
    char path[180], part[190];
    if (snprintf(path, sizeof(path), "%s/%s.json", REPORT_QUEUE, game->session_id) >= (int)sizeof(path) ||
        snprintf(part, sizeof(part), "%s.part", path) >= (int)sizeof(part)) return false;
    FILE *file = fopen(part, "wb");
    if (!file) return false;
    bool ok = fprintf(file, "%s\n%llu\n%s", address, pairing_hash(token), json) > 0;
    if (fclose(file)) ok = false;
    if (ok && rename(part, path) == 0) return true;
    remove(part);
    return false;
}

static void flush_stops(void) {
    char token[65] = {0}, address[32] = {0};
    struct sockaddr_in server;
    if (!parse_pairing(&server, token, address)) return;
    DIR *dir = opendir(REPORT_QUEUE);
    if (!dir) return;
    unsigned processed = 0;
    struct dirent *entry;
    while (processed < 8 && (entry = readdir(dir))) {
        size_t len = strlen(entry->d_name);
        if (len < 6 || strcmp(entry->d_name + len - 5, ".json")) continue;
        char path[180], file_address[32], json[1700];
        unsigned long long hash = 0;
        if (snprintf(path, sizeof(path), "%s/%s", REPORT_QUEUE, entry->d_name) >= (int)sizeof(path)) continue;
        FILE *file = fopen(path, "rb");
        if (!file) continue;
        bool valid = fscanf(file, "%31s %llu", file_address, &hash) == 2 &&
                     fscanf(file, " %1699[^\n]", json) == 1;
        fclose(file);
        if (!valid || strcmp(file_address, address) || hash != pairing_hash(token)) continue;
        if (!post(REPORT_PATH, json)) break;
        remove(path);
        ++processed;
    }
    closedir(dir);
}

static void begin_session(GameSession *game, u64 pid, u64 application_id) {
    memset(game, 0, sizeof(*game));
    game->pid = pid;
    game->application_id = application_id;
    game->started = time(NULL);
    if (game->started <= 0) game->started = 1;
    // Horizon can reuse a process ID for later launches. The server treats a
    // repeated session ID as an old heartbeat, even with a new start time.
    snprintf(game->session_id, sizeof(game->session_id), "sw%016llX%016llX",
             (unsigned long long)pid, (unsigned long long)svcGetSystemTick());
    title_for(application_id, game->title);
    char key[24];
    snprintf(key, sizeof(key), "switch:%016llX", (unsigned long long)application_id);
    u8 digest[32];
    sha256CalculateHash(digest, key, strlen(key));
    for (int i = 0; i < 32; ++i) sprintf(game->game_id + i*2, "%02x", digest[i]);
}

int main(void) {
    // A marker from the previous boot is never an active Retro process.
    remove(RETRO_PID);
    bool pm = R_SUCCEEDED(pmdmntInitialize());
    bool info = R_SUCCEEDED(pminfoInitialize());
    bool ns = R_SUCCEEDED(nsInitialize());
    bool time_ready = R_SUCCEEDED(timeInitialize());
    if (time_ready) __libnx_init_time();
    SocketInitConfig socket_config = *socketGetDefaultInitConfig();
    socket_config.tcp_tx_buf_max_size = socket_config.tcp_tx_buf_size;
    socket_config.tcp_rx_buf_max_size = socket_config.tcp_rx_buf_size;
    socket_config.sb_efficiency = 1;
    socket_config.num_bsd_sessions = 1;
    Result socket_result = socketInitialize(&socket_config);
    bool network = R_SUCCEEDED(socket_result);
    log_event("started", 0);
    log_event("socket-init", socket_result);
    GameSession game = {0};
    time_t last_presence_attempt = 0;
    time_t last_stop_flush = 0;
    bool presence_reported = false;
    for (;;) {
        if (!pm) pm = R_SUCCEEDED(pmdmntInitialize());
        if (!info) info = R_SUCCEEDED(pminfoInitialize());
        if (!ns) ns = R_SUCCEEDED(nsInitialize());
        if (!network) {
            Result next = socketInitialize(&socket_config);
            network = R_SUCCEEDED(next);
            if (network || next != socket_result) log_event("socket-init", next);
            socket_result = next;
        }
        if (!time_ready && R_SUCCEEDED(timeInitialize())) {
            time_ready = true;
            __libnx_init_time();
        }
        u64 pid = 0, application_id = 0;
        bool retro_active = info && retro_running(0, true);
        if (!pm || R_FAILED(pmdmntGetApplicationProcessId(&pid)) ||
            R_FAILED(pmdmntGetProgramId(&application_id, pid)) ||
            retro_active || retro_running(pid, info) || !time_ready) {
            pid = 0;
        }
        if (game.pid && (pid != game.pid || application_id != game.application_id)) {
            bool saved = queue_stop(&game);
            log_event(saved ? "stop-queued" : "stop-unsaved", game.application_id);
            last_stop_flush = time(NULL);
            memset(&game, 0, sizeof(game));
        }
        if (network && (last_stop_flush == 0 || time(NULL) - last_stop_flush >= 10)) {
            flush_stops();
            last_stop_flush = time(NULL);
        }
        if (pid && !game.pid) {
            begin_session(&game, pid, application_id);
            log_event("playing", application_id);
        }
        if (network && game.pid && (game.last_attempt == 0 || time(NULL)-game.last_attempt >= 30)) {
            game.last_attempt = time(NULL);
            if (send_session(&game, false)) {
                if (!game.last_report) log_event("reported", game.application_id);
                game.last_report = time(NULL);
                game.failed_logged = false;
            } else if (!game.failed_logged) {
                log_event("report-failed", game.application_id);
                game.failed_logged = true;
            }
        }
        if (!retro_active) {
            last_presence_attempt = 0;
            presence_reported = false;
        } else if (network && (last_presence_attempt == 0 || time(NULL)-last_presence_attempt >= 30)) {
            last_presence_attempt = time(NULL);
            if (post(PRESENCE_PATH, "{}")) {
                if (!presence_reported) log_event("retro-present", 0);
                presence_reported = true;
            } else if (!presence_reported) {
                log_event("presence-failed", 0);
            }
        }
        svcSleepThread(5LL * 1000 * 1000 * 1000);
    }
    return 0;
}
