#ifndef TATER_XBOX360_FTP_H
#define TATER_XBOX360_FTP_H

#include <stdbool.h>
#include <stdint.h>

enum { FTP_PORT = 2121 };
#define FTP_USERNAME "tater"
#define FTP_PASSWORD "xbox"

bool ftp_start(const char *address, uint32_t netmask, uint16_t *port);
void ftp_stop(void);
bool ftp_running(void);
const char *ftp_error(void);

#endif
