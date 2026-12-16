#!/usr/bin/env python3
"""
Generates two C headers:
  icon_flame.h  — 32x40 alpha-8bit, flame teardrop shape (recolor at runtime)
  icon_faucet_drop.h — 40x40 alpha-8bit two-layer (faucet body + red drop) as a
    single recolorable bitmap. Because we want TWO colors (silver body +
    red drop), this file actually emits TWO bitmaps:
      icon_faucet (the faucet body alpha)
      icon_drop   (the drop alpha)
    They will be drawn as two stacked lv_img with different recolor.

Run:
    python3 gen_icons.py
"""
# The docstring above is from the first version. What the script writes now
# (to the current directory):
#   icon_flame.h, icon_flame_1..4.h       — 32x40 alpha-8bit flame + flicker frames
#   icon_faucet.h                         — 32x28 alpha-8bit tap with a falling drop
#   icon_drop.h                           — 20x28 alpha-8bit water drop
#   icon_radiator.h, icon_radiator_1..4.h — 32x28 alpha-8bit flame + radiator
#   icon_fan.h                            — 80x80 BGRA (cyan baked in, rotates)
#   icon_wind_arrow.h                     — 32x32 BGRA (white, rotates)
# The alpha-8bit ones are recoloured at runtime. The waste icons are made by
# gen_waste_icons.py; the news/milk/leaf shapes below are no longer emitted.

import math

W_FLAME, H_FLAME = 32, 40
W_FAUC, H_FAUC = 40, 40

def write_alpha8(name, arr, w, h, fout):
    """Emit a C header for an alpha-8bit lv_img_dsc_t."""
    data = bytearray(len(arr))
    for i, v in enumerate(arr):
        data[i] = max(0, min(255, int(v)))
    fout.write(f"/* {name}: {w}x{h} alpha-8bit, generated, do not edit */\n")
    fout.write(f"#include \"lvgl/lvgl.h\"\n\n")
    fout.write(f"static const uint8_t {name}_data[] = {{\n")
    for y in range(h):
        row = data[y*w:(y+1)*w]
        fout.write("    " + ", ".join(f"0x{b:02x}" for b in row) + ",\n")
    fout.write("};\n\n")
    fout.write(f"const lv_img_dsc_t {name} = {{\n")
    fout.write(f"    .header.cf = LV_IMG_CF_ALPHA_8BIT,\n")
    fout.write(f"    .header.always_zero = 0,\n")
    fout.write(f"    .header.reserved = 0,\n")
    fout.write(f"    .header.w = {w},\n")
    fout.write(f"    .header.h = {h},\n")
    fout.write(f"    .data_size = sizeof({name}_data),\n")
    fout.write(f"    .data = {name}_data,\n")
    fout.write("};\n")

# --- FLAME shape ---
# Teardrop pointing up. Half-width at row y (0=top, H_FLAME-1=bottom):
#   widens from 0 to ~W_FLAME/2 across the upper 70%, then rounds back in.
# Flicker frames for the round thermostat's flame (flame_anim.c), like the
# radiator's below: (tip drop in px, width factor, tip lean in px). Frame 0 is
# the still flame. The lean moves the tip most and leaves the base in place.
_FLAME_FRAMES = {
    0: (0.0, 1.00,  0.0),
    1: (0.0, 0.90,  0.0),     # tall and slim
    2: (4.0, 1.04,  0.0),     # low and full
    3: (1.5, 0.96,  3.0),     # leaning right
    4: (1.5, 0.96, -3.0),     # leaning left
}
def flame_alpha(x, y, frame=0):
    drop, wf, lean = _FLAME_FRAMES[frame]
    # vertical normalized position 0..1 from the (lowered) tip to the bottom
    t = (y - drop) / (H_FLAME - 1 - drop)
    if t < 0: return 0
    cx = W_FLAME / 2.0 - 0.5 + lean * (1.0 - t) ** 2
    # Clean symmetric flame teardrop: a sharp point at the top, swelling to
    # a rounded belly around t=0.7, then tucking back in at the base. No
    # flicker "wiggle" (it just made the 32px render look lumpy/asymmetric).
    maxhalf = (W_FLAME / 2.0 - 1.5) * wf
    if t < 0.7:
        # upper body — smooth widening from the tip (slightly more than a
        # straight line so the point reads as a flame, not a triangle)
        half = maxhalf * math.pow(t / 0.7, 0.8)
    else:
        # lower body — round the belly back in toward a flat-ish base
        r = (t - 0.7) / 0.3            # 0 at belly, 1 at base
        half = maxhalf * math.sqrt(max(0.0, 1.0 - 0.55 * r * r))
    d = abs(x - cx) - half
    # Anti-aliased edge: alpha falls linearly from 255 (d<=-1) to 0 (d>=1)
    if d <= -1:    return 255
    if d >=  1:    return 0
    return int((1 - d) * 0.5 * 255)

