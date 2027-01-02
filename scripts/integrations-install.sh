#!/bin/sh
# integrations-install.sh — pulls an integration from the freetoon-integrations
# catalog, drops it in /mnt/data/integrations/<id>/, wires an inittab respawn
# row, HUPs init (on ReToon: a respawn loop instead, see RETOON below). Also
# handles uninstallation (remove/uninstall).
# Called by toonui's Marketplace screen via system().
#
# Usage:
#   integrations-install.sh <integration-id>
#   integrations-install.sh install <integration-id>
#   integrations-install.sh remove <integration-id> [--purge]
#   integrations-install.sh uninstall <integration-id> [--purge]
#     An app may keep data that must outlive a reinstall (ToonChat: its identity
#     key, so its chat id stays the same) in /mnt/data/integrations-data/<id>/.
#     A remove leaves that folder; --purge deletes it as well.
#   integrations-install.sh rewire <integration-id>   (installed app: new-style inittab row)
#   integrations-install.sh run <integration-id>      (what the inittab row runs)

set -eu

CATALOG_URL=https://raw.githubusercontent.com/ToonzDev/freetoon-integrations/main/catalog/index.json
INTEGRATIONS_DIR=/mnt/data/integrations
DATA_DIR=/mnt/data/integrations-data     # app data kept on remove (see Usage)
LOG=/var/volatile/tmp/integration_install.log

log()  { echo "$(date '+%F %T') $*" | tee -a "$LOG"; }
die()  { log "ERROR: $*"; exit 1; }

# run <integration-id>: the inittab row of every app runs this, so each line
# of the app's log gets a date and time in front (BACKLOG #79). Lines that
# already start with one (some apps stamp their own) are kept as they are.
# The row stays short on purpose: sysvinit refuses a process field over 127
# characters ("process field too long"), so binary and log are looked up here.
if [ "${1:-}" = "run" ]; then
    RID="${2:-}"
    case "$RID" in ""|*[!a-zA-Z0-9_-]*) echo "run: bad id '$RID'" >&2; sleep 30; exit 1 ;; esac
    RBIN=$(sed -n 's/.*"binary":[ ]*"\([^"]*\)".*/\1/p' "$INTEGRATIONS_DIR/$RID/manifest.json" 2>/dev/null | head -n 1)
    BINP="$INTEGRATIONS_DIR/$RID/$RBIN"
    LOGP="/var/volatile/tmp/integration-$RID.log"
    [ -n "$RBIN" ] && [ -x "$BINP" ] || { sleep 30; exit 1; }   # missing: don't let init respawn it in a tight loop
    # An app taken out of the catalog is not started any more (it may be
    # gone for a reason); the user removes it in the Marketplace, which shows
    # it as "Niet meer in de catalogus". The list is written by toonui after
    # each successful catalog fetch (app_updates.c); without it (never
    # fetched, offline) every app starts as before. An app installed by hand
    # (install-local.sh, a .local marker) is never in the catalog: it starts.
    # Checked again every hour (init / the ReToon loop restart this).
    CATIDS=/mnt/data/integrations-catalog.ids
    if [ -s "$CATIDS" ] && [ ! -e "$INTEGRATIONS_DIR/$RID/.local" ] && ! grep -qx "$RID" "$CATIDS"; then
        echo "$(date '+%Y-%m-%d %H:%M:%S') '$RID' is no longer in the catalog: not started (remove it in the Marketplace)" >> "$LOGP"
        sleep 3600
        exit 0
    fi
    "$BINP" 2>&1 | while IFS= read -r l; do
        case "$l" in
            20[0-9][0-9]-*|\[20[0-9][0-9]-*) printf '%s\n' "$l" ;;
            *) printf '%s %s\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$l" ;;
        esac
    done >> "$LOGP"
    exit 0
fi

ACTION="install"
if [ "${1:-}" = "remove" ] || [ "${1:-}" = "uninstall" ]; then
    ACTION="remove"
    ID="${2:-}"
    PURGE=0
    [ "${3:-}" = "--purge" ] && PURGE=1
elif [ "${1:-}" = "install" ]; then
    ACTION="install"
    ID="${2:-}"
elif [ "${1:-}" = "rewire" ]; then
    ACTION="rewire"
    ID="${2:-}"
else
    ID="${1:-}"
fi

[ -n "$ID" ] || die "usage: $0 [install|remove|uninstall|rewire] <integration-id> [--purge]"
# The id names folders that get rm -rf'd: letters, digits, '-' and '_' only (no '/', no '..').
case "$ID" in
    *[!A-Za-z0-9_-]*|-*) die "invalid integration id '$ID'" ;;
