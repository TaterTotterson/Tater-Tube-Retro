#include "installer.hpp"
#include "game_storage.hpp"

#include <switch.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <stdexcept>
#include <sys/stat.h>
#include <vector>

namespace tater {
namespace {

constexpr const char *kJournal = "sdmc:/switch/tater-tube-retro/install-pending.txt";
constexpr size_t kBlock = 256 * 1024;

std::string hex_result(::Result rc) {
    char value[16];
    std::snprintf(value, sizeof(value), "0x%08X", rc);
    return value;
}

void check(::Result rc, const char *action) {
    if (R_FAILED(rc)) throw std::runtime_error(std::string(action) + " failed (" + hex_result(rc) + ").");
}

uint16_t u16(const uint8_t *p) { return uint16_t(p[0]) | uint16_t(p[1]) << 8; }
uint32_t u32(const uint8_t *p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
uint64_t u64(const uint8_t *p) { return uint64_t(u32(p)) | uint64_t(u32(p + 4)) << 32; }

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string hex(const uint8_t *p, size_t size) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out(size * 2, '0');
    for (size_t i = 0; i < size; ++i) {
        out[2 * i] = digits[p[i] >> 4];
        out[2 * i + 1] = digits[p[i] & 15];
    }
    return out;
}

NcmContentId content_id(const std::string &name) {
    if (name.size() < 32) throw std::runtime_error("NSP has an invalid NCA name.");
    NcmContentId id{};
    for (int i = 0; i < 16; ++i) {
        const int a = hex_digit(name[2 * i]), b = hex_digit(name[2 * i + 1]);
        if (a < 0 || b < 0) throw std::runtime_error("NSP has an invalid NCA ID.");
        id.c[i] = uint8_t((a << 4) | b);
    }
    return id;
}

bool ends_with(const std::string &value, const char *suffix) {
    const size_t length = std::strlen(suffix);
    return value.size() >= length && value.compare(value.size() - length, length, suffix) == 0;
}

const PackageInfo::File *find_file(const PackageInfo &package, const std::string &name) {
    for (const auto &file : package.contents) if (file.name == name) return &file;
    return nullptr;
}

std::vector<uint8_t> read_small(const std::string &address, const std::string &token,
                                const Entry &package, const PackageInfo::File &file) {
    if (!file.size || file.size > 1024 * 1024) throw std::runtime_error("NSP ticket or certificate is invalid.");
    auto part = read_nsp_file_range(address, token, package, file, 0, size_t(file.size));
    if (!part.ok) throw std::runtime_error(part.message);
    return std::move(part.bytes);
}

struct Content {
    NcmContentId id{};
    std::array<uint8_t, 32> hash{};
    uint64_t size = 0;
    uint8_t type = 0;
    uint8_t attr = 0;
    uint8_t id_offset = 0;
    const PackageInfo::File *file = nullptr;
};

struct Meta {
    NcmContentMetaKey key{};
    uint64_t application_id = 0;
    uint32_t required_application_version = 0;
    uint8_t attr = 0;
    uint16_t content_meta_count = 0;
    std::vector<uint8_t> extended;
    std::vector<uint8_t> meta_infos;
    std::vector<uint8_t> digest;
    std::vector<Content> contents;
};

Meta parse_cnmt(const std::vector<uint8_t> &raw, const PackageInfo &package) {
    if (raw.size() < 0x20) throw std::runtime_error("Content metadata is truncated.");
    const uint8_t *p = raw.data();
    const uint16_t ext_size = u16(p + 0x0e), count = u16(p + 0x10);
    const uint16_t meta_count = u16(p + 0x12);
    const size_t records = size_t(0x20) + ext_size;
    if ((p[0x0c] != NcmContentMetaType_Application && p[0x0c] != NcmContentMetaType_Patch &&
         p[0x0c] != NcmContentMetaType_AddOnContent) || !count || count > 128 ||
        meta_count > 128 || records > raw.size() || count > (raw.size() - records) / 0x38)
        throw std::runtime_error("Unsupported or damaged Switch content metadata.");
    Meta meta;
    meta.key.id = u64(p);
    meta.key.version = u32(p + 8);
    meta.key.type = p[0x0c];
    meta.key.install_type = NcmContentInstallType_Full;
    meta.application_id = meta.key.id;
    if (meta.key.type != NcmContentMetaType_Application) {
        if (ext_size < 8) throw std::runtime_error("Update or DLC has no parent application ID.");
        meta.application_id = u64(p + 0x20);
        if (meta.key.type == NcmContentMetaType_AddOnContent && ext_size >= 12)
            meta.required_application_version = u32(p + 0x28);
    }
    meta.attr = p[0x14];
    meta.extended.assign(p + 0x20, p + records);
    meta.contents.reserve(count);
    for (uint16_t i = 0; i < count; ++i) {
        const uint8_t *record = p + records + size_t(i) * 0x38;
        Content content;
        std::memcpy(content.hash.data(), record, 32);
        std::memcpy(content.id.c, record + 0x20, 16);
        content.size = uint64_t(u32(record + 0x30)) | uint64_t(record[0x34]) << 32;
        content.attr = record[0x35];
        content.type = record[0x36];
        content.id_offset = record[0x37];
        if (content.type == NcmContentType_DeltaFragment) continue;
        if (content.type == NcmContentType_Meta)
            throw std::runtime_error("This NSP has unsupported nested content.");
        content.file = find_file(package, hex(content.id.c, 16) + ".nca");
        if (!content.file || content.file->size != content.size)
            throw std::runtime_error("NSP is missing an NCA named by its content metadata.");
        meta.contents.push_back(content);
    }
    const size_t infos = records + size_t(count) * 0x38;
    if (meta_count > (raw.size() - infos) / sizeof(NcmContentMetaInfo))
        throw std::runtime_error("Switch content metadata references missing records.");
    const size_t digest = infos + size_t(meta_count) * sizeof(NcmContentMetaInfo);
    meta.content_meta_count = meta_count;
    meta.meta_infos.assign(p + infos, p + digest);
    if (raw.size() >= digest + 32) meta.digest.assign(p + digest, p + digest + 32);
    return meta;
}

std::vector<uint8_t> build_meta_blob(const Meta &meta, const NcmContentId &meta_id, uint64_t meta_size) {
    NcmContentMetaHeader header{};
    header.extended_header_size = uint16_t(meta.extended.size());
    header.content_count = uint16_t(meta.contents.size() + 1);
    header.content_meta_count = meta.content_meta_count;
    header.attributes = meta.attr;
    const size_t length = sizeof(header) + meta.extended.size() +
                          size_t(header.content_count) * sizeof(NcmContentInfo) +
                          meta.meta_infos.size() + meta.digest.size();
    std::vector<uint8_t> blob(length);
    std::memcpy(blob.data(), &header, sizeof(header));
    std::memcpy(blob.data() + sizeof(header), meta.extended.data(), meta.extended.size());
    uint8_t *dest = blob.data() + sizeof(header) + meta.extended.size();
    for (const auto &content : meta.contents) {
        NcmContentInfo info{};
        info.content_id = content.id;
        info.size_low = uint32_t(content.size);
        info.size_high = uint8_t(content.size >> 32);
        info.attr = content.attr;
        info.content_type = content.type;
        info.id_offset = content.id_offset;
        std::memcpy(dest, &info, sizeof(info));
        dest += sizeof(info);
    }
    NcmContentInfo info{};
    info.content_id = meta_id;
    info.size_low = uint32_t(meta_size);
    info.size_high = uint8_t(meta_size >> 32);
    info.content_type = NcmContentType_Meta;
    std::memcpy(dest, &info, sizeof(info));
    dest += sizeof(info);
    if (!meta.meta_infos.empty()) { std::memcpy(dest, meta.meta_infos.data(), meta.meta_infos.size()); dest += meta.meta_infos.size(); }
    if (!meta.digest.empty()) std::memcpy(dest, meta.digest.data(), meta.digest.size());
    return blob;
}

void append_journal(const NcmPlaceHolderId &id) {
    mkdir("sdmc:/switch", 0755);
    mkdir("sdmc:/switch/tater-tube-retro", 0755);
    FILE *file = std::fopen(kJournal, "ab");
    if (!file) throw std::runtime_error("Could not write the install recovery file.");
    const std::string line = hex(id.uuid.uuid, 16) + "\n";
    bool ok = std::fwrite(line.data(), 1, line.size(), file) == line.size();
    if (std::fclose(file) != 0) ok = false;
    if (!ok) throw std::runtime_error("Could not save the install recovery file.");
}

void recover_placeholders(NcmContentStorage &storage) {
    FILE *file = std::fopen(kJournal, "rb");
    if (!file) return;
    char line[80];
    while (std::fgets(line, sizeof(line), file)) {
        if (std::strlen(line) < 32) continue;
        NcmPlaceHolderId id{};
        bool valid = true;
        for (int i = 0; i < 16; ++i) {
            int a = hex_digit(line[i * 2]), b = hex_digit(line[i * 2 + 1]);
            if (a < 0 || b < 0) { valid = false; break; }
            id.uuid.uuid[i] = uint8_t((a << 4) | b);
        }
        bool exists = false;
        if (valid && R_SUCCEEDED(ncmContentStorageHasPlaceHolder(&storage, &exists, &id)) && exists)
            ncmContentStorageDeletePlaceHolder(&storage, &id);
    }
    std::fclose(file);
    std::remove(kJournal);
}

struct StorageTransaction {
    NcmContentStorage storage{};
    bool open = false;
    bool committed = false;
    bool db_set = false;
    NcmContentMetaKey key{};
    std::vector<NcmPlaceHolderId> placeholders;
    std::vector<NcmContentId> registered;

