#!/bin/sh
# FreeToon's ReToon pieces on the data partition (backlog #121).
#
#   freetoon-retoon.sh place [--if-toon-os] [--enable]
#   freetoon-retoon.sh remove
#   freetoon-retoon.sh version FILE
#   freetoon-retoon.sh install-retoon toon1|toon2
#   freetoon-retoon.sh start-retoon toon1|toon2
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
# "start-retoon" (#179) restarts into the ReToon that is on this Toon already:
# nothing is downloaded or updated. install-retoon always brings the newest
# image, and with a new one every few days that was nearly always a full
# install. It runs the same retoon.sh install, but without images.url and with a
# list of the files that are here now (files-<board>.sha256): retoon.sh then
# finds every file in place, and only does the parts that start it (Toon 2:
# boot.scr on the boot partition; Toon 1: the kernel partition, when it does not
# hold ReToon's kernel, and the U-Boot settings). So nothing here writes to the
# boot parts itself. retoon.sh and thermostat.awk are kept in
# /mnt/data/freetoon-retoon/installer/ after the first time (checked against the
# SHA-256 at every use): the next start needs no internet.
#
# Exit codes: 0 placed or up to date (or nothing to do), 1 failed,
# 2 the parked boot script is missing or damaged, 3 (--enable only) the
# Z-Wave driver /mnt/data/freetoon_zwave is missing. install-retoon: 1 when
# the installer could not be fetched or checked (else retoon.sh's own).
# start-retoon: the same, and 1 when ReToon is not complete on this Toon.
#
# FT_DATA (default /mnt/data), FT_TMP and FT_P3 are only for tests with a fake
# root.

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
RT_APP="${FT_TMP:-/var/volatile/tmp}/freetoon-retoon-app"
RT_KEEP="$DATA/freetoon-retoon/installer"
RT_TMP="${FT_TMP:-/tmp}"
RT_STATUS="$RT_TMP/retoon.status"   # what retoon.sh writes and FreeToon reads

rt_status() {   # state, text: same JSON as retoon.sh (7 steps)
    printf '{"state":"%s","step":0,"steps":7,"text":"%s"}\n' "$1" "$2" > "$RT_STATUS.tmp" &&
        mv -f "$RT_STATUS.tmp" "$RT_STATUS"
    say "$1: $2"
}

sum_ok() {   # file, checksum
    [ -s "$1" ] && [ "$(sha256sum "$1" | cut -d ' ' -f 1)" = "$2" ]
}

# ReToon's installer in $RT_APP (RAM), each file checked: the one kept from an
# earlier time, else downloaded. curl's own messages go to the log.
get_installer() {
    rm -rf "${RT_APP:?}"
    mkdir -p "$RT_APP" || { rt_status error "Cannot create $RT_APP."; return 1; }
    echo "$RT_SUMS" | while read -r sum f; do
        if ! sum_ok "$RT_KEEP/$f" "$sum" || ! cp "$RT_KEEP/$f" "$RT_APP/$f"; then
            rt_status working "Downloading the ReToon installer ($RT_TAG)" >&2    # stdout is the result
            curl -fsSL --connect-timeout 20 --retry 2 -o "$RT_APP/$f" "$RT_URL/$f" ||
                { echo "fetch $f"; break; }
        fi
        sum_ok "$RT_APP/$f" "$sum" || { echo "check $f"; break; }
    done > "$RT_APP/.result"
    if [ -s "$RT_APP/.result" ]; then
        what=$(head -n 1 "$RT_APP/.result")
        rm -rf "${RT_APP:?}"
        case "$what" in
            check*) rt_status error "The ReToon installer did not pass its check (${what#check }). Nothing was changed." ;;
            *)      rt_status error "Cannot download the ReToon installer. Is the Toon connected to the internet? Nothing was changed." ;;
        esac
        return 1
    fi
    rm -f "${RT_APP:?}/.result"
    # keep it for the next time; no room is no problem
    echo "$RT_SUMS" | while read -r sum f; do
        sum_ok "$RT_KEEP/$f" "$sum" && continue
        mkdir -p "$RT_KEEP" && cp "$RT_APP/$f" "$RT_KEEP/new.tmp" 2>/dev/null &&
            mv -f "$RT_KEEP/new.tmp" "$RT_KEEP/$f" || rm -f "${RT_KEEP:?}/new.tmp"
    done
    return 0
}

