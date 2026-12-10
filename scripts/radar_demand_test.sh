#!/bin/sh
# Radar on demand in the simulator: the radar GIF is fetched only while a view
# shows it (weather.h). Checked by numbers, no network (the fetch copies the
# fixture), no window.
# Usage: scripts/radar_demand_test.sh <toonui-sim binary> [gif]     (TARGET=sim or sim1, Linux)
#  A  which screens ask for it (home tile on page 1, dim block with the backlight
#     on, rain screen) and which not (page 2, a screen on top, black screen, dark dim)
#  B  the fetch on real file ages: none without a wish, at once when old/missing,
#     still vs full GIF, still -> full upgrade, back-off after a failure
#  C  the 5-minute cadence over simulated hours
# Exit 0: all checks pass. Uses /tmp/toonui_radar.gif and /tmp/toonui_radar_src*.gif.
BIN=$1
HERE=$(cd "$(dirname "$0")" && pwd)
GIF=${2:-$HERE/../lvgl_ui_recovered/tests/fixtures/radar_test.gif}
[ -x "$BIN" ] || { echo "usage: $0 <toonui-sim binary> [gif]"; exit 2; }
OUT=$(SIM_ANIM=0 "$BIN" radar-demand-test "$GIF" 2>&1); rc=$?
echo "$OUT" | grep -E '^\[radar-demand\]|^  (ok|FAIL)|^\[wx\] radar'
exit $rc
