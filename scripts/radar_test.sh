#!/bin/sh
# Radar player test in the simulator: fixed GIF (20 frames), scripted taps, checked by numbers.
# Usage: scripts/radar_test.sh <toonui-sim binary> [gif]     (TARGET=sim or sim1, Linux)
# The GIF may have fewer than RADAR_FRAMES frames (Buienradar varies: 19 or 20);
# tests/fixtures/radar_test_19.gif checks that the slider then still ends at the last one.
#  1 scrubbing to the end while the frames are still being built stops at the newest built frame
#  2 with everything built, the same tap reaches the last frame
#  3 a tap on the map toggles play/pause and the pause/play flash shows and fades out
# Exit 0: all checks pass. Uses /tmp/toonui_radar.gif (copied from the fixture).
BIN=$1
HERE=$(cd "$(dirname "$0")" && pwd)
GIF=${2:-$HERE/../lvgl_ui_recovered/tests/fixtures/radar_test.gif}
[ -x "$BIN" ] || { echo "usage: $0 <toonui-sim binary> [gif]"; exit 2; }
OUT=$(SIM_ANIM=0 "$BIN" radar-test "$GIF" 2>&1); rc=$?
echo "$OUT" | grep -E '^\[radar-test\]|^  (ok|FAIL)'
exit $rc
