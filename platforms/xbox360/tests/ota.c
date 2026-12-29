#include "ota.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

bool github_request(Response *response, const char *path, Progress progress)
{ (void)response; (void)path; (void)progress; return false; }
int receive(Response *response, void *data, size_t size)
{ (void)response; (void)data; (void)size; return -1; }
void disconnect(Response *response) { (void)response; }

static void manifest(char out[512], const char *target, const char *version,
                     const char *bytes, const char *plugin_bytes, const char *digest)
{
    snprintf(out, 512,
             "{\"target\":\"%s\",\"app_version\":\"%s\",\"binary_bytes\":%s,"
             "\"binary_sha256\":\"%s\",\"plugin_bytes\":%s,\"plugin_sha256\":\"%s\"}",
             target, version, bytes, digest, plugin_bytes,
             "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
}

int main(void)
{
    const char *digest = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    char json[512];
    Xbox360Update update;
    manifest(json, "xbox360", "2.2.0", "8192", "4096", digest);
    assert(xbox360_update_manifest(json, strlen(json), &update));
    assert(!strcmp(update.version, "2.2.0") && update.bytes == 8192 && update.plugin_bytes == 4096);
    assert(update.digest[0] == 0x01 && update.digest[1] == 0x23);
    assert(xbox360_update_newer("2.2.0", "2.1.0"));
    assert(!xbox360_update_newer("2.1.0", "2.1.0"));
    assert(!xbox360_update_newer("2.0.9", "2.1.0"));
    assert(!xbox360_update_newer("2.2.0-beta", "2.1.0"));
    manifest(json, "xbox-original", "2.2.0", "8192", "4096", digest);
    assert(!xbox360_update_manifest(json, strlen(json), &update));
    manifest(json, "xbox360", "2.2.0", "8192", "4096", "x");
    assert(!xbox360_update_manifest(json, strlen(json), &update));
    manifest(json, "xbox360", "2.2.0", "4095", "4096", digest);
    assert(!xbox360_update_manifest(json, strlen(json), &update));
    manifest(json, "xbox360", "2.2.0", "8192", "4095", digest);
    assert(!xbox360_update_manifest(json, strlen(json), &update));
    manifest(json, "xbox360", "2.2.0", "8192", "4096", digest);
    char *plugin = strstr(json, ",\"plugin_sha256\"");
    assert(plugin);
    *plugin = '}';
    plugin[1] = '\0';
    assert(!xbox360_update_manifest(json, strlen(json), &update));
    puts("Xbox 360 update manifest passed");
    return 0;
}