# Status icons (radiator 32x28, faucet 32x28, drop 20x28) share one height,
# 28 px, so they line up in the thermostat's status row. 4x4 supersampled.
def _ss(fn, x, y):
    n = 0
    for sy in range(4):
        for sx in range(4):
            if fn(x + (sx + 0.5) / 4.0, y + (sy + 0.5) / 4.0): n += 1
    return n * 255 // 16

def _rrect(px, py, x0, y0, x1, y1, r):
    """Inside the rounded rectangle [x0,x1] x [y0,y1] with corner radius r."""
    if not (x0 <= px <= x1 and y0 <= py <= y1): return False
    cx = min(max(px, x0 + r), x1 - r)
    cy = min(max(py, y0 + r), y1 - r)
    return (px - cx) ** 2 + (py - cy) ** 2 <= r * r

def _teardrop(px, py, cx, top, r):
    """Point at (cx, top), round bottom: circle of radius r whose lowest point is
    3.0 r below the tip (two tangent lines from the tip to the circle)."""
    cy = top + 2.0 * r
    if (px - cx) ** 2 + (py - cy) ** 2 <= r * r: return True
    d = cy - top
    L = math.sqrt(d * d - r * r)
    ty = top + L * L / d                        # height of the tangent points
    if top <= py <= ty:
        return abs(px - cx) <= (py - top) * r / L
    return False

# --- FAUCET (hot water running): side view, handle on top, spout to the
# right, a drop falling from it. 32x28.
W_FAUC, H_FAUC = 32, 28
def _faucet_on(px, py):
    if _rrect(px, py, 5.0, 0.5, 19.0, 4.0, 1.7): return True          # handle
    if 10.5 <= px <= 13.5 and 3.5 <= py <= 8.5: return True           # stem
    if _rrect(px, py, 1.0, 8.0, 26.0, 15.0, 3.0): return True         # body
    if 20.0 <= px <= 26.0 and 11.0 <= py <= 19.0: return True         # spout down
    if _rrect(px, py, 19.0, 17.5, 27.0, 20.0, 1.0): return True       # spout lip
    return _teardrop(px, py, 23.0, 21.5, 2.2)                         # the drop
def faucet_alpha(x, y):
    return _ss(_faucet_on, x, y)

# --- DROP (water flow, blue on the dim/home screens): 20x28
W_DROP, H_DROP = 20, 28
def drop_alpha(x, y):
    return _ss(lambda px, py: _teardrop(px, py, 10.0, 0.6, 8.8), x, y)

def gen(name, w, h, fn, outfile):
    arr = [fn(x, y) for y in range(h) for x in range(w)]
    with open(outfile, "w") as f:
        write_alpha8(name, arr, w, h, f)

gen("icon_flame",  W_FLAME, H_FLAME, flame_alpha,  "icon_flame.h")
for _k in (1, 2, 3, 4):
    gen(f"icon_flame_{_k}", W_FLAME, H_FLAME, lambda x, y, k=_k: flame_alpha(x, y, k), f"icon_flame_{_k}.h")
gen("icon_faucet", W_FAUC,  H_FAUC,  faucet_alpha, "icon_faucet.h")
gen("icon_drop",   W_DROP,  H_DROP,  drop_alpha,   "icon_drop.h")

# Flame left of the radiator: a zigzag outline (three tongues of different
# height, the highest a little right of the middle) over a round-shouldered
# base, in the 11 x 25 px area x 0..11, y 1..26.
_FLAME_PX = [(6, 1), (7.5, 6), (9.5, 4), (9.5, 10), (11, 9), (11, 20), (8.5, 26), (2.5, 26),
             (0, 20), (0, 11), (1.5, 13), (2, 7), (4, 9)]

def _inside(poly, px, py):
    n, c = len(poly), False
    for i in range(n):
        (x1, y1), (x2, y2) = poly[i], poly[(i + 1) % n]
        if (y1 > py) != (y2 > py) and px < x1 + (py - y1) * (x2 - x1) / (y2 - y1):
            c = not c
    return c

def _flame_on(px, py):
    return _inside(_FLAME_PX, px, py)

