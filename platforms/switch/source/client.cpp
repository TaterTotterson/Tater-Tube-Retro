#include "client.hpp"
#include "game_storage.hpp"
#include "offline_sync.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include <sys/stat.h>

#define JSMN_STATIC
#include "../../xbox/vendor/jsmn.h"

namespace tater {
namespace {

constexpr size_t kMaxResponse = 4 * 1024 * 1024;
constexpr size_t kMaxVoiceResponse = 8 * 1024 * 1024;

bool endpoint(const std::string &address, sockaddr_in &out) {
    const size_t colon = address.rfind(':');
    if (colon == std::string::npos || colon + 1 == address.size()) return false;
    const std::string host = address.substr(0, colon);
    const std::string port_text = address.substr(colon + 1);
    if (host.empty() || host.size() > 15 || port_text.size() > 5) return false;
    for (char c : port_text) if (c < '0' || c > '9') return false;
    const long port = std::strtol(port_text.c_str(), nullptr, 10);
    if (port < 1 || port > 65535) return false;
    std::memset(&out, 0, sizeof(out));
    out.sin_family = AF_INET;
    out.sin_port = htons(static_cast<uint16_t>(port));
    if (inet_pton(AF_INET, host.c_str(), &out.sin_addr) != 1) return false;
    const uint32_t ip = ntohl(out.sin_addr.s_addr);
    return (ip >> 24) > 0 && (ip >> 24) < 224;
}

bool ready(int fd, bool writing, int seconds) {
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(fd, &fds);
    timeval timeout{seconds, 0};
    return select(fd + 1, writing ? nullptr : &fds, writing ? &fds : nullptr,
                  nullptr, &timeout) > 0;
}

bool ready_or_cancel(int fd, bool writing, const std::atomic_bool &cancel, int seconds) {
    for (int i = 0; i < seconds && !cancel; ++i)
        if (ready(fd, writing, 1)) return true;
    return false;
}

struct HttpReply {
    int status = 0;
    std::string headers;
    std::string body;
    std::string error;
};

bool decode_chunked(const std::string &wire, std::string &body, size_t limit) {
    size_t pos = 0;
    while (pos < wire.size()) {
        const size_t line = wire.find("\r\n", pos);
        if (line == std::string::npos || line - pos > 16) return false;
        const std::string size_text = wire.substr(pos, line - pos);
        char *end = nullptr;
        const unsigned long size = std::strtoul(size_text.c_str(), &end, 16);
        if (end == size_text.c_str() || (*end && *end != ';') ||
            body.size() > limit || size > limit - body.size())
            return false;
        pos = line + 2;
        if (!size) return true;
        if (size > wire.size() - pos || wire.size() - pos - size < 2 ||
            wire.compare(pos + size, 2, "\r\n") != 0) return false;
        body.append(wire, pos, size);
        pos += size + 2;
    }
    return false;
}

HttpReply request(const std::string &address, const std::string &token,
                  const std::string &path, const std::string &post = {},
                  const std::string &range = {}, const char *accept = "application/json",
                  const std::atomic_bool *cancel = nullptr, size_t limit = kMaxResponse) {
    HttpReply result;
    sockaddr_in target{};
    if (!endpoint(address, target) || path.empty() || path[0] != '/' ||
        path.find('\r') != std::string::npos || path.find('\n') != std::string::npos) {
        result.error = "Enter a server IPv4 address and port.";
        return result;
    }
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { result.error = "Could not open a network socket."; return result; }
    const int old_flags = fcntl(fd, F_GETFL, 0);
    if (old_flags < 0 || fcntl(fd, F_SETFL, old_flags | O_NONBLOCK) < 0) {
        result.error = "Could not configure the network socket.";
        close(fd);
        return result;
    }
    const int connected = connect(fd, reinterpret_cast<sockaddr *>(&target), sizeof(target));
    if (connected < 0 && errno != EINPROGRESS) {
        result.error = "Could not connect to Tater Tube Server.";
        close(fd);
        return result;
    }
    if (connected < 0) {
        int error = 0;
        socklen_t length = sizeof(error);
        if (!ready(fd, true, 5) || getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) < 0 || error) {
            result.error = "Tater Tube Server did not respond.";
            close(fd);
            return result;
        }
    }
    std::string header = (post.empty() ? "GET " : "POST ") + path + " HTTP/1.1\r\nHost: " + address +
        "\r\nUser-Agent: Tater-Tube-Retro-Switch/0.1\r\nAccept: " + accept +
        "\r\nConnection: close\r\n";
    if (!token.empty()) header += "Authorization: Bearer " + token + "\r\n";
    if (!range.empty()) header += "Range: " + range + "\r\n";
    if (!post.empty()) header += "Content-Type: application/json\r\nContent-Length: " +
        std::to_string(post.size()) + "\r\n";
    header += "\r\n" + post;
    size_t sent = 0;
    while (sent < header.size()) {
        if (!ready(fd, true, 5)) break;
        const ssize_t amount = send(fd, header.data() + sent, header.size() - sent, 0);
        if (amount > 0) sent += static_cast<size_t>(amount);
        else if (amount == 0 || (errno != EAGAIN && errno != EINTR)) break;
    }
    if (sent != header.size()) {
        result.error = "Could not send the server request.";
        close(fd);
        return result;
    }
    std::string wire;
    char buffer[8192];
    for (;;) {
        if (cancel && *cancel) { result.error = "Stream preparation canceled."; break; }
        const bool public_list = path.rfind("/api/v1/player/public-access/", 0) == 0;
        const int timeout = path == "/api/tater/usenet/play" ? 310 :
                            public_list ? 45 : (range.empty() ? 8 : 30);
        const bool input_ready = cancel ? ready_or_cancel(fd, false, *cancel, timeout) :
                                          ready(fd, false, timeout);
        if (!input_ready) {
            result.error = cancel && *cancel ? "Stream preparation canceled." :
                         "Server response timed out.";
            break;
        }
        const ssize_t amount = recv(fd, buffer, sizeof(buffer), 0);
        if (amount == 0) break;
        if (amount < 0) {
            if (errno == EAGAIN || errno == EINTR) continue;
            result.error = "The server connection was interrupted.";
            break;
        }
        if (wire.size() + static_cast<size_t>(amount) > limit + 8192) {
            result.error = "The server response is too large for the Switch client.";
            break;
        }
        wire.append(buffer, static_cast<size_t>(amount));
    }
    close(fd);
    if (!result.error.empty()) return result;
    const size_t split = wire.find("\r\n\r\n");
    if (split == std::string::npos || split > 8192 ||
        std::sscanf(wire.c_str(), "HTTP/%*u.%*u %d", &result.status) != 1) {
        result.error = "The server sent an invalid HTTP response.";
        return result;
    }
    const std::string headers = wire.substr(0, split);
    result.headers = headers;
    const std::string payload = wire.substr(split + 4);
    std::string lowercase = headers;
    for (char &c : lowercase) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lowercase.find("transfer-encoding: chunked") != std::string::npos) {
        if (!decode_chunked(payload, result.body, limit)) result.error = "The server sent an incomplete response.";
    } else {
        result.body = payload;
        if (result.body.size() > limit) result.error = "The server response is too large for the Switch client.";
        const size_t length = lowercase.find("content-length:");
        if (length != std::string::npos) {
            const char *number = lowercase.c_str() + length + 15;
            const unsigned long expected = std::strtoul(number, nullptr, 10);
            if (expected != result.body.size()) result.error = "The server sent an incomplete list.";
        }
    }
    if (result.status < 200 || result.status >= 300)
        result.error = result.status == 401 ? "Pairing expired. Pair this Switch again."
                    : result.status == 404 ? "This server does not offer this section."
                    : "Server request failed (HTTP " + std::to_string(result.status) + ").";
    return result;
}

