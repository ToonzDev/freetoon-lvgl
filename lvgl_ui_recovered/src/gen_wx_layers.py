#!/usr/bin/env python3
"""
Weather icon layers, drawn like vector art: every shape is drawn 8x too big and scaled
down, so the edges are smooth and the icons stay crisp at 40 and 80 px.

An icon is up to three alpha-8 layers that wxicon.c stacks and tints (cloud white / grey /
blue, sun yellow, ...). Where a sun, moon or bolt overlaps a cloud, the layer underneath is
cut away with a small gap, so the two never blend into one blob and nothing needs z-order.
wxl_data.h also gets flat 24 px single-colour icons for the settings tiles.

  gen_wx_layers.py                 -> writes wxl_data.h (next to this script)
  gen_wx_layers.py --preview X.png -> also writes a PNG sheet of all icons (dark and light)
                                      (--zoom: the sheet at twice the size; --no-header:
                                      only the sheet, wxl_data.h is left alone)
"""
import math, os, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

SS = 8                      # supersampling

# ---------------------------------------------------------------- shapes (80 x 80 design grid)
def new(size):
    return Image.new('L', (size * SS, size * SS), 0)


def u(size):
    return size * SS / 80.0


def draw_cloud(d, k, cx, cy, size, fill=255):
    """cloud, design centre (40, 37.5) mapped to (cx, cy), scaled by k"""
    s = u(size)
    def P(x, y): return ((cx + (x - 40) * k) * s, (cy + (y - 37.5) * k) * s)
    def circ(x, y, r):
        a = P(x - r, y - r); b = P(x + r, y + r)
        d.ellipse([a[0], a[1], b[0], b[1]], fill=fill)
    a = P(12, 38); b = P(68, 60)
    d.rounded_rectangle([a[0], a[1], b[0], b[1]], radius=11 * k * s, fill=fill)
    circ(26, 40, 13); circ(42, 32, 17); circ(58, 41, 12)


def draw_sun(d, cx, cy, r, ray0, ray1, rw, size, rays=8, fill=255, rot=0.0):
    """rot: the rays turned by this many degrees (the sun turns in wxicon.c)"""
    s = u(size)
    d.ellipse([(cx - r) * s, (cy - r) * s, (cx + r) * s, (cy + r) * s], fill=fill)
    for i in range(rays):
        a = i * 2 * math.pi / rays + math.radians(rot)
        x0, y0 = cx + math.cos(a) * ray0, cy + math.sin(a) * ray0
        x1, y1 = cx + math.cos(a) * ray1, cy + math.sin(a) * ray1
        d.line([x0 * s, y0 * s, x1 * s, y1 * s], fill=fill, width=int(rw * s))
        for (x, y) in ((x0, y0), (x1, y1)):                       # round caps
            d.ellipse([(x - rw / 2) * s, (y - rw / 2) * s, (x + rw / 2) * s, (y + rw / 2) * s], fill=fill)


def draw_drop(d, x, y0, r, size, fill=255):
    """teardrop: pointed top at y0, round bottom of radius r"""
    s = u(size)
    cy = y0 + r * 2.4
    d.ellipse([(x - r) * s, (cy - r) * s, (x + r) * s, (cy + r) * s], fill=fill)
    d.polygon([(x * s, y0 * s), ((x - r * 0.92) * s, (cy - r * 0.45) * s), ((x + r * 0.92) * s, (cy - r * 0.45) * s)], fill=fill)


def draw_flake(d, cx, cy, r, w, size, fill=255):
    s = u(size)
    for i in range(3):
        a = i * math.pi / 3
        x0, y0 = cx - math.cos(a) * r, cy - math.sin(a) * r
        x1, y1 = cx + math.cos(a) * r, cy + math.sin(a) * r
        d.line([x0 * s, y0 * s, x1 * s, y1 * s], fill=fill, width=int(w * s))
    d.ellipse([(cx - w * 0.9) * s, (cy - w * 0.9) * s, (cx + w * 0.9) * s, (cy + w * 0.9) * s], fill=fill)
    for i in range(6):                                           # round tips
        a = i * math.pi / 3
        x, y = cx + math.cos(a) * r, cy + math.sin(a) * r
        d.ellipse([(x - w / 2) * s, (y - w / 2) * s, (x + w / 2) * s, (y + w / 2) * s], fill=fill)