esac

# Inittab row ids for this integration:
#   ROW_ID    current: 'i' + 3 hex chars of md5(id) - never collides with stock daemons
#   V105_ID   1.0.5:   'i' + first 3 alnum chars of id (e.g. itel, isto)
#   LEGACY_ID <=1.0.4: first 4 alnum chars of id (e.g. tele, stoc)
# Old-style rows are cleaned up on install and remove. A row is only ever dropped
# when its command points into THIS integration's own directory (OWN_DIR), so
# stock rows and other integrations sharing a short id are never touched.
HEX3=$(printf "%s" "$ID" | md5sum | tr -dc '0-9a-f' | cut -c1-3)
[ -n "$HEX3" ] || die "md5sum unavailable - cannot derive inittab row id"
ROW_ID="i${HEX3}"
V105_ID="i$(echo "$ID" | tr -dc 'a-zA-Z0-9' | cut -c1-3)"
LEGACY_ID=$(echo "$ID" | tr -dc 'a-zA-Z0-9' | cut -c1-4)
OWN_DIR="$INTEGRATIONS_DIR/$ID/"
RUN_PAT="integrations-install.sh run $ID"   # the row / runner since #79

# Kill every process whose command line contains $1 (pkill -f replacement:
# pkill does not exist on Toon 1). Skips this script's own process.
kill_cmdline() {
    for _d in /proc/[0-9]*; do
        _p=${_d#/proc/}
        [ "$_p" = "$$" ] && continue
        _c=$( { tr '\0' ' ' < "$_d/cmdline"; } 2>/dev/null ) || continue
        case "$_c" in *"$1"*) kill -9 "$_p" 2>/dev/null || true ;; esac
    done
}

# Remove every row (current, 1.0.5-style, legacy) that runs a binary from OWN_DIR.
drop_own_rows() {
    if [ -x /mnt/data/inittab_edit.sh ]; then
        for _rid in "$ROW_ID" "$V105_ID" "$LEGACY_ID"; do
            [ -n "$_rid" ] || continue
            grep -q "^${_rid}:" /etc/inittab 2>/dev/null || continue
            /mnt/data/inittab_edit.sh drop_safe "$_rid" "$OWN_DIR" || return 1
            /mnt/data/inittab_edit.sh drop_safe "$_rid" "$RUN_PAT" || return 1
        done
    else
        cp -p /etc/inittab /etc/inittab.bak 2>/dev/null || true
        awk -v id1="$ROW_ID" -v id2="$V105_ID" -v id3="$LEGACY_ID" -v own="$OWN_DIR" -v run="$RUN_PAT" '
            (index($0, id1 ":") == 1 || index($0, id2 ":") == 1 || (id3 != "" && index($0, id3 ":") == 1)) \
                && (index($0, own) > 0 || index($0, run) > 0) { next }
            { print $0 }
        ' /etc/inittab > /etc/inittab.new 2>/dev/null || true
        if [ -s /etc/inittab.new ] && [ "$(wc -l < /etc/inittab.new 2>/dev/null || echo 0)" -ge 15 ]; then
            sync; mv -f /etc/inittab.new /etc/inittab; sync
        else
            rm -f /etc/inittab.new 2>/dev/null || true
            log "ERROR: inittab verification failed! Original inittab preserved."
            return 1
        fi
    fi
}

# ReToon OS (#121): BusyBox init (no runlevels, its own inittab format) with
# /etc in RAM, so no inittab rows at all. FreeToon's boot script
# (scripts/retoon/99-freetoon.sh) runs each installed app in a respawn loop
# and marks it with /run/freetoon-app-loop.<id>; a loop ends by itself once
# the app's manifest is gone. The marker is also why every ReToon path below
# skips drop_own_rows / inittab_edit.sh.
RETOON=0
[ -e /etc/retoon-version ] && RETOON=1
LOOP_MARK="/run/freetoon-app-loop.$ID"

# An app that put more on the Toon than its own folder (the Matter Bridge:
# Node.js) brings an uninstall.sh, which takes that off again. Called after
# the app's processes are stopped and before its folder goes; its result does
# not stop the removal.
run_uninstall_hook() {
    _h="$INTEGRATIONS_DIR/$ID/uninstall.sh"
    [ -f "$_h" ] || return 0
    log "running uninstall.sh of '$ID'"
    if [ "$PURGE" = 1 ]; then set -- --purge; else set --; fi
    ( cd / && sh "$_h" "$@" ) >> "$LOG" 2>&1 </dev/null || log "uninstall.sh of '$ID' failed - going on"
}

