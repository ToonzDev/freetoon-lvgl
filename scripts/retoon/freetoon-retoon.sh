#!/bin/sh
# FreeToon's ReToon pieces on the data partition (backlog #121).
#
#   freetoon-retoon.sh place [--if-toon-os] [--enable]
#   freetoon-retoon.sh remove
#   freetoon-retoon.sh version FILE
#   freetoon-retoon.sh install-retoon toon1|toon2
#
# install.sh parks the boot script for ReToon in /mnt/data/freetoon-retoon/
# (next to this helper) on the original software as well, because the data
# partition is the same under ReToon. "place" puts it into ReToon's boot
# script folder /mnt/data/toon-os/bootscripts/, where ReToon's
# S90toon-bootscripts starts it at every start. Callers:
#   - install.sh, on the original software with --if-toon-os (only when
#     ReToon was installed on this Toon before) and on ReToon itself;
#   - ui_launcher.sh at every FreeToon start on the original software, with
#     --if-toon-os (updates an existing one; never creates one);
#   - FreeToon's "Naar FreeToon op ReToon" right before install-retoon,
#     with --enable. ReToon's installer retoon.sh only writes rootfs.squashfs,
#     boot.scr, config/ and firmware/ in /mnt/data/toon-os and never touches
#     bootscripts/, so a script placed before the switch is there at the
#     first ReToon start.
#
# Rules:
#   - a boot script that is already there is only replaced by a NEWER one,
#     by the line "# freetoon-bootscript-version: N" (none = 0): an older
#     FreeToon never undoes a newer boot script;
#   - one switched off with chmod -x stays off (also when it is replaced),
#     except with --enable ("Naar ReToon": FreeToon must come up there);
#     deleting it switches FreeToon on ReToon off too (only "Naar ReToon"
#     creates a new one);
#   - written next to its place as a non-executable temporary file, synced,
#     then renamed: a power cut never leaves half a boot script;
#   - on ReToon /mnt/data is read-only unless remounted: done here.
# "remove" deletes the boot script (install.sh --uninstall): ReToon then
# starts its own UI again.
#
# "install-retoon" (original software, as root; FreeToon starts it in the
# background after "place --enable") installs ReToon and restarts into it,
# without the ReToon app from the ToonStore: it downloads ReToon's own
# installer (retoon.sh, thermostat.awk, images.url from the ReToon repo at
# the pinned release RT_TAG) into RAM, checks each file against the SHA-256
# below, and runs "retoon.sh install". retoon.sh fetches the newest ReToon
# image itself (images.url), takes over WiFi, the thermostat program and the
# Z-Wave keys, and restarts the Toon. Progress: /tmp/retoon.status (JSON,
# read by FreeToon), which retoon.sh writes too; log
# /var/volatile/tmp/toonui_retoon.log. A new ReToon installer release means:
# new RT_TAG and checksums here, tested on both Toons.
#
# Exit codes: 0 placed or up to date (or nothing to do), 1 failed,
# 2 the parked boot script is missing or damaged, 3 (--enable only) the
# Z-Wave driver /mnt/data/freetoon_zwave is missing. install-retoon: 1 when
# the installer could not be fetched or checked (else retoon.sh's own).
#
# FT_DATA (default /mnt/data) is only for tests with a fake root.

DATA="${FT_DATA:-/mnt/data}"
SRC="$DATA/freetoon-retoon/99-freetoon.sh"
DIR="$DATA/toon-os/bootscripts"
DST="$DIR/99-freetoon.sh"
TMP="$DIR/.99-freetoon.sh.tmp"

say() { echo "[freetoon-retoon] $*"; }

version_of() {
    v=$(sed -n 's/^# freetoon-bootscript-version: *\([0-9][0-9]*\).*/\1/p' "$1" 2>/dev/null | head -n 1)
    echo "${v:-0}"
}

# ReToon keeps /mnt/data read-only and remounts it only while saving.
data_rw() {
    [ -e /etc/retoon-version ] || return 0
    [ "$DATA" = /mnt/data ] || return 0
    if grep -q " /mnt/data [^ ]* ro[, ]" /proc/mounts 2>/dev/null; then
        mount -o remount,rw /mnt/data || { say "/mnt/data cannot be made writable"; return 1; }
    fi
    return 0
}

