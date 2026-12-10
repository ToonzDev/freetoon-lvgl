#!/usr/bin/env python3
"""Old-vs-new contact sheets for the weather screens, over ten mock weather situations
(SIM_WX_CASE 0..9: -18 .. 35 degrees, every icon kind).

usage: sim_compare.py <new_worktree> <old_tree> <out_dir> [--only forecast,home,dim,dimgrid,stock]
Both trees need the SIM_WX_CASE patch in sim.c. Builds in Docker (image freetoon-sim:1, native arm64);
build dirs are kept in $KIROCREW_SCRATCH/wxb-copy-<name> so a second run is fast.
"""
import os, re, subprocess, sys, shutil
from PIL import Image, ImageDraw

new, old, out = [os.path.abspath(os.path.expanduser(a)) for a in sys.argv[1:4]]
only = None
if '--only' in sys.argv:
    only = sys.argv[sys.argv.index('--only') + 1].split(',')
SCR = os.environ.get('KIROCREW_SCRATCH', '/tmp')
os.makedirs(out, exist_ok=True)
CASES = list(range(10))
CASE_LABEL = ['20 sun', '-18 snow', '-5 cloud/fog', '0 light rain/snow', '9.6 rain', '35 sun', '8 night', '3.5 fog', '27 thunder', '-9.9 part. cloud']
SIZES = ['2x2', '3x2', '2x3', '4x3']
TARGETS = {'sim1': (800, 480), 'sim': (1024, 600)}


def lt_number(src, name):
    t = open(os.path.join(src, 'lvgl_ui_recovered/src/layout.h')).read()
    body = t[t.index('LT_NONE'):t.index('LT_COUNT')]
    names = re.findall(r'\b(LT_[A-Z_0-9]+)\s*(?:=\s*\d+)?\s*,', body)
    return names.index('LT_' + name.upper())


def copy_dir(tree):
    return os.path.join(SCR, 'wxb-copy-' + os.path.basename(tree.rstrip('/')))


def want(n):
    return only is None or n in only


# scenarios: (id, screen, env, cfg_name)
sc = []
for k in CASES:
    if want('forecast'):
        sc.append((f'fch_{k}', 'forecast', f'SIM_WX_CASE={k}', 'cfg_hourly'))
        sc.append((f'fcd_{k}', 'forecast', f'SIM_WX_CASE={k}', 'cfg_daily'))
    if want('home'):
        for s in SIZES:
            sc.append((f'home{s}_{k}', 'home', f'SIM_WX_CASE={k} TOONUI_SIM_CUSTOM_LAYOUT=1', f'lay_{s}'))
    if want('dim'):
        sc.append((f'dim_{k}', 'dim', f'SIM_WX_CASE={k}', 'cfg_dim'))
    if want('dimgrid'):
        sc.append((f'dimgrid_{k}', 'dimgrid', f'SIM_WX_CASE={k}', 'cfg_dim'))
    if want('stock'):
        sc.append((f'stock_{k}', 'home_stock', f'SIM_WX_CASE={k} TOONUI_SIM_STOCK_TILES=weather,clock,humid,power,indoor,boilin,boilout,waterp,co2,tvoc,vent,agenda', 'cfg_dim'))

lt_wn, lt_fc = lt_number(new, 'weather_now'), lt_number(new, 'forecast')


def prepare(tree):
    cd = copy_dir(tree)
    os.makedirs(cd, exist_ok=True)
    subprocess.run(['rsync', '-a', '--delete', '--exclude=build-*', '--exclude=.git', '--exclude=.sheets', '--exclude=.kiro',
                    tree.rstrip('/') + '/', cd + '/src/'], check=True)
    o = os.path.join(cd, 'out')
    shutil.rmtree(o, ignore_errors=True)
    os.makedirs(o)
    def cfg(name, text, layout=None):
        d = os.path.join(o, name); os.makedirs(d)
        open(os.path.join(d, 'toonui.cfg'), 'w').write(text)
        if layout: open(os.path.join(d, 'toonui_layout.cfg'), 'w').write(layout)
    cfg('cfg_hourly', 'forecast_mode=1\n')
    cfg('cfg_daily', 'forecast_mode=2\n')
    cfg('cfg_dim', 'show_dim_place=1\ndim_fc_min=1\n')
    for s in SIZES:
        w, h = s.split('x')
        cfg('lay_' + s, '', f'tile={lt_wn},0,0,0,{w},{h},1,-1\ntile={lt_fc},0,0,6,12,2,1,-1\n')
    lines = ['set -u', 'mkdir -p /out/r']
    for T in TARGETS:
        for (sid, screen, env, c) in sc:
            lines.append(f'{env} TOONUI_DATA_DIR=/out/{c} /w/lvgl_ui_recovered/build-{T}/toonui-{T} {screen} /out/r/{sid}_{T}.ppm >/dev/null 2>&1 || echo "render failed {sid} {T}"')
    open(os.path.join(o, 'render.sh'), 'w').write('\n'.join(lines) + '\n')
    return cd


