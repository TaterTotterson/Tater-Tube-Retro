#include "client.hpp"
#include "boot_logo.hpp"
#include "ftp.h"
#include "github_update.hpp"
#include "support_update.hpp"
#include "game_storage.hpp"
#include "homebrew_apps.hpp"
#include "home_boot.hpp"
#include "installer.hpp"
#include "music_player.hpp"
#include "offline_sync.hpp"
#include "offline_history.hpp"
#include "picks_voice.hpp"
#include "switch_ui_bridge.h"
#include "update.hpp"
#include "video_player.hpp"

#include <SDL2/SDL.h>
#include <switch.h>

#include <algorithm>
#include <atomic>
#include <arpa/inet.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cctype>
#include <dirent.h>
#include <set>
#include <string>
#include <ctime>
#include <sys/stat.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

#include "menu_sounds.h"

namespace {

constexpr const char *kSettings = "sdmc:/switch/tater-tube-retro/pairing.txt";
constexpr const char *kActivityPid = "sdmc:/switch/tater-tube-retro/activity-running.pid";
constexpr const char *kOptions = "sdmc:/switch/tater-tube-retro/options.txt";
} // namespace

extern "C" {
// The HOME version is launched as a native NSO applet. NRO loaders override
// this from their environment, while a native applet needs it explicitly.
u32 __nx_applet_type = AppletType_LibraryApplet;
TimeServiceType __nx_time_service_type = TimeServiceType_Menu;
u32 __nx_fs_num_sessions = 1;
size_t __nx_heap_size = 296u * 1024u * 1024u;
void __libnx_init_time(void);
void __libnx_init_cwd(void);
void __nx_win_init(void);
void __attribute__((weak)) userAppInit(void);

void __appInit(void) {
    Result rc = smInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);
    rc = fsInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);
    rc = fsdevMountSdmc();
    if (R_FAILED(rc)) diagAbortWithResult(rc);
    if (hosversionGet() == 0) {
        rc = setsysInitialize();
        if (R_SUCCEEDED(rc)) {
            SetSysFirmwareVersion firmware{};
            if (R_SUCCEEDED(setsysGetFirmwareVersion(&firmware)))
                hosversionSet(MAKEHOSVERSION(firmware.major, firmware.minor, firmware.micro));
            setsysExit();
        }
    }
    rc = appletInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);
    if (__nx_applet_type != static_cast<u32>(AppletType_None)) {
        rc = hidInitialize();
        if (R_FAILED(rc)) diagAbortWithResult(rc);
    }
    rc = timeInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);
    __libnx_init_time();
    __libnx_init_cwd();
    __nx_win_init();
    if (userAppInit) userAppInit();
}
}

