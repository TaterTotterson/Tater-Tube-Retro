#include "github_update.hpp"

#include <switch.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <string>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

#define JSMN_STATIC
#include "../../xbox/vendor/jsmn.h"

namespace tater {
namespace {

constexpr const char *kLatest =
    "https://github.com/TaterTotterson/Tater-Tube-Retro/releases/latest/download/";
constexpr size_t kMaxWire = 72u * 1024u * 1024u;

struct Reply {
    int status = 0;
    std::string headers;
    std::vector<uint8_t> body;
    std::string error;
};

struct Url { std::string host, path; };

bool parse_url(const std::string &url, Url &parsed) {
    if (url.rfind("https://", 0) != 0 || url.size() > 8192) return false;
    const size_t slash = url.find('/', 8);
    if (slash == std::string::npos) return false;
    parsed.host = url.substr(8, slash - 8);
    parsed.path = url.substr(slash);
    return parsed.host == "github.com" ||
           parsed.host == "release-assets.githubusercontent.com" ||
           parsed.host == "objects.githubusercontent.com" ||
           parsed.host == "github-releases.githubusercontent.com";
}

std::string header(const std::string &headers, const char *name) {
    std::string wanted(name);
    size_t at = headers.find("\r\n");
    while (at != std::string::npos) {
        const size_t start = at + 2;
        at = headers.find("\r\n", start);
        std::string line = headers.substr(start, at == std::string::npos ? at : at - start);
        const size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string key = line.substr(0, colon);
        for (char &c : key) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (key != wanted) continue;
        size_t value = colon + 1;
        while (value < line.size() && (line[value] == ' ' || line[value] == '\t')) ++value;
        return line.substr(value);
    }
    return {};
}

bool decode_chunked(const std::vector<uint8_t> &wire, std::vector<uint8_t> &body) {
    size_t offset = 0;
    while (offset < wire.size()) {
        const auto begin = wire.begin() + offset;
        const auto end = std::search(begin, wire.end(), "\r\n", "\r\n" + 2);
        if (end == wire.end() || end - begin > 16) return false;
        const std::string line(begin, end);
        char *after = nullptr;
        const unsigned long length = std::strtoul(line.c_str(), &after, 16);
        if (after == line.c_str() || (*after && *after != ';') ||
            length > kMaxWire - body.size()) return false;
        offset += size_t(end - begin) + 2;
        if (!length) return true;
        if (length > wire.size() - offset || wire.size() - offset - length < 2 ||
            wire[offset + length] != '\r' || wire[offset + length + 1] != '\n') return false;
        body.insert(body.end(), wire.begin() + offset, wire.begin() + offset + length);
        offset += length + 2;
    }
    return false;
}

bool connect_host(const std::string &host, int &fd) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo *addresses = nullptr;
    if (getaddrinfo(host.c_str(), "443", &hints, &addresses) != 0) return false;
    bool connected = false;
    for (auto *address = addresses; address && !connected; address = address->ai_next) {
        fd = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        if (fd < 0) continue;
        const int flags = fcntl(fd, F_GETFL, 0);
        if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) { close(fd); continue; }
        const int result = connect(fd, address->ai_addr, address->ai_addrlen);
        if (result == 0) connected = true;
        else if (errno == EINPROGRESS) {
            fd_set writefds;
            FD_ZERO(&writefds);
            FD_SET(fd, &writefds);
            timeval timeout{5, 0};
            int error = 0;
            socklen_t length = sizeof(error);
            connected = select(fd + 1, nullptr, &writefds, nullptr, &timeout) > 0 &&
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) == 0 && !error;
        }
        if (connected) {
            (void)fcntl(fd, F_SETFL, flags);
            timeval timeout{10, 0};
            (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
            (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
        } else { close(fd); fd = -1; }
    }
    freeaddrinfo(addresses);
    return connected;
}

Reply get_once(const Url &url) {
    Reply reply;
    int fd = -1, ssl_fd = -1;
    bool ssl_ready = false, context_ready = false, connection_ready = false;
    SslContext context{};
    SslConnection connection{};
    if (!connect_host(url.host, fd)) {
        reply.error = "Could not connect to GitHub.";
        return reply;
    }
    if (R_SUCCEEDED(sslInitialize(3))) ssl_ready = true;
    if (ssl_ready && R_SUCCEEDED(sslCreateContext(&context, SslVersion_Auto))) context_ready = true;
    if (context_ready && R_SUCCEEDED(sslContextCreateConnection(&context, &connection))) connection_ready = true;
    if (connection_ready) ssl_fd = socketSslConnectionSetSocketDescriptor(&connection, fd);
    if (connection_ready && ssl_fd >= 0) (void)sslConnectionSetIoTimeout(&connection, 10000);
    if (!connection_ready || ssl_fd < 0 ||
        R_FAILED(sslConnectionSetHostName(&connection, url.host.c_str(), url.host.size() + 1)) ||
        R_FAILED(sslConnectionSetVerifyOption(&connection,
            SslVerifyOption_PeerCa | SslVerifyOption_HostName | SslVerifyOption_DateCheck)) ||
        R_FAILED(sslConnectionDoHandshake(&connection, nullptr, nullptr, nullptr, 0))) {
        reply.error = "GitHub TLS connection failed.";
    } else {
        const std::string request = "GET " + url.path + " HTTP/1.1\r\nHost: " + url.host +
            "\r\nUser-Agent: Tater-Tube-Retro-Switch\r\nAccept: application/octet-stream\r\n"
            "Accept-Encoding: identity\r\nConnection: close\r\n\r\n";
        size_t sent = 0;
        while (sent < request.size()) {
            u32 written = 0;
            if (R_FAILED(sslConnectionWrite(&connection, request.data() + sent,
                                            request.size() - sent, &written)) || !written) break;
            sent += written;
        }
        if (sent != request.size()) reply.error = "Could not send the GitHub request.";
        else {
            std::vector<uint8_t> wire;
            std::array<uint8_t, 32 * 1024> block{};
            for (;;) {
                u32 count = 0;
                const Result result = sslConnectionRead(&connection, block.data(), block.size(), &count);
                if (R_FAILED(result)) { reply.error = "GitHub transfer was interrupted."; break; }
                if (!count) break;
                if (wire.size() + count > kMaxWire) {
                    reply.error = "The GitHub update is too large.";
                    break;
                }
                wire.insert(wire.end(), block.begin(), block.begin() + count);
            }
            if (reply.error.empty()) {
                const auto split = std::search(wire.begin(), wire.end(), "\r\n\r\n", "\r\n\r\n" + 4);
                if (split == wire.end() || split - wire.begin() > 16384 ||
                    std::sscanf(reinterpret_cast<const char *>(wire.data()), "HTTP/%*u.%*u %d", &reply.status) != 1)
                    reply.error = "GitHub sent an invalid response.";
                else {
                    reply.headers.assign(wire.begin(), split);
                    std::vector<uint8_t> payload(split + 4, wire.end());
                    std::string encoding = header(reply.headers, "transfer-encoding");
                    for (char &c : encoding) c = char(std::tolower(static_cast<unsigned char>(c)));
                    if (encoding.find("chunked") != std::string::npos) {
                        if (!decode_chunked(payload, reply.body)) reply.error = "GitHub sent an incomplete update.";
                    } else {
                        reply.body = std::move(payload);
                        const std::string length = header(reply.headers, "content-length");
                        if (!length.empty() && std::strtoull(length.c_str(), nullptr, 10) != reply.body.size())
                            reply.error = "GitHub sent an incomplete update.";
                    }
                }
            }
        }
    }
    if (ssl_fd >= 0) close(ssl_fd);
    if (connection_ready) sslConnectionClose(&connection);
    if (context_ready) sslContextClose(&context);
    if (ssl_ready) sslExit();
    close(fd);
    return reply;
}

Reply get(const std::string &source) {
    std::string url = source;
    for (int redirect = 0; redirect < 6; ++redirect) {
        Url parsed;
        if (!parse_url(url, parsed)) return {0, {}, {}, "GitHub returned an unsafe redirect."};
        Reply reply = get_once(parsed);
        if (!reply.error.empty()) return reply;
        if (reply.status != 301 && reply.status != 302 && reply.status != 303 &&
            reply.status != 307 && reply.status != 308) return reply;
        const std::string next = header(reply.headers, "location");
        if (next.empty()) return {0, {}, {}, "GitHub redirect was incomplete."};
        url = next;
    }
    return {0, {}, {}, "GitHub redirected too many times."};
}

bool version_parts(const std::string &text, std::array<unsigned, 3> &parts) {
    size_t at = 0;
    for (size_t i = 0; i < parts.size(); ++i) {
        const size_t start = at;
        while (at < text.size() && text[at] >= '0' && text[at] <= '9' && at - start < 7) ++at;
        if (at == start || at - start > 6 || (at - start > 1 && text[start] == '0')) return false;
        parts[i] = unsigned(std::strtoul(text.c_str() + start, nullptr, 10));
        if (i + 1 < parts.size()) {
            if (at >= text.size() || text[at++] != '.') return false;
        }
    }
    return at == text.size();
}

bool token_is(const std::string &json, const jsmntok_t &token, const char *value) {
    return token.type == JSMN_STRING &&
        json.compare(token.start, token.end - token.start, value) == 0 &&
        size_t(token.end - token.start) == std::strlen(value);
}

bool parse_hash(const std::string &value, std::array<uint8_t, 32> &out) {
    if (value.size() != 64) return false;
    auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    };
    for (size_t i = 0; i < out.size(); ++i) {
        const int high = digit(value[i * 2]), low = digit(value[i * 2 + 1]);
        if (high < 0 || low < 0) return false;
        out[i] = uint8_t((high << 4) | low);
    }
    return true;
}

