#include "video_gpu.h"

#include <hal/video.h>
#include <pbkit/pbkit.h>
#include <windows.h>
#include <string.h>

enum { GPU_RAM_LIMIT = 0x03ffafff, TEXTURE_DMA = 2, TEXTURE_2D = 2 };

typedef struct {
    float x, y, z, w, u, v;
} Vertex;

static uint16_t *texture;
static Vertex *quad;
static unsigned texture_pitch, screen_width, screen_height;
static int left, top, right, bottom;
static bool gpu_started;

static bool wait_for_draw(void)
{
    DWORD start = GetTickCount();
    while (pb_busy()) {
        if (GetTickCount() - start > 250)
            return false;
    }
    return true;
}

static void load_shaders(void)
{
    static const uint32_t vertex_program[] = {
#include "video-vertex.inl"
    };
    uint32_t *p = pb_begin();
    p = pb_push1(p, NV097_SET_TRANSFORM_PROGRAM_START, 0);
    p = pb_push1(p, NV097_SET_TRANSFORM_EXECUTION_MODE,
                 NV097_SET_TRANSFORM_EXECUTION_MODE_MODE_PROGRAM |
                 (NV097_SET_TRANSFORM_EXECUTION_MODE_RANGE_MODE_PRIV << 2));
    p = pb_push1(p, NV097_SET_TRANSFORM_PROGRAM_CXT_WRITE_EN, 0);
    p = pb_push1(p, NV097_SET_TRANSFORM_PROGRAM_LOAD, 0);
    pb_end(p);

    for (unsigned i = 0; i < sizeof(vertex_program) / sizeof(vertex_program[0]); i += 4) {
        p = pb_begin();
        pb_push(p++, NV097_SET_TRANSFORM_PROGRAM, 4);
        memcpy(p, vertex_program + i, 4 * sizeof(*p));
        pb_end(p + 4);
    }
    p = pb_begin();
#include "video-fragment.inl"
    pb_end(p);
}