    ~StorageTransaction() {
        if (!open) return;
        if (!committed) {
            if (db_set) {
                NcmContentMetaDatabase db{};
                if (R_SUCCEEDED(ncmOpenContentMetaDatabase(&db, NcmStorageId_SdCard))) {
                    ncmContentMetaDatabaseRemove(&db, &key);
                    ncmContentMetaDatabaseCommit(&db);
                    ncmContentMetaDatabaseClose(&db);
                }
            }
            for (const auto &id : registered) ncmContentStorageDelete(&storage, &id);
            for (const auto &id : placeholders) ncmContentStorageDeletePlaceHolder(&storage, &id);
        }
        std::remove(kJournal);
        ncmContentStorageClose(&storage);
    }

    NcmPlaceHolderId create(const NcmContentId &id, uint64_t size) {
        NcmPlaceHolderId ph{};
        check(ncmContentStorageGeneratePlaceHolderId(&storage, &ph), "Generate placeholder ID");
        placeholders.push_back(ph);
        append_journal(ph);
        check(ncmContentStorageCreatePlaceHolder(&storage, &id, &ph, s64(size)), "Create SD placeholder");
        return ph;
    }

    void register_content(const NcmContentId &id, const NcmPlaceHolderId &ph) {
        check(ncmContentStorageFlushPlaceHolder(&storage), "Flush SD placeholder");
        check(ncmContentStorageRegister(&storage, &id, &ph), "Register SD content");
        registered.push_back(id);
        placeholders.erase(std::remove_if(placeholders.begin(), placeholders.end(),
            [&](const auto &other) { return std::memcmp(other.uuid.uuid, ph.uuid.uuid, 16) == 0; }),
            placeholders.end());
    }
};

struct Services {
    bool fs = false, ncm = false, ns = false, app_open = false;
    Service app{};
    ~Services() {
        if (app_open) serviceClose(&app);
        if (ns) nsExit();
        if (ncm) ncmExit();
        if (fs) fsExit();
    }
    void open() {
        check(fsInitialize(), "Open filesystem service"); fs = true;
        check(ncmInitialize(), "Open content manager"); ncm = true;
        check(nsInitialize(), "Open application manager"); ns = true;
        if (hosversionAtLeast(3, 0, 0)) {
            check(nsGetApplicationManagerInterface(&app), "Open application interface");
            app_open = true;
        } else app = *nsGetServiceSession_ApplicationManagerInterface();
    }
};

bool title_installed(uint64_t title_id) {
    std::array<NsApplicationRecord, 128> records{};
    for (int offset = 0;; offset += records.size()) {
        s32 count = 0;
        check(nsListApplicationRecord(records.data(), records.size(), offset, &count), "List installed titles");
        for (int i = 0; i < count; ++i) if (records[i].application_id == title_id) return true;
        if (count < int(records.size())) return false;
    }
}

std::vector<uint8_t> read_cnmt_from_placeholder(NcmContentStorage &storage, const NcmPlaceHolderId &ph) {
    char path[FS_MAX_PATH]{};
    check(ncmContentStorageGetPlaceHolderPath(&storage, path, sizeof(path), &ph), "Find metadata placeholder");
    FsFileSystem fs{};
    check(fsOpenFileSystemWithId(&fs, 0, FsFileSystemType_ContentMeta, path, FsContentAttributes_None),
          "Open NSP content metadata");
    fsdevUnmountDevice("tatercnmt");
    if (fsdevMountDevice("tatercnmt", fs) < 0)
        throw std::runtime_error("Could not mount NSP content metadata.");
    std::vector<uint8_t> bytes;
    DIR *dir = opendir("tatercnmt:/");
    if (dir) {
        while (dirent *item = readdir(dir)) {
            const std::string name(item->d_name);
            if (!ends_with(name, ".cnmt")) continue;
            FILE *file = std::fopen(("tatercnmt:/" + name).c_str(), "rb");
            if (!file) continue;
            if (std::fseek(file, 0, SEEK_END) == 0) {
                const long length = std::ftell(file);
                if (length > 0 && length <= 1024 * 1024 && std::fseek(file, 0, SEEK_SET) == 0) {
                    bytes.resize(size_t(length));
                    if (std::fread(bytes.data(), 1, bytes.size(), file) != bytes.size()) bytes.clear();
                }
            }
            std::fclose(file);
            break;
        }
        closedir(dir);
    }
    fsdevUnmountDevice("tatercnmt");
    if (bytes.empty()) throw std::runtime_error("NSP metadata could not be read.");
    return bytes;
}

std::array<uint8_t, 32> stream_file(const std::string &address, const std::string &token,
                                    const Entry &package, const PackageInfo::File &file,
                                    NcmContentStorage &storage, const NcmPlaceHolderId &ph,
                                    std::atomic_bool &cancel, uint64_t &done, uint64_t total,
                                    const std::function<void(const InstallProgress &)> &progress) {
    Sha256Context sha{};
    sha256ContextCreate(&sha);
    for (uint64_t offset = 0; offset < file.size;) {
        if (cancel.load()) throw std::runtime_error("Installation canceled; partial content removed.");
        const size_t count = size_t(std::min<uint64_t>(kBlock, file.size - offset));
        auto part = read_nsp_file_range(address, token, package, file, offset, count);
        if (!part.ok) throw std::runtime_error(part.message);
        sha256ContextUpdate(&sha, part.bytes.data(), part.bytes.size());
        check(ncmContentStorageWritePlaceHolder(&storage, &ph, offset, part.bytes.data(), part.bytes.size()),
              "Write SD content");
        offset += count;
        done += count;
        if (progress) progress({"Downloading and verifying " + file.name, done, total});
    }
    std::array<uint8_t, 32> digest{};
    sha256ContextGetHash(&sha, digest.data());
    return digest;
}

void import_ticket(const std::string &address, const std::string &token,
                   const Entry &package, const PackageInfo &info) {
    Service es{};
    bool found = false;
    for (const auto &file : info.contents) {
        if (!ends_with(file.name, ".tik")) continue;
        found = true;
        const std::string stem = file.name.substr(0, file.name.size() - 4);
        const auto *cert = find_file(info, stem + ".cert");
        if (!cert) throw std::runtime_error("NSP ticket has no matching certificate.");
        const auto ticket_bytes = read_small(address, token, package, file);
        const auto cert_bytes = read_small(address, token, package, *cert);
        check(smGetService(&es, "es"), "Open ticket service");
        const ::Result rc = serviceDispatch(&es, 1,
            .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_In,
                             SfBufferAttr_HipcMapAlias | SfBufferAttr_In},
            .buffers = {{ticket_bytes.data(), ticket_bytes.size()},
                        {cert_bytes.data(), cert_bytes.size()}});
        serviceClose(&es);
        if (R_FAILED(rc)) throw std::runtime_error("The Switch rejected the NSP ticket (" + hex_result(rc) + ").");
    }
    if (!found) throw std::runtime_error("This NSP has no ticket. Title installation needs a valid ticket.");
}

struct AppRecord { NcmContentMetaKey key; uint8_t storage; uint8_t padding[7]; };

std::vector<AppRecord> application_records(Service &app, uint64_t application_id, bool existing_app) {
    s32 count = 0;
    const ::Result rc = nsCountApplicationContentMeta(application_id, &count);
    if (R_FAILED(rc) && !existing_app) return {};
    check(rc, "Read installed application records");
    if (count < 0 || count > 4096) throw std::runtime_error("Installed application record count is invalid.");
    if (!count) return {};
    std::vector<AppRecord> records(static_cast<size_t>(count), AppRecord{});
    const struct { uint64_t offset; uint64_t title; } input{0, application_id};
    s32 read = 0;
    check(serviceDispatchInOut(&app, 17, input, read,
        .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
        .buffers = {{records.data(), records.size() * sizeof(AppRecord)}}),
        "List installed application records");
    if (read != count) throw std::runtime_error("Installed application records are incomplete.");
    records.resize(size_t(read));
    return records;
}

void push_application(Service &app, uint64_t application_id, const NcmContentMetaKey &key) {
    const bool existing_app = title_installed(application_id);
    auto previous = application_records(app, application_id, existing_app);
    if (key.type != NcmContentMetaType_Application &&
        std::none_of(previous.begin(), previous.end(), [](const AppRecord &r) {
            return r.key.type == NcmContentMetaType_Application;
        })) throw std::runtime_error("Install the base game before its update or DLC.");
    std::vector<AppRecord> next;
    next.reserve(previous.size() + 1);
    for (const auto &record : previous)
        if (record.key.id != key.id) next.push_back(record);
    AppRecord incoming{};
    incoming.key = key;
    incoming.storage = NcmStorageId_SdCard;
    next.push_back(incoming);
    const struct { uint8_t event; uint8_t padding[7]; uint64_t title; } input{3, {}, application_id};
    const auto push = [&](const std::vector<AppRecord> &records) {
        return serviceDispatchIn(&app, 16, input,
            .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_In},
            .buffers = {{records.data(), records.size() * sizeof(AppRecord)}});
    };
    if (!previous.empty()) check(serviceDispatchIn(&app, 27, application_id), "Replace application record");
    const ::Result saved = push(next);
    if (R_FAILED(saved)) {
        if (!previous.empty()) (void)push(previous);
        check(saved, "Publish installed title");
    }
    if (key.type == NcmContentMetaType_Application || key.type == NcmContentMetaType_Patch) {
        uint32_t launch_version = 0;
        for (const auto &record : next)
            if (record.key.type == NcmContentMetaType_Application || record.key.type == NcmContentMetaType_Patch)
                launch_version = std::max(launch_version, record.key.version);
        if (R_SUCCEEDED(avmInitialize())) {
            (void)avmPushLaunchVersion(application_id, launch_version);
            avmExit();
        }
    }
}

} // namespace