namespace {
constexpr int kRows = 9;
using WorkerThread = SDL_Thread;

WorkerThread *start_worker(int (*function)(void *), void *argument) {
    return SDL_CreateThread(function, "tater-worker", argument);
}

void finish_worker(WorkerThread *&thread) {
    if (!thread) return;
    SDL_WaitThread(thread, nullptr);
    thread = nullptr;
}

constexpr const char *kAccentNames[] = {"Orange", "Cyan", "Green", "Pink",
                                        "Red", "Blue", "Amber", "White"};
constexpr const char *kSoundNames[] = {"Sunset Arcade", "Channel 03", "Haunted Tape",
                                       "Rental Night", "Soft Touch", "Star Cadet", "Off"};
enum { kCueMove, kCueSelect, kCueBack, kCuePage, kCueCount, kSoundOff = 6 };
enum class SettingsPage { Root, Server, Features, Colors, Sounds, Display, Controls, Files, Homebrew };
enum class Navigation { None, Up, Down, PageBack, PageForward, FastBack, FastForward };
constexpr unsigned kHomeFeatures = 0x7fu;

struct NavigationRepeat {
    Navigation held = Navigation::None;
    uint32_t next = 0;
};

Navigation navigation_button(u64 buttons) {
    if (buttons & HidNpadButton_ZL) return Navigation::FastBack;
    if (buttons & HidNpadButton_ZR) return Navigation::FastForward;
    if (buttons & HidNpadButton_L) return Navigation::PageBack;
    if (buttons & HidNpadButton_R) return Navigation::PageForward;
    if (buttons & HidNpadButton_AnyUp) return Navigation::Up;
    if (buttons & HidNpadButton_AnyDown) return Navigation::Down;
    if (buttons & HidNpadButton_AnyLeft) return Navigation::PageBack;
    if (buttons & HidNpadButton_AnyRight) return Navigation::PageForward;
    return Navigation::None;
}

Navigation navigation_step(NavigationRepeat &repeat, u64 pressed, u64 held, uint32_t now) {
    const Navigation current = navigation_button(held);
    const Navigation fresh = navigation_button(pressed);
    if (current == Navigation::None) {
        repeat.held = Navigation::None;
        return Navigation::None;
    }
    if (fresh != Navigation::None || current != repeat.held) {
        repeat.held = current;
        repeat.next = now + 320;
        return fresh != Navigation::None ? fresh : current;
    }
    if (!SDL_TICKS_PASSED(now, repeat.next)) return Navigation::None;
    repeat.next = now + 95;
    return current;
}

struct StatusServices {
    bool network = false, battery = false;
    uint32_t next_poll = 0;
};

int wireless_controller_level(const PadState &pad)
{
    constexpr HidNpadIdType id = HidNpadIdType_No1;
    if (!padIsNpadActive(&pad, id)) return -1;
    const u32 style = hidGetNpadStyleSet(id);
    if (style & HidNpadStyleTag_NpadJoyDual) {
        HidNpadJoyDualState state{};
        if (!hidGetNpadStatesJoyDual(id, &state, 1)) return -1;
        HidPowerInfo left{}, right{};
        hidGetNpadPowerInfoSplit(id, &left, &right);
        int level = -1;
        if ((state.attributes & HidNpadAttribute_IsLeftConnected) &&
            !(state.attributes & HidNpadAttribute_IsLeftWired))
            level = int(left.battery_level);
        if ((state.attributes & HidNpadAttribute_IsRightConnected) &&
            !(state.attributes & HidNpadAttribute_IsRightWired))
            level = level < 0 ? int(right.battery_level) :
                    std::min(level, int(right.battery_level));
        return level >= 0 && level <= 4 ? level : -1;
    }

    HidNpadCommonState state{};
    size_t samples = 0;
    if (style & HidNpadStyleTag_NpadJoyLeft)
        samples = hidGetNpadStatesJoyLeft(id, &state, 1);
    else if (style & HidNpadStyleTag_NpadJoyRight)
        samples = hidGetNpadStatesJoyRight(id, &state, 1);
    else if (style & HidNpadStyleTag_NpadFullKey)
        samples = hidGetNpadStatesFullKey(id, &state, 1);
    if (!samples || !(state.attributes & HidNpadAttribute_IsConnected) ||
        (state.attributes & HidNpadAttribute_IsWired)) return -1;
    HidPowerInfo power{};
    hidGetNpadPowerInfoSingle(id, &power);
    return power.battery_level <= 4 ? int(power.battery_level) : -1;
}

void poll_system_status(StatusServices &services, const PadState &pad)
{
    const uint32_t now = SDL_GetTicks();
    if (services.next_poll && !SDL_TICKS_PASSED(now, services.next_poll)) return;
    services.next_poll = now + 3000;
    int network = 0, wifi_bars = -1, battery = -1;
    bool charging = false;
    if (services.network) {
        NifmInternetConnectionType type{};
        NifmInternetConnectionStatus state{};
        u32 strength = 0;
        if (R_SUCCEEDED(nifmGetInternetConnectionStatus(&type, &strength, &state))) {
            if (type == NifmInternetConnectionType_WiFi) {
                network = 1;
                wifi_bars = int(std::min(strength, u32(3)));
            } else if (type == NifmInternetConnectionType_Ethernet) {
                network = 2;
            }
        }
    }
    if (services.battery) {
        u32 percent = 0;
        if (R_SUCCEEDED(psmGetBatteryChargePercentage(&percent)))
            battery = int(std::min(percent, u32(100)));
        PsmChargerType charger{};
        if (R_SUCCEEDED(psmGetChargerType(&charger)))
            charging = charger == PsmChargerType_EnoughPower ||
                       charger == PsmChargerType_LowPower;
    }
    switch_ui_set_status(network, wifi_bars, battery, charging,
                         wireless_controller_level(pad));
}

struct View {
    std::string title;
    std::vector<tater::Entry> entries;
    int selected = 0;
    int scroll = 0;
    std::string batch_id, watch_id, game_id;
    int pick_watch = -1, pick_play = -1;
};

struct Task {
    SDL_mutex *mutex = nullptr;
    WorkerThread *thread = nullptr;
    bool running = false;
    bool done = false;
    bool pairing = false;
    bool checking_package = false;
    bool installing = false;
    bool downloading_rom = false;
    bool picks = false;
    bool preparing_stream = false;
    std::atomic_bool cancel{false};
    unsigned generation = 0;
    std::string address, token, pin, path, array, title, paired_token;
    tater::Entry package;
    tater::Result result;
    tater::PicksResult picks_result;
    tater::PackageInfo package_result;
    tater::BundleResult bundle_result;
    tater::InstallResult install_result;
    tater::RomDownload rom_result;
    tater::InstallProgress progress;
};

struct ArtTask {
    SDL_mutex *mutex = nullptr;
    WorkerThread *thread = nullptr;
    bool running = false;
    bool done = false;
    std::string address, token, url;
    std::vector<unsigned char> bytes;
};

struct LinkTask {
    WorkerThread *thread = nullptr;
    std::atomic_bool done{false};
    tater::TaterLinkStatus result;
    std::string address, token;
};

struct GithubTask {
    WorkerThread *thread = nullptr;
    std::atomic_bool done{false};
    bool manual = false;
    tater::GithubUpdate result;
};

struct SupportTask {
    WorkerThread *thread = nullptr;
    std::atomic_bool done{false};
    tater::GithubUpdate update;
    tater::UpdateResult result;
};

struct VoiceTask {
    WorkerThread *thread = nullptr;
    std::atomic_bool done{false}, cancel{false};
    std::string address, token, batch_id, watch_id, game_id;
    std::string failure;
};

struct PickArtTask {
    WorkerThread *thread = nullptr;
    std::atomic_bool done{false};
    std::string address, token, batch_id, watch_id, game_id;
    tater::PickArtResult result;
};

struct OfflineTask {
    WorkerThread *thread = nullptr;
    SDL_mutex *mutex = nullptr;
    std::atomic_bool cancel{false};
    std::atomic_bool done{false};
    std::string address, token, phase, message, title;
    uint64_t received = 0, total = 0;
    size_t index = 0, count = 0;
    std::vector<tater::OfflineSelection> items;
};

struct OfflineTitleTask {
    WorkerThread *thread = nullptr;
    std::atomic_bool done{false};
    std::atomic_bool cancel{false};
    std::string address, token;
    std::vector<std::string> systems;
};

struct HistoryTask {
    WorkerThread *thread = nullptr;
    std::atomic_bool running{false};
    std::string address, token;
    uint32_t next_at = 0;
};

struct App {
    SDL_Window *window = nullptr;
    SDL_Renderer *renderer = nullptr;
    SDL_Texture *ui_texture = nullptr;
    std::string address, token, pin, notice;
    std::string support_busy;
    std::string shown_notice;
    uint32_t notice_since = 0;
    std::vector<View> stack;
    Task task;
    ArtTask art_task;
    LinkTask link_task;
    GithubTask github_task;
    SupportTask support_task;
    tater::GithubUpdate github_update;
    VoiceTask voice_task;
    PickArtTask pick_art_task;
	OfflineTask offline_task;
    OfflineTitleTask offline_title_task;
    HistoryTask history_task;
    bool picks_linked = false;
    uint32_t link_next_at = 0, pick_art_due = 0;
    uint32_t github_next_at = 0;
    std::string support_attempted_version;
    std::string pick_art_watch, pick_art_game;
    std::string pick_art_drawn_watch, pick_art_drawn_game;
    std::vector<std::pair<std::string, std::vector<unsigned char>>> pick_art_cache;
    std::string selected_art;
    uint32_t art_due = 0;
    std::vector<std::pair<std::string, std::vector<unsigned char>>> art_cache;
    unsigned generation = 0;
    bool settings = false;
    bool ftp_settings = false;
    bool update_settings = false;
    SettingsPage settings_page = SettingsPage::Root;
    unsigned home_features = kHomeFeatures;
    unsigned sound_pack = 0;
    SDL_AudioDeviceID menu_audio = 0;
    std::string file_path = "sdmc:/";
    std::vector<tater::Entry> file_entries;
    int file_selected = 0;
    int file_scroll = 0;
    std::string running_nro_path;
    bool ftp_enabled = false;
    bool home_boot = false;
    bool boot_logo = false;
    bool game_activity = false;
    bool launch_pending = false;
    std::string launch_title;
    std::string launch_badge, launch_detail;
    uint32_t launch_since = 0;
    uint32_t launch_status_checked = 0;
    unsigned accent = 0;
    std::string ftp_password, ftp_status = "Off", ftp_address;
    uint32_t ftp_check_at = 0;
    int ftp_selected = 0;
    int ftp_scroll = 0;
    int update_selected = 0;
    int update_scroll = 0;
    char confirm_update = 0;
    bool confirm_home_boot = false;
    bool confirm_boot_logo = false;
    bool confirm_game_activity = false;
    bool confirm_clear_offline = false;
    bool confirm_install = false;
    tater::Entry pending_package;
    tater::PackageInfo pending_info;
    tater::BundleResult pending_bundle;
    int home_selected = 0;
    int home_scroll = 0;
    int setting_selected = 0;
    int setting_scroll = 0;
    bool running = true;
};

void draw(App &app);

bool file_list_page(const App &app) {
    return app.settings_page == SettingsPage::Files ||
           app.settings_page == SettingsPage::Homebrew;
}

bool save_options(const App &app) {
    FILE *file = std::fopen(kOptions, "wb");
    if (!file) return false;
    const bool wrote = std::fprintf(file, "%d\n%s\n%u\n%u\nPACK %u\n", app.ftp_enabled ? 1 : 0,
                                    app.ftp_password.c_str(), app.accent,
                                    app.home_features, app.sound_pack) > 0;
    return std::fclose(file) == 0 && wrote;
}

void load_options(App &app) {
    mkdir("sdmc:/switch", 0755);
    mkdir("sdmc:/switch/tater-tube-retro", 0755);
    FILE *file = std::fopen(kOptions, "rb");
    int enabled = 0;
    char password[20]{};
    if (file) {
        if (std::fscanf(file, "%d %19s", &enabled, password) == 2 && std::strlen(password) == 8) {
            bool digits = true;
            for (char c : std::string(password)) digits = digits && c >= '0' && c <= '9';
            if (digits) {
                app.ftp_enabled = enabled == 1;
                app.ftp_password = password;
            }
        }
        unsigned accent = 0;
        if (std::fscanf(file, "%u", &accent) == 1 && accent < 8)
            app.accent = accent;
        unsigned features = kHomeFeatures;
        if (std::fscanf(file, "%u", &features) == 1) app.home_features = features & kHomeFeatures;
        char sound_state[16]{};
        if (std::fscanf(file, "%15s", sound_state) == 1) {
            if (std::strcmp(sound_state, "PACK") == 0) {
                unsigned pack = 0;
                if (std::fscanf(file, "%u", &pack) == 1 && pack <= kSoundOff)
                    app.sound_pack = pack;
            } else if (std::strcmp(sound_state, "0") == 0) {
                app.sound_pack = kSoundOff;
            } else if (std::strcmp(sound_state, "1") == 0) {
                app.sound_pack = 0;
            }
        }
        std::fclose(file);
    }
    if (app.ftp_password.empty()) {
        uint32_t value = 0;
        randomGet(&value, sizeof(value));
        char generated[12];
        std::snprintf(generated, sizeof(generated), "%08u", value % 100000000u);
        app.ftp_password = generated;
        save_options(app);
    }
}

void refresh_ftp(App &app) {
    if (!app.ftp_enabled) {
        ftp_stop();
        app.ftp_status = "Off";
        app.ftp_address.clear();
        return;
    }
    const uint32_t ip = gethostid();
    char address[INET_ADDRSTRLEN]{};
    if (!ip || ip == htonl(INADDR_LOOPBACK) ||
        !inet_ntop(AF_INET, &ip, address, sizeof(address))) {
        ftp_stop();
        app.ftp_status = "Waiting for network";
        app.ftp_address.clear();
        return;
    }
    const std::string endpoint = std::string(address) + ":" + std::to_string(FTP_PORT);
    if (ftp_running() && app.ftp_address == endpoint) {
        app.ftp_status = "On";
        return;
    }
    ftp_stop();
    uint16_t port = FTP_PORT;
    if (!ftp_start(address, htonl(0xffffff00u), app.ftp_password.c_str(), &port)) {
        app.ftp_status = ftp_error();
        app.ftp_address.clear();
        return;
    }
    app.ftp_address = std::string(address) + ":" + std::to_string(port);
    app.ftp_status = "On";
}

void menu_cue(App &app, unsigned cue) {
    if (app.sound_pack >= kSoundOff || cue >= kCueCount || app.voice_task.thread) return;
    if (!app.menu_audio) {
        SDL_AudioSpec format{};
        format.freq = 48000;
        format.format = AUDIO_S16SYS;
        format.channels = 1;
        format.samples = 1024;
        app.menu_audio = SDL_OpenAudioDevice(nullptr, 0, &format, nullptr, 0);
        if (!app.menu_audio) return;
        SDL_PauseAudioDevice(app.menu_audio, 0);
    }
    const auto &clip = menu_clips[app.sound_pack][cue];
    SDL_ClearQueuedAudio(app.menu_audio);
    SDL_QueueAudio(app.menu_audio, clip.data, clip.count * sizeof(int16_t));
}

void release_menu_audio(App &app) {
    if (!app.menu_audio) return;
    SDL_ClearQueuedAudio(app.menu_audio);
    SDL_CloseAudioDevice(app.menu_audio);
    app.menu_audio = 0;
}

bool save_pairing(const App &app) {
    mkdir("sdmc:/switch", 0755);
    mkdir("sdmc:/switch/tater-tube-retro", 0755);
    const std::string part = std::string(kSettings) + ".part";
    FILE *file = std::fopen(part.c_str(), "wb");
    if (!file) return false;
    const bool wrote = std::fprintf(file, "%s\n%s\n", app.address.c_str(), app.token.c_str()) > 0;
    const bool closed = std::fclose(file) == 0;
    if (wrote && closed && std::rename(part.c_str(), kSettings) == 0) return true;
    std::remove(part.c_str());
    return false;
}

void load_pairing(App &app) {
    FILE *file = std::fopen(kSettings, "rb");
    if (!file) return;
    char address[32] = {}, token[80] = {}, extra = 0;
    const bool valid = std::fscanf(file, "%31s %79s", address, token) == 2 &&
                       std::fscanf(file, " %c", &extra) == EOF && std::feof(file);
    std::fclose(file);
    if (valid && tater::valid_address(address) && tater::valid_token(token)) {
        app.address = address;
        app.token = token;
    }
}

int history_main(void *opaque) {
    auto &task = *static_cast<HistoryTask *>(opaque);
    (void)tater::flush_history(task.address, task.token);
    task.running = false;
    return 0;
}

void poll_history(App &app) {
    auto &task = app.history_task;
    if (task.thread && !task.running) finish_worker(task.thread);
    const uint32_t now = SDL_GetTicks();
    if (task.thread || !tater::valid_address(app.address) ||
        !tater::valid_token(app.token) || (task.next_at && int32_t(now - task.next_at) < 0)) return;
    task.address = app.address;
    task.token = app.token;
    task.next_at = now + 15000;
    task.running = true;
    task.thread = start_worker(history_main, &task);
    if (!task.thread) task.running = false;
}

int task_main(void *opaque) {
    auto &task = *static_cast<Task *>(opaque);
    tater::Result result;
    std::string paired_token;
    if (task.picks) {
        task.picks_result = tater::fetch_picks(task.address, task.token);
        if (task.picks_result.ok) {
            std::vector<std::string> reasons;
            for (const auto &entry : task.picks_result.entries) reasons.push_back(entry.detail);
            tater::refresh_switch_game_status(task.picks_result.entries);
            for (size_t i = 0; i < reasons.size(); ++i)
                task.picks_result.entries[i].detail = std::move(reasons[i]);
        }
    } else if (task.preparing_stream) {
        result = tater::prepare_stream(task.address, task.token, task.package, task.cancel);
    } else if (task.downloading_rom) {
        task.rom_result = tater::download_rom(task.address, task.token, task.package, task.cancel,
            [&](uint64_t done, uint64_t total) {
                SDL_LockMutex(task.mutex);
                task.progress = {"Downloading ROM", done, total};
                SDL_UnlockMutex(task.mutex);
            });
    } else if (task.installing) {
        task.install_result = tater::install_switch_bundle(task.address, task.token, task.bundle_result,
            task.cancel, [&](const tater::InstallProgress &progress) {
                SDL_LockMutex(task.mutex);
                task.progress = progress;
                SDL_UnlockMutex(task.mutex);
            });
    } else if (task.checking_package) {
        task.bundle_result = tater::fetch_switch_bundle(task.address, task.token, task.package);
        if (task.bundle_result.ok)
            task.package_result = tater::inspect_nsp(task.address, task.token, task.package);
    }
    else if (task.pairing) result = tater::pair_server(task.address, task.pin, paired_token);
    else {
        result = tater::fetch_catalog(task.address, task.token, task.path, task.array);
        if (result.ok && task.array == "games" &&
            task.path.find("system=switch") != std::string::npos)
            tater::refresh_switch_game_status(result.entries);
    }
    SDL_LockMutex(task.mutex);
    task.result = std::move(result);
    task.paired_token = std::move(paired_token);
    task.done = true;
    SDL_UnlockMutex(task.mutex);
    return 0;
}

int offline_main(void *opaque) {
    auto &task = *static_cast<OfflineTask *>(opaque);
    const auto report = [&](const std::string &phase, uint64_t done, uint64_t total) {
        SDL_LockMutex(task.mutex);
        task.phase = phase;
        task.received = done;
        task.total = total;
        SDL_UnlockMutex(task.mutex);
    };
    size_t completed = 0;
    for (size_t i = 0; i < task.items.size() && !task.cancel; ++i) {
        const auto &entry = task.items[i].entry;
        SDL_LockMutex(task.mutex);
        task.index = i + 1;
        task.title = entry.title;
        task.phase = "Checking offline item";
        task.received = task.total = 0;
        SDL_UnlockMutex(task.mutex);
        std::string error;
        uint64_t bytes = entry.file_size;
        if (!entry.category_id.empty()) {
			const std::string local = tater::offline_media_file(entry);
			struct stat stored{};
			if (task.items[i].complete && !local.empty() && stat(local.c_str(), &stored) == 0 &&
				S_ISREG(stored.st_mode) && static_cast<uint64_t>(stored.st_size) == task.items[i].bytes) {
				tater::offline_cache_media_artwork(task.address, task.token, entry);
				++completed;
				continue;
			}
            const auto result = tater::offline_download_media(task.address, task.token, entry,
                task.cancel, report);
            if (!result.ok) error = result.message;
            else {
                bytes = result.bytes;
                tater::offline_cache_media_artwork(task.address, task.token, entry);
            }
        } else if (entry.system == "switch") {
            std::vector<tater::Entry> one{entry};
            if (!tater::refresh_switch_game_status(one)) error = "Could not check installed Switch games.";
            else if (!one[0].installed || one[0].pending_updates || one[0].pending_dlc) {
                const auto bundle = tater::fetch_switch_bundle(task.address, task.token, entry);
                if (!bundle.ok) error = bundle.message;
                else {
                    const auto result = tater::install_switch_bundle(task.address, task.token,
                        bundle, task.cancel, [&](const tater::InstallProgress &progress) {
                            report(progress.phase, progress.done, progress.total);
                        });
                    if (!result.ok) error = result.message;
                }
            }
            if (error.empty() && !tater::offline_complete(entry, bytes))
                error = "Could not save this game's offline selection.";
        } else {
            if (!tater::rom_installed(entry)) {
                const auto result = tater::download_rom(task.address, task.token, entry,
                    task.cancel, [&](uint64_t done, uint64_t total) {
                        report("Downloading ROM", done, total);
                    });
                if (!result.ok) error = result.message;
            }
            if (error.empty() && !tater::offline_complete(entry, bytes))
                error = "Could not save this ROM's offline selection.";
        }
        if (!error.empty()) {
            SDL_LockMutex(task.mutex);
            task.message = entry.title + ": " + error;
            SDL_UnlockMutex(task.mutex);
            break;
        }
        ++completed;
    }
    if (task.cancel) task.message = "Offline sync canceled.";
    else if (task.message.empty())
        task.message = "Offline sync complete: " + std::to_string(completed) + " items ready.";
    task.done = true;
    return 0;
}

bool start_offline_sync(App &app) {
    auto &task = app.offline_task;
    if (task.thread || app.task.running) return false;
    if (app.address.empty() || app.token.empty()) {
        app.notice = "Connect to Tater Tube Server before syncing.";
        return false;
    }
    task.items = tater::offline_selections();
    task.items.erase(std::remove_if(task.items.begin(), task.items.end(), [](const auto &item) {
        return !tater::offline_chosen(item);
    }), task.items.end());
    if (task.items.empty()) {
        app.notice = "Select a movie, episode, or game first.";
        return false;
    }
    task.address = app.address;
    task.token = app.token;
    task.index = 0;
    task.count = task.items.size();
    task.received = task.total = 0;
    task.message.clear();
    task.phase = "Preparing offline sync";
    task.cancel = false;
    task.done = false;
    task.thread = start_worker(offline_main, &task);
    if (!task.thread) {
        app.notice = "Could not start offline sync.";
        return false;
    }
    return true;
}

void poll_offline_sync(App &app) {
    auto &task = app.offline_task;
    if (!task.thread || !task.done) return;
    finish_worker(task.thread);
    SDL_LockMutex(task.mutex);
    app.notice = task.message;
    SDL_UnlockMutex(task.mutex);
    task.items.clear();
}

int art_main(void *opaque) {
    auto &task = *static_cast<ArtTask *>(opaque);
    std::vector<unsigned char> bytes;
    if (task.url.rfind("sdmc:/", 0) == 0) {
        FILE *file = std::fopen(task.url.c_str(), "rb");
        if (file) {
            if (std::fseek(file, 0, SEEK_END) == 0) {
                const long size = std::ftell(file);
                if (size > 0 && size <= 3 * 1024 * 1024 && std::fseek(file, 0, SEEK_SET) == 0) {
                    bytes.resize(static_cast<size_t>(size));
                    if (std::fread(bytes.data(), 1, bytes.size(), file) != bytes.size()) bytes.clear();
                }
            }
            std::fclose(file);
        }
    } else bytes = tater::fetch_artwork(task.address, task.token, task.url);
    SDL_LockMutex(task.mutex);
    task.bytes = std::move(bytes);
    task.done = true;
    SDL_UnlockMutex(task.mutex);
    return 0;
}

int link_main(void *opaque) {
    auto &task = *static_cast<LinkTask *>(opaque);
    task.result = tater::tater_link_status(task.address, task.token);
    task.done = true;
    return 0;
}

int github_main(void *opaque) {
    auto &task = *static_cast<GithubTask *>(opaque);
    task.result = tater::check_github_update(TATER_SWITCH_VERSION);
    task.done = true;
    return 0;
}

void poll_github(App &app) {
    GithubTask &task = app.github_task;
    if (task.thread && task.done) {
        finish_worker(task.thread);
        app.github_update = task.result;
        app.github_next_at = SDL_GetTicks() + (task.result.checked ? 6u * 60u * 60u * 1000u : 30000u);
        if (task.manual) {
            app.support_busy.clear();
            app.notice = task.result.message;
        }
        task.manual = false;
    }
    if (task.thread || app.link_task.thread ||
        (!task.manual && !app.address.empty() && !app.token.empty() &&
         !app.link_task.result.available && SDL_GetTicks() < 30000u) ||
        (app.github_next_at && !SDL_TICKS_PASSED(SDL_GetTicks(), app.github_next_at))) return;
    task.done = false;
    task.thread = start_worker(github_main, &task);
    if (task.thread) app.github_next_at = SDL_GetTicks() + 30000u;
}

int support_main(void *opaque) {
    auto &task = *static_cast<SupportTask *>(opaque);
    task.result = tater::download_github_support(task.update);
    task.done = true;
    return 0;
}

void poll_support(App &app) {
    SupportTask &task = app.support_task;
    if (task.thread && task.done) {
        finish_worker(task.thread);
        if (task.result.ok) {
            app.support_busy = "Installing Switch support";
            draw(app);
            SDL_Delay(50);
            const std::string error = tater::finish_switch_support_update(task.update.version);
            app.support_busy.clear();
            app.notice = error.empty() ?
                "Switch support updated. Fully restart to apply enabled options." : error;
        } else app.notice = task.result.message;
    }
    if (task.thread || !app.github_update.checked || !app.github_update.published ||
        app.github_update.newer || !app.github_update.has_archive ||
        app.github_update.version != TATER_SWITCH_VERSION ||
        app.support_attempted_version == app.github_update.version ||
        app.task.running || app.offline_task.thread) return;
    app.support_attempted_version = app.github_update.version;
    if (!tater::switch_support_needs_update(TATER_SWITCH_VERSION)) return;
    task.update = app.github_update;
    task.done = false;
    task.thread = start_worker(support_main, &task);
}

int voice_main(void *opaque) {
    auto &task = *static_cast<VoiceTask *>(opaque);
    task.failure = tater::speak_picks(task.address, task.token, task.batch_id,
                                      task.watch_id, task.game_id, task.cancel);
    task.done = true;
    return 0;
}

int pick_art_main(void *opaque) {
    auto &task = *static_cast<PickArtTask *>(opaque);
    task.result = tater::fetch_pick_art(task.address, task.token, task.batch_id,
                                        task.watch_id, task.game_id);
    task.done = true;
    return 0;
}

bool in_picks(const App &app) {
    return !app.stack.empty() && app.stack.back().title == "Tater's Picks";
}

void poll_link(App &app) {
    LinkTask &task = app.link_task;
    if (task.thread && task.done) {
        finish_worker(task.thread);
        const bool same_pairing = task.address == app.address && task.token == app.token;
        const uint32_t now = SDL_GetTicks();
        app.link_next_at = now + (same_pairing && task.result.available ? 60000u : 2000u);
        if (same_pairing && task.result.available) {
            const bool linked = task.result.linked;
            if (linked != app.picks_linked && (app.home_features & 1u) &&
                app.stack.empty() && app.home_selected > 0)
                app.home_selected += linked ? 1 : -1;
            app.picks_linked = linked;
        }
    }
    if (task.thread || app.address.empty() || app.token.empty() ||
        (app.link_next_at && !SDL_TICKS_PASSED(SDL_GetTicks(), app.link_next_at))) return;
    task.done = false;
    task.address = app.address;
    task.token = app.token;
    task.thread = start_worker(link_main, &task);
    if (task.thread) app.link_next_at = SDL_GetTicks() + 2000u;
}

void stop_voice(App &app) { app.voice_task.cancel = true; }

void poll_voice(App &app) {
    VoiceTask &task = app.voice_task;
    if (task.thread && task.done) {
        finish_worker(task.thread);
        if (!task.cancel && !task.failure.empty() && in_picks(app))
            app.notice = "Voice unavailable: " + task.failure + ". Press X to retry.";
    }
}

void start_voice(App &app) {
    VoiceTask &task = app.voice_task;
    poll_voice(app);
    if (task.thread || !in_picks(app)) return;
    const View &view = app.stack.back();
    if (view.watch_id.empty() && view.game_id.empty()) return;
    task.address = app.address;
    task.token = app.token;
    task.batch_id = view.batch_id;
    task.watch_id = view.watch_id;
    task.game_id = view.game_id;
    task.failure.clear();
    task.cancel = false;
    task.done = false;
    release_menu_audio(app);
    task.thread = start_worker(voice_main, &task);
    if (task.thread) app.notice = "Preparing Tater's voice...";
    else app.notice = "Could not start Tater's voice. Press X to retry.";
}

void poll_pick_art(App &app) {
    PickArtTask &task = app.pick_art_task;
    if (task.thread && task.done) {
        finish_worker(task.thread);
        if (!task.result.watch.empty())
            app.pick_art_cache.emplace_back(task.batch_id + ":" + task.watch_id,
                                            std::move(task.result.watch));
        if (!task.result.play.empty())
            app.pick_art_cache.emplace_back(task.batch_id + ":" + task.game_id,
                                            std::move(task.result.play));
        if (app.pick_art_cache.size() > 20)
            app.pick_art_cache.erase(app.pick_art_cache.begin(), app.pick_art_cache.begin() +
                                     (app.pick_art_cache.size() - 20));
        app.pick_art_due = task.result.pending ? SDL_GetTicks() + 4500 : 0;
        task.result = {};
    }
    if (!in_picks(app)) {
        if (!app.pick_art_watch.empty() || !app.pick_art_game.empty()) switch_ui_clear_pick_art();
        app.pick_art_watch.clear();
        app.pick_art_game.clear();
        app.pick_art_drawn_watch.clear();
        app.pick_art_drawn_game.clear();
        return;
    }
    const View &view = app.stack.back();
    std::string watch, game;
    if (view.pick_watch >= 0 && view.pick_watch < int(view.entries.size()))
        watch = view.batch_id + ":" + view.entries[view.pick_watch].pick_id;
    if (view.pick_play >= 0 && view.pick_play < int(view.entries.size()))
        game = view.batch_id + ":" + view.entries[view.pick_play].pick_id;
    if (watch != app.pick_art_watch || game != app.pick_art_game) {
        app.pick_art_watch = watch;
        app.pick_art_game = game;
        app.pick_art_due = SDL_GetTicks() + 100;
        switch_ui_clear_pick_art();
        app.pick_art_drawn_watch.clear();
        app.pick_art_drawn_game.clear();
    }
    bool have_watch = watch.empty() || app.pick_art_drawn_watch == watch;
    bool have_game = game.empty() || app.pick_art_drawn_game == game;
    for (const auto &cached : app.pick_art_cache) {
        if (!have_watch && cached.first == watch) {
            switch_ui_set_pick_art(false, cached.second.data(), cached.second.size());
            app.pick_art_drawn_watch = watch;
            have_watch = true;
        }
        if (!have_game && cached.first == game) {
            switch_ui_set_pick_art(true, cached.second.data(), cached.second.size());
            app.pick_art_drawn_game = game;
            have_game = true;
        }
    }
    if (task.thread || (have_watch && have_game) || !app.pick_art_due ||
        SDL_GetTicks() < app.pick_art_due || view.batch_id.empty()) return;
    task.address = app.address;
    task.token = app.token;
    task.batch_id = view.batch_id;
    task.watch_id = view.pick_watch >= 0 ? view.entries[view.pick_watch].pick_id : "";
    task.game_id = view.pick_play >= 0 ? view.entries[view.pick_play].pick_id : "";
    task.done = false;
    task.thread = start_worker(pick_art_main, &task);
    app.pick_art_due = 0;
}

std::string current_art(const App &app) {
    if (app.settings || app.ftp_settings || app.update_settings || app.stack.empty() ||
        in_picks(app)) return {};
    const View &view = app.stack.back();
    if (view.selected < 0 || view.selected >= int(view.entries.size())) return {};
    const std::string &art = view.entries[view.selected].art_url;
    if (!art.empty()) return art;
    if (app.stack.front().title == "Tape Deck" && app.stack.size() >= 2) {
        const View &parent = app.stack[app.stack.size() - 2];
        if (parent.selected >= 0 && parent.selected < int(parent.entries.size()))
            return parent.entries[parent.selected].art_url;
    }
    return {};
}

void poll_art(App &app) {
    ArtTask &task = app.art_task;
    if (!task.mutex) return;
    const std::string wanted = current_art(app);
    if (wanted != app.selected_art) {
        if (!app.stack.empty()) {
            const View &view = app.stack.back();
            if (view.selected >= 0 && view.selected < int(view.entries.size())) {
                const tater::Entry &entry = view.entries[view.selected];
                if (entry.media_type == "show" || entry.media_type == "season") {
                    FILE *log = std::fopen("sdmc:/switch/tater-tube-retro/artwork-debug.log", "ab");
                    if (log) {
                        std::fprintf(log, "selected=%s has-url=%d\n",
                                     entry.media_type.c_str(), !wanted.empty());
                        std::fclose(log);
                    }
                }
            }
        }
        app.selected_art = wanted;
        app.art_due = wanted.empty() ? 0 : SDL_GetTicks() + 300;
        switch_ui_clear_cover();
        for (const auto &cached : app.art_cache) {
            if (cached.first == wanted) {
                switch_ui_set_cover(cached.second.data(), cached.second.size());
                app.art_due = 0;
                break;
            }
        }
    }
    if (task.running) {
        SDL_LockMutex(task.mutex);
        const bool done = task.done;
        SDL_UnlockMutex(task.mutex);
        if (done) {
            finish_worker(task.thread);
            task.running = false;
            if (!task.bytes.empty()) {
                if (task.url == app.selected_art)
                    switch_ui_set_cover(task.bytes.data(), task.bytes.size());
                app.art_cache.emplace_back(task.url, std::move(task.bytes));
                if (app.art_cache.size() > 6) app.art_cache.erase(app.art_cache.begin());
            }
            task.bytes.clear();
        }
    }
    if (task.running || !app.art_due || SDL_GetTicks() < app.art_due ||
        (app.selected_art.rfind("sdmc:/", 0) != 0 &&
         (app.address.empty() || app.token.empty()))) return;
    app.art_due = 0;
    task.address = app.address;
    task.token = app.token;
    task.url = app.selected_art;
    task.done = false;
    task.running = true;
    task.thread = start_worker(art_main, &task);
    if (!task.thread) task.running = false;
}

bool start_task(App &app, bool pairing, const std::string &title = {},
                const std::string &path = {}, const std::string &array = {}) {
    Task &task = app.task;
    if (task.running) return false;
    task.pairing = pairing;
    task.checking_package = false;
    task.installing = false;
    task.downloading_rom = false;
    task.preparing_stream = false;
    task.picks = array == "picks";
    task.cancel = false;
    task.address = app.address;
    task.token = app.token;
    task.pin = app.pin;
    task.title = title;
    task.path = path;
    task.array = array;
    task.generation = app.generation;
    task.done = false;
    task.running = true;
    task.thread = start_worker(task_main, &task);
    if (task.thread) return true;
    task.running = false;
    app.notice = "Could not start the server request.";
    return false;
}

bool start_package_check(App &app, const tater::Entry &package) {
    Task &task = app.task;
    if (task.running) return false;
    task.pairing = false;
    task.checking_package = true;
    task.picks = false;
    task.installing = false;
    task.downloading_rom = false;
    task.preparing_stream = false;
    task.address = app.address;
    task.token = app.token;
    task.package = package;
    task.generation = app.generation;
    task.done = false;
    task.running = true;
    task.thread = start_worker(task_main, &task);
    if (task.thread) return true;
    task.running = false;
    app.notice = "Could not start the package check.";
    return false;
}

bool start_install(App &app) {
    Task &task = app.task;
    if (task.running) return false;
    task.pairing = false;
    task.checking_package = false;
    task.installing = true;
    task.picks = false;
    task.downloading_rom = false;
    task.preparing_stream = false;
    task.cancel = false;
    task.address = app.address;
    task.token = app.token;
    task.package = app.pending_package;
    task.bundle_result = app.pending_bundle;
    task.progress = {"Preparing installation", 0, task.package.file_size};
    task.generation = app.generation;
    task.done = false;
    task.running = true;
    task.thread = start_worker(task_main, &task);
    if (task.thread) return true;
    task.running = false;
    app.notice = "Could not start the install worker.";
    return false;
}

void show_launch(App &app, const std::string &title, const char *badge) {
    app.launch_pending = true;
    app.launch_title = title;
    app.launch_badge = badge;
    app.launch_detail = "Preparing your game...";
    app.launch_since = SDL_GetTicks();
    app.launch_status_checked = 0;
    const void *pixels = switch_ui_launch(title.c_str(), app.launch_detail.c_str(),
                                          badge, 0);
    if (pixels && SDL_UpdateTexture(app.ui_texture, nullptr, pixels, 1280 * 4) == 0) {
        SDL_RenderClear(app.renderer);
        SDL_RenderCopy(app.renderer, app.ui_texture, nullptr, nullptr);
        SDL_RenderPresent(app.renderer);
    }
}

void launch_homebrew(App &app, const tater::Entry &entry) {
    const std::string &path = entry.file_id;
    if (path.empty()) return;
    if (tater::home_boot_active()) {
        show_launch(app, entry.title, "HOMEBREW");
        if (!tater::home_request_homebrew(path, path, true)) {
            app.launch_pending = false;
            app.notice = "Retro HOME could not start this NRO.";
        }
    } else if (!envHasNextLoad() || R_FAILED(envSetNextLoad(path.c_str(), path.c_str())))
        app.notice = "Could not launch this NRO from the homebrew environment.";
    else app.running = false;
}

bool launch_rom(App &app, const tater::Entry &entry) {
    const std::string core = tater::rom_core_path(entry);
    const std::string rom = tater::rom_file_path(entry);
    struct stat st{};
    if (core.empty() || stat(core.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        app.notice = "RetroArch core is missing from /retroarch/cores on the SD card.";
        return false;
    }
    if (!tater::rom_installed(entry)) {
        app.notice = "The ROM or homebrew launcher is unavailable.";
        return false;
    }
    const std::string args = core + " \"" + rom + "\"";
    if (tater::home_boot_active()) {
        show_launch(app, entry.title, "RETROARCH");
        if (tater::home_request_homebrew(core, args)) {
            (void)tater::mark_rom_launch(app.address, app.token, entry.game_id,
                                         entry.system, entry.title);
            tater::mark_rom_played(rom);
            return true;
        }
        app.launch_pending = false;
        app.notice = "Retro HOME could not hand this ROM to the homebrew loader.";
        return false;
    }
    if (!envHasNextLoad()) {
        app.notice = "The homebrew launcher is unavailable.";
        return false;
    }
    if (R_FAILED(envSetNextLoad(core.c_str(), args.c_str()))) {
        app.notice = "Could not start the RetroArch core.";
        return false;
    }
    tater::mark_rom_played(rom);
    (void)tater::mark_rom_launch(app.address, app.token, entry.game_id,
                                 entry.system, entry.title);
    app.running = false;
    return true;
}

bool launch_pc_link(App &app) {
    if (appletGetAppletType() == AppletType_LibraryApplet && !tater::home_boot_active()) {
        app.notice = "PC Link needs full memory: hold R while opening a game, then launch Retro.";
        return false;
    }
    static const char *candidates[] = {
        "sdmc:/switch/tater-tube-retro/pclink/moonlight.nro",
        "sdmc:/switch/Moonlight-Switch.nro",
        "sdmc:/switch/moonlight.nro",
        "sdmc:/switch/Moonlight-Switch/Moonlight-Switch.nro",
        "sdmc:/switch/Moonlight-Switch/moonlight.nro"
    };
    for (const char *path : candidates) {
        struct stat info{};
        if (stat(path, &info) == 0 && S_ISREG(info.st_mode)) {
            if (tater::home_boot_active()) {
                show_launch(app, "PC Link", "PC LINK");
                if (tater::home_request_homebrew(path, path)) return true;
                app.launch_pending = false;
                app.notice = "Retro HOME could not start PC Link.";
                return false;
            }
            if (!envHasNextLoad() || R_FAILED(envSetNextLoad(path, path))) {
                app.notice = "Open PC Link through the homebrew menu, then return to Retro.";
                return false;
            }
            app.running = false;
            return true;
        }
    }
    app.notice = "Put Moonlight's NRO in Retro/pclink as moonlight.nro.";
    return false;
}

bool start_rom_download(App &app, const tater::Entry &entry) {
    Task &task = app.task;
    if (task.running) return false;
    const std::string core = tater::rom_core_path(entry);
    struct stat st{};
    if (core.empty() || stat(core.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        app.notice = "RetroArch core is missing from /retroarch/cores on the SD card.";
        return false;
    }
    task.pairing = task.checking_package = task.installing = false;
    task.downloading_rom = true;
    task.picks = false;
    task.preparing_stream = false;
    task.cancel = false;
    task.address = app.address;
    task.token = app.token;
    task.package = entry;
    task.progress = {"Downloading ROM", 0, entry.file_size};
    task.generation = app.generation;
    task.done = false;
    task.running = true;
    task.thread = start_worker(task_main, &task);
    if (task.thread) return true;
    task.running = false;
    app.notice = "Could not start the ROM download.";
    return false;
}

bool start_stream(App &app, const tater::Entry &entry) {
    Task &task = app.task;
    if (task.running) return false;
    task.pairing = task.checking_package = task.installing = task.downloading_rom = task.picks = false;
    task.preparing_stream = true;
    task.cancel = false;
    task.address = app.address;
    task.token = app.token;
    task.title = entry.title;
    task.package = entry;
    task.generation = app.generation;
    task.done = false;
    task.running = true;
    task.thread = start_worker(task_main, &task);
    if (task.thread) return true;
    task.running = false;
    app.notice = "Could not start Stream preparation.";
    return false;
}

void poll_task(App &app) {
    Task &task = app.task;
    if (!task.running) return;
    SDL_LockMutex(task.mutex);
    const bool done = task.done;
    SDL_UnlockMutex(task.mutex);
    if (!done) return;
    finish_worker(task.thread);
    task.running = false;
    if (task.generation != app.generation) return;
    if (task.picks) {
        app.notice = task.picks_result.message;
        if (task.picks_result.ok) {
            View view;
            view.title = "Tater's Picks";
            view.entries = std::move(task.picks_result.entries);
            view.batch_id = std::move(task.picks_result.batch_id);
            view.watch_id = std::move(task.picks_result.watch_id);
            view.game_id = std::move(task.picks_result.game_id);
            for (int index = 0; index < int(view.entries.size()); ++index) {
                if (view.entries[index].pick_game && view.pick_play < 0) view.pick_play = index;
                if (!view.entries[index].pick_game && view.pick_watch < 0) view.pick_watch = index;
            }
            if (view.pick_watch < 0 && view.pick_play >= 0) view.selected = view.pick_play;
            app.stack.push_back(std::move(view));
            ++app.generation;
            app.pick_art_due = SDL_GetTicks() + 100;
            start_voice(app);
        }
        return;
    }
    if (task.preparing_stream) {
        app.notice = task.cancel ? "Stream preparation canceled." : task.result.message;
        if (!task.cancel && task.result.ok) {
            app.stack.push_back({task.title, std::move(task.result.entries), 0});
            ++app.generation;
        }
        return;
    }
    if (task.downloading_rom) {
        app.notice = task.rom_result.message;
        if (task.rom_result.ok) {
            (void)tater::offline_record_installed_game(task.package);
            for (auto &view : app.stack)
                for (auto &game : view.entries)
                    if (!game.system.empty() && game.system != "switch" && !game.file_id.empty()) {
                        game.installed = tater::rom_installed(game);
                        game.detail = game.installed ? "Play in RetroArch" :
                            "Download & Play in RetroArch";
                    }
            if (!app.stack.empty() && app.stack.back().selected < int(app.stack.back().entries.size())) {
                auto &entry = app.stack.back().entries[app.stack.back().selected];
                if (entry.file_id == task.package.file_id) {
                    entry.installed = true;
                    entry.detail = "Play in RetroArch";
                }
            }
            if (!task.cancel) launch_rom(app, task.package);
        }
        return;
    }
    if (task.installing) {
        app.confirm_install = false;
        app.notice = task.install_result.message;
        if (task.install_result.ok) (void)tater::offline_record_installed_game(task.package);
        for (auto &view : app.stack)
            if (view.title == "Switch Games")
                tater::refresh_switch_game_status(view.entries);
        return;
    }
    if (task.checking_package) {
        if (task.bundle_result.ok && task.package_result.ok) {
            app.pending_package = task.package;
            app.pending_info = task.package_result;
            app.pending_bundle = task.bundle_result;
            app.confirm_install = true;
            app.notice = "Base, update and matching DLC ready to install.";
        } else app.notice = task.bundle_result.ok ? task.package_result.message : task.bundle_result.message;
        return;
    }
    app.notice = task.result.message;
    if (task.result.ok && task.array == "games")
        for (const auto &game : task.result.entries)
            if (game.installed) (void)tater::offline_record_installed_game(game);
    if (task.result.ok && task.array == "tracks")
        app.notice = "Loaded " + std::to_string(task.result.entries.size()) + " tracks.";
    if (!task.result.ok) {
		if (!app.stack.empty() && app.stack.front().title != "Sync Offline") {
			auto rows = tater::offline_library_items();
			const bool games = task.array == "games";
			const bool media = task.array == "items" || task.array == "categories" ||
				task.array == "local_categories";
			if (games || media) {
				rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const tater::Entry &entry) {
					if (games && entry.system.empty()) return true;
					if (media && entry.category_id.empty()) return true;
					const auto system = task.path.find("system=");
					if (games && system != std::string::npos) {
						const size_t start = system + 7;
						const size_t end = task.path.find('&', start);
						return entry.system != task.path.substr(start, end - start);
					}
					return false;
				}), rows.end());
				if (!rows.empty()) {
					app.stack.push_back({task.title + " - Offline", std::move(rows), 0});
					++app.generation;
					app.notice = "Server unavailable. Showing installed and synced items.";
				}
			}
		}
		return;
	}
    if (task.pairing) {
        app.token = task.paired_token;
        app.pin.clear();
        if (!save_pairing(app)) app.notice = "Paired, but could not save the pairing to SD.";
        app.settings = false;
        app.settings_page = SettingsPage::Root;
        app.stack.clear();
        app.link_next_at = 0;
    } else {
		if (!app.stack.empty() && app.stack.front().title == "Sync Offline")
			for (auto &entry : task.result.entries)
				if (entry.path.empty() && entry.children.empty())
					entry.detail = tater::offline_selected(entry) ?
						"Selected for offline sync" : "Press A to select for offline sync";
        app.stack.push_back({task.title, std::move(task.result.entries), 0});
        ++app.generation;
    }
}