std::string hex(const std::array<uint8_t, 32> &value) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(64);
    for (uint8_t byte : value) { result += digits[byte >> 4]; result += digits[byte & 15]; }
    return result;
}

bool parse_manifest(const std::string &json, GithubUpdate &update) {
    jsmn_parser parser;
    jsmntok_t tokens[32]{};
    jsmn_init(&parser);
    const int count = jsmn_parse(&parser, json.data(), json.size(), tokens, 32);
    if (count < 11 || !(count & 1) || tokens[0].type != JSMN_OBJECT) return false;
    unsigned fields = 0;
    for (int i = 1; i + 1 < count; i += 2) {
        const auto &key = tokens[i], &value = tokens[i + 1];
        if (key.type != JSMN_STRING || value.size) return false;
        const std::string text = json.substr(value.start, value.end - value.start);
        auto field = [&](const char *name, unsigned bit) {
            if (!token_is(json, key, name)) return false;
            if (fields & bit) return false;
            fields |= bit;
            return true;
        };
        if (token_is(json, key, "target")) {
            if (!field("target", 1) || value.type != JSMN_STRING || text != "switch") return false;
        } else if (token_is(json, key, "app_version")) {
            if (!field("app_version", 2) || value.type != JSMN_STRING) return false;
            update.version = text;
        } else if (token_is(json, key, "binary_bytes") || token_is(json, key, "home_bytes")) {
            const bool home = token_is(json, key, "home_bytes");
            if (!field(home ? "home_bytes" : "binary_bytes", home ? 16 : 4) ||
                value.type != JSMN_PRIMITIVE || text.empty() || text.size() > 8 ||
                text.find_first_not_of("0123456789") != std::string::npos) return false;
            (home ? update.home_bytes : update.nro_bytes) = std::strtoull(text.c_str(), nullptr, 10);
        } else if (token_is(json, key, "binary_sha256") || token_is(json, key, "home_sha256")) {
            const bool home = token_is(json, key, "home_sha256");
            if (!field(home ? "home_sha256" : "binary_sha256", home ? 32 : 8) ||
                value.type != JSMN_STRING ||
                !parse_hash(text, home ? update.home_hash : update.nro_hash)) return false;
        }
    }
    std::array<unsigned, 3> parts{};
    return fields == 63 && version_parts(update.version, parts) &&
           update.nro_bytes >= 64 * 1024 && update.nro_bytes <= 64 * 1024 * 1024 &&
           update.home_bytes >= 64 * 1024 && update.home_bytes <= 32 * 1024 * 1024;
}

