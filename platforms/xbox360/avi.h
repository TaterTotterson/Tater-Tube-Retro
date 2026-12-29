#ifndef TATER_XBOX360_AVI_H
#define TATER_XBOX360_AVI_H

#include "http.h"

enum { AVI_PACKET_LIMIT = 1024 * 1024 };

typedef enum { AVI_END, AVI_ERROR, AVI_VIDEO, AVI_AUDIO } AviPacket;

typedef struct {
    Response *response;
    bool riff, movi;
    unsigned streams;
} AviReader;

AviPacket avi_read(AviReader *reader, unsigned char packet[AVI_PACKET_LIMIT], size_t *size);

#endif
