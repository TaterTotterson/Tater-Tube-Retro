#!/usr/bin/env bash
# Run on a host with SDL2, SDL2_image and SDL2_ttf development packages.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
python3 scripts/xbox-icons.py "$stage/icons.h"
cp assets/fonts/VCR_OSD_MONO_1.001.ttf "$stage/font.ttf"
cp -R assets/images/sections "$stage/art"
cp assets/images/startup/sunset-arcade-tv.png "$stage/art/startup.png"
cp -R assets/audio/menu "$stage/sounds"
cd platforms/xbox
cc -std=c11 -DHOST -I"$stage" tests/host.c browser.c bundles.c cache.c catalog.c display.c emulators.c ftp.c ftp_files.c http.c offline.c ota.c presence.c replace.c storage.c library.c ui.c video_playback.c voice.c xbox_install.c \
    $(sdl2-config --cflags --libs) -lSDL2_image -lSDL2_ttf -o "$stage/check"
cd "$stage"
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy ./check "$@"
python3 "$root/platforms/xbox/tests/ftp.py" "$stage/check"
