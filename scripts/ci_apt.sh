#!/bin/sh
# Install Ubuntu packages on a GitHub runner: three attempts, each with a time limit.
# Usage: sh scripts/ci_apt.sh <package> ...
#
# Normally this takes 5 to 35 s, but apt can also hang without an error: a retry alone does not help then (2026-12-28:
# 15 minutes, until the job's own limit cancelled it before one test had run). The limit grows, so that a slow mirror
# that does work gets its time; all three together stay under 11 minutes.
set -u
[ $# -gt 0 ] || { echo "usage: ci_apt.sh <package> ..."; exit 2; }
n=0
for limit in ${CI_APT_LIMITS:-90 180 300}; do
  n=$((n + 1))
  [ $n -gt 1 ] && sleep "${CI_APT_WAIT:-20}"
  # timeout as root: it has to be able to stop apt. The trap keeps this sh there until apt and dpkg are gone (after
  # 10 s by force), or they would hold the lock in the next attempt. dpkg --configure -a: after a stop halfway.
  sudo timeout -k 10 "$limit" sh -c '
    trap : TERM
    export DEBIAN_FRONTEND=noninteractive
    [ "$1" -gt 1 ] && dpkg --configure -a
    shift
    o="-qq -o Acquire::Retries=3 -o Acquire::http::Timeout=20 -o Acquire::https::Timeout=20 -o DPkg::Lock::Timeout=30"
    apt-get update $o && apt-get install -y --no-install-recommends $o "$@"
  ' ci_apt "$n" "$@" </dev/null && exit 0
  rc=$?
  if [ $rc -eq 124 ] || [ $rc -eq 137 ]; then echo "apt attempt $n: no result within $limit s, stopped"
  else echo "apt attempt $n failed (exit $rc)"; fi
done
echo "::error::could not install: $*"
exit 1
