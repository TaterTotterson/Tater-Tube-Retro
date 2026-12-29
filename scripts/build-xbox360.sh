#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
output=${XBOX360_OUTPUT_DIR:-"$root/out/xbox360"}
xsdk_revision=a41a12abf808c9463dc3c0e4a8bed9bb264f4c73
stb_revision=21866938dc8288aec83f31bb02e655a0d3847cd7
bearssl_revision=7bea48e5e850ab4cafbe68d3765cdaba13a86d6f
xvid_sha=abbdcbd39555691dd1c9b4d08f0a031376a3b211652c0d8b3b8aa9be1303ce2d
builder=tater-tube-xbox360-builder:trixie
cache=tater-tube-xbox360-${xsdk_revision:0:8}
guide_compositor_default=1
if (( ${XBOX360_XSDK_GUIDE_HIDE_SURFACE:-0} + ${XBOX360_XSDK_GUIDE_SCALER_ONLY:-0} + ${XBOX360_XSDK_GUIDE_KEEP_VIEWPORT:-0} > 0 )); then
    guide_compositor_default=0
fi
guide_compositor=${XBOX360_XSDK_GUIDE_COMPOSITOR:-$guide_compositor_default}

mkdir -p "$output"
output=$(cd "$output" && pwd)
docker build --tag "$builder" "$root/platforms/xbox360"
docker run --rm -i \
    --mount "type=volume,source=$cache,target=/xbox360" \
    --mount "type=bind,source=$root,target=/source,readonly" \
    --mount "type=bind,source=$output,target=/output" \
    -e XSDK_REVISION="$xsdk_revision" -e STB_REVISION="$stb_revision" -e BEARSSL_REVISION="$bearssl_revision" \
    -e XVID_SHA="$xvid_sha" \
    -e XBOX360_MOONX360="${XBOX360_MOONX360:-0}" \
    -e XBOX360_SALVIA="${XBOX360_SALVIA:-0}" \
    -e XBOX360_DISABLE_APP_PRESENCE="${XBOX360_DISABLE_APP_PRESENCE:-0}" \
    -e XBOX360_TRACE_TITLE_DISPLAY="${XBOX360_TRACE_TITLE_DISPLAY:-0}" \
    -e XBOX360_GUIDE_480P_TEST="${XBOX360_GUIDE_480P_TEST:-0}" \
    -e XBOX360_GUIDE_COMPOSITOR_TEST="${XBOX360_GUIDE_COMPOSITOR_TEST:-0}" \
    -e XBOX360_XSDK_GUIDE_COMPOSITOR="$guide_compositor" \
    -e XBOX360_XSDK_GUIDE_TRACE="${XBOX360_XSDK_GUIDE_TRACE:-0}" \
    -e XBOX360_XSDK_GUIDE_HIDE_SURFACE="${XBOX360_XSDK_GUIDE_HIDE_SURFACE:-0}" \
    -e XBOX360_XSDK_GUIDE_SCALER_ONLY="${XBOX360_XSDK_GUIDE_SCALER_ONLY:-0}" \
    -e XBOX360_XSDK_GUIDE_KEEP_VIEWPORT="${XBOX360_XSDK_GUIDE_KEEP_VIEWPORT:-0}" \
    --user root "$builder" bash -se <<'BUILD'
set -euo pipefail
export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=safe.directory GIT_CONFIG_VALUE_0=/xbox360/xsdk
cd /xbox360
if (( XBOX360_XSDK_GUIDE_HIDE_SURFACE + XBOX360_XSDK_GUIDE_SCALER_ONLY + XBOX360_XSDK_GUIDE_KEEP_VIEWPORT > 1 )); then
    echo 'Only one xSDK Guide display diagnostic can be enabled at a time' >&2
    exit 1
fi
if [[ ! -d xsdk/.git ]]; then
    git init -q xsdk
