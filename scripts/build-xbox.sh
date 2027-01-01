#!/usr/bin/env bash
set -euo pipefail

repo_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
output_dir=${XBOX_OUTPUT_DIR:-"$repo_dir/out/xbox"}
app_name=Tater-Tube-Retro-Xbox
nxdk_image=ghcr.io/xboxdev/nxdk:git-a6c31ee9
emulator_folders=(snes nes gb gbc gba genesis sms gamegear pce atari2600 lynx ngp wswan psx psx25 segacd n64 fbl)

mkdir -p "$output_dir"
output_dir=$(cd "$output_dir" && pwd)
app_dir="$output_dir/$app_name"
stage=$(mktemp -d "$output_dir/.build.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
cd "$repo_dir"
fetch_dependency() {
    local directory=$1 url=$2 pin=$3
    if [[ ! -d "$directory/.git" ]]; then
        mkdir -p "$directory"
        git -C "$directory" init -q
    fi
    if [[ $(git -C "$directory" rev-parse HEAD 2>/dev/null || true) != "$pin" ]]; then
        git -C "$directory" fetch --depth=1 "$url" "$pin"
        git -C "$directory" checkout -q --detach FETCH_HEAD
    fi
    [[ $(git -C "$directory" rev-parse HEAD) == "$pin" ]]
}
fetch_dependency .cache/xbox/bearssl https://www.bearssl.org/git/BearSSL 7bea48e5e850ab4cafbe68d3765cdaba13a86d6f
fetch_dependency .cache/xbox/jitterentropy https://github.com/smuellerDD/jitterentropy-library.git fbbe36ed459a9f4eeb6caecfe66efe581a638fba

# Fetch the pinned DSP driver sources used by Retro. The checked-in LOD was
# assembled from this revision's passthrough.a56 using dsp56300-asm 1.0.0.
nxaudio_revision=6ff601ccc8cf53bc085eecd0f92f11fdba57a545
mkdir -p "$stage/nxaudio/include"
for file in audio_ac97_reg.h audio_apu_regs.h audio_core.c audio_buffer.c audio_voice.c \
            audio_hrtf.h audio_internal.h include/nxaudio.h; do
    curl --fail --silent --show-error --location --retry 3 --max-time 30 \
        "https://raw.githubusercontent.com/Ryzee119/nxdk-audio/$nxaudio_revision/$file" \
        -o "$stage/nxaudio/$file"
done
cp platforms/xbox/audio/passthrough.lod "$stage/nxaudio/passthrough.out"
python3 - "$stage/nxaudio/audio_core.c" <<'PYTHON'
from pathlib import Path
import sys

source = Path(sys.argv[1])
original = "mixer->pcm_out_volume = 0x0808; // -12dB on left and right channel"
full_level = "mixer->pcm_out_volume = 0x0000; // 0dB for Retro's single PCM voice"
text = source.read_text()
if text.count(original) != 1:
    raise SystemExit("Pinned nxdk-audio PCM volume setting changed")
source.write_text(text.replace(original, full_level))
PYTHON
# nxdk-audio adds 6 dB attenuation to both the master and channel gains.
# Retro has one stereo output voice, so remove both floors for unity gain.
python3 - "$stage/nxaudio/audio_voice.c" <<'PYTHON'
from pathlib import Path
import sys

source = Path(sys.argv[1])
original = (
    "// Add a 6 dB floor preserving headroom in the mixbin accumulator when many voices sum together.\n"
    "    const float total_db = attenuation_db + 6.0f;"
)
full_level = (
    "// Retro uses one stereo PCM voice, so no mixbin headroom is needed.\n"
    "    const float total_db = attenuation_db;"
)
text = source.read_text()
if text.count(original) != 1:
    raise SystemExit("Pinned nxdk-audio voice attenuation setting changed")
source.write_text(text.replace(original, full_level))
PYTHON

xvid_archive=.cache/xbox/xvidcore-1.3.7.tar.gz
xvid_sha=abbdcbd39555691dd1c9b4d08f0a031376a3b211652c0d8b3b8aa9be1303ce2d
if [[ ! -f "$xvid_archive" ]] || [[ $(shasum -a 256 "$xvid_archive" | cut -d' ' -f1) != "$xvid_sha" ]]; then
    curl --fail --location --retry 3 --max-time 90 \
        https://downloads.xvid.com/downloads/xvidcore-1.3.7.tar.gz -o "$stage/xvidcore.tar.gz"
    [[ $(shasum -a 256 "$stage/xvidcore.tar.gz" | cut -d' ' -f1) == "$xvid_sha" ]]
    mv -f "$stage/xvidcore.tar.gz" "$xvid_archive"
fi
tar -xzf "$xvid_archive" -C "$stage"
patch -d "$stage/xvidcore" -p1 -i "$repo_dir/platforms/xbox/xvid-nxdk.patch"
mkdir -p "$stage/$app_name"/{art,sounds,roms,stellar}
for folder in "${emulator_folders[@]}"; do
    mkdir -p "$stage/$app_name/$folder"
done
python3 scripts/xbox-icons.py "$stage/icons.h"
for name in air games pc public tape tube picks; do
    cp "assets/images/sections/$name-sky.png" "$stage/$app_name/art/"
    if [[ $name != picks ]]; then cp "assets/images/sections/$name.png" "$stage/$app_name/art/"; fi
done
cp assets/images/startup/sunset-arcade-tv.png "$stage/$app_name/art/startup.png"
for name in channel-03 haunted-tape rental-night soft-touch star-cadet sunset-arcade; do
    mkdir -p "$stage/$app_name/sounds/$name"
    cp assets/audio/menu/"$name"/*.wav "$stage/$app_name/sounds/$name/"
done
cp assets/fonts/VCR_OSD_MONO_1.001.ttf "$stage/$app_name/font.ttf"
python3 scripts/xbox-assets.py "$stage/$app_name" "$stage" CMakeLists.txt
mkdir -p "$stage/$app_name/licenses"
cp .cache/xbox/bearssl/LICENSE.txt "$stage/$app_name/licenses/BearSSL.txt"
cp .cache/xbox/jitterentropy/LICENSE.bsd "$stage/$app_name/licenses/JitterEntropy.txt"
cp platforms/xbox/audio/nxdk-audio.LICENSE "$stage/$app_name/licenses/nxdk-audio.txt"

# Optional separate SNES executable for personal, non-commercial installations.
if [[ ${XBOX_SNES:-0} == 1 && ( -z ${XBOX_EMULATORS:-} || ! -f "$XBOX_EMULATORS/snes/default.xbe" ) ]]; then
    rev=a79dfe9047e7fec58808aefe48ad2bf499c7af11
    core="$repo_dir/.cache/xbox/snes9x2005"
    if [[ ! -d "$core" ]]; then
        mkdir -p "$core"
        git -C "$core" init -q
        git -C "$core" fetch --depth=1 https://github.com/libretro/snes9x2005.git "$rev"
        git -C "$core" checkout -q --detach "$rev"
    fi
    [[ $(git -C "$core" rev-parse HEAD) == "$rev" ]]
    mkdir -p "$stage/$app_name/snes"
    cp "$core/copyright" "$stage/$app_name/snes/COPYING.txt"
fi

# Add clean original Xbox emulator folders for a local test build. The
# build can also run with just the optional nxdk-built SNES player above.
if [[ -n ${XBOX_EMULATORS:-} ]]; then
    [[ -d "$XBOX_EMULATORS" ]]
    python3 - "$XBOX_EMULATORS" "$stage/$app_name" "${emulator_folders[@]}" <<'PYTHON'
import shutil
import sys
from pathlib import Path

source, target = map(Path, sys.argv[1:3])
folders = sys.argv[3:]
omitted_dirs = {"bios", "roms", "rom", "saves", "save", "savestates", "screenshots",
                "tater-roms", "tdata", "udata", "backups", "__macosx"}

for folder in folders:
    root = source / folder
    executable = root / "default.xbe"
    if not executable.is_file():
        continue
    if root.is_symlink() or executable.is_symlink():
        raise SystemExit(f"Use a real folder and XBE for {folder}.")
    with executable.open("rb") as file:
        if file.read(4) != b"XBEH":
            raise SystemExit(f"{executable} is not an original Xbox XBE.")
    for path in sorted(root.rglob("*")):
        if not path.is_file() or path.is_symlink():
            continue
        relative = path.relative_to(root)
        if any(part.lower() in omitted_dirs or part.startswith(".") for part in relative.parts):
            continue
        if path.suffix.lower() in {".sav", ".srm", ".iso", ".z64", ".n64", ".v64"}:
            continue
        if any(len(part.encode("utf-8")) > 42 or any(c in part for c in '"<>|?*:+;,=[]\\\\')
               for part in relative.parts):
            print(f"Skipping incompatible FATX path {folder}/{relative}", file=sys.stderr)
            continue
        out = target / folder / relative
        out.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, out)
    print(f"Included Xbox emulator {folder}")
PYTHON
fi

# Retro releases build the official Sunshine client from upstream. A local folder
# remains available for testing a particular build.
zip_payload=("$app_name")
if [[ ${XBOX_SUNSHINE:-0} == 1 && -z ${XBOX_PCLINK:-} ]]; then
    bash scripts/build-xbox-sunshine.sh "$stage/sunshine"
    mv "$stage/sunshine/app" "$stage/$app_name/pclink"
    mkdir -p "$stage/sources"
    mv "$stage/sunshine/Sunshine-Xbox-sources.tar.gz" "$stage/sources/"
    zip_payload+=(sources)
elif [[ -n ${XBOX_PCLINK:-} ]]; then
    [[ -f "$XBOX_PCLINK/default.xbe" && -d "$XBOX_PCLINK/assets" ]]
    mkdir -p "$stage/$app_name/pclink"
    cp -R "$XBOX_PCLINK/default.xbe" "$XBOX_PCLINK/assets" "$stage/$app_name/pclink/"
    for file in TitleImage.xbx SaveImage.xbx LICENSE _resources; do
        if [[ -e "$XBOX_PCLINK/$file" ]]; then cp -R "$XBOX_PCLINK/$file" "$stage/$app_name/pclink/"; fi
    done
fi

# Optional existing copy of the official, separate MakeMHz v1.1.0 helper.
if [[ -n ${STELLAR_ATTACH:-} ]]; then
    [[ $(shasum -a 256 "$STELLAR_ATTACH" | cut -d' ' -f1) == d7f01cdc64ab1469800fc57ffef9b34bb0451cf1f31423e73eca04d173eec801 ]]
    cp "$STELLAR_ATTACH" "$stage/$app_name/stellar/attach.xbe"
    cp "$(dirname "$STELLAR_ATTACH")/stellar-attach-LICENSE-GPL-2.0.txt" "$stage/$app_name/stellar/COPYING.txt"
fi

docker run --rm --platform linux/amd64 \
    --mount "type=bind,source=$repo_dir,target=/repo,readonly" \
    --mount "type=bind,source=$stage,target=/out" \
    -e XBOX_SNES="${XBOX_SNES:-0}" \
    "$nxdk_image" sh -eu -c '
        cp -R /repo/platforms/xbox /tmp/tater-xbox
        cp /out/icons.h /out/assets.h /out/xbox_version.h /tmp/tater-xbox/
        cp -R /repo/.cache/xbox/bearssl /repo/.cache/xbox/jitterentropy /tmp/
        cp -R /out/xvidcore /tmp/
        cp -R /out/nxaudio /tmp/tater-dsp
        sh /repo/scripts/build-xbox-crypto.sh /tmp/bearssl /tmp/jitterentropy /tmp/tater-xbox/crypto
        cd /tmp/tater-xbox
        sh presence-dxt/build.sh /tmp/tater-presence.dxt presence_payload.h
        make clean-net
        rm -f "$NXDK_DIR/lib/sdl/SDL2_image/IMG_jpg.obj"
        make -j4
        app="/out/$1"
        cp /tmp/xvidcore/LICENSE "$app/licenses/Xvid.txt"
        cp bin/default.xbe "$app/"
        make -C update -j4
        cp update/bin/default.xbe "$app/retro-update.xbe"
        if [ "$XBOX_SNES" = 1 ] && [ ! -f "$app/snes/default.xbe" ]; then
            cp -R /repo/.cache/xbox/snes9x2005 core/
            xbox_sdl="$NXDK_DIR/lib/sdl/SDL2"
            python3 /repo/scripts/xbox-audio-close.py "$xbox_sdl"
            rm -f "$xbox_sdl/src/audio/SDL_audio.obj" "$xbox_sdl/src/audio/xbox/SDL_xboxaudio.obj"
            make -C core -j6
            cp core/bin/default.xbe "$app/snes/"
        fi
        cp games.example.tsv "$app/"
        cp README.md "$app/SETUP.md"
        "$NXDK_DIR/tools/extract-xiso/build/extract-xiso" -c "$app" "/out/$1.iso"
    ' sh "$app_name"

(
    cd "$stage"
    python3 -m zipfile -c "$app_name.zip" "${zip_payload[@]}"
)
python3 - "$stage" "$app_name" <<'PYTHON'
import hashlib
import json
import shutil
import sys
from pathlib import Path

stage = Path(sys.argv[1])
launcher = stage / sys.argv[2] / "default.xbe"
version = (stage / "xbox_version.h").read_text().split('"')[1]
test_update = stage / "test-update"
test_update.mkdir()
shutil.copyfile(launcher, test_update / "retro-test.xbe")
manifest = {
    "target": "xbox-original",
    "app_version": version,
    "binary_bytes": launcher.stat().st_size,
    "binary_sha256": hashlib.sha256(launcher.read_bytes()).hexdigest(),
}
(test_update / "retro-test.json").write_text(json.dumps(manifest, indent=2) + "\n")
PYTHON
mkdir -p "$app_dir"
cp -R "$stage/$app_name/." "$app_dir/"
mv -f "$stage/$app_name.zip" "$stage/$app_name.iso" "$output_dir/"
mkdir -p "$output_dir/test-update"
mv -f "$stage/test-update/"* "$output_dir/test-update/"
printf 'Xbox app: %s/default.xbe\nDownload: %s/%s.zip\nDisc image: %s/%s.iso\n' \
    "$app_dir" "$output_dir" "$app_name" "$output_dir" "$app_name"
