#include "ota.h"
#include "platform_libc.h"
#include <bearssl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JSMN_STATIC
#include "../xbox/vendor/jsmn.h"

#define RELEASE_PATH "/TaterTotterson/Tater-Tube-Retro/releases"
#define UPDATE_FILE "game:/default-update.xex"
#define PLUGIN_UPDATE_FILE "game:/retro-presence4-update.xex"
enum { UPDATE_MIN = 4096, UPDATE_MAX = 32 * 1024 * 1024 };

static Response transfer;
static char problem[112];

static bool version_parts(const char *version, unsigned parts[3])
{
    for (unsigned i = 0; i < 3; ++i) {
        size_t digits = strspn(version, "0123456789");
        if (!digits || digits > 6 || (digits > 1 && *version == '0') ||
            version[digits] != (i < 2 ? '.' : '\0'))
            return false;
        parts[i] = (unsigned)strtoul(version, NULL, 10);
        version += digits + (i < 2);
    }
    return true;
}

bool xbox360_update_newer(const char *candidate, const char *installed)
{
    unsigned available[3], current[3];
    if (!version_parts(candidate, available) || !version_parts(installed, current))
        return false;
    for (unsigned i = 0; i < 3; ++i)
        if (available[i] != current[i])
            return available[i] > current[i];
    return false;
}

static bool token_is(const char *json, const jsmntok_t *token, const char *value)
{
    size_t length = strlen(value);
    return (size_t)(token->end - token->start) == length &&
           !memcmp(json + token->start, value, length);
}

static unsigned nibble(char c)
{
    if (c >= '0' && c <= '9') return (unsigned)(c - '0');
    if (c >= 'a' && c <= 'f') return (unsigned)(c - 'a') + 10;
    return 16;
}

bool xbox360_update_manifest(const char *json, size_t length, Xbox360Update *update)
{
    Xbox360Update parsed = {0};
    bool target = false, digest = false, plugin_digest = false;
    jsmn_parser parser;
    jsmntok_t tokens[24];
    jsmn_init(&parser);
    int count = jsmn_parse(&parser, json, length, tokens, sizeof(tokens) / sizeof(tokens[0]));
    if (count < 9 || !(count & 1) || tokens[0].type != JSMN_OBJECT)
        return false;
    for (int i = 1; i + 1 < count; i += 2) {
        const jsmntok_t *key = &tokens[i], *value = &tokens[i + 1];
        const char *text = json + value->start;
        size_t size = (size_t)(value->end - value->start);
        if (key->type != JSMN_STRING || key->size != 1 || value->size || value->end >= tokens[0].end)
            return false;
        if (token_is(json, key, "target")) {
            if (target || value->type != JSMN_STRING || !token_is(json, value, "xbox360"))
                return false;
            target = true;
        } else if (token_is(json, key, "app_version")) {
            if (*parsed.version || value->type != JSMN_STRING || !size || size >= sizeof(parsed.version))
                return false;
            memcpy(parsed.version, text, size);
        } else if (token_is(json, key, "binary_bytes")) {
            if (parsed.bytes || value->type != JSMN_PRIMITIVE || !size || size > 8 ||
                strspn(text, "0123456789") != size)
                return false;
            parsed.bytes = (unsigned)strtoul(text, NULL, 10);
        } else if (token_is(json, key, "binary_sha256")) {
            if (digest || value->type != JSMN_STRING || size != 64)
                return false;
            for (unsigned j = 0; j < sizeof(parsed.digest); ++j) {
                unsigned high = nibble(text[j * 2]), low = nibble(text[j * 2 + 1]);
                if (high >= 16 || low >= 16)
                    return false;
                parsed.digest[j] = (unsigned char)((high << 4) | low);
            }
            digest = true;
        } else if (token_is(json, key, "plugin_bytes")) {
            if (parsed.plugin_bytes || value->type != JSMN_PRIMITIVE || !size || size > 8 ||
                strspn(text, "0123456789") != size)
                return false;
            parsed.plugin_bytes = (unsigned)strtoul(text, NULL, 10);
        } else if (token_is(json, key, "plugin_sha256")) {
            if (plugin_digest || value->type != JSMN_STRING || size != 64)
                return false;
            for (unsigned j = 0; j < sizeof(parsed.plugin_digest); ++j) {
                unsigned high = nibble(text[j * 2]), low = nibble(text[j * 2 + 1]);
                if (high >= 16 || low >= 16)
                    return false;
                parsed.plugin_digest[j] = (unsigned char)((high << 4) | low);
            }
            plugin_digest = true;
        }
    }
    unsigned parts[3];
    if (!target || !digest || !plugin_digest || parsed.bytes < UPDATE_MIN || parsed.bytes > UPDATE_MAX ||
        parsed.plugin_bytes < UPDATE_MIN || parsed.plugin_bytes > UPDATE_MAX ||
        !version_parts(parsed.version, parts))
        return false;
    *update = parsed;
    return true;
}

