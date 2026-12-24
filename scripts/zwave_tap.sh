#!/bin/sh
# zwave_tap.sh - log what Eneco's Z-Wave driver (hdrv_zwave) sends to and gets from the Z-Wave chip, for a
# few minutes, so we can see what a meter adapter really reports (e.g. a pulse meter, 24 Dec 2026).
#
#   sh /mnt/data/zwave_tap.sh [minutes]        (default 10; run as root, under Eneco, Toon 1 or Toon 2)
# or in one line, over SSH as root:
#   curl -sSL https://raw.githubusercontent.com/ToonzDev/freetoon-lvgl/main/scripts/zwave_tap.sh | sh
#
# Needs the tap library next to this script or in /mnt/data: libttysniff.so (Toon 2; every FreeToon
# install puts it in /mnt/data) or libttysniff-toon1.so (Toon 1; `sh ttysniff/build.sh toon1`). Missing:
# it is downloaded (Toon 1: from the repo, checked against TOON1_SHA below; Toon 2: from the latest
# release, checked against its SHA256SUMS) and kept in /mnt/data.
# The tap only listens (LD_PRELOAD in hdrv_zwave, ttysniff/ttysniff.c): no byte or timing changes, the log
# is in RAM and it stops by itself. Afterwards everything is as before; the log is copied to /mnt/data.
# BusyBox ash on both Toons (no `command`, no pkill: killall and pidof are there).

MIN=${1:-10}
case "$MIN" in ''|*[!0-9]*) echo "Gebruik: sh $0 [minuten]"; exit 1;; esac
DIR=$(cd "$(dirname "$0")" && pwd)
HOOK=/tmp/etc-default-HCBv2
REPO=https://github.com/ToonzDev/freetoon-lvgl
RAW=https://raw.githubusercontent.com/ToonzDev/freetoon-lvgl/main
TOON1_SHA=98c48d2e17908b09095413c5d2e47ad919d00b7e7da5166a3a4aba725d8be4b2   # ttysniff/libttysniff-toon1.so
LOG=/var/volatile/tmp/zwave-tap.txt
OUT=/mnt/data/zwave-tap-$(date +%Y%m%d-%H%M).txt

case "$(uname -m)" in
    armv5*) TOON=1; NAMES="libttysniff-toon1.so" ;;
    *)      TOON=2; NAMES="libttysniff.so" ;;
esac
LIB=""
for n in $NAMES; do
    for d in "$DIR" /mnt/data; do
        [ -f "$d/$n" ] && { LIB="$d/$n"; break 2; }
    done
done

if [ "$(id -u)" != 0 ]; then echo "Start dit als root."; exit 1; fi
if ! pidof hdrv_zwave >/dev/null 2>&1; then
    echo "Eneco's Z-Wave-driver (hdrv_zwave) draait niet. Dit werkt alleen als de Toon onder Eneco draait (niet onder ReToon)."
    exit 1
fi
if [ -z "$LIB" ]; then                               # not there: download it, and check it
    echo "Het aftap-bestand ($NAMES) wordt gedownload ..."
    TMP=/var/volatile/tmp/$NAMES.dl
    if [ $TOON = 1 ]; then
        URL=$RAW/ttysniff/$NAMES; WANT=$TOON1_SHA
    else
        URL=$REPO/releases/latest/download/$NAMES
        WANT=$(curl -sSL "$REPO/releases/latest/download/SHA256SUMS" 2>/dev/null | grep " \*$NAMES\$" | cut -d' ' -f1)
    fi
    rm -f "$TMP"
    if ! curl -sSL -o "$TMP" "$URL" 2>/dev/null || [ ! -s "$TMP" ]; then
        rm -f "$TMP"
        echo "Downloaden lukt niet (internet?). Zet $NAMES naast dit script of in /mnt/data."
        exit 1
    fi
    GOT=$(sha256sum "$TMP" | cut -d' ' -f1)
    if [ -z "$WANT" ] || [ "$GOT" != "$WANT" ]; then
        rm -f "$TMP"
        echo "Het gedownloade bestand klopt niet (controlegetal). Er is niets veranderd."
        exit 1
    fi
    mv "$TMP" "/mnt/data/$NAMES" && LIB=/mnt/data/$NAMES
fi
if [ -e "$HOOK" ]; then
    echo "$HOOK bestaat al (staat de ketellog of een andere aftap aan?). Zet die eerst uit; er is niets veranderd."
    exit 1
fi

cleanup() {
    rm -f "$HOOK"
    killall hdrv_zwave 2>/dev/null                 # starts again by itself, now without the tap
    i=0
    while ! pidof hdrv_zwave >/dev/null 2>&1 && [ $i -lt 30 ]; do sleep 1; i=$((i + 1)); done
    if [ -s "$LOG" ]; then
        cp "$LOG" "$OUT" && rm -f "$LOG"
        echo ""
        echo "Klaar. Stuur dit bestand op: $OUT ($(wc -c < "$OUT") bytes)"
    else
        echo ""
        echo "Er is niets gelogd. Alles staat weer zoals het was."
    fi
}
trap 'echo ""; echo "Afgebroken, opruimen ..."; cleanup; exit 1' INT TERM HUP

rm -f "$LOG"
UNTIL=$(( $(date +%s) + MIN * 60 + 120 ))           # the tap also stops by itself 2 minutes after the end
echo "[ \"\$XTRAARG\" = hdrv_zwave ] && export LD_PRELOAD=$LIB TTYSNIFF_UNTIL=$UNTIL TTYSNIFF_LOG=$LOG" > "$HOOK"
echo "Toon $TOON: de aftap start; de Z-Wave-driver start daarvoor opnieuw (een paar seconden)."
killall hdrv_zwave 2>/dev/null

i=0
while [ ! -s "$LOG" ] && [ $i -lt 40 ]; do sleep 1; i=$((i + 1)); done
if [ ! -s "$LOG" ]; then
    echo "De aftap komt niet op gang. Opruimen ..."
    cleanup
    exit 1
fi

echo "Bezig: $MIN minuten meeluisteren. Zorg dat er stroom verbruikt wordt. Stoppen kan met Ctrl-C."
m=$MIN
while [ $m -gt 0 ]; do
    echo "  nog $m min ($(wc -c < "$LOG") bytes gelogd)"
    sleep 60
    m=$((m - 1))
done
cleanup
