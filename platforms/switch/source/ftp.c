#include "ftp.h"
#include "ftp_files.h"

#include <ctype.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#ifdef __XSDK__
#include <xsdk/log.h>
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

enum { FTP_CLIENTS = 3, CONTROL_IDLE = 300000, DATA_IDLE = 15000 };
typedef struct {
    pthread_t thread;
    atomic_bool done;
    bool started;
    int fd, passive;
    uint32_t peer;
    bool user_ok, authenticated;
    char cwd[FTP_PATH_SIZE], rename_from[FTP_PATH_SIZE];
    char input[1024];
    size_t pos, length;
    char transfer[8192];
} FtpClient;

static FtpClient clients[FTP_CLIENTS];
static pthread_t server;
static bool server_started;
static atomic_bool stopping;
static atomic_uint temp_sequence;
static int listener;
static struct in_addr bind_address;
static uint32_t subnet_mask;
static unsigned roots;
static char failure[80] = "Unavailable";
static char password[20];

static void start_failed(const char *step, int error)
{
    snprintf(failure, sizeof(failure), "%s failed (%d)", step, error);
#ifdef __XSDK__
    xsdk_log_write("Retro FTP: %s", failure);
#endif
}

const char *ftp_error(void) { return failure; }

static uint32_t tick_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint32_t)now.tv_sec * 1000u + (uint32_t)now.tv_nsec / 1000000u;
}

static void close_socket(int *fd)
{
    if (*fd >= 0) {
        close(*fd);
        *fd = -1;
    }
}

static bool wait_socket(int fd, bool write, uint32_t timeout)
{
    uint32_t start = tick_ms();
    while (!atomic_load(&stopping)) {
        struct pollfd selected = {.fd = fd, .events = write ? POLLOUT : POLLIN};
        int count = poll(&selected, 1, 100);
        if (count < 0)
            return false;
        if (count && selected.revents & selected.events)
            return true;
        if (count && !write && selected.revents & POLLHUP)
            return true; // Let recv return zero at the end of an upload.
        if (count && selected.revents & (POLLERR | POLLHUP | POLLNVAL))
            return false;
        if (tick_ms() - start >= timeout)
            break;
    }
    return false;
}

static bool send_bytes(int fd, const void *bytes, size_t length)
{
    const char *data = bytes;
    while (length && wait_socket(fd, true, DATA_IDLE)) {
        int sent = send(fd, data, length, MSG_NOSIGNAL);
        if (sent <= 0)
            break;
        data += sent;
        length -= sent;
    }
    return !length;
}

static bool reply(FtpClient *client, const char *line)
{
    return send_bytes(client->fd, line, strlen(line));
}

static bool read_command(FtpClient *client, char line[1024])
{
    size_t used = 0;
    for (;;) {
        if (client->pos == client->length) {
            if (!wait_socket(client->fd, false, CONTROL_IDLE))
                return false;
            int count = recv(client->fd, client->input, sizeof(client->input), 0);
            if (count <= 0)
                return false;
            client->pos = 0;
            client->length = count;
        }
        unsigned char c = client->input[client->pos++];
        if (c == '\n') {
            if (used && line[used - 1] == '\r')
                used--;
            line[used] = 0;
            return true;
        }
        if (!c || used == 1023) {
            reply(client, "500 Invalid command.\r\n");
            return false;
        }
        line[used++] = c;
    }
}

static int listen_on(uint16_t *port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        start_failed("Socket", errno);
        return -1;
    }
    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_port = htons(*port);
    // Bind on any local address; keep bind_address for PASV replies and the
    // same-subnet client check.
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    socklen_t size = sizeof(address);
    if (fcntl(fd, F_SETFL, O_NONBLOCK)) {
        start_failed("Nonblocking socket", errno);
    } else if (bind(fd, (struct sockaddr *)&address, sizeof(address))) {
        start_failed("Bind", errno);
    } else if (listen(fd, FTP_CLIENTS)) {
        start_failed("Listen", errno);
    } else if (getsockname(fd, (struct sockaddr *)&address, &size)) {
        start_failed("Socket address", errno);
    } else {
        *port = ntohs(address.sin_port);
        return fd;
    }
    close_socket(&fd);
    return -1;
}

static bool passive(FtpClient *client, bool extended)
{
    close_socket(&client->passive);
    uint16_t port = 0;
    client->passive = listen_on(&port);
    if (client->passive < 0)
        return reply(client, "425 Cannot open a data port.\r\n");
    char line[100];
    uint32_t ip = ntohl(bind_address.s_addr);
    if (extended)
        snprintf(line, sizeof(line), "229 Entering Extended Passive Mode (|||%u|)\r\n", port);
    else
        snprintf(line, sizeof(line), "227 Entering Passive Mode (%u,%u,%u,%u,%u,%u)\r\n",
                 ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255, port >> 8, port & 255);
    return reply(client, line);
}

