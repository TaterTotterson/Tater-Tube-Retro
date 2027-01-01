#include "ui.h"
#include "display.h"
#include "emulators.h"
#include "http.h"
#include "presence.h"
#include "xbox_install.h"
#include "bundles.h"

#include <SDL.h>
#include <errno.h>
#include <hal/xbox.h>
#include <nxdk/mount.h>
#include <string.h>
#include <usbh_lib.h>
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>

#define STELLAR_XBE "stellar\\attach.xbe"
#define STELLAR_INI APP_FILE("stellar\\attach.ini")
#define STELLAR_TEMP APP_FILE("stellar\\attach.tmp")

static bool xbe_title(const char *path, unsigned long *title)
{
    FILE *file = fopen(path, "rb");
    if (!file)
        return false;
    char magic[4];
    bool valid = fread(magic, 1, sizeof(magic), file) == sizeof(magic) &&
                 !memcmp(magic, "XBEH", sizeof(magic));
    if (valid && title) {
        // The XBE certificate pointer is relative to the image base.
        uint32_t base, certificate, id;
        valid = !fseek(file, 0x104, SEEK_SET) && fread(&base, sizeof(base), 1, file) == 1 &&
                !fseek(file, 0x118, SEEK_SET) &&
                fread(&certificate, sizeof(certificate), 1, file) == 1 &&
                certificate >= base && certificate - base <= 1024 * 1024 &&
                !fseek(file, (long)(certificate - base + 8), SEEK_SET) &&
                fread(&id, sizeof(id), 1, file) == 1;
        if (valid)
            *title = id;
    }
    fclose(file);
    return valid;
}

static bool xbe_exists(const char *path)
{
    return xbe_title(path, NULL);
}

static bool set_launch_page(const char *path, DWORD type)
{
    size_t length = strlen(path);
    if (length >= sizeof(LaunchDataPage->Header.szLaunchPath))
        return false;
    const char *separator = strrchr(path, '\\');
    if (!separator)
        return false;
    if (!LaunchDataPage)
        LaunchDataPage = MmAllocateContiguousMemory(0x1000);
    if (!LaunchDataPage)
        return false;
    MmPersistContiguousMemory(LaunchDataPage, 0x1000, TRUE);
    memset(LaunchDataPage, 0, 0x1000);
    LaunchDataPage->Header.dwLaunchDataType = type;
    memcpy(LaunchDataPage->Header.szLaunchPath, path, length + 1);
    LaunchDataPage->Header.szLaunchPath[separator - path] = ';';
    return true;
}

static void xport_launch(const char *path, unsigned long title, const EmulatorLaunch *data)
{
    // Native XDK emulators expect LDT_TITLE with the receiving title's ID.
    if (!set_launch_page(path, LDT_TITLE))
        return;
    LaunchDataPage->Header.dwTitleId = title;
    memcpy(LaunchDataPage->LaunchData, data, sizeof(*data));
    prepare_launch();
    HalReturnToFirmware(HalQuickRebootRoutine);
}

