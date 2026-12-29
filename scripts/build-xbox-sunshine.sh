#!/usr/bin/env bash
# Build the official Sunshine client from its default branch for the Original Xbox.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
output=${1:?Specify the output directory for the Sunshine client}
mkdir -p "$output"
output=$(cd "$output" && pwd)

builder=tater-tube-xbox-sunshine-builder:trixie
docker build --tag "$builder" "$root/platforms/xbox/sunshine"
docker run --rm -i \
    --mount "type=bind,source=$root/scripts/package-xbox-sunshine.py,target=/package-xbox-sunshine.py,readonly" \
    --mount "type=bind,source=$output,target=/output" \
    -e OUTPUT_UID="$(id -u)" -e OUTPUT_GID="$(id -g)" \
    "$builder" bash -se <<'BUILD'
set -euo pipefail
sdk_installer=ff78958951abb7f3b6a5a1fa288f2c66c892fc71
sdk_repo=https://github.com/XbFoundry/xbdk/releases/download/xbox-packages

git clone --depth=1 --recurse-submodules --shallow-submodules --jobs=4 \
    https://github.com/SunshineStream/Sunshine-client.git /work/Sunshine-client
sdk_revision=$(curl -fsSL --retry 3 "$sdk_repo/sdk-revision")
[[ $sdk_revision =~ ^[0-9a-f]{40}$ ]]
curl -fsSL --retry 3 \
    "https://raw.githubusercontent.com/XbFoundry/xbdk/$sdk_installer/install.sh" -o /tmp/install-xbdk.sh
bash /tmp/install-xbdk.sh --location /work/sdk
source /work/sdk/activate.sh
xbdk-pacman -Syu --noconfirm xbdk ca-certificates-update driver-firmware ffmpeg jitterentropy \
    libcurl libusbohci lwip openssl sdl sdl_image sdl_ttf xbox-wireless zlib
if [[ $(curl -fsSL --retry 3 "$sdk_repo/sdk-revision") != "$sdk_revision" ]]; then
    echo 'The XBDK package repository changed during installation. Retry the build.' >&2
    exit 1
fi
xbdk-activate
xbdk-pacman -Q > /work/xbox-packages.txt
git init -q /work/xbdk-source
git -C /work/xbdk-source fetch --depth=1 https://github.com/XbFoundry/xbdk.git "$sdk_revision"
git -C /work/xbdk-source checkout --detach FETCH_HEAD
git -C /work/xbdk-source submodule update --init --recursive --depth=1
cd /work/Sunshine-client
export CMAKE_BUILD_PARALLEL_LEVEL=4
bash build.sh --build-dir /work/build
python3 /package-xbox-sunshine.py /work/Sunshine-client /work/build/xbox \
    /work/xbdk-source /work/xbox-packages.txt "$XBOX_PACKAGE_PREFIX/share/licenses" /output
chown -R "$OUTPUT_UID:$OUTPUT_GID" /output/app /output/Sunshine-Xbox-sources.tar.gz
BUILD