static int start_data(FtpClient *client)
{
    int data = -1;
    if (client->passive >= 0 && reply(client, "150 Opening data connection.\r\n") &&
        wait_socket(client->passive, false, DATA_IDLE)) {
        struct sockaddr_in remote;
        socklen_t size = sizeof(remote);
        data = accept(client->passive, (struct sockaddr *)&remote, &size);
        if (data >= 0 && (remote.sin_addr.s_addr != client->peer ||
                          fcntl(data, F_SETFL, O_NONBLOCK)))
            close_socket(&data);
    }
    close_socket(&client->passive);
    if (data < 0)
        reply(client, "425 Use passive mode to open a data connection.\r\n");
    return data;
}

typedef struct {
    int fd;
    const char *format;
} Listing;

static bool list_entry(void *opaque, const char *name, FtpFile file)
{
    const Listing *list = opaque;
    char line[512];
    if (!strcmp(list->format, "NLST"))
        snprintf(line, sizeof(line), "%s\r\n", name);
    else if (!strcmp(list->format, "MLSD"))
        snprintf(line, sizeof(line), "type=%s;size=%llu; %s\r\n", file.directory ? "dir" : "file",
                 (unsigned long long)(file.directory ? 0 : file.size), name);
    else
        snprintf(line, sizeof(line), "%crwxr-xr-x 1 tater tater %llu Jan 01 2000 %s\r\n",
                 file.directory ? 'd' : '-', (unsigned long long)(file.directory ? 0 : file.size), name);
    return send_bytes(list->fd, line, strlen(line));
}

static bool list_files(FtpClient *client, const char *type, const char *path, const char *remote)
{
    FtpFile file;
    if (!ftp_stat(path, &file))
        return reply(client, "550 Path not found.\r\n");
    int data = start_data(client);
    if (data < 0)
        return true;
    Listing list = {data, type};
    bool ok = file.directory ? ftp_list(path, roots, list_entry, &list)
                             : list_entry(&list, strrchr(remote, '/') + 1, file);
    close_socket(&data);
    return reply(client, ok ? "226 Listing complete.\r\n" : "426 Listing interrupted.\r\n");
}

static bool download(FtpClient *client, const char *path)
{
    FtpFile file;
    if (!ftp_stat(path, &file) || file.directory)
        return reply(client, "550 File not found.\r\n");
    FILE *input = fopen(path, "rb");
    if (!input)
        return reply(client, "550 Cannot read file.\r\n");
    int data = start_data(client);
    bool ok = data >= 0;
    // Bound reads by the file size so short reads are treated as interrupted
    // transfers instead of success at EOF.
    uint64_t remaining = file.size;
    while (ok && remaining) {
        size_t bytes = (size_t)(remaining < sizeof(client->transfer) ? remaining : sizeof(client->transfer));
        ok = fread(client->transfer, 1, bytes, input) == bytes &&
             send_bytes(data, client->transfer, bytes);
        remaining -= bytes;
    }
    fclose(input);
    if (data < 0)
        return true;
    close_socket(&data);
    return reply(client, ok ? "226 Transfer complete.\r\n" : "426 Transfer interrupted.\r\n");
}

static bool upload(FtpClient *client, const char *path)
{
    char temp[FTP_PATH_SIZE];
    FtpFile file;
    if (ftp_stat(path, &file) && file.directory)
        return reply(client, "550 Choose a file name.\r\n");
    const char *base = strrchr(path, '/');
    if (!base)
        return reply(client, "550 Choose a folder to upload to.\r\n");
    int length;
    do {
        unsigned id = (unsigned)atomic_fetch_add(&temp_sequence, 1);
        length = snprintf(temp, sizeof(temp), "%.*s.tater-ftp-%08x.tmp", (int)(base + 1 - path), path, id);
        if (length < 0 || (size_t)length >= sizeof(temp))
            return reply(client, "550 File path is too long.\r\n");
    } while (ftp_stat(temp, &file));
    FILE *output = fopen(temp, "wb");
    if (!output)
        return reply(client, "550 Cannot create file.\r\n");
    int data = start_data(client);
    int bytes = -1;
    while (data >= 0 && wait_socket(data, false, DATA_IDLE)) {
        bytes = recv(data, client->transfer, sizeof(client->transfer), 0);
        if (bytes <= 0)
            break;
        if (fwrite(client->transfer, 1, bytes, output) != (size_t)bytes)
            break;
    }
    bool complete = !fclose(output) && !bytes && !atomic_load(&stopping);
    if (complete)
        complete = (!ftp_stat(path, &file) || !remove(path)) && rename(temp, path) == 0;
    if (!complete)
        remove(temp);
    if (data < 0)
        return true;
    close_socket(&data);
    return reply(client, complete ? "226 Transfer complete.\r\n" : "451 Upload interrupted or disk full.\r\n");
}

