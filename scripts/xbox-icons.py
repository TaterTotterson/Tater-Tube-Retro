"""Compile the main UI's path glyphs to 24-bit scan lines for nxdk."""
import pathlib
import re
import sys

source = pathlib.Path("views/Components/SectionIcons.js").read_text()
glyphs = dict(re.findall(r'"?(\w+)"?:\s*\'(M[^\']+)\'', source))


def rasterize(path):
    pixels = [0] * 24
    x = y = sx = sy = 0
    for op, args in re.findall(r"([a-zA-Z])([^a-zA-Z]*)", path):
        numbers = [int(s) for s in re.findall(r"-?\d+", args)]
        if op in "Mm":
            a, b = numbers
            sx = x = a + (x if op == "m" else 0)
            sy = y = b + (y if op == "m" else 0)
        elif op in "Hh":
            x = numbers[0] + (x if op == "h" else 0)
        elif op in "VvZz":
            new_y = sy if op in "Zz" else numbers[0] + (y if op == "v" else 0)
            for row in range(max(0, min(y, new_y)), min(24, max(y, new_y))):
                pixels[row] ^= (1 << max(0, x)) - 1
            y = new_y
            if op in "Zz":
                x = sx
        else:
            raise ValueError(path)
    return ",".join(hex(v) for v in pixels)


with open(sys.argv[1], "w") as header:
    for name in ("picks", "tube", "games", "public", "tape", "air", "pc", "local", "right", "back"):
        print(f"static const unsigned icon_{name}[24]={{" + rasterize(glyphs[name]) + "};", file=header)
