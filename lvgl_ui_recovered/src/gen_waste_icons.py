#!/usr/bin/env python3
"""
Waste icons, drawn like the weather icons (gen_wx_layers.py): flat shapes at 8x size, scaled down.

An icon is two alpha layers that wasteicon.c stacks and tints: the kliko behind (grey) and the
waste type in front (its own colour). The symbol cuts a small gap out of the bin layer, so the two
never melt into one blob. Layers are 8-bit alpha at 40 and 80 px, like the weather layers, each cut to
the box that holds its shapes (the offsets are in the tables). (4-bit alpha, half the size again, drew
nothing in the simulator.)

  gen_waste_icons.py                 -> writes wasteicon_data.h (next to this script)
  gen_waste_icons.py --preview X.png -> also writes a PNG sheet (dark, 80 and 40 px)

The order of TYPES must match waste_kind_t in wastekind.h.
"""
import math, os, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageChops

SS = 8          # supersampling
BPP_UNUSED = 0
G = 80          # design grid: every coordinate below is on an 80 x 80 grid


def canvas():
    return Image.new('L', (G * SS, G * SS), 0)


def poly(d, pts, fill=255):
    d.polygon([(x * SS, y * SS) for x, y in pts], fill=fill)


def rrect(d, x0, y0, x1, y1, r, fill=255):
    d.rounded_rectangle([x0 * SS, y0 * SS, x1 * SS, y1 * SS], radius=r * SS, fill=fill)


def circ(d, x, y, r, fill=255):
    d.ellipse([(x - r) * SS, (y - r) * SS, (x + r) * SS, (y + r) * SS], fill=fill)


def line(d, x0, y0, x1, y1, w, fill=255):
    d.line([x0 * SS, y0 * SS, x1 * SS, y1 * SS], fill=fill, width=int(w * SS))
    circ(d, x0, y0, w / 2, fill)
    circ(d, x1, y1, w / 2, fill)


def interp(prof, y):
    """smooth (cosine) interpolation between (y, value) pairs"""
    if y <= prof[0][0]:
        return prof[0][1]
    for (y0, v0), (y1, v1) in zip(prof, prof[1:]):
        if y <= y1:
            t = (1 - math.cos((y - y0) / (y1 - y0) * math.pi)) / 2
            return v0 + (v1 - v0) * t
    return prof[-1][1]


def slices(d, cx, yb, yt, left, right):
    """fill a shape from a half-width profile per side, in thin horizontal slices"""
    y = yt
    while y <= yb:
        l, r = interp(left, y), interp(right, y)
        if l > 0 or r > 0:
            d.rectangle([(cx - l) * SS, y * SS, (cx + r) * SS, (y + 0.3) * SS], fill=255)
        y += 0.25


def halo_cut(base, other, gap):
    """take a margin of `gap` grid units around `other` out of `base`"""
    return ImageChops.subtract(base, other.filter(ImageFilter.MaxFilter(2 * int(gap * SS) + 1)))


# ---------------------------------------------------------------- the kliko, behind
def bin_layer():
    im = canvas(); d = ImageDraw.Draw(im)
    circ(d, 63, 66, 6.5)                                                 # wheel
    poly(d, [(33, 24), (67, 24), (63, 69), (37, 69)])                    # tapered body
    rrect(d, 30, 15, 70, 24, 3)                                          # lid
    rrect(d, 40, 10, 60, 15.5, 2.2)                                      # handle
    for x in (45, 55):                                                   # ribs
        line(d, x, 31, x - 0.8, 62, 1.6, fill=0)
    return im


# ---------------------------------------------------------------- the waste types, in front
def sym_rest():          # tied bin bag
    im = canvas(); d = ImageDraw.Draw(im)
    prof = [(40, 3.5), (45, 5), (50, 10), (56, 15), (62, 18.5), (68, 18), (72, 13), (73.5, 6), (74, 0)]
    slices(d, 29, 74, 40, prof, prof)
    poly(d, [(26, 42), (32, 42), (33, 36), (25, 36)])
    poly(d, [(25, 37), (18, 31), (21, 28), (29, 34), (37, 28), (40, 31), (33, 37)])    # the knot's ears
    line(d, 25.5, 46, 32.5, 43.5, 1.3, fill=0)                                          # the tie
    line(d, 19, 58, 22, 68, 1.5, fill=0); line(d, 38, 58, 36, 67, 1.5, fill=0)           # folds
    return im


