#!/usr/bin/env bash
set -euo pipefail

# The older devkitPro libnx bundled on some build machines crashes when SDL
# worker threads exit. Keep development and release builds on this tested
# revision until the pinned SDK is deliberately updated and tested on hardware.
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
checkout="$root/out/switch-libnx"
revision="$(cat "$root/platforms/switch/tools/libnx-revision.txt")"

export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export DEVKITA64="${DEVKITA64:-$DEVKITPRO/devkitA64}"
export PATH="$DEVKITA64/bin:$DEVKITPRO/tools/bin:$PATH"

if [[ ! -d "$checkout/.git" ]]; then
    git clone https://github.com/switchbrew/libnx.git "$checkout"
fi
if ! git -C "$checkout" cat-file -e "$revision^{commit}"; then
    git -C "$checkout" fetch origin "$revision"
fi
if [[ "$(git -C "$checkout" rev-parse HEAD)" != "$revision" ]]; then
    if [[ -n "$(git -C "$checkout" status --porcelain --untracked-files=no)" ]]; then
        echo "Cannot switch the local libnx checkout while it has changes: $checkout" >&2
        exit 1
    fi
    git -C "$checkout" checkout --detach "$revision"
fi

make -C "$checkout/nx" -j4
cp -R "$checkout/nx/external/bsd/include/." "$checkout/nx/include/"
echo "Pinned libnx is ready: $checkout/nx ($revision)"