def dilate(img, units, size):
    r = int(round(units * u(size)))
    if r <= 0: return img
    return img.filter(ImageFilter.MaxFilter(2 * r + 1))


def subtract(a, b):
    return Image.fromarray(np.clip(np.asarray(a, dtype=np.int16) - np.asarray(b, dtype=np.int16), 0, 255).astype(np.uint8))


def done(img, size):
    return list(np.asarray(img.resize((size, size), Image.LANCZOS), dtype=np.uint8).flatten())


# ---------------------------------------------------------------- the layers
BOLT = [(47, 44), (31, 65), (40, 65), (34, 78), (56, 55), (46, 55), (53, 44)]
PC_CLOUD = (0.80, 47, 45.5)         # k, cx, cy of the cloud in the partly cloudy icons: its bottom (y 63.5) is the bottom of the plain cloud too
SUN_TURN = 11.25                    # degrees the sun turns per animation frame (8 rays: 4 frames make 45 degrees = a full loop)


def cloud_pc(size):
    im = new(size); draw_cloud(ImageDraw.Draw(im), PC_CLOUD[0], PC_CLOUD[1], PC_CLOUD[2], size); return im


def l_sun(size):
    im = new(size); draw_sun(ImageDraw.Draw(im), 40, 40, 14, 21, 29, 4.2, size); return im


def l_sun_pc(size, k=0):
    """the sun behind the cloud, its rays turned k animation steps; it turns on the same spot, so each
    step is its own picture (the cut-away around the cloud must not turn with it)"""
    im = new(size); draw_sun(ImageDraw.Draw(im), 27, 27, 10.5, 15.5, 22, 3.6, size, rot=k * SUN_TURN)
    return subtract(im, dilate(cloud_pc(size), 2.6, size))


def moon_shape(size, cx, cy, r, f):
    """lit part of the moon, f = 0..1 (0 new, .25 first quarter, .5 full, .75 last quarter)"""
    n = size * SS
    y, x = np.mgrid[0:n, 0:n].astype(np.float32)
    s = u(size)
    X = (x / s - cx) / r; Y = (y / s - cy) / r
    disc = X * X + Y * Y <= 1.0
    w = np.sqrt(np.clip(1 - Y * Y, 0, 1))
    if f <= 0.5:
        xt = math.cos(2 * math.pi * f) * w
        lit = X > xt
    else:
        xt = math.cos(2 * math.pi * (1 - f)) * w
        lit = X < -xt
    return Image.fromarray(((disc & lit) * 255).astype(np.uint8))


def l_moon(size, f):
    if f == 0:                                                   # new moon: a thin ring
        im = new(size); d = ImageDraw.Draw(im); s = u(size)
        d.ellipse([(40 - 22) * s, (40 - 22) * s, (40 + 22) * s, (40 + 22) * s], fill=255)
        d.ellipse([(40 - 19.5) * s, (40 - 19.5) * s, (40 + 19.5) * s, (40 + 19.5) * s], fill=0)
        return im
    return moon_shape(size, 40, 40, 22, f)


def l_moon_pc(size):
    im = new(size); d = ImageDraw.Draw(im); s = u(size)
    cx, cy, r = 28, 28, 15
    d.ellipse([(cx - r) * s, (cy - r) * s, (cx + r) * s, (cy + r) * s], fill=255)
    cut = new(size); dc = ImageDraw.Draw(cut)
    r2 = 12.5; cx2, cy2 = cx + 7.5, cy - 4.5
    dc.ellipse([(cx2 - r2) * s, (cy2 - r2) * s, (cx2 + r2) * s, (cy2 + r2) * s], fill=255)
    im = subtract(im, cut)
    return subtract(im, dilate(cloud_pc(size), 2.6, size))


