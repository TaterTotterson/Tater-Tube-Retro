#include "github_update.hpp"
#include "support_update.hpp"

#include <switch.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <netdb.h>
#include <set>
#include <string>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#define MINIZ_NO_ARCHIVE_WRITING_APIS
#define MINIZ_NO_DEFLATE_APIS
#define MINIZ_NO_ZLIB_APIS
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "../vendor/miniz.h"

#define JSMN_STATIC
#include "../../xbox/vendor/jsmn.h"

namespace tater {
namespace {

constexpr const char *kLatest =
    "https://github.com/TaterTotterson/Tater-Tube-Retro/releases/latest/download/";
constexpr size_t kMaxWire = 72u * 1024u * 1024u;
constexpr uint64_t kMaxArchive = 256ull * 1024ull * 1024ull;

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

// The release ZIP is much larger than the NRO. Save it incrementally so OTA
// works in the Switch homebrew menu's smaller memory allotment too.
Reply get_file_once(const Url &url, const char *path, uint64_t expected,
                    const std::array<uint8_t, 32> &wanted) {
    Reply reply;
    int fd = -1, ssl_fd = -1;
    bool ssl_ready = false, context_ready = false, connection_ready = false;
    SslContext context{};
    SslConnection connection{};
    FILE *output = nullptr;
    Sha256Context sha{};
    uint64_t received = 0;
    if (!connect_host(url.host, fd)) return {0, {}, {}, "Could not connect to GitHub."};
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
            sha256ContextCreate(&sha);
            std::string headers;
            bool parsed = false;
            std::array<uint8_t, 32 * 1024> block{};
            auto write_body = [&](const uint8_t *bytes, size_t count) {
                if (!output || count > expected - received ||
                    std::fwrite(bytes, 1, count, output) != count) {
                    reply.error = "Could not save the complete Switch update.";
                    return;
                }
                sha256ContextUpdate(&sha, bytes, count);
                received += count;
            };
            while (reply.error.empty()) {
                u32 count = 0;
                if (R_FAILED(sslConnectionRead(&connection, block.data(), block.size(), &count))) {
                    reply.error = "GitHub transfer was interrupted.";
                    break;
                }
                if (!count) break;
                if (!parsed) {
                    headers.append(reinterpret_cast<const char *>(block.data()), count);
                    const size_t split = headers.find("\r\n\r\n");
                    if (split == std::string::npos) {
                        if (headers.size() > 16384) reply.error = "GitHub sent invalid update headers.";
                        continue;
                    }
                    if (split > 16384 ||
                        std::sscanf(headers.c_str(), "HTTP/%*u.%*u %d", &reply.status) != 1) {
                        reply.error = "GitHub sent invalid update headers.";
                        break;
                    }
                    reply.headers = headers.substr(0, split);
                    parsed = true;
                    if (reply.status != 200) break;
                    const std::string encoding = header(reply.headers, "transfer-encoding");
                    const std::string length = header(reply.headers, "content-length");
                    if (!encoding.empty() || (!length.empty() &&
                        std::strtoull(length.c_str(), nullptr, 10) != expected)) {
                        reply.error = "GitHub sent an unexpected update size or encoding.";
                        break;
                    }
                    output = std::fopen(path, "wb");
                    if (!output) { reply.error = "Could not save the Switch update."; break; }
                    const size_t body_at = split + 4;
                    write_body(reinterpret_cast<const uint8_t *>(headers.data()) + body_at,
                               headers.size() - body_at);
                    headers.clear();
                } else write_body(block.data(), count);
            }
            if (!parsed && reply.error.empty()) reply.error = "GitHub sent incomplete update headers.";
            if (output) {
                if (std::fclose(output) != 0 && reply.error.empty())
                    reply.error = "Could not finish saving the Switch update.";
                output = nullptr;
            }
            if (parsed && reply.status == 200 && reply.error.empty()) {
                std::array<uint8_t, 32> actual{};
                sha256ContextGetHash(&sha, actual.data());
                if (received != expected || actual != wanted)
                    reply.error = "The Switch update did not match its checksum.";
            }
        }
    }
    if (output) std::fclose(output);
    if (ssl_fd >= 0) close(ssl_fd);
    if (connection_ready) sslConnectionClose(&connection);
    if (context_ready) sslContextClose(&context);
    if (ssl_ready) sslExit();
    close(fd);
    if (!reply.error.empty()) std::remove(path);
    return reply;
}

