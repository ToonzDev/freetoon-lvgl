#ifndef UPDATE_MODAL_H
#define UPDATE_MODAL_H

/* The Update screen: a full-screen page (ui_page overlay) with the running and the latest
 * version, the release notes, the channel, the two auto-update switches and the buttons to
 * skip or install a release and to update the apps. It checks for updates when it opens. */

#include <stdbool.h>
#include "lvgl/lvgl.h"
#include "update_view.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Open the Update screen (parent is not used any more: it covers the whole screen). */
void update_modal_open(lv_obj_t * parent);

/* Close the Update screen if it is open. */
void update_modal_close(void);

/* Bring what is on the screen up to date. Called by the screen's own timer and by the home tick. */
void update_modal_tick(void);

/* True if the currently running build already matches latest_version. */
bool update_modal_already_installed(void);

/* 1 when there is a newer release to offer: not the running one and not skipped. ver (may be NULL) gets its name. */
int update_modal_offered(char * ver, size_t n);

/* Ask for an update check, unless one was done in the last ten minutes, or failed in the last minute (the Info window does this when it opens); on ReToon also for ReToon's own update. Nothing while an
 * install or an app update runs. */
void update_modal_check_now(void);

/* ReToon only: the running ReToon version, and the newer one when ReToon found one (latest is "" otherwise). Returns 1 when an
 * update waits. cur/latest are "" off ReToon. */
int update_modal_retoon_info(char * cur, size_t cn, char * latest, size_t ln);

/* The green bar on the home screen is folded into the small icon beside the gear: closing the Update screen does that,
 * until the next start. */
bool update_modal_is_minimized(void);
void update_modal_set_minimized(bool min);

/* The release the user skipped ("" = none). Saved in the settings, so it survives a restart.
 * It hides only that release: a newer one is offered again. */
const char * update_modal_get_skipped_version(void);
void update_modal_set_skipped_version(const char * ver);

/* ---- simulator and tests only ---- */

/* What is on the screen now, read from the widgets (not from the state the screen computed it from). */
typedef struct {
    int  open;
    int  skip_vis, install_vis, apps_vis, latest_is_skipped, more_vis;   /* latest_is_skipped: the row reads "Skipped version" */
    int  skip_dis, install_dis, apps_dis;            /* LV_STATE_DISABLED */
    int  seg_dis, sw_freetoon_dis, sw_apps_dis;      /* channel toggle and the two switches */
    int  ch_beta;                                    /* the Beta half of the toggle is selected */
    int  hdr_spinner, install_spinner, apps_spinner; /* a spinner is shown there */
    int  close_enabled;                              /* the X can be pressed (always) */
    char status[160];                                /* header text top right */
    char current[32], latest[32], current_lbl[48], latest_lbl[48];
    char skip_txt[64], install_txt[64], apps_txt[64];
    char notes_title[64], notes_body[400];
    char apps_line[200];                             /* line under "Auto-update apps" */
    int  install_fits;                               /* the install button's text fits on one line inside it */
    int  skip_x1, skip_x2, apps_x1, apps_x2, install_x1, install_x2, btn_y1, btn_y2;   /* where the buttons are */
} update_modal_probe_t;
int update_modal_probe(update_modal_probe_t * out);

/* no_check = 1: opening does not start a check (the test sets g_update_state itself).
 * apps_updating = 1/0: pretend "Update all apps" is running (-1 leaves it).
 * no_spawn = 1: Install and Update all apps do not start the installer or the apps thread. */
void update_modal_test_hooks(int no_check, int apps_updating, int no_spawn);
/* Press a button: skip install apps stable beta more appscard close sw_ft sw_apps sw_banner. Returns 1 when it was pressed
 * (0: no such button, hidden, or greyed out). */
int update_modal_test_click(const char * what);
/* How often the screen asked for a check since the start (when the checks are on). */
int update_modal_test_checks(void);
/* How often the screen asked for a UI restart since the start. */
int update_modal_test_restarts(void);
/* Pretend the install was started this many seconds ago. */
void update_modal_test_age_install(int seconds);

#ifdef __cplusplus
}
#endif

#endif /* UPDATE_MODAL_H */
