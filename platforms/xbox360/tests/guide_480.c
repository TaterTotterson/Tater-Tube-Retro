#include <stdint.h>

#include <xsdk/gpu.h>
#include <xsdk/kernel.h>
#include <xsdk/log.h>
#include <xsdk/present.h>

// An isolated 864x480 display test. Launch from Retro after a direct cold boot;
// do not start an XDK title first. Back exits without opening the Guide.
int main(void)
{
    xsdk_log_write("guide480: starting without a splash");
    NTSTATUS status = xsdk_gpu_open();
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("guide480: GPU open failed %08X", (unsigned)status);
        return 1;
    }
    uint32_t width = 0, height = 0;
    status = xsdk_present_open(XSDK_DISPLAY_480P, 3, 1, &width, &height);
    xsdk_log_write("guide480: present status=%08X size=%ux%u", (unsigned)status,
                   (unsigned)width, (unsigned)height);
    if (!NT_SUCCESS(status) || width != 864 || height != 480) {
        if (NT_SUCCESS(status)) xsdk_present_close();
        (void)xsdk_gpu_close();
        return 1;
    }
    for (uint32_t frame = 0;; ++frame) {
        INPUT_STATE input = {0};
        if (XamInputGetState(0, 0, &input) == ERROR_SUCCESS &&
            input.gamepad.buttons & INPUT_GAMEPAD_BACK)
            break;
        uint32_t address = 0;
        status = xsdk_present_begin(&address, 5000);
        if (!NT_SUCCESS(status)) {
            xsdk_log_write("guide480: present begin failed %08X frame=%u", (unsigned)status,
                           (unsigned)frame);
            break;
        }
        xsdk_gpu_resolve(address, width, height,
                         frame / 30 % 2 ? 0xFF206048u : 0xFF203860u);
        xsdk_present_end();
        if (frame == 120) xsdk_log_write("guide480: reached frame 120");
    }
    xsdk_present_close();
    status = xsdk_gpu_close();
    xsdk_log_write("guide480: exited status=%08X", (unsigned)status);
    return NT_SUCCESS(status) ? 0 : 1;
}