Reply get_file(const std::string &source, const char *path, uint64_t expected,
               const std::array<uint8_t, 32> &hash) {
    std::string url = source;
    for (int redirect = 0; redirect < 6; ++redirect) {
        Url parsed;
        if (!parse_url(url, parsed)) return {0, {}, {}, "GitHub returned an unsafe redirect."};
        Reply reply = get_file_once(parsed, path, expected, hash);
        if (!reply.error.empty()) return reply;
        if (reply.status != 301 && reply.status != 302 && reply.status != 303 &&
            reply.status != 307 && reply.status != 308) return reply;
        url = header(reply.headers, "location");
        if (url.empty()) return {0, {}, {}, "GitHub redirect was incomplete."};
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
        } else if (token_is(json, key, "archive_bytes")) {
            if (!field("archive_bytes", 64) || value.type != JSMN_PRIMITIVE ||
                text.empty() || text.size() > 12 ||
                text.find_first_not_of("0123456789") != std::string::npos) return false;
            update.archive_bytes = std::strtoull(text.c_str(), nullptr, 10);
        } else if (token_is(json, key, "archive_sha256")) {
            if (!field("archive_sha256", 128) || value.type != JSMN_STRING ||
                !parse_hash(text, update.archive_hash)) return false;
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
    update.has_archive = (fields & 192) == 192;
    return (fields == 63 || fields == 255) && version_parts(update.version, parts) &&
           update.nro_bytes >= 64 * 1024 && update.nro_bytes <= 64 * 1024 * 1024 &&
           update.home_bytes >= 64 * 1024 && update.home_bytes <= 32 * 1024 * 1024 &&
           (!update.has_archive || (update.archive_bytes >= 1024 * 1024 &&
                                    update.archive_bytes <= kMaxArchive));
}

bool folder(const std::string &path) {
    struct stat info{};
    return stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

bool make_folder(const std::string &path) {
    if (folder(path)) return true;
    const size_t slash = path.rfind('/');
    if (slash != std::string::npos && slash > 5 && !make_folder(path.substr(0, slash))) return false;
    return mkdir(path.c_str(), 0755) == 0 || folder(path);
}

bool remove_tree(const std::string &path) {
    DIR *directory = opendir(path.c_str());
    if (!directory) return false;
    bool okay = true;
    while (dirent *item = readdir(directory)) {
        if (!std::strcmp(item->d_name, ".") || !std::strcmp(item->d_name, "..")) continue;
        const std::string child = path + "/" + item->d_name;
        struct stat info{};
        if (stat(child.c_str(), &info) != 0 ||
            (S_ISDIR(info.st_mode) ? !remove_tree(child) :
             !S_ISREG(info.st_mode) || std::remove(child.c_str()) != 0)) okay = false;
    }
    closedir(directory);
    return okay && rmdir(path.c_str()) == 0;
}

bool verified_file(const std::string &path, uint64_t expected,
                   const std::array<uint8_t, 32> &wanted,
                   const char *magic, size_t offset) {
    FILE *file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    Sha256Context sha{};
    sha256ContextCreate(&sha);
    std::array<uint8_t, 32768> block{};
    uint64_t size = 0;
    bool okay = true, header = false;
    while (okay) {
        const size_t count = std::fread(block.data(), 1, block.size(), file);
        if (!size && count >= offset + 4)
            header = std::memcmp(block.data() + offset, magic, 4) == 0;
        if (count > expected - size) { okay = false; break; }
        sha256ContextUpdate(&sha, block.data(), count);
        size += count;
        if (count < block.size()) {
            if (std::ferror(file)) okay = false;
            break;
        }
    }
    if (std::fclose(file) != 0) okay = false;
    std::array<uint8_t, 32> actual{};
    if (okay) sha256ContextGetHash(&sha, actual.data());
    return okay && header && size == expected && actual == wanted;
}

bool safe_support_path(const std::string &name) {
    if (name.empty() || name.size() > 200 || name.front() == '/' ||
        name.back() == '/' || name.find("..") != std::string::npos ||
        name.find("//") != std::string::npos || name.find('\\') != std::string::npos)
        return false;
    for (char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '/' || c == '.' || c == '-' || c == '_'))
            return false;
    return name == "activity-support/exefs.nsp" ||
           name == "activity-support/README.md" ||
           name == "boot-logo/logo.png" ||
           name == "boot-logo/patch-manifest.json" ||
           name == "boot-logo/switch-logo-patcher-LICENSE.txt" ||
           (name.rfind("boot-logo/patches/", 0) == 0 &&
            name.size() == sizeof("boot-logo/patches/") - 1 + 44 &&
            name.substr(name.size() - 4) == ".ips") ||
           name == "home-support/exefs.nsp" ||
           name == "home-support/native-home.sha256" ||
           name.rfind("home-support/ulaunch/bin/", 0) == 0;
}

bool extract_support_archive(const char *archive_path, const GithubUpdate &update,
                             bool include_app) {
    const std::string root = "sdmc:/switch/tater-tube-retro/ota-support-download";
    const std::string prefix = "switch/tater-tube-retro/";
    const std::string nro_stage = std::string(kSwitchTestNro) + ".download";
    const std::string home_stage = std::string(kSwitchTestHomeNso) + ".download";
    if (folder(root) && !remove_tree(root)) return false;
    if (!make_folder(root)) return false;
    mz_zip_archive archive{};
    if (!mz_zip_reader_init_file(&archive, archive_path, 0)) return false;
    bool okay = true, app_found = false, home_found = false, patch_found = false;
    bool version_found = false;
    uint64_t support_size = 0;
    std::set<std::string> found;
    const mz_uint count = mz_zip_reader_get_num_files(&archive);
    if (count > 256) okay = false;
    for (mz_uint i = 0; okay && i < count; ++i) {
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&archive, i, &stat)) { okay = false; break; }
        const std::string name = stat.m_filename;
        if (name == prefix + "tater-tube-retro-switch.nro") {
            if (!found.insert(name).second) { okay = false; break; }
            if (include_app) {
                app_found = mz_zip_reader_extract_to_file(&archive, i, nro_stage.c_str(), 0);
                okay = app_found && verified_file(nro_stage, update.nro_bytes,
                    update.nro_hash, "NRO0", 0x10);
            }
            continue;
        }
        if (name.empty() || name.rfind(prefix, 0) != 0 || name.back() == '/') continue;
        const std::string relative = name.substr(prefix.size());
        if (relative == "support-version.txt") {
            char version[64]{};
            version_found = stat.m_uncomp_size == update.version.size() + 1 &&
                mz_zip_reader_extract_to_mem(&archive, i, version, sizeof(version), 0) &&
                std::string(version, stat.m_uncomp_size) == update.version + "\n";
            if (!version_found) okay = false;
            continue;
        }
        if (!safe_support_path(relative) || !found.insert(name).second ||
            stat.m_uncomp_size > 32ull * 1024 * 1024 ||
            stat.m_uncomp_size > 64ull * 1024 * 1024 - support_size) {
            okay = false;
            break;
        }
        support_size += stat.m_uncomp_size;
        const std::string target = root + "/" + relative;
        const size_t slash = target.rfind('/');
        okay = make_folder(target.substr(0, slash)) &&
               mz_zip_reader_extract_to_file(&archive, i, target.c_str(), 0);
        if (relative == "home-support/ulaunch/bin/uRetro/main") {
            home_found = true;
            okay = okay && verified_file(target, update.home_bytes,
                update.home_hash, "NSO0", 0);
            if (include_app && okay)
                okay = mz_zip_reader_extract_to_file(&archive, i, home_stage.c_str(), 0);
        }
        if (relative.rfind("boot-logo/patches/", 0) == 0) patch_found = true;
    }
    const char *required[] = {
        "activity-support/exefs.nsp", "home-support/exefs.nsp",
        "home-support/native-home.sha256", "home-support/ulaunch/bin/uLoader/applet/main",
        "home-support/ulaunch/bin/uMenu/main", "home-support/ulaunch/bin/uRetro/main",
        "home-support/ulaunch/bin/uSystem/exefs.nsp", "boot-logo/patch-manifest.json"
    };
    for (const char *name : required)
        if (found.count(prefix + name) != 1) okay = false;
    if (!version_found || !home_found || !patch_found || (include_app && !app_found)) okay = false;
    if (okay && include_app)
        okay = verified_file(home_stage, update.home_bytes, update.home_hash, "NSO0", 0);
    mz_zip_reader_end(&archive);
    if (!okay) {
        remove_tree(root);
        std::remove(nro_stage.c_str());
        std::remove(home_stage.c_str());
        return false;
    }
    if (folder(kSwitchSupportStage) && !remove_tree(kSwitchSupportStage)) return false;
    if (std::rename(root.c_str(), kSwitchSupportStage) != 0) return false;
    return true;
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
    if (!update.has_archive)
        return {false, false, "This release has no complete Switch update package."};
    const std::string prefix = "Tater-Tube-Retro-v" + update.version + "-switch";
    const std::string archive_stage =
        "sdmc:/switch/tater-tube-retro/tater-tube-retro-switch-release.zip.download";
    const std::string nro_stage = std::string(kSwitchTestNro) + ".download";
    const std::string home_stage = std::string(kSwitchTestHomeNso) + ".download";
    const std::string manifest_stage = std::string(kSwitchTestManifest) + ".download";
    std::remove(archive_stage.c_str());
    std::remove(nro_stage.c_str());
    std::remove(home_stage.c_str());
    std::remove(manifest_stage.c_str());
    const Reply package = get_file(std::string(kLatest) + prefix + ".zip",
        archive_stage.c_str(), update.archive_bytes, update.archive_hash);
    if (!package.error.empty() || package.status != 200)
        return {false, false, package.error.empty() ?
            "Could not download the full Switch update." : package.error};
    const bool extracted = extract_support_archive(archive_stage.c_str(), update, true);
    std::remove(archive_stage.c_str());
    if (!extracted) return {false, false, "The Switch release package is incomplete or invalid."};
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
    std::remove(kSwitchTestNro);
    std::remove(kSwitchTestHomeNso);
    std::remove(kSwitchTestManifest);
    if (std::rename(nro_stage.c_str(), kSwitchTestNro) ||
        std::rename(home_stage.c_str(), kSwitchTestHomeNso) ||
        std::rename(manifest_stage.c_str(), kSwitchTestManifest)) {
        std::remove(manifest_stage.c_str());
        return {false, false, "Could not stage the verified GitHub update."};
    }
    return {true, false, "Verified complete GitHub update downloaded."};
}

UpdateResult download_github_support(const GithubUpdate &update) {
    if (!update.checked || !update.published || !update.has_archive)
        return {false, false, "No complete Switch support package is available."};
    const std::string archive_stage =
        "sdmc:/switch/tater-tube-retro/tater-tube-retro-switch-release.zip.download";
    std::remove(archive_stage.c_str());
    const std::string name = "Tater-Tube-Retro-v" + update.version + "-switch.zip";
    const Reply package = get_file(std::string(kLatest) + name,
        archive_stage.c_str(), update.archive_bytes, update.archive_hash);
    if (!package.error.empty() || package.status != 200)
        return {false, false, package.error.empty() ?
            "Could not download Switch support files." : package.error};
    const bool extracted = extract_support_archive(archive_stage.c_str(), update, false);
    std::remove(archive_stage.c_str());
    return {extracted, false, extracted ? "Switch support files verified." :
        "The Switch support package is incomplete or invalid."};
}

} // namespace tater
