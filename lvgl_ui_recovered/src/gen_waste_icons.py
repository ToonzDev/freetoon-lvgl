#!/usr/bin/env python3
"""
Waste icons: one kliko (rubbish bin) that all types share, with the waste type standing on the
ground in front of it, on the left (like the old icons). Kerstboom and grofvuil are big and stand
in front of the middle of the bin.

An icon is two 8-bit alpha layers that wasteicon.c stacks: the bin (one quiet grey for every type,
chosen in wasteicon.c per dark / light screen) and the picture in the type's own colour (wastekind.c).
Every size is drawn on its own pixel grid (not scaled from one master), because scaled
thin lines are what made the first icons fuzzy:
  - every corner is snapped to a whole pixel, so horizontal and vertical edges are crisp;
  - strokes are a whole number of pixels wide (bin 2-4 px, symbol 1-3 px);
  - the 8x supersampling only smooths the diagonals and curves.
The design is on an 80 x 80 grid; it is scaled to each size in SIZES with those snaps.
wasteicon.c picks the largest size that fits, so nothing is zoomed at run time (only an icon
smaller than the smallest size is scaled down).

  gen_waste_icons.py                 -> writes wasteicon_data.h (next to this script)
  gen_waste_icons.py --preview X.png -> also writes a PNG sheet (dark, every size, 1x and 4x)

The order of TYPES must match waste_kind_t in wastekind.h.
"""
import os, sys
import numpy as np
from PIL import Image, ImageDraw

SS = 8                                   # supersampling
SIZES = (32, 40, 48, 56, 64, 80)         # native sizes in px; wasteicon.c picks the largest <= wanted


class Grid:
    """Drawing on a size x size px icon, in coordinates of the 80 x 80 design grid."""

    def __init__(self, n):
        self.n = n
        self.sw_bin = max(2, round(n / 24))        # stroke of the bin, whole px
        self.sw_sym = max(1, round(n / 36))        # stroke of the symbol, whole px
        self.sc, self.ox, self.oy = 1.0, 0.0, 0.0  # symbol transform: design (x, y) -> sc * (x, y) + (ox, oy)

    def S(self, v):
        return int(round(v * self.n / 80))

    def X(self, v):
        return self.S(v * self.sc + self.ox)

    def Y(self, v):
        return self.S(v * self.sc + self.oy)

    def _new(self):
        im = Image.new('L', (self.n * SS, self.n * SS), 0)
        return im, ImageDraw.Draw(im)

    def _arr(self, im):
        return np.asarray(im) > 127

    def poly(self, pts):
        im, d = self._new()
        d.polygon([(self.X(x) * SS, self.Y(y) * SS) for x, y in pts], fill=255)
        return self._arr(im)

    def box(self, x0, y0, x1, y1):
        a, b, c, d = self.X(x0), self.Y(y0), self.X(x1), self.Y(y1)
        return [a * SS, b * SS, max(c, a + 1) * SS - 1, max(d, b + 1) * SS - 1]      # at least 1 px

    def rrect(self, x0, y0, x1, y1, r=0):
        im, d = self._new()
        d.rounded_rectangle(self.box(x0, y0, x1, y1), radius=r * self.sc * self.n / 80 * SS, fill=255)
        return self._arr(im)

    def ell(self, x0, y0, x1, y1):
        im, d = self._new()
        d.ellipse(self.box(x0, y0, x1, y1), fill=255)
        return self._arr(im)

    def cut_line(self, mask, pts, px):
        """take a line of `px` whole pixels out of the mask"""
        im, d = self._new()
        d.line([(self.X(x) * SS, self.Y(y) * SS) for x, y in pts], fill=255, width=int(px * SS), joint='curve')
        return mask & ~self._arr(im)

    def erode(self, a, k):
        """a disc of radius k (in supersampled px) taken off the shape's edge"""
        k = int(k)
        if k <= 0:
            return a
        def sh(x, dx, ax):
            out = np.zeros_like(x)
            n = x.shape[ax]
            src = [slice(None)] * 2; dst = [slice(None)] * 2
            if dx >= 0:
                src[ax] = slice(dx, n); dst[ax] = slice(0, n - dx)
            else:
                src[ax] = slice(0, n + dx); dst[ax] = slice(-dx, n)
            out[tuple(dst)] = x[tuple(src)]
            return out
        H = [a]
        for h in range(1, k + 1):
            H.append(H[-1] & sh(a, h, 1) & sh(a, -h, 1))
        out = np.ones_like(a)
        for dy in range(-k, k + 1):
            out &= sh(H[int((k * k - dy * dy) ** 0.5)], dy, 0)
        return out

    def outline(self, a, sw):
        return a & ~self.erode(a, sw * SS)

    def grow(self, a, px):
        return ~self.erode(~a, px * SS)

    def front(self, back, fr, gap=None):
        """`fr` in front of `back`: a gap is cut out of the back around it"""
        gap = self.sw_sym + 1 if gap is None else gap
        return (back & ~self.grow(fr, gap)) | fr

    def to_alpha(self, a):
        im = Image.fromarray((a * 255).astype(np.uint8), 'L')
        return im.resize((self.n, self.n), Image.BOX)


