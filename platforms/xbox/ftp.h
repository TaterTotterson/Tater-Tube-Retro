#ifndef TATER_XBOX_FTP_H
#define TATER_XBOX_FTP_H

#include <stdbool.h>
#include <stdint.h>

enum { FTP_PORT = 21 };
#define FTP_USERNAME "tater"
#define FTP_PASSWORD "xbox"

// Addresses and netmasks use the Xbox Ethernet interface.
bool ftp_start(const char *address, uint32_t netmask, uint16_t *port);
void ftp_stop(void);
bool ftp_running(void);

#endif
