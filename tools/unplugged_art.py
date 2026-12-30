"""Extract unique 64x64 RGB555 DS covers from the US Unplugged UMD emblems."""
from io import BytesIO
from pathlib import Path
import struct
import sys

from PIL import Image

# Stable catalog slots in import_unplugged.py, including the six DLC tracks.
LOGOS = (40, 25, 39, 18, 48, 10, 26, 9, 8, 49, 11, 16, 5, 46, 23, 7,
         20, 47, 13, 31, 4, 44, 2, 15, 43, 12, 37, 21, 22, 34, 28, 14,
         42, 38, 24, 17, 19, 29, 35, 3, 45, 32, 1, 27, 0, 6, 30)


def covers(iso):
    if iso.seek(0, 2) != 1342275584:
        raise ValueError("Expected the US Rock Band Unplugged UMD image")
    for logo in LOGOS:
        # PSP_GAME/USRDIR/TEXTURES/UMD/LOGO_nn.PNG, each in its own 32 KiB block.
        iso.seek(1315930112 + logo * 32768)
        with Image.open(BytesIO(iso.read(32768)), formats=["PNG"]) as image:
            if image.size != (144, 80):
                raise ValueError(f"Unexpected LOGO_{logo:02} dimensions")
            # The picture fills x 3-52, y 8-71 of its panel. A square keeps its proportions.
            icon = image.crop((3, 9, 53, 59)).resize((64, 64), Image.Resampling.LANCZOS)
            rgb = iter(icon.convert("RGB").tobytes())
            yield struct.pack("<4096H", *(r >> 3 | (g >> 3) << 5 | (b >> 3) << 10
                                          for r, g, b in zip(rgb, rgb, rgb)))


if __name__ == "__main__":
    with Path(sys.argv[1]).open("rb") as iso:
        icons = list(covers(iso))
    if len(set(icons)) != 47:
        raise ValueError("Missing or duplicate Unplugged emblems")
    Path(sys.argv[2]).write_bytes(b"".join(icons))