# ---------------------------------------------------------------- the kliko, shared
def bin_masks(g):
    """The bin, filled (chosen 15 Dec 2026, option C): 85% of the grid, standing on GROUND and moved
    right, so the picture has room on the left. A thin line keeps the lid apart from the body."""
    sc = BIN_SCALE
    g.sc, g.ox, g.oy = sc, 40 * (1 - sc) + BIN_DX + 4 * (1 - sc), GROUND * (1 - sc)
    lid = g.rrect(10, 10, 70, 18, 2)
    m = g.poly(body_poly()) | lid | g.rrect(30, 3, 50, 11, 3)
    m = g.cut_line(m, [(12, 18.5), (68, 18.5)], 1)
    g.sc, g.ox, g.oy = 1.0, 0.0, 0.0
    return m


# ---------------------------------------------------------------- the waste types
# Each returns (symbol mask, True when it stands in front of the bin instead of inside it)
def sym_rest(g):          # solid bin bag: pointed knot on top, tie line and two folds cut out
    u = g.ell(26, 38, 54, 67) | g.poly([(35, 33), (45, 33), (49, 44), (31, 44)]) \
        | g.poly([(35, 34), (31, 27), (40, 32)]) | g.poly([(45, 34), (49, 27), (40, 32)])
    u = g.cut_line(u, [(33, 38), (47, 38)], 1)                              # the tie
    u = g.cut_line(u, [(33, 52), (36, 60)], 1)                              # folds
    return g.cut_line(u, [(47, 50), (44, 58)], 1), False


def sym_gft(g):           # solid eaten apple core with a leaf, the seeds cut out
    core = g.poly([(30, 38), (35, 36), (40, 38), (45, 36), (50, 38), (47, 44), (44, 49), (47, 55), (50, 60),
                   (45, 63), (40, 61), (35, 63), (30, 60), (33, 55), (36, 49), (33, 44)])
    m = core & ~(g.ell(36, 49, 38.5, 54) | g.ell(41.5, 49, 44, 54))          # seeds
    m |= g.rrect(39, 30, 41, 38)                                           # stalk
    m |= g.poly([(41, 31), (46, 27), (51, 29), (50, 33), (45, 34)])        # leaf
    return m, False


def sym_papier(g):        # a solid sheet: folded corner and three lines of text cut out
    page = g.poly([(27, 22), (43, 22), (53, 32), (53, 62), (27, 62)])
    page = g.cut_line(page, [(43, 22), (43, 32), (53, 32)], 1)              # the fold
    for y in (42, 48, 54):                                                  # text, at every size
        page = g.cut_line(page, [(32, y), (48, y)], 1)
    return page, False


def sym_pmd(g):           # solid plastic bottle with a drink carton in front, overlapping a little
    bottle = g.rrect(27, 24, 33, 29) | g.poly([(27, 29), (33, 29), (33, 34), (38, 40), (38, 64), (22, 64), (22, 40),
                                               (27, 34)])
    if g.n >= 48:
        bottle = g.cut_line(bottle, [(22, 50), (38, 50)], 1)
        bottle = g.cut_line(bottle, [(22, 56), (38, 56)], 1)
    carton = g.poly([(34, 48), (39, 41), (54, 41), (54, 64), (34, 64)])     # lower than the bottle
    carton = g.cut_line(carton, [(34, 48), (54, 48)], 1)                    # the roof
    return g.front(bottle, carton), False


def sym_glas(g):          # big bottle, wine glass in front, overlapping a little
    bottle = g.rrect(29, 24, 35, 42) | g.rrect(24, 40, 40, 66, 3)
    glass = g.poly([(36, 42), (56, 42), (55, 53), (46, 60), (37, 53)]) | g.rrect(45, 59, 47, 65) \
        | g.rrect(39, 64, 53, 66)
    return g.front(bottle, glass), False


