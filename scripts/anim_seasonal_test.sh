#!/bin/sh
# Seasonal effects test in the simulator: a fake calendar walks through Sint (5 Dec), Christmas,
# New Year fireworks, Valentine's hearts and winter snow. Checks that each effect starts by itself
# on a Toon that has been running for days (the 5 Dec 2026 bug), plays all day, ends on time, is not
# restarted after a stop, and really draws on screen (pieces shown, pixels differ). One PPM per effect.
# Usage: scripts/anim_seasonal_test.sh <toonui-sim binary> [out_dir]    (TARGET=sim or sim1, Linux)
# Exit 0: all passed.
BIN=$1
OUT=${2:-/tmp/seasonal_test}
[ -x "$BIN" ] || { echo "usage: $0 <toonui-sim binary> [out_dir]"; exit 2; }
RES=$(TZ=Europe/Amsterdam SIM_ANIM=0 "$BIN" seasonal-test "$OUT" 2>&1); rc=$?
echo "$RES" | grep -E '^\[seasonal\]'
exit $rc