def l_cloud_single(size):
    im = new(size); draw_cloud(ImageDraw.Draw(im), 1.0, 40, 41, size); return im


def l_cloud(size):
    """two clouds stacked: a smaller one behind, up and to the right, cut away round the front one.
    The front cloud's bottom (y 63.5) is the bottom of the partly cloudy cloud too."""
    front = new(size); draw_cloud(ImageDraw.Draw(front), 0.9, 34, 43.25, size)
    back = new(size); draw_cloud(ImageDraw.Draw(back), 0.8, 53, 33, size)
    back = subtract(back, dilate(front, 2.4, size))
    return Image.fromarray(np.maximum(np.asarray(front), np.asarray(back)))


def l_cloud_pc(size):
    return cloud_pc(size)


def l_cloud_r(size):
    im = new(size); draw_cloud(ImageDraw.Draw(im), 1.0, 40, 31, size); return im


# Falling rain and snow: rows of drops RAIN_P / SNOW_P units apart. The layer is drawn UNDER the cloud, so
# the first row (y 32) is hidden behind it; the second row (y 58 / 63) hangs under the cloud at rest.
# wxicon.c slides the layer down by a fifth of a row per frame inside a box that is cut off at the bottom of
# the icon: the lowest drops fall out of sight, the next row comes out of the cloud, and after five steps
# the picture is the same as at rest again.
RAIN_P = 26
SNOW_P = 32


def rows(y_first, period, y_end=90):
    y = y_first
    while y < y_end:
        yield y
        y += period


def l_drops_l(size):
    im = new(size); d = ImageDraw.Draw(im)
    for x, y0 in ((27, 32), (40, 37), (53, 32)):
        for y in rows(y0, RAIN_P): draw_drop(d, x, y, 3.3, size)
    return im


def l_drops_h(size):
    im = new(size); d = ImageDraw.Draw(im)
    for x, y0 in ((21, 32), (31, 37), (41, 32), (51, 37), (61, 32)):
        for y in rows(y0, RAIN_P): draw_drop(d, x, y, 3.3, size)
    return im


def l_bolt(size):
    im = new(size); s = u(size)
    ImageDraw.Draw(im).polygon([(x * s, y * s) for x, y in BOLT], fill=255)
    return im.filter(ImageFilter.GaussianBlur(0.35 * s))        # softens the sharp corners a bit


def l_cloud_t(size):
    im = new(size); draw_cloud(ImageDraw.Draw(im), 1.0, 40, 30, size)
    bolt = new(size); s = u(size)
    ImageDraw.Draw(bolt).polygon([(x * s, y * s) for x, y in BOLT], fill=255)
    return subtract(im, dilate(bolt, 2.4, size))


def l_flakes(size):
    im = new(size); d = ImageDraw.Draw(im)
    for x, y0 in ((25, 31.5), (40, 37), (55, 31.5)):
        for y in rows(y0, SNOW_P): draw_flake(d, x, y, 6.2, 2.5, size)
    return im


FOG_LINES = ((20, 14, 62), (32, 20, 68), (44, 12, 58), (56, 18, 66))      # y, x0, x1 in design units


def l_fog(size):
    im = new(size); d = ImageDraw.Draw(im); s = u(size)
    for y, x0, x1 in FOG_LINES:
        d.rounded_rectangle([x0 * s, (y - 2.6) * s, x1 * s, (y + 2.6) * s], radius=2.6 * s, fill=255)
    return im


def fog_line(size, i):
    """one mist line as its own picture, size wide and size / 6 high (even), so the lines can move one by one"""
    h = size // 12 * 2
    y, x0, x1 = FOG_LINES[i]; s = u(size)
    im = Image.new('L', (size * SS, h * SS), 0)
    ImageDraw.Draw(im).rounded_rectangle([x0 * s, h * SS / 2 - 2.6 * s, x1 * s, h * SS / 2 + 2.6 * s], radius=2.6 * s, fill=255)
    return im