std::string header_value(const HttpReply &reply, const char *name) {
    std::string target(name);
    for (char &c : target) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    size_t line = reply.headers.find("\r\n");
    while (line != std::string::npos && line + 2 < reply.headers.size()) {
        const size_t start = line + 2;
        line = reply.headers.find("\r\n", start);
        const std::string field = reply.headers.substr(start, line == std::string::npos
            ? std::string::npos : line - start);
        const size_t colon = field.find(':');
        if (colon == std::string::npos) continue;
        std::string key = field.substr(0, colon);
        for (char &c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (key == target) {
            size_t value = colon + 1;
            while (value < field.size() && field[value] == ' ') ++value;
            return field.substr(value);
        }
    }
    return {};
}

void append_utf8(std::string &out, uint32_t codepoint) {
    if (codepoint < 0x80) out += static_cast<char>(codepoint);
    else if (codepoint < 0x800) {
        out += static_cast<char>(0xc0 | (codepoint >> 6));
        out += static_cast<char>(0x80 | (codepoint & 0x3f));
    } else {
        out += static_cast<char>(0xe0 | (codepoint >> 12));
        out += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f));
        out += static_cast<char>(0x80 | (codepoint & 0x3f));
    }
}

struct Json {
    std::string source;
    std::vector<jsmntok_t> tokens = std::vector<jsmntok_t>(8192);
    int count = 0;
    explicit Json(std::string input) : source(std::move(input)) {
        for (;;) {
            jsmn_parser parser;
            jsmn_init(&parser);
            count = jsmn_parse(&parser, source.data(), source.size(), tokens.data(), tokens.size());
            if (count != JSMN_ERROR_NOMEM || tokens.size() >= 131072) break;
            tokens.resize(tokens.size() * 2);
        }
    }
    int after(int index) const {
        if (index < 0 || index >= count) return count;
        const int end = tokens[index].end;
        ++index;
        while (index < count && tokens[index].start < end) ++index;
        return index;
    }
    std::string text(int index) const {
        if (index < 0 || index >= count) return {};
        const auto &token = tokens[index];
        std::string raw = source.substr(token.start, token.end - token.start);
        if (token.type != JSMN_STRING || raw.find('\\') == std::string::npos) return raw;
        std::string out;
        for (size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] != '\\') { out += raw[i]; continue; }
            if (++i >= raw.size()) break;
            switch (raw[i]) {
            case 'n': out += '\n'; break;
            case 't': out += '\t'; break;
            case 'r': out += '\r'; break;
            case 'u': {
                if (i + 4 >= raw.size()) break;
                const std::string hex = raw.substr(i + 1, 4);
                char *end = nullptr;
                const unsigned long code = std::strtoul(hex.c_str(), &end, 16);
                if (end == hex.c_str() + 4) append_utf8(out, code);
                i += 4;
                break;
            }
            default: out += raw[i]; break;
            }
        }
        return out;
    }
    int field(int object, const char *name) const {
        if (object < 0 || object >= count || tokens[object].type != JSMN_OBJECT) return -1;
        for (int key = object + 1; key < count && tokens[key].start < tokens[object].end;) {
            const int value = key + 1;
            if (value >= count) break;
            if (text(key) == name) return value;
            key = after(value);
        }
        return -1;
    }
    std::string value(int object, const char *name) const { return text(field(object, name)); }
};

std::string json_quote(const std::string &value) {
    static const char hex[] = "0123456789abcdef";
    std::string result = "\"";
    for (unsigned char c : value) {
        if (c == '"' || c == '\\') { result += '\\'; result += static_cast<char>(c); }
        else if (c < 32) {
            result += "\\u00";
            result += hex[c >> 4]; result += hex[c & 15];
        } else result += static_cast<char>(c);
    }
    return result + '"';
}

void append_categories(const Json &json, int array, std::vector<Entry> &entries, int depth) {
    if (array < 0 || array >= json.count || json.tokens[array].type != JSMN_ARRAY || depth > 5) return;
    for (int item = array + 1; item < json.count && json.tokens[item].start < json.tokens[array].end;
         item = json.after(item)) {
        Entry entry;
        entry.title = json.value(item, "title");
        entry.detail = json.value(item, "detail");
        if (entry.detail.empty()) entry.detail = json.value(item, "description");
        const std::string id = json.value(item, "id");
        const std::string type = json.value(item, "type");
        append_categories(json, json.field(item, "children"), entry.children, depth + 1);
        if (!entry.children.empty()) {
            if (entry.title.empty()) entries.insert(entries.end(), entry.children.begin(), entry.children.end());
            else entries.push_back(std::move(entry));
        } else if (!entry.title.empty() && type == "search") {
            entry.array = "stream_search";
            entries.push_back(std::move(entry));
        } else if (!entry.title.empty() && !id.empty()) {
            if (type == "discover") {
                entry.path = "/api/tater/usenet/discover?catalog=" + encode_query(id);
                entry.array = "items";
            } else if (type == "trending") {
                entry.path = "/api/tater/usenet/trending?category=" +
                    encode_query(json.value(item, "category")) + "&period=" +
                    encode_query(json.value(item, "time"));
                entry.array = "items";
            } else if (id == "tube-tv") {
                entry.path = "/api/tater/tv/lineup?summary=1";
                entry.array = "channels";
            } else {
                entry.path = "/api/tater/usenet/items?category_id=" + encode_query(id) + "&xbox_browse=1";
                entry.array = "items";
            }
            entries.push_back(std::move(entry));
        }
    }
}

bool safe_public_id(const std::string &id) {
    if (id.empty() || id.size() > 128) return false;
    return id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == std::string::npos;
}

