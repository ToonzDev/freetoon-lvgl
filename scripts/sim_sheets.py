#!/usr/bin/env python3
"""Old-vs-new sheets from the simulator, in Docker (native arm64). Deterministic.

Builds the simulator for OLD (a git ref) and NEW (a checkout or worktree), renders every
screen of the registry (`toonui-sim all`, see SCREENS[] in sim.c) on Toon 1 (sim1, 800x480)
and Toon 2 (sim, 1024x600), and writes sheets with OLD on the left and NEW on the right.
Screens whose two renders are byte-identical are skipped (listed in summary.txt).

Same inputs give the same files, byte for byte: the clock is frozen with libfaketime
(2026-12-01 20:00:07, TZ=UTC), SIM_ANIM=0 (still flame), and the mock data is fixed in sim.c.

Examples (run from anywhere):
  scripts/sim_sheets.py --new ~/sources/home/github/freetoon-lvgl-foo --out ./sheets
  scripts/sim_sheets.py --old origin/main --only home,dim,forecast --lang en --light 1
  # one home tile alone at the top-left of a custom layout, one render per size:
  scripts/sim_sheets.py --tile thermostat --sizes 3x2,4x3 --env SIM_OT=1 --env SIM_MOD=60

Options:
  --new PATH       checkout/worktree with the changes (default: current dir)
  --old REF        git ref for "before" (default: origin/main)
  --target T       sim1, sim or both (default)
  --only a,b       only these registry screens (the others are still rendered, not shown)
  --time 'YYYY-MM-DD HH:MM:SS'  frozen clock (default 2026-12-01 20:00:07)
  --lang nl|en     SIM_LANG (default nl)       --light 0|1   SIM_LIGHT (default 0)
  --tile NAME      LT_<NAME> tile of layout.h, alone in a custom layout (renders `home`)
  --sizes WxH,..   tile sizes in grid cells (grid 12 x 8), with --tile
  --env K=V        extra simulator environment (repeatable), e.g. SIM_OT=1
  --rows N         screens per sheet (default 3)
  --out DIR        output directory (default ./sim_sheets_out)

Needs: Docker with the image freetoon-sim:1 (the one scripts/sim_docker.sh uses), submodules
checked out in --new, Pillow on the host. The container installs faketime (needs network).
Worktrees have a .git *file* pointing outside the container: the build copy drops it and
git-inits lvgl/ (the Makefile applies patches/lvgl-*.patch with `git apply`).
"""
import argparse, os, re, shutil, subprocess, sys
from PIL import Image, ImageDraw

SCREEN = {'sim1': (800, 480), 'sim': (1024, 600)}
TARGET_NAME = {'sim1': 'Toon 1', 'sim': 'Toon 2'}
IMAGE = 'freetoon-sim:1'
FROZEN = '2026-12-01 20:00:07'

INNER = r'''
set -e
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq >/dev/null 2>&1 || true
apt-get install -y -qq faketime >/dev/null 2>&1 || { echo "faketime install failed"; exit 1; }
git config --global safe.directory '*'
for V in new old; do
  mkdir -p /b_$V
  tar -C /$V -cf - --exclude='build-*' --exclude=.git . | tar -C /b_$V -xf -
  cd /b_$V/lvgl_ui_recovered/src
  rm -f lvgl/.git lv_drivers/.git; (cd lvgl && git init -q .)
  for T in $TARGETS; do
    make TARGET=$T -j4 >/out/build_${V}_$T.log 2>&1 && echo "build $V $T OK" || { echo "build $V $T FAILED"; grep -n error /out/build_${V}_$T.log | head; exit 1; }
  done
done
bash /out/render.sh
'''


def lt_number(src, name):
    t = open(os.path.join(src, 'lvgl_ui_recovered/src/layout.h')).read()
    body = t[t.index('LT_NONE'):t.index('LT_COUNT')]
    names = re.findall(r'\b(LT_[A-Z_0-9]+)\s*(?:=\s*\d+)?\s*,', body)
    key = 'LT_' + name.upper()
    if key not in names:
        sys.exit(f"unknown tile {name}; known: " + ', '.join(n[3:].lower() for n in names))
    return names.index(key)