static bool prepare_surreal(EmulatorLaunch *data, unsigned long title, const char *key)
{
    const char *basename = strrchr(data->rom, '\\');
    // Surreal64 builds the absolute ROM name in a 256-byte buffer.
    if (!basename || (size_t)(basename + 1 - data->rom) + 42 >= 256)
        return false;
    if (!nxIsDriveMounted('E') && !nxMountDrive('E', "\\Device\\Harddisk0\\Partition1"))
        return false;
    char dir[32], path[64], temp[64], backup[64], rom_directory[256];
    snprintf(dir, sizeof(dir), "E:\\TDATA\\%08lx", title);
    CreateDirectoryA(dir, NULL);
    snprintf(path, sizeof(path), "%s\\surreal-ce.ini", dir);
    snprintf(temp, sizeof(temp), "%s\\tater-surreal.tmp", dir);
    snprintf(backup, sizeof(backup), "%s\\tater-surreal.bak", dir);
    memcpy(rom_directory, data->rom, (size_t)(basename - data->rom) + 1);
    rom_directory[basename - data->rom + 1] = 0;

    // The launcher chooses 720p using console flags, independently of Tater's mode.
    bool hd = display_available() & (1u << DISPLAY_720P);
    const char *skin = !hd ? "Default"
                       : exists(APP_FILE("n64\\Skins\\64 Crew HD\\Skin.ini")) ? "64 Crew HD" : NULL;

    // Recover the previous profile if an earlier write was interrupted.
    if (!exists(path) && exists(backup) && rename(backup, path))
        return false;
    FILE *previous = fopen(path, "rb");
    if (!previous && errno != ENOENT)
        return false;
    FILE *updated = fopen(temp, "wb");
    bool ok = updated && surreal_profile(previous, updated, rom_directory, skin);
    bool had_profile = previous != NULL;
    if (previous)
        fclose(previous);
    if (updated && fclose(updated))
        ok = false;
    if (ok && had_profile) {
        remove(backup);
        ok = rename(path, backup) == 0;
    }
    if (!ok) {
        remove(temp);
        return false;
    }
    if (rename(temp, path)) {
        if (had_profile)
            rename(backup, path);
        remove(temp);
        return false;
    }
    remove(backup);

    // The command-line handler reads the per-game settings before setting the
    // ROM key itself, so prime the title's history with the selected ROM.
    snprintf(path, sizeof(path), "%s\\Tmp.ini", dir);
    FILE *history = fopen(path, "wb");
    if (!history)
        return false;
    ok = fprintf(history, "[History]\r\nromname=Tater Tube Retro\r\nromCRC=%s\r\n", key) > 0;
    if (fclose(history) || !ok)
        return false;

    // Surreal64 matches the filename in its scanned ROM list.
    memmove(data->rom, basename + 1, strlen(basename + 1) + 1);
    return true;
}

bool stellar_mount_available(void)
{
    ANSI_STRING path;
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK io;
    HANDLE directory;
    // This is Stellar's public filesystem device path, not a BIOS settings interface.
    RtlInitAnsiString(&path, "\\Device\\Network\\net0\\");
    InitializeObjectAttributes(&attributes, &path, OBJ_CASE_INSENSITIVE, NULL, NULL);
    NTSTATUS status = NtOpenFile(&directory, FILE_LIST_DIRECTORY | SYNCHRONIZE, &attributes,
                                 &io, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(status))
        return false;
    NtClose(directory);
    return true;
}

static bool write_stellar_config(const Game *game)
{
    FILE *file = fopen(STELLAR_TEMP, "wb");
    if (!file)
        return false;
    bool ok = stellar_config(file, game);
    if (fclose(file))
        ok = false;
    if (ok) {
        // This directory belongs to the Tater instance of the Stellar helper.
        remove(STELLAR_INI);
        ok = rename(STELLAR_TEMP, STELLAR_INI) == 0;
    }
    if (!ok)
        remove(STELLAR_TEMP);
    return ok;
}

static bool current_app_folder(char *folder, size_t capacity)
{
    if (!XeImageFileName->Length || XeImageFileName->Length >= capacity)
        return false;
    memcpy(folder, XeImageFileName->Buffer, XeImageFileName->Length);
    folder[XeImageFileName->Length] = '\0';
    char *name = strrchr(folder, '\\');
    if (!name)
        return false;
    *name = '\0';
    return true;
}

void write_app_checkpoint(const char *filename, const char *stage)
{
    char path[420];
    if (!current_app_folder(path, sizeof(path) - strlen(filename) - 1))
        return;
    strcat(path, "\\");
    strcat(path, filename);
    // Use the native path so the same file is reachable after D: is remapped.
    ANSI_STRING name;
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK io;
    HANDLE log;
    RtlInitAnsiString(&name, path);
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    NTSTATUS status = NtCreateFile(&log, FILE_WRITE_DATA | SYNCHRONIZE, &attributes, &io, NULL,
                                   FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OVERWRITE_IF,
                                   FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH);
    if (!NT_SUCCESS(status))
        return;
    LARGE_INTEGER offset = {0};
    NtWriteFile(log, NULL, NULL, NULL, &io, (void *)stage, (ULONG)strlen(stage), &offset);
    NtClose(log);
}