def sym_textiel(g):       # t-shirt
    shirt = g.poly([(32, 28), (36, 26), (44, 26), (48, 28), (55, 35), (51, 41), (48, 38), (48, 60), (32, 60),
                    (32, 38), (29, 41), (25, 35)])
    return shirt & ~g.ell(35, 22, 45, 31), False


def sym_chem(g):          # one big battery with a bolt (a bulb next to it was too small to read)
    x0, y0, x1, y1 = 30, 34, 50, 66
    bat = g.rrect(x0, y0, x1, y1, 3) | g.rrect(37, y0 - 4, 43, y0)          # body and terminal
    w, h = x1 - x0, y1 - y0
    bolt = [(40 + w * .15, y0 + h * .14), (40 - w * .3, y0 + h * .56), (40 - w * .02, y0 + h * .56),
            (40 - w * .15, y0 + h * .88), (40 + w * .3, y0 + h * .42), (40 + w * .02, y0 + h * .42)]
    return bat & ~g.poly(bolt), False


def sym_kerst(g):         # christmas tree, in front
    tree = g.poly([(38, 8), (48, 24), (44, 24), (54, 40), (49, 40), (60, 58), (43, 58), (43, 72), (33, 72), (33, 58),
                   (16, 58), (27, 40), (22, 40), (32, 24), (28, 24)])
    return tree, True


def sym_grof(g):          # armchair, in front
    chair = g.rrect(22, 32, 54, 56, 6) | g.rrect(14, 44, 26, 66, 5) | g.rrect(50, 44, 62, 66, 5) \
        | g.rrect(24, 52, 52, 66, 3) | g.rrect(18, 64, 23, 72) | g.rrect(53, 64, 58, 72)
    chair = g.cut_line(chair, [(26, 50), (26, 65)], 1)
    chair = g.cut_line(chair, [(50, 50), (50, 65)], 1)
    if g.n >= 64:
        chair = g.cut_line(chair, [(34, 37), (42, 39), (34, 41), (42, 43), (34, 45)], 1)
    return chair, True


# key, preview colour (dark screen; the real tints live in wastekind.c), symbol
TYPES = [
    ('rest',    0xaab4c4, sym_rest),
    ('gft',     0x5fa86c, sym_gft),
    ('papier',  0x6f8de0, sym_papier),
    ('pmd',     0xe88a48, sym_pmd),
    ('glas',    0xe8c850, sym_glas),
    ('textiel', 0xa070d0, sym_textiel),
    ('kerst',   0x4ca860, sym_kerst),
    ('grof',    0xb87848, sym_grof),
    ('chem',    0xc0c0b8, sym_chem),
]


GROUND = 72         # the bottom of the bin: the pictures stand on the same ground
BIN_SCALE = 0.85    # the filled bin is a bit smaller than the grid
BIN_DX = 6          # the bin moves this far right when a picture stands in front of it on the left
PIC_W, PIC_H = 32, 40   # the largest box a picture in front of the bin may fill (design units)
PIC_CX = 22         # its centre, on the left


def body_poly():
    return [(16, 14), (64, 14), (58, 68), (55, 72), (25, 72), (22, 68)]


def place(fn):
    """(scale, ox, oy) for a picture: on the ground in front of the bin, on the left, as big as fits
    PIC_W x PIC_H (chosen 15 Dec 2026, like the old icons). Kerstboom and grofvuil (in_front) are
    drawn at full size over the middle of the bin and keep their own place."""
    g = Grid(80)
    sym, in_front = fn(g)
    if in_front:
        return 1.0, FRONT_DX.get(fn, 0.0), 0.0
    ys, xs = np.nonzero(sym)
    x0, x1, y1 = xs.min() / SS, (xs.max() + 1) / SS, (ys.max() + 1) / SS
    y0 = ys.min() / SS
    sc = min(PIC_W / (x1 - x0), PIC_H / (y1 - y0))
    return sc, PIC_CX - sc * (x0 + x1) / 2, GROUND - sc * y1


PLACE = {}
FRONT_DX = {sym_kerst: -7.0}    # the tree a bit to the left, so more of the bin shows on the right


def render(n):
    """-> (bin alpha per type, symbol alpha per type) at n px, as PIL images"""
    g = Grid(n)
    base = bin_masks(g)
    bins, syms = [], []
    for key, _, fn in TYPES:
        if fn not in PLACE:
            PLACE[fn] = place(fn)
        g.sc, g.ox, g.oy = PLACE[fn]
        sym, in_front = fn(g)
        bins.append(g.to_alpha(g.front(base, sym)))    # a gap in the bin around the picture
        syms.append(g.to_alpha(sym))
    return bins, syms


