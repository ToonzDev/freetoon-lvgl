#!/bin/sh
# freetoon-lvgl installer & updater.
#
# Replaces the stock Eneco qt-gui with the LVGL UI, sets up the boot picker
# so the user can always switch back, and turns on the VNC respawn so the
# Toon's screen is reachable remotely. Idempotent — re-run to upgrade.
#
# Usage:
#   1) Directly ON the Toon device:
#      sh ./install.sh                           # auto-detects model, uses local or downloads binaries
#      sh ./install.sh --download                # force download latest release from GitHub
#      sh ./install.sh --uninstall               # revert back to stock qt-gui
#
#   2) Remotely from a PC (via SSH):
#      TOON_HOST=192.168.x.x ./install.sh
#      ./install.sh --uninstall
#
# All optional integrations (HomeWizard P1 / WTR, Itho ventilation, Home
# Assistant) are OFF by default; flip them on later from Settings →
# Integrations on the Toon.

set -eu

TOON_HOST="${TOON_HOST:-toon}"
TOON_PASS="${TOON_PASS:-toon}"
TOON_USER="${TOON_USER:-root}"
HERE="$(cd "$(dirname "$0")" && pwd)"

# Detect if running ON the Toon directly (BusyBox, root, /etc/inittab, /mnt/data)
IS_LOCAL=0
if [ -f /etc/inittab ] && [ -d /mnt/data ] && { [ -f /etc/opkg/arch.conf ] || [ -d /qmf ]; }; then
    IS_LOCAL=1
fi

# Detect Toon model (Toon 1 vs Toon 2)
IS_TOON1=0
if [ -f /etc/opkg/arch.conf ] && ! grep -q nxt /etc/opkg/arch.conf 2>/dev/null; then
    IS_TOON1=1
fi

# ReToon OS (backlog #121): FreeToon's self-update runs this script on the
# Toon itself there too. ReToon has no /qmf, opkg or inittab rows for
# FreeToon; its boot script 99-freetoon.sh starts FreeToon, the Z-Wave
# driver and the apps. Only FreeToon's files in /mnt/data are replaced (the
# same partition as on the original software); see do_install / retoon_*.
# The board as ReToon's own scripts tell it (S61toon-zwaved).
IS_RETOON=0
if [ -f /etc/retoon-version ] && [ -d /mnt/data ]; then
    IS_RETOON=1
    IS_LOCAL=1
    IS_TOON1=0
    if grep -q "Toon 1" /proc/device-tree/model 2>/dev/null; then
        IS_TOON1=1
    else
        case "$(uname -m 2>/dev/null)" in armv5*) IS_TOON1=1 ;; esac
    fi
fi

# ReToon keeps /mnt/data read-only and remounts it read-write only while it
# saves (a ReToon daemon may remount it read-only again): checked before
# every write on ReToon (push, remote).
data_rw() {
    [ "$IS_RETOON" = 1 ] || return 0
    if grep -q " /mnt/data [^ ]* ro[, ]" /proc/mounts 2>/dev/null; then
        mount -o remount,rw /mnt/data 2>/dev/null || return 1
    fi
    return 0
}
data_rw || true

# Room in RAM (kB) for the downloads: the update is ~12 MB, the margin keeps the Toon healthy.
ram_free_kb() { df -k /var/volatile 2>/dev/null | awk 'NR > 1 && NF >= 4 { v = $(NF-2) } END { print v + 0 }'; }
if [ "$IS_RETOON" = 1 ] && mkdir -p /var/volatile/tmp 2>/dev/null; then
    # downloads in RAM: a Toon 1 has ~12 MB free on flash next to ReToon,
    # and every byte would be written twice (download, then the copy)
    DL_DIR="/var/volatile/tmp/freetoon.$$"
elif [ "$IS_LOCAL" = 1 ] && [ "$(ram_free_kb)" -ge 40000 ] && mkdir -p /var/volatile/tmp 2>/dev/null; then
    # the same on the original software (1.0.36): on a Toon 1 the downloads on /mnt/data plus
    # the .new copies needed twice the update's size on the small flash, and "Binary
    # downloaden" failed on a nearly full Toon 1 (user report on 1.0.35)
    DL_DIR="/var/volatile/tmp/freetoon.$$"
elif [ -d /mnt/data ] && [ -w /mnt/data ]; then
    DL_DIR="/mnt/data/.freetoon_dl.$$"
else
    DL_DIR="/tmp/freetoon.$$"
fi
FORCE_DOWNLOAD="${FORCE_DOWNLOAD:-0}"

cleanup() {
    rm -rf "$DL_DIR" /mnt/data/.freetoon_dl.* /tmp/freetoon.* /var/volatile/tmp/freetoon.* 2>/dev/null || true
}
trap cleanup EXIT INT TERM

say() { echo "[freetoon] $*"; }

