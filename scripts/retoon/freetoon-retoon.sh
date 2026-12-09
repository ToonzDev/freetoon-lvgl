#!/bin/sh
# FreeToon's ReToon pieces on the data partition (backlog #121).
#
#   freetoon-retoon.sh place [--if-toon-os] [--enable]
#   freetoon-retoon.sh remove
#   freetoon-retoon.sh version FILE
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
#   - FreeToon's "Naar ReToon" right before it hands over to the ReToon app,
#     with --enable. The ReToon app's retoon.sh only writes rootfs.squashfs,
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
# Exit codes: 0 placed or up to date (or nothing to do), 1 failed,
# 2 the parked boot script is missing or damaged, 3 (--enable only) the
# Z-Wave driver /mnt/data/freetoon_zwave is missing.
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

do_remove() {
    [ -e "$DST" ] || [ -e "$TMP" ] || return 0
    data_rw || return 1
    rm -f "$DST" "$TMP" && sync && say "boot script removed from $DIR"
}

case "${1:-}" in
    place)   shift; do_place "$@" ;;
    remove)  do_remove ;;
    version) version_of "${2:-$SRC}" ;;
    *)       echo "usage: $0 place [--if-toon-os] [--enable] | remove | version FILE" >&2; exit 1 ;;
esac
