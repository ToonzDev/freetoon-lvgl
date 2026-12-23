#!/bin/sh
# Host test: install.sh refuses a release download that does not match the release's SHA256SUMS.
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

rm -rf "$D"
echo "install_sums_test: $n checks, $failed failed"
[ "$failed" = 0 ]
