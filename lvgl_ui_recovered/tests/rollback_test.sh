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
put() { echo "$1" > "$D/toonui.new"; mv -f "$D/toonui.new" "$D/toonui"; }   # a rename, as push() in install.sh
put "v1-changed"; sh "$D/keep.sh" >/dev/null
check '[ "$(cat "$D/toonui.prev")" = v1 ]' "keep: a binary whose hash is not the good one does not replace the kept one"
echo "x" > "$D/toonui.good"; put "v2"; good; sh "$D/keep.sh" >/dev/null
check '[ "$(cat "$D/toonui.prev")" = v2 ]' "keep: the next good one replaces the kept one"
# the update puts the new toonui in place with a rename: the kept one must stay as it was
put "v3"
check '[ "$(cat "$D/toonui")" = v3 ] && [ "$(cat "$D/toonui.prev")" = v2 ]' "keep: the kept one stays when the update replaces toonui"

# with little room: df says $FREE_KB; toonui is 1000 KB, so a new kept one needs more
# than 3048 KB, and a copy (a file system without hard links) more than 4048 KB
# (functions, not files in PATH: busybox sh runs its own df and ln whatever PATH says)
FAKE_DF='df() { echo "Filesystem 1K-blocks Used Available Use% Mounted on"; echo "ubi0:rootfs 105508 96640 $FREE_KB 92% /"; }'
{ echo "$FAKE_DF"; cat "$D/keep.sh"; } > "$D/keep_ln.sh"
{ echo "$FAKE_DF"; echo 'ln() { return 1; }'; cat "$D/keep.sh"; } > "$D/keep_noln.sh"
big() { dd if=/dev/zero of="$1" bs=1000 count=1024 2>/dev/null; echo "$2" >> "$1"; }
keep() { KEEP_OUT=$(FREE_KB=$2 ${TEST_SH:-sh} "$D/keep_$1.sh"); }
inode() { ls -i "$1" | awk '{print $1}'; }
reset; big "$D/toonui" v4; good; keep ln 3000
check '[ ! -f "$D/toonui.prev" ]' "keep: no older one and too little room: not kept"
check '[ "$KEEP_OUT" = "toonui.prev: not enough room, not kept" ]' "keep: it says so"
keep ln 3100
check 'cmp -s "$D/toonui" "$D/toonui.prev" && [ "$(inode "$D/toonui")" = "$(inode "$D/toonui.prev")" ]' "keep: room for the new toonui: kept, as a hard link"
reset; big "$D/toonui" v5; good; echo "an old one" > "$D/toonui.prev"; echo "left over" > "$D/toonui.prev.new"; keep ln 100
check 'cmp -s "$D/toonui" "$D/toonui.prev" && [ ! -f "$D/toonui.prev.new" ]' "keep: an older one is replaced, also with little room"
reset; big "$D/toonui" v6; good; echo "an old one" > "$D/toonui.prev"; keep noln 4000
check '[ "$(cat "$D/toonui.prev")" = "an old one" ] && [ ! -f "$D/toonui.prev.new" ]' "keep: no hard links and no room for a copy: the older one stays"
keep noln 4100
check 'cmp -s "$D/toonui" "$D/toonui.prev" && [ "$(inode "$D/toonui")" != "$(inode "$D/toonui.prev")" ]' "keep: no hard links: a copy"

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
