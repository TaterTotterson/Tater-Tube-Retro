#!/usr/bin/env bash
# Reproduce the small FFmpeg build linked into the Switch preview.
set -euo pipefail

repo_root="$(cd "$(dirname "$0")/../../.." && pwd)"
build_root="${FFMPEG_BUILD_DIR:-$repo_root/out/switch-ffmpeg}"
prefix="${FFMPEG_PREFIX:-$build_root/install}"
devkitpro="${DEVKITPRO:-/opt/devkitpro}"
patch_commit=03d0d7cc1d81b1a544f00b04fc748f0b8474d107
mkdir -p "$build_root"

fetch() {
    local name="$1" url="$2" digest="$3"
    if [[ ! -f "$build_root/$name" ]]; then
        curl --fail --location --retry 3 --silent --show-error "$url" -o "$build_root/$name"
    fi
    python3 - "$build_root/$name" "$digest" <<'PY'
from hashlib import sha256
from pathlib import Path
import sys
actual = sha256(Path(sys.argv[1]).read_bytes()).hexdigest()
if actual != sys.argv[2]:
    raise SystemExit(f"Checksum mismatch: {sys.argv[1]}")
PY
}

fetch ffmpeg-7.1.tar.xz https://ffmpeg.org/releases/ffmpeg-7.1.tar.xz \
    40973d44970dbc83ef302b0609f2e74982be2d85916dd2ee7472d30678a7abe6
fetch ffmpeg-7.1.patch \
    "https://raw.githubusercontent.com/devkitPro/pacman-packages/$patch_commit/switch/ffmpeg/ffmpeg-7.1.patch" \
    1792380b992e3554a4abcddf0d7b395bfd8c118ac7c6e38c8f2fb0d39753a390
fetch tls.patch \
    "https://raw.githubusercontent.com/devkitPro/pacman-packages/$patch_commit/switch/ffmpeg/tls.patch" \
    57ea7ec8ed26d13d3172d0fd589b7883d22f0c180d50b7434fcc73fb2b3ab7d7

if [[ ! -d "$build_root/ffmpeg-7.1" ]]; then
    tar -xf "$build_root/ffmpeg-7.1.tar.xz" -C "$build_root"
fi
cd "$build_root/ffmpeg-7.1"
if [[ ! -f .tater-patched ]]; then
    patch -p1 --forward --batch < "$build_root/ffmpeg-7.1.patch"
    patch -p1 --forward --batch < "$build_root/tls.patch"
    touch .tater-patched
fi

export DEVKITPRO="$devkitpro"
# shellcheck source=/dev/null
source "$DEVKITPRO/switchvars.sh"
./configure --prefix="$prefix" --enable-gpl --disable-shared --enable-static \
    --cross-prefix=aarch64-none-elf- --enable-cross-compile \
    --arch=aarch64 --cpu=cortex-a57 --target-os=horizon --enable-pic \
    --extra-cflags='-D__SWITCH__ -D_GNU_SOURCE -O2 -march=armv8-a -mtune=cortex-a57 -mtp=soft -fPIC -ftls-model=local-exec' \
    --extra-ldflags="-fPIE -L$PORTLIBS_PREFIX/lib -L$DEVKITPRO/libnx/lib" \
    --disable-runtime-cpudetect --disable-programs --disable-debug --disable-doc \
    --disable-autodetect --disable-avdevice --disable-encoders --disable-muxers \
    --disable-everything --enable-avcodec --enable-avformat --enable-avutil \
    --enable-swscale --enable-swresample --enable-network \
    --enable-protocol=file,http,tcp,udp,crypto \
    --enable-demuxer=mov,matroska,mpegts,hls,avi,mp3,aac,flac,ogg,asf,mpegps,flv,wav \
    --enable-decoder=h264,hevc,aac,ac3,eac3,mp3,flac,mpeg4,mpeg2video,mjpeg,vorbis,opus,pcm_s16le \
    --enable-parser=h264,hevc,aac,mpeg4video,mpegaudio \
    --enable-nvtegra --enable-hwaccel=h264_nvtegra,hevc_nvtegra,mpeg2_nvtegra,mpeg4_nvtegra \
    --enable-libnx
make -j "${JOBS:-4}"
make install
printf '\nBuild Retro with: make -C platforms/switch FFMPEG_PREFIX=%s\n' "$prefix"