# fetch <url> <dest> [min-bytes] [elf|sh] [max-time]
# Downloads into <dest>.part and only renames it to <dest> after curl
# succeeded and the checks passed (size, ELF header, `sh -n`). A failed or
# rejected download never leaves a file at <dest>, so resolve_artefacts can
# never pick up a truncated binary or a half script (half a ui_launcher.sh
# = no UI). Errors are handled explicitly: callers use it in if/||, where
# `set -e` does not apply.
fetch() {
    _f_url="$1"; _f_out="$2"; _f_min="${3:-1}"; _f_kind="${4:-}"; _f_tmo="${5:-60}"
    rm -f "$_f_out.part"
    if ! curl -fSL -4 --connect-timeout 8 --max-time "$_f_tmo" -o "$_f_out.part" "$_f_url" 2>/dev/null; then
        rm -f "$_f_out.part"; return 1
    fi
    _f_sz=$(wc -c < "$_f_out.part" 2>/dev/null || echo 0)
    if [ "$_f_sz" -lt "$_f_min" ]; then
        say "Rejected $(basename "$_f_out"): only $_f_sz bytes"
        rm -f "$_f_out.part"; return 1
    fi
    case "$_f_kind" in
        elf) if [ "$(dd if="$_f_out.part" bs=1 skip=1 count=3 2>/dev/null)" != "ELF" ]; then
                 say "Rejected $(basename "$_f_out"): not an ELF binary"
                 rm -f "$_f_out.part"; return 1
             fi ;;
        sh)  if ! sh -n "$_f_out.part" 2>/dev/null; then
                 say "Rejected $(basename "$_f_out"): shell syntax check failed"
                 rm -f "$_f_out.part"; return 1
             fi ;;
    esac
    # A release asset must match its line in the release's SHA256SUMS (when the release has one and
    # lists it): a damaged or half download that passed the checks above is refused, and tried again.
    case "$_f_url" in
        */releases/download/*/SHA256SUMS) ;;
        */releases/download/*)
            if ! sum_matches "$(basename "$_f_url")" "$_f_out.part"; then
                say "Rejected $(basename "$_f_out"): does not match the release's SHA256SUMS"
                rm -f "$_f_out.part"; return 1
            fi ;;
    esac
    mv -f "$_f_out.part" "$_f_out"
}

# 0 = <file> has the SHA-256 the release's SHA256SUMS lists for <asset>, or the release has no
# SHA256SUMS (older than 1.0.36), or does not list it. SUMS is set once it is downloaded.
sum_matches() {   # <asset> <file>
    [ -n "${SUMS:-}" ] && [ -f "$SUMS" ] || return 0
    _sm_want=$(grep -E "^[0-9a-f]{64} [ *]$1\$" "$SUMS" 2>/dev/null | head -n 1 | cut -c1-64)
    [ -n "$_sm_want" ] || return 0
    [ "$(sha256sum "$2" 2>/dev/null | cut -c1-64)" = "$_sm_want" ]
}

# fetch, tried up to 3 times (a slow or flaky link on a Toon 1: one try failing is common).
fetch_retry() {
    _fr_n=1
    while :; do
        fetch "$@" && return 0
        [ "$_fr_n" -ge 3 ] && return 1
        say "Download of $(basename "$2") failed (try $_fr_n of 3), retrying..."
        _fr_n=$((_fr_n + 1)); sleep 3
    done
}

# The release's JSON from the GitHub API into $2, up to 3 tries. Only a COMPLETE answer counts:
# curl must succeed (a timeout used to leave half an answer that still had the tag name at the top
# but not the asset list further down, so a slow Toon 1 reported "release has no toonui-toon1").
get_release_json() {
    _gr_n=1
    while :; do
        rm -f "$2"
        if curl -fsSL -4 --connect-timeout 8 --max-time 30 -o "$2" "$1" 2>/dev/null; then
            _gr_end=$(tr -d ' \t\r\n' < "$2" 2>/dev/null | tail -c 1)
            if grep -q '"assets"' "$2" 2>/dev/null && { [ "$_gr_end" = "]" ] || [ "$_gr_end" = "}" ]; }; then
                return 0
            fi
        fi
        [ "$_gr_n" -ge 3 ] && { rm -f "$2"; return 1; }
        say "No complete answer from GitHub (try $_gr_n of 3), retrying..."
        _gr_n=$((_gr_n + 1)); sleep 3
    done
}

# Resolve each artefact — checks override var, then candidate paths
pick() {
    _val="$1"; shift
    if [ -n "$_val" ] && [ -e "$_val" ]; then echo "$_val"; return 0; fi
    for _c in "$@"; do
        if [ -n "$_c" ] && [ -e "$_c" ]; then echo "$_c"; return 0; fi
    done
    echo ""
}

# Helper to find release binary candidate (checking release_* folders, HERE, build folders, /mnt/data)
find_cand() {
    _bin="$1"; shift
    for _d in "$@"; do
        if [ -n "$_d" ] && [ -f "$_d" ]; then echo "$_d"; return 0; fi
    done
    for _rel in "$HERE"/release_*; do
        if [ -d "$_rel" ] && [ -f "$_rel/$_bin" ]; then echo "$_rel/$_bin"; return 0; fi
    done
    echo ""
}

# Files that did not change since the installed copy are not downloaded or rewritten (1.0.36):
# the release's SHA256SUMS against the installed file. Only on the Toon itself (IS_LOCAL), not with
# NO_KEEP=1 (always download everything), and never for toonui (always fetched). FORCE_DOWNLOAD=1, which the
# on-device update always sets, does not switch it off: it is about local copies of the helper scripts,
# while this compares checksums. is_kept <name> skips its copy.
SUMS=""
KEPT=" "
same_installed() {   # <release asset> <installed file>
    [ "$IS_LOCAL" = 1 ] && [ "${NO_KEEP:-0}" != 1 ] && [ -n "$SUMS" ] && [ -f "$2" ] || return 1
    _sw=$(grep -E "^[0-9a-f]{64} [ *]$1\$" "$SUMS" 2>/dev/null | head -n 1 | cut -d' ' -f1)
    [ -n "$_sw" ] || return 1
    [ "$(sha256sum "$2" 2>/dev/null | cut -d' ' -f1)" = "$_sw" ]
}
keep() { KEPT="$KEPT$1 "; say "$1: unchanged since the installed copy - not downloaded"; }
is_kept() { case "$KEPT" in *" $1 "*) return 0 ;; esac; return 1; }

resolve_artefacts() {
    if [ "$IS_TOON1" = 1 ]; then
        TOONUI_BIN="$(pick "${TOONUI_BIN:-}" "$DL_DIR/toonui" "$(find_cand toonui-toon1 "$HERE/toonui-toon1" "$HERE/lvgl_ui_recovered/build-toon1/toonui-toon1" "$HERE/lvgl_ui_recovered/build1/toonui")" "$HERE/toonui-toon1")"
        WASTEFETCH_BIN="$(pick "${WASTEFETCH_BIN:-}" "$DL_DIR/wastefetch" "$(find_cand wastefetch-toon1 "$HERE/wastefetch-toon1" "$HERE/lvgl_ui_recovered/build-toon1/wastefetch" "$HERE/lvgl_ui_recovered/build1/wastefetch")" "$HERE/wastefetch-toon1")"
        QUBY_BRIDGE_BIN="$(pick "${QUBY_BRIDGE_BIN:-}" "$DL_DIR/quby_bridge" "$(find_cand quby_bridge-toon1 "$HERE/quby_bridge-toon1")" "$HERE/quby_bridge" "$HERE/quby_bridge/quby_bridge")"
        P1_BRIDGE_BIN="$(pick "${P1_BRIDGE_BIN:-}" "$DL_DIR/p1bridge" "$(find_cand p1bridge-toon1 "$HERE/p1bridge-toon1")" "$HERE/p1bridge" "$HERE/p1bridge/p1bridge")"
        ZWAVE_BIN="$(pick "${ZWAVE_BIN:-}" "$DL_DIR/freetoon_zwave" "$(find_cand freetoon_zwave-toon1 "$HERE/freetoon_zwave-toon1" "$HERE/freetoon_zwave/build/toon1/freetoon_zwave-toon1")")"
    else
        TOONUI_BIN="$(pick "${TOONUI_BIN:-}" "$DL_DIR/toonui" "$(find_cand toonui "$HERE/toonui" "$HERE/lvgl_ui_recovered/build/toonui")" "$HERE/toonui")"
        WASTEFETCH_BIN="$(pick "${WASTEFETCH_BIN:-}" "$DL_DIR/wastefetch" "$(find_cand wastefetch "$HERE/wastefetch" "$HERE/lvgl_ui_recovered/build/wastefetch")" "$HERE/wastefetch")"
        QUBY_BRIDGE_BIN="$(pick "${QUBY_BRIDGE_BIN:-}" "$DL_DIR/quby_bridge" "$(find_cand quby_bridge "$HERE/quby_bridge" "$HERE/quby_bridge/quby_bridge")" "$HERE/quby_bridge")"
        P1_BRIDGE_BIN="$(pick "${P1_BRIDGE_BIN:-}" "$DL_DIR/p1bridge" "$(find_cand p1bridge "$HERE/p1bridge" "$HERE/p1bridge/p1bridge")" "$HERE/p1bridge")"
        # $HERE/freetoon_zwave is the source folder in a checkout: files only
        ZWAVE_BIN="$(pick "${ZWAVE_BIN:-}" "$DL_DIR/freetoon_zwave" "$(find_cand freetoon_zwave "$HERE/freetoon_zwave/build/toon2/freetoon_zwave")")"
    fi
    # FreeToon on ReToon (#121): the boot script and its helper, parked in
    # /mnt/data/freetoon-retoon/ and placed in toon-os/bootscripts/
    RETOON_BOOT="$(pick "${RETOON_BOOT:-}"         "$DL_DIR/99-freetoon.sh"        "$HERE/99-freetoon.sh"        "$HERE/scripts/retoon/99-freetoon.sh")"
    RETOON_HELPER="$(pick "${RETOON_HELPER:-}"     "$DL_DIR/freetoon-retoon.sh"    "$HERE/freetoon-retoon.sh"    "$HERE/scripts/retoon/freetoon-retoon.sh")"
    FBVNC_INPUT="$(pick "${FBVNC_INPUT:-}" "$DL_DIR/fbvnc_input" "$(find_cand fbvnc_input "$HERE/fbvnc_input" "$HERE/../qt_rebuild/fbvnc_input")")"
    INITTAB_EDIT="$(pick "${INITTAB_EDIT:-}"       "$DL_DIR/inittab_edit.sh"       "$HERE/inittab_edit.sh"       "$HERE/scripts/inittab_edit.sh")"
    UI_LAUNCHER="$(pick "${UI_LAUNCHER:-}"         "$DL_DIR/ui_launcher.sh"         "$HERE/ui_launcher.sh"         "$HERE/scripts/ui_launcher.sh")"
    COMPANION_GATE="$(pick "${COMPANION_GATE:-}"   "$DL_DIR/companion_gate.sh"     "$HERE/companion_gate.sh"     "$HERE/scripts/companion_gate.sh")"
    INTEG_INSTALLER="$(pick "${INTEG_INSTALLER:-}" "$DL_DIR/integrations-install.sh" "$HERE/integrations-install.sh" "$HERE/scripts/integrations-install.sh")"
    TOONVNC_SH="$(pick "${TOONVNC_SH:-}"           "$DL_DIR/toonvnc.sh"             "$HERE/toonvnc.sh"             "$HERE/scripts/toonvnc.sh")"
    OT_MODE_SH="$(pick "${OT_MODE_SH:-}"           "$DL_DIR/ot_mode_switch.sh"      "$HERE/ot_mode_switch.sh"      "$HERE/scripts/ot_mode_switch.sh")"
    DIAG_SH="$(pick "${DIAG_SH:-}"                 "$DL_DIR/freetoon_diag.sh"       "$HERE/freetoon_diag.sh"       "$HERE/scripts/freetoon_diag.sh")"
    KETELLOG_SH="$(pick "${KETELLOG_SH:-}"         "$DL_DIR/ketellog.sh"            "$HERE/ketellog.sh"            "$HERE/scripts/ketellog.sh")"
    # Boiler serial tap (#64): Toon 2 only for now (Toon 1 build untested).
    TTYSNIFF_LIB=""
    if [ "$IS_TOON1" != 1 ]; then
        TTYSNIFF_LIB="$(pick "${TTYSNIFF_LIB:-}" "$DL_DIR/libttysniff.so" "$(find_cand libttysniff.so "$HERE/libttysniff.so" "$HERE/ttysniff/libttysniff.so")")"
    fi

    PWA_DIR="${PWA_DIR:-}"
    if [ -z "$PWA_DIR" ]; then
        for d in "$DL_DIR/pwa/ui" "$HERE/pwa/ui" "$HERE/web/build" "$HERE/build"; do
            if [ -f "$d/index.wasm" ]; then PWA_DIR="$d"; break; fi
        done
        : "${PWA_DIR:=$HERE/web/build}"
    fi
}

# Download matching release binaries & assets from GitHub (ToonzDev repository)
download_artefacts() {
    REPO="${REPO:-ToonzDev/freetoon-lvgl}"
    mkdir -p "$DL_DIR"
    echo "@@STEP 1/6: Nieuwste versie opzoeken"
    # FREETOON_TAG (#32): the on-device updater passes the release it found
    # for the Toon's own channel, so exactly that release is installed - not
    # whatever happens to be newest (which could be a beta prerelease).
    FREETOON_TAG="${FREETOON_TAG:-}"
    case "$FREETOON_TAG" in
        *[!A-Za-z0-9._-]*) say "Ignoring invalid FREETOON_TAG"; FREETOON_TAG="" ;;
    esac
    if [ -n "$FREETOON_TAG" ]; then
        say "Resolving release $FREETOON_TAG from GitHub ($REPO)..."
        get_release_json "https://api.github.com/repos/$REPO/releases/tags/$FREETOON_TAG" "$DL_DIR/release.json" || true
    else
        say "Resolving latest release from GitHub ($REPO)..."
        get_release_json "https://api.github.com/repos/$REPO/releases?per_page=1" "$DL_DIR/release.json" || true
    fi
    TAG=$(grep -m1 '"tag_name"' "$DL_DIR/release.json" 2>/dev/null | sed 's/.*"tag_name"[^"]*"\([^"]*\)".*/\1/')
    case "$TAG" in
        *[!A-Za-z0-9._-]*) say "Unexpected tag name from GitHub"; TAG="" ;;
    esac

    if [ -z "$TAG" ]; then
        echo "@@FAIL Kon nieuwste versie niet opvragen van GitHub (geen of te trage verbinding?)"
        say "Notice: no release tag found on https://github.com/$REPO/releases (using local/existing binaries)."
        return 1
    fi
    say "Release is $TAG (from $REPO)"

    has_asset() {
        grep -q "\"name\":[[:space:]]*\"$1\"" "$DL_DIR/release.json" 2>/dev/null
    }
    if has_asset "SHA256SUMS" && fetch_retry "https://github.com/$REPO/releases/download/$TAG/SHA256SUMS" "$DL_DIR/SHA256SUMS" 64 "" 30; then
        SUMS="$DL_DIR/SHA256SUMS"
    fi

    echo "@@STEP 2/6: Binary downloaden"
    BASE="https://github.com/$REPO/releases/download/$TAG"

    # Main UI binary
    if [ "$IS_TOON1" = 1 ]; then
        BIN_ASSET="toonui-toon1"
        say "Detected Toon 1 (ARMv5) — fetching $BIN_ASSET..."
    else
        BIN_ASSET="toonui"
        say "Detected Toon 2 (ARMv7) — fetching $BIN_ASSET..."
    fi

    if ! has_asset "$BIN_ASSET"; then
        echo "@@FAIL Release $TAG bevat geen $BIN_ASSET"
        say "FATAL: asset $BIN_ASSET not present in release $TAG"
        return 1
    fi

    # fetch() verifies size + ELF header before the file appears at
    # $DL_DIR/toonui; on failure nothing is there for resolve_artefacts.
    if ! fetch_retry "$BASE/$BIN_ASSET" "$DL_DIR/toonui" 500000 elf 120; then
        echo "@@FAIL Downloaden van $BIN_ASSET mislukt of beschadigd"
        say "FATAL: could not download a valid $BIN_ASSET from release $TAG on $REPO"
        return 1
    fi
    chmod +x "$DL_DIR/toonui"
    TOONUI_BIN="$DL_DIR/toonui"

    echo "@@STEP 3/6: Download controleren"
    _sz=$(wc -c < "$DL_DIR/toonui" 2>/dev/null || echo 0)
    say "Binary verified ($BIN_ASSET, ${_sz} bytes)"

    echo "@@STEP 4/6: Helpers + assets"
    # Helper scripts from the same release tag as the binary (#32), so a push
    # to main never reaches updating Toons and scripts always match the
    # binary. main only as a last resort, logged.
    RAW_TAG="https://raw.githubusercontent.com/$REPO/$TAG"
    RAW_MAIN="https://raw.githubusercontent.com/$REPO/main"
    HELPER_SCRIPTS="inittab_edit.sh ui_launcher.sh companion_gate.sh ot_mode_switch.sh toonvnc.sh integrations-install.sh freetoon_diag.sh ketellog.sh"
    # FreeToon on ReToon (#121), in scripts/retoon/ of the tag
    RETOON_SCRIPTS="99-freetoon.sh freetoon-retoon.sh"

    # Progress inside this step ("@@SUB 3/12 <name>", shown by the update
    # dialog after the step name): one download each, slow on a Toon 1.
    # Older cores ignore the line.
    _sub_t=0; _sub_n=0
    for s in $HELPER_SCRIPTS; do
        if [ "$FORCE_DOWNLOAD" = 1 ] || { [ ! -f "$HERE/scripts/$s" ] && [ ! -f "$HERE/$s" ] && [ ! -f "/mnt/data/$s" ]; }; then
            _sub_t=$((_sub_t + 1))
        fi
    done
    for s in $RETOON_SCRIPTS; do
        if [ "$FORCE_DOWNLOAD" = 1 ] || { [ ! -f "$HERE/scripts/retoon/$s" ] && [ ! -f "$HERE/$s" ]; }; then
            _sub_t=$((_sub_t + 1))
        fi
    done
    if [ "$IS_TOON1" = 1 ]; then _sfx="-toon1"; else _sfx=""; fi
    for a in "wastefetch$_sfx" "quby_bridge$_sfx" "p1bridge$_sfx" "freetoon_zwave$_sfx" fbvnc_input index.wasm; do
        has_asset "$a" && _sub_t=$((_sub_t + 1))
    done
    if [ "$IS_TOON1" != 1 ] && has_asset "libttysniff.so"; then _sub_t=$((_sub_t + 1)); fi
    has_asset "x11vnc$_sfx" && _sub_t=$((_sub_t + 1))
    sub() { _sub_n=$((_sub_n + 1)); echo "@@SUB $_sub_n/$_sub_t $1"; }

    for s in $HELPER_SCRIPTS; do
        if [ "$FORCE_DOWNLOAD" = 1 ] || { [ ! -f "$HERE/scripts/$s" ] && [ ! -f "$HERE/$s" ] && [ ! -f "/mnt/data/$s" ]; }; then
            sub "$s"
            say "Fetching $s ($TAG)..."
            if fetch "$RAW_TAG/scripts/$s" "$DL_DIR/$s" 64 sh 30 \
                    || fetch "$RAW_TAG/$s" "$DL_DIR/$s" 64 sh 30; then
                chmod +x "$DL_DIR/$s"
            elif fetch "$RAW_MAIN/scripts/$s" "$DL_DIR/$s" 64 sh 30 \
                    || fetch "$RAW_MAIN/$s" "$DL_DIR/$s" 64 sh 30; then
                say "Warning: $s not found at $TAG, took it from main"
                chmod +x "$DL_DIR/$s"
            else
                say "Warning: could not fetch a valid $s (keeping the installed copy, if any)"
            fi
        fi
    done
    # Releases before these files existed have none at their tag: then
    # nothing is installed for ReToon (no fallback to main here: the boot
    # script must match the binary of the same release).
    for s in $RETOON_SCRIPTS; do
        if [ "$FORCE_DOWNLOAD" = 1 ] || { [ ! -f "$HERE/scripts/retoon/$s" ] && [ ! -f "$HERE/$s" ]; }; then
            sub "$s"
            say "Fetching $s ($TAG)..."
            if fetch "$RAW_TAG/scripts/retoon/$s" "$DL_DIR/$s" 64 sh 30; then
                chmod +x "$DL_DIR/$s"
                case "$s" in
                    99-freetoon.sh) RETOON_BOOT="$DL_DIR/$s" ;;
                    *)              RETOON_HELPER="$DL_DIR/$s" ;;
                esac
            else
                say "Note: no $s at $TAG (ReToon pieces not updated)"
            fi
        fi
    done

    # Optional companions - check if present in release first!
    WF_ASSET="wastefetch"
    if [ "$IS_TOON1" = 1 ]; then WF_ASSET="wastefetch-toon1"; fi
    if has_asset "$WF_ASSET"; then
        sub "$WF_ASSET"
        if same_installed "$WF_ASSET" /mnt/data/wastefetch; then keep wastefetch
        elif say "Fetching $WF_ASSET..." && fetch "$BASE/$WF_ASSET" "$DL_DIR/wastefetch" 10000 elf 60; then
            chmod +x "$DL_DIR/wastefetch" && WASTEFETCH_BIN="$DL_DIR/wastefetch"
        fi
    fi

    QB_ASSET="quby_bridge"
    if [ "$IS_TOON1" = 1 ]; then QB_ASSET="quby_bridge-toon1"; fi
    if has_asset "$QB_ASSET"; then
        sub "$QB_ASSET"
        if same_installed "$QB_ASSET" /mnt/data/quby_bridge; then keep quby_bridge
        elif say "Fetching $QB_ASSET..." && fetch "$BASE/$QB_ASSET" "$DL_DIR/quby_bridge" 10000 elf 60; then
            chmod +x "$DL_DIR/quby_bridge" && QUBY_BRIDGE_BIN="$DL_DIR/quby_bridge"
        fi
    fi

    P1_ASSET="p1bridge"
    if [ "$IS_TOON1" = 1 ]; then P1_ASSET="p1bridge-toon1"; fi
    if has_asset "$P1_ASSET"; then
        sub "$P1_ASSET"
        if same_installed "$P1_ASSET" /mnt/data/p1bridge; then keep p1bridge
        elif say "Fetching $P1_ASSET..." && fetch "$BASE/$P1_ASSET" "$DL_DIR/p1bridge" 10000 elf 60; then
            chmod +x "$DL_DIR/p1bridge" && P1_BRIDGE_BIN="$DL_DIR/p1bridge"
        fi
    fi

    # FreeToon's own Z-Wave driver (#121): used on ReToon (started by the
    # boot script); on the original software only with an opt-in switch file.
    ZW_ASSET="freetoon_zwave$_sfx"
    if has_asset "$ZW_ASSET"; then
        sub "$ZW_ASSET"
        if same_installed "$ZW_ASSET" /mnt/data/freetoon_zwave; then keep freetoon_zwave
        elif say "Fetching $ZW_ASSET..." && fetch "$BASE/$ZW_ASSET" "$DL_DIR/freetoon_zwave" 10000 elf 60; then
            chmod +x "$DL_DIR/freetoon_zwave" && ZWAVE_BIN="$DL_DIR/freetoon_zwave"
        fi
    fi

    # Boiler serial tap for support (#64), Toon 2 only.
    if [ "$IS_TOON1" != 1 ] && has_asset "libttysniff.so"; then
        sub libttysniff.so
        if same_installed "libttysniff.so" /mnt/data/libttysniff.so; then keep libttysniff.so
        elif say "Fetching libttysniff.so..." && fetch "$BASE/libttysniff.so" "$DL_DIR/libttysniff.so" 1000 elf 60; then
            TTYSNIFF_LIB="$DL_DIR/libttysniff.so"
        fi
    fi

    if has_asset "fbvnc_input"; then
        sub fbvnc_input
        if same_installed "fbvnc_input" /mnt/data/fbvnc_input; then keep fbvnc_input
        elif say "Fetching fbvnc_input..." && fetch "$BASE/fbvnc_input" "$DL_DIR/fbvnc_input" 1000 elf 60; then
            chmod +x "$DL_DIR/fbvnc_input" && FBVNC_INPUT="$DL_DIR/fbvnc_input"
        fi
    fi

    # x11vnc for VNC: the ToonSoftwareCollective build with multitouch input
    # (statically linked: no libraries needed). toonvnc.sh prefers
    # /mnt/data/x11vnc over the stock /usr/bin/x11vnc.
    if has_asset "x11vnc$_sfx"; then
        sub x11vnc
        if same_installed "x11vnc$_sfx" /mnt/data/x11vnc; then keep x11vnc
        elif say "Fetching x11vnc$_sfx..." && fetch "$BASE/x11vnc$_sfx" "$DL_DIR/x11vnc" 100000 elf 120; then
            chmod +x "$DL_DIR/x11vnc" && X11VNC_BIN="$DL_DIR/x11vnc"
        fi
    fi

    # WASM bundle for phone/browser UI
    if has_asset "index.wasm"; then
        sub "web UI"
        if same_installed index.html /mnt/data/pwa/ui/index.html && same_installed index.js /mnt/data/pwa/ui/index.js \
                && same_installed index.wasm /mnt/data/pwa/ui/index.wasm; then
            keep web-ui
        else
        say "Fetching WASM bundle..."
        mkdir -p "$DL_DIR/pwa/ui"
        # All three or none: a new index.js with an old/partial index.wasm
        # breaks the phone UI.
        _pwa_ok=1
        for f in index.html index.wasm index.js; do
            fetch "$BASE/$f" "$DL_DIR/pwa/ui/$f" 1 "" 60 || _pwa_ok=0
        done
        if [ "$_pwa_ok" = 1 ]; then
            PWA_DIR="$DL_DIR/pwa/ui"
        else
            say "Warning: WASM bundle incomplete - keeping the installed phone UI"
            rm -rf "$DL_DIR/pwa"
        fi
        fi
    fi

    # Bundled x11vnc if needed (not on ReToon: nothing starts VNC there)
    if [ "$IS_RETOON" != 1 ] && [ ! -x /usr/bin/x11vnc ] && ! which x11vnc >/dev/null 2>&1 && [ ! -x /mnt/data/x11vnc-bundle/bin/x11vnc ]; then
        if has_asset "x11vnc-bundle.tgz"; then
            say "Fetching x11vnc bundle..."
            if fetch "$BASE/x11vnc-bundle.tgz" "$DL_DIR/x11vnc-bundle.tgz" 1000 "" 120; then
                mkdir -p /mnt/data/x11vnc-bundle
                tar xzf "$DL_DIR/x11vnc-bundle.tgz" -C /mnt/data/x11vnc-bundle 2>/dev/null || true
                chmod +x /mnt/data/x11vnc-bundle/bin/x11vnc 2>/dev/null || true
            fi
        fi
    fi

    return 0
}

