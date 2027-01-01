#!/usr/bin/env python3
"""Extract the real Switch release layout through the OTA ZIP reader."""

from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile
import subprocess


ROOT = Path(__file__).resolve().parents[1]
REPO = ROOT.parents[1]
STUB = r'''
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
using u32 = uint32_t;
using Result = uint32_t;
struct SslContext {};
struct SslConnection {};
constexpr int SslVersion_Auto = 0;
constexpr int SslVerifyOption_PeerCa = 1;
constexpr int SslVerifyOption_HostName = 2;
constexpr int SslVerifyOption_DateCheck = 4;
#define R_FAILED(rc) ((rc) != 0)
#define R_SUCCEEDED(rc) ((rc) == 0)
inline Result sslInitialize(int) { return 1; }
inline Result sslCreateContext(SslContext *, int) { return 1; }
inline Result sslContextCreateConnection(SslContext *, SslConnection *) { return 1; }
inline int socketSslConnectionSetSocketDescriptor(SslConnection *, int) { return -1; }
inline Result sslConnectionSetIoTimeout(SslConnection *, int) { return 1; }
inline Result sslConnectionSetHostName(SslConnection *, const char *, size_t) { return 1; }
inline Result sslConnectionSetVerifyOption(SslConnection *, int) { return 1; }
inline Result sslConnectionDoHandshake(SslConnection *, void *, void *, void *, int) { return 1; }
inline Result sslConnectionWrite(SslConnection *, const void *, size_t, u32 *) { return 1; }
inline Result sslConnectionRead(SslConnection *, void *, size_t, u32 *) { return 1; }
inline void sslConnectionClose(SslConnection *) {}
inline void sslContextClose(SslContext *) {}
inline void sslExit() {}
struct Sha256Context { uint8_t hash[32]; size_t position; };
inline void sha256ContextCreate(Sha256Context *ctx) { std::memset(ctx, 0, sizeof(*ctx)); }
inline void sha256ContextUpdate(Sha256Context *ctx, const void *data, size_t length) {
    auto bytes = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < length; ++i) ctx->hash[ctx->position++ % 32] ^= bytes[i];
}
inline void sha256ContextGetHash(Sha256Context *ctx, void *out) {
    std::memcpy(out, ctx->hash, 32);
}
'''
MAIN = r'''
#include "github_update.cpp"
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <string>
static std::array<uint8_t, 32> digest(const char *text) {
    std::array<uint8_t, 32> result{};
    for (int i = 0; i < 32; ++i) {
        unsigned value = 0;
        assert(std::sscanf(text + i * 2, "%02x", &value) == 1);
        result[i] = uint8_t(value);
    }
    return result;
}
int main(int argc, char **argv) {
    assert(argc == 6);
    std::filesystem::create_directories("sdmc:/switch/tater-tube-retro");
    tater::GithubUpdate update;
    update.version = "2.2.0";
    update.nro_bytes = std::stoull(argv[2]);
    update.home_bytes = std::stoull(argv[4]);
    update.nro_hash = digest(argv[3]);
    update.home_hash = digest(argv[5]);
    update.version = "2.2.1";
    assert(!tater::extract_support_archive(argv[1], update, true));
    update.version = "2.2.0";
    assert(tater::extract_support_archive(argv[1], update, true));
    assert(std::filesystem::exists(tater::kSwitchSupportStage));
    assert(std::filesystem::exists(tater::kSwitchTestNro + std::string(".download")));
    assert(std::filesystem::exists(tater::kSwitchTestHomeNso + std::string(".download")));
    assert(std::filesystem::exists(std::string(tater::kSwitchSupportStage) +
                                   "/boot-logo/patch-manifest.json"));
    std::puts("Switch full release OTA extraction passed");
}
'''


def fake_digest(data):
    value = bytearray(32)
    for i, byte in enumerate(data):
        value[i % 32] ^= byte
    return value.hex()


def main():
    archive = REPO / "out/Tater-Tube-Retro-OTA-Preview.zip"
    if not archive.is_file():
        raise SystemExit("Build out/Tater-Tube-Retro-OTA-Preview.zip first")
    with ZipFile(archive) as package:
        nro = package.read("switch/tater-tube-retro/tater-tube-retro-switch.nro")
        home = package.read("switch/tater-tube-retro/home-support/ulaunch/bin/uRetro/main")
    with TemporaryDirectory() as directory:
        temp = Path(directory)
        (temp / "switch.h").write_text(STUB)
        (temp / "main.cpp").write_text(MAIN)
        binary = temp / "archive-smoke"
        subprocess.run([
            "c++", "-std=c++17", "-Wall", "-Wextra", "-I", str(temp),
            "-I", str(ROOT / "source"), str(temp / "main.cpp"), "-o", str(binary),
        ], check=True)
        subprocess.run([
            str(binary), str(archive), str(len(nro)), fake_digest(nro),
            str(len(home)), fake_digest(home),
        ], cwd=temp, check=True)


if __name__ == "__main__":
    main()
