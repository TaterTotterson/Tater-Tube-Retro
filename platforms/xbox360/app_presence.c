#include "app_presence.h"
#include "client.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <time.h>
#include <xsdk/log.h>

static char pairing_path[128];
static Response heartbeat_response;

static void *send_heartbeats(void *unused)
{
    (void)unused;
    bool last_success = false;
    const struct timespec interval = {30, 0};
    for (;;) {
        Server paired;
        if (server_load(&paired, pairing_path)) {
            bool success = request(&heartbeat_response, paired.address, paired.token,
                                   "/api/v1/player/presence", "{}", NULL);
            int status = heartbeat_response.status;
            disconnect(&heartbeat_response);
            if (success != last_success) {
                xsdk_log_write("Retro app presence: %s (HTTP %d)",
                               success ? "online" : "unavailable", status);
                last_success = success;
            }
        }
        (void)nanosleep(&interval, NULL);
    }
    return NULL;
}

void app_presence_start(const char *config_path)
{
    int length = snprintf(pairing_path, sizeof(pairing_path), "%s", config_path);
    if (length < 0 || (size_t)length >= sizeof(pairing_path)) return;
    pthread_t thread;
    if (pthread_create(&thread, NULL, send_heartbeats, NULL) == 0)
        (void)pthread_detach(thread);
}