def export_old(new, ref, dest):
    os.makedirs(dest)
    p = subprocess.run(['git', '-C', new, 'archive', ref], stdout=subprocess.PIPE, check=True)
    subprocess.run(['tar', '-x', '-C', dest], input=p.stdout, check=True)
    for d in ('lvgl', 'lv_drivers'):                 # submodule contents are not in git archive
        src = os.path.join(new, 'lvgl_ui_recovered/src', d)
        dst = os.path.join(dest, 'lvgl_ui_recovered/src', d)
        if not os.path.isdir(src) or not os.listdir(src):
            sys.exit(f"{src} is empty: run  git submodule update --init --recursive  in {new}")
        shutil.rmtree(dst, ignore_errors=True)
        shutil.copytree(src, dst, symlinks=True, ignore=shutil.ignore_patterns('.git'))


def render_script(a, targets, sizes, lt):
    env = ['SIM_ANIM=0', 'TZ=UTC', f'SIM_LANG={a.lang}', f'SIM_LIGHT={a.light}'] + a.env
    env = ' '.join(env)
    L = ['set -u', 'mkdir -p /out/r']
    if a.tile:
        for S in sizes:
            W, H = S.split('x')
            L.append(f"mkdir -p /out/lay_{S}; echo 'tile={lt},0,0,0,{W},{H},1,-1' > /out/lay_{S}/toonui_layout.cfg")
    for T in targets:
        for V in ('old', 'new'):
            b = f"/b_{V}/lvgl_ui_recovered/build-{T}/toonui-{T}"
            ft = f"faketime -f '@{a.time}'"
            if a.tile:
                for S in sizes:
                    d = f"/out/r/{V}_{T}_{S}"
                    L.append(f"mkdir -p {d} /w/{V}_{T}_{S}; cd /w/{V}_{T}_{S}")
                    L.append(f"{ft} env {env} TOONUI_SIM_CUSTOM_LAYOUT=1 TOONUI_DATA_DIR=/out/lay_{S} {b} home {d}/tile.ppm >/dev/null 2>&1 || echo 'render failed: {V} {T} {S}'")
            else:
                d = f"/out/r/{V}_{T}"
                L.append(f"mkdir -p {d} /w/{V}_{T}; cd /w/{V}_{T}")
                L.append(f"{ft} env {env} {b} all {d} >/dev/null 2>&1 || echo 'render failed: {V} {T}'")
    return '\n'.join(L) + '\n'