int offline_title_main(void *opaque) {
    auto &task = *static_cast<OfflineTitleTask *>(opaque);
    tater::offline_cache_missing_artwork(task.address, task.token, task.cancel);
    for (const auto &system : task.systems) {
        if (task.cancel) break;
        const auto result = tater::fetch_catalog(task.address, task.token,
            "/api/v1/player/games/catalog?system=" + system + "&xbox_browse=1", "games");
        if (!result.ok) continue;
        for (const auto &game : result.entries)
            if (game.installed && game.system == system)
                (void)tater::offline_record_installed_game(game);
    }
    task.done = true;
    return 0;
}

void start_offline_titles(App &app, const std::vector<tater::Entry> &sections) {
    auto &task = app.offline_title_task;
    if (task.thread || app.address.empty() || app.token.empty()) return;
    std::set<std::string> systems;
    for (const auto &section : sections)
        if (section.title == "Game Center")
            for (const auto &folder : section.children)
                for (const auto &game : folder.children)
                    if (game.system != "switch" && !game.system.empty() &&
                        game.title == game.file_id)
                        systems.insert(game.system);
    bool has_offline_media = false;
    for (const auto &selected : tater::offline_selections())
        if (selected.complete && !selected.entry.category_id.empty()) {
            has_offline_media = true;
            break;
        }
    if (systems.empty() && !has_offline_media) return;
    task.address = app.address;
    task.token = app.token;
    task.systems.assign(systems.begin(), systems.end());
    task.cancel = false;
    task.done = false;
    task.thread = start_worker(offline_title_main, &task);
}

