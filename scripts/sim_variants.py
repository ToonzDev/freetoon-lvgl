#!/usr/bin/env python3
"""Look-alternatives sheet: one screen, one environment variable with several values.

Builds the simulator (Toon 1 = sim1, Toon 2 = sim) from a checkout in Docker (native arm64,
image freetoon-sim:1), renders the screen once per value and puts the pictures side by side,
with the value as caption. One sheet per device.

Example (the 14-day forecast rain band, four looks):
  python3 scripts/sim_variants.py --screen weather14 \
      --env SIM_WX14=1 --env SIM_WX14_MM=1 --env SIM_LANG=nl \
      --vary SIM_WX14_STYLE=1,2,3,4 --out ./sheets

Options:
  --new PATH     checkout or worktree to build (default: the repo this script is in)
  --screen NAME  screen name for `toonui-sim <screen> out.ppm`
  --env K=V      fixed environment for every render (repeatable)
  --vary K=a,b   the variable that changes: one picture per value
  --cols N       pictures per row (default 2)
  --out DIR      where the PNG sheets go (default ./sim_variants_out)

Output is deterministic: SIM_ANIM=0 and a frozen clock (faketime) are set here.
Only the simulator is used; nothing here says how it looks on a real Toon.
"""
import argparse, os, shutil, subprocess, sys, tempfile
from PIL import Image, ImageDraw

SIZE = {'sim1': (800, 480), 'sim': (1024, 600)}
NAME = {'sim1': 'Toon 1', 'sim': 'Toon 2'}

INNER = r'''
set -e
apt-get update -qq >/dev/null
apt-get install -y -qq gcc libc6-dev make patch git libx11-dev faketime >/dev/null 2>&1
git config --global safe.directory '*'
mkdir -p /b && tar -C /src -cf - --exclude='build-*' --exclude=.git . | tar -C /b -xf -
cd /b/lvgl_ui_recovered/src
rm -f lvgl/.git lv_drivers/.git; (cd lvgl && git init -q .)
for T in sim1 sim; do make TARGET=$T -j4 >/out/build_$T.log 2>&1 || { grep -n error /out/build_$T.log | head; exit 1; }; done
i=0
for V in $VALUES; do
  for T in sim1 sim; do
    env $FIXED $VARY=$V SIM_ANIM=0 faketime '2026-12-01 20:00:07' \
      /b/lvgl_ui_recovered/build-$T/toonui-$T $SCREEN /out/r_${T}_$i.ppm >/dev/null 2>&1 || echo "render failed $T $V"
  done
  i=$((i+1))
done
'''


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--new', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
    ap.add_argument('--screen', required=True)
    ap.add_argument('--env', action='append', default=[])
    ap.add_argument('--vary', required=True)
    ap.add_argument('--cols', type=int, default=2)
    ap.add_argument('--out', default='./sim_variants_out')
    a = ap.parse_args()

    src = os.path.abspath(a.new)
    var, vals = a.vary.split('=', 1)
    values = vals.split(',')
    out = os.path.abspath(a.out); os.makedirs(out, exist_ok=True)
    work = tempfile.mkdtemp(prefix='simvar-', dir=os.environ.get('KIROCREW_SCRATCH'))
    open(os.path.join(work, 'inner.sh'), 'w').write(INNER)
    cmd = ['docker', 'run', '--rm', '--platform', 'linux/arm64',
           '-v', f'{src}:/src:ro', '-v', f'{work}:/out',
           '-e', f'FIXED={" ".join(a.env)}', '-e', f'VARY={var}', '-e', f'VALUES={" ".join(values)}',
           '-e', f'SCREEN={a.screen}', 'freetoon-sim:1', 'bash', '/out/inner.sh']
    r = subprocess.run(cmd, text=True, capture_output=True)
    sys.stdout.write('\n'.join(l for l in r.stdout.splitlines() if 'config.json' not in l) + '\n')
    if r.returncode:
        sys.exit(r.stderr[-2000:] or 'docker run failed')

    for t in ('sim1', 'sim'):
        w, h = SIZE[t]
        cap = 28
        rows = (len(values) + a.cols - 1) // a.cols
        sheet = Image.new('RGB', (a.cols * w + (a.cols + 1) * 10, rows * (h + cap) + (rows + 1) * 10), (40, 40, 40))
        d = ImageDraw.Draw(sheet)
        for i, v in enumerate(values):
            im = Image.open(os.path.join(work, f'r_{t}_{i}.ppm')).convert('RGB')
            x = 10 + (i % a.cols) * (w + 10)
            y = 10 + (i // a.cols) * (h + cap + 10)
            d.text((x, y + 8), f'{NAME[t]}  {var}={v}', fill=(255, 255, 255))
            sheet.paste(im, (x, y + cap))
            im.save(os.path.join(out, f'{t}_{var}_{v}.png'))
        p = os.path.join(out, f'sheet_{t}.png'); sheet.save(p); print('wrote', p)
    shutil.rmtree(work, ignore_errors=True)


if __name__ == '__main__':
    main()
