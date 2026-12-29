#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <xsdk/gpu.h>
#include <xsdk/kernel.h>
#include <xsdk/log.h>
#include <xsdk/present.h>
#include <xsdk/shader.h>
#include <xsdk/texture.h>

#include "guide_composite_shaders.h"

static XsdkShader vertex_shader;
static XsdkShader pixel_shader;
static XsdkSamplerState sampler_state;
static volatile uint32_t *vertices;
static uint32_t guide_frames;

// XAM has already queued its Guide drawing before this callback. Draw its
// returned surface into our 720p front buffer before present queues its fence.
static bool composite_guide(uint32_t source, uint32_t source_width, uint32_t source_height,
                            uint32_t source_pitch, uint32_t dest, uint32_t dest_width,
                            uint32_t dest_height, void *context)
{
    (void)context;
    if (guide_frames < 4 || !(guide_frames & (guide_frames - 1)))
        xsdk_log_write("guidecomposite: frame=%u source=%08X %ux%u pitch=%u dest=%08X %ux%u",
                       (unsigned)guide_frames, (unsigned)source, (unsigned)source_width,
                       (unsigned)source_height, (unsigned)source_pitch, (unsigned)dest,
                       (unsigned)dest_width, (unsigned)dest_height);
    guide_frames++;
    if ((source & 4095) || !source_width || !source_height ||
        source_width > 1920 || source_height > 1080 ||
        dest_width != 1280 || dest_height != 720)
        return false;

    XsdkTexture texture;
    NTSTATUS status = xsdk_texture_init(&texture, XSDK_FORMAT_B8G8R8A8,
                                        source_width, source_height, 1, true);
    if (!NT_SUCCESS(status) || texture.pitch != source_pitch)
        return false;
    texture.address = source;
    texture.fetch[1] |= source;
    xsdk_texture_base_at_corner(&texture);
    xsdk_gpu_invalidate(source, texture.size_bytes);
    xsdk_gpu_set_target(dest_width, dest_height);
    xsdk_gpu_set_shaders(&vertex_shader, &pixel_shader);
    xsdk_built_shader_set_literals(&video_vert);
    xsdk_built_shader_set_literals(&video_frag);
    xsdk_gpu_set_vertices(0, xsdk_gpu_address(vertices), 16 * sizeof(float));
    xsdk_gpu_set_texture(VIDEO_FRAG_SAMPLER_0_0, &texture, &sampler_state);
    xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, 4);
    xsdk_gpu_resolve(dest, dest_width, dest_height, 0xff000000u);
    return true;
}

int main(void)
{
    xsdk_log_write("guidecomposite: starting 720p without splash");
    NTSTATUS status = xsdk_gpu_open();
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("guidecomposite: GPU open failed %08X", (unsigned)status);
        return 1;
    }
    uint32_t width = 0, height = 0;
    status = xsdk_present_open(XSDK_DISPLAY_720P, 3, 1, &width, &height);
    xsdk_log_write("guidecomposite: present status=%08X size=%ux%u", (unsigned)status,
                   (unsigned)width, (unsigned)height);
    if (!NT_SUCCESS(status) || width != 1280 || height != 720) {
        if (NT_SUCCESS(status)) xsdk_present_close();
        (void)xsdk_gpu_close();
        return 1;
    }

    static const XsdkVertexElement layout[] = {
        {.usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 0},
        {.usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 8},
    };
    const uint32_t stride = 4 * sizeof(float);
    status = xsdk_shader_load(&vertex_shader, video_vert.container, video_vert.container_bytes);
    if (NT_SUCCESS(status))
        status = xsdk_shader_load(&pixel_shader, video_frag.container, video_frag.container_bytes);
    if (NT_SUCCESS(status))
        status = xsdk_shader_set_vertex_layout(&vertex_shader, layout, 2, &stride);
    const float quad[4][4] = {{-1, 1, 0, 0}, {-1, -1, 0, 1}, {1, 1, 1, 0}, {1, -1, 1, 1}};
    if (NT_SUCCESS(status)) {
        vertices = xsdk_gpu_alloc(sizeof(quad));
        if (!vertices) status = STATUS_NO_MEMORY;
    }
    if (NT_SUCCESS(status)) {
        memcpy((void *)vertices, quad, sizeof(quad));
        xsdk_gpu_invalidate(xsdk_gpu_address(vertices), sizeof(quad));
        const XsdkSampler sampler = {
            .mag_filter = XSDK_FILTER_LINEAR, .min_filter = XSDK_FILTER_LINEAR,
            .mip_filter = XSDK_FILTER_POINT, .address_u = XSDK_ADDRESS_CLAMP,
            .address_v = XSDK_ADDRESS_CLAMP, .address_w = XSDK_ADDRESS_CLAMP,
        };
        xsdk_texture_sampler_state(&sampler_state, &sampler);
        xsdk_present_set_guide_compositor(composite_guide, NULL);
        xsdk_log_write("guidecomposite: compositor ready");
        for (uint32_t frame = 0;; ++frame) {
            INPUT_STATE input = {0};
            if (XamInputGetState(0, 0, &input) == ERROR_SUCCESS &&
                input.gamepad.buttons & INPUT_GAMEPAD_BACK)
                break;
            uint32_t address = 0;
            status = xsdk_present_begin(&address, 5000);
            if (!NT_SUCCESS(status)) {
                xsdk_log_write("guidecomposite: begin failed %08X frame=%u", (unsigned)status,
                               (unsigned)frame);
                break;
            }
            xsdk_gpu_resolve(address, width, height,
                             frame / 30 % 2 ? 0xFF206048u : 0xFF203860u);
            xsdk_present_end();
            if (frame == 120) xsdk_log_write("guidecomposite: reached frame 120");
        }
        xsdk_present_set_guide_compositor(NULL, NULL);
    } else {
        xsdk_log_write("guidecomposite: initialization failed %08X", (unsigned)status);
    }
    xsdk_present_close();
    xsdk_gpu_free(vertices);
    xsdk_shader_free(&pixel_shader);
    xsdk_shader_free(&vertex_shader);
    NTSTATUS close_status = xsdk_gpu_close();
    xsdk_log_write("guidecomposite: exited status=%08X", (unsigned)close_status);
    return NT_SUCCESS(status) && NT_SUCCESS(close_status) ? 0 : 1;
}