bool video_gpu_open(unsigned width, unsigned height, unsigned aspect_width, unsigned aspect_height)
{
    VIDEO_MODE mode = XVideoGetMode();
    if (gpu_started || (mode.bpp != 16 && mode.bpp != 32) || width > 720 ||
        height > 480 || !width || !height || !aspect_width || !aspect_height)
        return false;

    texture_pitch = (width * sizeof(uint16_t) + 63) & ~63u;
    texture = MmAllocateContiguousMemoryEx(texture_pitch * height, 0, GPU_RAM_LIMIT, 0,
                                           PAGE_READWRITE | PAGE_WRITECOMBINE);
    quad = MmAllocateContiguousMemoryEx(4 * sizeof(*quad), 0, GPU_RAM_LIMIT, 0,
                                       PAGE_READWRITE | PAGE_WRITECOMBINE);
    if (!texture || !quad) {
        video_gpu_close();
        return false;
    }

    pb_set_color_format(mode.bpp == 16 ? NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5 :
                                         NV097_SET_SURFACE_FORMAT_COLOR_LE_A8R8G8B8, false);
    if (pb_init()) {
        video_gpu_close();
        return false;
    }
    gpu_started = true;
    screen_width = pb_back_buffer_width();
    screen_height = pb_back_buffer_height();

    unsigned draw_width = screen_height * aspect_width / aspect_height;
    if (draw_width > screen_width)
        draw_width = screen_width;
    unsigned draw_height = draw_width * aspect_height / aspect_width;
    left = (screen_width - draw_width) / 2;
    top = (screen_height - draw_height) / 2;
    right = left + (int)draw_width;
    bottom = top + (int)draw_height;
    quad[0] = (Vertex){left, top, 0, 1, 0, 0};
    quad[1] = (Vertex){right, top, 0, 1, width, 0};
    quad[2] = (Vertex){left, bottom, 0, 1, 0, height};
    quad[3] = (Vertex){right, bottom, 0, 1, width, height};

    load_shaders();
    uint32_t *p = pb_begin();
    p = pb_push1(p, NV097_SET_DEPTH_TEST_ENABLE, 0);
    p = pb_push1(p, NV097_SET_DEPTH_MASK, 0);
    p = pb_push1(p, NV097_SET_STENCIL_TEST_ENABLE, 0);
    p = pb_push1(p, NV097_SET_ALPHA_TEST_ENABLE, 0);
    p = pb_push1(p, NV097_SET_BLEND_ENABLE, 0);
    p = pb_push1(p, NV097_SET_CULL_FACE_ENABLE, 0);
    for (unsigned i = 1; i <= 3; ++i)
        p = pb_push1(p, NV097_SET_TEXTURE_CONTROL0 + i * 64, 0);
    p = pb_push1(p, NV097_SET_TEXTURE_OFFSET, (uintptr_t)texture & 0x03ffffffu);
    p = pb_push1(p, NV097_SET_TEXTURE_FORMAT, TEXTURE_DMA | NV097_SET_TEXTURE_FORMAT_BORDER_SOURCE |
                 (TEXTURE_2D << 4) | (NV097_SET_TEXTURE_FORMAT_COLOR_LU_IMAGE_R5G6B5 << 8) | (1u << 16));
    p = pb_push1(p, NV097_SET_TEXTURE_ADDRESS, 0x00030303); // clamp U, V and P
    p = pb_push1(p, NV097_SET_TEXTURE_CONTROL0, NV097_SET_TEXTURE_CONTROL0_ENABLE |
                 NV097_SET_TEXTURE_CONTROL0_MAX_LOD_CLAMP);
    p = pb_push1(p, NV097_SET_TEXTURE_CONTROL1, texture_pitch << 16);
    p = pb_push1(p, NV097_SET_TEXTURE_IMAGE_RECT, (width << 16) | height);
    p = pb_push1(p, NV097_SET_TEXTURE_FILTER, 0x02022000); // linear minification and magnification
    pb_push(p++, NV097_SET_VERTEX_DATA_ARRAY_FORMAT, 16);
    for (unsigned i = 0; i < 16; ++i)
        *p++ = NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_F;
    p = pb_push1(p, NV097_SET_VERTEX_DATA_ARRAY_FORMAT,
                 NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_F | (4 << 4) | (sizeof(Vertex) << 8));
    p = pb_push1(p, NV097_SET_VERTEX_DATA_ARRAY_OFFSET, (uintptr_t)quad & 0x03ffffffu);
    p = pb_push1(p, NV097_SET_VERTEX_DATA_ARRAY_FORMAT + 9 * 4,
                 NV097_SET_VERTEX_DATA_ARRAY_FORMAT_TYPE_F | (2 << 4) | (sizeof(Vertex) << 8));
    p = pb_push1(p, NV097_SET_VERTEX_DATA_ARRAY_OFFSET + 9 * 4, (uintptr_t)&quad->u & 0x03ffffffu);
    pb_end(p);

    XVideoFlushFB();
    pb_show_front_screen();
    if (!wait_for_draw()) {
        video_gpu_close();
        return false;
    }
    return true;
}

uint16_t *video_gpu_pixels(unsigned *pitch)
{
    *pitch = texture_pitch;
    return texture;
}

bool video_gpu_present(void)
{
    XVideoFlushFB();
    pb_reset();
    pb_target_back_buffer();
    if (left || top || right != (int)screen_width || bottom != (int)screen_height)
        pb_fill(0, 0, screen_width, screen_height, 0xff000000);
    uint32_t *p = pb_begin();
    p = pb_push1(p, NV097_SET_BEGIN_END, NV097_SET_BEGIN_END_OP_TRIANGLE_STRIP);
    p = pb_push1(p, NV097_DRAW_ARRAYS, 3u << 24);
    p = pb_push1(p, NV097_SET_BEGIN_END, NV097_SET_BEGIN_END_OP_END);
    pb_end(p);
    if (!wait_for_draw())
        return false;
    DWORD start = GetTickCount();
    while (pb_finished()) {
        if (GetTickCount() - start > 250)
            return false;
        Sleep(0);
    }
    return true;
}

void video_gpu_close(void)
{
    if (gpu_started) {
        pb_show_debug_screen();
        pb_kill();
        // pbkit leaves the TV encoder disabled after restoring the SDL framebuffer.
        XVideoSetVideoEnable(TRUE);
        gpu_started = false;
    }
    if (texture)
        MmFreeContiguousMemory(texture);
    if (quad)
        MmFreeContiguousMemory(quad);
    texture = NULL;
    quad = NULL;
}
