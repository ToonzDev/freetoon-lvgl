/* backup.h - what a backup of a Toon holds, and the HTTP Basic check of its download (GET /api/backup,
 * pwa_server.c). The same contents as scripts/freetoon_backup.sh: FreeToon's settings, layouts,
 * history, messages and schedules, the ToonStore apps' settings, and the system's own settings
 * (Eneco: hcb_rrd and the qmf config; ReToon: its config with thermostat program, WiFi and Z-Wave keys,
 * and the qmf data). Programs that can be downloaded again are left out. No LVGL; host-tested
 * (tests/backup_test.c). */
#ifndef BACKUP_H
#define BACKUP_H

#include <stdio.h>

/* Write the paths to back up, one per line, relative to `root` without the leading '/', so `tar -C /`
 * stores and restores them in place. data_dir is "/mnt/data" on a Toon (a temp dir in the test), root
 * "" on a Toon. retoon: the running system is ReToon. Only what exists is listed. Returns the count. */
int backup_write_list(FILE * out, const char * root, int retoon);

/* 1 when an Authorization header value ("Basic <base64 of user:pass>") carries this user and password
 * (the web access login). Compared without an early exit. An empty password never matches. */
int backup_basic_auth_ok(const char * header_value, const char * user, const char * pass);

#endif
