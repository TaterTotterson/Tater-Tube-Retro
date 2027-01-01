#include "http.h"
#include "platform_libc.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __XSDK__
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <xsdk/kernel.h>
#include <xsdk/net.h>
#elif defined(HOST)
#include <arpa/inet.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#else
#include <nxdk/net.h>
#include <nvnetdrv.h>
#include <lwip/sockets.h>
#include <lwip/netif.h>
#include <lwip/netifapi.h>
#include <lwip/netdb.h>
// lwIP has already defined the signed size type on nxdk.
#define _SSIZE_T_DEFINED
#include <jitterentropy.h>
#endif

#if !defined(HOST)
#include <bearssl.h>
#include "https_anchors.h"
#define GITHUB_TLS 1
#endif

#if !defined(HOST) && !defined(__XSDK__)
#define NXDK_NETWORK 1
#endif

static bool fail(Response *r, const char *why)
{
    if (!r->error[0])
        SDL_strlcpy(r->error, why, sizeof(r->error));
    return false;
}

static bool endpoint(const char *address, struct sockaddr_in *out)
{
    unsigned parts[5] = {0};
    int field = 0, digits = 0;
    for (const char *p = address; *p; p++) {
        if (*p >= '0' && *p <= '9') {
            if (++digits > (field == 4 ? 5 : 3))
                return false;
            parts[field] = parts[field] * 10 + *p - '0';
            if (parts[field] > (field == 4 ? 65535u : 255u))
                return false;
        } else if (digits && ((*p == '.' && field < 3) || (*p == ':' && field == 3))) {
            digits = 0;
            field++;
        } else
            return false;
    }
    if (field != 4 || !parts[4] || !parts[0] || parts[0] >= 224)
        return false;
    *out = (struct sockaddr_in){0};
    out->sin_family = AF_INET;
    out->sin_port = htons(parts[4]);
    out->sin_addr.s_addr = htonl(parts[0] << 24 | parts[1] << 16 | parts[2] << 8 | parts[3]);
    return true;
}

bool address_valid(const char *address)
{
    struct sockaddr_in addr;
    return endpoint(address, &addr);
}

#ifdef NXDK_NETWORK
enum { NETWORK_IDLE, NETWORK_CONNECTING, NETWORK_READY, NETWORK_FAILED };
static SDL_atomic_t network_state;
extern struct netif *g_pnetif;

static int SDLCALL start_network(void *unused)
{
    (void)unused;
    int e = nxNetInit(NULL);
    if (e == -1 && !g_pnetif) {
        nx_net_parameters_t dhcp = {.ipv4_mode = NX_NET_DHCP};
        e = nxNetInit(&dhcp);
    }
    // DHCP can continue after nxNetInit returns its timeout.
    SDL_AtomicSet(&network_state, e == 0 || e == -2 ? NETWORK_READY : NETWORK_FAILED);
    return 0;
}

static void ensure_network(void)
{
    if (SDL_AtomicCAS(&network_state, NETWORK_IDLE, NETWORK_CONNECTING)) {
        SDL_Thread *thread = SDL_CreateThread(start_network, "Ethernet", NULL);
        if (thread)
            SDL_DetachThread(thread);
        else
            SDL_AtomicSet(&network_state, NETWORK_IDLE);
    }
}

static bool network_has_address(void)
{
    return SDL_AtomicGet(&network_state) == NETWORK_READY && g_pnetif &&
           !ip4_addr_isany_val(*netif_ip4_addr(g_pnetif));
}

void stop_network_for_launch(void)
{
    if (SDL_AtomicCAS(&network_state, NETWORK_READY, NETWORK_FAILED)) {
        // nxNetShutdown is a stub in this SDK. Bring lwIP down before
        // disconnecting the Ethernet interrupt and releasing the DMA buffers.
        netifapi_netif_set_down(g_pnetif);
        nvnetdrv_stop();
    }
}
#endif

bool local_network_address(char address[16], uint32_t *netmask)
{
#ifdef HOST
    SDL_strlcpy(address, "127.0.0.1", 16);
    *netmask = htonl(0xff000000u);
#elif defined(NXDK_NETWORK)
    ensure_network();
    if (!network_has_address())
        return false;
    ip4addr_ntoa_r(netif_ip4_addr(g_pnetif), address, 16);
    *netmask = ip4_addr_get_u32(netif_ip4_netmask(g_pnetif));
#else
    struct in_addr ip;
    if (xsdk_net_address(&ip) || !inet_ntop(AF_INET, &ip, address, 16))
        return false;
    *netmask = 0;
#endif
    return true;
}