# ReToon: the app's own respawn loop, for an app installed after boot
start_retoon_loop() {
    [ -e "$LOOP_MARK" ] && return 0          # the boot script's loop runs it
    : > "$LOOP_MARK"
    # The id is an argument ($1), so this loop's command line does not hold
    # "integrations-install.sh run <id>" (RUN_PAT): kill_cmdline "$RUN_PAT"
    # on a later update stops the app, not the loop.
    nohup /bin/sh -c 'while [ ! -e /run/freetoon-to-retoon ] && [ -f "/mnt/data/integrations/$1/manifest.json" ]; do
            /bin/sh /mnt/data/integrations-install.sh run "$1"; sleep 5
        done; rm -f "/run/freetoon-app-loop.$1"' freetoon-app-loop "$ID" \
        </dev/null >/dev/null 2>&1 &
    log "ReToon: started the respawn loop for '$ID'"
}

# =====================================================================
# UNINSTALL ACTION
# =====================================================================
if [ "$ACTION" = "remove" ] && [ "$RETOON" = 1 ]; then
    log "uninstalling integration '$ID' (ReToon)..."
    rm -f "$INTEGRATIONS_DIR/$ID/manifest.json"   # ends its respawn loop
    kill_cmdline "$RUN_PAT"
    kill_cmdline "$OWN_DIR"
    run_uninstall_hook
    rm -rf "$INTEGRATIONS_DIR/$ID"
    rm -f "/var/volatile/tmp/integration-$ID.log"
    if [ "$PURGE" = 1 ]; then rm -rf "$DATA_DIR/$ID"; log "removed the data of '$ID' too"; fi
    log "uninstalled '$ID' successfully"
    exit 0
fi
if [ "$ACTION" = "remove" ]; then
    log "uninstalling integration '$ID'..."
    drop_own_rows || die "could not remove inittab rows for '$ID' - integration files left in place"
    kill_cmdline "$RUN_PAT"
    kill_cmdline "$OWN_DIR"
    kill -HUP 1 2>/dev/null || telinit q 2>/dev/null || true
    run_uninstall_hook
    rm -rf "$INTEGRATIONS_DIR/$ID"
    rm -f "/var/volatile/tmp/integration-$ID.log"
    if [ "$PURGE" = 1 ]; then rm -rf "$DATA_DIR/$ID"; log "removed the data of '$ID' too"; fi
    log "uninstalled '$ID' successfully"
    exit 0
fi

# =====================================================================
# REWIRE ACTION (FreeToon update): an installed app's row in the new form
# =====================================================================
if [ "$ACTION" = "rewire" ]; then
    [ "$RETOON" = 1 ] && exit 0                  # no inittab rows on ReToon
    [ -f "$INTEGRATIONS_DIR/$ID/manifest.json" ] || exit 0
    if grep -q "^${ROW_ID}:2345:respawn:/bin/sh /mnt/data/integrations-install.sh run ${ID}\$" /etc/inittab 2>/dev/null; then
        exit 0                                   # already the new form: leave it running
    fi
    log "rewiring '$ID' (date/time in its log)"
fi

# =====================================================================
# INSTALL ACTION
# =====================================================================
if [ "$ACTION" = "install" ]; then
log "fetching catalog..."
CATALOG=$(curl -fsSL --max-time 20 "$CATALOG_URL" 2>/dev/null || true)

URL=""
if [ -n "$CATALOG" ]; then
    # Brittle but jq-free: pull the URL field of the matching id from catalog text
    URL=$(printf '%s' "$CATALOG" | tr '\n' ' ' \
            | sed -n "s/.*\"id\":[ ]*\"$ID\"[^}]*\"url\":[ ]*\"\\([^\"]*\\)\".*/\\1/p")
fi

