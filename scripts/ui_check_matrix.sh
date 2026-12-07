#!/bin/sh
# Layout checker over the matrix language (nl, en) x theme (dark, light).
# Usage: scripts/ui_check_matrix.sh <toonui-sim binary> [out_dir]
# Needs a sim build (TARGET=sim or sim1). Prints one count line per combination.
# Exit 1 when a finding is not in scripts/ui_check_allow.txt (if that file exists).
#
# A finding is compared by screen + kind + text, not by position or size, so a label that
# moves a pixel does not break the check. Allow-list lines are written in the same form:
#   [check] <screen> <KIND> "<text>"
# Lines starting with # and empty lines are ignored.
BIN=$1; OUT=${2:-/tmp/ui_check}; mkdir -p "$OUT"
HERE=$(cd "$(dirname "$0")" && pwd)
ALLOW="$HERE/ui_check_allow.txt"
# [check] <screen> <KIND> "<text>" x,y WxH  detail   ->   [check] <screen> <KIND> "<text>"
norm() { sed -E 's/^(.*") -?[0-9]+,-?[0-9]+ [0-9]+x[0-9]+ .*$/\1/' | sed -E 's/  +/ /g'; }
fail=0
for lang in nl en; do
  for light in 0 1; do
    tag="$lang-light$light"
    mkdir -p "$OUT/$tag"
    SIM_ANIM=0 SIM_CHECK=1 SIM_LANG=$lang SIM_LIGHT=$light "$BIN" all "$OUT/$tag" 2>/dev/null \
      | grep '^\[check\]' > "$OUT/$tag.txt"
    n=$(wc -l < "$OUT/$tag.txt" | tr -d ' ')
    new=$n
    if [ -f "$ALLOW" ]; then
      grep -v -e '^#' -e '^$' "$ALLOW" | sed -E 's/  +/ /g' > "$OUT/allow.norm"
      norm < "$OUT/$tag.txt" | grep -v -x -F -f "$OUT/allow.norm" > "$OUT/$tag.new" || true
      new=$(wc -l < "$OUT/$tag.new" | tr -d ' ')
      [ "$new" -gt 0 ] && { echo "[matrix] NEW findings ($tag):"; sed 's/^/    /' "$OUT/$tag.new"; }
    fi
    echo "[matrix] $tag: $n findings, $new not in allow-list"
    [ "$new" -gt 0 ] && fail=1
  done
done
exit $fail