void poll_offline_titles(App &app) {
    auto &task = app.offline_title_task;
    if (!task.thread || !task.done) return;
    finish_worker(task.thread);
    if (task.address != app.address || task.token != app.token || app.stack.empty() ||
        app.stack.front().title != "Offline Library") return;
    std::vector<tater::Entry> root = tater::offline_library();
    auto *entries = &root;
    for (size_t depth = 0; depth < app.stack.size(); ++depth) {
        if (depth) {
            const auto folder = std::find_if(entries->begin(), entries->end(),
                [&](const tater::Entry &item) { return item.title == app.stack[depth].title; });
            if (folder == entries->end()) break;
            entries = &folder->children;
        }
        View &view = app.stack[depth];
        view.entries = *entries;
        view.selected = view.entries.empty() ? 0 :
            std::clamp(view.selected, 0, int(view.entries.size()) - 1);
    }
}

bool keyboard(const char *heading, std::string &value, size_t max_size) {
    SwkbdConfig config;
    if (R_FAILED(swkbdCreate(&config, 0))) return false;
    swkbdConfigMakePresetDefault(&config);
    swkbdConfigSetHeaderText(&config, heading);
    swkbdConfigSetInitialText(&config, value.c_str());
    char output[128] = {};
    const Result result = swkbdShow(&config, output, sizeof(output));
    swkbdClose(&config);
    if (R_FAILED(result) || std::strlen(output) > max_size) return false;
    value = output;
    return true;
}

