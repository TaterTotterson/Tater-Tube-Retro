"""Build the Xbox 360 menu atlas from Retro's shared font and artwork."""
from io import BytesIO
from pathlib import Path
import sys

from PIL import Image, ImageDraw, ImageFont, ImageOps


def array(name, pixels, header):
    print(f"static const unsigned char {name}[] = {{", file=header)
    for offset in range(0, len(pixels), 24):
        print("    " + ", ".join(f"0x{value:02x}" for value in pixels[offset:offset + 24]) + ",",
              file=header)
    print("};", file=header)


def build_font(size, root, header):
    font = ImageFont.truetype(str(root / "assets/fonts/VCR_OSD_MONO_1.001.ttf"), size,
                              layout_engine=ImageFont.Layout.BASIC)
    step = round(font.getlength("M"))
    ascent, _ = font.getmetrics()
    width, height = step + 2, ascent + 4
    atlas = bytearray()
    for codepoint in range(32, 256):
        glyph = Image.new("L", (width, height))
        ImageDraw.Draw(glyph).text((0, 0), chr(codepoint), font=font, fill=255)
        atlas.extend(glyph.tobytes())
    array(f"font_{size}_pixels", atlas, header)
    print(f"static const UiFont font_{size} = "
          f"{{{step}, {width}, {height}, font_{size}_pixels}};", file=header)


def build_art(name, root, header):
    folder = root / "assets/images/sections"
    sky = Image.open(folder / f"{name}-sky.png").convert("RGBA")
    background = ImageOps.fit(sky, (584, 388), method=Image.Resampling.NEAREST)
    if name == "picks":
        tube = Image.open(folder / "tube.png").convert("RGBA")
        games = Image.open(folder / "games.png").convert("RGBA")
        background.alpha_composite(ImageOps.contain(tube, (412, 300), Image.Resampling.NEAREST),
                                   (10, 23))
        background.alpha_composite(ImageOps.contain(games, (274, 181), Image.Resampling.NEAREST),
                                   (286, 194))
    else:
        sprite = Image.open(folder / f"{name}.png").convert("RGBA")
        sprite = ImageOps.contain(sprite, (520, 298), method=Image.Resampling.NEAREST)
        background.alpha_composite(sprite, ((background.width - sprite.width) // 2,
                                            (background.height - sprite.height) // 2))
    with BytesIO() as png:
        background.convert("RGB").save(png, format="PNG", optimize=True)
        array(f"art_{name}_png", png.getvalue(), header)


def build_startup(root, header):
    source = Image.open(root / "assets/images/startup/sunset-arcade-tv.png").convert("RGB")
    picture = ImageOps.fit(source, (1024, 576), method=Image.Resampling.NEAREST)
    with BytesIO() as png:
        picture.save(png, format="PNG", optimize=True)
        array("startup_png", png.getvalue(), header)


root = Path(__file__).resolve().parents[1]
with Path(sys.argv[1]).open("w") as header:
    print("/* Generated from the shared Retro assets. */", file=header)
    for size in (24, 36, 38):
        build_font(size, root, header)
    for name in ("picks", "tube", "air", "public", "tape", "games", "pc", "local"):
        build_art(name, root, header)
    build_startup(root, header)