void append_items(const Json &json, int array, const std::string &kind,
                  const std::string &path, std::vector<Entry> &entries) {
    if (array < 0 || array >= json.count || json.tokens[array].type != JSMN_ARRAY) return;
    for (int item = array + 1; item < json.count && json.tokens[item].start < json.tokens[array].end;
         item = json.after(item)) {
        Entry entry;
        entry.title = json.value(item, "title");
        if (entry.title.empty()) entry.title = json.value(item, "name");
        if (entry.title.empty()) continue;
        entry.detail = json.value(item, "detail");
        if (entry.detail.empty()) entry.detail = json.value(item, "description");
        if (entry.detail.empty()) entry.detail = json.value(item, "artist");
        if (entry.detail.empty()) entry.detail = json.value(item, "genre");
        entry.stream_url = json.value(item, "streamUrl");
        entry.album = json.value(item, "album");
        entry.duration_seconds = static_cast<unsigned>(std::strtoul(
            json.value(item, "durationSeconds").c_str(), nullptr, 10));
        entry.art_url = json.value(item, "poster");
        if (entry.art_url.empty()) entry.art_url = json.value(item, "logoUrl");
        const std::string category = json.value(item, "categoryId");
        const std::string folder_path = json.value(item, "path");
		entry.category_id = category;
		entry.media_path = folder_path;
		entry.media_type = json.value(item, "mediaType");
        entry.nzb_url = json.value(item, "nzbUrl");
        entry.playstate_id = json.value(item, "playStateId");
		entry.source_index = std::atoi(json.value(item, "sourceIndex").c_str());
        if (json.value(item, "type") == "discovery") {
            const std::string query = json.value(item, "searchQuery");
            entry.path = "/api/tater/usenet/search?q=" + encode_query(query.empty() ? entry.title : query);
            entry.array = "items";
        }
        // Lightweight Xbox/Switch browse rows omit "type" but retain mediaType.
        // Shows and seasons are still folders, not playable video rows.
        const std::string media_type = json.value(item, "mediaType");
        const bool local_folder = json.value(item, "type") == "localFolder" ||
            media_type == "show" || media_type == "season";
        if (entry.path.empty() && local_folder &&
            !category.empty() && !folder_path.empty() && entry.stream_url.empty()) {
            const std::string full_category = category.compare(0, 6, "local:") == 0
                ? category : "local:" + category;
            entry.path = "/api/tater/usenet/items?category_id=" + encode_query(full_category) +
                "&source=" + json.value(item, "sourceIndex") + "&path=" + encode_query(folder_path) +
                "&xbox_browse=1";
            entry.array = "items";
        }
        if (kind == "playlists") {
            const std::string id = json.value(item, "id");
            if (!safe_public_id(id)) continue;
            entry.path = "/api/v1/player/public-access/" + id + "/items";
            entry.array = "public_items";
            entry.detail = "Browse this Public Access playlist.";
        } else if (kind == "public_items") {
            const std::string id = json.value(item, "id");
            const std::string prefix = "/api/v1/player/public-access/";
            if (path.rfind(prefix, 0) != 0 || path.size() < prefix.size() + 7 ||
                path.substr(path.size() - 6) != "/items" || !safe_public_id(id)) continue;
            const std::string playlist = path.substr(prefix.size(), path.size() - prefix.size() - 6);
            if (!safe_public_id(playlist)) continue;
            entry.stream_url = prefix + playlist + "/" + id + "/stream?quality=480";
            entry.detail = "Watch from Public Access.";
        } else if (kind == "channels") {
            const std::string number = json.value(item, "number");
            if (!number.empty()) entry.title = number + "  " + entry.title;
            const int now = json.field(item, "now");
            if (entry.detail.empty()) entry.detail = json.value(now, "title");
        } else if (kind == "libraries") {
            const std::string id = json.value(item, "categoryId");
            if (!id.empty()) {
                entry.path = "/api/tater/music/albums?category_id=" + encode_query(id);
                entry.array = "albums";
            }
        } else if (kind == "albums") {
            const std::string key = json.value(item, "key");
            if (!key.empty()) {
                entry.path = "/api/tater/music/tracks?album_id=" + encode_query(key);
                entry.array = "tracks";
            }
        } else if (kind == "tracks") {
            // Music items also carry their local-library path. It identifies
            // the stream source; selecting a track must play, not browse it.
            entry.path.clear();
            entry.array.clear();
        } else if (kind == "games") {
            entry.game_id = json.value(item, "id");
            entry.system = json.value(item, "system");
            const std::string art = json.value(item, "art");
            const size_t separator = art.find('-');
            if (entry.art_url.empty() && separator != std::string::npos && separator >= 12 &&
                art.substr(0, separator).find_first_not_of("0123456789abcdefABCDEF") == std::string::npos)
                entry.art_url = "/api/v1/player/games/files/" + art.substr(0, separator);
            if (entry.system != "switch") {
                const auto &systems = rom_systems();
                const auto system = std::find_if(systems.begin(), systems.end(), [&](const RomSystem &candidate) {
                    return entry.system == candidate.id;
                });
                if (system == systems.end()) continue;
                const int files = json.field(item, "files");
                if (files < 0 || json.tokens[files].type != JSMN_ARRAY) continue;
                for (int file = files + 1; file < json.count && json.tokens[file].start < json.tokens[files].end;
                     file = json.after(file)) {
                    Entry candidate = entry;
                    candidate.file_id = json.value(file, "id");
                    candidate.file_name = json.value(file, "name");
                    candidate.file_version = json.value(file, "version");
                    candidate.file_size = std::strtoull(json.value(file, "size").c_str(), nullptr, 10);
                    if (rom_file_path(candidate).empty()) continue;
                    entry = std::move(candidate);
                    break;
                }
                if (entry.file_id.empty()) continue;
                entry.installed = rom_installed(entry);
                entry.status_known = true;
                entry.detail = entry.installed ? "Play in RetroArch" : "Download & Play in RetroArch";
                entries.push_back(std::move(entry));
                if (entries.size() >= 500) break;
                continue;
            }
            const int summary = json.field(item, "switchInstall");
            const int packages = json.field(summary, "packages");
            if (packages < 0 || json.tokens[packages].type != JSMN_ARRAY) continue;
            const std::string app_text = json.value(summary, "applicationId");
            entry.application_id = std::strtoull(app_text.c_str(), nullptr, 10);
            if (!entry.application_id) continue;
            for (int package = packages + 1; package < json.count &&
                 json.tokens[package].start < json.tokens[packages].end;
                 package = json.after(package)) {
                const std::string role = json.value(package, "role");
                const std::string id_text = json.value(package, "titleId");
                const std::string version_text = json.value(package, "titleVersion");
                const uint64_t title_id = std::strtoull(id_text.c_str(), nullptr, 10);
                const uint32_t version = uint32_t(std::strtoul(version_text.c_str(), nullptr, 10));
                if (!title_id || (role != "base" && role != "update" && role != "dlc")) continue;
                if (role == "base") {
                    const int file = json.field(package, "file");
                    entry.file_id = json.value(file, "id");
                    entry.file_name = json.value(file, "name");
                    entry.file_version = json.value(file, "version");
                    entry.file_size = std::strtoull(json.value(file, "size").c_str(), nullptr, 10);
                } else entry.companions.push_back({role, title_id, version});
            }
            if (entry.file_id.empty() || entry.file_name.empty() || !entry.file_size) continue;
            entry.detail = "Checking installed game content";
        }
        entries.push_back(std::move(entry));
        if (entries.size() >= 500) break;
    }
}

} // namespace

bool post_event(const std::string &address, const std::string &token,
                const std::string &route, const std::string &body) {
    if (token.empty() || body.empty()) return false;
    const HttpReply reply = request(address, token, route, body);
    return reply.error.empty() && reply.status >= 200 && reply.status < 300;
}

bool valid_address(const std::string &address) {
    sockaddr_in target{};
    return endpoint(address, target);
}

bool valid_token(const std::string &token) {
    if (token.size() != 64) return false;
    for (char c : token)
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
    return true;
}

std::string encode_query(const std::string &value) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : value) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += static_cast<char>(c);
        else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
    }
    return out;
}

std::string media_playback_url(const std::string &address, const std::string &token,
                               const std::string &stream_url, unsigned start_seconds) {
    if (!valid_address(address) || !valid_token(token) || stream_url.empty() ||
        stream_url.find_first_of("\r\n#") != std::string::npos) return {};
    const std::string origin = "http://" + address;
    std::string path = stream_url;
    if (path.compare(0, 7, "http://") == 0) {
        if (path.compare(0, origin.size(), origin) != 0 ||
            path.size() <= origin.size() || path[origin.size()] != '/') return {};
        path.erase(0, origin.size());
    }
    const bool local = path.compare(0, 24, "/api/tater/local/stream?") == 0;
    const bool channel = path.compare(0, 22, "/api/tater/tv/channel/") == 0 &&
                         path.find("/playlist.m3u8") != std::string::npos;
    const bool ota = path.rfind("/api/tater/ota/stream?channel=", 0) == 0;
    const bool public_access = path.rfind("/api/v1/player/public-access/", 0) == 0 &&
                               path.find("/stream?quality=480") != std::string::npos;
    const bool stream_file = path.rfind("/api/files/stream?path=", 0) == 0;
    if (!local && !channel && !ota && !public_access && !stream_file) return {};
    const size_t query_at = path.find('?');
    if (query_at == std::string::npos) return {};
    if (public_access) return origin + path + "&retro_output=switch-mpegts-v1";
    const size_t auth_at = path.find("player_token=", query_at + 1);
    if (auth_at != std::string::npos) {
        const size_t value_start = auth_at + sizeof("player_token=") - 1;
        const size_t value_end = path.find('&', value_start);
        if (path.substr(value_start, value_end - value_start) != token) return {};
    } else path += "&player_token=" + token;
    if (local) {
        path += "&transcode=1&profile=hdmi_720p&codec=h264";
        if (start_seconds) path += "&start=" + std::to_string(start_seconds);
    } else if (stream_file) {
        path += "&transcode=1&profile=hdmi_720p&codec=h264&retro_output=switch-mpegts-v1";
    } else if (ota) {
        path += "&retro_output=switch-mpegts-v1";
    } else if (channel) path += "&profile=hdmi_720p";
    return origin + path;
}