do_place() {
    if_toon_os=0; enable=0
    for a in "$@"; do
        case "$a" in
            --if-toon-os) if_toon_os=1 ;;
            --enable)     enable=1 ;;
            *) say "unknown option $a"; return 1 ;;
        esac
    done
    if [ "$if_toon_os" = 1 ] && [ ! -d "$DATA/toon-os" ]; then
        return 0                    # ReToon was never installed here
    fi
    # --if-toon-os (install.sh, ui_launcher.sh on the original software) only
    # keeps an existing boot script up to date; it never creates one. A user
    # who has ReToon installed and uses its own UI must not find FreeToon
    # taking over ReToon's screen after a FreeToon update: only "Naar ReToon"
    # (--enable) puts a new boot script in place. Deleting it is a valid way
    # to switch FreeToon on ReToon off.
    if [ "$if_toon_os" = 1 ] && [ "$enable" != 1 ] && [ ! -e "$DST" ]; then
        return 0
    fi
    if [ ! -s "$SRC" ] || ! sh -n "$SRC" 2>/dev/null; then
        say "no usable boot script at $SRC"
        return 2
    fi
    if [ "$enable" = 1 ] && [ ! -x "$DATA/freetoon_zwave" ]; then
        say "the Z-Wave driver $DATA/freetoon_zwave is missing"
        return 3
    fi
    sv=$(version_of "$SRC")
    mode=700
    if [ -e "$DST" ]; then
        dv=$(version_of "$DST")
        [ -x "$DST" ] || [ "$enable" = 1 ] || mode=600
        if [ "$dv" -ge "$sv" ]; then
            if [ "$enable" = 1 ] && [ ! -x "$DST" ]; then
                data_rw || return 1
                chmod 700 "$DST" || return 1
                sync
                say "boot script version $dv switched on"
            fi
            return 0                # as new or newer: keep it
        fi
    fi
    data_rw || return 1
    mkdir -p "$DIR" || { say "cannot create $DIR"; return 1; }
    rm -f "$TMP"
    if ! ( umask 077; cat "$SRC" > "$TMP" ) \
       || [ "$(wc -c < "$TMP" 2>/dev/null || echo -1)" -ne "$(wc -c < "$SRC")" ]; then
        rm -f "$TMP"
        say "cannot write $TMP (disk full?)"
        return 1
    fi
    chmod "$mode" "$TMP" && sync && mv -f "$TMP" "$DST" || { rm -f "$TMP"; say "cannot place $DST"; return 1; }
    sync
    if [ "$mode" = 600 ]; then
        say "boot script version $sv placed in $DIR (kept switched off)"
    else
        say "boot script version $sv placed in $DIR"
    fi
    return 0
}

# ReToon's installer, release 1.0.19 of ToonSoftwareCollective/ReToon
# (commit 7da3e09; includes "free stale toon-os files before the space check
# when low on space", #36).
RT_TAG=1.0.19
RT_URL="https://raw.githubusercontent.com/ToonSoftwareCollective/ReToon/$RT_TAG"
RT_SUMS="9834bcb14d339adb7e31a6f8c9c4d770bf0538724f6221288b97269b9890efe6  retoon.sh
6ee2addb0befbaa56e8f0be779d41bfbea23dab08032f704834dbcf6046a6452  thermostat.awk
e465e5e821e3331717d588994e426c00b1b096bdb9c7a1e6b04e0090533e6c1e  images.url"
RT_APP=/var/volatile/tmp/freetoon-retoon-app
RT_STATUS=/tmp/retoon.status        # what retoon.sh writes and FreeToon reads

rt_status() {   # state, text: same JSON as retoon.sh (7 steps)
    printf '{"state":"%s","step":0,"steps":7,"text":"%s"}\n' "$1" "$2" > "$RT_STATUS.tmp" &&
        mv -f "$RT_STATUS.tmp" "$RT_STATUS"
    say "$1: $2"
}

do_install_retoon() {
    board="${1:-}"
    case "$board" in toon1|toon2) ;; *) say "install-retoon: toon1 or toon2"; return 1 ;; esac
    [ -e /etc/retoon-version ] && { rt_status error "ReToon is already running."; return 1; }
    [ "$(id -u)" = 0 ] || { rt_status error "The installer must run as root."; return 1; }
    rt_status working "Downloading the ReToon installer ($RT_TAG)"
    rm -rf "$RT_APP"
    mkdir -p "$RT_APP" || { rt_status error "Cannot create $RT_APP."; return 1; }
    echo "$RT_SUMS" | while read -r sum f; do
        curl -fsSL --connect-timeout 20 --retry 2 -o "$RT_APP/$f" "$RT_URL/$f" ||
            { echo "fetch $f"; break; }
        [ "$(sha256sum "$RT_APP/$f" | cut -d ' ' -f 1)" = "$sum" ] || { echo "check $f"; break; }
    done > "$RT_APP/.result" 2>&1
    if [ -s "$RT_APP/.result" ]; then
        what=$(head -n 1 "$RT_APP/.result")
        rm -rf "$RT_APP"
        case "$what" in
            check*) rt_status error "The ReToon installer did not pass its check (${what#check }). Nothing was changed." ;;
            *)      rt_status error "Cannot download the ReToon installer. Is the Toon connected to the internet? Nothing was changed." ;;
        esac
        return 1
    fi
    rm -f "$RT_APP/.result"
    say "ReToon installer $RT_TAG fetched and checked; starting retoon.sh install"
    echo "$board" > /tmp/retoon.board
    rm -f /tmp/retoon.request
    exec sh "$RT_APP/retoon.sh" install
}

do_remove() {
    [ -e "$DST" ] || [ -e "$TMP" ] || return 0
    data_rw || return 1
    rm -f "$DST" "$TMP" && sync && say "boot script removed from $DIR"
}

case "${1:-}" in
    place)   shift; do_place "$@" ;;
    remove)  do_remove ;;
    version) version_of "${2:-$SRC}" ;;
    install-retoon) do_install_retoon "${2:-}" ;;
    *)       echo "usage: $0 place [--if-toon-os] [--enable] | remove | version FILE | install-retoon toon1|toon2" >&2; exit 1 ;;
esac