std::vector<tater::Entry> home_entries(bool paired, bool picks, unsigned features) {
    if (!paired) return {{"Connect to Tater Tube Server", "Enter its LAN address and pairing code.", {}, {}, {}}};
    std::vector<tater::Entry> entries;
    if (picks && (features & 1u)) entries.push_back({"Tater's Picks",
        "Watch and play suggestions from Tater.", {}, "picks", {}});
    if (features & 2u) entries.push_back({"The Tube", "Movies, shows and Tube TV.", {}, {}, {}});
    if (features & 4u) entries.push_back({"Over The Air", "Watch local HDHomeRun stations.",
        "/api/tater/ota/lineup", "channels", {}});
    if (features & 8u) entries.push_back({"Public Access", "Browse your server's video playlists.",
        "/api/v1/player/public-access", "playlists", {}});
    if (features & 16u) entries.push_back({"Tape Deck", "Play albums and tracks from your server.",
        "/api/tater/music/libraries", "libraries", {}});
    if (features & 32u) entries.push_back({"Game Center", "Switch games and classic ROMs from your library.", {}, {}, {}});
    if (features & 64u) entries.push_back({"PC Link", "Open Moonlight on this Switch.", {}, {}, {}});
    return entries;
}

std::vector<tater::Entry> tube_entries() {
    return {
        {"Tube TV", "Tune in to your live channels.", "/api/tater/tv/lineup?summary=1", "channels", {}},
        {"Continue Watching", "Pick up where you left off.", "/api/tater/playstate/continue?xbox_browse=1", "items", {}},
        {"Recently Added", "See what's new in your library.",
         "/api/tater/usenet/items?category_id=local-discover%3Arecent&xbox_browse=1", "items", {}},
        {"Movies and TV Shows", "Browse your movie and TV libraries.",
         "/api/tater/usenet/catalog?xbox_browse=1", "local_categories", {}},
        {"Stream", "Browse the server's streaming catalog.",
         "/api/tater/usenet/catalog", "stream_categories", {}}
    };
}

const char *settings_title(SettingsPage page) {
    switch (page) {
    case SettingsPage::Server: return "Tater Tube Server";
    case SettingsPage::Features: return "Features";
    case SettingsPage::Colors: return "Highlight Color";
    case SettingsPage::Sounds: return "Menu Sounds";
    case SettingsPage::Display: return "Display";
    case SettingsPage::Controls: return "Controls";
    case SettingsPage::Files: return "File Browser";
    case SettingsPage::Homebrew: return "Homebrew Apps";
    default: return "Settings";
    }
}

void scan_files(App &app) {
    app.file_entries.clear();
    app.file_selected = 0;
    DIR *dir = opendir(app.file_path.c_str());
    if (!dir) { app.notice = "Could not open this SD card folder."; return; }
    while (const dirent *item = readdir(dir)) {
        const std::string name = item->d_name;
        if (name == "." || name == ".." || name.size() > 160 || app.file_entries.size() >= 512) continue;
        const std::string path = app.file_path + (app.file_path.back() == '/' ? "" : "/") + name;
        struct stat info{};
        if (stat(path.c_str(), &info) != 0) continue;
        tater::Entry entry;
        entry.title = name;
        if (S_ISDIR(info.st_mode)) {
            entry.detail = "Folder";
            entry.path = path;
        } else if (S_ISREG(info.st_mode)) {
            entry.detail = "File";
            if (name.size() >= 4 && name.substr(name.size() - 4) == ".nro") {
                entry.detail = "Launch homebrew NRO";
                entry.file_id = path;
            }
        } else continue;
        app.file_entries.push_back(std::move(entry));
    }
    closedir(dir);
    std::sort(app.file_entries.begin(), app.file_entries.end(), [](const tater::Entry &a, const tater::Entry &b) {
        if (a.path.empty() != b.path.empty()) return !a.path.empty();
        std::string left = a.title, right = b.title;
        for (char &c : left) c = char(std::tolower(static_cast<unsigned char>(c)));
        for (char &c : right) c = char(std::tolower(static_cast<unsigned char>(c)));
        return left < right;
    });
}

void scan_homebrew(App &app) {
    app.file_entries.clear();
    app.file_selected = 0;
    app.file_scroll = 0;
    const auto scan = tater::scan_homebrew_apps("sdmc:/switch", app.running_nro_path);
    if (!scan.opened) {
        app.notice = "Could not open the /switch folder on the SD card.";
        return;
    }
    for (const auto &found : scan.apps) {
        tater::Entry entry;
        entry.title = found.name;
        entry.detail = "Launch homebrew app  |  " +
            found.path.substr(0, found.path.find_last_of('/'));
        entry.file_id = found.path;
        app.file_entries.push_back(std::move(entry));
    }
    if (scan.truncated) app.notice = "Homebrew list is limited to 512 apps.";
    else if (scan.apps.empty()) app.notice = "No NRO apps found under /switch.";
}

std::vector<tater::Entry> settings_entries(const App &app) {
    switch (app.settings_page) {
    case SettingsPage::Root: return {
        {"Tater Tube Server", "Manage the server pairing.", {}, {}, {}},
        {"Offline Library", "Play content stored on this Switch.", {}, {}, {}},
		{"Sync Offline", "Choose movies, episodes, and games. Press Y to sync.", {}, {}, {}},
        {"File Browser", "Browse SD storage and open NRO apps.", {}, {}, {}},
        {"Homebrew Apps", "Launch NRO apps from /switch and its folders.", {}, {}, {}},
        {"FTP File Transfer", app.ftp_enabled ? app.ftp_status + " " + app.ftp_address : "Off", {}, {}, {}},
        {"Software Update", "Check GitHub, install a test build, or restore the previous one.", {}, {}, {}},
        {"Features", "Choose which sections appear on Home.", {}, {}, {}},
        {"Highlight Color", kAccentNames[app.accent], {}, {}, {}},
        {"Menu Sounds", kSoundNames[app.sound_pack], {}, {}, {}},
        {"Display", "Switch output and screen information.", {}, {}, {}},
        {"Controls", "See the Switch controls.", {}, {}, {}},
        {"Game Activity", app.game_activity ? "On - report Switch games to your paired server" :
            "Off - do not run the background game module", {}, {}, {}},
        {"Boot Logo", app.boot_logo ? "On - show the Tater Tube Retro logo at startup" :
            "Off - use the normal Switch boot logo", {}, {}, {}},
        {"Boot to Retro", app.home_boot ? "On - Retro opens as Switch HOME after restart" :
            "Off - use the normal Switch HOME", {}, {}, {}}
    };
    case SettingsPage::Server: return {
        {"Server address", app.address.empty() ? "Not set" : app.address, {}, {}, {}},
        {"Pairing code", app.pin.empty() ? "Enter the six-digit code from Players." : "Six digits entered.", {}, {}, {}},
        {"Connect", "Pair this Switch with Tater Tube Server.", {}, {}, {}},
        {"Forget server", "Remove this Switch's saved pairing.", {}, {}, {}}
    };
    case SettingsPage::Features: {
        const char *names[] = {"Tater's Picks", "The Tube", "Over The Air", "Public Access",
                               "Tape Deck", "Game Center", "PC Link"};
        std::vector<tater::Entry> rows;
        for (unsigned i = 0; i < 7; ++i)
            rows.push_back({names[i], app.home_features & (1u << i) ? "On" : "Off", {}, {}, {}});
        return rows;
    }
    case SettingsPage::Colors: {
        std::vector<tater::Entry> rows;
        for (unsigned i = 0; i < 8; ++i)
            rows.push_back({kAccentNames[i], i == app.accent ? "Selected" : "Choose color", {}, {}, {}});
        return rows;
    }
    case SettingsPage::Sounds: {
        std::vector<tater::Entry> rows;
        for (unsigned i = 0; i <= kSoundOff; ++i)
            rows.push_back({kSoundNames[i], i == app.sound_pack ? "Selected" : "", {}, {}, {}});
        return rows;
    }
    case SettingsPage::Display: return {{"Screen output", "Controlled by Switch system settings.", {}, {}, {}},
                                        {"Retro layout", "1280 x 720; scales to the connected display.", {}, {}, {}}};
    case SettingsPage::Controls: return {{"A", "Open or select", {}, {}, {}},
                                         {"B", "Back; from Home open Settings", {}, {}, {}},
                                         {"L / R", "Jump one page", {}, {}, {}},
                                         {"ZL / ZR", "Jump four pages", {}, {}, {}},
                                         {"X", "Install missing game content or replay Tater's voice", {}, {}, {}},
                                         {"+", "Exit Retro", {}, {}, {}}};
    case SettingsPage::Files:
    case SettingsPage::Homebrew: return app.file_entries;
    }
    return {};
}

std::vector<tater::Entry> game_center_entries() {
    std::vector<tater::Entry> entries;
    entries.push_back({"Switch Games", "Download, install, and launch Switch games.",
        "/api/v1/player/games/catalog?system=switch&xbox_browse=1&switch_base=1", "games", {}});
    for (const auto &system : tater::rom_systems()) {
        tater::Entry category;
        category.title = system.title;
        category.detail = "ROMs from your server";
        category.path = std::string("/api/v1/player/games/catalog?system=") + system.id + "&xbox_browse=1";
        category.array = "games";
        entries.push_back(std::move(category));
    }
    return entries;
}

SwitchUiArt section_art(const App &app, int selected) {
    if (app.settings || app.ftp_settings || app.update_settings) return SWITCH_UI_ART_PC;
    if (app.stack.empty() && app.token.empty()) return SWITCH_UI_ART_PC;
    if (app.stack.empty() && home_entries(true, app.picks_linked, app.home_features).empty())
        return SWITCH_UI_ART_TUBE;
    const std::string root = app.stack.empty() ?
        home_entries(true, app.picks_linked, app.home_features)[selected].title :
        app.stack.front().title == "Offline Library" && app.stack.size() > 1 ?
        app.stack[1].title : app.stack.front().title;
    if (root == "Tater's Picks") return SWITCH_UI_ART_PICKS;
    if (root == "Game Center") return SWITCH_UI_ART_GAMES;
    if (root == "Tape Deck") return SWITCH_UI_ART_TAPE;
    if (root == "PC Link") return SWITCH_UI_ART_PC;
    if (root == "Over The Air") return SWITCH_UI_ART_AIR;
    if (root == "Public Access") return SWITCH_UI_ART_PUBLIC;
    return SWITCH_UI_ART_TUBE;
}

SwitchUiRowKind row_kind(const tater::Entry &entry, SwitchUiArt art) {
    if (entry.application_id) return SWITCH_UI_ROW_INSTALL;
    if (!entry.system.empty()) return SWITCH_UI_ROW_ROM;
    if (art == SWITCH_UI_ART_GAMES) return SWITCH_UI_ROW_GAMES;
    if (art == SWITCH_UI_ART_TAPE) return SWITCH_UI_ROW_MUSIC;
    if (art == SWITCH_UI_ART_PC) return SWITCH_UI_ROW_PAIR;
    if (!entry.stream_url.empty()) return SWITCH_UI_ROW_CHANNEL;
    return SWITCH_UI_ROW_TUBE;
}

std::string clock_text() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    char clock[20]{};
    if (!localtime_r(&now, &local) || !std::strftime(clock, sizeof(clock), "%I:%M %p", &local)) return "--:--";
    if (clock[0] == '0') return clock + 1;
    return clock;
}