std::string music_playback_url(const std::string &address, const std::string &token,
                               const std::string &stream_url) {
    if (!valid_address(address) || !valid_token(token) || stream_url.empty() ||
        stream_url.find_first_of("\r\n#") != std::string::npos) return {};
    const std::string origin = "http://" + address;
    std::string path = stream_url;
    if (path.rfind("http://", 0) == 0) {
        if (path.compare(0, origin.size(), origin) != 0 || path.size() <= origin.size() ||
            path[origin.size()] != '/') return {};
        path.erase(0, origin.size());
    }
    if (path.rfind("/api/tater/local/stream?", 0) != 0) return {};
    const size_t auth = path.find("player_token=");
    if (auth != std::string::npos) {
        const size_t start = auth + sizeof("player_token=") - 1;
        const size_t end = path.find('&', start);
        if (path.substr(start, end - start) != token) return {};
    } else path += "&player_token=" + token;
    // Music is audio-only; the server's audio_sync profile streams stereo PCM.
    path += "&transcode=1&profile=audio_sync";
    return origin + path;
}

Result pair_server(const std::string &address, const std::string &pin, std::string &token) {
    if (!valid_address(address) || pin.size() != 6 ||
        pin.find_first_not_of("0123456789") != std::string::npos)
        return {false, "Enter the server IPv4 address, port, and six-digit code.", {}};
    HttpReply reply = request(address, {}, "/api/tater/players/pair",
                              "{\"pin\":\"" + pin + "\",\"name\":\"Tater Tube Retro Switch\"}");
    if (!reply.error.empty()) return {false, reply.error, {}};
    Json json(std::move(reply.body));
    const int data = json.field(0, "data");
    token = json.value(data >= 0 ? data : 0, "token");
    if (!valid_token(token)) { token.clear(); return {false, "Server did not return a valid player token.", {}}; }
    return {true, "Switch paired with Tater Tube Server.", {}};
}

Result fetch_catalog(const std::string &address, const std::string &token,
                     const std::string &path, const std::string &array) {
    if (!valid_token(token)) return {false, "Pair this Switch with the server first.", {}};
    HttpReply reply = request(address, token, path);
    if (array == "channels") {
        // Tube TV can briefly return 503 while its guide is being refreshed.
        // Keep this off the UI thread and retry only the idempotent lineup GET.
        for (int attempt = 0; attempt < 2 &&
             (reply.status == 500 || reply.status == 502 || reply.status == 503 ||
              reply.status == 504 || reply.error == "Server response timed out."); ++attempt) {
            usleep(500000u * (attempt + 1));
            reply = request(address, token, path);
        }
        if (!reply.error.empty()) {
            Json diagnostic(reply.body);
            const int error = diagnostic.field(0, "error");
            std::string message = diagnostic.value(error, "message");
            std::string details = diagnostic.value(error, "details");
            for (char &character : message) if (static_cast<unsigned char>(character) < 32) character = ' ';
            for (char &character : details) if (static_cast<unsigned char>(character) < 32) character = ' ';
            FILE *log = std::fopen("sdmc:/switch/tater-tube-retro/tube-tv.log", "ab");
            if (log) {
                std::fprintf(log, "status=%d message=%.160s details=%.240s client=%.100s\n",
                    reply.status, message.c_str(), details.c_str(), reply.error.c_str());
                std::fclose(log);
            }
        }
    }
    if (!reply.error.empty()) return {false, reply.error, {}};
    Json json(std::move(reply.body));
    if (json.count < 1 || json.tokens[0].type != JSMN_OBJECT)
        return {false, "The server sent invalid library data.", {}};
    const int data = json.field(0, "data");
    const bool filtered_categories = array == "local_categories" || array == "stream_categories";
    const int list = json.field(data >= 0 ? data : 0,
        filtered_categories ? "categories" : array == "public_items" ? "items" : array.c_str());
    if (list < 0 || json.tokens[list].type != JSMN_ARRAY)
        return {false, "The server sent an incomplete library.", {}};
    Result result;
    result.ok = true;
    if (array == "categories" || filtered_categories) {
        append_categories(json, list, result.entries, 0);
        if (filtered_categories) {
            const std::string wanted = array == "local_categories" ? "Local" : "Stream";
            result.entries.erase(std::remove_if(result.entries.begin(), result.entries.end(),
                [&](const Entry &entry) {
                    return entry.title != wanted &&
                        !(array == "local_categories" && entry.title == "Local media");
                }), result.entries.end());
            if (result.entries.size() == 1 && !result.entries[0].children.empty()) {
                auto children = std::move(result.entries[0].children);
                result.entries = std::move(children);
            }
        }
    } else append_items(json, list, array, path, result.entries);
    result.message = result.entries.empty() ? "No items in this section yet." : "Library loaded.";
    return result;
}

Result prepare_stream(const std::string &address, const std::string &token,
                      const Entry &item, const std::atomic_bool &cancel) {
    if (!valid_token(token) || item.nzb_url.empty() || item.nzb_url.size() > 2048 ||
        item.title.size() > 512)
        return {false, "This Stream result cannot be prepared.", {}};
    const std::string body = "{\"title\":" + json_quote(item.title) +
        ",\"nzb_url\":" + json_quote(item.nzb_url) + ",\"timeout\":300}";
    const HttpReply reply = request(address, token, "/api/tater/usenet/play", body,
                                    {}, "application/json", &cancel);
    if (!reply.error.empty()) return {false, reply.error, {}};
    Json json(reply.body);
    const int list = json.field(0, "streams");
    if (list < 0 || json.tokens[list].type != JSMN_ARRAY)
        return {false, "The server did not return playable Stream files.", {}};
    Result result;
    result.ok = true;
    const std::string playstate = json.value(0, "_tater_play_state_id");
    const std::string nzb = json.value(0, "_tater_nzb_url");
    for (int node = list + 1; node < json.count && json.tokens[node].start < json.tokens[list].end;
         node = json.after(node)) {
        Entry file;
        file.stream_url = json.value(node, "url");
        if (media_playback_url(address, token, file.stream_url).empty()) continue;
        file.title = json.value(node, "title");
        if (file.title.empty()) file.title = item.title;
        file.detail = "Play this Stream file";
        file.media_type = item.media_type.empty() ? "movie" : item.media_type;
        file.art_url = item.art_url;
        file.nzb_url = nzb;
        file.playstate_id = playstate;
        result.entries.push_back(std::move(file));
        if (result.entries.size() >= 100) break;
    }
    if (result.entries.empty())
        return {false, "The server did not return a Switch-playable Stream file.", {}};
    result.message = result.entries.size() == 1 ? "Stream ready. Select the file to play." :
                     "Stream ready. Choose a file to play.";
    return result;
}

TaterLinkStatus tater_link_status(const std::string &address, const std::string &token) {
    if (!valid_address(address) || !valid_token(token)) return {};
    const HttpReply reply = request(address, token,
        "/api/tater/recommendations?profile_id=household&retro=1");
    if (!reply.error.empty()) return {};
    const Json json(reply.body);
    const int data = json.field(0, "data");
    const std::string linked = json.value(data, "tater_link");
    return linked == "true" || linked == "false" ?
        TaterLinkStatus{true, linked == "true"} : TaterLinkStatus{};
}

bool tater_linked(const std::string &address, const std::string &token) {
    return tater_link_status(address, token).linked;
}

namespace {
bool safe_pick_id(const std::string &id) {
    if (id.size() > 64) return false;
    for (unsigned char c : id)
        if (!std::isalnum(c) && c != '-') return false;
    return true;
}

std::vector<unsigned char> decode_base64(const std::string &encoded) {
    if (encoded.empty() || encoded.size() > 100000) return {};
    std::vector<unsigned char> bytes;
    bytes.reserve(encoded.size() * 3 / 4);
    unsigned value = 0, bits = 0;
    for (unsigned char c : encoded) {
        if (c == '=') break;
        unsigned digit;
        if (c >= 'A' && c <= 'Z') digit = c - 'A';
        else if (c >= 'a' && c <= 'z') digit = c - 'a' + 26;
        else if (c >= '0' && c <= '9') digit = c - '0' + 52;
        else if (c == '+') digit = 62;
        else if (c == '/') digit = 63;
        else return {};
        value = (value << 6) | digit;
        bits += 6;
        if (bits >= 8) { bits -= 8; bytes.push_back(static_cast<unsigned char>(value >> bits)); }
    }
    return bytes;
}
}

