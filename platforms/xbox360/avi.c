#include "avi.h"

#include <string.h>

static uint32_t little32(const unsigned char *p)
{
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

AviPacket avi_read(AviReader *reader, unsigned char packet[AVI_PACKET_LIMIT], size_t *size)
{
    Response *response = reader->response;
    for (;;) {
        unsigned char header[8];
        int n = receive(response, header, sizeof(header));
        if (!n)
            return reader->movi ? AVI_END : AVI_ERROR;
        if (n < 0 || !exact(response, header + n, sizeof(header) - n))
            return AVI_ERROR;
        size_t length = little32(header + 4);
        if (!memcmp(header, "RIFF", 4)) {
            char type[4];
            if (length < sizeof(type) || !exact(response, type, sizeof(type)) || memcmp(type, "AVI ", 4))
                return AVI_ERROR;
            reader->riff = true;
            reader->movi = false;
            ++reader->streams;
            continue;
        }
        if (!reader->riff)
            return AVI_ERROR;
        if (!memcmp(header, "LIST", 4)) {
            char type[4];
            if (length < sizeof(type) || !exact(response, type, sizeof(type)))
                return AVI_ERROR;
            if (!memcmp(type, "movi", 4)) {
                reader->movi = true;
                continue;
            }
            if (reader->movi && !memcmp(type, "rec ", 4))
                continue;
            length -= sizeof(type);
        }
        if (length > AVI_PACKET_LIMIT || !exact(response, packet, length + (length & 1)))
            return AVI_ERROR;
        *size = length;
        if (reader->movi && !memcmp(header, "01wb", 4))
            return length % 4 ? AVI_ERROR : AVI_AUDIO;
        if (reader->movi && (!memcmp(header, "00dc", 4) || !memcmp(header, "00db", 4))) {
            if (length)
                return AVI_VIDEO;
        }
    }
}