fi
if [[ $(git -C xsdk rev-parse HEAD 2>/dev/null || true) != "$XSDK_REVISION" ]]; then
    git -C xsdk fetch --depth=1 https://github.com/xenosworks/xsdk.git "$XSDK_REVISION"
    git -C xsdk checkout -q --detach FETCH_HEAD
fi
guide_trace_patch=/source/platforms/xbox360/patches/xsdk-guide-trace.patch
if [[ $XBOX360_XSDK_GUIDE_TRACE == 1 ]]; then
    if git -C xsdk apply --check "$guide_trace_patch" 2>/dev/null; then
        git -C xsdk apply "$guide_trace_patch"
    elif ! git -C xsdk apply --reverse --check "$guide_trace_patch" 2>/dev/null; then
        echo 'xSDK Guide trace patch does not apply cleanly' >&2
        exit 1
    fi
elif git -C xsdk apply --reverse --check "$guide_trace_patch" 2>/dev/null; then
    git -C xsdk apply --reverse "$guide_trace_patch"
fi
guide_compositor_patch=/source/platforms/xbox360/patches/xsdk-guide-compositor.patch
if [[ $XBOX360_XSDK_GUIDE_COMPOSITOR == 1 ]]; then
    if git -C xsdk apply --check "$guide_compositor_patch" 2>/dev/null; then
        git -C xsdk apply "$guide_compositor_patch"
    elif ! git -C xsdk apply --reverse --check "$guide_compositor_patch" 2>/dev/null; then
        echo 'xSDK Guide compositor patch does not apply cleanly' >&2
        exit 1
    fi
elif git -C xsdk apply --reverse --check "$guide_compositor_patch" 2>/dev/null; then
    git -C xsdk apply --reverse "$guide_compositor_patch"
fi
guide_hide_patch=/source/platforms/xbox360/patches/xsdk-guide-hide-surface.patch
guide_scaler_patch=/source/platforms/xbox360/patches/xsdk-guide-scaler-only.patch
if git -C xsdk apply --reverse --check "$guide_hide_patch" 2>/dev/null; then
    git -C xsdk apply --reverse "$guide_hide_patch"
fi
if git -C xsdk apply --reverse --check "$guide_scaler_patch" 2>/dev/null; then
    git -C xsdk apply --reverse "$guide_scaler_patch"
fi
if [[ $XBOX360_XSDK_GUIDE_HIDE_SURFACE == 1 ]]; then
    git -C xsdk apply --check "$guide_hide_patch"
    git -C xsdk apply "$guide_hide_patch"
elif [[ $XBOX360_XSDK_GUIDE_SCALER_ONLY == 1 ]]; then
    git -C xsdk apply --check "$guide_scaler_patch"
    git -C xsdk apply "$guide_scaler_patch"
fi
guide_viewport_patch=/source/platforms/xbox360/patches/xsdk-guide-keep-viewport.patch
if git -C xsdk apply --reverse --check "$guide_viewport_patch" 2>/dev/null; then
    git -C xsdk apply --reverse "$guide_viewport_patch"
fi
if [[ $XBOX360_XSDK_GUIDE_KEEP_VIEWPORT == 1 ]]; then
    git -C xsdk apply --check "$guide_viewport_patch"
    git -C xsdk apply "$guide_viewport_patch"
fi
guide_480_patch=/source/platforms/xbox360/patches/xsdk-guide-480p.patch
if [[ $XBOX360_GUIDE_480P_TEST == 1 ]]; then
    if git -C xsdk apply --check "$guide_480_patch" 2>/dev/null; then
        git -C xsdk apply "$guide_480_patch"
    elif ! git -C xsdk apply --reverse --check "$guide_480_patch" 2>/dev/null; then
        echo 'xSDK Guide 480p patch does not apply cleanly' >&2
        exit 1
    fi
elif git -C xsdk apply --reverse --check "$guide_480_patch" 2>/dev/null; then
    git -C xsdk apply --reverse "$guide_480_patch"