PicksResult fetch_picks(const std::string &address, const std::string &token) {
    PicksResult result;
    if (!valid_token(token)) { result.message = "Pair this Switch with the server first."; return result; }
    const HttpReply reply = request(address, token,
        "/api/tater/recommendations?profile_id=household&retro=1&xbox_systems=switch,nes,snes,gb,gbc,gba,sms,gamegear,atari2600");
    if (!reply.error.empty()) { result.message = reply.error; return result; }
    const Json json(reply.body);
    const int data = json.field(0, "data");
    result.linked = json.value(data, "tater_link") == "true";
    if (!result.linked) { result.message = "Tater is not linked to this server."; return result; }
    result.batch_id = json.value(json.field(data, "batch"), "id");
    const int watch = json.field(data, "items");
    if (watch >= 0 && json.tokens[watch].type == JSMN_ARRAY) {
        for (int item = watch + 1; item < json.count && json.tokens[item].start < json.tokens[watch].end;
             item = json.after(item)) {
            const int launch = json.field(item, "launch");
            Entry entry;
            entry.title = json.value(item, "title");
            entry.detail = json.value(item, "reason");
            entry.pick_id = json.value(item, "id");
            entry.stream_url = json.value(launch, "streamUrl");
            entry.art_url = json.value(launch, "poster");
            if (entry.art_url.empty()) entry.art_url = json.value(launch, "logoUrl");
            if (entry.title.empty() || entry.stream_url.empty() || !safe_pick_id(entry.pick_id)) continue;
            if (result.watch_id.empty()) result.watch_id = entry.pick_id;
            result.entries.push_back(std::move(entry));
        }
    }
    const int games = json.field(data, "game_picks");
    if (games >= 0 && json.tokens[games].type == JSMN_ARRAY) {
        std::vector<std::pair<std::string, std::string>> wanted;
        std::vector<std::string> systems;
        for (int item = games + 1; item < json.count && json.tokens[item].start < json.tokens[games].end;
             item = json.after(item)) {
            const int game = json.field(item, "game");
            const std::string system = json.value(game, "system");
            const std::string id = json.value(game, "id");
            if (!safe_pick_id(id) || id.empty()) continue;
            if (system != "switch" && std::none_of(rom_systems().begin(), rom_systems().end(),
                [&](const RomSystem &candidate) { return system == candidate.id; })) continue;
            wanted.emplace_back(id, json.value(item, "reason"));
            if (std::find(systems.begin(), systems.end(), system) == systems.end())
                systems.push_back(system);
        }
        // Resolve the recommendation to the same installable row Game Center uses.
        for (const auto &system : systems) {
            const Result catalog = fetch_catalog(address, token,
                "/api/v1/player/games/catalog?system=" + system + "&xbox_browse=1" +
                (system == "switch" ? "&switch_base=1" : ""), "games");
            if (!catalog.ok) continue;
            for (const auto &candidate : catalog.entries) {
                const auto found = std::find_if(wanted.begin(), wanted.end(), [&](const auto &pick) {
                    return pick.first == candidate.game_id;
                });
                if (found == wanted.end()) continue;
                Entry entry = candidate;
                entry.pick_game = true;
                entry.pick_id = found->first;
                entry.detail = found->second;
                result.entries.push_back(std::move(entry));
            }
        }
        std::stable_sort(result.entries.begin(), result.entries.end(), [&](const Entry &a, const Entry &b) {
            if (a.pick_game != b.pick_game) return !a.pick_game;
            if (!a.pick_game) return false;
            const auto left = std::find_if(wanted.begin(), wanted.end(), [&](const auto &p) { return p.first == a.pick_id; });
            const auto right = std::find_if(wanted.begin(), wanted.end(), [&](const auto &p) { return p.first == b.pick_id; });
            return left < right;
        });
        for (const auto &entry : result.entries)
            if (entry.pick_game) { result.game_id = entry.pick_id; break; }
    }
    result.ok = true;
    result.message = result.entries.empty() ? "No picks are available yet." : "Tater's Picks loaded.";
    return result;
}

PickArtResult fetch_pick_art(const std::string &address, const std::string &token,
                            const std::string &batch_id, const std::string &watch_id,
                            const std::string &game_id) {
    PickArtResult result;
    if (!valid_token(token) || !safe_pick_id(batch_id) || !safe_pick_id(watch_id) ||
        !safe_pick_id(game_id) || (watch_id.empty() && game_id.empty())) return result;
    const std::string body = "{\"profile_id\":\"household\",\"batch_id\":\"" + batch_id +
        "\",\"watch_ids\":[" + (watch_id.empty() ? "" : "\"" + watch_id + "\"") +
        "],\"game_ids\":[" + (game_id.empty() ? "" : "\"" + game_id + "\"") +
        "],\"warm\":false}";
    const HttpReply reply = request(address, token, "/api/tater/retro/pick-art", body);
    if (!reply.error.empty()) return result;
    const Json json(reply.body);
    const int data = json.field(0, "data");
    result.pending = json.value(data, "pending") == "true";
    result.watch = decode_base64(json.value(data, "watch"));
    result.play = decode_base64(json.value(data, "play"));
    return result;
}

std::vector<unsigned char> fetch_picks_voice(const std::string &address, const std::string &token,
                                             const std::string &batch_id, const std::string &watch_id,
                                             const std::string &game_id,
                                             const std::atomic_bool &cancel,
                                             std::string *failure) {
    if (failure) failure->clear();
    if (!valid_token(token) || !safe_pick_id(batch_id) || !safe_pick_id(watch_id) ||
        !safe_pick_id(game_id) || (watch_id.empty() && game_id.empty())) {
        if (failure) *failure = "Picks have no voice briefing";
        return {};
    }
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    const int hour = localtime_r(&now, &local) ? local.tm_hour : 12;
    const std::string body = "{\"profile_id\":\"household\",\"briefing_kind\":\"watch_play\"," 
        "\"batch_id\":\"" + batch_id + "\",\"recommendation_id\":\"" + watch_id +
        "\",\"game_id\":\"" + game_id + "\",\"local_hour\":" + std::to_string(hour) + "}";
    HttpReply reply = request(address, token, "/api/tater/tts/requests", body,
                              {}, "application/json", &cancel);
    if (!reply.error.empty()) {
        if (failure && !cancel) *failure = reply.error;
        return {};
    }
    const Json created(reply.body);
    const std::string id = created.value(created.field(0, "data"), "id");
    if (id.empty() || !safe_pick_id(id)) {
        if (failure) *failure = "Server did not create the voice briefing";
        return {};
    }
    for (int attempt = 0; attempt < 240 && !cancel; ++attempt) {
        reply = request(address, token, "/api/tater/tts/requests/" + id,
                        {}, {}, "application/json", &cancel);
        if (!reply.error.empty()) {
            if (failure && !cancel) *failure = reply.error;
            return {};
        }
        const Json status(reply.body);
        const std::string state = status.value(status.field(0, "data"), "status");
        if (state == "ready") {
            reply = request(address, token, "/api/tater/tts/requests/" + id + "/audio",
                            {}, {}, "audio/wav", &cancel, kMaxVoiceResponse);
            if (!reply.error.empty() || reply.body.empty()) {
                if (failure && !cancel) *failure = reply.error.empty() ?
                    "Server sent empty voice audio" : reply.error;
                return {};
            }
            return {reply.body.begin(), reply.body.end()};
        }
        if (state != "pending" && state != "processing") {
            if (failure) *failure = "Tater could not finish the voice briefing";
            return {};
        }
        usleep(250000);
    }
    if (failure && !cancel) *failure = "Tater's voice timed out";
    return {};
}