# Flicker: the same flame with the four tips (polygon points 0, 2, 4, 11) moved
# a little. Frame 0 is the still flame above. The screens play 0-1-2-1.
_FLAME_TIPS = {
    0: {},                                                   # the still flame
    # 1: centre tongue tall, side tongues low
    1: {0: (6, 1), 1: (7, 9), 2: (10, 8), 3: (9.5, 12.5), 4: (11, 12), 11: (2, 10), 12: (4, 12.5)},
    # 2: side tongues tall, centre low
    2: {0: (6, 7), 1: (7.5, 10), 2: (9.5, 1.5), 3: (9.5, 8), 4: (11, 4), 11: (2, 2.5), 12: (4, 8.5)},
    # 3: leaning right
    3: {0: (9, 1.5), 1: (8, 7), 2: (10.5, 4), 3: (10, 10), 4: (11, 8), 11: (3.5, 5), 12: (4.5, 9.5)},
    # 4: leaning left
    4: {0: (3, 1.5), 1: (6, 7), 2: (8, 7.5), 3: (9, 11), 4: (11, 12), 11: (0.8, 3), 12: (3, 8)},
}
def _flame_poly_frame(k):
    p = list(_FLAME_PX)
    for i, xy in _FLAME_TIPS[k].items():
        p[i] = xy
    return p

# --- RADIATOR + FLAME (compact 32x28) — Toon-style CH-heating glyph.
# Layout (column ranges in image-space):
#   x  0..11   : small upright flame
#   x 12..31   : 5 vertical radiator fins with top + bottom caps
W_RAD, H_RAD = 32, 28
def radiator_alpha(x, y, frame=0):
    # Flame on the left (x 0..11, nearly the full height): a round base, a
    # tip that leans to the right and a second, smaller tongue on the left,
    # so it reads as a flame and not as a drop. 4x4 supersampled.
    if 0 <= x <= 11:
        poly = _flame_poly_frame(frame)
        return _ss(lambda px, py: _inside(poly, px, py), x, y)
    # Radiator on the right
    R_X0, R_X1 = 12, 31           # body extent
    R_Y0, R_Y1 = 4, 25            # body extent
    if R_X0 <= x <= R_X1 and R_Y0 <= y <= R_Y1:
        # Top + bottom horizontal caps (2 px thick)
        if R_Y0 <= y <= R_Y0 + 1 or R_Y1 - 1 <= y <= R_Y1:
            return 255
        # 5 fins, each 3 px wide, starting at x 13, 17, 21, 25, 29 (col % 4 in 0..2;
        # x 12 gives -1 % 4 = 3 in Python, a gap)
        col = x - 13
        if col % 4 == 0 or col % 4 == 1 or col % 4 == 2:
            return 255
    return 0
gen("icon_radiator", W_RAD, H_RAD, radiator_alpha, "icon_radiator.h")
gen("icon_radiator_1", W_RAD, H_RAD, lambda x, y: radiator_alpha(x, y, 1), "icon_radiator_1.h")
gen("icon_radiator_2", W_RAD, H_RAD, lambda x, y: radiator_alpha(x, y, 2), "icon_radiator_2.h")
gen("icon_radiator_3", W_RAD, H_RAD, lambda x, y: radiator_alpha(x, y, 3), "icon_radiator_3.h")
gen("icon_radiator_4", W_RAD, H_RAD, lambda x, y: radiator_alpha(x, y, 4), "icon_radiator_4.h")
# (icon_fan moved to BGRA emit below — alpha-8 fan + rotation = LVGL 8.3 bug)

# --- FAN (3-blade) — used by the Vent tile, rotated via lv_img_set_angle.
# Square so rotation has no clipping. 80x80 alpha-8.
W_FAN, H_FAN = 80, 80
def fan_alpha(x, y):
    cx = W_FAN / 2.0 - 0.5
    cy = H_FAN / 2.0 - 0.5
    dx = x - cx; dy = y - cy
    r = math.sqrt(dx*dx + dy*dy)
    # outer ring (rim)
    R_OUT = W_FAN / 2.0 - 2.0
    R_IN  = R_OUT - 3.0
    # central hub
    R_HUB = 6.0
    if r <= R_HUB:    return 255
    if R_IN <= r <= R_OUT:
        # rim: anti-alias outer edge
        if r > R_OUT - 1.0:  return int((R_OUT - r) * 255)
        if r < R_IN + 1.0:   return int((r - R_IN) * 255)
        return 255
    if r >= R_OUT: return 0
    # blades: 3 curved blades spaced 120° apart.
    ang = math.atan2(dy, dx) + math.pi   # 0..2pi
    blade = (ang / (2*math.pi/3)) % 1.0   # 0..1 within a 120° wedge
    # blade body is the inner 0..0.55 of each wedge (after a slight curve)
    # curvature: shift wedge boundary by (r/R_OUT)*0.18 → swept-back look
    bcurve = blade - (r / R_OUT) * 0.18
    if bcurve < 0:    bcurve += 1.0
    if bcurve < 0.55:
        # blade thickness — full at mid-radius, taper toward hub and rim
        t = (r - R_HUB) / (R_IN - R_HUB)     # 0 at hub, 1 at rim
        # bell curve in t (peaks in the middle); flatten the top so most
        # of the blade is at full alpha
        thick = math.sin(t * math.pi)
        if thick > 0.25:
            # boost to near-opaque; keep edges a bit softer for AA
            return min(255, int(255 * (0.55 + thick * 0.65)))
    return 0

