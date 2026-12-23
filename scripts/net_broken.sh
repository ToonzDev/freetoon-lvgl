#!/bin/sh
# Broken network answers: the simulator's `nettest` once per kind of broken answer (scripts/net_broken.py).
# Usage: scripts/net_broken.sh <toonui-sim binary> [mode ...]
#
# toonui fetches through /usr/bin/curl (a fixed path in many places) and, for plain http://, over its own socket.
# So /usr/bin/curl must be the fake one for this run, and a local server answers the http:// hosts:
#   - in a container where /usr/bin/curl is missing (the freetoon-sim image) and we are root: it is written there;
#   - elsewhere (the CI runner): the script runs itself again under `sudo unshare -m`, in its own mount namespace,
#     with the fake bind-mounted over /usr/bin/curl. The rest of the machine keeps the real curl.
# Exit 1 when a mode fails, 2 when the fake curl cannot be put in place.
set -u
BIN=${1:?usage: net_broken.sh <toonui-sim binary> [mode ...]}; shift
HERE=$(cd "$(dirname "$0")" && pwd)
PY="$HERE/net_broken.py"
BIN=$(cd "$(dirname "$BIN")" && pwd)/$(basename "$BIN")

if [ "${NET_INNER:-}" != 1 ]; then
  FAKE=$(mktemp -d)/curl
  printf '#!/bin/sh\nexec python3 "%s" curl "$@"\n' "$PY" > "$FAKE"; chmod 755 "$FAKE"
  if [ ! -e /usr/bin/curl ] && [ "$(id -u)" = 0 ]; then
    cp "$FAKE" /usr/bin/curl
  elif grep -q net_broken.py /usr/bin/curl 2>/dev/null; then
    :                                                   # already the fake one
  elif command -v unshare >/dev/null && sudo -n true 2>/dev/null; then
    exec sudo -E unshare -m sh -c "mount --bind '$FAKE' /usr/bin/curl && NET_INNER=1 sh '$0' '$BIN' $*"
  else
    echo "net_broken: cannot put the fake curl at /usr/bin/curl (needs root in a container, or sudo + unshare)"
    exit 2
  fi
fi
grep -q net_broken.py /usr/bin/curl || { echo "net_broken: /usr/bin/curl is not the fake one"; exit 2; }

MODES=${*:-$(python3 "$PY" modes)}
PORT=${NET_PORT:-18431}
rc=0
for m in $MODES; do
  d=$(mktemp -d)
  NET_LOG="$d/requests"; export NET_LOG; : > "$NET_LOG"
  NET_BAD_MODE=$m python3 "$PY" serve "$PORT" & srv=$!
  sleep 0.5
  if NET_BAD_MODE=$m NET_PORT=$PORT HA_SIM_TOKEN=nettest.token.x HOMEY_SIM_KEY=nettest-key \
     TOONUI_DATA_DIR="$d" SIM_ANIM=0 SIM_LANG=${SIM_LANG:-nl} "$BIN" nettest "$m" >/dev/null 2>"$d/err"; then
    ns=$(grep -c '^server' "$NET_LOG"); nc=$(grep -c '^curl' "$NET_LOG")
    echo "$(grep -a '^\[nettest\] [a-z]*:' "$d/err" | tail -1); $ns server and $nc curl requests"
    if [ "$ns" = 0 ] || [ "$nc" = 0 ]; then
      rc=1; echo "net_broken: $m: no request to the server or no curl call: the test looks at nothing"
    fi
    # About 20 of each in a run. Far more means a fetcher asks again without waiting: on a Toon 1 every curl is a
    # fork, and Telegram once did 1500 in 20 s on an "ok" answer with nothing in it.
    if [ "$ns" -gt 150 ] || [ "$nc" -gt 150 ]; then
      rc=1; echo "net_broken: $m: $ns server and $nc curl requests: a fetcher asks again without waiting"
      sort "$NET_LOG" | uniq -c | sort -rn | head -3
    fi
    [ -n "${NET_VERBOSE:-}" ] && sort "$NET_LOG" | uniq -c | sort -rn | head -40
  else
    rc=1
    echo "net_broken: $m failed"
    grep -a '^\[nettest\]\|^\[log\]\|ERROR: Addr\|SUMMARY\|^    #[0-9]' "$d/err" | head -30
    grep -aq '^\[nettest\] [a-z]*:' "$d/err" || tail -5 "$d/err"   # it stopped early: show how
  fi
  kill "$srv" 2>/dev/null; wait "$srv" 2>/dev/null
  rm -rf "$d"
done
exit $rc