static void stellar_launch_checkpoint(const char *stage)
{
    write_app_checkpoint("stellar-launch.log", stage);
}

static void xbe_launch_checkpoint(const char *stage)
{
    write_app_checkpoint("xbe-launch.log", stage);
}

static const char *launch_stellar_xbe(const char *path)
{
    const char *name = strrchr(path, '\\');
    char directory[380], previous[380];
    if (!name || (size_t)(name - path) >= sizeof(directory))
        return "The Stellar helper path is too long.";
    memcpy(directory, path, (size_t)(name - path));
    directory[name - path] = '\0';
    if (!current_app_folder(previous, sizeof(previous)))
        return "Could not find the current Xbox app folder.";

    // Stellar reads D:\attach.ini. Point D: at the helper's folder before
    // rebooting, as XBMC does when launching the same executable.
    prepare_game_handoff(stellar_launch_checkpoint);
    stellar_launch_checkpoint("Mapping the Stellar helper drive");
    if (!nxUnmountDrive('D'))
        return "Could not release the Xbox app drive.";
    if (nxMountDrive('D', directory)) {
        stellar_launch_checkpoint("Stopping the Xbox Ethernet driver");
        stop_network_for_launch();
        stellar_launch_checkpoint("Stopping the Xbox USB controller driver");
        SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
        usbh_core_deinit();
        stellar_launch_checkpoint("Starting the Stellar helper");
        XLaunchXBE(path);
        // The network and controller drivers are stopped. Return to a fresh
        // dashboard instance if the loader unexpectedly returns.
        stellar_launch_checkpoint("Stellar launch returned to Retro");
        XLaunchXBE(NULL);
        HalReturnToFirmware(HalRebootRoutine);
    }
    if (!nxMountDrive('D', previous))
        XLaunchXBE(NULL);
    stellar_launch_checkpoint("Stellar launch returned to Retro");
    return "Stellar did not start.";
}

static const char *arcade_target(const char *path, const Emulator *emu)
{
    const char *fallback = !strcmp(emu->id, "neogeo") &&
                                   xbe_exists(APP_FILE("fbl\\NeoGeoCPS2.xbe"))
                               ? "NeoGeoCPS2.xbe" : "default.xbe";
    const char *name = strrchr(path, '/');
    if (!name)
        return fallback;
    ++name;
    FILE *map = fopen(APP_FILE("fbl\\drivers.tsv"), "rb");
    if (!map)
        return fallback;
    static const char *const engines[] = {
        "default.xbe", "NeoGeoCPS2.xbe", "Cave.xbe", "Dataeast.xbe", "Irem.xbe", "Konami.xbe",
        "New.xbe", "Psykio.xbe", "Sega.xbe", "Seibu.xbe", "Taito.xbe", "Toaplan.xbe", "Xtra.xbe",
    };
    const char *target = NULL;
    char line[100];
    while (fgets(line, sizeof(line), map)) {
        line[strcspn(line, "\r\n")] = 0;
        char *tab = strchr(line, '\t');
        if (!tab)
            continue;
        *tab++ = 0;
        if (SDL_strcasecmp(line, name))
            continue;
        for (unsigned i = 0; i < sizeof(engines) / sizeof(*engines); ++i) {
            if (!SDL_strcasecmp(engines[i], tab)) {
                target = engines[i];
                break;
            }
        }
        break;
    }
    fclose(map);
    return target;
}