void draw(App &app) {
    if (!app.ui_texture) return;
    if (app.launch_pending) {
        const void *pixels = switch_ui_launch(app.launch_title.c_str(),
            app.launch_detail.c_str(), app.launch_badge.c_str(),
            (SDL_GetTicks() - app.launch_since) / 90);
        if (pixels && SDL_UpdateTexture(app.ui_texture, nullptr, pixels, 1280 * 4) == 0) {
            SDL_RenderClear(app.renderer);
            SDL_RenderCopy(app.renderer, app.ui_texture, nullptr, nullptr);
            SDL_RenderPresent(app.renderer);
        }
        return;
    }
    if (app.notice != app.shown_notice) {
        app.shown_notice = app.notice;
        app.notice_since = SDL_GetTicks();
    }
    const bool home = !app.settings && !app.ftp_settings && !app.update_settings && app.stack.empty();
    const std::string title = app.ftp_settings ? "FTP File Transfer" :
                              app.update_settings ? "Software Update" :
                              app.settings ? (app.settings_page == SettingsPage::Files ?
                                  "File Browser  " + app.file_path : settings_title(app.settings_page)) :
                              home ? "Home" : app.stack.back().title;
    std::vector<tater::Entry> entries;
    if (app.ftp_settings) {
        entries = {
            {app.ftp_enabled ? "Disable FTP" : "Enable FTP", app.ftp_status, {}, {}, {}},
            {"Switch address", app.ftp_address.empty() ? app.ftp_status : app.ftp_address, {}, {}, {}},
            {"Username", FTP_USERNAME, {}, {}, {}},
            {"Password", app.ftp_password, {}, {}, {}},
            {"Shared folders", "/SD (whole card) and /Retro (app folder)", {}, {}, {}}
        };
    } else if (app.update_settings) {
        entries = {
            {"Installed version", TATER_SWITCH_VERSION, {}, {}, {}},
            {"Check GitHub for updates", app.github_task.thread ? "Checking GitHub..." :
                app.github_update.message.empty() ? "Check the latest Switch release." :
                app.github_update.message, {}, {}, {}},
            {"Install GitHub update", app.github_update.newer ?
                "Download and install " + app.github_update.version + "." :
                "No newer Switch release is ready.", {}, {}, {}},
            {"NRO location", app.running_nro_path.empty() ? "Unavailable" : app.running_nro_path, {}, {}, {}},
            {"Install uploaded test build", "Upload the test NRO and JSON into /Retro first.", {}, {}, {}},
            {"Restore previous build", "Reopen the saved Retro NRO.", {}, {}, {}}
        };
    } else if (app.settings) entries = settings_entries(app);
    else if (home) entries = home_entries(!app.token.empty(), app.picks_linked, app.home_features);
    else entries = app.stack.back().entries;
    const int selected = app.ftp_settings ? app.ftp_selected :
                         app.update_settings ? app.update_selected :
                         app.settings ? (file_list_page(app) ? app.file_selected : app.setting_selected) :
                         home ? app.home_selected : app.stack.back().selected;
    const int safe_selected = entries.empty() ? 0 : std::clamp(selected, 0, int(entries.size()) - 1);
    const auto art = section_art(app, safe_selected);
    bool library = !home && !app.settings && !app.ftp_settings && !app.update_settings;
    if (library && !entries.empty()) {
        library = std::any_of(entries.begin(), entries.end(), [](const tater::Entry &entry) {
            return !entry.stream_url.empty() || !entry.file_id.empty() || entry.application_id ||
                   !entry.art_url.empty();
        });
    }
    std::vector<SwitchUiRow> rows;
    rows.reserve(entries.size());
    for (size_t index = 0; index < entries.size(); ++index) {
        const auto &entry = entries[index];
        const bool offline_root = app.stack.size() == 1 && app.stack.front().title == "Offline Library";
        const SwitchUiRowKind kind = home || offline_root ?
            (home && app.token.empty() ? SWITCH_UI_ROW_PAIR :
             entry.title == "Tater's Picks" ? SWITCH_UI_ROW_PICKS :
             entry.title == "The Tube" ? SWITCH_UI_ROW_TUBE :
             entry.title == "Over The Air" ? SWITCH_UI_ROW_CHANNEL :
             entry.title == "Public Access" ? SWITCH_UI_ROW_PUBLIC :
             entry.title == "Tape Deck" ? SWITCH_UI_ROW_MUSIC :
             entry.title == "Game Center" ? SWITCH_UI_ROW_GAMES : SWITCH_UI_ROW_PC) :
            app.settings && app.settings_page == SettingsPage::Homebrew ? SWITCH_UI_ROW_HOMEBREW :
            app.settings && app.settings_page == SettingsPage::Files ? SWITCH_UI_ROW_FILE :
            row_kind(entry, art);
        rows.push_back({entry.title.c_str(), entry.detail.c_str(), kind,
                        entry.installed, entry.status_known, entry.pick_game});
    }
    const tater::Entry *current = entries.empty() ? nullptr : &entries[safe_selected];
	const bool choosing_offline = !app.stack.empty() && app.stack.front().title == "Sync Offline";
    std::string panel_detail = current ? current->detail : "Nothing here yet.";
    if (current && choosing_offline && current->path.empty() && current->children.empty()) {
		panel_detail = current->detail;
	} else if (current && current->application_id) {
        panel_detail = current->installed ? "Play" : "Download & Install";
        if (current->pending_updates || current->pending_dlc)
            panel_detail += "  |  " + std::to_string(current->pending_updates) + " update, " +
                            std::to_string(current->pending_dlc) + " DLC not installed";
    } else if (current && !current->system.empty() && current->system != "switch") {
        panel_detail = current->installed ? "Play in RetroArch" : "Download & Play in RetroArch";
    }
    const char *action = "Open";
    if (current) {
		if (choosing_offline && current->path.empty() && current->children.empty())
			action = "Select";
		else
        if (current->application_id || (!current->system.empty() && current->installed)) action = "Play";
        else if (!current->system.empty()) action = "Download & Play";
        else if (!current->stream_url.empty()) action = art == SWITCH_UI_ART_TAPE ? "Play" : "Watch";
        else if (app.settings && !current->file_id.empty()) action = "Launch";
        else if (!current->file_id.empty()) action = "Download & Install";
    }
    const std::string clock = clock_text();
    SwitchUiScreen screen{};
    screen.heading = home ? nullptr : title.c_str();
    screen.panel_title = current ? current->title.c_str() : nullptr;
    screen.panel_detail = panel_detail.c_str();
    screen.notice = app.notice == "Library loaded." ||
                    SDL_GetTicks() - app.notice_since > 8000 ? "" : app.notice.c_str();
    screen.action = action;
	screen.shortcut = !choosing_offline && !app.stack.empty() &&
		app.stack.back().title == "Switch Games" ? "Install missing" : nullptr;
	screen.extra = choosing_offline ? "Sync selected" : nullptr;
	if (choosing_offline && app.stack.size() == 1) screen.shortcut = "Clear offline data";
    screen.back = home ? "Settings" : "Back";
    screen.clock = clock.c_str();
    screen.update_available = app.github_update.newer;
    screen.rows = rows.data();
    screen.count = int(rows.size());
    screen.selected = safe_selected;
    const int visible_rows = library ? kRows : SWITCH_UI_SECTION_ROWS;
    int &scroll = app.ftp_settings ? app.ftp_scroll :
                  app.update_settings ? app.update_scroll :
                  app.settings ? (file_list_page(app) ? app.file_scroll : app.setting_scroll) :
                  home ? app.home_scroll : app.stack.back().scroll;
    scroll = std::clamp(scroll, 0, std::max(0, int(rows.size()) - visible_rows));
    if (safe_selected < scroll) scroll = safe_selected;
    else if (safe_selected >= scroll + visible_rows)
        scroll = safe_selected - visible_rows + 1;
    screen.scroll = scroll;
    screen.art = art;
    screen.library = library;
    screen.section_panel = !library;
    screen.picks = in_picks(app);
    screen.pick_watch = -1;
    screen.pick_play = -1;
    if (screen.picks) {
        screen.pick_watch = app.stack.back().pick_watch;
        screen.pick_play = app.stack.back().pick_play;
        const bool selected_game = current && current->pick_game;
        screen.action = selected_game ? "Play" : "Watch";
    }

    SwitchUiOverlay overlay{};
    std::string overlay_title, overlay_detail;
    if (app.offline_task.thread) {
		overlay.kind = SWITCH_UI_OVERLAY_BUSY;
		SDL_LockMutex(app.offline_task.mutex);
		overlay_title = "Syncing offline (" + std::to_string(app.offline_task.index) +
			"/" + std::to_string(app.offline_task.count) + ")";
		overlay_detail = app.offline_task.title + "  " + app.offline_task.phase;
		overlay.received = app.offline_task.received;
		overlay.total = app.offline_task.total;
		SDL_UnlockMutex(app.offline_task.mutex);
		overlay.cancel = true;
	} else if (!app.support_busy.empty()) {
        overlay.kind = SWITCH_UI_OVERLAY_BUSY;
        overlay_title = app.support_busy;
        overlay_detail = app.support_busy == "Downloading GitHub Update" ?
            "Please wait while Retro downloads and verifies the release." :
            "Please wait while Retro updates the SD card.";
    } else if (app.confirm_clear_offline) {
        overlay.kind = SWITCH_UI_OVERLAY_CONFIRM;
        overlay_title = "Clear offline data?";
        overlay_detail = "Remove offline videos and sync selections. Games and saves stay installed.";
        overlay.footer = "A CLEAR   B CANCEL";
    } else if (app.confirm_update) {
        overlay.kind = SWITCH_UI_OVERLAY_CONFIRM;
        overlay_title = app.confirm_update == 'I' ? "Install test build" :
                        app.confirm_update == 'G' ? "Install GitHub update" : "Restore previous build";
        overlay_detail = app.confirm_update == 'G' ?
            "Download the verified Switch release, save this build, and restart." :
            "Retro will save the current NRO and restart.";
        overlay.footer = "A CONFIRM   B CANCEL";
    } else if (app.confirm_game_activity) {
        overlay.kind = SWITCH_UI_OVERLAY_CONFIRM;
        overlay_title = app.game_activity ? "Turn Game Activity Off?" : "Turn Game Activity On?";
        overlay_detail = app.game_activity ? "Game reporting stops after a full restart." :
            "Install the bundled module to report Switch game sessions after a full restart.";
        overlay.footer = "A CONFIRM   B CANCEL";
    } else if (app.confirm_boot_logo) {
        overlay.kind = SWITCH_UI_OVERLAY_CONFIRM;
        overlay_title = app.boot_logo ? "Restore Switch boot logo?" : "Use Retro boot logo?";
        overlay_detail = app.boot_logo ? "The original logo returns after a full restart." :
            "Retro's logo appears during boot after a full restart.";
        overlay.footer = "A CONFIRM   B CANCEL";
    } else if (app.confirm_home_boot) {
        overlay.kind = SWITCH_UI_OVERLAY_CONFIRM;
        overlay_title = app.home_boot ? "Restore Switch HOME?" : "Boot to Retro?";
        overlay_detail = app.home_boot ? "Normal Switch HOME returns after a full restart." :
            "Retro will replace Switch HOME after a full restart.";
        overlay.footer = "A CONFIRM   B CANCEL";
    } else if (app.confirm_install) {
        overlay.kind = SWITCH_UI_OVERLAY_CONFIRM;
        overlay_title = "Install to SD card";
        unsigned updates = 0, dlc = 0;
        uint64_t bytes = 0;
        for (const auto &package : app.pending_bundle.packages) {
            if (package.role == "update") ++updates;
            if (package.role == "dlc") ++dlc;
            bytes += package.entry.file_size;
        }
        overlay_detail = app.pending_package.title + "  |  " + std::to_string(bytes / (1024 * 1024)) +
            " MiB  |  " + std::to_string(updates) + " update, " + std::to_string(dlc) + " DLC";
        overlay.footer = app.task.running && app.task.installing ? "B CANCEL" :
                         "A DOWNLOAD & INSTALL   B CANCEL";
        if (app.task.running && app.task.installing) {
            SDL_LockMutex(app.task.mutex);
            overlay.received = app.task.progress.done;
            overlay.total = app.task.progress.total;
            SDL_UnlockMutex(app.task.mutex);
        }
    } else if (app.task.running) {
        overlay.kind = SWITCH_UI_OVERLAY_BUSY;
        overlay_title = app.task.downloading_rom ? "Downloading ROM" :
                        app.task.preparing_stream ? "Preparing Stream" :
                        app.task.checking_package ? "Checking game content" :
                        app.task.pairing ? "Pairing with server" : "Loading library";
        overlay_detail = app.task.title.empty() ? "Contacting Tater Tube Server" : app.task.title;
        overlay.cancel = app.task.installing || app.task.downloading_rom || app.task.preparing_stream;
        if (overlay.cancel) {
            SDL_LockMutex(app.task.mutex);
            overlay.received = app.task.progress.done;
            overlay.total = app.task.progress.total;
            SDL_UnlockMutex(app.task.mutex);
        }
    }
    overlay.title = overlay_title.c_str();
    overlay.detail = overlay_detail.c_str();
    const void *pixels = switch_ui_render(&screen, &overlay);
    if (!pixels || SDL_UpdateTexture(app.ui_texture, nullptr, pixels, 1280 * 4) < 0) return;
    SDL_RenderClear(app.renderer);
    SDL_RenderCopy(app.renderer, app.ui_texture, nullptr, nullptr);
    SDL_RenderPresent(app.renderer);
}

