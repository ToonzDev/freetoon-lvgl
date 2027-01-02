#!/bin/sh
# The photo behind the dim screen in the simulator (BACKLOG 165): the window, a gallery of made-up photos, a photo that cannot
# be fetched, the own photo over the web page's upload, and the dim screen itself.
# Usage: scripts/dim_photo_test.sh <toonui-sim binary> [picture folder]
# Everything is in a folder of its own, so several can run at the same time. Exit 0: all checks pass.
BIN=$1
HERE=$(cd "$(dirname "$0")" && pwd)
F=$HERE/../lvgl_ui_recovered/tests/fixtures
[ -x "$BIN" ] || { echo "usage: $0 <toonui-sim binary> [picture folder]"; exit 2; }
D=$(mktemp -d)
trap 'rm -rf "$D"' EXIT
G=$D/gallery
mkdir -p "$D/data" "$G/thumb" "$G/1024x600" "$G/800x480"
for s in thumb 1024x600 800x480; do
    cp "$F/cam_garden.jpg" "$G/$s/tuin.jpg"
    cp "$F/cam_colours.jpg" "$G/$s/kleuren.jpg"
done
cp "$F/cam_door.jpg" "$G/thumb/weg.jpg"          # a preview, but the photo itself is not there
cat > "$G/index.json" <<'J'
{"cats":[
 {"id":"buiten","nl":"Buiten","en":"Outside"},
 {"id":"leeg","nl":"Leeg","en":"Empty"},
 {"id":"kunst","nl":"Kunst","en":"Art"}
],"photos":[
 {"id":"tuin","nl":"Tuin","en":"Garden","cat":"buiten","credit":"made up"},
 {"id":"kleuren","nl":"Vier kleuren","en":"Four colours","cat":"kunst","credit":"made up"},
 {"id":"../slecht","nl":"Slecht","en":"Bad"},
 {"id":"weg","nl":"Niet te halen","en":"Not there"}
]}
J
OUT=$(TOONUI_DATA_DIR=$D/data SIM_ANIM=0 SIM_WALL_GALLERY=file://$G SIM_WALL_PICS=$F "$BIN" dim-photo-test $2 2>&1); rc=$?
echo "$OUT" | grep -E '^\[dim-photo|^\[formstest\] FAIL|ERROR: AddressSanitizer|^    #[0-9] ' | head -60
[ $rc -eq 0 ] || echo "$OUT" | grep -E '^\[(wall|pwa)\]' | tail -20
exit $rc