if [ "$IS_LOCAL" = 1 ]; then
    remote() { data_rw || true; sh -c "$*"; }
    push() {
        _src="$1"
        _dest="$2"
        [ -z "$_src" ] && return 0
        data_rw || true
        if [ "$_src" = "$_dest" ]; then
            chmod +x "$_dest" 2>/dev/null || true
            return 0
        fi
        if [ ! -e "$_src" ]; then
            if [ -e "$_dest" ]; then
                say "Notice: $_src not found, keeping existing $_dest"
                chmod +x "$_dest" 2>/dev/null || true
                return 0
            fi
            say "Warning: $_src not found and $_dest does not exist"
            return 1
        fi
        echo "  → $_dest"
        # Copy to .new, verify the full size arrived (disk full on /mnt/data
        # makes cp leave a short file), sync, then rename over the old one,
        # and sync again so the rename is on flash before init runs it.
        _want=$(wc -c < "$_src")
        rm -f "${_dest}.new"
        if ! cp -f "$_src" "${_dest}.new" \
           || [ "$(wc -c < "${_dest}.new" 2>/dev/null || echo -1)" -ne "$_want" ]; then
            rm -f "${_dest}.new"
            say "ERROR: could not write ${_dest} (disk full?) - old version kept"
            return 1
        fi
        chmod +x "${_dest}.new"
        sync
        mv -f "${_dest}.new" "$_dest"
        sync
    }