bool save_verified(const Reply &reply, const char *path, uint64_t expected,
                   const std::array<uint8_t, 32> &hash, const char *magic, size_t offset) {
    if (reply.status != 200 || reply.body.size() != expected ||
        reply.body.size() < offset + 4 ||
        std::memcmp(reply.body.data() + offset, magic, 4) != 0) return false;
    Sha256Context context{};
    sha256ContextCreate(&context);
    sha256ContextUpdate(&context, reply.body.data(), reply.body.size());
    std::array<uint8_t, 32> actual{};
    sha256ContextGetHash(&context, actual.data());
    if (actual != hash) return false;
    FILE *file = std::fopen(path, "wb");
    if (!file) return false;
    const bool written = std::fwrite(reply.body.data(), 1, reply.body.size(), file) == reply.body.size();
    const bool closed = std::fclose(file) == 0;
    if (!written || !closed) std::remove(path);
    return written && closed;
}

} // namespace

bool switch_version_newer(const std::string &candidate, const std::string &installed) {
    std::array<unsigned, 3> a{}, b{};
    return version_parts(candidate, a) && version_parts(installed, b) && a > b;
}

GithubUpdate check_github_update(const std::string &installed) {
    GithubUpdate update;
    const Reply reply = get(std::string(kLatest) + "switch-update-manifest.json");
    if (!reply.error.empty()) { update.message = reply.error; return update; }
    update.checked = true;
    if (reply.status == 404) {
        update.message = "No Switch update has been published yet.";
        return update;
    }
    if (reply.status != 200 || reply.body.size() > 4096 ||
        !parse_manifest(std::string(reply.body.begin(), reply.body.end()), update)) {
        update.checked = false;
        update.message = "GitHub returned invalid Switch update details.";
        return update;
    }
    update.published = true;
    update.newer = switch_version_newer(update.version, installed);
    update.message = update.newer ? "Update " + update.version + " is available." : "Up to date.";
    return update;
}

