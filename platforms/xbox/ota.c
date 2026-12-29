#include "ota.h"
#include "storage.h"
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JSMN_STATIC
#include "vendor/jsmn.h"

#ifndef HOST
#include "ftp.h"
#include "ui.h"
#include <hal/xbox.h>
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>
#endif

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

bool xbox_update_newer(const char *candidate, const char *installed)
{
    unsigned available[3], current[3];
    if (!version_parts(candidate, available) || !version_parts(installed, current))
        return false;
    for (unsigned i = 0; i < 3; ++i)
        if (available[i] != current[i])
            return available[i] > current[i];
    return false;
}

static bool token_is(const char *json, const jsmntok_t *token, const char *text)
{
    return (size_t)(token->end - token->start) == strlen(text) &&
           !memcmp(json + token->start, text, strlen(text));
}

static unsigned nibble(char c)
{
    if (c >= '0' && c <= '9')
        return (unsigned)(c - '0');
    if (c >= 'a' && c <= 'f')
        return (unsigned)(c - 'a') + 10;
    return 16;
}

bool xbox_update_manifest(const char *json, size_t length, XboxUpdate *update)
{
    XboxUpdate parsed = {0};
    bool xbox = false, digest = false;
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
        if (key->type != JSMN_STRING || key->size != 1 || value->size ||
            value->end >= tokens[0].end)
            return false;
        if (token_is(json, key, "target")) {
            if (xbox || value->type != JSMN_STRING || !token_is(json, value, "xbox-original"))
                return false;
            xbox = true;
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
        }
    }
    unsigned parts[3];
    if (!xbox || !digest || parsed.bytes < XBOX_UPDATE_MIN || parsed.bytes > XBOX_UPDATE_LIMIT ||
        !version_parts(parsed.version, parts))
        return false;
    *update = parsed;
    return true;
}

#define RELEASE_PATH "/TaterTotterson/Tater-Tube-Retro/releases"

static Response transfer;
static char problem[112];

static void update_checkpoint(const char *stage)
{
#ifndef HOST
    FILE *log = fopen(APP_FILE("retro-update-trace.log"), "ab");
    if (log) {
        fprintf(log, "%u %s status=%d received=%llu total=%llu error=%s\n",
                (unsigned)SDL_GetTicks(), stage, transfer.status,
                (unsigned long long)transfer.received, (unsigned long long)transfer.total,
                transfer.error);
        fclose(log);
    }
#else
    (void)stage;
#endif
}

static const char *finish_update(const char *fallback)
{
    disconnect(&transfer);
    SDL_strlcpy(problem, *transfer.error ? transfer.error : fallback, sizeof(problem));
    return problem;
}

const char *xbox_check_update(XboxUpdate *update, Progress progress)
{
    *update = (XboxUpdate){0};
    if (!github_request(&transfer, RELEASE_PATH "/latest/download/xbox-update-manifest.json", progress)) {
        if (transfer.status == 404) {
            disconnect(&transfer);
            return "No Xbox update has been published yet.";
        }
        return finish_update("Could not check GitHub releases.");
    }
    char manifest[1024];
    size_t length = 0;
    while (length < sizeof(manifest) - 1) {
        int bytes = receive(&transfer, manifest + length, sizeof(manifest) - 1 - length);
        if (bytes < 0)
            return finish_update("The Xbox update details could not be read.");
        if (!bytes)
            break;
        length += bytes;
    }
    manifest[length] = 0;
    if (transfer.html || length == sizeof(manifest) - 1 || !xbox_update_manifest(manifest, length, update))
        return finish_update("GitHub returned an invalid Xbox update.");
    disconnect(&transfer);
    return NULL;
}

const char *xbox_read_test_manifest(XboxUpdate *update)
{
    FILE *file = fopen(APP_FILE(XBOX_TEST_MANIFEST), "rb");
    if (!file)
        return "Upload " XBOX_TEST_BUILD " and " XBOX_TEST_MANIFEST " to /Retro over FTP.";
    char manifest[1024];
    size_t length = fread(manifest, 1, sizeof(manifest) - 1, file);
    manifest[length] = 0;
    bool ok = length < sizeof(manifest) - 1 && !ferror(file) &&
              xbox_update_manifest(manifest, length, update);
    fclose(file);
    return ok ? NULL : "Upload the matching " XBOX_TEST_MANIFEST " for this test build.";
}

#ifndef HOST
static const char *prepare_update_launch(UpdateLaunch *launch, char *path, size_t capacity,
                                         bool allow_test_launcher)
{
    if (!exists(APP_FILE(XBOX_UPDATE_HELPER)))
        return "Copy retro-update.xbe from the Xbox install package into Retro's folder.";
    if (XeImageFileName->Length >= capacity - sizeof(launch->target))
        return "The Retro install path is too long.";
    memcpy(path, XeImageFileName->Buffer, XeImageFileName->Length);
    path[XeImageFileName->Length] = 0;
    char *filename = strrchr(path, '\\');
    if (!filename)
        return "Install the Xbox update from Retro's main launcher.";
    bool test_launcher = !SDL_strcasecmp(filename + 1, XBOX_TEST_BUILD);
    if ((!test_launcher || !allow_test_launcher) && !xbox_update_target(filename + 1))
        return "Install the Xbox update from Retro's main launcher.";
    launch->marker = XBOX_UPDATE_MARKER;
    SDL_strlcpy(launch->target, test_launcher ? "default.xbe" : filename + 1,
                sizeof(launch->target));
    strcpy(filename + 1, XBOX_UPDATE_HELPER);
    return NULL;
}