else
    SSH="sshpass -p $TOON_PASS ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR $TOON_USER@$TOON_HOST"
    SCP="sshpass -p $TOON_PASS scp -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR"
    remote() { $SSH "$@"; }
    push() {
        _src="$1"
        _dest="$2"
        [ -z "$_src" ] && return 0
        if [ ! -e "$_src" ]; then
            say "Notice: $_src not found locally, skipping remote copy to $_dest"
            return 0
        fi
        echo "  → $_dest"
        _want=$(wc -c < "$_src" | tr -d ' ')
        if ! $SCP "$_src" "$TOON_USER@$TOON_HOST:${_dest}.new"; then
            remote "rm -f ${_dest}.new" || true
            say "ERROR: copying $_src to the Toon failed - old ${_dest} kept"
            return 1
        fi
        if ! remote "[ \"\$(wc -c < ${_dest}.new)\" -eq $_want ] && chmod +x ${_dest}.new && sync && mv -f ${_dest}.new ${_dest} && sync"; then
            remote "rm -f ${_dest}.new" || true
            say "ERROR: ${_dest}.new incomplete on the Toon (disk full?) - old version kept"
            return 1
        fi
    }
fi

# install_file <src-or-empty> <dest>: the source is optional (absent = skip),
# but a copy that FAILS aborts the install. push() used to be called from
# `[ … ] && push …` lists, where `set -e` is off, so a failed copy went
# unnoticed and the install carried on with a half-updated Toon.
install_file() {
    [ -n "$1" ] && [ -e "$1" ] || return 0
    push "$1" "$2" && return 0
    echo "@@FAIL Kon $2 niet installeren"
    say "FATAL: could not install $2 - aborting; files not yet replaced keep their old version"
    exit 4
}

