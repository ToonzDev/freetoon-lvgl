#!/bin/sh
# freetoon-bootscript-version: 3
# FreeToon on ReToon OS - boot script (docs/RETOON.md, "Installing FreeToon
# for ReToon").
#
# Installed by install.sh and the self-update as
# /mnt/data/toon-os/bootscripts/99-freetoon.sh (through freetoon-retoon.sh
# place; a parked copy stays in /mnt/data/freetoon-retoon/). ReToon's
# S90toon-bootscripts runs it in the background at every start, after the
# network. chmod -x it, or delete it, for plain ReToon at the next start: a
# FreeToon update on the original software only updates an existing boot
# script and never creates one; only "Naar ReToon" does (and switches one
# that was chmod -x on again). Raise the version line above with every
# change: an installed boot script is only replaced by a newer one.
#
# What it does:
# - /mnt/data read-write while FreeToon runs. FreeToon, its marketplace apps
#   and hcb_rrd all write there. ReToon keeps it read-only and remounts only
#   while saving; whether an add-on may keep it writable is still to be
#   agreed (strategy doc, section 7, question 1).
# - Starts the stock statistics stack when /mnt/data/freetoon-stock-chroot.sh
#   exists (Phase 2), the installed marketplace apps (as their inittab rows
#   do on stock) and FreeToon. FreeToon is started again when it exits
#   ("UI herstarten").
# - "Terug naar ReToon" in FreeToon (Instellingen > UI-modus) leaves the
#   marker /run/freetoon-to-retoon and exits: the apps stop, /mnt/data goes
#   back to read-only and ReToon's own UI starts again.
# - Z-Wave (meter adapter, plugs): FreeToon's own driver
#   /mnt/data/freetoon_zwave (the build for this Toon), see zwave_start
#   below. "Terug naar ReToon" stops it and gives the chip back.
#
# Not for the original Toon software: there inittab + ui_launcher.sh start
# FreeToon.

FT=/mnt/data/toonui
MARK=/run/freetoon-to-retoon
LOG=/var/volatile/tmp/toonui.log
CHROOT=/mnt/data/freetoon-stock-chroot.sh

# ---- Z-Wave ---------------------------------------------------------------
# FreeToon talks to the Z-Wave chip through its own driver (freetoon_zwave
# --driver --api, 127.0.0.1:10082); FreeToon uses it by itself on ReToon.
# The chip has one owner. ReToon's toon-zwaved (a Serial API passthrough on
# :6639 for Z-Wave JS) runs only when the user switched Z-Wave on in ReToon's
# web interface (mode=remote|local in /mnt/data/toon-os/config/zwave.conf;
# /etc/init.d/S61toon-zwaved). If it runs, it is stopped with its own init
# script for as long as FreeToon runs; ReToon's setting is left as it is,
# and "Terug naar ReToon" starts it again. It is never killed: if it does not
# stop, FreeToon's driver is not started (FreeToon then shows no Z-Wave).
# /mnt/data/freetoon_zwave_off leaves Z-Wave to ReToon altogether.
ZW=/mnt/data/freetoon_zwave
ZWLOG=/var/volatile/tmp/freetoon_zwave.log
ZWOFF=/mnt/data/freetoon_zwave_off
ZWINIT=/etc/init.d/S61toon-zwaved
ZWSTOPPED=/run/freetoon-stopped-toon-zwaved