std::vector<unsigned char> fetch_artwork(const std::string &address, const std::string &token,
                                         const std::string &url) {
    auto log_result = [&url](const char *result, int status, size_t bytes) {
        FILE *log = std::fopen("sdmc:/switch/tater-tube-retro/artwork-debug.log", "ab");
        if (!log) return;
        const char *source = url.rfind("/api/", 0) == 0 ? "local" :
                             url.rfind("http://", 0) == 0 ? "http" :
                             url.rfind("https://", 0) == 0 ? "https" : "other";
        std::fprintf(log, "source=%s result=%s status=%d bytes=%zu\n", source, result, status, bytes);
        std::fclose(log);
    };
    if (!valid_address(address) || !valid_token(token) || url.empty() || url.size() > 2048 ||
        url.find_first_of("\r\n#") != std::string::npos) {
        log_result("invalid", 0, 0);
        return {};
    }
    std::string path = url;
    const std::string origin = "http://" + address;
    if (path.rfind("http://", 0) == 0) {
        if (path.compare(0, origin.size(), origin) != 0 || path.size() <= origin.size() ||
            path[origin.size()] != '/') {
            log_result("wrong-origin", 0, 0);
            return {};
        }
        path.erase(0, origin.size());
    }
    if (path.rfind("/api/", 0) != 0) {
        log_result("unsupported-url", 0, 0);
        return {};
    }
    const HttpReply reply = request(address, token, path, {}, {}, "image/png,image/jpeg,*/*");
    log_result(reply.error.empty() ? "response" : "http-error", reply.status, reply.body.size());
    if (!reply.error.empty() || reply.body.empty() || reply.body.size() > 3 * 1024 * 1024) return {};
    return {reply.body.begin(), reply.body.end()};
}

BundleResult fetch_switch_bundle(const std::string &address, const std::string &token,
                                 const Entry &selected) {
    BundleResult result;
    if (!valid_token(token) || selected.file_id.empty() || selected.file_id.size() > 128)
        return {false, "Invalid Switch package selection.", 0, {}};
    for (unsigned char c : selected.file_id)
        if (!std::isalnum(c) && c != '-' && c != '_')
            return {false, "Invalid Switch package ID.", 0, {}};
    HttpReply reply = request(address, token,
        "/api/v1/player/games/switch/bundles/" + selected.file_id);
    if (!reply.error.empty()) return {false, reply.error, 0, {}};
    Json json(std::move(reply.body));
    const int data = json.field(0, "data");
    const int packages = json.field(data, "packages");
    if (packages < 0 || json.tokens[packages].type != JSMN_ARRAY)
        return {false, "Server sent an invalid Switch install set.", 0, {}};
    const std::string app_text = json.value(data, "applicationId");
    char *end = nullptr;
    result.application_id = std::strtoull(app_text.c_str(), &end, 10);
    if (!result.application_id || !end || *end)
        return {false, "Server omitted the Switch application ID.", 0, {}};
    for (int item = packages + 1; item < json.count &&
         json.tokens[item].start < json.tokens[packages].end; item = json.after(item)) {
        if (result.packages.size() >= 256)
            return {false, "This install set has too many packages.", 0, {}};
        const int file = json.field(item, "file");
        SwitchPackage package;
        package.role = json.value(item, "role");
        package.entry.file_id = json.value(file, "id");
        package.entry.file_name = json.value(file, "name");
        package.entry.title = package.entry.file_name;
        package.entry.file_version = json.value(file, "version");
        package.entry.file_size = std::strtoull(json.value(file, "size").c_str(), nullptr, 10);
        const std::string id_text = json.value(item, "titleId");
        package.title_id = std::strtoull(id_text.c_str(), &end, 10);
        if (!end || *end || !package.title_id)
            return {false, "Server sent a package without a title ID.", 0, {}};
        const std::string version_text = json.value(item, "titleVersion");
        const unsigned long version = std::strtoul(version_text.c_str(), &end, 10);
        if (!end || *end || version > UINT32_MAX)
            return {false, "Server sent an invalid title version.", 0, {}};
        package.title_version = uint32_t(version);
        if (package.entry.file_id.empty() || package.entry.file_name.empty() ||
            !package.entry.file_size || package.entry.file_version.empty() ||
            (package.role != "base" && package.role != "update" && package.role != "dlc"))
            return {false, "Server sent an incomplete install set.", 0, {}};
        result.packages.push_back(std::move(package));
    }
    if (result.packages.empty() || result.packages.front().role != "base" ||
        result.packages.front().entry.file_id != selected.file_id ||
        result.packages.front().entry.file_version != selected.file_version ||
        result.packages.front().title_id != result.application_id)
        return {false, "Switch install set changed; reload Game Center.", 0, {}};
    result.ok = true;
    result.message = "Matching base, update and DLC packages found.";
    return result;
}

RangeResult read_package_range(const std::string &address, const std::string &token,
                               const Entry &package, uint64_t offset, size_t size) {
    if (!valid_token(token) || package.file_id.empty() || package.file_id.size() > 128 ||
        package.file_size == 0 || size == 0 || size > 512 * 1024 ||
        offset >= package.file_size || size > package.file_size - offset) {
        return {false, "Invalid Switch package range.", {}};
    }
    for (unsigned char c : package.file_id)
        if (!std::isalnum(c) && c != '-' && c != '_')
            return {false, "Invalid Switch package ID.", {}};
    const std::string range = "bytes=" + std::to_string(offset) + "-" +
                              std::to_string(offset + size - 1);
    HttpReply reply = request(address, token,
        "/api/v1/player/games/switch/files/" + package.file_id, {}, range);
    if (!reply.error.empty()) return {false, reply.error, {}};
    if (reply.status != 206 || reply.body.size() != size)
        return {false, "Server did not send the requested package block.", {}};
    unsigned long long first = 0, last = 0, total = 0;
    const std::string content_range = header_value(reply, "Content-Range");
    if (std::sscanf(content_range.c_str(), "bytes %llu-%llu/%llu", &first, &last, &total) != 3 ||
        first != offset || last != offset + size - 1 || total != package.file_size)
        return {false, "Switch package range did not match the catalog.", {}};
    if (!package.file_version.empty() && header_value(reply, "X-Game-Version") != package.file_version)
        return {false, "Switch package changed since the library loaded.", {}};
    RangeResult result;
    result.ok = true;
    result.bytes.assign(reply.body.begin(), reply.body.end());
    return result;
}