static InstallResult install_package(const std::string &address, const std::string &token,
                                     const SwitchPackage &selected, uint64_t application_id,
                                     std::atomic_bool &cancel,
                                     const std::function<void(const InstallProgress &)> &progress) {
    try {
        const Entry &package = selected.entry;
        if (cancel.load()) throw std::runtime_error("Installation canceled.");
        if (progress) progress({"Checking NSP package", 0, package.file_size});
        const PackageInfo info = inspect_nsp(address, token, package);
        if (!info.ok) throw std::runtime_error(info.message);
        const PackageInfo::File *meta_file = nullptr;
        uint64_t nca_total = 0;
        for (const auto &file : info.contents) {
            if (!ends_with(file.name, ".nca")) continue;
            if (!file.size || file.size > INT64_MAX || file.size > UINT64_MAX - nca_total)
                throw std::runtime_error("NSP has an invalid NCA size.");
            nca_total += file.size;
            if (ends_with(file.name, ".cnmt.nca")) {
                if (meta_file) throw std::runtime_error("NSP has more than one content metadata file.");
                meta_file = &file;
            }
        }
        if (!meta_file || nca_total == 0) throw std::runtime_error("NSP has no installable content.");
        Services services;
        services.open();
        const bool existing_app = title_installed(application_id);
        const auto installed = application_records(services.app, application_id, existing_app);
        if (selected.role == "base" && existing_app)
            return {true, "Base game is already installed."};
        if (selected.role != "base") {
            if (!existing_app) throw std::runtime_error("Base game is not installed.");
            for (const auto &record : installed)
                if (record.key.id == selected.title_id && record.key.version >= selected.title_version)
                    return {true, "This update or DLC is already installed."};
        }
        // Query installed NCAs before reclaiming anything. Updates often reuse
        // base content, so the NSP's full size overstates its SD requirement.
        uint64_t missing_bytes = 0;
        {
            NcmContentStorage preflight{};
            check(ncmOpenContentStorage(&preflight, NcmStorageId_SdCard), "Open SD content storage");
            try {
                recover_placeholders(preflight);
                for (const auto &file : info.contents) {
                    if (!ends_with(file.name, ".nca")) continue;
                    const NcmContentId id = content_id(file.name);
                    bool present = false;
                    check(ncmContentStorageHas(&preflight, &present, &id), "Check installed content");
                    if (present && file.name == meta_file->name)
                        throw std::runtime_error("This NSP metadata is already installed.");
                    if (!present) missing_bytes += file.size;
                }
            } catch (...) {
                ncmContentStorageClose(&preflight);
                throw;
            }
            ncmContentStorageClose(&preflight);
        }
        std::string space_error;
        if (!ensure_game_space(missing_bytes, {}, application_id, cancel,
            [&](const std::string &phase) {
                if (progress) progress({phase, 0, nca_total});
            }, space_error)) throw std::runtime_error(space_error);
        StorageTransaction transaction;
        check(ncmOpenContentStorage(&transaction.storage, NcmStorageId_SdCard), "Open SD content storage");
        transaction.open = true;
        recover_placeholders(transaction.storage);
        s64 available = 0;
        check(ncmContentStorageGetFreeSpaceSize(&transaction.storage, &available), "Check SD free space");
        if (available < 0 || uint64_t(available) < missing_bytes + 16 * 1024 * 1024)
            throw std::runtime_error("Not enough SD space for this NSP and install overhead.");

        uint64_t done = 0;
        const NcmContentId meta_id = content_id(meta_file->name);
        bool meta_exists = false;
        check(ncmContentStorageHas(&transaction.storage, &meta_exists, &meta_id), "Check metadata content");
        if (meta_exists) throw std::runtime_error("This NSP metadata is already installed.");
        const NcmPlaceHolderId meta_ph = transaction.create(meta_id, meta_file->size);
        const auto meta_hash = stream_file(address, token, package, *meta_file,
            transaction.storage, meta_ph, cancel, done, nca_total, progress);
        if (std::memcmp(meta_hash.data(), meta_id.c, 16) != 0)
            throw std::runtime_error("Metadata NCA hash does not match its name.");
        const Meta meta = parse_cnmt(read_cnmt_from_placeholder(transaction.storage, meta_ph), info);
        const uint8_t expected_type = selected.role == "base" ? NcmContentMetaType_Application :
            selected.role == "update" ? NcmContentMetaType_Patch : NcmContentMetaType_AddOnContent;
        if (meta.key.type != expected_type || meta.key.id != selected.title_id ||
            meta.key.version != selected.title_version || meta.application_id != application_id)
            throw std::runtime_error("NSP metadata does not match the selected game and folder.");
        if (meta.required_application_version) {
            uint32_t available_version = 0;
            for (const auto &record : installed)
                if (record.key.type == NcmContentMetaType_Application || record.key.type == NcmContentMetaType_Patch)
                    available_version = std::max(available_version, record.key.version);
            if (available_version < meta.required_application_version)
                throw std::runtime_error("DLC needs a newer game update than is installed.");
        }

        struct Pending { NcmContentId id; NcmPlaceHolderId ph; };
        std::vector<Pending> pending;
        for (const auto &content : meta.contents) {
            if (cancel.load()) throw std::runtime_error("Installation canceled; partial content removed.");
            bool exists = false;
            check(ncmContentStorageHas(&transaction.storage, &exists, &content.id), "Check installed content");
            if (exists) {
                done += content.size;
                continue;
            }
            const NcmPlaceHolderId ph = transaction.create(content.id, content.size);
            const auto digest = stream_file(address, token, package, *content.file,
                transaction.storage, ph, cancel, done, nca_total, progress);
            if (digest != content.hash || std::memcmp(digest.data(), content.id.c, 16) != 0)
                throw std::runtime_error("Downloaded NCA failed its content hash check.");
            pending.push_back({content.id, ph});
        }
        if (cancel.load()) throw std::runtime_error("Installation canceled; partial content removed.");
        if (progress) progress({"Registering title", done, nca_total});
        import_ticket(address, token, package, info);
        for (const auto &item : pending) transaction.register_content(item.id, item.ph);
        transaction.register_content(meta_id, meta_ph);

        const auto blob = build_meta_blob(meta, meta_id, meta_file->size);
        NcmContentMetaDatabase db{};
        check(ncmOpenContentMetaDatabase(&db, NcmStorageId_SdCard), "Open SD title database");
        const ::Result set = ncmContentMetaDatabaseSet(&db, &meta.key, blob.data(), blob.size());
        if (R_SUCCEEDED(set)) { transaction.key = meta.key; transaction.db_set = true; }
        const ::Result commit = R_SUCCEEDED(set) ? ncmContentMetaDatabaseCommit(&db) : set;
        ncmContentMetaDatabaseClose(&db);
        check(commit, "Save SD title metadata");
        push_application(services.app, application_id, meta.key);
        transaction.committed = true;
        std::remove(kJournal);
        const bool tracked = selected.role != "base" || existing_app ||
                             record_managed_application(application_id);
        if (progress) progress({"Installed", nca_total, nca_total});
        return {true, tracked ? "Installed to SD." :
            "Installed to SD; automatic cleanup tracking is unavailable."};
    } catch (const std::exception &error) {
        return {false, error.what()};
    }
}

