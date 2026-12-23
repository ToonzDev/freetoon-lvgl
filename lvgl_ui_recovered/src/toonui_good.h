/*
 * toonui_good.h - the last FreeToon that worked (#130).
 *
 * A new toonui that keeps crashing at start used to leave the user on the original software until the
 * next update. Now:
 *   - toonui, once it has run TOONUI_GOOD_AFTER_S seconds, writes the SHA-256 of its own binary to
 *     TOONUI_GOOD_FILE ("this one works");
 *   - install.sh, before an update replaces /mnt/data/toonui, keeps the running binary as
 *     /mnt/data/toonui.prev when its hash is the one in TOONUI_GOOD_FILE (and there is room);
 *   - the crash-loop guard (ui_launcher.sh on the original software, 99-freetoon.sh on ReToon) puts
 *     toonui.prev back before it gives up, writes TOONUI_ROLLBACK_FILE with the version that failed,
 *     and only falls back to the original software when that one fails too;
 *   - toonui, at the next start, reads TOONUI_ROLLBACK_FILE: a message in the inbox, the failed version
 *     skipped in the update screen, the file removed.
 */
#ifndef TOONUI_GOOD_H
#define TOONUI_GOOD_H

#define TOONUI_GOOD_FILE      "/mnt/data/toonui.good"       /* hex SHA-256 of a toonui that ran long enough */
#define TOONUI_ROLLBACK_FILE  "/mnt/data/toonui_rollback"   /* written by the guard after a rollback */
#define TOONUI_GOOD_AFTER_S   150                           /* longer than the guards' 120 s crash window */

/* At start, after settings and the message store: report a rollback (once), then start the thread
 * that marks this binary good after TOONUI_GOOD_AFTER_S. */
void toonui_good_start(void);

#endif