void select(App &app, PadState &pad) {
    if (app.confirm_clear_offline) {
        app.confirm_clear_offline = false;
        app.support_busy = "Clearing offline videos";
        draw(app);
        SDL_Delay(50);
        const bool cleared = tater::offline_clear_all();
        app.support_busy.clear();
        app.notice = cleared ? "Offline videos and selections cleared. Games remain installed." :
            "Could not clear all offline data.";
        return;
    }
    if (!app.support_busy.empty()) return;
    if (app.offline_task.thread) return;
    if (app.task.running) return;
    if (app.confirm_game_activity) {
        app.confirm_game_activity = false;
        app.support_busy = app.game_activity ? "Disabling Game Activity" : "Installing Game Activity";
        draw(app);
        SDL_Delay(50);
        app.notice = tater::set_game_activity_enabled(!app.game_activity);
        app.game_activity = tater::game_activity_enabled();
        app.support_busy.clear();
        return;
    }
    if (app.confirm_boot_logo) {
        app.confirm_boot_logo = false;
        app.support_busy = app.boot_logo ? "Removing Boot Logo" : "Installing Boot Logo";
        draw(app);
        SDL_Delay(50);
        app.notice = tater::set_boot_logo_enabled(!app.boot_logo);
        app.boot_logo = tater::boot_logo_enabled();
        app.support_busy.clear();
        return;
    }
    if (app.confirm_home_boot) {
        app.confirm_home_boot = false;
        app.support_busy = app.home_boot ? "Restoring Switch HOME" : "Installing Retro HOME";
        draw(app);
        SDL_Delay(50);
        app.notice = tater::set_home_boot_enabled(!app.home_boot);
        app.home_boot = tater::home_boot_enabled();
        app.support_busy.clear();
        return;
    }
    if (app.confirm_update) {
        if (app.support_task.thread) {
            app.notice = "Switch support is still downloading. Please try again shortly.";
            app.confirm_update = 0;
            return;
        }
        const char action = app.confirm_update;
        app.confirm_update = 0;
        app.support_busy = action == 'G' ? "Downloading GitHub Update" :
                           action == 'I' ? "Installing Test Build" : "Restoring Previous Build";
        draw(app);
        SDL_Delay(50);
        ftp_stop();
        tater::UpdateResult result;
        if (action == 'G') {
            result = tater::download_github_update(app.github_update);
            if (result.ok) {
                app.support_busy = "Installing GitHub Update";
                draw(app);
                SDL_Delay(50);
                result = tater::install_test_build(app.running_nro_path);
                if (result.ok) {
                    const std::string error = tater::finish_switch_support_update(
                        app.github_update.version);
                    if (!error.empty()) result.message = error;
                }
            }
        } else if (action == 'I') result = tater::install_test_build(app.running_nro_path);
        else result = tater::restore_previous_build(app.running_nro_path);
        app.support_busy.clear();
        app.notice = result.message;
        if (result.restart) app.running = false;
        else refresh_ftp(app);
        return;
    }
    if (app.confirm_install) {
        if (start_install(app)) app.notice = "Installing NSP to SD...";
        return;
    }
    if (app.ftp_settings) {
        if (app.ftp_selected == 0) {
            app.ftp_enabled = !app.ftp_enabled;
            if (!save_options(app)) app.notice = "Could not save the FTP setting to SD.";
            refresh_ftp(app);
        }
        return;
    }
    if (app.update_settings) {
        if (app.update_selected == 1) {
            if (app.github_task.thread) { app.github_task.manual = true; app.support_busy = "Checking GitHub"; }
            else {
                app.github_next_at = 0;
                app.github_task.manual = true;
                app.support_busy = "Checking GitHub";
                poll_github(app);
            }
        }
        if (app.update_selected == 2) {
            if (app.github_update.newer) app.confirm_update = 'G';
            else app.notice = "No newer Switch release is ready.";
        }
        if (app.update_selected == 4) app.confirm_update = 'I';
        if (app.update_selected == 5) app.confirm_update = 'R';
        return;
    }
    if (app.settings) {
        switch (app.settings_page) {
        case SettingsPage::Root:
            switch (app.setting_selected) {
            case 0: app.settings_page = SettingsPage::Server; break;
            case 1:
				app.settings = false;
				app.stack.push_back({"Offline Library", tater::offline_library(), 0});
				start_offline_titles(app, app.stack.back().entries);
				++app.generation;
				return;
			case 2:
				app.settings = false;
				app.stack.push_back({"Sync Offline", {
					{"Movies", "Choose movies to keep offline.",
					 "/api/tater/usenet/items?category_id=local-discover%3Amovies&xbox_browse=1&full=1", "items", {}},
					{"Series", "Choose episodes inside shows and seasons.",
					 "/api/tater/usenet/items?category_id=local-discover%3Aseries&xbox_browse=1&full=1", "items", {}}
				}, 0});
				{
					tater::Entry games;
					games.title = "Games";
					games.detail = "Choose Switch games and ROMs.";
					games.children = game_center_entries();
					app.stack.back().entries.push_back(std::move(games));
				}
				++app.generation;
				return;
            case 3: app.settings_page = SettingsPage::Files; app.file_path = "sdmc:/"; scan_files(app); break;
            case 4: app.settings_page = SettingsPage::Homebrew; scan_homebrew(app); break;
            case 5: app.ftp_settings = true; app.ftp_selected = 0; return;
            case 6: app.update_settings = true; app.update_selected = 0; return;
            case 7: app.settings_page = SettingsPage::Features; break;
            case 8: app.settings_page = SettingsPage::Colors;
                    app.setting_selected = static_cast<int>(app.accent); return;
            case 9: app.settings_page = SettingsPage::Sounds;
                    app.setting_selected = static_cast<int>(app.sound_pack); return;
            case 10: app.settings_page = SettingsPage::Display; break;
            case 11: app.settings_page = SettingsPage::Controls; break;
            case 12: app.confirm_game_activity = true; return;
            case 13: app.confirm_boot_logo = true; return;
            case 14: app.confirm_home_boot = true; return;
            default: break;
            }
            app.setting_selected = 0;
            return;
        case SettingsPage::Server:
            if (app.setting_selected == 0) {
                keyboard("Server IPv4 address and port", app.address, 23);
                if (!app.address.empty() && !tater::valid_address(app.address))
                    app.notice = "Use an address like 192.168.1.20:4229.";
            } else if (app.setting_selected == 1) keyboard("Six-digit pairing code", app.pin, 6);
            else if (app.setting_selected == 2) {
                if (start_task(app, true)) app.notice = "Pairing with Tater Tube Server...";
            } else {
                app.token.clear(); app.pin.clear(); app.picks_linked = false;
                std::remove(kSettings); app.stack.clear(); app.settings = false;
                app.settings_page = SettingsPage::Root;
                app.notice = "Server pairing removed.";
            }
            return;
        case SettingsPage::Features:
            app.home_features ^= 1u << app.setting_selected;
            app.home_selected = 0;
            if (!save_options(app)) app.notice = "Could not save the Home features.";
            return;
        case SettingsPage::Colors:
            app.accent = static_cast<unsigned>(app.setting_selected);
            switch_ui_set_accent(app.accent);
            if (!save_options(app)) app.notice = "Could not save the highlight color.";
            return;
        case SettingsPage::Sounds:
            app.sound_pack = static_cast<unsigned>(app.setting_selected);
            if (app.sound_pack == kSoundOff && app.menu_audio) {
                SDL_CloseAudioDevice(app.menu_audio);
                app.menu_audio = 0;
            }
            if (!save_options(app)) app.notice = "Could not save the menu sounds setting.";
            menu_cue(app, kCueSelect);
            return;
        case SettingsPage::Files:
        case SettingsPage::Homebrew:
            if (app.file_entries.empty() || app.file_selected >= int(app.file_entries.size())) return;
            if (!app.file_entries[app.file_selected].path.empty()) {
                app.file_path = app.file_entries[app.file_selected].path;
                scan_files(app);
            } else if (!app.file_entries[app.file_selected].file_id.empty()) {
                launch_homebrew(app, app.file_entries[app.file_selected]);
            } else app.notice = "This file cannot be opened here.";
            return;
        case SettingsPage::Display:
        case SettingsPage::Controls: return;
        }
    }
    if (app.stack.empty()) {
        const int selected = app.home_selected;
        const auto homes = home_entries(!app.token.empty(), app.picks_linked, app.home_features);
        if (selected < 0 || selected >= int(homes.size())) return;
        const auto &entry = homes[selected];
        if (app.token.empty()) {
            app.settings = true; app.settings_page = SettingsPage::Server;
            app.setting_selected = 0; return;
        }
        if (entry.title == "The Tube") {
            app.stack.push_back({"The Tube", tube_entries(), 0});
            ++app.generation;
            return;
        }
        if (entry.title == "Game Center") {
            app.stack.push_back({"Game Center", game_center_entries(), 0});
            ++app.generation;
            return;
        }
        if (entry.title == "PC Link") { launch_pc_link(app); return; }
        start_task(app, false, entry.title, entry.path, entry.array);
        return;
    }
    View &view = app.stack.back();
    if (view.entries.empty()) return;
    const auto &entry = view.entries[view.selected];
	if (app.stack.front().title == "Sync Offline" &&
		entry.children.empty() && entry.path.empty()) {
		if (!tater::offline_toggle(entry)) {
			app.notice = "Could not save this offline selection.";
			return;
		}
		view.entries[view.selected].detail = tater::offline_selected(entry) ?
			"Selected for offline sync" : "Press A to select for offline sync";
		app.notice = tater::offline_selected(entry) ? "Selected. Press Y to sync." : "Removed from offline sync.";
		return;
	}
    if (!entry.children.empty()) {
        app.stack.push_back({entry.title, entry.children, 0});
        ++app.generation;
    } else if (entry.array == "stream_search") {
        std::string query;
        if (keyboard("Search Stream", query, 80)) {
            if (query.size() < 3) app.notice = "Enter at least 3 characters.";
            else start_task(app, false, "Search: " + query,
                "/api/tater/usenet/search?q=" + tater::encode_query(query), "items");
        }
    } else if (!entry.path.empty()) {
        start_task(app, false, entry.title, entry.path, entry.array);
    } else if (!entry.nzb_url.empty() && entry.stream_url.empty()) {
        if (start_stream(app, entry)) app.notice = "Preparing Stream on the server...";
    } else if (!entry.file_id.empty()) {
        if (in_picks(app)) stop_voice(app);
        if (!entry.system.empty() && entry.system != "switch") {
            if (tater::rom_installed(entry)) launch_rom(app, entry);
            else if (start_rom_download(app, entry)) app.notice = "Downloading ROM from your server...";
        } else if (entry.status_known && entry.installed && entry.application_id) {
            if (tater::home_boot_active()) {
                show_launch(app, entry.title, "SWITCH GAME");
                if (!tater::home_request_launch(entry.application_id)) {
                    app.launch_pending = false;
                    app.notice = "Retro HOME could not hand this game to Switch.";
                } else tater::mark_application_played(entry.application_id);
            } else {
                const Result rc = appletRequestLaunchApplication(entry.application_id, nullptr);
                if (R_SUCCEEDED(rc)) {
                    tater::mark_application_played(entry.application_id);
                    app.running = false;
                }
                else {
                    char error[80];
                    std::snprintf(error, sizeof(error), "Switch could not launch this game (0x%08X).", rc);
                    app.notice = error;
                }
            }
        } else if (start_package_check(app, entry))
            app.notice = "Checking base, update and DLC packages...";
    } else if (!entry.stream_url.empty()) {
        if (in_picks(app)) {
            stop_voice(app);
            finish_worker(app.voice_task.thread);
        }
        release_menu_audio(app);
        if (app.stack.front().title == "Tape Deck") {
            const auto tracks = view.entries;
            app.notice = tater::play_music(app.renderer, app.ui_texture, pad, app.address,
                app.token, tracks, view.selected, app.github_update.newer);
        } else {
            const std::string url = entry.stream_url.rfind("sdmc:/", 0) == 0 ?
				entry.stream_url : tater::media_playback_url(app.address, app.token, entry.stream_url);
            if (url.empty()) app.notice = "This server video URL is unavailable.";
            else {
                const bool live = app.stack.front().title == "Over The Air" || view.title == "Tube TV";
                const bool public_access = app.stack.front().title == "Public Access";
                std::vector<tater::VideoChannel> channels;
                int selected_channel = -1;
                if (live) {
                    for (size_t i = 0; i < view.entries.size(); ++i) {
                        const auto &candidate = view.entries[i];
                        if (candidate.stream_url.empty()) continue;
                        std::string candidate_url = tater::media_playback_url(
                            app.address, app.token, candidate.stream_url);
                        if (candidate_url.empty()) continue;
                        if (i == static_cast<size_t>(view.selected))
                            selected_channel = static_cast<int>(channels.size());
                        channels.push_back({candidate.title, std::move(candidate_url), static_cast<int>(i)});
                    }
                }
                tater::VideoPlaybackResult played;
                app.notice = tater::play_video(app.renderer, pad, url, entry.title, live,
                                               public_access ? app.token : std::string{},
                                               channels, &selected_channel, &played);
                if (url.rfind("sdmc:/", 0) == 0 && !entry.category_id.empty() &&
                    !entry.media_path.empty() && (played.watched_seconds || played.completed)) {
                    const unsigned long long event_id = static_cast<unsigned long long>(svcGetSystemTick());
                    const std::string body = "{\"title\":" + tater::history_json_string(entry.title) +
                        ",\"mediaType\":" + tater::history_json_string(entry.media_type) +
                        ",\"categoryId\":" + tater::history_json_string(entry.category_id) +
                        ",\"sourceIndex\":" + std::to_string(entry.source_index) +
                        ",\"path\":" + tater::history_json_string(entry.media_path) +
                        ",\"positionMs\":" + std::to_string(played.position_seconds * 1000ull) +
                        ",\"durationMs\":" + std::to_string(entry.duration_seconds * 1000ull) +
                        ",\"watchedMs\":" + std::to_string(played.watched_seconds * 1000ull) +
                        ",\"playbackActive\":false,\"completed\":" +
                        (played.completed ? "true" : "false") +
                        ",\"viewingEventId\":\"switch-" + std::to_string(std::time(nullptr)) +
                        "-" + std::to_string(event_id) + "\"}";
                    if (!tater::queue_history(app.address, app.token, "/api/tater/playstate", body))
                        app.notice = "Could not save offline watch history.";
                } else if (!entry.nzb_url.empty() && played.watched_seconds) {
                    const std::string body = "{\"playStateId\":" +
                        tater::history_json_string(entry.playstate_id) +
                        ",\"title\":" + tater::history_json_string(entry.title) +
                        ",\"mediaType\":" + tater::history_json_string(entry.media_type) +
                        ",\"nzbUrl\":" + tater::history_json_string(entry.nzb_url) +
                        ",\"positionMs\":" + std::to_string(played.position_seconds * 1000ull) +
                        ",\"watchedMs\":" + std::to_string(played.watched_seconds * 1000ull) +
                        ",\"playbackActive\":false,\"completed\":false,\"viewingEventId\":\"switch-" +
                        std::to_string(std::time(nullptr)) + "-" +
                        std::to_string(static_cast<unsigned long long>(svcGetSystemTick())) + "\"}";
                    if (!tater::queue_history(app.address, app.token, "/api/tater/playstate", body))
                        app.notice = "Could not save Stream watch history.";
                }
                if (selected_channel >= 0 && selected_channel < static_cast<int>(channels.size()))
                    view.selected = channels[selected_channel].entry_index;
            }
        }
    } else {
        app.notice = "This item cannot be played yet.";
    }
}