# ----- TRUE_COLOR_ALPHA emitter -----
# Each pixel is 4 bytes in LVGL's BGRA8888 layout (LV_COLOR_DEPTH=32).
# This format rotates cleanly via lv_img_set_angle; ALPHA_8BIT doesn't.
def write_bgra(name, pixels, w, h, fout):
    """`pixels` is a list of (b, g, r, a) tuples (w*h items)."""
    fout.write(f"/* {name}: {w}x{h} BGRA8888 (TRUE_COLOR_ALPHA), generated */\n")
    fout.write(f"#include \"lvgl/lvgl.h\"\n\n")
    fout.write(f"static const uint8_t {name}_data[] = {{\n")
    for y in range(h):
        line = "    "
        for x in range(w):
            b, g, r, a = pixels[y*w + x]
            line += f"0x{b:02x},0x{g:02x},0x{r:02x},0x{a:02x},"
        fout.write(line + "\n")
    fout.write("};\n\n")
    fout.write(f"const lv_img_dsc_t {name} = {{\n")
    fout.write(f"    .header.cf = LV_IMG_CF_TRUE_COLOR_ALPHA,\n")
    fout.write(f"    .header.always_zero = 0,\n")
    fout.write(f"    .header.reserved = 0,\n")
    fout.write(f"    .header.w = {w},\n")
    fout.write(f"    .header.h = {h},\n")
    fout.write(f"    .data_size = sizeof({name}_data),\n")
    fout.write(f"    .data = {name}_data,\n")
    fout.write("};\n")

def gen_bgra(name, w, h, alpha_fn, rgb, outfile):
    """Bake a fixed color into a TRUE_COLOR_ALPHA image driven by alpha_fn."""
    r, g, b = rgb
    pix = []
    for y in range(h):
        for x in range(w):
            a = alpha_fn(x, y)
            pix.append((b, g, r, a) if a > 0 else (0, 0, 0, 0))
    with open(outfile, "w") as f:
        write_bgra(name, pix, w, h, f)

# Bake the fan in cyan so rotation works without runtime recolor.
gen_bgra("icon_fan", W_FAN, H_FAN, fan_alpha, (0x66, 0xdd, 0xff), "icon_fan.h")
print("Wrote icon_flame.h, icon_faucet.h, icon_drop.h, icon_fan.h (BGRA)")

# ----- per-waste-type icons (alpha-8, recolored at runtime) -----
# Not emitted any more (nothing below calls gen() on them): the waste icons
# now come from gen_waste_icons.py. Kept for reference.
# All waste icons are normalized to 40x40 with visual bounds x in [8, 32]
# so they line up pixel-perfect in the waste tile column.
W_NEWS, H_NEWS = 40, 40
def news_alpha(x, y):
    on_outline = ((x in (8, 32) and 5 <= y <= 36) or (y in (5, 36) and 8 <= x <= 32))
    in_masthead = (10 <= x <= 30 and 7 <= y <= 11)
    in_headline = (10 <= x <= 30 and 13 <= y <= 15)
    in_photo    = (10 <= x <= 18 and 18 <= y <= 26)
    on_r_text   = (y in (19, 22, 25) and 20 <= x <= 30)
    on_l_text   = (y in (29, 32) and 10 <= x <= 30)
    if on_outline or in_masthead or in_headline or in_photo: return 255
    if on_r_text or on_l_text: return 180
    return 0