zwave_start() {
    [ -x "$ZW" ] || return 0
    if [ -e "$ZWOFF" ]; then
        echo "$(date) Z-Wave left to ReToon ($ZWOFF)" >> "$ZWLOG"
        return 0
    fi
    # the chip's port, as S61toon-zwaved picks it
    if grep -q "Toon 1" /proc/device-tree/model 2>/dev/null; then
        ZWDEV=/dev/ttymxc2
    else
        ZWDEV=/dev/ttymxc1
    fi
    if pidof toon-zwaved >/dev/null 2>&1; then
        echo "$(date) stopping ReToon's toon-zwaved while FreeToon runs" >> "$ZWLOG"
        [ -x "$ZWINIT" ] && "$ZWINIT" stop >> "$ZWLOG" 2>&1 && : > "$ZWSTOPPED"
        i=0
        while pidof toon-zwaved >/dev/null 2>&1 && [ $i -lt 10 ]; do
            sleep 1
            i=$((i + 1))
        done
        if pidof toon-zwaved >/dev/null 2>&1; then
            echo "$(date) toon-zwaved still runs: FreeToon's Z-Wave driver not started" >> "$ZWLOG"
            return 0
        fi
    fi
    # respawn loop; a quick exit (chip not answering, port busy) waits longer
    ( while [ ! -e "$MARK" ]; do
          if [ -f "$ZWLOG" ] && [ "$(wc -c < "$ZWLOG")" -gt 1048576 ]; then
              mv -f "$ZWLOG" "$ZWLOG.1"
          fi
          t0=$(date +%s)
          "$ZW" --driver --api --meter-adapter auto --import -d "$ZWDEV" >> "$ZWLOG" 2>&1
          [ -e "$MARK" ] && break
          if [ $(($(date +%s) - t0)) -lt 30 ]; then sleep 30; else sleep 5; fi
      done ) &
}

zwave_stop() {
    # SIGTERM: the driver ends a running include / exclude before it exits;
    # its respawn loop sees the marker and ends too
    for p in $(pidof freetoon_zwave); do kill "$p" 2>/dev/null; done
    i=0
    while pidof freetoon_zwave >/dev/null 2>&1 && [ $i -lt 10 ]; do
        sleep 1
        i=$((i + 1))
    done
    if [ -e "$ZWSTOPPED" ]; then
        rm -f "$ZWSTOPPED"
        [ -x "$ZWINIT" ] && "$ZWINIT" start >> "$ZWLOG" 2>&1
    fi
}

[ -e /etc/retoon-version ] || exit 0
[ -x "$FT" ] || exit 0
# ReToon keeps the clock in UTC and sets the zone per program, as
# S50toon-ui does for its own UI; without this FreeToon shows UTC.
[ -f /etc/profile.d/timezone.sh ] && . /etc/profile.d/timezone.sh
rm -f "$MARK"
mkdir -p /var/volatile/tmp          # FreeToon's temp files and logs (stock path)

mount -o remount,rw /mnt/data

# Keep /mnt/data writable while FreeToon runs. On a Toon 1 (ReToon 1.103,
# UBIFS) toon-boilerd puts it back to read-only after saving its state, so
# FreeToon's history store, messages and the Z-Wave driver's store could no
# longer write (.24, 2026-12-09). Interim, until ReToon has a supported way:
# every 20 s, read-only again -> writable again, but never while a ReToon
# update writes its download there (the same lock its own scripts honour).
( while [ ! -e "$MARK" ]; do
      sleep 20
      [ -e "$MARK" ] && break
      if grep -q " /mnt/data [^ ]* ro[, ]" /proc/mounts && [ ! -d /run/toon/update.lock ]; then
          if mount -o remount,rw /mnt/data 2>/dev/null; then
              echo "$(date) /mnt/data was read-only again: made writable" >> "$LOG"
          fi
      fi
  done ) &

[ -x "$CHROOT" ] && "$CHROOT" start