def run(cd):
    cmd = ['docker', 'run', '--rm', '--platform', 'linux/arm64', '-v', f'{cd}/src:/w', '-v', f'{cd}/out:/out', 'freetoon-sim:1', 'bash', '-c',
           'cd /w/lvgl_ui_recovered/src; if [ -f lvgl/.git ]; then rm -f lvgl/.git; fi; rm -f lv_drivers/.git; [ -d lvgl/.git ] || (cd lvgl && git init -q .); '
           'for T in sim1 sim; do make TARGET=$T -j6 >/out/build_$T.log 2>&1 || { grep -n " error" /out/build_$T.log | head; exit 1; }; done; bash /out/render.sh']
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print('\n'.join(l for l in r.stdout.splitlines() if 'config.json' not in l)[-2000:])
    if r.returncode:
        sys.exit('docker failed')


dirs = {}
for name, tree in (('old', old), ('new', new)):
    cd = prepare(tree)
    print('building + rendering', name, flush=True)
    run(cd)
    dirs[name] = os.path.join(cd, 'out', 'r')


def img(side, sid, T):
    p = os.path.join(dirs[side], f'{sid}_{T}.ppm')
    return Image.open(p).convert('RGB') if os.path.exists(p) else None


def sheet(name, T, columns, rowsfn, title):
    """columns: list of (header, crop_fn(W,H)->box or list of boxes, sid_fn(k)) ; one old|new pair per column."""
    W, H = TARGETS[T]
    rows = []
    for k in CASES:
        pairs = []
        for (hdr, boxes, sidfn) in columns:
            ims = []
            for side in ('old', 'new'):
                im = img(side, sidfn(k), T)
                if im is None: ims.append(None); continue
                bl = boxes(W, H)
                if not isinstance(bl, list): bl = [bl]
                crops = [im.crop(b) for b in bl]
                cw = max(c.width for c in crops); chh = sum(c.height for c in crops) + 4 * (len(crops) - 1)
                c2 = Image.new('RGB', (cw, chh), (70, 70, 70)); y = 0
                for c in crops: c2.paste(c, (0, y)); y += c.height + 4
                ims.append(c2)
            pairs.append(ims)
        rows.append(pairs)
    pw = [max((p[0].width if p[0] else 0, p[1].width if p[1] else 0)) for p in rows[0]]
    gap, lab = 8, 150
    rh = [max(max((p[0].height if p[0] else 0), (p[1].height if p[1] else 0)) for p in r) for r in rows]
    Wt = lab + sum(2 * w + gap + 2 * gap for w in pw) + 10
    Ht = 40 + sum(h + 8 for h in rh)
    S = Image.new('RGB', (Wt, Ht), (45, 45, 45)); d = ImageDraw.Draw(S)
    d.text((8, 6), f'{title}  -  {T.replace("sim1", "Toon 1").replace("sim", "Toon 2")}   (left = before / main, right = after)', fill=(255, 255, 255))
    x = lab
    for (hdr, _, _), w in zip(columns, pw):
        d.text((x, 24), hdr, fill=(255, 220, 90)); x += 2 * w + gap + 2 * gap
    y = 40
    for k, r, h in zip(CASES, rows, rh):
        d.text((6, y + 4), f'case {k}: {CASE_LABEL[k]}', fill=(220, 220, 220))
        x = lab
        for ims, w in zip(r, pw):
            if ims[0]: S.paste(ims[0], (x, y))
            if ims[1]: S.paste(ims[1], (x + w + gap, y))
            x += 2 * w + gap + 2 * gap
        y += h + 8
    p = os.path.join(out, f'{name}_{T}.png')
    S.save(p); print('wrote', p)


for T in TARGETS:
    strip = lambda W, H: (0, int(H * 0.77), W, H)
    if want('forecast'):
        sheet('forecast_hourly', T, [('forecast cards under the radar, hourly', strip, lambda k: f'fch_{k}')], None, 'Radar screen')
        sheet('forecast_daily', T, [('forecast cards under the radar, daily', strip, lambda k: f'fcd_{k}')], None, 'Radar screen')
    if want('home'):
        sheet('home_band', T, [('home forecast band (12x2 tile)', lambda W, H: (0, int(H * 6 / 8), W, H), lambda k: f'home4x3_{k}')], None, 'Home screen')
        cols = []
        for s in SIZES:
            w, h = map(int, s.split('x'))
            cols.append((f'weather now {s}', (lambda w, h: lambda W, H: (0, 0, int(W * w / 12), int(H * h / 8)))(w, h), (lambda s: lambda k: f'home{s}_{k}')(s)))
        sheet('home_weather_now', T, cols, None, 'Home weather-now tile')
    if want('dim'):
        sheet('dim_classic', T, [('dim screen: weather block + forecast strip',
                                  lambda W, H: [(int(W * 0.55), 0, W, int(H * 0.40)), (0, int(H * 0.80), W, H)], lambda k: f'dim_{k}')], None, 'Classic dim screen')
    if want('dimgrid'):
        sheet('dim_grid', T, [('custom dim: weather block + forecast strip',
                               lambda W, H: [(int(W * 0.55), 0, W, int(H * 0.40)), (0, int(H * 0.80), W, H)], lambda k: f'dimgrid_{k}')], None, 'Custom dim screen')
    if want('stock'):
        sheet('stock_tile', T, [('stock home: weather tile (first tile)', lambda W, H: (0, 60, int(W * 0.38), int(H * 0.50)), lambda k: f'stock_{k}')], None, 'Stock home')
