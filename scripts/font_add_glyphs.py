#!/usr/bin/env python3
"""Add glyphs to an LVGL built-in font WITHOUT touching the glyphs it already has.

usage: scripts/font_add_glyphs.py <stock.c> <regenerated.c> <out.c>
(see patches/README.md, lvgl-0005, for how <regenerated.c> is made)

<regenerated.c> is the same font converted again with the extra code points (lv_font_conv).
Converting again redraws every glyph with a slightly different rasteriser, so a whole new
file moves pixels all over the screen. Here the output is the STOCK file, with only the
glyphs that are new in <regenerated.c> (by code point) taken from it:
  - bitmaps, metrics and kerning classes of every stock glyph are copied unchanged
  - new glyphs get kerning class 0 (no kerning pairs)
  - glyph order, the sparse unicode list and the cmap list_length follow <regenerated.c>
    (LVGL looks a code point up in the first cmap whose range contains it, so the new
    code points must sit in the existing sparse list, not in a cmap of their own)
The script checks all of this before it writes.
"""
import re, sys

stock_path, regen_path, out_path = sys.argv[1:4]
S = open(stock_path, encoding='utf-8').read()
R = open(regen_path, encoding='utf-8').read()

def block(t, start_pat):
    m = re.search(start_pat + r'.*?\{\n(.*?)\n\};', t, re.S)
    if not m: sys.exit('block not found: ' + start_pat)
    return m

def bitmaps(t):
    body = block(t, r'glyph_bitmap\[\] =').group(1)
    out, cur, cp = [], None, None
    for line in body.split('\n'):
        m = re.search(r'/\* U\+([0-9A-Fa-f]+) ', line)
        if m:
            if cp is not None: out.append((cp, cur))
            cp, cur = int(m.group(1), 16), []
        else:
            cur += [int(x, 16) for x in re.findall(r'0x[0-9a-fA-F]+', line)]
    out.append((cp, cur))
    return out

DSC = re.compile(r'\{\.bitmap_index = (\d+), \.adv_w = (\d+), \.box_w = (\d+), \.box_h = (\d+), \.ofs_x = (-?\d+), \.ofs_y = (-?\d+)\}')
def dscs(t):
    return [tuple(map(int, m.groups())) for m in DSC.finditer(block(t, r'glyph_dsc\[\] =').group(1))]

def u8list(t, name):
    return [int(x) for x in re.findall(r'-?\d+', block(t, name + r'\[\] =').group(1))]

def font(t):
    bm, ds = bitmaps(t), dscs(t)
    if len(ds) != len(bm) + 1: sys.exit(f'{len(bm)} bitmaps but {len(ds)} dsc')
    kl, kr = u8list(t, 'kern_left_class_mapping'), u8list(t, 'kern_right_class_mapping')
    if not (len(kl) == len(kr) == len(ds)): sys.exit('kern mapping length')
    return {cp: (bytes(b), ds[i + 1][1:], kl[i + 1], kr[i + 1]) for i, (cp, b) in enumerate(bm)}, [cp for cp, _ in bm]

old, old_order = font(S)
new, new_order = font(R)
added = [cp for cp in new_order if cp not in old]
gone = [cp for cp in old_order if cp not in new]
if gone: sys.exit('regenerated font lacks stock glyphs: ' + ', '.join(hex(c) for c in gone))
print('stock glyphs:', len(old_order), ' added:', ', '.join(f'U+{c:04X}' for c in added))

# merged glyph table in the regenerated order
glyphs = [(cp,) + (old[cp] if cp in old else (new[cp][0], new[cp][1], 0, 0)) for cp in new_order]

def hexlines(bs):
    return ['    ' + ', '.join(f'0x{b:x}' for b in bs[i:i + 8]) + ',' for i in range(0, len(bs), 8)]

def char_comment(cp):
    # keep the stock comment text for stock glyphs; a plain one for new glyphs
    m = re.search(r'/\* U\+%04X [^\n]*\*/' % cp, S)
    if m: return m.group(0)
    m = re.search(r'/\* U\+%04X [^\n]*\*/' % cp, R)
    return m.group(0) if m else f'/* U+{cp:04X} */'

bm_lines, dsc_lines, idx = [], ['    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0} /* id = 0 reserved */,'], 0
for cp, bs, (adv, bw, bh, ox, oy), _, _ in glyphs:
    if bm_lines: bm_lines.append('')
    bm_lines.append('    ' + char_comment(cp))
    bm_lines += hexlines(bs)
    dsc_lines.append(f'    {{.bitmap_index = {idx}, .adv_w = {adv}, .box_w = {bw}, .box_h = {bh}, .ofs_x = {ox}, .ofs_y = {oy}}},')
    idx += len(bs)
bm_lines[-1] = bm_lines[-1]   # last line keeps its trailing comma, as in the stock file
dsc_lines[-1] = dsc_lines[-1].rstrip(',')

def u8lines(vals):
    return ',\n'.join('    ' + ', '.join(str(v) for v in vals[i:i + 8]) for i in range(0, len(vals), 8))

kl = [0] + [g[3] for g in glyphs]
kr = [0] + [g[4] for g in glyphs]

out = S
def put(name, body):
    global out
    m = block(out, name + r'\[\] =')
    out = out[:m.start(1)] + body + out[m.end(1):]
put('glyph_bitmap', '\n'.join(bm_lines))
put('glyph_dsc', '\n'.join(dsc_lines))
put('kern_left_class_mapping', u8lines(kl))
put('kern_right_class_mapping', u8lines(kr))
def cmap_section(t):
    """Everything between the CHARACTER MAPPING heading and the end of cmaps[]: the lists and the cmap table."""
    m = re.search(r'\*  CHARACTER MAPPING\n \*-+\*/\n\n(.*?static const lv_font_fmt_txt_cmap_t cmaps\[\] =\s*\{.*?\n\};\n)', t, re.S)
    if not m: sys.exit('character mapping section not found')
    return m
# The code points map to glyph ids in the regenerated order, so the whole mapping (the sparse lists and the cmap table,
# which may be split in more ranges when many contiguous letters were added) comes from the regenerated file.
ms, mr = cmap_section(out), cmap_section(R)
out = out[:ms.start(1)] + mr.group(1) + out[ms.end(1):]
cn = re.search(r'\.cmap_num = (\d+)', R).group(1)
out = re.sub(r'\.cmap_num = \d+', '.cmap_num = ' + cn, out, count=1)
cm = lambda t: re.findall(r'\.range_start = (\d+), \.range_length = (\d+), \.glyph_id_start = (\d+)', t)
if cm(out) != cm(R): sys.exit(f'cmap mismatch: {cm(out)} vs {cm(R)}')
out = out.replace(' * Opts: ', ' * Stock LVGL font; glyphs ' + ', '.join(f'U+{c:04X}' for c in added)
                  + ' added from a new lv_font_conv run (scripts/font_add_glyphs.py).\n * Opts (stock): ', 1)

# verify: every stock glyph is byte-identical in bitmap, metrics and kerning class
chk, chk_order = font(out)
assert chk_order == new_order
for cp in old_order:
    if chk[cp] != old[cp]: sys.exit(f'U+{cp:04X} changed')
for cp in added:
    if chk[cp][:2] != new[cp][:2]: sys.exit(f'U+{cp:04X} not copied')
open(out_path, 'w', encoding='utf-8').write(out)
print('ok: all', len(old_order), 'stock glyphs unchanged; wrote', out_path)