def sym_gft():           # eaten apple core and a fish bone
    im = canvas(); d = ImageDraw.Draw(im)
    # ragged bites: small irregular steps on top of the big waves
    L = [(41, 6), (43, 9.5), (46, 9.9), (48, 8.2), (50, 6.4), (52, 5.2), (54, 6.4), (56, 4.6), (58.5, 5.6), (61, 4.4),
         (63, 7.4), (65, 8.6), (67, 9.8), (69, 8.2), (71, 9.6), (72.5, 7.6), (73.5, 5.5), (74, 0)]
    R = [(41, 6), (43, 9), (45, 10), (47.5, 8.6), (49.5, 7.2), (51, 5.6), (53, 6.8), (55, 4.8), (57.5, 6.2), (59.5, 4.6),
         (62, 6.6), (64, 5.4), (66, 8.8), (68, 9.8), (70, 8.4), (71.5, 9.8), (73, 6.2), (74, 0)]
    slices(d, 20, 74, 41, L, R)
    circ(d, 20, 43.5, 2.2, fill=0)
    line(d, 20, 44, 23.5, 34, 2.1)                                       # stalk
    d.ellipse([34.5 * SS, 34 * SS, 46.5 * SS, 47 * SS], fill=255)        # fish: head with an eye
    circ(d, 40.5, 39.5, 1.6, fill=0)
    d.rectangle([39.5 * SS, 46 * SS, 41.5 * SS, 66 * SS], fill=255)      # spine
    for y, w in ((49, 6.2), (53.5, 7), (58, 6.4), (62.2, 5.2)):          # ribs
        rrect(d, 40.5 - w, y, 40.5 - 1.8, y + 2.4, 1.2); rrect(d, 40.5 + 1.8, y, 40.5 + w, y + 2.4, 1.2)
    poly(d, [(40.5, 64), (44.5, 72.5), (36.5, 72.5)])                    # tail
    return im


def sym_papier():        # two sheets, text cut out of the front one
    im = canvas(); d = ImageDraw.Draw(im)
    rrect(d, 13, 37, 36, 65, 2.2)
    rrect(d, 22, 44, 46, 72, 2.2, fill=0)
    rrect(d, 25, 47, 47, 72, 2.2)
    for y in (54, 59, 64):
        line(d, 29, y, 43, y, 1.7, fill=0)
    return im


def sym_pmd():           # ribbed plastic bottle in front of a drink carton
    im = canvas(); d = ImageDraw.Draw(im)
    poly(d, [(27, 45), (34, 37), (47, 37), (47, 72), (27, 72)])
    line(d, 40, 45, 40, 72, 1.4, fill=0); line(d, 27, 45, 40, 45, 1.2, fill=0); line(d, 34, 37, 40, 45, 1.2, fill=0)
    b = canvas(); bd = ImageDraw.Draw(b)
    rrect(bd, 14.5, 33, 22.5, 37, 1.2)
    poly(bd, [(15.5, 37), (21.5, 37), (21.5, 41), (26, 46), (26, 72), (10, 72), (10, 46), (15.5, 41)])
    for y in (58, 62.5, 67):
        bd.rectangle([10 * SS, y * SS, 26 * SS, (y + 1.3) * SS], fill=0)
    return ImageChops.add(halo_cut(im, b, 1.6), b)


def sym_glas():          # big bottle, small wine glass
    im = canvas(); d = ImageDraw.Draw(im)
    rrect(d, 20, 31, 28, 35.5, 1.2)
    poly(d, [(21, 35), (27, 35), (27, 46), (33, 53), (33, 72), (15, 72), (15, 53), (21, 46)])
    d.rectangle([15 * SS, 58 * SS, 33 * SS, 60 * SS], fill=0)            # label edge
    g = canvas(); gd = ImageDraw.Draw(g)
    poly(gd, [(37, 55), (50, 55), (49, 63), (46, 67), (41, 67), (38, 63)])
    rrect(gd, 42.3, 66, 44.7, 72, 0); rrect(gd, 38, 71, 49, 73.5, 1.2)
    return ImageChops.add(halo_cut(im, g, 1.8), g)


def sym_textiel():       # t-shirt
    im = canvas(); d = ImageDraw.Draw(im)
    poly(d, [(21, 37), (27, 35), (30, 40), (33, 35), (39, 37), (47, 45), (42, 51), (38, 48),
             (38, 70), (22, 70), (22, 48), (18, 51), (13, 45)])
    return im


def sym_kerst():         # christmas tree
    im = canvas(); d = ImageDraw.Draw(im)
    poly(d, [(30, 33), (38, 47), (34, 47), (41, 58), (36, 58), (45, 69), (15, 69), (24, 58), (19, 58), (26, 47), (22, 47)])
    rrect(d, 27, 68, 33, 73, 1)
    circ(d, 30, 32, 1.5)
    return im


def sym_grof():          # wardrobe = bulky waste
    im = canvas(); d = ImageDraw.Draw(im)
    rrect(d, 15, 34, 45, 68, 2)
    line(d, 30, 36, 30, 66, 1.5, fill=0)
    circ(d, 27, 52, 1.4, fill=0); circ(d, 33, 52, 1.4, fill=0)
    line(d, 19, 68, 19, 72, 2.6); line(d, 41, 68, 41, 72, 2.6)
    return im