static bool command(FtpClient *client, char *line)
{
    char *args = strchr(line, ' ');
    if (args)
        *args++ = 0;
    else
        args = line + strlen(line);
    for (char *c = line; *c; ++c)
        *c = (char)toupper((unsigned char)*c);
    if (strchr(args, '\r'))
        return reply(client, "500 Invalid command.\r\n");

    if (!strcmp(line, "QUIT")) {
        reply(client, "221 Goodbye.\r\n");
        return false;
    }
    if (!strcmp(line, "USER")) {
        client->authenticated = false;
        client->user_ok = !strcmp(args, FTP_USERNAME);
        return reply(client, "331 Enter the FTP password.\r\n");
    }
    if (!strcmp(line, "PASS")) {
        client->authenticated = client->user_ok && !strcmp(args, password);
        if (client->authenticated)
            return reply(client, "230 Signed in.\r\n");
        struct timespec pause = {.tv_nsec = 500000000};
        nanosleep(&pause, NULL);
        reply(client, "530 Incorrect FTP login.\r\n");
        return false;
    }
    if (!strcmp(line, "FEAT"))
        return reply(client, "211-Features\r\n EPSV\r\n MLST type*;size*;\r\n SIZE\r\n211 End\r\n");
    if (!strcmp(line, "SYST"))
        return reply(client, "215 UNIX Type: L8\r\n");
    if (!strcmp(line, "NOOP"))
        return reply(client, "200 OK.\r\n");
    if (!strcmp(line, "AUTH"))
        return reply(client, "502 Use plain FTP on your local network.\r\n");
    if (!client->authenticated)
        return reply(client, "530 Sign in first.\r\n");
    if (!strcmp(line, "PASV") || !strcmp(line, "EPSV"))
        return passive(client, line[0] == 'E');
    if (!strcmp(line, "TYPE") || !strcmp(line, "OPTS"))
        return reply(client, "200 OK.\r\n");
    if (!strcmp(line, "ABOR")) {
        close_socket(&client->passive);
        return reply(client, "225 No transfer in progress.\r\n");
    }

    char remote[FTP_PATH_SIZE], path[FTP_PATH_SIZE], result[FTP_PATH_SIZE + 96];
    FtpFile file;
    if (!strcmp(line, "PWD")) {
        snprintf(result, sizeof(result), "257 \"%s\"\r\n", client->cwd);
        return reply(client, result);
    }
    if (!strcmp(line, "CDUP"))
        args = "..";
    bool listing = !strcmp(line, "LIST") || !strcmp(line, "NLST") || !strcmp(line, "MLSD");
    if (listing && (!strcmp(args, "-a") || !strcmp(args, "-la")))
        args = "";
    if (!ftp_path(client->cwd, args, roots, remote, path))
        return reply(client, "550 Invalid Switch file path.\r\n");
    if (!strcmp(line, "CWD") || !strcmp(line, "CDUP")) {
        if (!ftp_stat(path, &file) || !file.directory)
            return reply(client, "550 Folder not found.\r\n");
        snprintf(client->cwd, sizeof(client->cwd), "%s", remote);
        return reply(client, "250 Folder changed.\r\n");
    }
    if (listing)
        return list_files(client, line, path, remote);
    if (!strcmp(line, "MLST")) {
        if (!ftp_stat(path, &file))
            return reply(client, "550 Path not found.\r\n");
        snprintf(result, sizeof(result), "250-Listing\r\n type=%s;size=%llu; %s\r\n250 End\r\n",
                 file.directory ? "dir" : "file", (unsigned long long)(file.directory ? 0 : file.size), remote);
        return reply(client, result);
    }
    if (!strcmp(line, "SIZE")) {
        if (!ftp_stat(path, &file) || file.directory)
            return reply(client, "550 File not found.\r\n");
        snprintf(result, sizeof(result), "213 %llu\r\n", (unsigned long long)file.size);
        return reply(client, result);
    }
    if (!strcmp(line, "RETR"))
        return download(client, path);
    if (!strchr(remote + 1, '/') || !*args)
        return reply(client, "550 Choose a file or folder inside a share.\r\n");
    if (!strcmp(line, "STOR"))
        return ftp_mutable(path) ? upload(client, path) :
               reply(client, "550 Protected app file. Upload a test build instead.\r\n");
    if (!strcmp(line, "MKD")) {
        if (!ftp_make_dir(path))
            return reply(client, "550 Cannot create folder.\r\n");
        snprintf(result, sizeof(result), "257 \"%s\" created.\r\n", remote);
        return reply(client, result);
    }
    if (!strcmp(line, "RMD"))
        return reply(client, ftp_mutable(path) && ftp_remove_dir(path) ?
                     "250 Folder removed.\r\n" : "550 Cannot remove folder.\r\n");
    if (!strcmp(line, "DELE"))
        return reply(client, ftp_mutable(path) && ftp_stat(path, &file) && !file.directory && !remove(path)
                                 ? "250 File removed.\r\n" : "550 Cannot remove file.\r\n");
    if (!strcmp(line, "RNFR")) {
        client->rename_from[0] = 0;
        if (!ftp_mutable(path) || !ftp_stat(path, &file))
            return reply(client, "550 Path not found.\r\n");
        snprintf(client->rename_from, sizeof(client->rename_from), "%s", path);
        return reply(client, "350 Send the new name.\r\n");
    }
    if (!strcmp(line, "RNTO")) {
        if (!client->rename_from[0])
            return reply(client, "503 Use RNFR first.\r\n");
        bool ok = ftp_mutable(path) && client->rename_from[0] == path[0] && !ftp_stat(path, &file) &&
                  !rename(client->rename_from, path);
        client->rename_from[0] = 0;
        return reply(client, ok ? "250 Renamed.\r\n" : "550 Cannot rename path.\r\n");
    }
    return reply(client, "502 Command unavailable. Use passive FTP.\r\n");
}