static bool ready(Response *r, bool write, unsigned timeout)
{
    uint32_t start = SDL_GetTicks();
    do {
        if (r->github && SDL_GetTicks() - r->github_started >= 120000)
            return fail(r, "GitHub transfer timed out. Try again.");
        if (r->progress && !r->progress(r->received > SIZE_MAX ? SIZE_MAX : (size_t)r->received,
                                       r->total > SIZE_MAX ? SIZE_MAX : (size_t)r->total))
            return fail(r, "Canceled.");
#ifdef __XSDK__
        struct pollfd socket = {.fd = r->fd, .events = write ? POLLOUT : POLLIN};
        int rc = poll(&socket, 1, 40);
#else
        fd_set set;
        FD_ZERO(&set);
        FD_SET(r->fd, &set);
        struct timeval wait = {0, 40000};
        int rc = select(r->fd + 1, write ? NULL : &set, write ? &set : NULL, NULL, &wait);
#endif
        if (rc > 0)
            return true;
        if (rc < 0)
            return fail(r, "Network connection lost.");
    } while (SDL_GetTicks() - start < timeout);
    return fail(r, "Server timed out. Check the address and network.");
}

#ifdef GITHUB_TLS
typedef struct {
    br_ssl_client_context client;
    br_x509_minimal_context certificate;
    br_sslio_context io;
    unsigned char buffer[BR_SSL_BUFSIZE_MONO];
} Https;

static int tls_receive(void *opaque, unsigned char *data, size_t size)
{
    Response *r = opaque;
    return ready(r, false, 15000) ? recv(r->fd, data, size, 0) : -1;
}

static int tls_send(void *opaque, const unsigned char *data, size_t size)
{
    Response *r = opaque;
    return ready(r, true, 15000) ? send(r->fd, data, size, 0) : -1;
}

static bool start_tls(Response *r, const char *host)
{
    char entropy[32];
#ifdef __XSDK__
    XeCryptRandom(entropy, sizeof(entropy));
#else
    static struct rand_data *collector;
    if (!collector && !jent_entropy_init_ex(0, JENT_FORCE_FIPS))
        collector = jent_entropy_collector_alloc(0, JENT_FORCE_FIPS);
    if (!collector || jent_read_entropy(collector, entropy, sizeof(entropy)) != sizeof(entropy))
        return fail(r, "Xbox could not initialize secure networking.");
#endif
    Https *tls = calloc(1, sizeof(*tls));
    if (!tls)
        return fail(r, "Not enough memory for HTTPS.");
    r->secure = tls;
    br_ssl_client_init_full(&tls->client, &tls->certificate, TAs, TAs_NUM);
    br_ssl_engine_set_versions(&tls->client.eng, BR_TLS12, BR_TLS12);
    br_ssl_engine_inject_entropy(&tls->client.eng, entropy, sizeof(entropy));
    br_ssl_engine_set_buffer(&tls->client.eng, tls->buffer, sizeof(tls->buffer), 0);
    if (!br_ssl_client_reset(&tls->client, host, 0))
        return fail(r, "Could not start the verified GitHub connection.");
    br_sslio_init(&tls->io, &tls->client.eng, tls_receive, r, tls_send, r);
    return true;
}
#endif

static int refill(Response *r)
{
    if (r->pos < r->fill)
        return 1;
    int n;
#ifdef GITHUB_TLS
    if (r->secure) {
        Https *tls = r->secure;
        n = br_sslio_read(&tls->io, r->buffer, sizeof(r->buffer));
    } else
#endif
    {
        if (!ready(r, false, r->first_read_timeout ? r->first_read_timeout : 35000))
            return -1;
        n = recv(r->fd, r->buffer, sizeof(r->buffer), 0);
        r->first_read_timeout = 0;
    }
    if (n < 0)
        fail(r, "Network read failed.");
    r->pos = 0;
    r->fill = n > 0 ? (size_t)n : 0;
    return n;
}

static bool line(Response *r, char *dest, size_t cap)
{
    size_t n = 0;
    while (n + 1 < cap && refill(r) > 0) {
        unsigned char c = r->buffer[r->pos++];
        if (c == '\n') {
            dest[n] = 0;
            return true;
        }
        if (c != '\r')
            dest[n++] = c;
    }
    return fail(r, "Incomplete HTTP response.");
}

void disconnect(Response *r)
{
    if (r->local) fclose(r->local);
    r->local = NULL;
    if (r->fd >= 0)
        close(r->fd);
    r->fd = -1;
    free(r->secure);
    r->secure = NULL;
}

