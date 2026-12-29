#!/bin/sh
# The Camera tiles, the window Camera's and the full-screen view in the simulator (BACKLOG 154), with a fake go2rtc and
# Home Assistant (tests/camera_mock.py). Usage: scripts/camera_tile_test.sh <toonui-sim binary> [picture folder]
# Everything is in a folder of its own, so several can run at the same time. Exit 0: all checks pass.
BIN=$1
HERE=$(cd "$(dirname "$0")" && pwd)
T=$HERE/../lvgl_ui_recovered/tests
[ -x "$BIN" ] || { echo "usage: $0 <toonui-sim binary> [picture folder]"; exit 2; }
D=$(mktemp -d)
: > "$D/mock.log"
python3 "$T/camera_mock.py" 0 "$D/mock.log" & MOCK=$!
trap 'kill $MOCK 2>/dev/null; rm -rf "$D"' EXIT
i=0
while [ ! -s "$D/mock.log" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
PORT=$(head -n 1 "$D/mock.log")
[ -n "$PORT" ] || { echo "the mock did not start"; exit 2; }
OUT=$(TOONUI_DATA_DIR=$D SIM_ANIM=0 HA_SIM_TOKEN=testtoken SIM_CAM_PORT=$PORT SIM_CAM_LOG=$D/mock.log SIM_CAM_PICS=$T/fixtures \
      "$BIN" camera-tile-test $2 2>&1); rc=$?
echo "$OUT" | grep -E '^\[camera-tile|ERROR: AddressSanitizer|^    #[0-9] ' | head -60
[ $rc -eq 0 ] || echo "$OUT" | grep '^\[camera\]' | tail -20
exit $rc
