#!/usr/bin/env python3
"""Check that Switch OTA support refresh preserves optional feature choices."""

from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess


ROOT = Path(__file__).resolve().parents[1]
MAIN = r'''
#include "support_update.hpp"
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
static int home_calls = 0, activity_calls = 0, logo_calls = 0;
namespace tater {
std::string set_home_boot_enabled(bool on) {
    assert(on); ++home_calls; return "Boot to Retro is On. Fully restart.";
}
std::string set_game_activity_enabled(bool on) {
    assert(on); ++activity_calls; return "Game Activity is On. Fully restart.";
}
std::string set_boot_logo_enabled(bool on) {
    assert(on); ++logo_calls; return "Boot Logo is On. Fully restart.";
}
}
static void stage(const char *version) {
    const fs::path base = tater::kSwitchSupportStage;
    for (const char *name : {"home-support", "activity-support", "boot-logo"}) {
        fs::create_directories(base / name);
        std::ofstream(base / name / "version.txt") << version;
    }
}
int main() {
    const fs::path root = "sdmc:/switch/tater-tube-retro";
    fs::create_directories(root);
    assert(tater::switch_support_needs_update("2.2.1"));
    stage("2.2.1");
    assert(tater::finish_switch_support_update("2.2.1").empty());
    assert(!tater::switch_support_needs_update("2.2.1"));
    assert(home_calls == 0 && activity_calls == 0 && logo_calls == 0);
    assert(!fs::exists(tater::kSwitchSupportStage));
    fs::create_directories("sdmc:/atmosphere/contents/4200000000005452/flags");
    std::ofstream(root / "home-enabled.flag");
    std::ofstream(root / "boot-logo-enabled.flag");
    std::ofstream("sdmc:/atmosphere/contents/4200000000005452/flags/boot2.flag");
    stage("2.2.2");
    assert(tater::finish_switch_support_update("2.2.2").empty());
    assert(home_calls == 1 && activity_calls == 1 && logo_calls == 1);
    assert(!tater::switch_support_needs_update("2.2.2"));
    assert(!fs::exists(tater::kSwitchSupportStage));
    assert(fs::exists(root / "home-enabled.flag"));
    assert(fs::exists(root / "boot-logo-enabled.flag"));
    std::puts("Switch OTA support settings passed");
}
'''


def main():
    with TemporaryDirectory() as directory:
        temp = Path(directory)
        source = temp / "main.cpp"
        binary = temp / "support-update-smoke"
        source.write_text(MAIN)
        subprocess.run([
            "c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
            "-I", str(ROOT / "source"), str(ROOT / "source/support_update.cpp"),
            str(source), "-o", str(binary),
        ], check=True)
        subprocess.run([str(binary)], cwd=temp, check=True)


if __name__ == "__main__":
    main()