# Marketplace apps: one respawn loop per installed app, like their inittab
# rows on stock (ReToon's BusyBox init has no runlevels and its /etc is in
# RAM, so no inittab rows here). "run" finds the binary and writes the app's
# log. /run/freetoon-app-loop.<id> tells integrations-install.sh that a loop
# runs the app: an update then only stops the app's process and the loop
# starts the new binary; a loop ends when the app is removed (no manifest).
rm -f /run/freetoon-app-loop.*
for m in /mnt/data/integrations/*/manifest.json; do
    [ -f "$m" ] || continue
    id=$(basename "$(dirname "$m")")
    : > "/run/freetoon-app-loop.$id"
    ( while [ ! -e "$MARK" ] && [ -f "$m" ]; do
          /bin/sh /mnt/data/integrations-install.sh run "$id"
          sleep 5
      done
      rm -f "/run/freetoon-app-loop.$id" ) &
done

# FreeToon's Z-Wave driver, before FreeToon so its API is there
zwave_start

# Hand the screen over from ReToon's own UI. Its "stop" starts the start-up
# picture (toon-splash --stop, in the background); it stays up while
# FreeToon builds its screens, and FreeToon ends it right before its first
# frame (platform_end_retoon_splash): killed here, it ran its bar over
# FreeToon's first frame and left the screen half logo, half FreeToon.
/etc/init.d/S50toon-ui stop
# unbind the framebuffer text console, so no kernel or console text is drawn
# over FreeToon's screen
echo 0 > /sys/class/vtconsole/vtcon1/bind 2>/dev/null

# Crash-loop guard, as ui_launcher.sh has on the original software (#130): three
# exits within 120 s each is a FreeToon that does not start. Then first the
# previous version, when install.sh kept one that worked (/mnt/data/toonui.prev;
# toonui tells the user at its next start); when there is none, or that one does
# not start either, back to ReToon's own screen (the same way as "Terug naar
# ReToon"). The next boot tries FreeToon again. An intentional restart of
# toonui (its marker /var/volatile/tmp/toonui_restart) does not count.
FAILS=0
rollback_toonui() {
    p=/mnt/data/toonui.prev
    [ -f "$p" ] || return 1
    if cmp -s "$FT" "$p"; then rm -f "$p"; return 1; fi
    failed=$(head -n 1 /mnt/data/toonui.tag 2>/dev/null)
    mv -f "$p" "$FT" || return 1
    chmod 755 "$FT"
    echo "$failed" > /mnt/data/toonui_rollback
    rm -f /mnt/data/toonui.tag
    sync
    echo "$(date) toonui crash-looped: the previous version put back${failed:+ ($failed failed)}" >> "$LOG"
    return 0
}
while [ ! -e "$MARK" ]; do
    started=$(date +%s)
    "$FT" >> "$LOG" 2>&1
    [ -e "$MARK" ] && break
    if [ -f /var/volatile/tmp/toonui_restart ]; then
        rm -f /var/volatile/tmp/toonui_restart
        FAILS=0
    elif [ $(( $(date +%s) - started )) -lt 120 ]; then
        FAILS=$((FAILS + 1))
    else
        FAILS=0
    fi
    if [ "$FAILS" -ge 3 ]; then
        FAILS=0
        if ! rollback_toonui; then
            echo "$(date) toonui crash-looped and there is no previous version that works: back to ReToon's screen" >> "$LOG"
            touch "$MARK"
            break
        fi
    fi
    sleep 2
done

# Back to ReToon: stop the apps (their respawn loops end on the marker),
# FreeToon's Z-Wave driver (toon-zwaved again if it ran before), then the
# stock stack, make /mnt/data read-only again and start ReToon's UI.
for p in $(ps w | grep -E "integrations-install.sh run|/mnt/data/integrations/" | grep -v grep | awk '{print $1}'); do
    kill "$p" 2>/dev/null
done
zwave_stop
[ -x "$CHROOT" ] && "$CHROOT" stop
rm -f /run/freetoon-app-loop.*
# Read-only again, as ReToon keeps it. The kernel refuses while a process
# still has a file there open for writing or runs a replaced (deleted)
# binary from it, and the apps take a moment to exit after the kill:
# wait for them, then try a few times (seen on .16 2026-12-09: the first
# remount came too early and /mnt/data stayed rw).
i=0
while [ $i -lt 10 ] && ps w | grep -E "/mnt/data/(integrations/|toonui|freetoon_zwave)" | grep -v grep >/dev/null; do
    sleep 1
    i=$((i + 1))
done
sync
i=0
until mount -o remount,ro /mnt/data 2>/dev/null || [ $i -ge 5 ]; do
    sleep 2
    sync
    i=$((i + 1))
done
grep -q " /mnt/data [^ ]* ro[, ]" /proc/mounts || echo "$(date) /mnt/data stays read-write (busy)" >> "$LOG"
/etc/init.d/S50toon-ui start