const char *launch_rom(const Game *game, const char *system, const char *id)
{
    char app_image[350];
    if (XeImageFileName->Length >= sizeof(app_image))
        return "The Tater install path is too long.";
    memcpy(app_image, XeImageFileName->Buffer, XeImageFileName->Length);
    app_image[XeImageFileName->Length] = '\0';
    char *filename = strrchr(app_image, '\\');
    if (!filename)
        return "Could not find the Tater install folder.";

    const Emulator *emu = emulator_for(system);
    if (!emu)
        return "This Xbox emulator is unavailable.";
    char xbe[80], path[300];
    if (game->system == STELLAR) {
        strcpy(xbe, STELLAR_XBE);
    } else {
        const char *folder = emu->folder;
        if (!strcmp(emu->id, "psx") && pcsxbox_v25_installed())
            folder = "psx25";
        const char *entry = emu->media == ARCADE_SET ? arcade_target(game->path, emu) : "default.xbe";
        if (!entry)
            return "This arcade ROM set is unavailable in Final Burn Legends.";
        snprintf(xbe, sizeof(xbe), "%s\\%s", folder, entry);
    }
    snprintf(path, sizeof(path), APP_FILE("%s"), xbe);
    unsigned long target_title = 0;
    if (!xbe_title(path, game->system == STELLAR ? NULL : &target_title))
        return game->system == STELLAR ? "Add the official helper in stellar/attach.xbe."
                                       : "Install the Xbox emulator in the system folder.";
    char launch_path[380];
    int size = snprintf(launch_path, sizeof(launch_path), "%.*s%s", (int)(filename + 1 - app_image),
                        app_image, xbe);
    if (size < 0 || (size_t)size >= sizeof(launch_path))
        return "The emulator install path is too long.";

    if (game->system == STELLAR) {
        if (!write_stellar_config(game))
            return "Could not save the Stellar launch settings.";
        draw_stellar_loading(game->title);
        SDL_Delay(500);
        return launch_stellar_xbe(launch_path);
    }

    EmulatorLaunch data;
    if (!emulator_launch_data(&data, game, app_image))
        return "Install Tater on E:, F: or G: to launch ROMs.";
    snprintf(path, sizeof(path), APP_FILE("%s"), game->path);
    slash(path);
    FILE *rom = fopen(path, "rb");
    if (!rom)
        return "This ROM is missing. Copy the full game library folder.";
    char n64_key[9];
    bool ready = emu->media != NINTENDO64 || n64_header_key(rom, n64_key);
    fclose(rom);
    if (!ready)
        return "Could not prepare the N64 game. Use an uncompressed N64 ROM.";
    if (emu->media == NINTENDO64 && !prepare_surreal(&data, target_title, n64_key))
        return "Could not update Surreal64's launcher settings.";
    if (emu->media == ARCADE_SET) {
        // Final Burn Legends takes a driver name. Its ROM directory is configured separately.
        const char *name = strrchr(game->path, '/') + 1;
        size_t length = strlen(name);
        if (length < 5 || length - 4 >= sizeof(data.rom))
            return "Invalid arcade ROM name.";
        memcpy(data.rom, name, length - 4);
        data.rom[length - 4] = 0;
    }
    xbox_rom_played(game->path);
    xbox_bundle_played(game->path);
    xbox_presence_launch(id, game->title, system, launch_path, game->path);
    draw_game_launch(game->title, "ROM", "Starting emulator...");
    xport_launch(launch_path, target_title, &data);
    xbox_presence_cancel_launch();
    return "The emulator did not start.";
}

const char *launch_game(const Game *game)
{
    return launch_rom(game, "snes", NULL);
}