bool uninstall_managed_application(uint64_t application_id) {
    if (!application_id) return false;
    try {
        Services services;
        services.open();
        if (!title_installed(application_id)) return false;
        const auto records = application_records(services.app, application_id, true);
        if (records.empty() ||
            std::none_of(records.begin(), records.end(), [](const AppRecord &record) {
                return record.key.type == NcmContentMetaType_Application &&
                       record.storage == NcmStorageId_SdCard;
            }) ||
            std::any_of(records.begin(), records.end(), [](const AppRecord &record) {
                return record.storage != NcmStorageId_SdCard;
            })) return false;
        return R_SUCCEEDED(nsDeleteApplicationCompletely(application_id));
    } catch (...) {
        return false;
    }
}

InstallResult install_switch_bundle(const std::string &address, const std::string &token,
                                    const BundleResult &bundle, std::atomic_bool &cancel,
                                    const std::function<void(const InstallProgress &)> &progress) {
    if (!bundle.ok || bundle.packages.empty() || !bundle.application_id)
        return {false, "Switch install set is incomplete."};
    size_t completed = 0;
    for (size_t i = 0; i < bundle.packages.size(); ++i) {
        const auto &package = bundle.packages[i];
        if (i == 0 && package.role != "base")
            return {false, "Switch install set has no base game."};
        const std::string label = package.role == "base" ? "Base" :
            package.role == "update" ? "Update" : "DLC";
        auto result = install_package(address, token, package, bundle.application_id, cancel,
            [&](const InstallProgress &current) {
                if (progress) progress({label + " " + std::to_string(i + 1) + "/" +
                    std::to_string(bundle.packages.size()) + ": " + current.phase,
                    current.done, current.total});
            });
        if (!result.ok) return {false, label + " " + std::to_string(i + 1) + "/" +
            std::to_string(bundle.packages.size()) + ": " + result.message +
            " (" + std::to_string(completed) + " completed)"};
        ++completed;
    }
    return {true, "Base, update and matching DLC installed or already present (" +
        std::to_string(completed) + " packages)."};
}