fi
jobs=$(nproc)
if (( jobs > 8 )); then jobs=8; fi
if [[ ! -x toolchain/bin/powerpc-xsdk-elf-g++ ]]; then
    # The pinned xSDK toolchain normally fetches these from ftp.gnu.org.
    # Prefetch from independent GNU mirrors so a blocked origin does not
    # prevent a tagged release. xSDK checks these same SHA-256 values again.
    gnu_source() {
        local archive=$1 path=$2 digest=$3 mirror target
        target="toolchain-work/src/$archive"
        mkdir -p toolchain-work/src
        if [[ -f $target ]] && printf '%s  %s\n' "$digest" "$target" | sha256sum -c --quiet; then
            return
        fi
        rm -f "$target"
        for mirror in https://mirrors.kernel.org/gnu https://ftp.osuosl.org/pub/gnu; do
            rm -f "$target.part"
            if curl -fsSL --retry 2 --connect-timeout 15 --max-time 360 \
                "$mirror/$path" -o "$target.part" &&
                printf '%s  %s\n' "$digest" "$target.part" | sha256sum -c --quiet; then
                mv "$target.part" "$target"
                return
            fi
        done
        rm -f "$target.part"
        echo "Could not verify $archive from either GNU mirror" >&2
        return 1
    }
    gnu_source binutils-2.47.tar.xz binutils/binutils-2.47.tar.xz \
        154ab23b60070e8f27013c22977f1129425d67d1e8acd6e13010e617811e4cff
    gnu_source gcc-15.3.0.tar.xz gcc/gcc-15.3.0/gcc-15.3.0.tar.xz \
        fa59c1beef8995f27c4d71c1df227587189315d3e6faff1bb4306e61b0c530eb
    PREFIX=/xbox360/toolchain WORK=/xbox360/toolchain-work JOBS="$jobs" bash xsdk/tools/toolchain/build.sh
fi
make -C xsdk -j"$jobs" TOOLCHAIN=/xbox360/toolchain/bin/powerpc-xsdk-elf- build/libxsdk.a build/libxsdk_plugin.a build/host/libxsc.so

mkdir -p "stb-$STB_REVISION"
for file in stb_image.h LICENSE; do
    if [[ ! -s "stb-$STB_REVISION/$file" ]]; then
        curl -fsSL --retry 3 "https://raw.githubusercontent.com/nothings/stb/$STB_REVISION/$file" \
            -o "stb-$STB_REVISION/$file.part"
        mv "stb-$STB_REVISION/$file.part" "stb-$STB_REVISION/$file"
    fi
done

if [[ ! -d bearssl/.git ]]; then
    git init -q bearssl
fi
if [[ $(git -C bearssl rev-parse HEAD 2>/dev/null || true) != "$BEARSSL_REVISION" ]]; then
    git -C bearssl fetch --depth=1 https://www.bearssl.org/git/BearSSL "$BEARSSL_REVISION"
    git -C bearssl checkout -q --detach FETCH_HEAD
fi

make -C bearssl -j"$jobs" build/brssl
mkdir -p app
bearssl/build/brssl ta /etc/ssl/certs/ca-certificates.crt > app/https_anchors.h
grep -Eq 'define TAs_NUM +[1-9]' app/https_anchors.h

xvid_archive=xvidcore-1.3.7.tar.gz
if [[ ! -s $xvid_archive ]] || [[ $(sha256sum "$xvid_archive" | cut -d' ' -f1) != "$XVID_SHA" ]]; then
    curl -fsSL --retry 3 https://downloads.xvid.com/downloads/xvidcore-1.3.7.tar.gz -o "$xvid_archive.part"
    [[ $(sha256sum "$xvid_archive.part" | cut -d' ' -f1) == "$XVID_SHA" ]]
    mv "$xvid_archive.part" "$xvid_archive"
fi
if [[ ! -f xvidcore/build/generic/sources.inc ]]; then
    tar -xzf "$xvid_archive"
