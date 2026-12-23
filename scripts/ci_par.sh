#!/bin/sh
# Run shell commands side by side (as many as CPU cores; CI_PAR_JOBS overrides) and print each one's output
# in its own group, in the order given. Exit 1 when any command fails (its output is then shown in full).
# Usage: scripts/ci_par.sh 'cmd one' 'cmd two' ...
#
# Every command runs in its own fresh temp dir, with TOONUI_DATA_DIR pointing at it and SIM_ANIM=0, so two
# simulator tests never share a config file. A command that needs a fixed path (the radar tests use
# /tmp/toonui_radar*.gif, the update test /tmp/sim_update_*) must NOT be run through this script next to
# another one that uses the same path.
set -u
if [ "${1:-}" = "--one" ]; then            # internal: run command number $3 from the work dir $2
  tmp=$2; n=$3
  d=$(mktemp -d "$tmp/run.XXXXXX")
  ( cd "$d" && TOONUI_DATA_DIR="$d" SIM_ANIM=0 sh -c "$(cat "$tmp/$n.cmd")" ) >"$tmp/$n.log" 2>&1
  echo $? >"$tmp/$n.rc"
  exit 0
fi
[ $# -gt 0 ] || { echo "usage: ci_par.sh 'cmd' ..."; exit 2; }
tmp=$(mktemp -d)
n=0
for c in "$@"; do n=$((n + 1)); printf '%s' "$c" >"$tmp/$n.cmd"; done
jobs=${CI_PAR_JOBS:-$( (nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 2) | head -1)}
seq 1 "$n" | xargs -P "$jobs" -I{} sh "$0" --one "$tmp" {}
rc=0; i=0
for c in "$@"; do
  i=$((i + 1))
  r=$(cat "$tmp/$i.rc" 2>/dev/null || echo 1)
  if [ "$r" = 0 ]; then
    echo "::group::ok     $c"; cat "$tmp/$i.log"; echo "::endgroup::"
  else
    rc=1
    echo "::error title=ci_par::FAILED (exit $r): $c"
    cat "$tmp/$i.log"
  fi
done
rm -rf "$tmp"
exit $rc