# install_web_file <src> <dest>: the web app (index.html / .js / .wasm under /mnt/data/pwa/ui).
# The Toon itself does not need it, so a full disk must not stop the update: when the .new copy
# does not fit next to the old file (index.wasm is 4 MB; a Toon 1 test Toon with ReToon leftovers
# ran out on 1.0.35), the old file is removed first and the copy tried again. If even that fails,
# only the web page (:10081) is missing until the next update.
install_web_file() {
    [ -n "$1" ] && [ -e "$1" ] || return 0
    push "$1" "$2" && return 0
    say "Not enough room for $2 next to the old one - replacing it in place"
    remote "rm -f $2 && sync" || true
    push "$1" "$2" && return 0
    say "WARNING: could not install $2 (disk full?) - the web page on port 10081 will not work until the next update"
    return 0
}

TOON_ROW="toon:2345:respawn:/mnt/data/ui_launcher.sh >> /var/volatile/tmp/toonui.log 2>&1"
VNCS_ROW="vncs:2345:respawn:/mnt/data/toonvnc.sh respawn >> /var/volatile/tmp/x11vnc.log 2>&1"

require() {
    if [ "$IS_LOCAL" = 1 ]; then return 0; fi
    command -v "$1" >/dev/null 2>&1 || { echo "ERROR: '$1' not on PATH — apt-get install sshpass" >&2; exit 2; }
}

upsert_row() {
    _row="$1"
    _id="${1%%:*}"
    remote "if [ -x /mnt/data/inittab_edit.sh ]; then \
        /mnt/data/inittab_edit.sh upsert '${_id}' '${_row}'; \
    else \
        cp -p /etc/inittab /etc/inittab.bak 2>/dev/null || true; \
        grep -v '^${_id}:' /etc/inittab > /etc/inittab.new 2>/dev/null || true; \
        echo '${_row}' >> /etc/inittab.new; \
        if [ -s /etc/inittab.new ] && [ \$(wc -l < /etc/inittab.new 2>/dev/null || echo 0) -ge 15 ]; then \
            sync; mv -f /etc/inittab.new /etc/inittab; sync; \
        else rm -f /etc/inittab.new 2>/dev/null || true; fi; \
    fi"
}

drop_row() {
    remote "if [ -x /mnt/data/inittab_edit.sh ]; then \
        /mnt/data/inittab_edit.sh drop '${1}'; \
    else \
        cp -p /etc/inittab /etc/inittab.bak 2>/dev/null || true; \
        grep -v '^${1}:' /etc/inittab > /etc/inittab.new 2>/dev/null || true; \
        if [ -s /etc/inittab.new ] && [ \$(wc -l < /etc/inittab.new 2>/dev/null || echo 0) -ge 15 ]; then \
            sync; mv -f /etc/inittab.new /etc/inittab; sync; \
        else rm -f /etc/inittab.new 2>/dev/null || true; fi; \
    fi"
}

disable_stock_qt() {
    # Safely comment out any stock Qt inittab rows via inittab_edit.sh (atomic lock, validation, sync)
    remote "if [ -x /mnt/data/inittab_edit.sh ]; then \
        /mnt/data/inittab_edit.sh comment_pattern 'startqt|qt-gui'; \
    else \
        cp -p /etc/inittab /etc/inittab.bak 2>/dev/null || true; \
        awk '\$0 ~ /(startqt|qt-gui)/ && \$0 !~ /^#/ { print \"#FREETOON#\" \$0; next } { print \$0 }' /etc/inittab > /etc/inittab.new 2>/dev/null || true; \
        if [ -s /etc/inittab.new ] && [ \$(wc -l < /etc/inittab.new 2>/dev/null || echo 0) -ge 15 ]; then \
            sync; mv -f /etc/inittab.new /etc/inittab; sync; \
        else rm -f /etc/inittab.new 2>/dev/null || true; fi; \
    fi"
}

restore_stock_qt() {
    # Restore stock Qt inittab rows upon uninstalling FreeToon safely
    remote "if [ -x /mnt/data/inittab_edit.sh ]; then \
        /mnt/data/inittab_edit.sh restore_stock_qt; \
    else \
        cp -p /etc/inittab /etc/inittab.bak 2>/dev/null || true; \
        awk '/^#FREETOON#/ { sub(/^#FREETOON#/, \"\"); print \$0; next } { print \$0 }' /etc/inittab > /etc/inittab.new 2>/dev/null || true; \
        if [ -s /etc/inittab.new ] && [ \$(wc -l < /etc/inittab.new 2>/dev/null || echo 0) -ge 15 ]; then \
            sync; mv -f /etc/inittab.new /etc/inittab; sync; \
        else rm -f /etc/inittab.new 2>/dev/null || true; fi; \
    fi"
}

check_artefacts() {
    if [ "$FORCE_DOWNLOAD" = 1 ]; then
        TOONUI_BIN=""
        WASTEFETCH_BIN=""
        QUBY_BRIDGE_BIN=""
        P1_BRIDGE_BIN=""
        FBVNC_INPUT=""
        ZWAVE_BIN=""
    fi
    resolve_artefacts

    # If toonui binary is missing or forced download requested: fetch from GitHub
    if [ -z "$TOONUI_BIN" ] || [ ! -f "$TOONUI_BIN" ] || [ "$FORCE_DOWNLOAD" = 1 ]; then
        say "No pre-compiled toonui binary found locally (or --download was specified)."
        download_artefacts || true
        resolve_artefacts
    fi

    missing=0
    for pair in "toonui:$TOONUI_BIN"; do
        name="${pair%%:*}"
        path="${pair#*:}"
        if [ -z "$path" ] || [ ! -e "$path" ]; then
            echo "  missing $name: ${path:-not found}" >&2
            missing=1
        fi
    done

    # Check required helper scripts
    for pair in "ui_launcher.sh:$UI_LAUNCHER" "companion_gate.sh:$COMPANION_GATE" \
                "toonvnc.sh:$TOONVNC_SH" "ot_mode_switch.sh:$OT_MODE_SH"; do
        name="${pair%%:*}"
        path="${pair#*:}"
        if [ -z "$path" ] || [ ! -e "$path" ]; then
            if [ -f "/mnt/data/$name" ]; then
                say "Notice: $name using existing /mnt/data/$name"
            else
                echo "  missing $name: ${path:-not found}" >&2
                missing=1
            fi
        fi
    done

    if [ "$missing" -ne 0 ]; then
        say "Some required scripts are missing. Attempting download from $REPO..."
        download_artefacts || true
        resolve_artefacts
    fi

    if [ -z "$TOONUI_BIN" ] || [ ! -f "$TOONUI_BIN" ]; then
        echo "@@FAIL toonui binary ontbreekt"
        say "FATAL: toonui binary could not be resolved or downloaded."
        say "Please ensure a release exists on https://github.com/$REPO or place toonui at $DL_DIR/toonui."
        exit 3
    fi
    [ -n "$FBVNC_INPUT" ] && [ -x "$FBVNC_INPUT" ] || echo "  note: fbvnc_input absent — VNC will be view-only (not fatal)" >&2
}

# ReToon (#121): stop the processes named $1 that run now and wait until
# they are gone (SIGTERM, after 10 s SIGKILL). The boot script's respawn
# loops start the new binary; those new processes are left alone (the PIDs
# are taken once, before the kill).
stop_running() {
    _pids=$(pidof "$1" 2>/dev/null || true)
    [ -n "$_pids" ] || return 0
    for _p in $_pids; do kill "$_p" 2>/dev/null || true; done
    _w=0
    while [ "$_w" -lt 10 ]; do
        _left=""
        for _p in $_pids; do kill -0 "$_p" 2>/dev/null && _left="$_left $_p"; done
        [ -n "$_left" ] || return 0
        sleep 1; _w=$((_w + 1))
    done
    say "$1 did not stop on SIGTERM - killing it"
    for _p in $_left; do kill -9 "$_p" 2>/dev/null || true; done
    return 0
}

# ReToon (#121), after do_install replaced the files in /mnt/data: nothing
# of the original software is touched (no inittab, /qmf, firewall, tsc, OT
# bridge, qt-gui). The boot script is placed (a newer one stays), then the
# Z-Wave driver and FreeToon are stopped; the boot script's loops start the
# new binaries (the driver after 5 s, FreeToon after 2 s). FreeToon gets
# SIGTERM, so it writes its history store to flash first. The boot script
# that runs now stays the old one until the next start.
retoon_finish() {
    echo "@@STEP 6/6: UI herstarten"
    _h=/mnt/data/freetoon-retoon/freetoon-retoon.sh
    if [ -f "$_h" ]; then
        sh "$_h" place || say "Warning: the boot script was not replaced (the installed one stays)"
    fi
    sync
    if [ -n "$ZWAVE_BIN" ] && [ -e "$ZWAVE_BIN" ]; then
        say "Restarting the Z-Wave driver..."
        stop_running freetoon_zwave
    fi
    rm -rf "$DL_DIR" /var/volatile/tmp/freetoon.* 2>/dev/null || true
    say "Restarting FreeToon..."
    echo
    echo "Installed successfully! ReToon's boot script starts the new FreeToon."
    stop_running toonui
}

