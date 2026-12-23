#!/bin/sh
# Host test for the crash guard's rollback to the previous toonui (#130):
#   - install.sh keep_prev_toonui: keeps the running toonui as toonui.prev only when toonui.good holds its hash;
#   - rollback_toonui in scripts/ui_launcher.sh and scripts/retoon/99-freetoon.sh: puts toonui.prev back and
#     writes toonui_rollback with the failed version, or does nothing when there is nothing to go back to.
# The code is taken from the scripts themselves, with /mnt/data replaced by a temporary folder.
# Run from the repository root: sh lvgl_ui_recovered/tests/rollback_test.sh
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
D=$(mktemp -d)
n=0; failed=0
check() { n=$((n + 1)); if eval "$1"; then :; else failed=$((failed + 1)); echo "FAIL $2"; fi; }

# keep_prev_toonui: the script between "remote '" and "' || true" in install.sh
sed -n "/^keep_prev_toonui() {/,/^}/p" "$ROOT/install.sh" | sed -n "/remote '/,/' || true/p" | sed '1d;$d' |
    sed "s|/mnt/data|$D|g" > "$D/keep.sh"
# rollback_toonui from each guard, with what it needs around it
for g in ui_launcher retoon; do
    case $g in
        ui_launcher) src="$ROOT/scripts/ui_launcher.sh"; pre="TOONUI=$D/toonui; fails=3; log() { :; }" ;;
        retoon)      src="$ROOT/scripts/retoon/99-freetoon.sh"; pre="FT=$D/toonui; LOG=$D/log" ;;
    esac
    { echo "$pre"; sed -n "/^rollback_toonui() {/,/^}/p" "$src" | sed "s|/mnt/data|$D|g"; } > "$D/rb_$g.sh"
done
check '[ -s "$D/keep.sh" ] && [ -s "$D/rb_ui_launcher.sh" ] && [ -s "$D/rb_retoon.sh" ]' "the code was found in the scripts"

reset() { rm -f "$D"/toonui*; }
good() { sha256sum "$D/toonui" | cut -c1-64 > "$D/toonui.good"; }

# ---- keep_prev_toonui
reset; echo "v1" > "$D/toonui"
sh "$D/keep.sh" >/dev/null
check '[ ! -f "$D/toonui.prev" ]' "keep: not marked good: nothing kept"
good; sh "$D/keep.sh" >/dev/null
check 'cmp -s "$D/toonui" "$D/toonui.prev"' "keep: marked good: kept as toonui.prev"
echo "v1-changed" > "$D/toonui"; sh "$D/keep.sh" >/dev/null
check '[ "$(cat "$D/toonui.prev")" = v1 ]' "keep: a binary whose hash is not the good one does not replace the kept one"
echo "x" > "$D/toonui.good"; echo "v2" > "$D/toonui"; good; sh "$D/keep.sh" >/dev/null
check '[ "$(cat "$D/toonui.prev")" = v2 ]' "keep: the next good one replaces the kept one"

# ---- rollback_toonui, in both guards
for g in ui_launcher retoon; do
    reset; echo "new" > "$D/toonui"
    check '! sh -c ". $D/rb_$g.sh; rollback_toonui"' "$g: no toonui.prev: no rollback"
    echo "new" > "$D/toonui.prev"
    check '! sh -c ". $D/rb_$g.sh; rollback_toonui" && [ ! -f "$D/toonui.prev" ]' "$g: toonui.prev the same binary: no rollback, removed"
    echo "old" > "$D/toonui.prev"; echo "1.0.99" > "$D/toonui.tag"
    check 'sh -c ". $D/rb_$g.sh; rollback_toonui"' "$g: a previous version: rolled back"
    check '[ "$(cat "$D/toonui")" = old ] && [ ! -f "$D/toonui.prev" ]' "$g: the previous version is toonui now, toonui.prev gone"
    check '[ "$(cat "$D/toonui_rollback")" = 1.0.99 ] && [ ! -f "$D/toonui.tag" ]' "$g: toonui_rollback names the failed version"
    check '[ -x "$D/toonui" ]' "$g: toonui can be run"
    check '! sh -c ". $D/rb_$g.sh; rollback_toonui"' "$g: a second crash loop: nothing left, so the fallback after it"
done

rm -rf "$D"
echo "rollback_test: $n checks, $failed failed"
[ "$failed" = 0 ]
