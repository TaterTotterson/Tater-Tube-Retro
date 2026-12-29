#!/bin/sh
# Runs inside the pinned nxdk container. Use the upstream libraries unmodified.
set -eu
bearssl=$1
jitter=$2
out=$3
mkdir -p "$out"

make -C "$bearssl" -j4 build/brssl
"$bearssl/build/brssl" ta /etc/ssl/certs/ca-certificates.crt > "$out/https_anchors.h"
grep -Eq 'define TAs_NUM +[1-9]' "$out/https_anchors.h"

mkdir -p "$out/bear" "$out/jitter"
find "$bearssl/src" -name '*.c' -print0 |
    xargs -0 -P4 -I{} sh -ec '
        source=$1
        relative=${source#"$2/src/"}
        object=$(printf "%s" "${relative%.c}" | tr / _).obj
        nxdk-cc -Os -U_MSC_VER -I"$2/inc" -I"$2/src" \
            -DBR_SSE2=0 -DBR_RDRAND=0 -DBR_USE_WIN32_RAND=0 -DBR_USE_WIN32_TIME=0 -DBR_USE_UNIX_TIME=1 \
            -c "$source" -o "$3/bear/$object"
    ' sh {} "$bearssl" "$out"
llvm-lib "-out:$out/bearssl.lib" "$out"/bear/*.obj
for source in "$jitter"/arch/*.c "$jitter"/src/*.c; do
    nxdk-cc -O0 -DJENT_STATIC_LIB -I"$jitter" -I"$jitter/src" -I"$jitter/arch" \
        -c "$source" -o "$out/jitter/$(basename "${source%.c}").obj"
done
llvm-lib "-out:$out/jitterentropy.lib" "$out"/jitter/*.obj
