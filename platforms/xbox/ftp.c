#include "ftp.h"
#include "ftp_files.h"
#include "replace.h"
#include "storage.h"

#include <SDL.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#ifdef HOST
#include <arpa/inet.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#else
#include <lwip/sockets.h>
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

enum { FTP_CLIENTS = 3, CONTROL_IDLE = 300000, DATA_IDLE = 15000 };
typedef struct {
    SDL_Thread *thread;
    SDL_atomic_t done;
    int fd, passive;
    uint32_t peer;
    bool user_ok, authenticated;
    char cwd[FTP_PATH_SIZE], rename_from[FTP_PATH_SIZE];
    char input[1024];
    size_t pos, length;
    char transfer[8192];
} FtpClient;

static FtpClient clients[FTP_CLIENTS];
static SDL_Thread *server;
static SDL_atomic_t stopping, temp_sequence;
static int listener;
static struct in_addr bind_address;
static uint32_t subnet_mask;
static unsigned roots;

static void close_socket(int *fd)
{
    if (*fd >= 0) {
        close(*fd);
        *fd = -1;
    }
}

static bool wait_socket(int fd, bool write, Uint32 timeout)
{
    Uint32 start = SDL_GetTicks();
    while (!SDL_AtomicGet(&stopping)) {
        fd_set selected;
        FD_ZERO(&selected);
        FD_SET(fd, &selected);
        struct timeval wait = {0, 100000};
        int count = select(fd + 1, write ? NULL : &selected, write ? &selected : NULL, NULL, &wait);
        if (count)
            return count > 0;
        if (SDL_GetTicks() - start >= timeout)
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

static bool read_command(FtpClient *client, char line[512])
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
        if (!c || used == 511) {
            reply(client, "500 Invalid command.\r\n");
            return false;
        }
        line[used++] = c;
    }
}

