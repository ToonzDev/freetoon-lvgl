#!/bin/sh
# FreeToon on ReToon OS - boot script (docs/RE-FREETOON_STRATEGY.md, section 5).
#
# Install: copy to /mnt/data/toon-os/bootscripts/99-freetoon.sh and make it
# executable. ReToon's S90toon-bootscripts runs it in the background at every
# start, after the network. Remove it (or chmod -x) for plain ReToon at the
# next start.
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
#
# Not for the original Toon software: there inittab + ui_launcher.sh start
# FreeToon.

FT=/mnt/data/toonui
MARK=/run/freetoon-to-retoon
LOG=/var/volatile/tmp/toonui.log
CHROOT=/mnt/data/freetoon-stock-chroot.sh

[ -e /etc/retoon-version ] || exit 0
[ -x "$FT" ] || exit 0
# ReToon keeps the clock in UTC and sets the zone per program, as
# S50toon-ui does for its own UI; without this FreeToon shows UTC.
[ -f /etc/profile.d/timezone.sh ] && . /etc/profile.d/timezone.sh
rm -f "$MARK"
mkdir -p /var/volatile/tmp          # FreeToon's temp files and logs (stock path)

mount -o remount,rw /mnt/data

[ -x "$CHROOT" ] && "$CHROOT" start

# Marketplace apps: one respawn loop per installed app, like their inittab
# rows on stock. "run" finds the binary and writes the app's log.
for m in /mnt/data/integrations/*/manifest.json; do
    [ -f "$m" ] || continue
    id=$(basename "$(dirname "$m")")
    ( while [ ! -e "$MARK" ]; do
          /bin/sh /mnt/data/integrations-install.sh run "$id"
          sleep 5
      done ) &
done

# Hand the screen over from ReToon's own UI. Its "stop" starts the start-up
# picture (toon-splash --stop, in the background); it stays up while
# FreeToon builds its screens, and FreeToon ends it right before its first
# frame (platform_end_retoon_splash): killed here, it ran its bar over
# FreeToon's first frame and left the screen half logo, half FreeToon.
/etc/init.d/S50toon-ui stop
echo 0 > /sys/class/vtconsole/vtcon1/bind 2>/dev/null

while [ ! -e "$MARK" ]; do
    "$FT" >> "$LOG" 2>&1
    [ -e "$MARK" ] || sleep 2
done

# Back to ReToon: stop the apps (their respawn loops end on the marker),
# then the stock stack, make /mnt/data read-only again and start ReToon's UI.
for p in $(ps w | grep -E "integrations-install.sh run|/mnt/data/integrations/" | grep -v grep | awk '{print $1}'); do
    kill "$p" 2>/dev/null
done
[ -x "$CHROOT" ] && "$CHROOT" stop
sync
mount -o remount,ro /mnt/data
/etc/init.d/S50toon-ui start
