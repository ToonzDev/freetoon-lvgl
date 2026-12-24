#!/bin/sh
# freetoon_backup.sh - one archive with what a new Toon needs to come back with your data: FreeToon's
# settings, layouts and history, the ToonStore apps' settings, and the system's own settings (Eneco:
# hcb_rrd and /qmf/config; ReToon: its config with thermostat program, WiFi and Z-Wave keys). Programs
# that can be downloaded again (toonui, helpers, the web UI, ReToon itself) are left out.
#
#   sh /mnt/data/freetoon_backup.sh        writes /mnt/data/backup/toon-backup.tar.gz; on Eneco also
#                                          /HCBv2/www/backup.tar.gz (http://<toon>/backup.tar.gz, as before)
#   sh /mnt/data/freetoon_backup.sh -      writes the archive to stdout, for a pull over SSH, e.g. from a NAS:
#       ssh root@<toon> sh /mnt/data/freetoon_backup.sh - > toon-$(date +%F).tar.gz
#
# Daily on Eneco (crontab -e):   0 3 * * * sh /mnt/data/freetoon_backup.sh >/dev/null 2>&1
# On ReToon a crontab is gone after a reboot and its web server asks for a login: pull it over SSH.
#
# The archive holds passwords and keys (WiFi, Home Assistant token, Z-Wave keys, SSH host keys): keep it
# on your own network. /HCBv2/www can be read by anyone on your network without a login.
#
# Restore on a new Toon (same system, after installing FreeToon; stop FreeToon first or restart after):
#   tar xzf toon-backup.tar.gz -C /        then restart the Toon
# BusyBox ash and tar on both Toons (no `command`; tar has -T, a file with the names to include).

OUT=/mnt/data/backup/toon-backup.tar.gz
LIST=/var/volatile/tmp/toon-backup.list

{
    # FreeToon and the ToonStore apps (both systems): settings, layouts, history, messages, schedules
    for f in /mnt/data/*.cfg /mnt/data/*.conf /mnt/data/*.json /mnt/data/*.ids /mnt/data/*.ics \
             /mnt/data/*.dat /mnt/data/*.bin /mnt/data/*.map /mnt/data/ui_choice \
             /mnt/data/toonui_inbox.txt /mnt/data/toonui_telegram_chats.txt /mnt/data/toonui_app_updates_seen \
             /mnt/data/freetoon_hist /mnt/data/integrations-data \
             /mnt/data/tsc; do
        [ -e "$f" ] && echo "$f"
    done
    if [ -e /usr/bin/toon-ui ]; then                  # the running system (an Eneco Toon can keep ReToon's files)
        # ReToon: its own settings, and the Eneco data it took over
        for f in /mnt/data/toon-os/config /mnt/data/system /mnt/data/qmf/config /mnt/data/qmf/var; do
            [ -e "$f" ] && echo "$f"
        done
    else
        # Eneco: the history (hcb_rrd) and Eneco's settings. /qmf/config and /qmf/var are links into
        # /mnt/data/qmf: tar stores a link, not what it points at, so the real place goes in.
        for f in /qmf/var/hcb_rrd /qmf/config; do
            [ -e "$f" ] && readlink -f "$f"
        done
    fi
} | sed 's|^/||' > "$LIST"                           # relative to /, so a restore with -C / puts them back

if [ "$1" = "-" ]; then
    tar -czf - -C / -T "$LIST"
    rc=$?
    rm -f "$LIST"
    exit $rc
fi

mkdir -p /mnt/data/backup
rm -f "$OUT.new"
if ! tar -czf "$OUT.new" -C / -T "$LIST" 2>/dev/null; then
    rm -f "$OUT.new" "$LIST"
    echo "Backup mislukt (vol? $(df -h /mnt/data | tail -n 1))"
    exit 1
fi
mv "$OUT.new" "$OUT"
rm -f "$LIST"
if [ -d /HCBv2/www ]; then                            # Eneco: where the NAS fetched it before
    cp "$OUT" /HCBv2/www/backup.tar.gz.new 2>/dev/null && mv /HCBv2/www/backup.tar.gz.new /HCBv2/www/backup.tar.gz
fi
echo "Backup: $OUT ($(wc -c < "$OUT") bytes)"
