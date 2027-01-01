#!/usr/bin/env python3
"""Exercise test NRO validation, swap, and restore without Switch hardware."""

from pathlib import Path
from tempfile import TemporaryDirectory
import json
import subprocess


ROOT = Path(__file__).resolve().parents[1]
STUB = r'''
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
struct Sha256Context { uint8_t hash[32]; size_t position; };
inline void sha256ContextCreate(Sha256Context *ctx) {
    std::memset(ctx, 0, sizeof(*ctx));
}
inline void sha256ContextUpdate(Sha256Context *ctx, const void *data, size_t length) {
    auto bytes = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < length; ++i) ctx->hash[ctx->position++ % 32] ^= bytes[i];
}
inline void sha256ContextGetHash(Sha256Context *ctx, void *out) {
    std::memcpy(out, ctx->hash, 32);
}
inline bool envHasNextLoad() { return true; }
inline unsigned envSetNextLoad(const char *, const char *) { return 0; }
#define R_FAILED(rc) ((rc) != 0)
'''
MAIN = r'''
#include "update.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
namespace tater { bool home_boot_enabled() { return false; } }
static std::vector<unsigned char> read(const char* path) {
    FILE *f = fopen(path, "rb"); assert(f);
    fseek(f, 0, SEEK_END); auto n = ftell(f); rewind(f);
    std::vector<unsigned char> out(n);
    assert(fread(out.data(), 1, n, f) == size_t(n)); fclose(f); return out;
}
int main() {
    auto rejected = tater::install_test_build();
    assert(!rejected.ok && !rejected.restart);
    auto old = read(tater::kSwitchNro);
    auto test = read(tater::kSwitchTestNro);
    assert(old != test);
    FILE *legacy = fopen("sdmc:/switch/tater-tube-retro-switch-backup.nro", "wb");
    assert(legacy && fwrite(old.data(), 1, old.size(), legacy) == old.size());
    fclose(legacy);
    tater::hide_legacy_switch_backup(tater::kSwitchNro);
    assert(read("sdmc:/switch/tater-tube-retro-switch-backup.nro.bak") == old);
    auto installed = tater::install_test_build();
    assert(installed.ok && installed.restart);
    assert(read(tater::kSwitchNro) == test);
    assert(read("sdmc:/switch/tater-tube-retro-switch-backup.nro.bak") == old);
    auto restored = tater::restore_previous_build();
    assert(restored.ok && restored.restart);
    assert(read(tater::kSwitchNro) == old);
    std::puts("Switch test build swap and restore passed");
}
'''


def fake_nro(fill):
    data = bytearray([fill] * 65536)
    data[0x10:0x14] = b"NRO0"
    data[0x18:0x1c] = (65536).to_bytes(4, "little")
    return bytes(data)


def fake_digest(data):
    result = bytearray(32)
    for i, value in enumerate(data):
        result[i % 32] ^= value
    return result.hex()


def main():
    with TemporaryDirectory() as temp:
        directory = Path(temp)
        stub = directory / "switch.h"
        stub.write_text(STUB)
        source = directory / "main.cpp"
        source.write_text(MAIN)
        binary = directory / "update-smoke"
        switch_dir = directory / "sdmc:" / "switch"
        folder = switch_dir / "tater-tube-retro"
        folder.mkdir(parents=True)
        old, new = fake_nro(1), fake_nro(2)
        (switch_dir / "tater-tube-retro-switch.nro").write_bytes(old)
        (folder / "tater-tube-retro-switch-test.nro").write_bytes(new)
        manifest = folder / "tater-tube-retro-switch-test.json"
        manifest.write_text(json.dumps({"size": len(new), "sha256": "0" * 64}))
        # The first install must reject a mismatched manifest without changing files.
        # The C++ test rewrites it before its second call.
        main_source = source.read_text().replace(
            "auto old = read(tater::kSwitchNro);",
            f'''FILE *m = fopen(tater::kSwitchTestManifest, "wb");
    const char *body = R"({json.dumps({"size": len(new), "sha256": fake_digest(new)})})";
    assert(fwrite(body, 1, strlen(body), m) == strlen(body)); fclose(m);
    auto old = read(tater::kSwitchNro);''')
        source.write_text(main_source)
        subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        "-I", str(directory), "-I", str(ROOT / "source"),
                        str(ROOT / "source/update.cpp"), str(source),
                        "-o", str(binary)], check=True)
        subprocess.run([str(binary)], cwd=directory, check=True)


if __name__ == "__main__":
    main()