void install_missing(App &app) {
    if (in_picks(app)) { start_voice(app); return; }
    if (app.task.running || app.settings || app.ftp_settings || app.update_settings ||
        app.confirm_install || app.confirm_update || app.confirm_game_activity || app.confirm_boot_logo ||
        app.confirm_home_boot || app.stack.empty() ||
        app.stack.back().title != "Switch Games") return;
    View &view = app.stack.back();
    if (view.entries.empty()) return;
    const auto &entry = view.entries[view.selected];
    if (entry.installed && (entry.pending_updates || entry.pending_dlc) &&
        start_package_check(app, entry))
        app.notice = "Checking missing update and DLC packages...";
}

void move(App &app, int delta) {
    if (app.confirm_game_activity || app.confirm_boot_logo || app.confirm_home_boot) return;
    if (in_picks(app) && !app.stack.back().entries.empty()) {
        View &view = app.stack.back();
        std::vector<int> watch, play;
        for (int index = 0; index < int(view.entries.size()); ++index)
            (view.entries[index].pick_game ? play : watch).push_back(index);
        const bool game = view.entries[view.selected].pick_game;
        const auto &group = game ? play : watch;
        const int current = int(std::find(group.begin(), group.end(), view.selected) - group.begin());
        if (delta == -1 || delta == 1) {
            view.selected = group[std::clamp(current + delta, 0, int(group.size()) - 1)];
        } else {
            const auto &target = delta < 0 ? watch : play;
            if (!target.empty()) view.selected = target[std::min(current, int(target.size()) - 1)];
        }
        if (view.entries[view.selected].pick_game) view.pick_play = view.selected;
        else view.pick_watch = view.selected;
        return;
    }
    int *selected = app.ftp_settings ? &app.ftp_selected :
                    app.update_settings ? &app.update_selected :
                    app.settings ? (file_list_page(app) ? &app.file_selected : &app.setting_selected) :
                    app.stack.empty() ? &app.home_selected : &app.stack.back().selected;
    const int count = app.ftp_settings ? 5 : app.update_settings ? 6 : app.settings ?
                      static_cast<int>(settings_entries(app).size()) :
                      app.stack.empty() ? static_cast<int>(home_entries(!app.token.empty(), app.picks_linked, app.home_features).size())
                                                       : static_cast<int>(app.stack.back().entries.size());
    if (count < 1) return;
    *selected = std::clamp(*selected + delta, 0, count - 1);
}

void back(App &app) {
	if (app.confirm_clear_offline) { app.confirm_clear_offline = false; return; }
	if (app.offline_task.thread) {
		app.offline_task.cancel = true;
		app.notice = "Canceling offline sync...";
		return;
	}
    if (app.task.running && (app.task.installing || app.task.downloading_rom ||
                             app.task.preparing_stream)) {
        app.task.cancel = true;
        app.notice = app.task.preparing_stream ? "Canceling Stream preparation..." :
            app.task.downloading_rom ? "Canceling ROM download..." :
            "Canceling installation and cleaning up...";
        return;
    }
    if (app.confirm_update) {
        app.confirm_update = 0;
        return;
    }
    if (app.confirm_game_activity) {
        app.confirm_game_activity = false;
        return;
    }
    if (app.confirm_boot_logo) {
        app.confirm_boot_logo = false;
        return;
    }
    if (app.confirm_home_boot) {
        app.confirm_home_boot = false;
        return;
    }
    if (app.confirm_install) {
        app.confirm_install = false;
        return;
    }
    if (app.ftp_settings) app.ftp_settings = false;
    else if (app.update_settings) app.update_settings = false;
    else if (app.settings && app.settings_page == SettingsPage::Files && app.file_path != "sdmc:/") {
        const size_t slash = app.file_path.find_last_of('/');
        app.file_path = slash == std::string::npos || slash <= 5 ? "sdmc:/" : app.file_path.substr(0, slash);
        scan_files(app);
    } else if (app.settings && app.settings_page != SettingsPage::Root) {
        app.settings_page = SettingsPage::Root;
        app.setting_selected = 0;
    } else if (app.settings) app.settings = false;
    else if (!app.stack.empty()) {
        const bool offline_root = app.stack.size() == 1 &&
            (app.stack.front().title == "Offline Library" ||
             app.stack.front().title == "Sync Offline");
        const int offline_setting = app.stack.front().title == "Offline Library" ? 1 : 2;
        if (in_picks(app)) stop_voice(app);
        app.stack.pop_back();
        if (offline_root) {
            app.settings = true;
            app.settings_page = SettingsPage::Root;
            app.setting_selected = offline_setting;
        }
    } else { app.settings = true; app.settings_page = SettingsPage::Root; app.setting_selected = 0; }
    ++app.generation;
}

} // namespace

int main(int argc, char **argv) {
    fsdevMountSdmc();
    socketInitializeDefault();
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_TIMER) != 0) {
        return 1;
    }
    // A boot module uses this PID to distinguish Retro from a game title
    // overridden to run homebrew. It does not need the pairing token here.
    u64 retro_pid = 0;
    if (R_SUCCEEDED(svcGetProcessId(&retro_pid, CUR_PROCESS_HANDLE)) && retro_pid) {
        FILE *marker = std::fopen(kActivityPid, "wb");
        if (marker) {
            std::fprintf(marker, "%llu\n", static_cast<unsigned long long>(retro_pid));
            std::fclose(marker);
        }
    }
    App app;
    if (argc > 0 && argv && argv[0]) {
        std::string path = argv[0];
        if (path.rfind("/switch/", 0) == 0) path = "sdmc:" + path;
        if (tater::supported_switch_nro_path(path)) app.running_nro_path = path;
    }
    if (app.running_nro_path.empty() && !(argc > 0 && argv && argv[0] &&
        std::string(argv[0]).find(".nro") != std::string::npos)) {
        struct stat root{}, alternate{};
        const bool has_root = stat(tater::kSwitchNro, &root) == 0 && S_ISREG(root.st_mode);
        const bool has_alternate = stat(tater::kSwitchAlternateNro, &alternate) == 0 &&
                                   S_ISREG(alternate.st_mode);
        if (has_alternate || has_root)
            app.running_nro_path = has_alternate ? tater::kSwitchAlternateNro : tater::kSwitchNro;
    }
    tater::hide_legacy_switch_backup(app.running_nro_path);
    app.task.mutex = SDL_CreateMutex();
    app.art_task.mutex = SDL_CreateMutex();
	app.offline_task.mutex = SDL_CreateMutex();
    load_pairing(app);
    load_options(app);
    poll_link(app);
    app.github_next_at = SDL_GetTicks() + 10000u;
    app.notice = tater::home_launch_error();
    const std::string support_error = tater::finish_switch_support_update(TATER_SWITCH_VERSION);
    if (!support_error.empty()) app.notice = support_error;
    app.home_boot = tater::home_boot_enabled();
    app.boot_logo = tater::boot_logo_enabled();
    app.game_activity = tater::game_activity_enabled();
    if (app.boot_logo && tater::boot_logo_update_available()) {
        const std::string updated = tater::set_boot_logo_enabled(true);
        if (updated.find("Could not") == 0) app.notice = updated;
    }
    app.window = SDL_CreateWindow("Tater Tube Retro", SDL_WINDOWPOS_CENTERED,
                                   SDL_WINDOWPOS_CENTERED, 1280, 720, SDL_WINDOW_SHOWN);
    app.renderer = app.window ? SDL_CreateRenderer(app.window, -1, SDL_RENDERER_ACCELERATED) : nullptr;
    if (!app.renderer) return 1;
    SDL_RenderSetLogicalSize(app.renderer, 1280, 720);
    app.ui_texture = SDL_CreateTexture(app.renderer, SDL_PIXELFORMAT_RGBA32,
                                       SDL_TEXTUREACCESS_STREAMING, 1280, 720);
    if (!app.ui_texture) return 1;
    switch_ui_set_accent(app.accent);
    const bool returned_from_game = std::remove(
        "sdmc:/switch/tater-tube-retro/home-resume.flag") == 0;
    tater::finish_rom_launch(app.address, app.token,
                             returned_from_game || !tater::home_boot_active());
    if (!returned_from_game) {
        if (const void *startup = switch_ui_startup_frame()) {
            SDL_UpdateTexture(app.ui_texture, nullptr, startup, 1280 * 4);
            SDL_RenderCopy(app.renderer, app.ui_texture, nullptr, nullptr);
            SDL_RenderPresent(app.renderer);
            SDL_Delay(1500);
        }
    }
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    StatusServices status_services;
    status_services.network = R_SUCCEEDED(nifmInitialize(NifmServiceType_User));
    status_services.battery = R_SUCCEEDED(psmInitialize());
    NavigationRepeat navigation_repeat;
    refresh_ftp(app);
    while (appletMainLoop() && app.running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) if (event.type == SDL_QUIT) app.running = false;
        padUpdate(&pad);
        poll_system_status(status_services, pad);
        if (app.launch_pending) {
            const uint32_t now = SDL_GetTicks();
            if (!app.launch_status_checked || now - app.launch_status_checked >= 200) {
                app.launch_status_checked = now;
                const std::string status = tater::home_launch_status();
                if (!status.empty()) app.launch_detail = status;
            }
            const std::string error = tater::home_launch_error();
            if (!error.empty()) {
                app.launch_pending = false;
                app.notice = error;
            } else if (SDL_GetTicks() - app.launch_since > 30000) {
                std::remove("sdmc:/switch/tater-tube-retro/home-launch-request.txt");
                app.launch_pending = false;
                app.notice = "Switch did not start this item. Please try again.";
            }
            poll_art(app);
            draw(app);
            SDL_Delay(33);
            continue;
        }
        const u64 pressed = padGetButtonsDown(&pad);
        if (pressed & HidNpadButton_Plus) {
            if (app.task.running && (app.task.installing || app.task.downloading_rom ||
                                     app.task.preparing_stream)) back(app);
            else app.running = false;
        }
        if (pressed & HidNpadButton_B) { menu_cue(app, kCueBack); back(app); }
        switch (navigation_step(navigation_repeat, pressed, padGetButtons(&pad), SDL_GetTicks())) {
        case Navigation::Up: menu_cue(app, kCueMove); move(app, -1); break;
        case Navigation::Down: menu_cue(app, kCueMove); move(app, 1); break;
        case Navigation::PageBack: menu_cue(app, kCuePage); move(app, -kRows); break;
        case Navigation::PageForward: menu_cue(app, kCuePage); move(app, kRows); break;
        case Navigation::FastBack: menu_cue(app, kCuePage); move(app, -kRows * 4); break;
        case Navigation::FastForward: menu_cue(app, kCuePage); move(app, kRows * 4); break;
        case Navigation::None: break;
        }
        if (pressed & HidNpadButton_A) {
            if (!(app.settings && app.settings_page == SettingsPage::Sounds)) menu_cue(app, kCueSelect);
            select(app, pad);
        }
		if (pressed & HidNpadButton_X) {
			if (!app.offline_task.thread && app.stack.size() == 1 &&
				app.stack.front().title == "Sync Offline") app.confirm_clear_offline = true;
			else install_missing(app);
		}
		if (pressed & HidNpadButton_Y && !app.stack.empty() &&
			app.stack.front().title == "Sync Offline") start_offline_sync(app);
        poll_task(app);
		poll_offline_sync(app);
        poll_offline_titles(app);
        poll_link(app);
        poll_history(app);
        poll_github(app);
        poll_support(app);
        poll_voice(app);
        poll_art(app);
        poll_pick_art(app);
        if (SDL_GetTicks() - app.ftp_check_at >= 2000) {
            app.ftp_check_at = SDL_GetTicks();
            refresh_ftp(app);
        }
        draw(app);
        SDL_Delay(33);
    }
    if (app.task.running) {
        app.task.cancel = true;
        finish_worker(app.task.thread);
    }
    app.voice_task.cancel = true;
    finish_worker(app.voice_task.thread);
    finish_worker(app.link_task.thread);
    finish_worker(app.history_task.thread);
    finish_worker(app.github_task.thread);
    finish_worker(app.support_task.thread);
    finish_worker(app.pick_art_task.thread);
    if (app.art_task.running) finish_worker(app.art_task.thread);
	if (app.offline_task.thread) {
		app.offline_task.cancel = true;
		finish_worker(app.offline_task.thread);
	}
    app.offline_title_task.cancel = true;
    finish_worker(app.offline_title_task.thread);
    SDL_DestroyMutex(app.task.mutex);
    SDL_DestroyMutex(app.art_task.mutex);
	SDL_DestroyMutex(app.offline_task.mutex);
    if (app.menu_audio) SDL_CloseAudioDevice(app.menu_audio);
    switch_ui_close();
    SDL_DestroyTexture(app.ui_texture);
    SDL_DestroyRenderer(app.renderer);
    SDL_DestroyWindow(app.window);
    SDL_Quit();
    ftp_stop();
    std::remove(kActivityPid);
    if (status_services.battery) psmExit();
    if (status_services.network) nifmExit();
    socketExit();
    fsdevUnmountAll();
    return 0;
}
