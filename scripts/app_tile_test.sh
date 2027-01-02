#!/bin/sh
# The app tiles (#187) in the simulator: builds the example of plugin-sdk/ and the test apps of tests/apptile/, and runs
# them: what a tile is told and when, the refusals, and the guard (a crash of an app switches that tile off).
# Usage: scripts/app_tile_test.sh <toonui-sim binary> [picture folder]
# Everything is in a folder of its own, so several can run at the same time. Exit 0: all checks pass.
BIN=$1; PICS=$2
HERE=$(cd "$(dirname "$0")" && pwd)
[ -x "$BIN" ] || { echo "usage: $0 <toonui-sim binary> [picture folder]"; exit 2; }
case $BIN in *sim1*) T=sim1 ;; *) T=sim ;; esac
D=$(mktemp -d)
trap 'rm -rf "$D"' EXIT
for a in "$HERE/../plugin-sdk/example-weather" "$HERE"/../lvgl_ui_recovered/tests/apptile/*/; do
    make -s -C "$HERE/../plugin-sdk" APP="${a%/}" OUT="$D/apps" $T || { echo "[apptile-test] FAIL building $a"; exit 1; }
done
run() {   # <data folder> <part> [argument]
    OUT=$(TOONUI_DATA_DIR=$D/$1 TOONUI_INTEG_ROOT=$D/apps SIM_ANIM=0 SIM_DEMO=1 "$BIN" apptile-test "$2" ${3:+"$3"} 2>&1); rc=$?
    OUT=$(echo "$OUT" | sed 's,^20[0-9-]* [0-9:]* ,,')               # without the time of the log
}
bad=0
show() { echo "$OUT" | grep -E '^\[apptile-test|ERROR: AddressSanitizer|^    #[0-9] ' | head -60; }
mkdir -p "$D/a"; run a normal "$PICS"; show; [ $rc -eq 0 ] || { bad=1; echo "$OUT" | grep apptile | tail -20; }
for where in create tap tick draw timer dim; do
    mkdir -p "$D/$where"; run "$where" crash "$where"
    if [ $rc -ne 0 ] && echo "$OUT" | grep -q 'fatal signal'; then echo "[apptile-test] ok   a crash in $where"; else echo "[apptile-test] FAIL no crash in $where"; bad=1; show; fi
    part=after; [ $where = tick ] && part=off; [ $where = dim ] && part=dimoff
    [ $where = create ] && mkdir "$D/$where/toonui_apptiles_off.cfg.new"      # as a full flash: the list cannot be written
    run "$where" $part; show; [ $rc -eq 0 ] || { bad=1; echo "$OUT" | grep apptile | tail; }
    echo "$OUT" | grep -q 'testapp crashed in the last run' || { echo "[apptile-test] FAIL the guard did not say so ($where)"; bad=1; }
done
exit $bad
