#!/bin/sh
# Host test: install.sh refuses a release download that does not match the release's SHA256SUMS,
# and removes the old browser copy of the UI (at the end).
# fetch() and sum_matches() are taken from install.sh itself and "download" from a fake release folder
# through file:// URLs (the path has /releases/download/<tag>/ in it, as on GitHub).
# Run from the repository root: sh lvgl_ui_recovered/tests/install_sums_test.sh
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
D=$(mktemp -d)
REL="$D/releases/download/1.0.99"
mkdir -p "$REL" "$D/dl"
n=0; failed=0
check() { n=$((n + 1)); if eval "$1"; then :; else failed=$((failed + 1)); echo "FAIL $2"; fi; }

{ echo 'say() { :; }'
  sed -n '/^fetch() {/,/^}/p' "$ROOT/install.sh"
  sed -n '/^sum_matches() {/,/^}/p' "$ROOT/install.sh"; } > "$D/f.sh"
check 'grep -q "^fetch()" "$D/f.sh" && grep -q "^sum_matches()" "$D/f.sh"' "fetch and sum_matches found in install.sh"
. "$D/f.sh"

printf 'good payload\n' > "$REL/helper"
printf 'other payload\n' > "$REL/unlisted"
( cd "$REL" && sha256sum -b helper > SHA256SUMS )
URL="file://$REL"

SUMS=""
check 'fetch "$URL/helper" "$D/dl/helper" 1 "" 10' "no SHA256SUMS downloaded yet: the download is taken"
check 'fetch "$URL/SHA256SUMS" "$D/dl/SHA256SUMS" 64 "" 10' "SHA256SUMS itself is downloaded (not checked against itself)"
SUMS="$D/dl/SHA256SUMS"
rm -f "$D/dl/helper"
check 'fetch "$URL/helper" "$D/dl/helper" 1 "" 10 && [ -f "$D/dl/helper" ]' "a download that matches its line: taken"
check 'fetch "$URL/unlisted" "$D/dl/unlisted" 1 "" 10' "an asset SHA256SUMS does not list: taken (as before)"
printf 'changed payload\n' > "$REL/helper"
rm -f "$D/dl/helper"
check '! fetch "$URL/helper" "$D/dl/helper" 1 "" 10' "a download that does not match: refused"
check '[ ! -f "$D/dl/helper" ] && [ ! -f "$D/dl/helper.part" ]' "... and nothing is left behind"
printf 'old copy\n' > "$D/dl/helper"
fetch "$URL/helper" "$D/dl/helper" 1 "" 10
check '[ "$(cat "$D/dl/helper")" = "old copy" ]' "a refused download keeps the file that was there"

# drop_old_web_copy (#169): FreeToon's own files of the old browser copy go, anything else stays
sed -n '/^drop_old_web_copy() {/,/^}/p' "$ROOT/install.sh" | sed "s#/mnt/data#$D/data#" > "$D/w.sh"
remote() { sh -c "$1"; }
. "$D/w.sh"
W="$D/data/pwa"
drop_old_web_copy
check '[ ! -e "$D/data" ]' "no old copy: nothing happens"
mkdir -p "$W/ui"
touch "$W/ui/index.html" "$W/ui/index.js" "$W/ui/index.wasm" "$W/ui/index.wasm.new" "$W/index.html.staticbak" "$W/sw.js"
drop_old_web_copy
check '[ -d "$D/data" ] && [ ! -e "$W" ]' "the old copy and its folders are gone"
mkdir -p "$W/ui"
touch "$W/ui/index.wasm" "$W/ui/mine.html" "$W/photo.jpg"
drop_old_web_copy
check '[ ! -e "$W/ui/index.wasm" ] && [ -f "$W/ui/mine.html" ] && [ -f "$W/photo.jpg" ]' "files of the user stay"


# integrations-install.sh, run_uninstall_hook: an app's own uninstall.sh runs when the app is removed
{ echo 'log() { :; }'; sed -n '/^run_uninstall_hook() {/,/^}/p' "$ROOT/scripts/integrations-install.sh"; } > "$D/h.sh"
. "$D/h.sh"
INTEGRATIONS_DIR="$D/apps"; ID=demo; PURGE=0; LOG="$D/hook.log"
mkdir -p "$D/apps/demo"
check 'run_uninstall_hook' "an app without uninstall.sh: nothing happens"
echo "echo \"args:\$#:\${1:-}\" > $D/hook.out; exit 3" > "$D/apps/demo/uninstall.sh"
check 'run_uninstall_hook && [ "$(cat "$D/hook.out")" = "args:0:" ]' "uninstall.sh runs, and its failure does not stop the removal"
PURGE=1
check 'run_uninstall_hook && [ "$(cat "$D/hook.out")" = "args:1:--purge" ]' "--purge is passed on"

rm -rf "$D"
echo "install_sums_test: $n checks, $failed failed"
[ "$failed" = 0 ]
