#ifndef TATER_XBOX360_BLIT_H
#define TATER_XBOX360_BLIT_H

#include <xsdk/gpu.h>

typedef struct {
    XsdkTexture texture;
    XsdkSamplerState sampler;
    XsdkShader vertex, pixel;
    volatile uint32_t *vertices;
    uint32_t fence;
} Blit;

bool blit_open(Blit *blit, uint32_t width, uint32_t height, bool wide);
void blit_close(Blit *blit);
bool blit_present(Blit *blit, uint32_t width, uint32_t height, const void *rgba);

#endif