PackageInfo inspect_nsp(const std::string &address, const std::string &token,
                        const Entry &package) {
    std::string filename = package.file_name;
    for (char &c : filename) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (filename.size() < 5 || filename.compare(filename.size() - 4, 4, ".nsp") != 0)
        return {false, "This package is not an NSP.", 0, {}};
    auto first = read_package_range(address, token, package, 0, 16);
    if (!first.ok) return {false, first.message, 0, {}};
    const auto &head = first.bytes;
    if (std::memcmp(head.data(), "PFS0", 4) != 0) return {false, "NSP header is missing.", 0, {}};
    const auto u32 = [&head](size_t offset) -> uint32_t {
        return uint32_t(head[offset]) | uint32_t(head[offset + 1]) << 8 |
               uint32_t(head[offset + 2]) << 16 | uint32_t(head[offset + 3]) << 24;
    };
    const uint32_t files = u32(4), names = u32(8);
    const uint64_t table_size = 16ULL + uint64_t(files) * 24 + names;
    if (files == 0 || files > 4096 || names == 0 || table_size > 512 * 1024 ||
        table_size >= package.file_size)
        return {false, "NSP file table is invalid.", 0, {}};
    auto table = read_package_range(address, token, package, 0, static_cast<size_t>(table_size));
    if (!table.ok) return {false, table.message, 0, {}};
    const auto &bytes = table.bytes;
    const auto read32 = [&bytes](size_t offset) -> uint32_t {
        return uint32_t(bytes[offset]) | uint32_t(bytes[offset + 1]) << 8 |
               uint32_t(bytes[offset + 2]) << 16 | uint32_t(bytes[offset + 3]) << 24;
    };
    const auto read64 = [&read32](size_t offset) -> uint64_t {
        return uint64_t(read32(offset)) | uint64_t(read32(offset + 4)) << 32;
    };
    const size_t strings = 16 + size_t(files) * 24;
    bool has_meta = false;
    PackageInfo result;
    result.contents.reserve(files);
    for (uint32_t i = 0; i < files; ++i) {
        const size_t record = 16 + size_t(i) * 24;
        const uint64_t offset = read64(record), length = read64(record + 8);
        const uint32_t name_offset = read32(record + 16);
        if (offset > package.file_size - table_size ||
            length > package.file_size - table_size - offset || name_offset >= names)
            return {false, "NSP contains an invalid file entry.", 0, {}};
        const char *name = reinterpret_cast<const char *>(bytes.data() + strings + name_offset);
        const size_t remaining = names - name_offset;
        const void *end = std::memchr(name, 0, remaining);
        if (!end || name == end || std::strchr(name, '/') || std::strchr(name, '\\'))
            return {false, "NSP contains an invalid file name.", 0, {}};
        const std::string file_name(name);
        for (const auto &existing : result.contents)
            if (existing.name == file_name)
                return {false, "NSP contains duplicate file names.", 0, {}};
        if (file_name.size() >= 9 &&
            file_name.compare(file_name.size() - 9, 9, ".cnmt.nca") == 0)
            has_meta = has_meta || length > 0;
        result.contents.push_back({file_name, table_size + offset, length});
    }
    if (!has_meta) return {false, "NSP content metadata is missing.", 0, {}};
    auto spans = result.contents;
    std::sort(spans.begin(), spans.end(), [](const auto &a, const auto &b) {
        return a.offset < b.offset;
    });
    for (size_t i = 1; i < spans.size(); ++i)
        if (spans[i - 1].offset + spans[i - 1].size > spans[i].offset)
            return {false, "NSP contains overlapping files.", 0, {}};
    result.ok = true;
    result.message = "NSP file table is readable.";
    result.files = files;
    return result;
}

RangeResult read_nsp_file_range(const std::string &address, const std::string &token,
                               const Entry &package, const PackageInfo::File &file,
                               uint64_t offset, size_t size) {
    if (file.offset > package.file_size || file.size > package.file_size - file.offset ||
        size == 0 || offset >= file.size || size > file.size - offset)
        return {false, "Invalid NSP file range.", {}};
    return read_package_range(address, token, package, file.offset + offset, size);
}

const std::vector<RomSystem> &rom_systems() {
    static const std::vector<RomSystem> systems{
        {"nes", "Nintendo Entertainment System", "fceumm_libretro_libnx.nro", ".nes .fds .zip"},
        {"snes", "Super Nintendo", "bsnes_libretro_libnx.nro", ".sfc .smc .zip"},
        {"gb", "Game Boy", "mgba_libretro_libnx.nro", ".gb .zip"},
        {"gbc", "Game Boy Color", "mgba_libretro_libnx.nro", ".gbc .gb .zip"},
        {"gba", "Game Boy Advance", "mgba_libretro_libnx.nro", ".gba .zip"},
        {"sms", "Sega Master System", "gearsystem_libretro_libnx.nro", ".sms .zip"},
        {"gamegear", "Sega Game Gear", "gearsystem_libretro_libnx.nro", ".gg .zip"},
        {"atari2600", "Atari 2600", "stella_libretro_libnx.nro", ".a26 .bin .zip"},
    };
    return systems;
}

std::string rom_core_path(const Entry &entry) {
    for (const auto &system : rom_systems())
        if (entry.system == system.id)
            return std::string("sdmc:/retroarch/cores/") + system.core;
    return {};
}

std::string rom_file_path(const Entry &entry) {
    const auto &systems = rom_systems();
    const auto system = std::find_if(systems.begin(), systems.end(), [&](const RomSystem &candidate) {
        return entry.system == candidate.id;
    });
    if (system == systems.end() || entry.file_id.empty() || entry.file_id.size() > 100 ||
        entry.file_name.empty() || entry.file_version.size() > 100 || !entry.file_size ||
        entry.file_version.find_first_of("\r\n") != std::string::npos) return {};
    for (unsigned char c : entry.file_id)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_')) return {};
    const size_t dot = entry.file_name.rfind('.');
    if (dot == std::string::npos || dot + 1 == entry.file_name.size()) return {};
    std::string extension = entry.file_name.substr(dot);
    if (extension.size() > 6) return {};
    for (char &c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const std::string allowed = std::string(" ") + system->extensions + " ";
    if (allowed.find(" " + extension + " ") == std::string::npos) return {};
    return "sdmc:/switch/tater-tube-retro/roms/" + entry.system + "/" + entry.file_id + extension;
}

bool rom_installed(const Entry &entry) {
    const std::string path = rom_file_path(entry);
    if (path.empty()) return false;
    struct stat st{};
    if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode) ||
        uint64_t(st.st_size) != entry.file_size) return false;
    FILE *meta = std::fopen((path + ".version").c_str(), "rb");
    if (!meta) return false;
    char version[128]{};
    const bool ok = std::fgets(version, sizeof(version), meta) &&
        std::string(version) == entry.file_version + "\n";
    std::fclose(meta);
    if (ok) (void)record_managed_rom(path);
    return ok;
}

