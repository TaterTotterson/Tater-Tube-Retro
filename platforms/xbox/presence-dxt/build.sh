#!/bin/sh
# Build a relocatable PE32 extension for the built-in XBDM plugin loader.
set -eu
source_dir=$(cd "$(dirname "$0")" && pwd)
target=$1
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
llvm-dlltool -m i386 -d "$source_dir/xbdm.def" -l "$work/xbdm.lib"
nxdk-cc -Os -fno-stack-protector -c "$source_dir/report.c" -o "$work/report.obj"
lld-link /dll /entry:DxtEntry@4 /subsystem:windows /nodefaultlib /safeseh:no \
    /filealign:4096 /timestamp:0 /out:"$target" "$work/report.obj" "$work/xbdm.lib" \
    "$NXDK_DIR/lib/xboxkrnl/libxboxkrnl.lib"

if [ "$#" = 2 ]; then
    python3 - "$target" "$2" <<'PYTHON'
from pathlib import Path
import sys

plugin, header = map(Path, sys.argv[1:])
data = plugin.read_bytes()
with header.open("w") as out:
    out.write("static const unsigned char presence_payload[] = {\n")
    for offset in range(0, len(data), 24):
        out.write("    " + ", ".join(f"0x{value:02x}" for value in data[offset:offset+24]) + ",\n")
    out.write("};\n")
PYTHON
fi
