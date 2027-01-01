#ifndef TATER_HTTP_H
#define TATER_HTTP_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef bool (*Progress)(size_t received, size_t total);
typedef struct {
    int fd, status;
    unsigned first_read_timeout;
    size_t pos, fill, chunk;
    uint64_t received, total;
    uint32_t github_started;
    bool github;
    bool chunked, ended, known, html;
    char output[24], version[80], sha256[65], error[112];
    Progress progress;
    void *secure;
    FILE *local;
    unsigned char buffer[32768];
} Response;

bool address_valid(const char *address);
bool local_network_address(char address[16], uint32_t *netmask);
#ifndef HOST
void stop_network_for_launch(void);
#endif
bool request(Response *r, const char *address, const char *token, const char *path,
             const char *body, Progress progress);
bool request_wait(Response *r, const char *address, const char *token, const char *path,
                  unsigned first_read_timeout, Progress progress);
bool post_wait(Response *r, const char *address, const char *token, const char *path,
               const char *body, unsigned first_read_timeout, Progress progress);
bool stream_request(Response *r, const char *address, const char *token, const char *path,
                    Progress progress);
bool github_request(Response *r, const char *path, Progress progress);
int receive(Response *r, void *data, size_t size);
bool exact(Response *r, void *data, size_t size);
void disconnect(Response *r);
bool local_file_response(Response *r, const char *path, const char *output);
#endif