if [ -n "$URL" ]; then
    log "installing '$ID' from $URL"
    # RAM on stock and ReToon; not /tmp, whose symlink is broken on some Toons.
    mkdir -p /var/volatile/tmp 2>/dev/null || true
    TGZ=/var/volatile/tmp/integration.$$.tgz
    STAGE="$INTEGRATIONS_DIR/.$ID.new"
    rm -rf "$STAGE"
    curl -fsSL --max-time 60 "$URL" -o "$TGZ" || { rm -f "$TGZ"; die "tarball fetch failed"; }
    # Only plain paths inside the app's folder (as ReToon's toon-apps checks).
    LIST=$(tar -tzf "$TGZ" 2>/dev/null) || { rm -f "$TGZ"; die "tarball damaged"; }
    if printf '%s\n' "$LIST" | grep -q -e '^/' -e '\.\.'; then
        rm -f "$TGZ"; die "tarball has paths outside the app folder - refused"
    fi
    # Room on /mnt/data (a Toon 1 has ~12 MB free): the unpacked size plus
    # 1 MB margin, checked BEFORE anything is written, so a full disk never
    # leaves a half-unpacked (new) or half-overwritten (update) app.
    NEED_KB=$(tar -tzvf "$TGZ" 2>/dev/null | awk '{ s += $3 } END { printf "%d", s / 1024 + 1024 }')
    # df on the folder itself: create it first. On a Toon that never had an app it did not
    # exist yet, df failed, the free space read as 0 and EVERY install was refused with "not
    # enough room" (1.0.33-1.0.35, user report on a Toon 2 with 1.3 GB free). "Available" is
    # the third field from the end, also when busybox wraps a long device name onto a line of
    # its own. When the free space cannot be read, the install goes on (logged).
    mkdir -p "$INTEGRATIONS_DIR" 2>/dev/null
    FREE_KB=$(df -k "$INTEGRATIONS_DIR" 2>/dev/null | awk 'NR > 1 && NF >= 4 { v = $(NF-2) } END { print v }')
    case "$FREE_KB" in ''|*[!0-9]*)
        FREE_KB=$(df -k /mnt/data 2>/dev/null | awk 'NR > 1 && NF >= 4 { v = $(NF-2) } END { print v }') ;;
    esac
    case "$FREE_KB" in ''|*[!0-9]*) log "free space on /mnt/data unknown - not checked"; FREE_KB=-1 ;; esac
    if [ "$FREE_KB" -ge 0 ] && [ "$FREE_KB" -lt "${NEED_KB:-1024}" ]; then
        rm -f "$TGZ"
        die "not enough room on /mnt/data for '$ID': needs ${NEED_KB} kB, ${FREE_KB} kB free - nothing changed"
    fi
    # Unpack next to the app's folder; only when that worked, move the files
    # in one by one (a rename on the same disk: no extra room, each file
    # whole). Files the app keeps itself (settings, state) stay as they are.
    mkdir -p "$STAGE" || { rm -f "$TGZ"; die "cannot create $STAGE"; }
    if ! ( cd "$STAGE" && tar xzf "$TGZ" ); then
        rm -rf "$STAGE" "$TGZ"
        die "tarball extract failed - the installed version (if any) is unchanged"
    fi
    rm -f "$TGZ"
    [ -f "$STAGE/manifest.json" ] || { rm -rf "$STAGE"; die "no manifest.json in package - nothing changed"; }
    mkdir -p "$INTEGRATIONS_DIR/$ID"
    ( cd "$STAGE" && find . -type d ) | while IFS= read -r d; do
        mkdir -p "$INTEGRATIONS_DIR/$ID/$d"
    done
    ( cd "$STAGE" && find . ! -type d ) | while IFS= read -r f; do
        mv -f "$STAGE/$f" "$INTEGRATIONS_DIR/$ID/$f" || exit 1
    done || { rm -rf "$STAGE"; die "could not move the new files in place"; }
    rm -rf "$STAGE"
    rm -f "$INTEGRATIONS_DIR/$ID/.local"      # from the catalog now, not a hand install
    sync
elif [ "$ID" = "temperaturelogger" ]; then
    log "using bundled profile for temperaturelogger"
    mkdir -p "$INTEGRATIONS_DIR/$ID"
    cat > "$INTEGRATIONS_DIR/$ID/manifest.json" <<'EOF'
{
  "id": "temperaturelogger",
  "name": "Temperature Logger",
  "version": "1.0.0",
  "binary": "temperaturelogger",
  "args": [],
  "service_id": "temperatureLogger",
  "tile": {
    "title": "Temperatuur",
    "color": "0x3388ff",
    "icon": "flame",
    "value_field": "room_temp",
    "value_unit": "°C",
    "subtitle_field": "summary",
    "subtitle_unit": ""
  },
  "detail_screen": {
    "type": "chart_24h",
    "title": "Temperatuurlog afgelopen 24 uur",
    "y_unit": "°C",
    "series": [
      { "name": "Kamer", "color": "0x3388ff", "live_field": "room_temp", "data_file": "actualTempReading24H.txt" },
      { "name": "Setpoint", "color": "0xff4444", "live_field": "setpoint", "data_file": "actualTempSetpoint24H.txt" },
      { "name": "Buiten", "color": "0xffbb00", "live_field": "outside_temp", "data_file": "actualTempBuienradar24H.txt" }
    ]
  },
  "description": "Logt actuele kamertemperatuur, setpoint en buitentemperatuur over 24 uur en toont een interactieve 24-uurs grafiek.",
  "license": "MIT"
}
EOF
    cat > "$INTEGRATIONS_DIR/$ID/temperaturelogger" <<'EOF'
