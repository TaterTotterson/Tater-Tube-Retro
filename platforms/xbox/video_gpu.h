#ifndef VIDEO_GPU_H
#define VIDEO_GPU_H

#include <stdbool.h>
#include <stdint.h>

bool video_gpu_open(unsigned width, unsigned height, unsigned aspect_width, unsigned aspect_height);
uint16_t *video_gpu_pixels(unsigned *pitch);
bool video_gpu_present(void);
void video_gpu_close(void);

#endif
