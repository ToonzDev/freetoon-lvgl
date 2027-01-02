#ifndef UPDATE_VIEW_H
#define UPDATE_VIEW_H

/* update_view: the decisions behind the Update screen, without any LVGL.
 *
 * update_modal.c draws the screen; what it shows (which buttons, what the status text says,
 * what a half-finished install looks like when the screen is opened again) is decided here,
 * so a host test can check every case (tests/update_view_test.c, `make test-update-view`). */

#include <stddef.h>

/* ---- the status text in the header (top right, left of the X) ---- */

typedef enum {
    UPD_CHK_OFF = 0,   /* update checks are switched off in the settings: nothing is checked */
    UPD_CHK_BUSY,      /* a check is running ("Checking...", with a spinner) */
    UPD_CHK_OK,        /* the last check worked ("Checked today 16:40") */
    UPD_CHK_FAIL,      /* the last check failed ("Check failed - no internet") */
    UPD_CHK_SERVER,    /* the last check failed, but the internet works ("No answer from GitHub, try again later") */
    UPD_CHK_LIMIT,     /* GitHub refused: over 60 questions from this house in an hour ("GitHub limit reached, try again in an hour") */
    UPD_CHK_NONE       /* not checked yet since the screen opened (shown as nothing) */
} upd_chk_t;

upd_chk_t upd_check_kind(int checks_enabled, int checking, long last_epoch, int last_ok, int last_net, long opened_epoch);

/* "today 16:40", "yesterday 16:40", "13 Dec 16:40" (nl: "vandaag", "gisteren", "13 dec").
 * `now` and `epoch` are unix times, local time zone. */
void upd_fmt_when(long epoch, long now, int dutch, char * out, size_t n);

/* ---- what the screen shows and allows ---- */

typedef struct {
    int  checks_enabled;
    int  checking;          /* a check is running */
    long last_epoch;        /* g_update_state.last_check_epoch */
    int  last_ok;           /* g_update_state.last_check_ok */
    int  last_net;          /* g_update_state.last_check_net */
    long opened_epoch;      /* when the screen opened (a check older than this does not count) */
    int  update_available;  /* a newer release than the running build exists */
    int  dev_release;       /* the build has no release number and a release exists: offer it as a button, not as an update */
    char latest[32];        /* that release, "" when none */
    char skipped[32];       /* the release the user skipped, "" when none */
    int  installing;        /* the freetoon installer is running */
    int  apps_updating;     /* "Update all apps" is running */
    int  apps_n;            /* apps with an update waiting */
} upd_in_t;

typedef struct {
    upd_chk_t check;
    int show_skipped_row;   /* the "Skipped" line: only when the skipped release is the latest one */
    int show_install_btn;   /* "Install update", or "Install 6.3.0 anyway" when skipped */
    int install_anyway;
    int install_release;    /* a dev build: "Install release 6.3.0" (never skipped, never done by itself) */
    int show_apps_btn;      /* "Update all apps (N)": apps waiting, or running */
    int install_busy;       /* the install button reads "Updating freetoon" with a spinner */
    int apps_busy;          /* the apps button reads "Updating apps" with a spinner */
    int buttons_enabled;    /* the idle buttons can be pressed (nothing is updating) */
    int controls_enabled;   /* channel toggle and the two switches can be used (nothing is updating) */
} upd_view_t;

void upd_view_compute(const upd_in_t * in, upd_view_t * out);

/* ---- the installer's log (/var/volatile/tmp/selfinstall.log) ---- */

#define UPD_STEPS_TOTAL 6

typedef struct {
    int  step;            /* highest "@@STEP n/6" seen, 0 = none */
    int  failed_step;     /* step that failed, 0 = no "@@FAIL" line */
    char fail_msg[160];   /* text after "@@FAIL " */
    int  sub_n, sub_t;    /* "@@SUB n/t": progress inside the current step, 0 = none */
} upd_log_t;

typedef enum {
    UPD_INST_IDLE = 0,    /* no install going on (no log, an old log, or an empty one) */
    UPD_INST_RUNNING,
    UPD_INST_FAILED,      /* a recent run failed: show why until the log gets old */
    UPD_INST_DONE         /* step 6 started: the UI restarts by itself */
} upd_inst_t;

void upd_log_parse(const char * text, upd_log_t * out);

/* The state of the install from the log and the age of the log file (seconds since its last
 * write). A log nobody wrote to for a while is a run that died or finished long ago. */
upd_inst_t upd_inst_phase(const upd_log_t * lg, long age_s);
#define UPD_LOG_RUNNING_MAX_AGE_S  300   /* a step may take a while (download), but not 5 minutes of silence */
#define UPD_LOG_FAILED_MAX_AGE_S   600

/* ---- release notes ---- */

/* The first release of a changelog ("<tag>\n<notes>\n\n<tag>\n<notes>..." newest first):
 * its tag and its notes (up to the next tag line). Returns 1 when found. */
int upd_first_release(const char * changelog, char * tag, size_t tag_n, char * notes, size_t notes_n);
/* How many releases the changelog holds, and release n of them (0 = the newest), as upd_first_release(). */
int upd_release_count(const char * changelog);
int upd_nth_release(const char * changelog, int n, char * tag, size_t tag_n, char * notes, size_t notes_n);

#endif
