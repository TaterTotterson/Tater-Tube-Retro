#include "blit.h"

#include <string.h>
#include <xsdk/log.h>
#include <xsdk/present.h>
#include <xsdk/xam.h>

#include "default_shaders.h"

#ifdef XBOX360_XSDK_GUIDE_COMPOSITOR
static uint32_t composed_guide_frames;

static bool composite_guide(uint32_t source, uint32_t source_width, uint32_t source_height,
                            uint32_t source_pitch, uint32_t dest, uint32_t dest_width,
                            uint32_t dest_height, void *context)
{
    Blit *blit = context;
    if (composed_guide_frames < 4 || !(composed_guide_frames & (composed_guide_frames - 1)))
        xsdk_log_write("Retro Guide composite frame=%u source=%08X %ux%u pitch=%u dest=%08X %ux%u",
                       (unsigned)composed_guide_frames, (unsigned)source, (unsigned)source_width,
                       (unsigned)source_height, (unsigned)source_pitch, (unsigned)dest,
                       (unsigned)dest_width, (unsigned)dest_height);
    composed_guide_frames++;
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
    xsdk_gpu_set_shaders(&blit->vertex, &blit->pixel);
    xsdk_built_shader_set_literals(&video_vert);
    xsdk_built_shader_set_literals(&video_frag);
    xsdk_gpu_set_vertices(0, xsdk_gpu_address(blit->vertices), 16 * sizeof(float));
    xsdk_gpu_set_texture(VIDEO_FRAG_SAMPLER_0_0, &texture, &blit->sampler);
    xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, 4);
    xsdk_gpu_resolve(dest, dest_width, dest_height, 0xff000000u);
    return true;
}
#endif

void blit_close(Blit *blit)
{
#ifdef XBOX360_XSDK_GUIDE_COMPOSITOR
    xsdk_present_set_guide_compositor(NULL, NULL);
    if (blit->fence)
        xsdk_gpu_wait(xsdk_gpu_fence(), 1000);
#endif
    if (blit->fence)
        xsdk_gpu_wait(blit->fence, 1000);
    xsdk_gpu_free(blit->vertices);
    xsdk_shader_free(&blit->pixel);
    xsdk_shader_free(&blit->vertex);
    xsdk_texture_free(&blit->texture);
    *blit = (Blit){0};
}

bool blit_open(Blit *blit, uint32_t width, uint32_t height, bool wide)
{
    static const XsdkVertexElement layout[] = {
        {.usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 0},
        {.usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 8},
    };
    const uint32_t stride = 4 * sizeof(float);
    if (!NT_SUCCESS(xsdk_texture_create(&blit->texture, XSDK_FORMAT_R8G8B8A8,
                                         width, height, 1, false)) ||
        !NT_SUCCESS(xsdk_shader_load(&blit->vertex, video_vert.container, video_vert.container_bytes)) ||
        !NT_SUCCESS(xsdk_shader_load(&blit->pixel, video_frag.container, video_frag.container_bytes)) ||
        !NT_SUCCESS(xsdk_shader_set_vertex_layout(&blit->vertex, layout, 2, &stride)))
        return false;

    float edge = wide ? 1.0f : 0.75f;
    const float quad[4][4] = {{-edge, 1, 0, 0}, {-edge, -1, 0, 1}, {edge, 1, 1, 0}, {edge, -1, 1, 1}};
    blit->vertices = xsdk_gpu_alloc(sizeof(quad));
    if (!blit->vertices)
        return false;
    memcpy((void *)blit->vertices, quad, sizeof(quad));
    xsdk_gpu_invalidate(xsdk_gpu_address(blit->vertices), sizeof(quad));
    const XsdkSampler sampler = {
        .mag_filter = XSDK_FILTER_LINEAR, .min_filter = XSDK_FILTER_LINEAR,
        .mip_filter = XSDK_FILTER_POINT, .address_u = XSDK_ADDRESS_CLAMP,
        .address_v = XSDK_ADDRESS_CLAMP, .address_w = XSDK_ADDRESS_CLAMP,
    };
    xsdk_texture_sampler_state(&blit->sampler, &sampler);
    return true;
}

bool blit_present(Blit *blit, uint32_t width, uint32_t height, const void *rgba)
{
#ifdef XBOX360_XSDK_GUIDE_COMPOSITOR
    xsdk_present_set_guide_compositor(width == 1280 && height == 720 ? composite_guide : NULL, blit);
#endif
    static bool guide_was_open;
    static unsigned guide_frames;
    bool guide = xsdk_system_ui_open();
    bool guide_entered = guide && !guide_was_open;
    if (guide_entered)
        xsdk_log_write("Retro menu: Guide opened; entering present");
    guide_was_open = guide;
    if (blit->fence) {
        NTSTATUS status = xsdk_gpu_wait(blit->fence, 5000);
        if (!NT_SUCCESS(status)) {
            xsdk_log_write("Retro menu: GPU fence wait failed 0x%08X guide=%u",
                           (unsigned)status, (unsigned)xsdk_system_ui_open());
            return false;
        }
    }
    uint32_t address;
    NTSTATUS status = xsdk_present_begin(&address, 5000);
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("Retro menu: frame begin failed 0x%08X guide=%u",
                       (unsigned)status, (unsigned)xsdk_system_ui_open());
        return false;
    }
    if (guide_entered)
        xsdk_log_write("Retro menu: Guide frame buffer ready");
    if (rgba) {
        xsdk_texture_upload(&blit->texture, 0, rgba, blit->texture.width * 4);
        xsdk_gpu_invalidate(blit->texture.address, blit->texture.size_bytes);
    }
    xsdk_gpu_set_target(width, height);
    xsdk_gpu_set_shaders(&blit->vertex, &blit->pixel);
    xsdk_built_shader_set_literals(&video_vert);
    xsdk_built_shader_set_literals(&video_frag);
    xsdk_gpu_set_vertices(0, xsdk_gpu_address(blit->vertices), 16 * sizeof(float));
    xsdk_gpu_set_texture(VIDEO_FRAG_SAMPLER_0_0, &blit->texture, &blit->sampler);
    xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, 4);
    xsdk_gpu_resolve(address, width, height, 0xff000000u);
    blit->fence = xsdk_gpu_fence();
    if (guide_entered)
        xsdk_log_write("Retro menu: Guide draw queued");
    xsdk_present_end();
    if (guide_entered)
        xsdk_log_write("Retro menu: Guide swap queued");
    if (guide && (++guide_frames <= 4 || !(guide_frames & (guide_frames - 1)))) {
        XsdkGpuStats gpu;
        XsdkPresentStats present;
        xsdk_gpu_stats(&gpu);
        xsdk_present_stats(&present);
        xsdk_log_write("Retro Guide frame=%u swaps=%u landed=%u/%u draws=%u system=%u flips=%u",
                       guide_frames, gpu.swaps, gpu.swap_fence_landed, gpu.swap_fence,
                       gpu.system_draws, present.system_frames, present.flips);
    }
    if (!guide)
        guide_frames = 0;
    return true;
}