# Milk carton / bottle for "Plastic" — gable-top silhouette, 40x40, bounds x in [8, 32]
W_MILK, H_MILK = 40, 40
def milk_alpha(x, y):
    on_body = ((x in (8, 32) and 15 <= y <= 36) or (y == 36 and 8 <= x <= 32))
    on_gable_l = (8 <= x <= 20 and abs(y - (15 - int(round((x - 8) * 9.0 / 12.0)))) <= 0)
    on_gable_r = (20 <= x <= 32 and abs(y - (15 - int(round((32 - x) * 9.0 / 12.0)))) <= 0)
    on_cap = (18 <= x <= 22 and 4 <= y <= 6)
    if on_body or on_gable_l or on_gable_r or on_cap: return 255
    return 0

# Leaf for "GFT" — line drawing like the paper and plastic icons: the leaf's
# outline, a midrib and a short stem, tip to the top right. (It used to be a
# filled leaf whose midrib lay inside the fill, so it showed as a plain white
# oval.) s = 1 for the 40x40 icon, 2 for the 80x80 one. 4x4 supersampled.
def _leaf_on(px, py, s):
    dx, dy = px - 20.0 * s, py - 20.0 * s
    u = (dx - dy) * 0.70710678          # along the leaf, + towards the tip
    v = (dx + dy) * 0.70710678          # across the leaf
    L, Wd = 17.0 * s, 9.5 * s           # half length, half width
    line = 1.4 * s                      # half the line width
    if abs(u) <= L:
        half = Wd * math.sqrt(max(0.0, 1.0 - (u / L) ** 2)) ** 1.15
        if half - 2 * line <= abs(v) <= half: return True          # outline
        if abs(v) <= line * 0.8 and u <= L - 2 * line: return True # midrib
    if -L - 4.0 * s <= u <= -L + line and abs(v) <= line * 0.8: return True  # stem
    return False

def _leaf_alpha(x, y, s):
    n = 0
    for sy in range(4):
        for sx in range(4):
            if _leaf_on(x + (sx + 0.5) / 4.0, y + (sy + 0.5) / 4.0, s): n += 1
    return n * 255 // 16

W_LEAF, H_LEAF = 40, 40
def leaf_alpha(x, y):
    return _leaf_alpha(x, y, 1)


# 80x80 versions for dim screen
def leaf_alpha_lg(x, y):
    return _leaf_alpha(x, y, 2)

def milk_alpha_lg(x, y):
    on_body = ((16 <= x <= 19 or 61 <= x <= 64) and 30 <= y <= 72) or (70 <= y <= 72 and 16 <= x <= 64)
    gl_y = 30.0 - (x - 16.0) * 0.75
    on_gable_l = (16 <= x <= 40 and abs(y - gl_y) <= 1.5)
    gr_y = 12.0 + (x - 40.0) * 0.75
    on_gable_r = (40 <= x <= 64 and abs(y - gr_y) <= 1.5)
    on_cap = (36 <= x <= 44 and 8 <= y <= 12)
    if on_body or on_gable_l or on_gable_r or on_cap:
        return 255
    return 0

def news_alpha_lg(x, y):
    on_outline = (((16 <= x <= 19 or 61 <= x <= 64) and 10 <= y <= 72) or ((10 <= y <= 13 or 69 <= y <= 72) and 16 <= x <= 64))
    in_masthead = (20 <= x <= 60 and 14 <= y <= 22)
    in_headline = (20 <= x <= 60 and 26 <= y <= 30)
    in_photo    = (20 <= x <= 36 and 36 <= y <= 52)
    on_r_text   = ((38 <= y <= 40 or 44 <= y <= 46 or 50 <= y <= 52) and 40 <= x <= 60)
    on_l_text   = ((58 <= y <= 60 or 64 <= y <= 66) and 20 <= x <= 60)
    if on_outline or in_masthead or in_headline or in_photo:
        return 255
    if on_r_text or on_l_text:
        return 180
    return 0

# Wind arrow — short broad triangle (tip up) with a short shaft below it.
# Emitted as BGRA so lv_img_set_angle can rotate it cleanly per direction.
W_ARR, H_ARR = 32, 32
def arrow_alpha(x, y):
    cx = W_ARR / 2.0 - 0.5
    # Triangular head: tip at y=4, base at y=18, half-width grows linearly.
    if 4 <= y <= 18:
        t = (y - 4) / 14.0
        half = t * 11.0
        if abs(x - cx) <= half: return 255
    # Shaft: 4 px wide, from y=18 to y=27.
    if 18 <= y <= 27 and abs(x - cx) <= 2: return 255
    return 0

gen_bgra("icon_wind_arrow", W_ARR, H_ARR, arrow_alpha,
         (0xff, 0xff, 0xff), "icon_wind_arrow.h")
print("Wrote icon_wind_arrow.h")