static const char *launch_game_xbe(const char *file, const char *absolute, const char *id, const char *title)
{
    if (!xbe_exists(file))
        return "The file is missing or is not an Xbox executable.";
    char directory[sizeof(LaunchDataPage->Header.szLaunchPath)];
    if (strlen(absolute) >= sizeof(directory))
        return "The Xbox path is too long to launch.";
    const char *name = strrchr(absolute, '\\');
    if (!name || name == absolute || !name[1])
        return "Could not find the Xbox game's folder.";
    if (!SDL_strcasecmp(name + 1, "attach.xbe"))
        return launch_stellar_xbe(absolute);

    char previous[sizeof(directory)], boot_path[sizeof(directory)];
    if (!current_app_folder(previous, sizeof(previous)))
        return "Could not find the current Xbox app folder.";
    size_t length = name - absolute;
    memcpy(directory, absolute, length);
    directory[length] = '\0';
    snprintf(boot_path, sizeof(boot_path), "D:\\%s", name + 1);

    if (title)
        xbox_presence_launch(id, title, "xbox", absolute, "");
    prepare_game_handoff(xbe_launch_checkpoint);
    // Xbox games can use D: for their data files when launched from the HDD.
    xbe_launch_checkpoint("Mapping D: to the Xbox game folder");
    if (!nxUnmountDrive('D'))
    {
        xbox_presence_cancel_launch();
        return "Could not release the Xbox app drive.";
    }
    const char *error = "Could not open the Xbox game through its D: drive.";
    if (nxMountDrive('D', directory)) {
        xbe_launch_checkpoint("Checking the executable through D:");
        if (xbe_exists(boot_path)) {
            // Start the title with no launch payload, as when started by XBMC.
            if (set_launch_page(absolute, LDT_NONE)) {
                xbe_launch_checkpoint("Launching Xbox game without title data");
                HalReturnToFirmware(HalQuickRebootRoutine);
            }
            error = "Xbox title did not start.";
        }
        xbe_launch_checkpoint(error);
        if (!nxUnmountDrive('D')) {
            xbox_presence_cancel_launch();
            XLaunchXBE(NULL);
            return "Could not release the Xbox game drive.";
        }
    }
    if (!nxMountDrive('D', previous)) {
        xbox_presence_cancel_launch();
        XLaunchXBE(NULL);
        return "Could not restore the Retro app drive.";
    }
    xbox_presence_cancel_launch();
    return error;
}

const char *launch_xbe(const char *file, const char *absolute)
{
    return launch_game_xbe(file, absolute, NULL, NULL);
}

static const char *launch_hdd_xbe(const char *path, const char *id, const char *title)
{
    char target[300];
    int n = snprintf(target, sizeof(target), "\\Device\\Harddisk0\\Partition%d%s",
                     path[0] == 'E'   ? 1
                     : path[0] == 'F' ? 6
                                      : 7,
                     path + 2);
    if (n < 0 || n >= (int)sizeof(target))
        return "The Xbox path is too long.";
    return launch_game_xbe(path, target, id, title);
}

const char *launch_shortcut(const char *path, const char *title)
{
    if (!*path || !strchr("EFG", path[0]) || strncmp(path + 1, ":\\Games\\", 8) ||
        strstr(path, ".."))
        return "The Xbox game shortcut is missing.";
    return launch_hdd_xbe(path, NULL, title);
}

const char *launch_cached_xbox(const char *path, const char *id, const char *title)
{
    const char *prefix = ":\\TaterXbox\\tt-";
    size_t start = strlen(prefix) + 1;
    if (!*path || !strchr("EFG", path[0]) || strncmp(path + 1, prefix, start - 1) ||
        strspn(path + start, "0123456789abcdef") != 32 ||
        strcmp(path + start + 32, "\\game\\default.xbe"))
        return "Invalid Xbox game installation path.";
    return launch_hdd_xbe(path, id, title);
}

const char *launch_pc(void)
{
    if (!xbe_exists(APP_FILE("pclink\\default.xbe")))
        return "Install the original Xbox Sunshine app in pclink.";
    char path[380];
    if (XeImageFileName->Length > 340)
        return "App path too long.";
    memcpy(path, XeImageFileName->Buffer, XeImageFileName->Length);
    path[XeImageFileName->Length] = 0;
    char *slash = strrchr(path, '\\');
    if (!slash)
        return "Could not locate PC Link.";
    strcpy(slash + 1, "pclink\\default.xbe");
    prepare_launch();
    XLaunchXBE(path);
    return "PC Link did not start.";
}