def sym_chem():          # light bulb and a battery
    im = canvas(); d = ImageDraw.Draw(im)
    circ(d, 24, 47, 11.5)
    poly(d, [(16.5, 53), (31.5, 53), (28.5, 62), (19.5, 62)])
    rrect(d, 18, 62, 30, 64.5, 1.2)
    for y in (66, 69.5):
        rrect(d, 18.5, y, 29.5, y + 2, 1)
    rrect(d, 22, 71, 26, 73.5, 1)
    b = canvas(); bd = ImageDraw.Draw(b)
    rrect(bd, 42, 50, 46, 53, 1); rrect(bd, 37, 52, 51, 73, 3)
    poly(bd, [(45, 55), (40.5, 63), (43.5, 63), (42.5, 70), (47.5, 60.5), (44.5, 60.5)], fill=0)
    return ImageChops.add(halo_cut(im, b, 1.5), b)


# key, colour for the preview only (the real tints live in wastekind.c), symbol
TYPES = [
    ('rest',    0x9aa3ad, sym_rest),
    ('gft',     0x5fc45a, sym_gft),
    ('papier',  0xf2f2f2, sym_papier),
    ('pmd',     0xff9a2e, sym_pmd),
    ('glas',    0x4a9bff, sym_glas),
    ('textiel', 0xb58cff, sym_textiel),
    ('kerst',   0x3fae6a, sym_kerst),
    ('grof',    0xd49a62, sym_grof),
    ('chem',    0xff5a6a, sym_chem),
]


def layers(fn):
    """(bin with the gap cut out, symbol)"""
    sym = fn()
    return halo_cut(bin_layer(), sym, 2.6), sym


def crop_alpha8(im, size):
    """The layer at size x size px, cut to the box that holds its shapes: (pixels, w, h, x, y).
    The flat shapes fill only a part of the square, so the rest is not stored (about 2.5x smaller)."""
    img = im.resize((size, size), Image.LANCZOS)
    x0, y0, x1, y1 = img.getbbox()
    a = np.asarray(img.crop((x0, y0, x1, y1)), dtype=np.uint8)
    return [int(v) for v in a.flatten()], x1 - x0, y1 - y0, x0, y0


def write_header(path):
    out = ['/* generated by gen_waste_icons.py - do not edit */', '#include "lvgl/lvgl.h"', '']
    offs = {}                                    # (part, suffix) -> the top-left corners, for the offset tables
    for key, _, fn in TYPES:
        b, s = layers(fn)
        for part, im in (('bin', b), ('sym', s)):
            for size, suf in ((40, 's'), (80, 'l')):
                nm = f'wi_{key}_{part}_{suf}'
                px, w, h, x, y = crop_alpha8(im, size)
                offs.setdefault((part, suf), []).append((x, y))
                out.append(f'static const uint8_t {nm}_data[] = {{')
                for r in range(h):
                    out.append('    ' + ','.join(f'0x{p:02x}' for p in px[r * w:(r + 1) * w]) + ',')
                out.append('};')
                out.append(f'static const lv_img_dsc_t {nm} = {{ .header.cf = LV_IMG_CF_ALPHA_8BIT, .header.always_zero = 0, '
                           f'.header.reserved = 0, .header.w = {w}, .header.h = {h}, '
                           f'.data_size = sizeof({nm}_data), .data = {nm}_data }};')
    out.append('/* The pictures are cut to their shapes: where each one sits in the 40 / 80 px square (x, y). */')
    for part in ('bin', 'sym'):
        for suf in ('s', 'l'):
            P = part.upper(); S = suf.upper()
            out.append(f'static const lv_img_dsc_t * const WI_{P}_{S}[] = {{ '
                       + ', '.join(f'&wi_{k}_{part}_{suf}' for k, _, _ in TYPES) + ' };')
            out.append(f'static const signed char WI_{P}_{S}_XY[][2] = {{ '
                       + ', '.join('{%d,%d}' % xy for xy in offs[(part, suf)]) + ' };')
    open(path, 'w').write('\n'.join(out) + '\n')


def preview(path):
    from PIL import ImageFont
    cw = 96
    sh = Image.new('RGB', (len(TYPES) * cw + 10, 190), (0, 0, 0))
    for i, (key, col, fn) in enumerate(TYPES):
        b, s = layers(fn)
        for size, y in ((80, 8), (40, 108)):
            im = Image.new('RGB', (size, size), (0, 0, 0))
            for m, c in ((b, (0x8a, 0x92, 0x9c)), (s, ((col >> 16) & 255, (col >> 8) & 255, col & 255))):
                im.paste(Image.new('RGB', (size, size), c), (0, 0), m.resize((size, size), Image.LANCZOS))
            sh.paste(im, (10 + i * cw + (0 if size == 80 else 20), y))
    sh.save(path)


if __name__ == '__main__':
    here = os.path.dirname(os.path.abspath(__file__))
    if '--preview' in sys.argv:
        preview(sys.argv[sys.argv.index('--preview') + 1])
    write_header(os.path.join(here, 'wasteicon_data.h'))
    print('wrote wasteicon_data.h')