MOON_NAMES = ['moon_new', 'moon_wax_cres', 'moon_first_q', 'moon_wax_gib', 'moon_full', 'moon_wan_gib', 'moon_last_q', 'moon_wan_cres']
MOON_F = [0, 0.125, 0.25, 0.375, 0.5, 0.625, 0.75, 0.875]
LAYERS = [(n, (lambda size, f=f: l_moon(size, f))) for n, f in zip(MOON_NAMES, MOON_F)] + [
    ('sun', l_sun), ('cloud', l_cloud), ('cloud_pc', l_cloud_pc), ('sun_pc', l_sun_pc), ('moon_pc', l_moon_pc),
    ('cloud_r', l_cloud_r), ('drops_l', l_drops_l), ('drops_h', l_drops_h), ('cloud_t', l_cloud_t),
    ('bolt', l_bolt), ('flakes', l_flakes)] + [
    (f'sun_pc{k}', (lambda size, k=k: l_sun_pc(size, k))) for k in (1, 2, 3)]     # the sun turned 1..3 steps
FLAT = {'sun': l_sun, 'cloud': l_cloud_single}

# (name, [(layer, dark rgb, light rgb) back/main/front])  - mirrored in wxicon.c, used for the preview only
KINDS = [
    ('sun',        [('sun', 0xffd24a, 0xf59e0b)]),
    ('moon',       [('moon_full', 0xf3e6b0, 0xc9a227)]),
    ('cloud',      [('cloud', 0xdfe6ef, 0x7b8ba3)]),
    ('partly day', [('sun_pc', 0xffd24a, 0xf59e0b), ('cloud_pc', 0xf4f7fb, 0x8d9bb3)]),
    ('partly night', [('moon_pc', 0xf3e6b0, 0xc9a227), ('cloud_pc', 0xf4f7fb, 0x8d9bb3)]),
    ('light rain', [('cloud_r', 0xc9d4e3, 0x7b8ba3), ('drops_l', 0x6aa8ff, 0x3b82f6)]),
    ('heavy rain', [('cloud_r', 0x93a5bd, 0x64748b), ('drops_h', 0x3a78d6, 0x2563eb)]),
    ('thunder',    [('cloud_t', 0x8795a8, 0x64748b), ('bolt', 0xffc22e, 0xf59e0b)]),
    ('snow',       [('cloud_r', 0x9fb0c4, 0x8392a8), ('flakes', 0xffffff, 0xa9bbd0)]),
    ('fog',        [('fog', 0x9aa6b3, 0x8a96a6)]),
]


