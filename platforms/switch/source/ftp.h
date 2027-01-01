#ifndef TATER_SWITCH_FTP_H
#define TATER_SWITCH_FTP_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { FTP_PORT = 2121 };
#define FTP_USERNAME "tater"

bool ftp_start(const char *address, uint32_t netmask, const char *password, uint16_t *port);
void ftp_stop(void);
bool ftp_running(void);
const char *ftp_error(void);

#ifdef __cplusplus
}
#endif

#endif