static void reset_response(Response *r, Progress progress)
{
    memset(r, 0, sizeof(*r));
    r->fd = -1;
    r->progress = progress;
}

static bool connect_network(Response *r)
{
#ifdef NXDK_NETWORK
    ensure_network();
    uint32_t started = SDL_GetTicks();
    while (SDL_AtomicGet(&network_state) == NETWORK_CONNECTING &&
           SDL_GetTicks() - started < 8000) {
        if (r->progress && !r->progress(0, 0))
            return fail(r, "Canceled.");
        SDL_Delay(25);
    }
    if (SDL_AtomicGet(&network_state) == NETWORK_CONNECTING)
        return fail(r, "Xbox network is still starting. Try again shortly.");
    if (!network_has_address())
        return fail(r, "Xbox has no IP address. Check the Ethernet cable and retry.");
#elif defined(__XSDK__)
    struct in_addr ip;
    uint32_t start = SDL_GetTicks();
    int result;
    while ((result = xsdk_net_address(&ip)) == EAGAIN && SDL_GetTicks() - start < 8000) {
        if (r->progress && !r->progress(0, 0))
            return fail(r, "Canceled.");
        const struct timespec wait = {.tv_nsec = 40000000};
        nanosleep(&wait, NULL);
    }
    if (result)
        return fail(r, "Xbox 360 has no IP address. Check the network and retry.");
#else
    (void)r;
#endif
    return true;
}

static bool open_socket(Response *r, const struct sockaddr_in *peer)
{
    r->fd = socket(AF_INET, SOCK_STREAM, 0);
    if (r->fd < 0)
        return fail(r, "Cannot open a network socket.");
#ifdef __XSDK__
    if (fcntl(r->fd, F_SETFL, O_NONBLOCK) < 0)
#else
    unsigned long nonblock = 1;
    if (ioctl(r->fd, FIONBIO, &nonblock))
#endif
        return fail(r, "Network setup failed.");
    if (connect(r->fd, (const struct sockaddr *)peer, sizeof(*peer))) {
#ifdef __XSDK__
        if (errno != EINPROGRESS && errno != EWOULDBLOCK)
            return fail(r, "Cannot connect. Check the server IP and port.");
#endif
        int err = 0;
        socklen_t len = sizeof(err);
        if (!ready(r, true, 8000) || getsockopt(r->fd, SOL_SOCKET, SO_ERROR, &err, &len) || err)
            return fail(r, "Cannot connect. Check the server IP and port.");
    }
    return true;
}

static bool exchange(Response *r, const char *address, const char *token, const char *path,
                     const char *body, bool streaming, char *location, size_t location_size)
{
    char header[4700];
    int len =
        snprintf(header, sizeof(header),
                 "%s %s HTTP/1.%c\r\nHost: %s\r\nUser-Agent: Tater-Tube-Retro-Xbox\r\n"
                 "Accept-Encoding: identity\r\nConnection: close\r\n%s%s%s"
                 "Content-Type: application/json\r\nContent-Length: %u\r\n\r\n%s",
                 body ? "POST" : "GET", path, streaming ? '1' : '0', address,
                 *token ? "Authorization: Bearer " : "",
                 token, *token ? "\r\n" : "", body ? (unsigned)strlen(body) : 0, body ? body : "");
    if (len < 0 || len >= (int)sizeof(header))
        return fail(r, "This server link is too long.");
#ifdef GITHUB_TLS
    if (r->secure) {
        Https *tls = r->secure;
        if (br_sslio_write_all(&tls->io, header, len) < 0 || br_sslio_flush(&tls->io) < 0) {
            int error = br_ssl_engine_last_error(&tls->client.eng);
            if (error == BR_ERR_X509_TIME_UNKNOWN || error == BR_ERR_X509_EXPIRED)
                return fail(r, "Check the Xbox date and time, then try GitHub again.");
            if (!r->error[0])
                snprintf(r->error, sizeof(r->error), "GitHub HTTPS connection failed (%d).", error);
            return false;
        }
    } else
#endif
    {
        for (int off = 0; off < len;) {
            if (!ready(r, true, 8000))
                return false;
            int n = send(r->fd, header + off, len - off, 0);
            if (n <= 0)
                return fail(r, "Network write failed.");
            off += n;
        }
    }
    if (!line(r, header, sizeof(header)) || strncmp(header, "HTTP/1.", 7) || strlen(header) < 12)
        return fail(r, "Expected a Tater Tube Server HTTP response.");
    r->status = atoi(header + 9);
    for (unsigned i = 0;; ++i) {
        if (i > 100 || !line(r, header, sizeof(header)))
            return fail(r, "Invalid response headers.");
        if (!header[0])
            break;
        char *v = strchr(header, ':');
        if (!v)
            continue;
        *v++ = 0;
        while (*v == ' ' || *v == '\t')
            ++v;
        if (!SDL_strcasecmp(header, "Content-Length")) {
            char *end;
            errno = 0;
            uint64_t length = strtoull(v, &end, 10);
            while (*end == ' ' || *end == '\t')
                ++end;
            if (*v < '0' || *v > '9' || *end || errno == ERANGE)
                return fail(r, "Invalid HTTP content length.");
            r->known = true;
            r->total = length;
        } else if (!SDL_strcasecmp(header, "Content-Type")) {
            r->html = !SDL_strncasecmp(v, "text/html", 9) &&
                      (v[9] == 0 || v[9] == ';' || v[9] == ' ');
        } else if (!SDL_strcasecmp(header, "X-Tater-Output")) {
            SDL_strlcpy(r->output, v, sizeof(r->output));
        } else if (!SDL_strcasecmp(header, "X-Game-Version")) {
            SDL_strlcpy(r->version, v, sizeof(r->version));
        } else if (!SDL_strcasecmp(header, "X-Game-SHA256")) {
            SDL_strlcpy(r->sha256, v, sizeof(r->sha256));
        } else if (location && !SDL_strcasecmp(header, "Location")) {
            if (SDL_strlcpy(location, v, location_size) >= location_size)
                return fail(r, "The GitHub redirect is too long.");
        } else if (!SDL_strcasecmp(header, "Transfer-Encoding") && !SDL_strcasecmp(v, "chunked"))
            r->chunked = true;
    }
    return true;
}