UpdateResult download_github_update(const GithubUpdate &update) {
    if (!update.checked || !update.published || !update.newer)
        return {false, false, "No newer Switch update is available."};
    const std::string prefix = "Tater-Tube-Retro-v" + update.version + "-switch";
    const std::string nro_stage = std::string(kSwitchTestNro) + ".download";
    const std::string home_stage = std::string(kSwitchTestHomeNso) + ".download";
    const std::string manifest_stage = std::string(kSwitchTestManifest) + ".download";
    std::remove(nro_stage.c_str());
    std::remove(home_stage.c_str());
    std::remove(manifest_stage.c_str());
    const Reply nro = get(std::string(kLatest) + prefix + ".nro");
    if (!nro.error.empty() || !save_verified(nro, nro_stage.c_str(), update.nro_bytes,
                                              update.nro_hash, "NRO0", 0x10))
        return {false, false, "Could not download or verify the Switch NRO."};
    const Reply home = get(std::string(kLatest) + prefix + "-home.nso");
    if (!home.error.empty() || !save_verified(home, home_stage.c_str(), update.home_bytes,
                                               update.home_hash, "NSO0", 0)) {
        std::remove(nro_stage.c_str());
        return {false, false, "Could not download or verify the Switch HOME applet."};
    }
    FILE *manifest = std::fopen(manifest_stage.c_str(), "wb");
    if (!manifest) return {false, false, "Could not save the verified update details."};
    const bool wrote = std::fprintf(manifest,
        "{\"size\":%llu,\"sha256\":\"%s\",\"homeSize\":%llu,\"homeSha256\":\"%s\"}\n",
        static_cast<unsigned long long>(update.nro_bytes), hex(update.nro_hash).c_str(),
        static_cast<unsigned long long>(update.home_bytes), hex(update.home_hash).c_str()) > 0;
    const bool closed = std::fclose(manifest) == 0;
    if (!wrote || !closed) {
        std::remove(manifest_stage.c_str());
        return {false, false, "Could not save the verified update details."};
    }
    if (std::rename(nro_stage.c_str(), kSwitchTestNro) ||
        std::rename(home_stage.c_str(), kSwitchTestHomeNso) ||
        std::rename(manifest_stage.c_str(), kSwitchTestManifest)) {
        std::remove(manifest_stage.c_str());
        return {false, false, "Could not stage the verified GitHub update."};
    }
    return {true, false, "Verified GitHub update downloaded."};
}

} // namespace tater