#!/bin/sh
trap "exit 0" TERM INT
while true; do
    sleep 3600 &
    wait $!
done
EOF
    chmod +x "$INTEGRATIONS_DIR/$ID/temperaturelogger"
else
    die "integration '$ID' not in catalog and no local bundled profile found"
fi

fi   # install: download

[ -f "$INTEGRATIONS_DIR/$ID/manifest.json" ] || die "no manifest.json in package"
chmod +x "$INTEGRATIONS_DIR/$ID"/* 2>/dev/null || true
# Older packages were tarred from a Windows checkout as 0777 uid 1000, and
# root's tar keeps that. These binaries are respawned by init as root, so
# make them root-owned and not group/world-writable whatever the tarball says.
chown -R 0:0 "$INTEGRATIONS_DIR/$ID" 2>/dev/null || true
chmod -R go-w "$INTEGRATIONS_DIR/$ID" 2>/dev/null || true

BIN=$(sed -n 's/.*"binary":[ ]*"\([^"]*\)".*/\1/p' "$INTEGRATIONS_DIR/$ID/manifest.json")
# An app that only draws a tile (#187, plugin-sdk) has no program to run: no row, no loop.
if [ -z "$BIN" ] && ls "$INTEGRATIONS_DIR/$ID/$ID"_tile.*.so >/dev/null 2>&1; then
    if [ "$RETOON" = 0 ] && grep -q "$RUN_PAT\$\|$OWN_DIR" /etc/inittab 2>/dev/null; then    # an older version had one
        drop_own_rows || die "could not clean up existing inittab rows for '$ID'"
        kill -HUP 1 2>/dev/null || telinit q 2>/dev/null || true
    fi
    kill_cmdline "$OWN_DIR"
    log "installed (a tile only, no program)"
    exit 0
fi
[ -n "$BIN" ] || die "manifest missing binary field"
[ -x "$INTEGRATIONS_DIR/$ID/$BIN" ] || die "binary '$BIN' missing or not executable"

LOG_PATH="/var/volatile/tmp/integration-$ID.log"

if [ "$RETOON" = 1 ]; then
    # stop the running instance: its loop starts the new binary; a new app
    # gets its own loop
    kill_cmdline "$INTEGRATIONS_DIR/$ID/$BIN"
    if [ -e "$LOOP_MARK" ]; then
        kill_cmdline "$RUN_PAT"
    fi
    start_retoon_loop
    log "installed (ReToon) - integration logs at $LOG_PATH"
    exit 0
fi

ROW="$ROW_ID:2345:respawn:/bin/sh /mnt/data/integrations-install.sh run $ID"

log "wiring inittab row '$ROW_ID' -> $BIN"
# Drop this integration's own rows (current + 1.0.5-style + legacy ids) first.
drop_own_rows || die "could not clean up existing inittab rows for '$ID'"
# Any row still using ROW_ID belongs to another integration (md5 prefix collision):
# refuse rather than overwrite it.
if grep -q "^${ROW_ID}:" /etc/inittab 2>/dev/null; then
    die "inittab row id '$ROW_ID' already used by another entry - not overwriting it"
fi
if [ -x /mnt/data/inittab_edit.sh ]; then
    /mnt/data/inittab_edit.sh upsert "$ROW_ID" "$ROW"
else
    cp -p /etc/inittab /etc/inittab.bak 2>/dev/null || true
    cp /etc/inittab /etc/inittab.new 2>/dev/null || true
    echo "$ROW" >> /etc/inittab.new
    if [ -s /etc/inittab.new ] && [ "$(wc -l < /etc/inittab.new 2>/dev/null || echo 0)" -ge 15 ]; then
        sync; mv -f /etc/inittab.new /etc/inittab; sync
    else
        rm -f /etc/inittab.new 2>/dev/null || true
        log "ERROR: inittab verification failed! Original inittab preserved."
    fi
fi

# Stop the running instance so init respawns the freshly installed binary.
kill_cmdline "$RUN_PAT"
kill_cmdline "$INTEGRATIONS_DIR/$ID/$BIN"
kill -HUP 1 2>/dev/null || telinit q 2>/dev/null || true
log "installed - integration logs at $LOG_PATH"
log "toonui will pick up the new BoxTalk service on its next subscribe cycle."