def crop_alpha8(im):
    """cut to the box that holds the shape: (pixels, w, h, x, y)"""
    x0, y0, x1, y1 = im.getbbox()
    a = np.asarray(im.crop((x0, y0, x1, y1)), dtype=np.uint8)
    return [int(v) for v in a.flatten()], x1 - x0, y1 - y0, x0, y0


def write_header(path):
    out = ['/* generated by gen_waste_icons.py - do not edit */', '#include "lvgl/lvgl.h"', '']
    table = {'bin': [], 'sym': []}
    xy = {'bin': [], 'sym': []}
    seen = {}                                            # identical bin layers are stored once
    for n in SIZES:
        bins, syms = render(n)
        for part, ims in (('bin', bins), ('sym', syms)):
            row, orow = [], []
            for (key, _, _), im in zip(TYPES, ims):
                px, w, h, x, y = crop_alpha8(im)
                sig = (part, n, bytes(px), w, h)
                if sig in seen:
                    row.append(seen[sig]); orow.append((x, y)); continue
                nm = f'wi_{key}_{part}_{n}'
                out.append(f'static const uint8_t {nm}_data[] = {{')
                for r in range(h):
                    out.append('    ' + ','.join(f'0x{p:02x}' for p in px[r * w:(r + 1) * w]) + ',')
                out.append('};')
                out.append(f'static const lv_img_dsc_t {nm} = {{ .header.cf = LV_IMG_CF_ALPHA_8BIT, .header.always_zero = 0, '
                           f'.header.reserved = 0, .header.w = {w}, .header.h = {h}, '
                           f'.data_size = sizeof({nm}_data), .data = {nm}_data }};')
                seen[sig] = '&' + nm
                row.append('&' + nm); orow.append((x, y))
            table[part].append(row); xy[part].append(orow)
    out.append(f'#define WI_NSIZES {len(SIZES)}')
    out.append('/* native sizes in px; wasteicon.c picks the largest one that fits */')
    out.append('static const unsigned char WI_SIZES[WI_NSIZES] = { ' + ', '.join(str(n) for n in SIZES) + ' };')
    out.append('/* [size][type]: the picture, and where it sits in the square (the pictures are cut to their shapes) */')
    for part in ('bin', 'sym'):
        P = part.upper()
        out.append(f'static const lv_img_dsc_t * const WI_{P}[WI_NSIZES][{len(TYPES)}] = {{')
        out.extend('    { ' + ', '.join(r) + ' },' for r in table[part])
        out.append('};')
        out.append(f'static const signed char WI_{P}_XY[WI_NSIZES][{len(TYPES)}][2] = {{')
        out.extend('    { ' + ', '.join('{%d,%d}' % p for p in r) + ' },' for r in xy[part])
        out.append('};')
    open(path, 'w').write('\n'.join(out) + '\n')


def preview(path):
    """a sheet on a dark screen: the light grey bin with the picture in its colour (B; A = all one colour).
    Per option: 80 px at 2x, 40 px at 4x (nearest, so the pixel edges show), and 48 / 40 at 1x."""
    pad = 10
    cw = 170
    W = len(TYPES) * (cw + pad) + pad
    sh = Image.new('RGB', (W, 2 * (160 + 160 + 48 + 4 * pad) + pad), (0, 0, 0))
    y = pad
    rgb = lambda c: ((c >> 16) & 255, (c >> 8) & 255, c & 255)
    for opt in 'B':                                  # chosen: a light grey bin, the picture in colour
        for n, z in ((80, 2), (40, 4), (48, 1)):
            bins, syms = render(n)
            for i, (key, col, fn) in enumerate(TYPES):
                im = Image.new('RGB', (n, n), (0, 0, 0))
                im.paste(Image.new('RGB', (n, n), rgb(col) if opt == 'A' else (0x5b, 0x63, 0x6d)), (0, 0), bins[i])
                im.paste(Image.new('RGB', (n, n), rgb(col)), (0, 0), syms[i])
                if z > 1:
                    im = im.resize((n * z, n * z), Image.NEAREST)
                sh.paste(im, (pad + i * (cw + pad), y))
            y += n * z + pad
    sh.crop((0, 0, W, y)).save(path)


if __name__ == '__main__':
    here = os.path.dirname(os.path.abspath(__file__))
    if '--preview' in sys.argv:
        preview(sys.argv[sys.argv.index('--preview') + 1])
    write_header(os.path.join(here, 'wasteicon_data.h'))
    print('wrote wasteicon_data.h')