# The last FreeToon that worked, for the crash guard (#130): before an update replaces
# /mnt/data/toonui, keep the running one as /mnt/data/toonui.prev when toonui marked it good
# (its SHA-256 in /mnt/data/toonui.good, written after it ran 150 s). One version only; never fatal.
# A hard link, not a copy: it takes no room, and as push() puts the new toonui in place with a
# rename, the old file stays as toonui.prev. It replaces an older toonui.prev, which frees that
# one's room, so then the update never needs more than without it. (Up to 1.0.48 this was a copy
# that needed 2 x the size + 2 MB: a Toon 1 with less than 10 MB free kept its first one forever.)
# Without an older one: room for the new toonui next to this one, plus 2 MB spare. A file system
# without hard links: a copy, with room for that as well.
keep_prev_toonui() {
    remote '
        t=/mnt/data/toonui; g=/mnt/data/toonui.good; p=/mnt/data/toonui.prev
        [ -f "$t" ] && [ -f "$g" ] || exit 0
        [ "$(sha256sum "$t" 2>/dev/null | cut -c1-64)" = "$(head -n 1 "$g" | cut -c1-64)" ] || exit 0
        [ -f "$p" ] && cmp -s "$t" "$p" && exit 0
        sz=$(wc -c < "$t"); free=$(df -k /mnt/data 2>/dev/null | tail -n 1 | awk "{print \$(NF-2)}")
        noroom() { echo "toonui.prev: not enough room, not kept"; exit 0; }
        [ -f "$p" ] || [ $((sz / 1024 + 2048)) -lt "${free:-0}" ] || noroom
        rm -f "$p.new"
        if ! ln "$t" "$p.new" 2>/dev/null; then
            [ $((sz / 1024 * 2 + 2048)) -lt "${free:-0}" ] || noroom
            cp "$t" "$p.new" || { rm -f "$p.new"; exit 0; }
        fi
        chmod 755 "$p.new" && sync && mv -f "$p.new" "$p" && sync && echo "toonui.prev: the running version kept for a rollback"
    ' || true
}

do_install() {
    say "Verifying artefacts..."
    check_artefacts

    target_desc="$TOON_HOST"
    if [ "$IS_LOCAL" = 1 ]; then target_desc="local Toon"; fi
    echo "@@STEP 5/6: Binary plaatsen"
    say "Installing binaries + scripts to $target_desc..."
    install_file "$INITTAB_EDIT"    /mnt/data/inittab_edit.sh
    keep_prev_toonui
    install_file "$TOONUI_BIN"      /mnt/data/toonui
    # which version that is, for the crash guard's message after a rollback (#130); unknown: none
    if [ -n "${TAG:-}" ]; then remote "echo '$TAG' > /mnt/data/toonui.tag" || true
    else remote "rm -f /mnt/data/toonui.tag" || true; fi
    install_file "$UI_LAUNCHER"     /mnt/data/ui_launcher.sh
    install_file "$COMPANION_GATE"  /mnt/data/companion_gate.sh
    install_file "$INTEG_INSTALLER" /mnt/data/integrations-install.sh
    install_file "$TOONVNC_SH"      /mnt/data/toonvnc.sh
    install_file "$OT_MODE_SH"      /mnt/data/ot_mode_switch.sh
    install_file "$DIAG_SH"         /mnt/data/freetoon_diag.sh   # optional: absent in tags before it
    install_file "$KETELLOG_SH"     /mnt/data/ketellog.sh        # optional (#64)
    is_kept libttysniff.so || install_file "$TTYSNIFF_LIB" /mnt/data/libttysniff.so     # optional, Toon 2 (#64)
    is_kept fbvnc_input || install_file "$FBVNC_INPUT" /mnt/data/fbvnc_input
    # x11vnc is optional: a failed copy (e.g. a full /mnt/data) keeps the old
    # one and does not stop the update. When VNC is on (its inittab row),
    # stop the running one so init restarts it with the new binary.
    if ! is_kept x11vnc && [ -n "${X11VNC_BIN:-}" ] && [ -e "$X11VNC_BIN" ]; then
        if push "$X11VNC_BIN" /mnt/data/x11vnc; then
            [ "$IS_RETOON" = 1 ] || remote 'grep -q "^vncs:" /etc/inittab 2>/dev/null && { killall x11vnc 2>/dev/null || true; }; true'
        else
            say "Note: x11vnc not updated - the old one is kept"
        fi
    fi
    if is_kept wastefetch; then
        :
    elif [ -n "$WASTEFETCH_BIN" ] && [ -e "$WASTEFETCH_BIN" ]; then
        install_file "$WASTEFETCH_BIN" /mnt/data/wastefetch
    else
        say "Note: wastefetch absent — waste calendar provider plugin execution will be unavailable"
    fi
    is_kept p1bridge || install_file "$P1_BRIDGE_BIN" /mnt/data/p1bridge
    # FreeToon on ReToon (#121), on both systems: /mnt/data is the same
    # partition under ReToon. The Z-Wave driver (the build for this Toon)
    # goes to its place; on the original software nothing starts it (only
    # the opt-in /mnt/data/freetoon_zwave_use). The boot script and its
    # helper are parked in /mnt/data/freetoon-retoon/; freetoon-retoon.sh
    # place (below) copies the boot script into toon-os/bootscripts/.
    is_kept freetoon_zwave || install_file "$ZWAVE_BIN" /mnt/data/freetoon_zwave
    if [ -n "$RETOON_BOOT" ] && [ -e "$RETOON_BOOT" ] && [ -n "$RETOON_HELPER" ] && [ -e "$RETOON_HELPER" ]; then
        remote "mkdir -p /mnt/data/freetoon-retoon"
        install_file "$RETOON_HELPER" /mnt/data/freetoon-retoon/freetoon-retoon.sh
        install_file "$RETOON_BOOT"   /mnt/data/freetoon-retoon/99-freetoon.sh
    else
        say "Note: ReToon boot script not in this release - ReToon pieces not updated"
    fi

    echo "[3/5] Setting up WASM slave UI bundle..."
    if is_kept web-ui; then
        echo "  (web UI unchanged)"
    elif [ -n "$PWA_DIR" ] && [ -d "$PWA_DIR" ] && [ -f "$PWA_DIR/index.wasm" ]; then
        remote "mkdir -p /mnt/data/pwa/ui"
        for f in index.html index.js index.wasm; do
            [ -f "$PWA_DIR/$f" ] || continue
            install_web_file "$PWA_DIR/$f" "/mnt/data/pwa/ui/$f"
        done
        remote '[ -s /mnt/data/pwa/ui/index.wasm ] && cd /mnt/data/pwa && rm -f \
            app.js sw.js manifest.json icon-192.png index.html index.js index.wasm \
            index.html.bak index.html.staticbak index.js.bak index.wasm.bak || true'
    else
        echo "  (skipping WASM bundle — not found or not built)"
    fi

    if [ "$IS_RETOON" = 1 ]; then
        retoon_finish
        return 0
    fi
    # ReToon installed on this Toon before (/mnt/data/toon-os): its boot
    # script folder gets FreeToon's boot script, unless a newer one is there.
    remote "H=/mnt/data/freetoon-retoon/freetoon-retoon.sh; [ -f \$H ] && sh \$H place --if-toon-os; true" || true

    echo "[4/5] Seeding default config..."
    # Default UI on first install is FreeToon on both Toon 1 and Toon 2. (Toon 1
    # used to default to qt-gui while its 800x480 layout was unfinished; users
    # then saw the old GUI come back right after "Installed successfully".)
    # An empty/garbled file counts as missing. qt-gui stays one tap away in the
    # 10 s boot picker, and ui_launcher.sh falls back to it after a crash loop.
    remote "_c=\$(tr -d ' \t\r\n' < /mnt/data/ui_choice 2>/dev/null); case \"\$_c\" in freetoon|toonui|qt-gui|qtgui|stock|wasm|wasm-host|masterslave) ;; *) echo freetoon > /mnt/data/ui_choice ;; esac"
    # toonui.cfg — write a basic-mode default ONLY if user has no cfg yet.
    remote "[ -f /mnt/data/toonui.cfg ] || { cat > /mnt/data/toonui.cfg.new && chmod 600 /mnt/data/toonui.cfg.new && sync && mv -f /mnt/data/toonui.cfg.new /mnt/data/toonui.cfg; }" <<'CFG'
auto_dim_enabled=1
auto_dim_seconds=10
active_brightness=800
dim_brightness=80
boot_picker_enabled=1
enable_p1_elec=0
enable_p1_water=0
enable_vent=0
enable_ha=0
CFG

    echo "[5/5] Wiring inittab + firewall + restart..."
    # Open PWA (10081) and VNC (5900) ports in stock Toon firewall
    if [ "$IS_LOCAL" = 1 ]; then
        FW=/etc/default/iptables.conf
        for p in 10081 5900; do
            if [ -f "$FW" ] && ! grep -q "dport $p " "$FW"; then
                sed -i "/--dport 80 --tcp-flags/a -A HCB-INPUT -p tcp -m tcp --dport $p --tcp-flags SYN,RST,ACK SYN -j ACCEPT" "$FW" 2>/dev/null || true
            fi
            if [ -x /usr/sbin/iptables ]; then
                /usr/sbin/iptables -C HCB-INPUT -p tcp --dport "$p" -j ACCEPT 2>/dev/null \
                    || /usr/sbin/iptables -I HCB-INPUT 1 -p tcp --dport "$p" -j ACCEPT 2>/dev/null || true
            fi
        done
    fi

    drop_row qbri
    drop_row p1br
    # FreeToon's row goes in BEFORE the stock qt rows are commented out, so
    # a failure in between can never leave the Toon without any UI row
    # (that used to be: stock off, then a failed upsert -> black screen after
    # reboot). If disabling stock qt fails, roll our row back when it is new.
    _had_toon_row=0
    remote "grep -q '^toon:' /etc/inittab" && _had_toon_row=1
    upsert_row "$TOON_ROW"
    if ! disable_stock_qt; then
        say "ERROR: could not disable the stock qt-gui row"
        [ "$_had_toon_row" = 1 ] || drop_row toon || true
        echo "@@FAIL Kon stock qt-gui niet uitschakelen"
        exit 5
    fi
    # killall first: pkill does not exist on Toon 1
    remote "killall p1bridge 2>/dev/null || pkill -x p1bridge 2>/dev/null; true"
    remote "$RELEASE_UART"
    # Marketplace apps installed before #79: their inittab rows in the new
    # form, so their logs get a date and time (rewire leaves new rows alone).
    remote "for d in /mnt/data/integrations/*/; do [ -f \"\${d}manifest.json\" ] && sh /mnt/data/integrations-install.sh rewire \"\$(basename \"\$d\")\" >/dev/null 2>&1; done; true" || true
    if [ "$IS_LOCAL" = 1 ]; then
        if [ -f /mnt/data/toonui.cfg ] && grep -q '^vnc_enabled=1' /mnt/data/toonui.cfg 2>/dev/null; then
            upsert_row "$VNCS_ROW"
        else
            drop_row vncs
            killall -9 x11vnc 2>/dev/null || pkill -9 -x x11vnc 2>/dev/null || true
        fi
    else
        if remote "[ -f /mnt/data/toonui.cfg ] && grep -q '^vnc_enabled=1' /mnt/data/toonui.cfg 2>/dev/null"; then
            upsert_row "$VNCS_ROW"
        else
            drop_row vncs
            remote "killall -9 x11vnc 2>/dev/null || pkill -9 -x x11vnc 2>/dev/null || true"
        fi
    fi
    if { is_kept quby_bridge && [ -x /mnt/data/quby_bridge ]; } || { [ -n "$QUBY_BRIDGE_BIN" ] && [ -e "$QUBY_BRIDGE_BIN" ]; }; then
        is_kept quby_bridge || install_file "$QUBY_BRIDGE_BIN" /mnt/data/quby_bridge
        # The OT bridge runs only when the user chose Via OTGW (Instellingen
        # -> OT Bridge: ot_bridge_mode=wireless in toonui.cfg). Default is
        # Direct (off): happ_thermstat keeps the boiler UART to itself, like
        # the stock Toon. This used to switch every install/update to the
        # proxy mode — which pinned the UART at 4800 baud and broke OpenTherm
        # for a user ("ketelmodule niet gevonden", fine on qt-gui) — and the
        # proxy mode is now removed altogether: an old "proxy" setting counts
        # as off. Boiler flow/return temps come from the happ_thermstat mod.
        # qbri was dropped and the UART released above, so off needs nothing
        # more (and no extra happ_thermstat restart).
        _otb=$(remote "sed -n 's/^ot_bridge_mode=//p' /mnt/data/toonui.cfg 2>/dev/null | head -n 1" | tr -d ' \r\n')
        case "$_otb" in wireless) ;; *) _otb=off ;; esac
        # Wireless only with an OTGW to talk to: without one the bridge
        # answers for the keteladapter and the boiler never gets a heat
        # demand (field report: on/off boiler stayed off under FreeToon).
        if [ "$_otb" = wireless ]; then
            _otgw=$(remote "sed -n 's/^otgw_host=//p' /mnt/data/toonui.cfg 2>/dev/null | head -n 1" | tr -d ' \r\n')
            if [ -z "$_otgw" ]; then
                say "OT bridge: Via OTGW chosen but no OTGW host set - using Direct"
                remote "sed -i 's/^ot_bridge_mode=.*/ot_bridge_mode=off/' /mnt/data/toonui.cfg" || true
                _otb=off
            fi
        fi
        # stock qt-gui needs direct UART access
        if remote "[ \"\$(cat /mnt/data/ui_choice 2>/dev/null)\" = 'qt-gui' ]"; then _otb=off; fi
        if [ "$_otb" != off ]; then
            say "OT bridge: $_otb (chosen in OT Bridge settings)"
            remote "/mnt/data/ot_mode_switch.sh $_otb" || true
        else
            say "OT bridge: off (happ_thermstat drives the boiler module directly)"
        fi
    else
        echo "  (skipping bridge install — quby_bridge absent; OT bridge stays off)"
    fi
    echo "@@STEP 6/6: UI herstarten"
    say "Restarting UI..."
    # Name-based kills only (killall; pkill as fallback - it is missing on Toon 1).
    # Never `pkill -f <path>` inside a remote/sh -c string: the pattern also
    # matches that shell's own command line and kills it (exit 137).
    remote "for _n in toonui x11vnc qt-gui startqt; do killall -9 \"\$_n\" 2>/dev/null || pkill -9 -x \"\$_n\" 2>/dev/null || true; done; for _p in \$(pidof toonui 2>/dev/null); do kill -9 \"\$_p\" 2>/dev/null || true; done; true"
    remote "kill -HUP 1 2>/dev/null || telinit q 2>/dev/null || true"

    rm -rf "$DL_DIR" /tmp/freetoon.* /var/volatile/tmp/freetoon.* 2>/dev/null || true

    echo
    echo "Installed successfully! Toon is now running FreeToon."
    echo "  • Boot picker: 10 s window at boot to switch to stock qt-gui"
    echo "  • Settings → UI mode: switch between FreeToon and qt-gui"
    echo "  • Settings → Integrations: configure P1 / Itho / HA"
}