static void *run_client(void *opaque)
{
    FtpClient *client = opaque;
    char line[1024];
    if (reply(client, "220 Tater Tube Retro Switch\r\n"))
        while (read_command(client, line) && command(client, line)) {}
    close_socket(&client->passive);
    close_socket(&client->fd);
    atomic_store(&client->done, true);
    return NULL;
}

static void *run_server(void *unused)
{
    (void)unused;
    while (!atomic_load(&stopping)) {
        FtpClient *slot = NULL;
        for (unsigned i = 0; i < FTP_CLIENTS; ++i) {
            FtpClient *client = &clients[i];
            if (client->started && atomic_load(&client->done)) {
                pthread_join(client->thread, NULL);
                client->started = false;
            }
            if (!client->started)
                slot = client;
        }
        if (!wait_socket(listener, false, 100))
            continue;
        struct sockaddr_in remote;
        socklen_t size = sizeof(remote);
        int fd = accept(listener, (struct sockaddr *)&remote, &size);
        if (fd < 0)
            continue;
        if ((remote.sin_addr.s_addr & subnet_mask) != (bind_address.s_addr & subnet_mask) ||
            fcntl(fd, F_SETFL, O_NONBLOCK)) {
            close_socket(&fd);
            continue;
        }
        if (!slot) {
            static const char full[] = "421 Switch FTP is busy. Try again shortly.\r\n";
            send(fd, full, sizeof(full) - 1, MSG_NOSIGNAL);
            close_socket(&fd);
            continue;
        }
        memset(slot, 0, sizeof(*slot));
        slot->fd = fd;
        slot->passive = -1;
        slot->peer = remote.sin_addr.s_addr;
        snprintf(slot->cwd, sizeof(slot->cwd), "/");
        slot->started = pthread_create(&slot->thread, NULL, run_client, slot) == 0;
        if (!slot->started)
            close_socket(&slot->fd);
    }
    close_socket(&listener);
    for (unsigned i = 0; i < FTP_CLIENTS; ++i) {
        if (clients[i].started) {
            pthread_join(clients[i].thread, NULL);
            clients[i].started = false;
        }
    }
    return NULL;
}

bool ftp_start(const char *address, uint32_t netmask, const char *new_password, uint16_t *port)
{
    if (server_started || !netmask || !new_password || strlen(new_password) < 8 ||
        strlen(new_password) >= sizeof(password) ||
        inet_pton(AF_INET, address, &bind_address) != 1) {
        start_failed("FTP address", EINVAL);
        return false;
    }
    snprintf(password, sizeof(password), "%s", new_password);
    roots = ftp_available_roots();
    if (!roots) {
        start_failed("No mounted drives", ENODEV);
        return false;
    }
    subnet_mask = netmask;
    atomic_store(&stopping, false);
    listener = listen_on(port);
    if (listener >= 0) {
        int created = pthread_create(&server, NULL, run_server, NULL);
        server_started = created == 0;
        if (created)
            start_failed("FTP thread", created);
    }
    if (!server_started) {
        close_socket(&listener);
        return false;
    }
    return true;
}

void ftp_stop(void)
{
    if (server_started) {
        atomic_store(&stopping, true);
        pthread_join(server, NULL);
        server_started = false;
    }
}

bool ftp_running(void)
{
    return server_started;
}