static int listen_on(uint16_t *port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_port = htons(*port);
    address.sin_addr = bind_address;
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    unsigned long nonblocking = 1;
    socklen_t size = sizeof(address);
    if (ioctl(fd, FIONBIO, &nonblocking) || bind(fd, (struct sockaddr *)&address, sizeof(address)) ||
        listen(fd, FTP_CLIENTS) || getsockname(fd, (struct sockaddr *)&address, &size)) {
        close_socket(&fd);
        return -1;
    }
    *port = ntohs(address.sin_port);
    return fd;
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
        unsigned long nonblocking = 1;
        if (data >= 0 && (remote.sin_addr.s_addr != client->peer || ioctl(data, FIONBIO, &nonblocking)))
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
    char line[384];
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
    // Bound reads by the FATX file size. nxdk's stdio can flag an error
    // when a read has already crossed EOF after returning a short block.
    uint64_t remaining = file.size;
    while (ok && remaining) {
        size_t bytes = (size_t)SDL_min(remaining, sizeof(client->transfer));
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
#ifdef HOST
    const char separator = '/';
#else
    const char separator = '\\';
#endif
    FtpFile file;
    if (ftp_stat(path, &file) && file.directory)
        return reply(client, "550 Choose a file name.\r\n");
    const char *base = strchr(path, separator);
    if (!base)
        return reply(client, "550 Choose a folder to upload to.\r\n");
    int length;
    do {
        unsigned id = (unsigned)SDL_AtomicAdd(&temp_sequence, 1);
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
    bool complete = !fclose(output) && !bytes && !SDL_AtomicGet(&stopping);
    if (complete)
        complete = replace_file(temp, path);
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
        *c = (char)SDL_toupper((unsigned char)*c);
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
        client->authenticated = client->user_ok && !strcmp(args, FTP_PASSWORD);
        if (client->authenticated)
            return reply(client, "230 Signed in.\r\n");
        SDL_Delay(500);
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
        return reply(client, "550 Invalid Xbox file path.\r\n");
    if (!strcmp(line, "CWD") || !strcmp(line, "CDUP")) {
        if (!ftp_stat(path, &file) || !file.directory)
            return reply(client, "550 Folder not found.\r\n");
        SDL_strlcpy(client->cwd, remote, sizeof(client->cwd));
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
        return upload(client, path);
    if (!strcmp(line, "MKD")) {
        if (!ftp_make_dir(path))
            return reply(client, "550 Cannot create folder.\r\n");
        snprintf(result, sizeof(result), "257 \"%s\" created.\r\n", remote);
        return reply(client, result);
    }
    if (!strcmp(line, "RMD"))
        return reply(client, ftp_remove_dir(path) ? "250 Folder removed.\r\n" : "550 Cannot remove folder.\r\n");
    if (!strcmp(line, "DELE"))
        return reply(client, ftp_stat(path, &file) && !file.directory && !remove(path)
                                 ? "250 File removed.\r\n" : "550 Cannot remove file.\r\n");
    if (!strcmp(line, "RNFR")) {
        client->rename_from[0] = 0;
        if (!ftp_stat(path, &file))
            return reply(client, "550 Path not found.\r\n");
        SDL_strlcpy(client->rename_from, path, sizeof(client->rename_from));
        return reply(client, "350 Send the new name.\r\n");
    }
    if (!strcmp(line, "RNTO")) {
        if (!client->rename_from[0])
            return reply(client, "503 Use RNFR first.\r\n");
        bool ok = client->rename_from[0] == path[0] && !ftp_stat(path, &file) &&
                  !rename(client->rename_from, path);
        client->rename_from[0] = 0;
        return reply(client, ok ? "250 Renamed.\r\n" : "550 Cannot rename path.\r\n");
    }
    return reply(client, "502 Command unavailable. Use passive FTP.\r\n");
}

static int SDLCALL run_client(void *opaque)
{
    FtpClient *client = opaque;
    char line[512];
    if (reply(client, "220 Tater Tube Retro Xbox\r\n"))
        while (read_command(client, line) && command(client, line)) {}
    close_socket(&client->passive);
    close_socket(&client->fd);
    SDL_AtomicSet(&client->done, 1);
    return 0;
}

static int SDLCALL run_server(void *unused)
{
    (void)unused;
    while (!SDL_AtomicGet(&stopping)) {
        FtpClient *slot = NULL;
        for (unsigned i = 0; i < FTP_CLIENTS; ++i) {
            FtpClient *client = &clients[i];
            if (client->thread && SDL_AtomicGet(&client->done)) {
                SDL_WaitThread(client->thread, NULL);
                client->thread = NULL;
            }
            if (!client->thread)
                slot = client;
        }
        if (!wait_socket(listener, false, 100))
            continue;
        struct sockaddr_in remote;
        socklen_t size = sizeof(remote);
        int fd = accept(listener, (struct sockaddr *)&remote, &size);
        if (fd < 0)
            continue;
        unsigned long nonblocking = 1;
        if ((remote.sin_addr.s_addr & subnet_mask) != (bind_address.s_addr & subnet_mask) ||
            ioctl(fd, FIONBIO, &nonblocking)) {
            close_socket(&fd);
            continue;
        }
        if (!slot) {
            static const char full[] = "421 Xbox FTP is busy. Try again shortly.\r\n";
            send(fd, full, sizeof(full) - 1, MSG_NOSIGNAL);
            close_socket(&fd);
            continue;
        }
        memset(slot, 0, sizeof(*slot));
        slot->fd = fd;
        slot->passive = -1;
        slot->peer = remote.sin_addr.s_addr;
        SDL_strlcpy(slot->cwd, "/", sizeof(slot->cwd));
        slot->thread = SDL_CreateThread(run_client, "FTP client", slot);
        if (!slot->thread)
            close_socket(&slot->fd);
    }
    close_socket(&listener);
    for (unsigned i = 0; i < FTP_CLIENTS; ++i) {
        if (clients[i].thread) {
            SDL_WaitThread(clients[i].thread, NULL);
            clients[i].thread = NULL;
        }
    }
    return 0;
}

bool ftp_start(const char *address, uint32_t netmask, uint16_t *port)
{
    if (server || !netmask || inet_pton(AF_INET, address, &bind_address) != 1)
        return false;
    roots = ftp_available_roots();
    if (!roots)
        return false;
    subnet_mask = netmask;
    SDL_AtomicSet(&stopping, 0);
    listener = listen_on(port);
    if (listener >= 0)
        server = SDL_CreateThread(run_server, "FTP server", NULL);
    if (!server) {
        close_socket(&listener);
        return false;
    }
    return true;
}

void ftp_stop(void)
{
    if (server) {
        SDL_AtomicSet(&stopping, 1);
        SDL_WaitThread(server, NULL);
        server = NULL;
    }
}

bool ftp_running(void)
{
    return server != NULL;
}
