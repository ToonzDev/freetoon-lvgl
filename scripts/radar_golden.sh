#!/bin/sh
# The radar's converted frames must not change by accident: every frame of the rain
# screen and of three tile sizes, converted from the fixed fixture GIF in the
# simulator, is compared by checksum with a stored list.
# Usage: scripts/radar_golden.sh <toonui-sim binary> [check|update]
#   check   (default) exit 1 when a frame differs
#   update  write the list; do this when a change SHOULD change the frames (the scaling,
#           the corners, the window of frames, the fixture, the LVGL version) and say why
# The list depends on the colour depth: one for sim (Toon 2), one for sim1 (Toon 1).
BIN=$1
MODE=${2:-check}
HERE=$(cd "$(dirname "$0")" && pwd)
FIX=$HERE/../lvgl_ui_recovered/tests/fixtures
[ -x "$BIN" ] || { echo "usage: $0 <toonui-sim binary> [check|update]"; exit 2; }
case "$BIN" in *sim1) GOLD=$FIX/radar_golden_sim1.txt ;; *) GOLD=$FIX/radar_golden_sim.txt ;; esac
OUT=$(mktemp)
{ SIM_ANIM=0 "$BIN" radar-crc "$FIX/radar_test.gif" tiles  2>/dev/null
  SIM_ANIM=0 "$BIN" radar-crc "$FIX/radar_test.gif" screen 2>/dev/null; } > "$OUT"
if [ "$MODE" = update ]; then
    cp "$OUT" "$GOLD"; rm -f "$OUT"; echo "radar_golden: wrote $GOLD"; exit 0
fi
if [ ! -s "$OUT" ]; then echo "radar_golden: the simulator printed nothing"; rm -f "$OUT"; exit 1; fi
if diff -u "$GOLD" "$OUT"; then echo "radar_golden: all frames as stored"; rm -f "$OUT"; exit 0; fi
echo "radar_golden: FRAMES DIFFER (scripts/radar_golden.sh $BIN update, if intended)"
rm -f "$OUT"; exit 1