# Runs on the Toon (locally or via ssh). Removes every active inittab row of a
# Marketplace app via inittab_edit.sh drop_safe (which only drops rows really
# containing D), stops the integrations, and deletes the folder only when no
# such row is left (no respawn loop on a deleted binary). Without an engine
# that knows drop_safe, integrations are kept.
# D has no trailing slash on purpose: since #79 an app's row runs
# "/bin/sh /mnt/data/integrations-install.sh run <id>", before that
# "/mnt/data/integrations/<id>/...". "/mnt/data/integrations/" missed the new
# rows, which stayed after an uninstall (seen on .16, 2026-12-20).
# D is built in two steps: the literal path in this sh -c's own command line
# matched the pkill -f pattern below, and pkill (where it exists, e.g. busybox
# with pkill) killed this cleanup itself.
INTEG_CLEANUP='E=/mnt/data/inittab_edit.sh; D=/mnt/data/integ; D="${D}rations"
if [ -x "$E" ] && grep -q drop_safe "$E" 2>/dev/null; then
    for id in $(grep -v "^#" /etc/inittab 2>/dev/null | grep -F "$D" | cut -d: -f1); do
        [ -n "$id" ] && { echo "  removing integration row $id"; "$E" drop_safe "$id" "$D" || true; }
    done
fi
# init stops processes whose rows were dropped; pkill is a bonus where it exists
# (not on Toon 1). [/] keeps the pattern from matching this sh -c itself.
pkill -9 -f "[/]mnt/data/integrations/" 2>/dev/null || true
pkill -9 -f "[i]ntegrations-install.sh run" 2>/dev/null || true
if grep -v "^#" /etc/inittab 2>/dev/null | grep -qF "$D"; then
    echo "  WARNING: integration inittab rows left; keeping /mnt/data/integrations"
elif [ -d /mnt/data/integrations ]; then
    rm -rf /mnt/data/integrations /var/volatile/tmp/integration-*.log /var/volatile/tmp/integration_install.log /var/volatile/tmp/integ-install.log 2>/dev/null || true
    echo "  removed /mnt/data/integrations"
fi
true'