def sheets(a, out, targets, sizes):
    summary = []
    for T in targets:
        sw, sh = SCREEN[T]
        items = []   # (label, old image path, new image path)
        if a.tile:
            for S in sizes:
                items.append((S, f'{out}/r/old_{T}_{S}/tile.ppm', f'{out}/r/new_{T}_{S}/tile.ppm'))
        else:
            od = f'{out}/r/old_{T}'
            names = sorted(f[4:-4] for f in os.listdir(od) if f.startswith('sim_') and f.endswith('.ppm')) if os.path.isdir(od) else []
            nd = f'{out}/r/new_{T}'
            names += sorted(set(f[4:-4] for f in os.listdir(nd) if f.startswith('sim_') and f.endswith('.ppm')) - set(names)) if os.path.isdir(nd) else []
            if a.only:
                names = [n for n in names if n in a.only]
            for n in names:
                items.append((n, f'{od}/sim_{n}.ppm', f'{nd}/sim_{n}.ppm'))
        rows, same, missing = [], [], []
        for label, fo, fn in items:
            if not (os.path.exists(fo) and os.path.exists(fn)):
                missing.append(label); continue
            if open(fo, 'rb').read() == open(fn, 'rb').read():
                same.append(label); continue
            im = [Image.open(f).convert('RGB') for f in (fo, fn)]
            if a.tile:
                W, H = map(int, label.split('x'))
                im = [i.crop((0, 0, int(W * sw / 12), int(H * sh / 8))) for i in im]
            rows.append((label, im[0], im[1]))
        summary.append(f"{TARGET_NAME[T]} ({T}): changed {len(rows)}, identical {len(same)}, only in one tree {len(missing)}")
        summary.append('  changed:   ' + ' '.join(r[0] for r in rows))
        summary.append('  identical: ' + ' '.join(same))
        if missing:
            summary.append('  only-one:  ' + ' '.join(missing))
        for pg in range(0, len(rows), a.rows):
            part = rows[pg:pg + a.rows]
            pad = 10
            Wm = max(r[1].width for r in part)
            Ht = sum(r[1].height + pad for r in part) + 30
            sheet = Image.new('RGB', (2 * Wm + 3 * pad, Ht), (60, 60, 60))
            d = ImageDraw.Draw(sheet)
            d.text((pad, 8), f"{TARGET_NAME[T]}  LEFT = {a.old} (old), RIGHT = new  lang={a.lang} light={a.light}", fill=(255, 255, 255))
            y = 30
            for label, o, n in part:
                sheet.paste(o, (pad, y)); sheet.paste(n, (2 * pad + Wm, y))
                d.text((pad + 4, y + 2), label, fill=(255, 255, 0))
                y += o.height + pad
            f = os.path.join(out, f"sheet_{T}_{pg // a.rows + 1:02d}.png")
            sheet.save(f)
            print('wrote', f)
    open(os.path.join(out, 'summary.txt'), 'w').write('\n'.join(summary) + '\n')
    print('\n'.join(summary))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--new', default='.')
    ap.add_argument('--old', default='origin/main')
    ap.add_argument('--target', default='both')
    ap.add_argument('--only', default='')
    ap.add_argument('--time', default=FROZEN)
    ap.add_argument('--lang', default='nl')
    ap.add_argument('--light', default='0')
    ap.add_argument('--tile')
    ap.add_argument('--sizes', default='4x3')
    ap.add_argument('--env', action='append', default=[])
    ap.add_argument('--rows', type=int, default=3)
    ap.add_argument('--out', default='./sim_sheets_out')
    a = ap.parse_args()
    a.only = [s for s in a.only.split(',') if s]
    new = os.path.abspath(os.path.expanduser(a.new))
    out = os.path.abspath(os.path.expanduser(a.out))
    targets = ['sim1', 'sim'] if a.target == 'both' else [a.target]
    sizes = [s for s in a.sizes.split(',') if s]
    lt = lt_number(new, a.tile) if a.tile else None

    # the output dir is rebuilt from scratch: nothing stale can leak into a sheet
    for sub in ('r', 'work'):
        shutil.rmtree(os.path.join(out, sub), ignore_errors=True)
    os.makedirs(out, exist_ok=True)
    work = os.path.join(out, 'work')
    old = os.path.join(work, 'old')
    export_old(new, a.old, old)
    open(os.path.join(out, 'render.sh'), 'w').write(render_script(a, targets, sizes, lt))
    open(os.path.join(out, 'inner.sh'), 'w').write(INNER)

    cmd = ['docker', 'run', '--rm', '--platform', 'linux/arm64',
           '-v', f'{out}:/out', '-v', f'{new}:/new:ro', '-v', f'{old}:/old:ro',
           '-e', 'TARGETS=' + ' '.join(targets), IMAGE, 'bash', '/out/inner.sh']
    print('running Docker (about 5 minutes: 2 trees x targets)...', flush=True)
    if subprocess.run(cmd).returncode:
        sys.exit('docker run failed, see ' + out)
    sheets(a, out, targets, sizes)
    for f in ('render.sh', 'inner.sh'):
        os.remove(os.path.join(out, f))
    shutil.rmtree(work, ignore_errors=True)


if __name__ == '__main__':
    main()