static bool api_request(Response *r, const char *address, const char *token, const char *path,
                        const char *body, bool streaming, unsigned first_read_timeout, Progress progress)
{
    reset_response(r, progress);
    r->first_read_timeout = first_read_timeout;
    struct sockaddr_in peer;
    if (!endpoint(address, &peer))
        return fail(r, "Enter the server IP and port.");
    if (strncmp(path, "/api/", 5) || strpbrk(path, "\r\n \t") || strpbrk(token, "\r\n"))
        return fail(r, "Invalid server link.");
    if (!connect_network(r) || !open_socket(r, &peer) ||
        !exchange(r, address, token, path, body, streaming, NULL, 0))
        return false;
    if (r->status == 401 || r->status == 403)
        return fail(r, *token ? "Pair again in Settings > Tater Tube Server."
                              : "Code expired or invalid. Get a new code.");
    if (r->status != 200 && !(body && r->status == 201)) {
        snprintf(r->error, sizeof(r->error),
                 "Server returned HTTP %d. Check the library and retry.", r->status);
        return false;
    }
    return true;
}

bool request(Response *r, const char *address, const char *token, const char *path,
             const char *body, Progress progress)
{
    return api_request(r, address, token, path, body, false, 0, progress);
}

bool request_wait(Response *r, const char *address, const char *token, const char *path,
                  unsigned first_read_timeout, Progress progress)
{
    return api_request(r, address, token, path, NULL, false, first_read_timeout, progress);
}

bool post_wait(Response *r, const char *address, const char *token, const char *path,
               const char *body, unsigned first_read_timeout, Progress progress)
{
    return api_request(r, address, token, path, body, false, first_read_timeout, progress);
}

bool stream_request(Response *r, const char *address, const char *token, const char *path,
                    Progress progress)
{
    // HTTP/1.1 gives open-ended media an explicit terminating chunk.
    return api_request(r, address, token, path, NULL, true, 0, progress);
}

