#!/bin/sh
# Time edges: the simulator's `timetest` across midnight, the switch to and from summer time, New Year and a
# leap day, in the Toon's time zone (Europe/Amsterdam).
# Usage: scripts/time_edges.sh <toonui-sim binary> [edge ...]
# Needs libfaketime (apt install faketime). Each edge starts the clock 10 s before it and lets it run; the
# sim's timetest then checks the clock and date on the home and dim screens and opens every screen once.
#
# The start is given as an offset in seconds from now (FAKETIME="-123456"), not as a local time: the hour after
# 02:00 on the last Sunday of October comes twice, and an offset picks the first one without doubt.
# Exit 1 when an edge fails, 2 when libfaketime is missing.
set -u
BIN=${1:?usage: time_edges.sh <toonui-sim binary> [edge ...]}; shift
LIB=$(find /usr/lib /usr/local/lib -name 'libfaketime.so.1' 2>/dev/null | grep -v MT | head -1)
[ -n "$LIB" ] || { echo "time_edges: libfaketime not found (apt install faketime)"; exit 2; }

# name and the moment 10 s before the edge, in UTC
EDGES="midnight=2026-06-15T21:59:50
summer_time_on=2026-03-29T00:59:50
summer_time_off=2026-10-25T00:59:50
new_year=2026-12-31T22:59:50
leap_day=2028-02-28T22:59:50"
[ $# -gt 0 ] && WANT=" $* " || WANT=""

rc=0
for e in $EDGES; do
  name=${e%%=*}; at=${e#*=}
  [ -n "$WANT" ] && case "$WANT" in *" $name "*) ;; *) continue ;; esac
  off=$(( $(date -u -d "$(echo "$at" | tr T ' ')" +%s) - $(date +%s) ))
  [ "$off" -ge 0 ] && off="+$off"                     # libfaketime reads "123" as a date, "+123" as an offset
  d=$(mktemp -d)
  # ASan wants to be the first library; libfaketime comes before it here, which is fine for this test.
  if TZ=Europe/Amsterdam FAKETIME="$off" LD_PRELOAD="$LIB" ASAN_OPTIONS=verify_asan_link_order=0 \
     TOONUI_DATA_DIR="$d" SIM_ANIM=0 SIM_LANG=${SIM_LANG:-nl} "$BIN" timetest "$name" >/dev/null 2>"$d/err"; then
    grep -a '^\[timetest\]' "$d/err" | tail -1
  else
    rc=1
    echo "time_edges: $name failed"
    grep -a '^\[timetest\]\|^\[log\]\|ERROR: Addr\|SUMMARY' "$d/err" | head -20
    grep -aq '^\[timetest\] .* checks' "$d/err" || tail -5 "$d/err"   # it stopped early: show how
  fi
  rm -rf "$d"
done
exit $rc
