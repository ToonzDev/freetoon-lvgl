#!/bin/sh
# Switch the Toon's OT data path between two topologies.
#
#   off        "Direct" in toonui. Original Toon behaviour: happ_thermstat
#              owns /dev/ttymxc0 directly, no bridge. OTGW set to GW=1
#              (relay master traffic). Default. Boiler flow/return temps
#              come from the patched happ_thermstat.
#
#   proxy      REMOVED (2026-11-18): quby_bridge between happ_thermstat and
#              the keteladapter pinned the UART at 4800 baud and broke
#              OpenTherm for some boiler modules ("ketelmodule niet
#              gevonden"). A "proxy" request is treated as off.
#
#   wireless   quby_bridge in active mode: bind-mounts a PTY and FAKES
#              keteladapter responses, forwarding OT writes to OTGW
#              over HTTP. OTGW set to GW=2 (operate without thermostat).
#              Setpoint write path still blocked at OTGW firmware level
#              (HTTP CS=/CH= overrides not driving boiler). Keep for
#              future RE work; do not use for daily heating.
#
# Called from toonui's OT Bridge Apply button: /mnt/data/ot_mode_switch.sh off|wireless
#
# Survives reboot via the inittab edit (kill -HUP 1 re-reads it).
set -e
MODE="${1:-off}"

log() { echo "[$(date +%H:%M:%S)] $*"; }

# OTGW address: $OTGW_HOST, else otgw_host from toonui.cfg. No built-in
# default any more: it used to fall back to the developer's test OTGW
# (192.168.99.21), and quby_bridge got no -o at all, so wireless mode
# talked to that address on every Toon.
if [ -z "${OTGW_HOST:-}" ]; then
    OTGW_HOST=$(sed -n 's/^otgw_host=//p' /mnt/data/toonui.cfg 2>/dev/null | head -n 1 | tr -d ' \r\n')
fi
# Only host/IP characters: the value ends up in /etc/inittab.
case "$OTGW_HOST" in *[!A-Za-z0-9.:-]*) log "ignoring invalid OTGW host '$OTGW_HOST'"; OTGW_HOST="" ;; esac

set_otgw_cmd() {
    [ -n "$OTGW_HOST" ] || return 0
    log "OTGW <- $1"
    /usr/bin/curl -s --max-time 5 -X POST \
        -H 'Content-Type: application/json' \
        -d "{\"command\":\"$1\"}" \
        "http://$OTGW_HOST/api/v0/otgw/command" > /dev/null || true
}
set_otgw_setting() {
    [ -n "$OTGW_HOST" ] || return 0
    log "OTGW persist: $1=$2"
    /usr/bin/curl -s --max-time 5 -X POST \
        -H 'Content-Type: application/json' \
        -d "{\"name\":\"$1\",\"value\":\"$2\"}" \
        "http://$OTGW_HOST/api/v0/settings" > /dev/null || true
}

# Correct ordering matters: kill -HUP 1 must come BEFORE killing quby_bridge (qbri),
# otherwise init re-spawns the bridge using the OLD inittab line (we saw
# this hit empirically — bridge starting in proxy mode despite a wireless
# flip). Also need a real sleep after the inittab swap so init's SIGHUP
# handler actually finishes re-reading the file before we kill anything.
apply_mode_swap() {
    local new_line="$1"     # inittab line to set, "" to remove qbri
    [ -f /etc/inittab ] || return 0

    if [ -x /mnt/data/inittab_edit.sh ]; then
        if [ -n "$new_line" ]; then
            /mnt/data/inittab_edit.sh upsert qbri "$new_line"
        else
            /mnt/data/inittab_edit.sh drop qbri
        fi
    else
        cp -p /etc/inittab /etc/inittab.bak 2>/dev/null || true
        grep -v '^qbri:' /etc/inittab > /etc/inittab.new 2>/dev/null || true
        [ -n "$new_line" ] && echo "$new_line" >> /etc/inittab.new
        if [ -s /etc/inittab.new ] && [ "$(wc -l < /etc/inittab.new 2>/dev/null || echo 0)" -ge 15 ]; then
            sync; mv -f /etc/inittab.new /etc/inittab; sync
        else
            rm -f /etc/inittab.new 2>/dev/null || true
            log "ERROR: inittab verification failed! Original inittab preserved."
            return 1
        fi
        kill -HUP 1 2>/dev/null || telinit q 2>/dev/null || true
    fi
    sleep 2                 # init re-reads inittab
    # killall first: pkill does not exist on Toon 1 (busybox there has killall only)
    killall -9 quby_bridge 2>/dev/null || pkill -9 -x quby_bridge 2>/dev/null || true
    sleep 1
    umount -l /dev/ttymxc0 2>/dev/null || true
    sleep 1
    killall -9 happ_thermstat 2>/dev/null || pkill -9 happ_thermstat 2>/dev/null || true
    sleep 1
    # Second SIGHUP after the kills so init definitely spawns any new
    # respawn entries (qbri was empirically not spawning when going
    # off→wireless with only the pre-kill HUP). Cheap belt-and-braces.
    kill -HUP 1
}

# Wireless without an OTGW is a Toon that never heats: quby_bridge answers
# for the keteladapter, so happ_thermstat's heat demand never reaches the
# real boiler module (field report: on/off warm-air heater stayed off).
if [ "$MODE" = wireless ] && [ -z "$OTGW_HOST" ]; then
    log "ERROR: wireless mode needs an OTGW host (otgw_host in toonui.cfg) - switching to off instead"
    MODE=off
fi

case "$MODE" in
off|wired|proxy)   # legacy `wired`; proxy was removed -> off
    log "switching to OFF mode (no bridge, original keteladapter behaviour)"
    set_otgw_cmd      "GW=1"
    set_otgw_setting  "otgwcommands" "GW=1"
    apply_mode_swap ""
    log "off mode applied — heat resumes in ~15s"
    ;;
wireless)
    log "switching to WIRELESS mode (bridge fakes keteladapter, OTGW drives boiler)"
    set_otgw_cmd      "GW=2"
    set_otgw_setting  "otgwcommands" "GW=2"
    apply_mode_swap "qbri:345:respawn:/mnt/data/quby_bridge -m active -o $OTGW_HOST >> /var/volatile/tmp/quby_bridge.log 2>&1"
    log "wireless mode applied — happ handshake takes 45-60s, then writes via port 25238"
    ;;
*)
    echo "usage: $0 off|wireless" >&2
    exit 1
    ;;
esac