static const char *launch_update(const char *path, UpdateLaunch *launch)
{
    prepare_launch();
    XLaunchXBEEx(path, launch);
    remove(APP_FILE(XBOX_UPDATE_PENDING));
    return "Could not start the Xbox updater.";
}
#endif

const char *xbox_install_update(const XboxUpdate *update, Progress progress)
{
#ifdef HOST
    (void)update;
    (void)progress;
    return "Installing updates requires the Xbox.";
#else
    remove(APP_FILE("retro-update-trace.log"));
    update_checkpoint("begin");
    if (!xbox_update_newer(update->version, XBOX_APP_VERSION))
        return "No newer Xbox update is available.";
    char path[380];
    UpdateLaunch launch = {.bytes = update->bytes};
    const char *error = prepare_update_launch(&launch, path, sizeof(path), false);
    if (error)
        return error;
    update_checkpoint("launch-prepared");
    memcpy(launch.digest, update->digest, sizeof(launch.digest));

    update_checkpoint("ftp-stopping");
    ftp_stop();
    update_checkpoint("ftp-stopped");
    const char *pending = APP_FILE(XBOX_UPDATE_PENDING);
    FILE *file = fopen(pending, "wb");
    if (!file)
        return "Could not write the update. Install Retro on a writable Xbox drive.";
    update_checkpoint("staged-file-open");
    char asset[192];
    snprintf(asset, sizeof(asset), RELEASE_PATH "/download/v%s/Tater-Tube-Retro-v%s-xbox.xbe",
             update->version, update->version);
    update_checkpoint("github-request");
    bool ok = github_request(&transfer, asset, progress) && !transfer.html &&
              (!transfer.known || transfer.total == update->bytes);
    update_checkpoint(ok ? "github-headers-ok" : "github-headers-failed");
    static unsigned char buffer[32768];
    unsigned written = 0;
    unsigned next_checkpoint = 512 * 1024;
    while (ok) {
        int bytes = receive(&transfer, buffer, sizeof(buffer));
        if (!bytes)
            break;
        ok = bytes > 0 && (unsigned)bytes <= update->bytes - written &&
             fwrite(buffer, 1, bytes, file) == (size_t)bytes;
        if (ok) {
            written += (unsigned)bytes;
            if (written >= next_checkpoint) {
                update_checkpoint("downloading");
                next_checkpoint += 512 * 1024;
            }
        }
    }
    update_checkpoint("download-loop-ended");
    if (fclose(file) || !ok || written != update->bytes ||
        !xbox_update_payload(pending, update->bytes, update->digest)) {
        update_checkpoint("verification-failed");
        remove(pending);
        return finish_update("The Xbox update could not be downloaded or verified.");
    }
    update_checkpoint("verified");
    disconnect(&transfer);
    update_checkpoint("launching-helper");
    return launch_update(path, &launch);
#endif
}

const char *xbox_install_local_update(bool restore)
{
#ifdef HOST
    (void)restore;
    return "Installing updates requires the Xbox.";
#else
    char path[380];
    UpdateLaunch launch = {0};
    const char *error = prepare_update_launch(&launch, path, sizeof(path), !restore);
    if (error)
        return error;

    // Wait for FTP to close its files before taking a snapshot of the upload.
    ftp_stop();
    const char *source = restore ? APP_FILE(XBOX_UPDATE_BACKUP) : APP_FILE(XBOX_TEST_BUILD);
    if (!exists(source))
        return restore ? "No previous launcher is available." : "Upload " XBOX_TEST_BUILD " to /Retro over FTP.";
    XboxUpdate build;
    if (!restore) {
        error = xbox_read_test_manifest(&build);
        if (error)
            return error;
    }

    const char *pending = APP_FILE(XBOX_UPDATE_PENDING);
    if (!CopyFileA(source, pending, FALSE)) {
        remove(pending);
        return "Could not stage the update. Check the free space on the Xbox drive.";
    }
    if (restore) {
        if (!xbox_update_fingerprint(pending, &launch.bytes, launch.digest)) {
            remove(pending);
            return "The previous launcher could not be verified.";
        }
    } else {
        launch.bytes = build.bytes;
        memcpy(launch.digest, build.digest, sizeof(launch.digest));
        if (!xbox_update_payload(pending, launch.bytes, launch.digest)) {
            remove(pending);
            return "The test build is incomplete or does not match " XBOX_TEST_MANIFEST ".";
        }
    }
    return launch_update(path, &launch);
#endif
}
