#include "home_boot.hpp"

#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
extern "C" {
#include <switch/crypto/sha256.h>
}

namespace tater {
namespace {

constexpr const char *kSupport = "sdmc:/switch/tater-tube-retro/home-support";
constexpr const char *kInstalled = "sdmc:/atmosphere/contents/0100000000001000/exefs.nsp";
constexpr const char *kSource = "sdmc:/switch/tater-tube-retro/home-support/exefs.nsp";
constexpr const char *kNative = "sdmc:/ulaunch/bin/uRetro/main";
constexpr const char *kNativeSource = "sdmc:/switch/tater-tube-retro/home-support/ulaunch/bin/uRetro/main";
constexpr const char *kFlag = "sdmc:/switch/tater-tube-retro/home-enabled.flag";
constexpr const char *kOwned = "sdmc:/switch/tater-tube-retro/home-owned.flag";
constexpr const char *kBackendReady = "sdmc:/switch/tater-tube-retro/home-backend-running.flag";
constexpr const char *kLaunchRequest = "sdmc:/switch/tater-tube-retro/home-launch-request.txt";
constexpr const char *kLaunchError = "sdmc:/switch/tater-tube-retro/home-launch-error.txt";
constexpr const char *kLaunchStatus = "sdmc:/switch/tater-tube-retro/home-launch-status.txt";
constexpr const char *kActivitySource = "sdmc:/switch/tater-tube-retro/activity-support/exefs.nsp";
constexpr const char *kActivityInstalled = "sdmc:/atmosphere/contents/4200000000005452/exefs.nsp";
constexpr const char *kActivityFlag = "sdmc:/atmosphere/contents/4200000000005452/flags/boot2.flag";
constexpr const char *kBackendSha256 = "050ac3f282a2852c1016fc43506946156a57165916d4f69246e3a28ffaab8af7";
constexpr const char *kEarlierBackendSha256[] = {
    "40679d13c6c141b57b59151de5360140c0d3fbe2dba215fc53b40d14c0d56d1c",
    "b1c12af33f863377cda00a3a218c3eb7e049f0edd7b4022ad59396a70a65f704",
    "7f2bf6cc6cda19884c1cc54fc7881b6e28784c478d407e51a99cea7c912dffb7",
    "d8d6265f41c003267ccfaffdb3723a081cfcb5f800ab1b8551f287fa1c617c73",
    "82815a06f0cc384a3c5495aa4624f5c9a4dcae0208d8a065063579cc5370b56f",
    "30699fad9f63c938c0b492ed3135f7cee9cfae04d2397ab7f77c1b85f6b86fdb",
    "c8d4b07339fb0c4d6c444974fcea7f2e183fea82bf178abbaa12643a222fee81",
    "aa26d47f33f8d78bfa73243b4c0ca643ce69ecf18cad95e192a66dc09c958299",
    "c7d20d07a403433e9686f61028eeb9fc62b410252272fd1b2f3a64015452d3d6",
    "c0bf9fe968b144fc3a83fe404f73f44461b414ce639961b3084e59cca22a78ff",
    "62fd50cdb8571c58072c71d4d30b1f7720f28964b3377f70db6dd9d8f499ff42",
    "ee53b031c576eeb666b9bd36c58643592be485ceff4ce2cf5d5b499314b88f4e",
    "020a784f8951fc2a8a7a4d311d4d302ce4bcfa4bee411d335a1b5770754bb12f",
    "e4fb66b9c733526e5417c3f18b89854f64011420f33e73fd9eff67ec6abf8057",
    "c7f0218463d7d67c8c73af2ed03b443f68687c9377fef35d6a7f5a7bb2a87e11",
    "7382251b01630482694835f6611511aaa3aca368a5575f3ddf91e9a54d9329c0",
    "a0514bf97e01ab6ec9b739558b08a9a0896e428c2820f8a6ca9553d334bf4b43",
    "e9281378a416851ea18f8c25588aa17e384a16b56843f35db00ef3db7b0b5149"
};

bool regular_file(const std::string &path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool folder(const std::string &path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool make_folder(const std::string &path) {
    if (folder(path)) return true;
    const auto slash = path.rfind('/');
    if (slash != std::string::npos && slash > 5 && !make_folder(path.substr(0, slash))) return false;
    return mkdir(path.c_str(), 0755) == 0 || folder(path);
}

bool same_file(const std::string &left, const std::string &right) {
    struct stat a{}, b{};
    if (stat(left.c_str(), &a) != 0 || stat(right.c_str(), &b) != 0 ||
        !S_ISREG(a.st_mode) || !S_ISREG(b.st_mode) || a.st_size != b.st_size) return false;
    FILE *fa = std::fopen(left.c_str(), "rb"), *fb = std::fopen(right.c_str(), "rb");
    if (!fa || !fb) {
        if (fa) std::fclose(fa);
        if (fb) std::fclose(fb);
        return false;
    }
    unsigned char ba[32768], bb[32768];
    bool equal = true;
    while (equal) {
        const size_t na = std::fread(ba, 1, sizeof(ba), fa);
        const size_t nb = std::fread(bb, 1, sizeof(bb), fb);
        if (na != nb || std::memcmp(ba, bb, na) != 0) equal = false;
        if (na == 0 || na < sizeof(ba)) break;
    }
    if (std::ferror(fa) || std::ferror(fb)) equal = false;
    std::fclose(fa);
    std::fclose(fb);
    return equal;
}

std::string sha256_hex(const std::string &path) {
    FILE *file = std::fopen(path.c_str(), "rb");
    if (!file) return {};
    Sha256Context context;
    sha256ContextCreate(&context);
    unsigned char buffer[32768], digest[32];
    size_t count;
    while ((count = std::fread(buffer, 1, sizeof(buffer), file)) != 0)
        sha256ContextUpdate(&context, buffer, count);
    const bool read_okay = !std::ferror(file);
    std::fclose(file);
    if (!read_okay) return {};
    sha256ContextGetHash(&context, digest);
    char hex[65];
    for (unsigned i = 0; i < sizeof(digest); ++i)
        std::snprintf(hex + i * 2, 3, "%02x", digest[i]);
    return hex;
}

bool backend_matches(const std::string &path, bool accept_earlier = false) {
    const std::string hex = sha256_hex(path);
    if (hex == kBackendSha256) return true;
    if (accept_earlier)
        for (const char *known : kEarlierBackendSha256)
            if (hex == known) return true;
    return false;
}

bool native_support_matches() {
    FILE *file = std::fopen("sdmc:/switch/tater-tube-retro/home-support/native-home.sha256", "rb");
    if (!file) return false;
    char expected[66]{};
    const size_t count = std::fread(expected, 1, 65, file);
    const int extra = std::fgetc(file);
    const bool read_okay = !std::ferror(file);
    const bool closed = std::fclose(file) == 0;
    const bool exact = count == 65 && expected[64] == '\n' &&
                       extra == EOF && read_okay && closed;
    if (!exact) return false;
    for (unsigned i = 0; i < 64; ++i)
        if (!((expected[i] >= '0' && expected[i] <= '9') ||
              (expected[i] >= 'a' && expected[i] <= 'f'))) return false;
    expected[64] = 0;
    return sha256_hex(kNativeSource) == expected;
}

bool copy_file(const std::string &source, const std::string &target) {
    if (same_file(source, target)) return true;
    const auto slash = target.rfind('/');
    if (slash == std::string::npos || !make_folder(target.substr(0, slash))) return false;
    const std::string temporary = target + ".tater-part";
    FILE *in = std::fopen(source.c_str(), "rb"), *out = std::fopen(temporary.c_str(), "wb");
    if (!in || !out) {
        if (in) std::fclose(in);
        if (out) std::fclose(out);
        std::remove(temporary.c_str());
        return false;
    }
    unsigned char buffer[32768];
    bool okay = true;
    while (okay) {
        const size_t count = std::fread(buffer, 1, sizeof(buffer), in);
        if (count && std::fwrite(buffer, 1, count, out) != count) okay = false;
        if (count < sizeof(buffer)) {
            if (std::ferror(in)) okay = false;
            break;
        }
    }
    if (std::fclose(out) != 0) okay = false;
    std::fclose(in);
    if (!okay || !same_file(source, temporary)) {
        std::remove(temporary.c_str());
        return false;
    }
    // FAT does not replace an existing destination in rename(). Keep a
    // recoverable copy until the fully verified replacement is in place.
    const bool replacing = regular_file(target);
    const std::string previous = target + ".tater-prev";
    if (replacing) {
        std::remove(previous.c_str());
        if (std::rename(target.c_str(), previous.c_str()) != 0) {
            std::remove(temporary.c_str());
            return false;
        }
    }
    if (std::rename(temporary.c_str(), target.c_str()) != 0) {
        if (replacing) std::rename(previous.c_str(), target.c_str());
        std::remove(temporary.c_str());
        return false;
    }
    if (replacing) std::remove(previous.c_str());
    return true;
}

bool copy_tree(const std::string &source, const std::string &target) {
    if (!make_folder(target)) return false;
    DIR *dir = opendir(source.c_str());
    if (!dir) return false;
    bool okay = true;
    while (okay) {
        dirent *item = readdir(dir);
        if (!item) break;
        if (std::strcmp(item->d_name, ".") == 0 || std::strcmp(item->d_name, "..") == 0) continue;
        const std::string child_source = source + "/" + item->d_name;
        const std::string child_target = target + "/" + item->d_name;
        struct stat st{};
        if (stat(child_source.c_str(), &st) != 0) okay = false;
        else if (S_ISDIR(st.st_mode)) okay = copy_tree(child_source, child_target);
        else if (S_ISREG(st.st_mode)) okay = copy_file(child_source, child_target);
    }
    closedir(dir);
    return okay;
}

bool mark(const char *path) {
    FILE *file = std::fopen(path, "wb");
    return file && std::fclose(file) == 0;
}

}  // namespace

bool home_boot_enabled() {
    return regular_file(kFlag) && regular_file(kInstalled) &&
           regular_file(kNative) && regular_file(kOwned);
}

bool home_boot_active() {
    return home_boot_enabled() && regular_file(kBackendReady);
}

bool game_activity_enabled() {
    return regular_file(kActivityFlag) && regular_file(kActivityInstalled);
}

std::string set_game_activity_enabled(bool enabled) {
    if (!enabled) {
        if (!regular_file(kActivityFlag)) return "Game Activity is already Off.";
        if (std::remove(kActivityFlag) != 0) return "Could not disable Game Activity.";
        return "Game Activity is Off. Fully restart the Switch to apply.";
    }
    FILE *source = std::fopen(kActivitySource, "rb");
    if (!source) return "Game Activity support is missing from this Switch package.";
    unsigned char header[4]{};
    const bool valid = std::fread(header, 1, sizeof(header), source) == sizeof(header) &&
                       std::memcmp(header, "PFS0", sizeof(header)) == 0 &&
                       std::fseek(source, 0, SEEK_END) == 0 &&
                       std::ftell(source) >= 65536 && std::ftell(source) <= 2 * 1024 * 1024;
    std::fclose(source);
    if (!valid) return "Game Activity support is incomplete.";
    if (!copy_file(kActivitySource, kActivityInstalled))
        return "Could not install the Game Activity module.";
    if (!make_folder("sdmc:/atmosphere/contents/4200000000005452/flags") ||
        !mark(kActivityFlag))
        return "Could not enable Game Activity at startup.";
    return "Game Activity is On. Fully restart the Switch to apply.";
}

bool home_request_launch(uint64_t application_id) {
    if (!home_boot_active() || application_id == 0 || regular_file(kLaunchRequest)) return false;
    std::remove(kLaunchError);
    std::remove(kLaunchStatus);
    const std::string temporary = std::string(kLaunchRequest) + ".part";
    FILE *file = std::fopen(temporary.c_str(), "wb");
    if (!file) return false;
    const bool wrote = std::fprintf(file, "TATER_RETRO_LAUNCH %016llX\n",
                                    static_cast<unsigned long long>(application_id)) > 0;
    const bool closed = std::fclose(file) == 0;
    if (!wrote || !closed || std::rename(temporary.c_str(), kLaunchRequest) != 0) {
        std::remove(temporary.c_str());
        return false;
    }
    return true;
}

bool home_request_homebrew(const std::string &nro_path, const std::string &argv,
                           bool close_on_home) {
    if (!home_boot_active() || regular_file(kLaunchRequest) ||
        nro_path.size() >= 512 || argv.size() >= 2048 ||
        nro_path.rfind("sdmc:/", 0) != 0 ||
        nro_path.size() < 4 || nro_path.substr(nro_path.size() - 4) != ".nro" ||
        nro_path.find('\n') != std::string::npos || argv.find('\n') != std::string::npos ||
        !regular_file(nro_path)) return false;
    std::remove(kLaunchError);
    std::remove(kLaunchStatus);
    const std::string temporary = std::string(kLaunchRequest) + ".part";
    FILE *file = std::fopen(temporary.c_str(), "wb");
    if (!file) return false;
    const bool wrote = std::fprintf(file, "%s\n%s\n%s\n",
                                    close_on_home ? "TATER_RETRO_HOMEBREW_CLOSE_ON_HOME" :
                                                    "TATER_RETRO_HOMEBREW",
                                    nro_path.c_str(), argv.c_str()) > 0;
    const bool closed = std::fclose(file) == 0;
    if (!wrote || !closed || std::rename(temporary.c_str(), kLaunchRequest) != 0) {
        std::remove(temporary.c_str());
        return false;
    }
    return true;
}

std::string home_launch_error() {
    FILE *file = std::fopen(kLaunchError, "rb");
    if (!file) return {};
    char message[160]{};
    const bool read = std::fgets(message, sizeof(message), file) != nullptr;
    std::fclose(file);
    std::remove(kLaunchError);
    if (!read) return "Could not launch the selected item.";
    const size_t length = std::strlen(message);
    if (length && message[length - 1] == '\n') message[length - 1] = 0;
    return message;
}

std::string home_launch_status() {
    FILE *file = std::fopen(kLaunchStatus, "rb");
    if (!file) return {};
    char message[80]{};
    const bool read = std::fgets(message, sizeof(message), file) != nullptr;
    std::fclose(file);
    std::remove(kLaunchStatus);
    if (!read) return {};
    const size_t length = std::strlen(message);
    if (length && message[length - 1] == '\n') message[length - 1] = 0;
    return message;
}

std::string set_home_boot_enabled(bool enabled) {
    if (enabled) {
        struct stat st{};
        if (stat(kSource, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 65536 ||
            !backend_matches(kSource) ||
            !regular_file(kNativeSource) ||
            !native_support_matches() ||
            !regular_file(std::string(kSupport) + "/ulaunch/bin/uLoader/applet/main") ||
            !regular_file(std::string(kSupport) + "/ulaunch/bin/uMenu/main"))
            return "HOME support is missing from this Switch package.";
        if (regular_file(kInstalled) && !backend_matches(kInstalled, true))
            return "Another HOME replacement is installed. Leave it unchanged.";
        // Older Retro builds removed the marker when turning this setting Off,
        // but left our patched uLaunch files. Recognize those by their hash.
        const bool known_support = backend_matches("sdmc:/ulaunch/bin/uSystem/exefs.nsp", true) &&
            regular_file("sdmc:/ulaunch/bin/uLoader/applet/main") &&
            regular_file("sdmc:/ulaunch/bin/uMenu/main");
        if (folder("sdmc:/ulaunch") && !regular_file(kOwned) && !known_support)
            return "uLaunch is already installed. Leave its files unchanged.";
        if (!mark(kOwned)) return "Could not save the HOME support ownership marker.";
        if (!copy_tree(std::string(kSupport) + "/ulaunch", "sdmc:/ulaunch"))
            return "Could not copy the HOME support files to SD.";
        if (!copy_file(kSource, kInstalled))
            return "Could not install the Retro HOME backend.";
        if (!mark(kFlag))
            return "Could not save the HOME startup setting.";
        return "Boot to Retro is On. Fully restart the Switch to apply.";
    }
    if (!regular_file(kOwned)) return "Boot to Retro is already Off.";
    if (regular_file(kInstalled) && !backend_matches(kInstalled, true))
        return "HOME backend changed outside Retro. Leave it unchanged.";
    std::remove(kFlag);
    std::remove(kBackendReady);
    std::remove(kLaunchRequest);
    if (regular_file(kInstalled) && std::remove(kInstalled) != 0)
        return "Could not restore the normal Switch HOME.";
    // Retain the ownership marker for a later Off -> On transition. The
    // bundled support files remain on SD, even while stock HOME is selected.
    return "Boot to Retro is Off. Fully restart the Switch to apply.";
}

}  // namespace tater