bool github_request(Response *r, const char *path, Progress progress)
{
    reset_response(r, progress);
#ifndef GITHUB_TLS
    (void)path;
    return fail(r, "GitHub HTTPS is available in the Xbox build.");
#else
    uint32_t started = SDL_GetTicks();
    r->github = true;
    r->github_started = started;
    char url[3072];
    int length = snprintf(url, sizeof(url), "https://github.com%s", path);
    if (*path != '/' || length < 0 || (size_t)length >= sizeof(url))
        return fail(r, "Invalid GitHub update link.");
    if (!connect_network(r))
        return false;
    for (unsigned redirect = 0; redirect < 5; ++redirect) {
        char host[64], location[sizeof(url)] = "";
        if (strncmp(url, "https://", 8) || strpbrk(url, "\r\n \t"))
            return fail(r, "Invalid GitHub HTTPS redirect.");
        const char *start = url + 8;
        const char *resource = strchr(start, '/');
        if (!resource || resource - start >= (int)sizeof(host))
            return fail(r, "Invalid GitHub HTTPS redirect.");
        size_t hostname = (size_t)(resource - start);
        memcpy(host, start, hostname);
        host[hostname] = 0;
        if (strcmp(host, "github.com") && strcmp(host, "release-assets.githubusercontent.com") &&
            strcmp(host, "objects.githubusercontent.com"))
            return fail(r, "GitHub redirected to an unexpected host.");
        struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM};
        struct addrinfo *resolved;
        if (getaddrinfo(host, "443", &hints, &resolved))
            return fail(r, "Could not find GitHub. Check the Xbox network settings.");
        struct sockaddr_in peer;
        memcpy(&peer, resolved->ai_addr, sizeof(peer));
        freeaddrinfo(resolved);
        if (!open_socket(r, &peer) || !start_tls(r, host) ||
            !exchange(r, host, "", resource, NULL, false, location, sizeof(location)))
            return false;
        if (r->status == 200)
            return true;
        if (!*location || r->status < 300 || r->status > 399) {
            snprintf(r->error, sizeof(r->error), "GitHub returned HTTP %d.", r->status);
            return false;
        }
        if (*location == '/' && location[1] != '/') {
            length = snprintf(url, sizeof(url), "https://%s%s", host, location);
            if (length < 0 || (size_t)length >= sizeof(url))
                return fail(r, "The GitHub redirect is too long.");
        } else {
            SDL_strlcpy(url, location, sizeof(url));
        }
        disconnect(r);
        reset_response(r, progress);
        r->github = true;
        r->github_started = started;
    }
    return fail(r, "GitHub redirected too many times.");
#endif
}

int receive(Response *r, void *data, size_t size)
{
    if (r->local) {
        size_t n = fread(data, 1, size, r->local);
        r->received += n;
        if (n == 0 && ferror(r->local)) {
            SDL_strlcpy(r->error, "Could not read the offline video.", sizeof(r->error));
            return -1;
        }
        if (n == 0 && r->known && r->received < r->total) {
            SDL_strlcpy(r->error, "The offline video is incomplete.", sizeof(r->error));
            return -1;
        }
        return (int)n;
    }
    if (r->ended || (r->known && r->received == r->total))
        return 0;
    if (r->chunked && !r->chunk) {
        char hdr[96], *tail;
        if (r->received && (!line(r, hdr, sizeof(hdr)) || *hdr))
            return -1;
        if (!line(r, hdr, sizeof(hdr)))
            return -1;
        r->chunk = strtoul(hdr, &tail, 16);
        if (tail == hdr || (*tail && *tail != ';'))
            return -1;
        if (!r->chunk) {
            r->ended = true;
            return 0;
        }
    }
    int n = refill(r);
    if (!n && (r->known || r->chunked)) {
        fail(r, "The transfer ended early.");
        return -1;
    }
    if (n <= 0)
        return n;
    if (size > r->fill - r->pos)
        size = r->fill - r->pos;
    if (r->chunked && size > r->chunk)
        size = r->chunk;
    if (r->known && size > r->total - r->received)
        size = r->total - r->received;
    memcpy(data, r->buffer + r->pos, size);
    r->pos += size;
    r->received += size;
    if (r->chunked)
        r->chunk -= size;
    return (int)size;
}

bool local_file_response(Response *r, const char *path, const char *output)
{
    memset(r, 0, sizeof(*r));
    r->fd = -1;
    r->local = fopen(path, "rb");
    if (!r->local) {
        SDL_strlcpy(r->error, "Offline video is unavailable.", sizeof(r->error));
        return false;
    }
    if (fseek(r->local, 0, SEEK_END) != 0) {
        disconnect(r);
        SDL_strlcpy(r->error, "Could not read offline video.", sizeof(r->error));
        return false;
    }
    long size = ftell(r->local);
    if (size <= 0 || fseek(r->local, 0, SEEK_SET) != 0) {
        disconnect(r);
        SDL_strlcpy(r->error, "Offline video is incomplete.", sizeof(r->error));
        return false;
    }
    r->known = true;
    r->status = 200;
    r->total = (uint64_t)size;
    SDL_strlcpy(r->output, output, sizeof(r->output));
    return true;
}

bool exact(Response *r, void *data, size_t size)
{
    while (size) {
        int n = receive(r, data, size);
        if (n <= 0)
            return false;
        data = (unsigned char *)data + n;
        size -= n;
    }
    return true;
}