# Runs on the Toon. quby_bridge (proxy/wireless mode) bind-mounts a PTY over
# /dev/ttymxc0 and happ_thermstat reaches the boiler through it. Killing the
# bridge alone leaves happ_thermstat on a dead PTY: no heating until a
# reboot. Same sequence as ot_mode_switch.sh: kill the bridge, drop the
# mount, restart happ_thermstat (init respawns it) so it reopens the real
# UART. The qbri row must already be gone, or init restarts the bridge.
# happ_thermstat is only restarted when a mount was actually present.
RELEASE_UART='killall -9 quby_bridge 2>/dev/null || true
if grep -q " /dev/ttymxc0 " /proc/mounts 2>/dev/null; then
    sleep 1
    umount -l /dev/ttymxc0 2>/dev/null || true
    sleep 1
    killall -9 happ_thermstat 2>/dev/null || true
    echo "  released /dev/ttymxc0; happ_thermstat restarted on the real UART"
fi
true'

# Runs on the Toon. Makes sure FreeToon is completely off the screen BEFORE stock
# qt-gui starts: two UIs on one framebuffer, or qt-gui on toonui's 16bpp planes
# (Toon 1; stock runs 32bpp), leave the stock UI garbled. Uses killall + pidof
# (pkill does not exist on Toon 1).
STOP_FREETOON_UI='for n in toonui x11vnc quby_bridge p1bridge; do killall -9 "$n" 2>/dev/null || true; done
w=0
while pidof toonui >/dev/null 2>&1 && [ "$w" -lt 10 ]; do
    for p in $(pidof toonui 2>/dev/null); do kill -9 "$p" 2>/dev/null || true; done
    sleep 1; w=$((w + 1))
done
pidof toonui >/dev/null 2>&1 && echo "  WARNING: toonui still running after 10 s"
if [ -f /etc/opkg/arch.conf ] && ! grep -q nxt /etc/opkg/arch.conf 2>/dev/null; then
    for fb in /sys/class/graphics/fb0 /sys/class/graphics/fb1; do
        [ -w "$fb/bits_per_pixel" ] || continue
        if [ "$(cat "$fb/bits_per_pixel" 2>/dev/null)" != "32" ]; then
            echo "  restoring ${fb##*/} to 32bpp for stock qt-gui"
            echo 32 > "$fb/bits_per_pixel" 2>/dev/null || true
        fi
    done
fi
true'

do_uninstall() {
    echo "[1/5] Dropping inittab rows..."
    drop_row toon
    drop_row vncs
    drop_row p1br
    drop_row qbri
    echo "[2/5] Removing marketplace integrations..."
    remote "$INTEG_CLEANUP"
    echo "[3/5] Stopping FreeToon..."
    remote "$STOP_FREETOON_UI"
    remote "$RELEASE_UART"
    echo "[4/5] Restoring stock qt inittab row..."
    if ! restore_stock_qt; then
        echo "ERROR: could not restore stock qt-gui; re-enabling FreeToon so the Toon keeps a UI." >&2
        upsert_row "$TOON_ROW" || true
        remote "kill -HUP 1 2>/dev/null || telinit q 2>/dev/null || true"
        exit 1
    fi
    echo "[5/5] Removing files..."
    # Diagnostics loop (started by ui_launcher.sh, also under the stock UI) and
    # its port-80 symlink + RAM report.
    remote "[ -f /var/volatile/tmp/freetoon_diag.pid ] && kill \$(cat /var/volatile/tmp/freetoon_diag.pid) 2>/dev/null; rm -f /var/volatile/tmp/freetoon_diag.pid /var/volatile/tmp/freetoon-diag.txt /qmf/www/freetoon-diag.txt /mnt/data/freetoon_diag.sh; true"
    # Boiler serial capture (#64): stop it and drop its HCBv2 hook block
    # BEFORE the tap is deleted (a happ_thermstat respawn must not look for it).
    remote "[ -f /mnt/data/ketellog.sh ] && sh /mnt/data/ketellog.sh stop >/dev/null 2>&1; rm -f /qmf/www/freetoon-ketellog.txt /var/volatile/tmp/ketellog.txt /var/volatile/tmp/ketellog.txt.old /mnt/data/ketellog.sh /mnt/data/libttysniff.so; true"
    remote "rm -f /mnt/data/toonui /mnt/data/toonui.prev /mnt/data/toonui.good /mnt/data/toonui.tag /mnt/data/toonui_rollback /mnt/data/inittab_edit.sh /mnt/data/ui_launcher.sh /mnt/data/companion_gate.sh /mnt/data/toonvnc.sh /mnt/data/ot_mode_switch.sh /mnt/data/fbvnc_input /mnt/data/ui_choice /mnt/data/toonvnc.plain"
    remote "rm -rf /mnt/data/pwa"
    # FreeToon on ReToon (#121): the boot script in ReToon's folder (ReToon
    # then starts its own UI again), the parked copy and the Z-Wave driver.
    remote "H=/mnt/data/freetoon-retoon/freetoon-retoon.sh; if [ -f \$H ]; then sh \$H remove; else rm -f /mnt/data/toon-os/bootscripts/99-freetoon.sh; fi; killall freetoon_zwave 2>/dev/null; rm -rf /mnt/data/freetoon-retoon; rm -f /mnt/data/freetoon_zwave; true"
    # The rest of FreeToon's programs, downloads, caches and logs. Only
    # FreeToon's own names are listed: files of the stock software and of the
    # Toon Software Collective (/mnt/data/tsc) stay.
    # The user's settings and data STAY, as with the Freetoon app's uninstall,
    # so a reinstall comes back as it was (2026-12-20: an uninstall test wiped
    # a user's layouts, Home Assistant key and Telegram token):
    #  - settings: toonui.cfg, toonui_layout.cfg, ha.cfg, mqtt.cfg, homey.key,
    #    doorbell.token, p1bridge.conf, vent.conf, ha_lights.conf,
    #    ha_devices.conf, freetoon_rrd_*.cfg, touch_linear, toonui_telegram_chats.txt
    #    and the switch files (freetoon_zwave_use/_off, freetoon_boxtalk,
    #    freetoon_retoon_*);
    #  - data: freetoon_hist (own statistics, the only copy of a ReToon period,
    #    #126), freetoon_zwave.cfg (paired devices), freetoon_rrd_backup,
    #    the message inbox and the small history files (*hist.bin, solar,
    #    day base).
    # To remove those too, delete them by hand (README, "Switching back and
    # uninstalling").
    remote "killall p1bridge quby_bridge x11vnc 2>/dev/null; cd /mnt/data 2>/dev/null || exit 0; \
        rm -f p1bridge quby_bridge wastefetch x11vnc integrations-install.sh \
              ha_trackers.dat toonui.cfg.new packages.json \
              freetoon_preshist.bin.tmp freetoon_airhist.bin.tmp \
              wastedates.ics wastedates.ics.new qtlog .freetoon_dl.* 2>/dev/null; \
        rm -rf x11vnc-bundle waste_plugins .freetoon_dl.* 2>/dev/null; \
        rm -f /var/volatile/tmp/toonui.log /var/volatile/tmp/x11vnc.log 2>/dev/null; true"
    remote "kill -HUP 1 2>/dev/null || telinit q 2>/dev/null || true"
    echo "Uninstalled. Stock qt-gui takes over on next launcher cycle."
    echo "Your FreeToon settings (toonui.cfg, layouts, integration keys) are kept in /mnt/data for a reinstall."
}

# From a PC to a Toon that runs ReToon: refused. This script does the stock
# steps over ssh (inittab, qt-gui), and ReToon has no sftp for scp. On ReToon
# run it on the Toon itself (FreeToon's update does that).
refuse_remote_retoon() {
    [ "$IS_LOCAL" = 0 ] || return 0
    if remote "[ -f /etc/retoon-version ]" 2>/dev/null; then
        echo "ERROR: $TOON_HOST runs ReToon. Update FreeToon from its own update window, or run install.sh on the Toon itself." >&2
        exit 2
    fi
}

case "${1:-install}" in
    install|"")
        [ "$IS_LOCAL" = 0 ] && { require sshpass; require ssh; require scp; }
        refuse_remote_retoon
        do_install
        ;;
    --download|--update)
        FORCE_DOWNLOAD=1
        [ "$IS_LOCAL" = 0 ] && { require sshpass; require ssh; require scp; }
        refuse_remote_retoon
        do_install
        ;;
    --uninstall)
        if [ "$IS_RETOON" = 1 ]; then
            echo "ERROR: uninstall FreeToon from the original software. On ReToon, 'chmod -x /mnt/data/toon-os/bootscripts/99-freetoon.sh' gives ReToon its own UI back at the next start." >&2
            exit 1
        fi
        [ "$IS_LOCAL" = 0 ] && { require sshpass; require ssh; require scp; }
        refuse_remote_retoon
        do_uninstall
        ;;
    -h|--help)
        sed -n '2,20p' "$0"
        ;;
    *)
        echo "Unknown command '$1' — see --help" >&2
        exit 1
        ;;
esac