static const char *finish(const char *fallback)
{
    SDL_strlcpy(problem, *transfer.error ? transfer.error : fallback, sizeof(problem));
    disconnect(&transfer);
    return problem;
}

const char *xbox360_check_update(Xbox360Update *update, Progress progress)
{
    *update = (Xbox360Update){0};
    if (!github_request(&transfer, RELEASE_PATH "/latest/download/xbox360-update-manifest.json", progress)) {
        if (transfer.status == 404) {
            disconnect(&transfer);
            return "No Xbox 360 update has been published yet.";
        }
        return finish("Could not check GitHub releases.");
    }
    char manifest[1024];
    size_t length = 0;
    while (length < sizeof(manifest) - 1) {
        int bytes = receive(&transfer, manifest + length, sizeof(manifest) - 1 - length);
        if (bytes < 0)
            return finish("The update details could not be read.");
        if (!bytes)
            break;
        length += bytes;
    }
    manifest[length] = 0;
    if (transfer.html || length == sizeof(manifest) - 1 ||
        !xbox360_update_manifest(manifest, length, update))
        return finish("GitHub returned an invalid Xbox 360 update.");
    disconnect(&transfer);
    return NULL;
}

static const char *download_file(const char *path, const char *destination, unsigned expected,
                                 const unsigned char digest_expected[32], Progress progress)
{
    remove(destination);
    FILE *file = fopen(destination, "wb");
    if (!file)
        return "Could not write the update. Check free space in Retro's folder.";
    bool ok = github_request(&transfer, path, progress) && !transfer.html &&
              (!transfer.known || transfer.total == expected);
    br_sha256_context sha;
    br_sha256_init(&sha);
    unsigned written = 0;
    unsigned char buffer[32768];
    while (ok) {
        int bytes = receive(&transfer, buffer, sizeof(buffer));
        if (!bytes)
            break;
        ok = bytes > 0 && (unsigned)bytes <= expected - written &&
             fwrite(buffer, 1, bytes, file) == (size_t)bytes;
        if (ok) {
            br_sha256_update(&sha, buffer, bytes);
            written += (unsigned)bytes;
        }
    }
    int close_error = fclose(file);
    unsigned char digest[32];
    br_sha256_out(&sha, digest);
    if (close_error || !ok || written != expected || memcmp(digest, digest_expected, sizeof(digest))) {
        remove(destination);
        return finish("The Xbox 360 update could not be downloaded or verified.");
    }
    disconnect(&transfer);
    return NULL;
}

const char *xbox360_download_update(const Xbox360Update *update, Progress progress)
{
    if (!xbox360_update_newer(update->version, XBOX360_VERSION))
        return "No newer Xbox 360 update is available.";
    char path[192];
    snprintf(path, sizeof(path), RELEASE_PATH "/download/v%s/Tater-Tube-Retro-v%s-xbox360.xex",
             update->version, update->version);
    const char *error = download_file(path, UPDATE_FILE, update->bytes, update->digest, progress);
    if (error)
        return error;
    snprintf(path, sizeof(path), RELEASE_PATH "/download/v%s/Tater-Tube-Retro-v%s-xbox360-plugin.xex",
             update->version, update->version);
    error = download_file(path, PLUGIN_UPDATE_FILE, update->plugin_bytes, update->plugin_digest, progress);
    if (error)
        remove(UPDATE_FILE);
    return error;
}
