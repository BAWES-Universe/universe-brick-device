#!/usr/bin/env python3
"""The setup page's heading font: Rubik Bold, the Latin letters only.

    pip install fonttools brotli
    python3 tools/gen_font.py        # writes web/rubik-bold.woff2 from tools/fonts/Rubik.ttf
"""
import pathlib

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

ROOT = pathlib.Path(__file__).resolve().parent.parent
# the headings are the page's own words: plain Latin and the few signs they use
SIGNS = list(range(0x20, 0x7F)) + [0x2019, 0x201C, 0x201D, 0x2026]

font = TTFont(ROOT / "tools/fonts/Rubik.ttf", recalcTimestamp=False)
if "fvar" in font:
    font = instancer.instantiateVariableFont(font, {"wght": 700})
options = subset.Options()
options.flavor = "woff2"
options.layout_features = ["kern"]
options.hinting = False
options.desubroutinize = True
options.name_IDs = [0, 1, 2, 13, 14]        # the copyright and the licence stay in the file
options.recalc_timestamp = False
cut = subset.Subsetter(options)
cut.populate(unicodes=SIGNS)
cut.subset(font)
out = ROOT / "web/rubik-bold.woff2"
font.flavor = "woff2"
font.save(out)
print(out.stat().st_size, "bytes")
