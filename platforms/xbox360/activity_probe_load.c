#include "activity_probe.h"

#include <stdint.h>
#include <string.h>
#include <xsdk/kernel.h>
#include <xsdk/log.h>

typedef NTSTATUS (*PluginLoader)(const char *, uint32_t, uint32_t, HANDLE *);

unsigned activity_plugin_load_path(const char *name, const char *path)
{
    HANDLE existing;
    if (!XexGetModuleHandle(name, &existing))
        return STATUS_SUCCESS;
    xsdk_log_write("Retro system plugin image: %s", path);

    HANDLE kernel;
    if (XexGetModuleHandle("xboxkrnl.exe", &kernel))
        return STATUS_OBJECT_NAME_NOT_FOUND;
    PluginLoader load = NULL;
    NTSTATUS status = XexGetProcedureAddress(kernel, 0x199, (void **)&load);
    if (!NT_SUCCESS(status) || !load)
        return status;
    // The kernel permits a title to load a system DLL only while the calling
    // thread has process type 2. Restore the original byte immediately after
    // the loader returns; this does not change Retro's other threads.
    uintptr_t pcr;
    __asm__ volatile("mr %0,13" : "=r"(pcr));
    uintptr_t thread = *(volatile uint32_t *)(pcr + 0x100);
    xsdk_log_write("Retro activity probe context: PCR=%08X thread=%08X", (unsigned)pcr, (unsigned)thread);
    if (!thread)
        return STATUS_INVALID_PARAMETER;
    volatile uint8_t *process_type = (volatile uint8_t *)(thread + 0x73);
    uint8_t previous = *process_type;
    xsdk_log_write("Retro activity probe original process type: %u", (unsigned)previous);
    HANDLE plugin;
    *process_type = 2;
    status = load(path, 8, 0, &plugin);
    *process_type = previous;
    xsdk_log_write("Retro activity probe loader status: 0x%08X", (unsigned)status);
    return (unsigned)status;
}

unsigned activity_probe_load(void)
{
    const char *image = ExLoadedImageName;
    if (!image)
        return STATUS_OBJECT_NAME_INVALID;
    const char *slash = strrchr(image, '\\');
    if (!slash)
        slash = strrchr(image, '/');
    if (!slash)
        return STATUS_OBJECT_NAME_INVALID;
    char path[256];
    size_t prefix = (size_t)(slash - image + 1);
    static const char name[] = "retro-presence4.xex";
    if (prefix + sizeof(name) > sizeof(path))
        return STATUS_OBJECT_NAME_INVALID;
    memcpy(path, image, prefix);
    memcpy(path + prefix, name, sizeof(name));
    return activity_plugin_load_path(name, path);
}