def write_header(path):
    out = ['/* generated by gen_wx_layers.py - do not edit */', '#include "lvgl/lvgl.h"', '']
    names = [n for n, _ in LAYERS]
    def emit(nm, im, w, h):
        px = list(np.asarray(im.resize((w, h), Image.LANCZOS), dtype=np.uint8).flatten())
        out.append(f'static const uint8_t {nm}_data[] = {{')
        for y in range(h):
            out.append('    ' + ','.join(f'0x{p:02x}' for p in px[y * w:(y + 1) * w]) + ',')
        out.append('};')
        out.append(f'static const lv_img_dsc_t {nm} = {{ .header.cf = LV_IMG_CF_ALPHA_8BIT, .header.always_zero = 0, .header.reserved = 0, '
                   f'.header.w = {w}, .header.h = {h}, .data_size = sizeof({nm}_data), .data = {nm}_data }};')
    for size, suf in ((46, ''), (92, '_lg')):      # canvas 15 % bigger than the 40 / 80 px the icon is shown at: the shapes then fill it better
        for n, fn in LAYERS:
            emit(f'wxl_{n}{suf}', fn(size), size, size)
        for i in range(len(FOG_LINES)):
            emit(f'wxl_fog{i}{suf}', fog_line(size, i), size, size // 12 * 2)
    out.append('enum { ' + ', '.join('WL_' + n.upper() for n in names) + ', WL_COUNT };')
    out.append('static const lv_img_dsc_t * const WXL_S[WL_COUNT] = { ' + ', '.join('&wxl_' + n for n in names) + ' };')
    out.append('static const lv_img_dsc_t * const WXL_L[WL_COUNT] = { ' + ', '.join('&wxl_' + n + '_lg' for n in names) + ' };')
    # the four mist lines, each its own picture (size x size / 6): WXL_FOG_S[i], WXL_FOG_L[i]
    n_fog = len(FOG_LINES)
    out.append(f'#define WXL_FOG_N {n_fog}')
    out.append(f'static const lv_img_dsc_t * const WXL_FOG_S[WXL_FOG_N] = {{ ' + ', '.join(f'&wxl_fog{i}' for i in range(n_fog)) + ' };')
    out.append(f'static const lv_img_dsc_t * const WXL_FOG_L[WXL_FOG_N] = {{ ' + ', '.join(f'&wxl_fog{i}_lg' for i in range(n_fog)) + ' };')
    out.append('/* y of each mist line, in 1/80 of the 80 design units (the icon centre is 40) */')
    out.append('static const int WXL_FOG_Y[WXL_FOG_N] = { ' + ', '.join(str(y) for y, _, _ in FOG_LINES) + ' };')
    # flat single-colour icons for the settings tiles: the shape cropped to its box, 24 px
    for n in ('sun', 'cloud'):
        big = FLAT[n](92)
        l, t, r, b = big.getbbox()
        side = max(r - l, b - t) + 2 * SS
        cx, cy = (l + r) // 2, (t + b) // 2
        sq = big.crop((cx - side // 2, cy - side // 2, cx + side // 2, cy + side // 2))
        px = list(np.asarray(sq.resize((24, 24), Image.LANCZOS), dtype=np.uint8).flatten())
        nm = f'wxl_flat_{n}'
        out.append(f'static const uint8_t {nm}_data[] = {{')
        for y in range(24):
            out.append('    ' + ','.join(f'0x{p:02x}' for p in px[y * 24:(y + 1) * 24]) + ',')
        out.append('};')
        out.append(f'static const lv_img_dsc_t {nm} = {{ .header.cf = LV_IMG_CF_ALPHA_8BIT, .header.always_zero = 0, .header.reserved = 0, '
                   f'.header.w = 24, .header.h = 24, .data_size = sizeof({nm}_data), .data = {nm}_data }};')
    open(path, 'w').write('\n'.join(out) + '\n')


def preview(path):
    lay = {n: fn for n, fn in LAYERS}
    lay['fog'] = l_fog              # drawn as one picture here; wxicon.c moves the four lines one by one
    cols = len(KINDS)
    cell = 100
    W, H = cols * cell + 10, 4 * cell + 20
    S = Image.new('RGB', (W, H), (0, 0, 0))
    for mode, bg, y0 in ((0, (14, 22, 38), 0), (1, (255, 255, 255), 2 * cell + 10)):
        S.paste(bg, (0, y0, W, y0 + 2 * cell + 10))
        for i, (name, parts) in enumerate(KINDS):
            for size, yy in ((80, 6), (40, 90)):
                im = Image.new('RGB', (size, size), bg)
                for (ln, dk, lt) in parts:
                    a = Image.fromarray(np.array(done(lay[ln](size), size), dtype=np.uint8).reshape(size, size))
                    col = dk if mode == 0 else lt
                    im.paste(Image.new('RGB', (size, size), ((col >> 16) & 255, (col >> 8) & 255, col & 255)), (0, 0), a)
                S.paste(im, (5 + i * cell + (cell - size) // 2, y0 + yy))
    S = S.resize((W * 2, H * 2), Image.NEAREST) if '--zoom' in sys.argv else S
    S.save(path)


if __name__ == '__main__':
    here = os.path.dirname(os.path.abspath(__file__))
    if '--preview' in sys.argv:
        preview(sys.argv[sys.argv.index('--preview') + 1])
    if '--no-header' not in sys.argv:
        write_header(os.path.join(here, 'wxl_data.h'))
        print('wrote wxl_data.h')