retoon_checks() {   # board, verb
    case "$1" in toon1|toon2) ;; *) say "$2: toon1 or toon2"; return 1 ;; esac
    [ -n "${FT_DATA:-}" ] && return 0       # a test
    [ -e /etc/retoon-version ] && { rt_status error "ReToon is already running."; return 1; }
    [ "$(id -u)" = 0 ] || { rt_status error "The installer must run as root."; return 1; }
    return 0
}

run_installer() {   # board
    echo "$1" > "$RT_TMP/retoon.board"
    rm -f "${RT_TMP:?}/retoon.request"
    exec sh "$RT_APP/retoon.sh" install
}

do_install_retoon() {
    board="${1:-}"
    retoon_checks "$board" install-retoon || return 1
    get_installer || return 1
    say "ReToon installer $RT_TAG ready and checked; starting retoon.sh install"
    run_installer "$board"
}

magic_of() { dd if="$1" bs=4 count=1 2>/dev/null | hexdump -v -e '1/1 "%02x"'; }

# The files of the ReToon that is here, as "sha256  name" lines on stdout.
# 1 when one is missing or clearly not what it should be.
retoon_here() {
    os="$DATA/toon-os"
    p3="${FT_P3:-/tmp/freetoon-p3}"
    if [ "$1" = toon1 ]; then
        set -- "$os/rootfs.squashfs" "$os/uImage-toon1-flash"
    else
        set -- "$os/rootfs.squashfs" "$os/boot.scr" "$p3/toon2-zImage" "$p3/toon2.dtb" "$p3/toon2-initrd.cpio.gz.u-boot"
    fi
    [ "$(magic_of "$1")" = 68737173 ] || { say "no good $1" >&2; return 1; }
    [ "$(magic_of "$2")" = 27051956 ] || { say "no good $2" >&2; return 1; }
    mounted=0
    if [ "$board" = toon2 ] && [ -z "${FT_P3:-}" ]; then
        mkdir -p "$p3" && mount -o ro /dev/mmcblk3p3 "$p3" || { say "the third partition cannot be read" >&2; return 1; }
        mounted=1
    fi
    rc=0
    for f in "$@"; do
        [ -s "$f" ] || { say "$f is missing" >&2; rc=1; break; }
        sum=$(sha256sum "$f" | cut -d ' ' -f 1)
        [ ${#sum} = 64 ] || { say "$f cannot be read" >&2; rc=1; break; }
        echo "$sum  ${f##*/}"
    done
    [ $mounted = 1 ] && umount "$p3"
    return $rc
}

do_start_retoon() {
    board="${1:-}"
    retoon_checks "$board" start-retoon || return 1
    rt_status working "Looking at the ReToon on this Toon"
    get_installer || return 1
    if ! retoon_here "$board" > "$RT_APP/files-$board.sha256"; then
        rt_status error "ReToon is not complete on this Toon. Nothing was changed."
        return 1
    fi
    # without images.url retoon.sh takes the list above and downloads nothing
    rm -f "${RT_APP:?}/images.url"
    say "starting the ReToon that is here:"
    cat "$RT_APP/files-$board.sha256"
    run_installer "$board"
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
    start-retoon) do_start_retoon "${2:-}" ;;
    *)       echo "usage: $0 place [--if-toon-os] [--enable] | remove | version FILE | install-retoon toon1|toon2 | start-retoon toon1|toon2" >&2; exit 1 ;;
esac