fi

cmake -S /source/platforms/xbox360 -B app -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE=/xbox360/xsdk/cmake/xsdk.cmake -DXSDK_TOOLCHAIN=/xbox360/toolchain \
    -DXSDK_GLSLANG="$(command -v glslangValidator)" -DSTB_INCLUDE_DIR="/xbox360/stb-$STB_REVISION" \
    -DBEARSSL_ROOT=/xbox360/bearssl -DXVID_ROOT=/xbox360/xvidcore -DUI_PYTHON=/usr/bin/python3 \
    -DXBOX360_DISABLE_APP_PRESENCE="$XBOX360_DISABLE_APP_PRESENCE" \
    -DXBOX360_TRACE_TITLE_DISPLAY="$XBOX360_TRACE_TITLE_DISPLAY" \
    -DXBOX360_XSDK_GUIDE_COMPOSITOR="$XBOX360_XSDK_GUIDE_COMPOSITOR" \
    -DXBOX360_GUIDE_480P_TEST="$XBOX360_GUIDE_480P_TEST" \
    -DXBOX360_GUIDE_COMPOSITOR_TEST="$XBOX360_GUIDE_COMPOSITOR_TEST"
cmake --build app --parallel "$jobs"
if [[ $XBOX360_GUIDE_480P_TEST == 1 ]]; then
    install -Dm644 app/guide_480.xex /output/Tater-Tube-Retro-Xbox360/guide-480.xex
fi
if [[ $XBOX360_GUIDE_COMPOSITOR_TEST == 1 ]]; then
    install -Dm644 app/guide_composite.xex /output/Tater-Tube-Retro-Xbox360/guide-composite.xex
fi
install -Dm644 app/default.xex /output/Tater-Tube-Retro-Xbox360/default.xex
install -Dm644 /source/platforms/xbox360/README.md /output/Tater-Tube-Retro-Xbox360/SETUP.md
install -Dm644 app/retro_presence4.xex /output/Tater-Tube-Retro-Xbox360/retro-presence4.xex
install -Dm644 /source/platforms/xbox360/assets/guide-accent-white.png /output/Tater-Tube-Retro-Xbox360/guide-accent-white.png
install -Dm644 /source/platforms/xbox360/assets/guide-accent-white-tall.png /output/Tater-Tube-Retro-Xbox360/guide-accent-white-tall.png
install -Dm644 app/retro_update.xex /output/Tater-Tube-Retro-Xbox360/retro-update.xex
install -Dm644 /source/LICENSE /output/Tater-Tube-Retro-Xbox360/licenses/Tater-Tube-Retro.txt
install -Dm644 xsdk/LICENSE /output/Tater-Tube-Retro-Xbox360/licenses/xsdk.txt
install -Dm644 xsdk/THIRD_PARTY_NOTICES.md /output/Tater-Tube-Retro-Xbox360/licenses/xsdk-third-party.md
install -Dm644 "stb-$STB_REVISION/LICENSE" /output/Tater-Tube-Retro-Xbox360/licenses/stb.txt
install -Dm644 bearssl/LICENSE.txt /output/Tater-Tube-Retro-Xbox360/licenses/BearSSL.txt
install -Dm644 xvidcore/LICENSE /output/Tater-Tube-Retro-Xbox360/licenses/Xvid.txt
install -Dm644 /source/platforms/xbox360/third_party/XSharper-MIT.txt /output/Tater-Tube-Retro-Xbox360/licenses/XSharper-MIT.txt
package_args=()
if [[ $XBOX360_MOONX360 == 1 ]]; then
    package_args+=(--moonx360)
fi
if [[ $XBOX360_SALVIA == 1 ]]; then
    package_args+=(--salvia)
fi
python3 /source/scripts/package-xbox360.py /output "${package_args[@]}"
BUILD

printf '%s\n' "$output/Tater-Tube-Retro-Xbox360.zip"