RomDownload download_rom(const std::string &address, const std::string &token,
                         const Entry &entry, const std::atomic_bool &cancel,
                         const std::function<void(uint64_t, uint64_t)> &progress) {
    const std::string path = rom_file_path(entry);
    if (!valid_token(token) || path.empty()) return {false, "Invalid ROM selection.", {}};
    if (rom_installed(entry)) return {true, "ROM already installed.", path};
    sockaddr_in target{};
    if (!endpoint(address, target)) return {false, "Server address is unavailable.", {}};
    const std::string directory = "sdmc:/switch/tater-tube-retro/roms/" + entry.system;
    mkdir("sdmc:/switch/tater-tube-retro", 0755);
    mkdir("sdmc:/switch/tater-tube-retro/roms", 0755);
    if (mkdir(directory.c_str(), 0755) != 0 && errno != EEXIST)
        return {false, "Could not create the ROM folder.", {}};
    const std::string part = path + ".part";
    std::remove(part.c_str());
    std::string space_error;
    if (!ensure_game_space(entry.file_size, path, 0, cancel,
        [&](const std::string &) { if (progress) progress(0, entry.file_size); },
        space_error)) return {false, space_error, {}};
    FILE *output = std::fopen(part.c_str(), "wb");
    if (!output) return {false, "Could not open a ROM file on the SD card.", {}};
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    std::string error;
    if (fd < 0) error = "Could not open a network socket.";
    if (error.empty()) {
        const int flags = fcntl(fd, F_GETFL, 0);
        if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
            error = "Could not configure the ROM socket.";
        else if (connect(fd, reinterpret_cast<sockaddr *>(&target), sizeof(target)) != 0) {
            if (errno != EINPROGRESS || !ready_or_cancel(fd, true, cancel, 10))
                error = "Could not connect to Tater Tube Server.";
            else {
                int socket_error = 0;
                socklen_t size = sizeof(socket_error);
                if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &size) != 0 || socket_error)
                    error = "Could not connect to Tater Tube Server.";
            }
        }
    }
    const std::string request_text = "GET /api/v1/player/games/files/" + entry.file_id +
        " HTTP/1.1\r\nHost: " + address + "\r\nAuthorization: Bearer " + token +
        "\r\nAccept: application/octet-stream\r\nConnection: close\r\n\r\n";
    size_t sent = 0;
    while (error.empty() && sent < request_text.size()) {
        if (!ready_or_cancel(fd, true, cancel, 15)) { error = cancel ? "ROM download canceled." : "ROM request timed out."; break; }
        const ssize_t n = send(fd, request_text.data() + sent, request_text.size() - sent, 0);
        if (n > 0) sent += size_t(n);
        else if (n != -1 || (errno != EINTR && errno != EAGAIN)) error = "ROM request failed.";
    }
    std::string headers;
    uint64_t received = 0;
    bool started = false;
    char block[32768];
    while (error.empty()) {
        if (cancel) { error = "ROM download canceled."; break; }
        if (!ready_or_cancel(fd, false, cancel, 30)) {
            error = cancel ? "ROM download canceled." : "ROM download timed out.";
            break;
        }
        const ssize_t n = recv(fd, block, sizeof(block), 0);
        if (n == 0) break;
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            error = "ROM download was interrupted.";
            break;
        }
        const char *data = block;
        size_t length = size_t(n);
        if (!started) {
            headers.append(block, length);
            const size_t end = headers.find("\r\n\r\n");
            if ((end == std::string::npos && headers.size() > 8192) || end > 8192) {
                error = "ROM response headers were too large.";
                break;
            }
            if (end == std::string::npos) continue;
            int status = 0;
            if (std::sscanf(headers.c_str(), "HTTP/%*u.%*u %d", &status) != 1 || status != 200) {
                error = "ROM download failed (HTTP " + std::to_string(status) + ").";
                break;
            }
            HttpReply reply;
            reply.headers = headers.substr(0, end);
            const std::string length_text = header_value(reply, "Content-Length");
            if (length_text.empty() || std::strtoull(length_text.c_str(), nullptr, 10) != entry.file_size ||
                header_value(reply, "X-Game-Version") != entry.file_version) {
                error = "ROM changed since the library loaded; reopen Game Center.";
                break;
            }
            data = headers.data() + end + 4;
            length = headers.size() - end - 4;
            started = true;
        }
        if (length > entry.file_size - received ||
            (length && std::fwrite(data, 1, length, output) != length)) {
            error = "ROM transfer was incomplete or the SD card is full.";
            break;
        }
        received += length;
        if (progress) progress(received, entry.file_size);
    }
    if (fd >= 0) close(fd);
    if (std::fclose(output) != 0 && error.empty()) error = "Could not finish the ROM file.";
    if (cancel && error.empty()) error = "ROM download canceled.";
    if (error.empty() && received != entry.file_size) error = "ROM transfer was incomplete.";
    if (!error.empty()) { std::remove(part.c_str()); return {false, error, {}}; }
    if (std::rename(part.c_str(), path.c_str()) != 0) {
        std::remove(part.c_str());
        return {false, "Could not save the downloaded ROM.", {}};
    }
    FILE *meta = std::fopen((path + ".version").c_str(), "wb");
    bool saved = false;
    if (meta) {
        saved = std::fprintf(meta, "%s\n", entry.file_version.c_str()) > 0;
        if (std::fclose(meta) != 0) saved = false;
    }
    if (!saved) {
        std::remove(path.c_str());
        std::remove((path + ".version").c_str());
        return {false, "Could not save the ROM install record.", {}};
    }
    const bool tracked = record_managed_rom(path);
    return {true, tracked ? "ROM downloaded." :
        "ROM downloaded; automatic cleanup tracking is unavailable.", path};
}

OfflineTransfer offline_download_media(const std::string &address, const std::string &token,
                                       const Entry &entry, const std::atomic_bool &cancel,
                                       const std::function<void(const std::string &, uint64_t, uint64_t)> &progress) {
    if (!valid_address(address) || !valid_token(token) ||
        entry.category_id.compare(0, 6, "local:") != 0 || entry.media_path.empty() ||
        (entry.media_type != "movie" && entry.media_type != "episode"))
        return {false, "This video cannot be synced for offline playback.", 0};
    auto escape = [](const std::string &source) {
        std::string out;
        for (unsigned char c : source) {
            if (c == '\\' || c == '"') { out += '\\'; out += char(c); }
            else if (c < 32) {
                char code[8];
                std::snprintf(code, sizeof(code), "\\u%04x", c);
                out += code;
            } else out += char(c);
        }
        return out;
    };
    const std::string body = "{\"categoryId\":\"" + escape(entry.category_id) +
        "\",\"source\":" + std::to_string(entry.source_index) +
        ",\"path\":\"" + escape(entry.media_path) + "\",\"profile\":\"switch\"}";
    HttpReply reply = request(address, token, "/api/v1/player/offline/media", body);
    if (!reply.error.empty()) return {false, reply.error, 0};
    Json response(reply.body);
    const int data = response.field(0, "data");
    const std::string id = response.value(data, "id");
    if (id.size() != 64 || id.find_first_not_of("0123456789abcdef") != std::string::npos)
        return {false, "Server did not return a valid offline video job.", 0};
    uint64_t size = 0;
    const std::string job = "/api/v1/player/offline/media/" + id;
    for (;;) {
        if (cancel) return {false, "Offline sync canceled.", 0};
        const std::string state = response.value(data, "state");
        if (state == "ready") {
            size = std::strtoull(response.value(data, "size").c_str(), nullptr, 10);
            break;
        }
        if (state == "failed") {
            const std::string error = response.value(data, "error");
            return {false, error.empty() ? "Server could not prepare this video." : error, 0};
        }
        const uint64_t bytes = std::strtoull(response.value(data, "bytes").c_str(), nullptr, 10);
        if (progress) progress("Preparing offline video", bytes, 0);
        usleep(500000);
        reply = request(address, token, job);
        if (!reply.error.empty()) return {false, reply.error, 0};
        response = Json(reply.body);
    }
    if (!size || size > (1ull << 44)) return {false, "Server sent an invalid offline video size.", 0};
    const std::string path = offline_media_file(entry);
    if (path.empty()) return {false, "Could not choose an offline video location.", 0};
    std::string space_error;
    if (!ensure_game_space(size, {}, 0, cancel, [&](const std::string &phase) {
        if (progress) progress(phase, 0, size);
    }, space_error)) return {false, space_error, 0};
    mkdir("sdmc:/switch/tater-tube-retro", 0755);
    mkdir("sdmc:/switch/tater-tube-retro/offline-media", 0755);
    const std::string part = path + ".part";
    FILE *output = std::fopen(part.c_str(), "wb");
    if (!output) return {false, "Could not create an offline video on the SD card.", 0};
    std::string error;
    uint64_t done = 0;
    while (done < size && !cancel) {
        const size_t count = static_cast<size_t>(std::min<uint64_t>(512 * 1024, size - done));
        const std::string range = "bytes=" + std::to_string(done) + "-" +
                                  std::to_string(done + count - 1);
        reply = request(address, token, job + "/file", {}, range, "video/mp4");
        if (!reply.error.empty() || reply.status != 206 || reply.body.size() != count) {
            error = reply.error.empty() ? "Offline video block was incomplete." : reply.error;
            break;
        }
        unsigned long long first = 0, last = 0, total = 0;
        const std::string content_range = header_value(reply, "Content-Range");
        if (std::sscanf(content_range.c_str(), "bytes %llu-%llu/%llu", &first, &last, &total) != 3 ||
            first != done || last != done + count - 1 || total != size) {
            error = "Offline video block did not match the prepared file.";
            break;
        }
        if (std::fwrite(reply.body.data(), 1, count, output) != count) {
            error = "SD card ran out of space during offline sync.";
            break;
        }
        done += count;
        if (progress) progress("Downloading offline video", done, size);
    }
    if (std::fclose(output) != 0 && error.empty()) error = "Could not finish the offline video.";
    if (cancel && error.empty()) error = "Offline sync canceled.";
    if (!error.empty()) { std::remove(part.c_str()); return {false, error, 0}; }
    if (std::rename(part.c_str(), path.c_str()) != 0) {
        std::remove(part.c_str());
        return {false, "Could not save the offline video.", 0};
    }
    if (!offline_complete(entry, size)) {
        std::remove(path.c_str());
        return {false, "Could not save the offline library record.", 0};
    }
    return {true, "Offline video ready.", size};
}

} // namespace tater
