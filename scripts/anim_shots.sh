#!/bin/sh
# Screenshots of overlay effects in the simulator, in the sim container (see sim_docker.sh).
# Usage: anim_shots.sh <toonui-sim binary> <out_dir> <effect> <frames> [<frames> ...]
# Writes <out_dir>/<effect>-<frames>.ppm after that many 16 ms frames of the effect.
BIN=$1; OUT=$2; EFF=$3; shift 3
mkdir -p "$OUT"
for n in "$@"; do
  SIM_ANIM=1 SIM_ANIM_FRAMES=$n "$BIN" anim "$EFF" "$OUT/$EFF-$n.ppm" >/dev/null 2>&1
done