bool refresh_switch_game_status(std::vector<Entry> &games) {
    try {
        Services services;
        services.open();
        std::vector<uint64_t> installed;
        std::array<NsApplicationRecord, 128> batch{};
        for (s32 offset = 0;; offset += s32(batch.size())) {
            s32 count = 0;
            check(nsListApplicationRecord(batch.data(), batch.size(), offset, &count),
                  "List installed games");
            if (count < 0 || count > s32(batch.size()))
                throw std::runtime_error("Installed game list is incomplete.");
            for (s32 i = 0; i < count; ++i) installed.push_back(batch[i].application_id);
            if (count < s32(batch.size())) break;
        }
        for (auto &game : games) {
            if (!game.application_id) continue;
            game.status_known = true;
            game.installed = std::find(installed.begin(), installed.end(), game.application_id) != installed.end();
            game.pending_updates = game.pending_dlc = 0;
            if (!game.installed) {
                for (const auto &companion : game.companions) {
                    if (companion.role == "update") ++game.pending_updates;
                    else if (companion.role == "dlc") ++game.pending_dlc;
                }
                game.detail = "Download & Install";
                continue;
            }
            const auto records = application_records(services.app, game.application_id, true);
            for (const auto &companion : game.companions) {
                const bool present = std::any_of(records.begin(), records.end(), [&](const AppRecord &record) {
                    return record.key.id == companion.title_id && record.key.version >= companion.version;
                });
                if (!present) {
                    if (companion.role == "update") ++game.pending_updates;
                    else if (companion.role == "dlc") ++game.pending_dlc;
                }
            }
            game.detail = "Installed";
        }
        return true;
    } catch (...) {
        for (auto &game : games) {
            game.status_known = false;
            game.detail = "Installed status unavailable";
        }
        return false;
    }
}

} // namespace tater
