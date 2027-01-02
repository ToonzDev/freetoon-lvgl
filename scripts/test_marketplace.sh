#!/bin/sh
# The Marktplaats test (sim.c markttest): all apps of tests/fixtures/marketplace, real taps, no network.
# Usage: scripts/test_marketplace.sh <sim binary> [pictures dir]       (inside the sim container, repo root = cwd)
#   nl and en, dark and light. Exit 1 when a check fails.
BIN=${1:?usage: test_marketplace.sh <toonui-sim binary> [dir]}; OUT=${2:-}
F=$(cd "$(dirname "$0")/.." && pwd)/lvgl_ui_recovered/tests/fixtures/marketplace
R=${TMPDIR:-/tmp}/mk_test.$$
fail=0
for lang in nl en; do
  for light in 0 1; do
    rm -rf "$R"; sh "$F/make-integrations.sh" "$R"
    [ -n "$OUT" ] && mkdir -p "$OUT/$lang-light$light"
    rm -rf "$R.data"; mkdir -p "$R.data"                # settings of its own: two runs at the same time do not meet
    TOONUI_DATA_DIR="$R.data" SIM_CATALOG="$F/catalog.json" TOONUI_INTEG_ROOT="$R" TOONUI_INSTALL_HELPER="$F/fake-install.sh" \
      SIM_LANG=$lang SIM_LIGHT=$light SIM_ANIM=0 "$BIN" markttest ${OUT:+"$OUT/$lang-light$light"} > "$R.log" 2>&1
    rc=$?
    grep '^\[markttest\]' "$R.log" | sed "s/^/$lang-light$light /"
    [ $rc -ne 0 ] && fail=1
  done
done
rm -rf "$R" "$R.data" "$R.log"
exit $fail
