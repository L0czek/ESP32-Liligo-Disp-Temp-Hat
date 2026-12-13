#!/usr/bin/env python3
"""Scale the PBM screen renders to PNGs that look like the white OLED (4x, black bg)."""
import pathlib
import sys

from PIL import Image, ImageOps

d = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else ".")
for p in sorted(d.glob("*.pbm")):
    im = Image.open(p).convert("L")
    im = ImageOps.invert(im)  # PBM 1 = black; on the OLED 1 = lit
    im = im.resize((im.width * 4, im.height * 4), Image.NEAREST)
    im = ImageOps.expand(im, border=8, fill=40)
    im.save(p.with_suffix(".png"))
    print(p.with_suffix(".png"))
