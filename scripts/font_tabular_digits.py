#!/usr/bin/env python3
"""Make a copy of Montserrat whose digits 0-9 are the tabular ("tnum") ones.

usage: scripts/font_tabular_digits.py <Montserrat-Medium.ttf> <out.ttf>

Why: in Montserrat the normal digits have different widths ("1" is about half as
wide as "0"), so times in a column ("08:30", "12:00", "17:15") do not line up.
The font has equally wide digits (glyphs zero.tf .. nine.tf, OpenType feature
tnum), but lv_font_conv cannot switch on a font feature. So this script points
the code points U+0030..U+0039 at the .tf glyphs; lv_font_conv then converts
the copy as usual. Only the cmap changes; the glyph shapes are Montserrat's own.

Then (lv_font_conv 1.5.3, same options as LVGL's built-in fonts), for S in 12 16 18:
  npx -y lv_font_conv@1.5.3 --bpp 4 --size $S --font <out.ttf> -r 0x20,0x2D,0x30-0x3A \
      --format lvgl --no-compress --no-prefilter --lv-font-name lv_font_montserrat_${S}_tnum \
      -o lvgl_ui_recovered/src/lv_font_montserrat_${S}_tnum.c
and set .fallback = &lv_font_montserrat_$S in the generated file (other characters), and
.line_height / .base_line to lv_font_montserrat_$S's (12: 15/3, 16: 18/3, 18: 21/4); the
digit subset alone gives a smaller line, and the rows would not match.
"""
import sys
from fontTools.ttLib import TTFont

src, out = sys.argv[1:3]
font = TTFont(src)
names = ['zero', 'one', 'two', 'three', 'four', 'five', 'six', 'seven', 'eight', 'nine']
order = set(font.getGlyphOrder())
missing = [n + '.tf' for n in names if n + '.tf' not in order]
if missing:
    sys.exit('no tabular glyphs in this font: ' + ', '.join(missing))
for table in font['cmap'].tables:
    if table.isUnicode():
        for i, n in enumerate(names):
            if 0x30 + i in table.cmap:
                table.cmap[0x30 + i] = n + '.tf'
widths = {font['hmtx'][n + '.tf'][0] for n in names}
if len(widths) != 1:
    sys.exit(f'tabular digits are not all equally wide: {sorted(widths)}')
font.save(out)
print(f'wrote {out}: digits are {widths.pop()} units wide')
