#!/bin/sh
# Rain block test in the simulator: many rain expectations (light, heavy, extreme, dry, showers
# in the next 24 h, ...) x tile sizes (2x2 to 12x2 and the full-screen 3 h / 24 h views) x nl/en.
# Every redraw is checked for overlapping texts, texts outside the block and texts in the corner
# kept free for the view buttons; a screenshot (PPM) is written for each case.
# Usage: scripts/rain_graph_test.sh <toonui-sim binary> [out_dir]    (TARGET=sim or sim1, Linux)
# Exit 0: no findings. Frozen clock 2026-12-01 20:00:07 when faketime is installed.
BIN=$1
OUT=${2:-/tmp/rain_test}
[ -x "$BIN" ] || { echo "usage: $0 <toonui-sim binary> [out_dir]"; exit 2; }
if command -v faketime >/dev/null 2>&1; then
  RES=$(faketime -f '@2026-12-01 20:00:07' env TZ=UTC SIM_ANIM=0 "$BIN" rain-test "$OUT" 2>&1); rc=$?
else
  echo "[rain-test] note: faketime not installed, the clock is the real time"
  RES=$(TZ=UTC SIM_ANIM=0 "$BIN" rain-test "$OUT" 2>&1); rc=$?
fi
echo "$RES" | grep -E '^\[rain-test\]'
exit $rc
