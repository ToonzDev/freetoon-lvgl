/*
 * update_modal.c - the Update screen.
 *
 * A full-screen page (ui_page overlay). Left: the running and the latest version (a skipped
 * release shows in that row as "Overgeslagen versie"), on ReToon the ReToon OS row, and the
 * channel toggle. Right: a few lines of the release notes and a "More" button for all of them.
 * Below: the two auto-update switches and the buttons (skip, update apps, install; on ReToon
 * also the ReToon OS update). Top right, next to the X: a small status text.
 *
 * What the screen shows and allows is decided in update_view.c (host-tested); this file builds
 * the widgets and keeps them in step with it.
 *
 * It checks for updates when it opens (no Check button): to check again, open it again.
 * An install or an app update goes on when the screen is closed; opening it again shows
 * the same busy buttons (the installer's log tells; the app update is a flag in memory).
 */

#include "platform.h"
#include "minijson.h"
#include "update_modal.h"
#include "update_check.h"
#include "update_view.h"
#include "app_updates.h"
#include "display.h"
#include "i18n.h"
#include "settings.h"
#include "theme.h"
#include "screens.h"
#include "ui_page.h"
#include "ui_form.h"   /* UI_FORM_BTN_H: the standard button height */
#include "ui_style.h"
#include <fcntl.h>
#include <sys/wait.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef BUILD_VERSION
#define BUILD_VERSION "dev"
#endif

#define UPD_LOG_PATH "/var/volatile/tmp/selfinstall.log"
#define UPD_STEP_COUNT UPD_STEPS_TOTAL
#define UPD_START_GRACE_S 30      /* after "Update freetoon": wait this long for the installer's first line */
#define UPD_PINNED_MAX_S 600      /* an install started here that is still not done after this long is let go */
#define UPD_ALIVE_GRACE_S 15      /* a "running" log this quiet, without the installer's script file, is a dead installer */
#define UPD_RESTART_GUARD_S 120   /* this screen asks for a UI restart at most once in this time (see request_restart) */
#define UPD_APPS_LIST_MAX 24

static const char * const UPD_STEPS[UPD_STEP_COUNT] = {
    "Nieuwste versie opzoeken", "Binary downloaden", "Download controleren",
    "Helpers + assets", "Binary plaatsen", "UI herstarten",
};
static const char * const UPD_STEPS_EN[UPD_STEP_COUNT] = {
    "Find latest version", "Download binary", "Verify download",
    "Helpers + assets", "Place binary", "Restart UI",
};

/* The installer's log. TOONUI_UPDATE_LOG moves it (the simulator and the tests write their own). */
static const char * log_path(void) {
    const char * e = getenv("TOONUI_UPDATE_LOG");
    return (e && *e) ? e : UPD_LOG_PATH;
}

/* The about text: shown as the notes when no release notes are known. */
static const char ABOUT_TEXT[] =
    "freetoon - an independent LVGL UI for the Eneco Toon, by Ierlandfan/Toonz.\n"
    "Released under the MIT License.\n\n"
    "Thanks to Quby / Eneco for the underlying Toon platform and the\n"
    "BoxTalk / Quby protocol structure this UI builds on. The stock Toon\n"
    "binaries and keteladapter firmware remain (c) Eneco / Quby and are\n"
    "not redistributed or modified by this project.\n\n"
    "Built with open-source components:\n"
    "  - LVGL - embedded UI library (MIT) (c) LVGL Kft\n"
    "  - QR-Code-generator (MIT) (c) Project Nayuki\n"
    "  - LodePNG (zlib) (c) Lode Vandevenne\n"
    "  - OTGW HTTP firmware (c) Robert van den Breemen\n"
    "  - Itho-WiFi REST add-on (c) Arjen Hiemstra\n"
    "  - HomeWizard P1, Buienradar, NOS feeds - public APIs";

/* ------------------------------------------------------------------------- state */

static bool s_update_minimized = false;       /* the home banner is folded into the small icon */

static ui_page_t   s_pg;                      /* s_pg.root == NULL: the screen is not open */
static lv_timer_t *s_timer = NULL;
static long        s_opened_epoch = 0;

static struct {
    lv_obj_t * status, * hdr_spin;
    lv_obj_t * cur_val, * latest_val, * cur_lbl, * latest_lbl;       /* FreeToon: "Je draait" / "Nieuwste versie" */
    lv_obj_t * retoon_cur, * retoon_latest;                          /* ReToon, the same two lines */
    lv_obj_t * seg, * seg_stable, * seg_beta;                        /* the channel (ui_form_modes) */
    lv_obj_t * pick_bar, * pick_num;                                 /* "Update melden met": the green bar or the number on the gear */
    lv_obj_t * more_btn;                                             /* Release-notes... */
    lv_obj_t * card_ft, * sw_ft, * card_apps, * sw_apps, * apps_line;
    lv_obj_t * b_apps, * b_apps_lbl, * b_install, * b_install_lbl;
    lv_obj_t * b_retoon, * b_retoon_lbl, * g_retoon;
    lv_obj_t * b_apps_spin, * b_install_spin, * b_retoon_spin;
    char notes_tag[UPDATE_VERSION_MAX];                              /* what the notes page shows (kept for the tests) */
    char notes_title[64];
    char notes_body[400];
} W;

/* Install state */
static int  s_install_pinned = 0;             /* the user pressed Update freetoon in this run of the UI */
static long s_install_t0 = 0;                 /* when (monotonic seconds: the wall clock may jump with NTP) */
static int  s_install_not_started = 0;        /* the installer never wrote a line: say so, once */

/* Seconds on a clock that does not jump (the Toon's wall clock does, when NTP sets it). */
static long mono_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec;
}
static lv_coord_t s_w_status, s_w_apps;   /* label widths: texts are cut to them by fit_text() */
static int  s_busy = 0;                       /* an install or an app update is going on (set by refresh) */
static int  s_restart_ticks = 0;
static int  s_restart_asked = 0;

/* "Update all apps" state (the work runs in its own thread) */
static int s_apps_updating = 0;
static int s_apps_failed = 0;

/* ReToon OS updater state (toon-update check / install -> /run/toon/update) */
static int s_rt_running = 0;
static int s_rt_installing = 0;

typedef struct {
    char state[24];
    char app[32];
    char text[128];
} rt_status_t;

static void read_retoon_version(char * out, size_t n) {
    out[0] = '\0';
    FILE * f = fopen("/etc/retoon-version", "r");
    if (!f) return;
    if (fgets(out, (int)n, f)) {
        size_t len = strlen(out);
        while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r' || out[len - 1] == ' '))
            out[--len] = '\0';
    }
    fclose(f);
}

static int read_retoon_status(rt_status_t * st) {
    memset(st, 0, sizeof *st);
    FILE * f = fopen("/run/toon/update", "r");
    if (!f) return 0;
    char buf[1024];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = '\0';
    mj_str(buf, "state", st->state, sizeof st->state);
    mj_str(buf, "app", st->app, sizeof st->app);
    mj_str(buf, "text", st->text, sizeof st->text);
    return st->state[0] != '\0';
}

static void start_retoon_cmd(int install);

static void * retoon_thread(void * arg) {
    int install = (int)(intptr_t)arg;
    struct stat st;
    int trunc = (stat("/tmp/retoon-update.log", &st) == 0 && st.st_size > 65536);
    int logfd = open("/tmp/retoon-update.log",
                     O_WRONLY | O_CREAT | (trunc ? O_TRUNC : O_APPEND), 0644);
    if (logfd >= 0) {
        const char * hdr = install ? "\n=== toon-update install ===\n"
                                   : "\n=== toon-update check ===\n";
        ssize_t wr = write(logfd, hdr, strlen(hdr));
        (void)wr;
    }
    pid_t pid = fork();
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            if (devnull > 2) close(devnull);
        }
        if (logfd >= 0) {
            dup2(logfd, STDOUT_FILENO);
            dup2(logfd, STDERR_FILENO);
            if (logfd > 2) close(logfd);
        }
        char * const argv[] = {
            "sh", "-c",
            install ? "toon-update install" : "toon-update check",
            NULL
        };
        execv("/bin/sh", argv);
        _exit(127);
    }
    if (logfd >= 0) close(logfd);
    if (pid > 0) {
        int status = 0;
        waitpid(pid, &status, 0);
    }
    if (install) __atomic_store_n(&s_rt_installing, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_rt_running, 0, __ATOMIC_RELEASE);
    return NULL;
}

/* Test hooks */
static int s_test_no_check = 0;
static int s_test_no_spawn = 0;    /* start no installer, apps thread, toon-update or UI restart */
static int s_test_checks = 0;       /* how often a check was asked for (counted even when no_check is set) */
static int s_test_restarts = 0;     /* how often the screen asked for a UI restart */

static void start_retoon_cmd(int install) {
    if (s_test_no_spawn) return;
    if (__atomic_exchange_n(&s_rt_running, 1, __ATOMIC_ACQ_REL) != 0) return;
    if (install) __atomic_store_n(&s_rt_installing, 1, __ATOMIC_RELEASE);
    pthread_t t;
    if (pthread_create(&t, NULL, retoon_thread, (void *)(intptr_t)install) == 0) {
        pthread_detach(t);
    } else {
        if (install) __atomic_store_n(&s_rt_installing, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&s_rt_running, 0, __ATOMIC_RELEASE);
    }
}

/* The one place the screen asks for a UI restart (so a test can count them).
 *
 * A restart that does not cure what asked for it would repeat for ever: the launcher counts a
 * restart with a marker as deliberate, so its crash-loop guard never stops it. So: at most one
 * restart from this screen in UPD_RESTART_GUARD_S, remembered in a file (a process that was just
 * restarted knows). */
static const char * restart_guard_path(void) {
    const char * e = getenv("TOONUI_UPDATE_RESTART_GUARD");
    return (e && *e) ? e : "/var/volatile/tmp/toonui_update_restart";
}

static void request_restart(void) {
    struct stat st;
    if (stat(restart_guard_path(), &st) == 0) {
        long age = (long)(time(NULL) - st.st_mtime);
        if (age >= 0 && age < UPD_RESTART_GUARD_S) {      /* (a wall clock that stepped back, age < 0, does not block) */
            fprintf(stderr, "[update] restart asked again after %ld s: not restarting\n", age);
            return;
        }
    }
    FILE * f = fopen(restart_guard_path(), "w");
    if (f) fclose(f);
    __atomic_add_fetch(&s_test_restarts, 1, __ATOMIC_RELAXED);
    if (!s_test_no_spawn) ui_request_restart();
}

/* ------------------------------------------------------------------------- version / skipped */

/* Is this release the one that is running? Compared up to a "-suffix" (a git-describe build). */
static bool tag_is_running_build(const char * t) {
    if (!t[0]) return false;
    size_t tn = strcspn(t, "-");
    size_t bn = strcspn(BUILD_VERSION, "-");
    return (tn == bn && strncmp(t, BUILD_VERSION, tn) == 0);
}

bool update_modal_already_installed(void) {
    char t[UPDATE_VERSION_MAX];
    update_state_lock();                       /* the checker may be writing the version */
    snprintf(t, sizeof t, "%s", g_update_state.latest_version);
    update_state_unlock();
    return tag_is_running_build(t);
}

int update_modal_offered(char * ver, size_t n) {
    char t[UPDATE_VERSION_MAX];
    update_state_lock();
    int avail = g_update_state.available;
    snprintf(t, sizeof t, "%s", g_update_state.latest_version);
    update_state_unlock();
    if (ver) snprintf(ver, n, "%s", t);
    return avail && !tag_is_running_build(t) && !(t[0] && !strcmp(t, settings.update_skipped_version));
}

bool update_modal_is_minimized(void) { return s_update_minimized; }
void update_modal_set_minimized(bool min) { s_update_minimized = min; }

const char * update_modal_get_skipped_version(void) { return settings.update_skipped_version; }

void update_modal_set_skipped_version(const char * ver) {
    snprintf(settings.update_skipped_version, sizeof settings.update_skipped_version, "%s", ver ? ver : "");
    settings_save();
}

/* ------------------------------------------------------------------------- widget helpers */

static uint32_t c_blue(void)  { return settings.home_light_mode ? 0x1d4ed8 : 0x2e6e9e; }
static uint32_t c_card(void)  { return THEME_CARD_BG; }

static void set_text(lv_obj_t * l, const char * t) {
    if (l && strcmp(lv_label_get_text(l), t) != 0) lv_label_set_text(l, t);   /* only on change: a re-set label redraws */
}
static void set_hidden(lv_obj_t * o, int hide) {
    if (!o) return;
    if (hide != lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
        if (hide) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}
static void set_color(lv_obj_t * l, uint32_t c) {
    if (l && lv_obj_get_style_text_color(l, 0).full != lv_color_hex(c).full) lv_obj_set_style_text_color(l, lv_color_hex(c), 0);
}
/* Usable or greyed out and locked (40 % opacity carries over to the children). */
static void set_usable(lv_obj_t * o, int usable) {
    if (!o) return;
    if (usable == !lv_obj_has_state(o, LV_STATE_DISABLED)) return;
    if (usable) { lv_obj_clear_state(o, LV_STATE_DISABLED); lv_obj_set_style_opa(o, LV_OPA_COVER, 0); }
    else        { lv_obj_add_state(o, LV_STATE_DISABLED);   lv_obj_set_style_opa(o, settings.home_light_mode ? LV_OPA_60 : LV_OPA_40, 0); }
}

static lv_obj_t * mk_card(lv_obj_t * parent, lv_coord_t x, lv_coord_t y, lv_coord_t w, lv_coord_t h, uint32_t bg) {
    lv_obj_t * c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_set_pos(c, x, y);
    lv_obj_set_size(c, w, h);
    lv_obj_set_style_bg_color(c, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, RAD_CARD, 0);
    if (settings.home_light_mode) {
        lv_obj_set_style_border_width(c, 1, 0);
        lv_obj_set_style_border_color(c, lv_color_hex(THEME_BORDER), 0);
    }
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    return c;
}

static lv_obj_t * mk_label(lv_obj_t * parent, const lv_font_t * f, uint32_t col, const char * txt) {
    lv_obj_t * l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_text(l, txt);
    return l;
}

static lv_obj_t * mk_btn(lv_obj_t * parent, uint32_t bg, lv_event_cb_t cb, lv_obj_t ** lbl_out) {
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_radius(b, RAD_CARD, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(b);
    lv_obj_set_style_text_font(l, SF(20), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_center(l);
    if (lbl_out) *lbl_out = l;
    return b;
}

static void place(lv_obj_t * o, lv_coord_t x, lv_coord_t y, lv_coord_t w, lv_coord_t h) {
    if (lv_obj_get_x(o) != x || lv_obj_get_y(o) != y) lv_obj_set_pos(o, x, y);
    if (lv_obj_get_width(o) != w || lv_obj_get_height(o) != h) lv_obj_set_size(o, w, h);
}

/* A small spinner that exists only while it is shown (a hidden one would keep animating). */
static void spinner_want(lv_obj_t ** slot, lv_obj_t * parent, int want, lv_coord_t size, uint32_t col) {
    if (want && !*slot) {
        *slot = lv_spinner_create(parent, 1000, 60);
        lv_obj_set_size(*slot, size, size);
        lv_obj_set_style_arc_width(*slot, 3, LV_PART_MAIN);
        lv_obj_set_style_arc_width(*slot, 3, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(*slot, lv_color_hex(0x000000), LV_PART_MAIN);
        lv_obj_set_style_arc_opa(*slot, LV_OPA_20, LV_PART_MAIN);
        lv_obj_set_style_arc_color(*slot, lv_color_hex(col), LV_PART_INDICATOR);
        lv_obj_clear_flag(*slot, LV_OBJ_FLAG_CLICKABLE);
    } else if (!want && *slot) {
        lv_obj_del(*slot);
        *slot = NULL;
    }
}

/* A button's text, with a spinner left of it while it is busy. */
static void btn_text(lv_obj_t * btn, lv_obj_t * lbl, lv_obj_t ** spin, const char * txt, int busy) {
    set_text(lbl, txt);
    spinner_want(spin, btn, busy, SX(26), 0xffffff);
    if (busy) {
        lv_point_t sz;
        lv_txt_get_size(&sz, txt, SF(20), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        lv_obj_align(lbl, LV_ALIGN_CENTER, SX(18), 0);
        lv_obj_align(*spin, LV_ALIGN_CENTER, SX(18) - sz.x / 2 - SX(26), 0);
    } else {
        lv_obj_align(lbl, LV_ALIGN_CENTER, 0, 0);
    }
}

/* ------------------------------------------------------------------------- the installer's log */

/* The installer's own script while it runs (update_spawn_installer downloads it here and removes it when done). */
static const char * script_path(void) {
    const char * e = getenv("TOONUI_UPDATE_SCRIPT");
    return (e && *e) ? e : "/var/volatile/tmp/ft_install.sh";
}

/* Only the "@@" lines of the log (the rest is the installer's chatter, possibly long). The log is
 * read again only when it changed (size or time), and not at all when it is old and nothing was
 * started here: the screen asks every 500 ms. */
static upd_inst_t read_install(upd_log_t * lg) {
    static struct { time_t mtime; off_t size; upd_log_t parsed; int valid; } cache;
    memset(lg, 0, sizeof *lg);
    struct stat st;
    if (stat(log_path(), &st) != 0) { cache.valid = 0; return UPD_INST_IDLE; }
    long age = (long)(time(NULL) - st.st_mtime);
    if (age < 0) age = 0;
    if (age > UPD_LOG_FAILED_MAX_AGE_S && !s_install_pinned) return UPD_INST_IDLE;   /* too old to count */
    if (!(cache.valid && cache.mtime == st.st_mtime && cache.size == st.st_size)) {
        static char buf[8192];
        size_t used = 0;
        buf[0] = 0;
        FILE * f = fopen(log_path(), "r");
        if (!f) return UPD_INST_IDLE;
        char line[512];
        while (fgets(line, sizeof line, f)) {
            if (line[0] != '@' || line[1] != '@') continue;
            size_t n = strlen(line);
            if (used + n + 1 >= sizeof buf) break;
            memcpy(buf + used, line, n + 1);
            used += n;
        }
        fclose(f);
        upd_log_parse(buf, &cache.parsed);
        cache.mtime = st.st_mtime;
        cache.size = st.st_size;
        cache.valid = 1;
    }
    *lg = cache.parsed;
    upd_inst_t ph = upd_inst_phase(lg, age);
    /* An installer that died (killed, out of memory) leaves a log that looks "running" for five
     * minutes. While it runs, its script file exists; without the file, and quiet for a few
     * seconds (it writes the log just before it removes the file), it is gone. */
    if (ph == UPD_INST_RUNNING && age > UPD_ALIVE_GRACE_S && access(script_path(), F_OK) != 0) return UPD_INST_IDLE;
    return ph;
}

/* ------------------------------------------------------------------------- actions */

static void start_check(void) {
    if (!settings.update_check_enabled) return;
    s_test_checks++;
    if (s_test_no_check) return;
    update_check_async();       /* a check already running does one more round */
}

void update_modal_check_now(void) {
    if (s_install_pinned || __atomic_load_n(&s_apps_updating, __ATOMIC_ACQUIRE)) return;
    /* Not again within ten minutes (one minute after a check that failed): GitHub answers a house about 60 times an hour, and
     * then refuses every Toon in it. */
    long now = (long)time(NULL);
    update_state_lock();
    long last = g_update_state.last_check_epoch, wait = g_update_state.last_check_ok ? 600 : 60;
    update_state_unlock();
    if (last <= 0 || now < last || now - last >= wait) start_check();
    static long rt_last = 0;
    if (platform_is_retoon() && !s_test_no_check && (rt_last == 0 || now < rt_last || now - rt_last >= 600)) {
        rt_last = now;
        start_retoon_cmd(0);
    }
}

int update_modal_retoon_info(char * cur, size_t cn, char * latest, size_t ln) {
    if (cur && cn) cur[0] = 0;
    if (latest && ln) latest[0] = 0;
    if (!platform_is_retoon()) return 0;
    if (cur && cn) read_retoon_version(cur, cn);
    rt_status_t st;
    if (read_retoon_status(&st) && !strcmp(st.state, "available")) {
        if (latest && ln) snprintf(latest, ln, "%s", st.app);
        return 1;
    }
    return 0;
}

static void * apps_thread(void * arg) {
    (void)arg;
    int n = app_updates_install_all();
    __atomic_store_n(&s_apps_failed, n == 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_apps_updating, 0, __ATOMIC_RELEASE);
    if (n > 0) {
        /* a new plugin .so is only loaded at start-up */
        fprintf(stderr, "[apps] %d app(s) updated - restarting UI\n", n);
        sleep(3);
        request_restart();
    }
    return NULL;
}

/* The X (ui_page closes the page itself after this). */
static int on_page_close(void * ud) {
    (void)ud;
    if (update_modal_offered(NULL, 0)) s_update_minimized = true;      /* seen: the bar becomes the small icon */
    settings_updates_refresh();       /* opened from Settings: the number on its tile */
    return 0;
}

static void on_install(lv_event_t * e) {
    (void)e;
    if (s_busy) return;
    if (update_modal_already_installed()) return;
    /* Start from an empty log, so a failed run from before is not shown for this one. */
    FILE * f = fopen(log_path(), "w");
    if (f) fclose(f);
    s_install_pinned = 1;
    s_install_t0 = mono_s();
    s_install_not_started = 0;
    s_restart_ticks = 0;
    s_restart_asked = 0;
    if (!s_test_no_spawn) update_spawn_installer(log_path(), 1);
    update_modal_tick();
}

static void on_apps(lv_event_t * e) {
    (void)e;
    if (s_busy) return;
    if (app_updates_get(NULL, 0) <= 0) return;
    __atomic_store_n(&s_apps_failed, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_apps_updating, 1, __ATOMIC_RELEASE);
    pthread_t t;
    if (s_test_no_spawn) { /* the test ends it itself */ }
    else if (pthread_create(&t, NULL, apps_thread, NULL) == 0) pthread_detach(t);
    else __atomic_store_n(&s_apps_updating, 0, __ATOMIC_RELEASE);
    update_modal_tick();
}

static void on_retoon(lv_event_t * e) {
    (void)e;
    if (s_busy) return;
    rt_status_t st;
    if (read_retoon_status(&st) && !strcmp(st.state, "done")) {
        ui_request_reboot();
        return;
    }
    start_retoon_cmd(1);
    update_modal_tick();
}

/* Auto-update needs the background checker. When update checks were off
 * (toonui.cfg / web API), switching an auto-update on turns them back on
 * and starts the checker, instead of a switch that silently does nothing. */
static void ensure_checker(int want) {
    if (!want || settings.update_check_enabled) return;
    settings.update_check_enabled = 1;
    update_check_start();
}

static void on_auto_update_toggle(lv_event_t * e) {
    lv_obj_t * sw = lv_event_get_target(e);
    settings.auto_update_enabled = lv_obj_has_state(sw, LV_STATE_CHECKED) ? 1 : 0;
    ensure_checker(settings.auto_update_enabled);
    settings_save();
}

static void on_auto_update_apps_toggle(lv_event_t * e) {
    lv_obj_t * sw = lv_event_get_target(e);
    settings.auto_update_apps = lv_obj_has_state(sw, LV_STATE_CHECKED) ? 1 : 0;
    ensure_checker(settings.auto_update_apps);
    settings_save();
}

static void paint_picks(void);
/* "Update melden met": 1 = the green bar on the home screen (and the Update screen opens once by itself), 0 = only the number
 * on the gear. */
static void on_pick(lv_event_t * e) {
    int bar = (int)(intptr_t)lv_event_get_user_data(e);
    if (settings.update_banner == bar) return;
    settings.update_banner = bar;
    settings_save();
    paint_picks();
}

static void on_channel(lv_event_t * e) {
    if (s_busy) return;
    int beta = (int)(intptr_t)lv_event_get_user_data(e);
    if (settings.update_channel == beta) return;
    settings.update_channel = beta;
    settings_save();
    /* What was found belongs to the other channel: hide it until the new check has answered,
     * so nobody installs a release of the channel they just left. */
    update_state_lock();
    g_update_state.available = 0;
    g_update_state.dev_release = 0;
    update_state_unlock();
    start_check();      /* the other channel may have another newest release */
    update_modal_tick();
}

/* ------------------------------------------------------------------------- second pages */

/* All release notes, full screen, one release at a time: the release that is offered (or the running one) first, the buttons
 * below lead to the newer and the older releases. The markdown is laid out: "## Kop" is a heading, "- " or "* " a bullet, the
 * first **woorden** of a line bold (its title). Everything else is a paragraph. Nothing is cut off: one object per line, and a
 * release taller than NOTES_PAGE_H is shown in parts ("Deel 2"), so the box never reaches LVGL's coordinate limit (8191 px). */
#define NOTES_PAGE_H 6000          /* design px of text on one page */
#define NOTES_PARTS_MAX 24

static struct {
    ui_page_t pg;
    lv_obj_t * box, * prev, * next;
    int rel, nrel, part, more;
    int part_start[NOTES_PARTS_MAX + 1];   /* where each part of the release starts in its notes */
    char tag[UPDATE_VERSION_MAX];
} NP;
static char s_np_text[UPDATE_CHANGELOG_MAX + 1];   /* the changelog as the page opened (the checker may rewrite it) */
static char s_np_notes[UPDATE_CHANGELOG_MAX + 1];   /* one release, whole (it may be as long as the changelog) */

/* A paragraph with its first **bold** part (the title of a point) in the bold font, in a spangroup `w` px wide. */
static lv_obj_t * notes_para(lv_obj_t * parent, const char * p, size_t n, lv_coord_t w, const lv_font_t * f, uint32_t col) {
    lv_obj_t * sg = lv_spangroup_create(parent);
    lv_obj_set_width(sg, w);
    lv_obj_set_height(sg, LV_SIZE_CONTENT);
    lv_spangroup_set_mode(sg, LV_SPAN_MODE_BREAK);
    lv_obj_set_style_text_font(sg, f, 0);
    lv_obj_set_style_text_color(sg, lv_color_hex(col), 0);
    char * buf = lv_mem_alloc(n + 1);
    if (!buf) return sg;
    memcpy(buf, p, n); buf[n] = 0;
    ui_text_known(buf, f);
    int bold = 0, pairs = 0;                   /* only the first **title** is bold; later ** words read as plain text */
    for (char * s = buf; s && *s; ) {
        char * m = strstr(s, "**");
        if (m) *m = 0;
        if (*s) {
            if (bold && pairs == 0) ui_text_known(s, disp_font_bold(f));    /* the bold font has fewer characters */
            lv_span_t * sp = lv_spangroup_new_span(sg);
            lv_span_set_text(sp, s);           /* the span keeps its own copy */
            if (bold && pairs == 0) {
                lv_style_set_text_font(&sp->style, disp_font_bold(f));
                lv_style_set_text_color(&sp->style, lv_color_hex(THEME_TEXT_HI));
            }
        }
        if (!m) break;
        if (bold) pairs++;
        bold = !bold;
        s = m + 2;
    }
    lv_mem_free(buf);
    lv_spangroup_refr_mode(sg);
    return sg;
}

/* Lay out the notes from byte `from`; stop before the page is full. Returns where the next part starts, or -1 when all is shown. */
static int notes_fill(lv_obj_t * box, const char * text, int from) {
    const lv_coord_t w = lv_obj_get_content_width(box) - SX(10), ind = SX(22);
    const lv_font_t * f = SF(18);
    const uint32_t body = settings.home_light_mode ? 0x34465a : 0xc0ccd8;
    lv_coord_t est = 0;
    int shown = 0;
    for (const char * p = text + from; *p; ) {
        const char * nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        while (n && (p[n - 1] == '\r' || p[n - 1] == ' ')) n--;
        const char * s = p;
        while (n && (*s == ' ' || *s == '\t')) { s++; n--; }
        if (shown && n && est > SY(NOTES_PAGE_H)) return (int)(p - text);   /* the rest on the next part */
        lv_obj_t * o = NULL;
        if (!n) { /* empty line: nothing, the row gap is enough */ }
        else if (n > 2 && s[0] == '#') {
            while (n && *s == '#') { s++; n--; }
            while (n && *s == ' ') { s++; n--; }
            o = notes_para(box, s, n, w, SF(20), THEME_TEXT_HI);
            if (shown) lv_obj_set_style_pad_top(o, SY(8), 0);
        } else if (n > 2 && (s[0] == '-' || s[0] == '*') && s[1] == ' ') {
            o = lv_obj_create(box);
            lv_obj_remove_style_all(o);
            lv_obj_set_size(o, w, LV_SIZE_CONTENT);
            lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
            lv_obj_t * dot = mk_label(o, f, body, "-");
            lv_obj_set_pos(dot, SX(4), 0);
            lv_obj_t * t = notes_para(o, s + 2, n - 2, w - ind, f, body);
            lv_obj_set_pos(t, ind, 0);
        } else {
            o = notes_para(box, s, n, w, f, body);
        }
        if (o) {
            lv_obj_update_layout(o);
            est += lv_obj_get_height(o) + SY(4);
            shown++;
        }
        if (!nl) break;
        p = nl + 1;
    }
    return -1;
}

static void notes_show(void);
static void on_notes_prev(lv_event_t * e) {
    (void)e;
    if (NP.part > 0) NP.part--;
    else if (NP.rel > 0) { NP.rel--; NP.part = 0; }
    notes_show();
}
static void on_notes_next(lv_event_t * e) {
    (void)e;
    if (NP.more && NP.part < NOTES_PARTS_MAX - 1) NP.part++;
    else if (NP.rel + 1 < NP.nrel) { NP.rel++; NP.part = 0; }
    notes_show();
}
static void notes_btn_text(lv_obj_t * b, const char * t) {
    lv_obj_t * l = lv_obj_get_child(b, 0);
    if (l) lv_label_set_text(l, t);
}

/* Show part NP.part of release NP.rel, and the buttons to what is around it. */
static void notes_show(void) {
    if (!NP.pg.root) return;
    char other[UPDATE_VERSION_MAX];
    if (NP.nrel > 0) upd_nth_release(s_np_text, NP.rel, NP.tag, sizeof NP.tag, s_np_notes, sizeof s_np_notes);
    if (NP.part == 0) NP.part_start[0] = 0;
    char title[64];
    snprintf(title, sizeof title, tr("Release-notes %s", "Release notes %s"), NP.tag);
    ui_page_set_title(&NP.pg, title);
    lv_obj_clean(NP.box);
    int nxt = notes_fill(NP.box, s_np_notes, NP.part_start[NP.part]);
    NP.more = nxt >= 0;
    if (NP.more) NP.part_start[NP.part + 1] = nxt;
    char sub[96];
    if (NP.part > 0 || NP.more) snprintf(sub, sizeof sub, tr("Je draait %s  -  deel %d", "You run %s  -  part %d"), BUILD_VERSION, NP.part + 1);
    else snprintf(sub, sizeof sub, tr("Je draait %s", "You run %s"), BUILD_VERSION);
    ui_page_set_subtitle(&NP.pg, sub);
    lv_obj_scroll_to_y(NP.box, 0, LV_ANIM_OFF);

    char t[48];
    int prev = NP.part > 0 || NP.rel > 0, next = NP.more || NP.rel + 1 < NP.nrel;
    if (NP.part > 0) snprintf(t, sizeof t, LV_SYMBOL_LEFT "  %s %d", tr("Deel", "Part"), NP.part);
    else if (NP.rel > 0) {
        char dummy[8];
        upd_nth_release(s_np_text, NP.rel - 1, other, sizeof other, dummy, sizeof dummy);
        snprintf(t, sizeof t, LV_SYMBOL_LEFT "  %s", other);
    }
    if (prev) notes_btn_text(NP.prev, t);
    if (prev) lv_obj_clear_flag(NP.prev, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(NP.prev, LV_OBJ_FLAG_HIDDEN);
    if (NP.more) snprintf(t, sizeof t, "%s %d  " LV_SYMBOL_RIGHT, tr("Deel", "Part"), NP.part + 2);
    else if (next) {
        char dummy[8];
        upd_nth_release(s_np_text, NP.rel + 1, other, sizeof other, dummy, sizeof dummy);
        snprintf(t, sizeof t, "%s  " LV_SYMBOL_RIGHT, other);
    }
    if (next) notes_btn_text(NP.next, t);
    if (next) lv_obj_clear_flag(NP.next, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(NP.next, LV_OBJ_FLAG_HIDDEN);
}

static void on_notes_delete(lv_event_t * e) {
    if (lv_event_get_target(e) == NP.pg.root) memset(&NP, 0, sizeof NP);
}

static void on_more(lv_event_t * e) {
    (void)e;
    memset(&NP, 0, sizeof NP);
    update_state_lock();        /* the checker may be rewriting it */
    snprintf(s_np_text, sizeof s_np_text, "%s", g_update_state.changelog);
    snprintf(s_np_notes, sizeof s_np_notes, "%s", g_update_state.release_notes[0] ? g_update_state.release_notes : ABOUT_TEXT);
    update_state_unlock();
    NP.nrel = upd_release_count(s_np_text);
    snprintf(NP.tag, sizeof NP.tag, "%s", W.notes_tag[0] ? W.notes_tag : BUILD_VERSION);
    for (int i = 0; i < NP.nrel; i++) {                 /* open on the release the Update screen talks about */
        char t[UPDATE_VERSION_MAX], dummy[8];
        upd_nth_release(s_np_text, i, t, sizeof t, dummy, sizeof dummy);
        if (!strcmp(t, NP.tag)) { NP.rel = i; break; }
    }
    NP.pg = ui_page_create("", UI_PAGE_OVERLAY);
    lv_obj_add_event_cb(NP.pg.root, on_notes_delete, LV_EVENT_DELETE, NULL);
    const lv_coord_t bh = SY(UI_FORM_BTN_H), by = DISP_VER - SY(14) - bh, top = SY(86);
    NP.box = mk_card(NP.pg.root, SX(24), top, DISP_HOR - 2 * SX(24), by - SY(12) - top, THEME_ROW_BG_ALT);
    lv_obj_set_style_pad_all(NP.box, SX(16), 0);
    lv_obj_set_style_pad_row(NP.box, SY(4), 0);
    lv_obj_set_flex_flow(NP.box, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_flag(NP.box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(NP.box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(NP.box, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_update_layout(NP.box);
    NP.prev = ui_form_button(NP.pg.root, "", 220, 0, on_notes_prev, NULL);
    lv_obj_set_pos(NP.prev, SX(24), by);
    NP.next = ui_form_button(NP.pg.root, "", 220, 0, on_notes_next, NULL);
    lv_obj_set_pos(NP.next, DISP_HOR - SX(24) - SX(220), by);
    notes_show();
}

/* The apps with an update, with their versions, and the button to update them all. */
static void on_apps_list_update(lv_event_t * e) {
    lv_obj_t * root = lv_event_get_user_data(e);
    lv_obj_del_async(root);
    on_apps(NULL);
}

static void on_apps_list(lv_event_t * e) {
    (void)e;
    app_upd_info_t list[UPD_APPS_LIST_MAX];
    int n = app_updates_list(list, UPD_APPS_LIST_MAX);
    if (n <= 0 || s_busy) return;
    ui_page_t pg = ui_page_create(tr("App-updates", "App updates"), UI_PAGE_OVERLAY);
    char sub[64];
    snprintf(sub, sizeof sub, n == 1 ? tr("1 app kan worden bijgewerkt", "1 app can be updated")
                                     : tr("%d apps kunnen worden bijgewerkt", "%d apps can be updated"), n);
    ui_page_set_subtitle(&pg, sub);
    lv_coord_t y = SY(86), rh = SY(52), gap = SY(8);
    int shown = n < 7 ? n : 7;       /* what fits above the button; the button updates all of them */
    for (int i = 0; i < shown; i++) {
        lv_obj_t * row = mk_card(pg.root, SX(24), y, DISP_HOR - 2 * SX(24), rh, c_card());
        lv_obj_t * nm = mk_label(row, SF(20), THEME_TEXT_HI, list[i].name);
        lv_obj_set_width(nm, DISP_HOR / 2);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
        lv_obj_align(nm, LV_ALIGN_LEFT_MID, SX(16), 0);
        char v[64];
        if (list[i].installed[0]) snprintf(v, sizeof v, "%s  >  %s", list[i].installed, list[i].version);
        else                      snprintf(v, sizeof v, "%s", list[i].version);
        lv_obj_t * vl = mk_label(row, SF(18), UI_OK, v);
        lv_obj_align(vl, LV_ALIGN_RIGHT_MID, -SX(16), 0);
        y += rh + gap;
    }
    if (n > shown) {
        char more[48];
        snprintf(more, sizeof more, tr("... en %d meer", "... and %d more"), n - shown);
        lv_obj_t * ml = mk_label(pg.root, SF(16), THEME_TEXT_DIM, more);
        lv_obj_align(ml, LV_ALIGN_TOP_LEFT, SX(28), y);
    }
    lv_obj_t * lbl;
    lv_obj_t * b = mk_btn(pg.root, c_blue(), on_apps_list_update, &lbl);
    lv_obj_remove_event_cb(b, on_apps_list_update);   /* mk_btn registered it without user data */
    lv_obj_add_event_cb(b, on_apps_list_update, LV_EVENT_CLICKED, pg.root);
    char bt[64];
    snprintf(bt, sizeof bt, tr("Alle apps bijwerken (%d)", "Update all apps (%d)"), n);
    lv_label_set_text(lbl, bt);
    lv_obj_set_size(b, SX(330), SY(60));
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, SX(24), -SY(16));
}

/* ------------------------------------------------------------------------- refresh */

/* The text cut to at most `lines` lines of width `w` in font `f`, with "..." where it was cut. The
 * label then needs no DOT mode: it always shows the whole of what is in it (and the layout
 * checker sees text that fits). Binary search on the length: about 11 measurements. */
static void fit_text(const char * src, const lv_font_t * f, lv_coord_t w, int lines, char * out, size_t n) {
    static char tmp[UPDATE_NOTES_MAX + 8];
    const lv_coord_t max_h = lv_font_get_line_height(f) * lines;
    lv_point_t sz;
    lv_txt_get_size(&sz, src, f, 0, 0, w, LV_TEXT_FLAG_NONE);
    if (sz.y <= max_h) { snprintf(out, n, "%s", src); return; }
    size_t lo = 0, hi = strlen(src);
    while (lo < hi) {
        size_t mid = (lo + hi + 1) / 2;
        while (mid > lo && (src[mid] & 0xC0) == 0x80) mid--;      /* not inside a UTF-8 character */
        if (mid == lo) break;
        snprintf(tmp, sizeof tmp, "%.*s...", (int)mid, src);
        lv_txt_get_size(&sz, tmp, f, 0, 0, w, LV_TEXT_FLAG_NONE);
        if (sz.y <= max_h) lo = mid; else hi = mid - 1;
    }
    while (lo && (src[lo - 1] == ' ' || src[lo - 1] == '\n')) lo--;    /* no blank before the dots */
    snprintf(out, n, "%.*s...", (int)lo, src);
}

/* What the check thread may rewrite, copied in one go under the lock; the rest of refresh() works
 * on this copy, so it never reads a string the checker is halfway through. */
typedef struct {
    int  update_available;                 /* a release newer than the running build */
    int  dev_release;                      /* a dev build and a release to put on it by hand */
    int  checking, last_ok, last_net;
    long last_epoch;
    char latest[UPDATE_VERSION_MAX];
    char notes_tag[UPDATE_VERSION_MAX];    /* the release the notes shown are of */
    char notes[UPDATE_NOTES_MAX];
} snap_t;

static void snapshot(snap_t * s) {
    /* static: 2 KB each, and only the UI thread comes here */
    static char first_body[UPDATE_NOTES_MAX], release_notes[UPDATE_NOTES_MAX];
    char first_tag[UPDATE_VERSION_MAX];
    int available, dev_release;

    update_state_lock();
    available = g_update_state.available;
    dev_release = g_update_state.dev_release;
    s->checking = update_is_checking();
    s->last_ok = g_update_state.last_check_ok;
    s->last_net = g_update_state.last_check_net;
    s->last_epoch = g_update_state.last_check_epoch;
    snprintf(s->latest, sizeof s->latest, "%s", g_update_state.latest_version);
    snprintf(release_notes, sizeof release_notes, "%s", g_update_state.release_notes);
    int have_first = upd_first_release(g_update_state.changelog, first_tag, sizeof first_tag,
                                       first_body, sizeof first_body);
    update_state_unlock();

    s->update_available = available && !tag_is_running_build(s->latest);
    s->dev_release = dev_release && !s->update_available && s->latest[0];
    if (s->update_available || s->dev_release) {   /* the notes of the release that is offered */
        snprintf(s->notes_tag, sizeof s->notes_tag, "%s", s->latest);
        snprintf(s->notes, sizeof s->notes, "%s", release_notes[0] ? release_notes
                 : (have_first && first_body[0]) ? first_body : tr("(geen notities)", "(no notes)"));
    } else if (have_first) {                    /* the newest release in the changelog = the running one */
        snprintf(s->notes_tag, sizeof s->notes_tag, "%s", first_tag);
        snprintf(s->notes, sizeof s->notes, "%s", first_body[0] ? first_body : tr("(geen notities)", "(no notes)"));
    } else {                                    /* nothing known (checks off, never fetched): the about text */
        snprintf(s->notes_tag, sizeof s->notes_tag, "%s", BUILD_VERSION);
        snprintf(s->notes, sizeof s->notes, "%s", ABOUT_TEXT);
    }
}

/* The names of the apps with an update, "A, B, C" (the label cuts it with "..."). */
static void apps_names(char * out, size_t n) {
    app_upd_info_t list[UPD_APPS_LIST_MAX];
    int cnt = app_updates_list(list, UPD_APPS_LIST_MAX);
    size_t l = 0;
    out[0] = 0;
    for (int i = 0; i < cnt && i < UPD_APPS_LIST_MAX && l + 1 < n; i++) {
        int w = snprintf(out + l, n - l, "%s%s", i ? ", " : "", list[i].name);
        if (w < 0 || (size_t)w >= n - l) break;
        l += (size_t)w;
    }
}

/* The status text (top right) and its colour; also whether the spinner shows. */
static void status_text(const upd_view_t * v, const snap_t * s, upd_inst_t ph, const upd_log_t * lg,
                        char * out, size_t n, uint32_t * col, int * spin) {
    *col = THEME_TEXT_DIM;
    *spin = 0;
    out[0] = 0;
    if (ph == UPD_INST_FAILED) {
        snprintf(out, n, tr("Mislukt bij stap %d: %s", "Failed at step %d: %s"), lg->failed_step,
                 lg->fail_msg[0] ? lg->fail_msg : tr("(zie log)", "(see log)"));
        *col = UI_BAD;
        return;
    }
    if (s_install_not_started && !v->install_busy) {
        snprintf(out, n, "%s", tr("Installeren is niet gestart - controleer internet", "The install did not start - check the internet"));
        *col = UI_BAD;
        return;
    }
    if (v->install_busy) {
        int cur = lg->step;
        if (ph == UPD_INST_DONE || cur >= UPD_STEP_COUNT) {
            snprintf(out, n, "%s", tr("Herstarten... het scherm komt zo terug.", "Restarting... the screen will return shortly."));
        } else if (cur <= 0) {
            snprintf(out, n, "%s", tr("Installeren starten...", "Starting the install..."));
        } else {
            char sub[24] = "";
            if (lg->sub_t > 0 && lg->sub_n <= lg->sub_t) snprintf(sub, sizeof sub, "  %d/%d", lg->sub_n, lg->sub_t);
            snprintf(out, n, tr("Stap %d/%d: %s%s", "Step %d/%d: %s%s"), cur, UPD_STEP_COUNT,
                     tr(UPD_STEPS[cur - 1], UPD_STEPS_EN[cur - 1]), sub);
        }
        return;
    }
    if (v->apps_busy) {
        char name[48];
        int done = 0, total = 0;
        if (app_updates_progress(name, sizeof name, &done, &total) && name[0] && total > 0)
            snprintf(out, n, "%s (%d/%d)", name, done + 1 > total ? total : done + 1, total);
        else
            snprintf(out, n, "%s", tr("Apps bijwerken...", "Updating apps..."));
        return;
    }
    if (__atomic_load_n(&s_apps_failed, __ATOMIC_ACQUIRE)) {
        snprintf(out, n, "%s", tr("App-update mislukt", "App update failed"));
        *col = UI_BAD;
        return;
    }
    switch (v->check) {
    case UPD_CHK_BUSY:
        snprintf(out, n, "%s", tr("Controleren...", "Checking..."));
        *spin = 1;
        break;
    case UPD_CHK_OK: {
        char when[48];
        upd_fmt_when(s->last_epoch, (long)time(NULL), settings.language == LANG_NL, when, sizeof when);
        snprintf(out, n, tr("Gecontroleerd %s", "Checked %s"), when);
        break;
    }
    case UPD_CHK_FAIL:
        snprintf(out, n, "%s", tr("Controle mislukt - geen internet", "Check failed - no internet"));
        *col = UI_BAD;
        break;
    case UPD_CHK_SERVER:
        snprintf(out, n, "%s", tr("GitHub antwoordt niet, probeer het later", "No answer from GitHub, try again later"));
        *col = UI_BAD;
        break;
    case UPD_CHK_LIMIT:
        snprintf(out, n, "%s", tr("GitHub-limiet, probeer het over een uur", "GitHub limit reached, try again in an hour"));
        *col = UI_BAD;
        break;
    case UPD_CHK_OFF:
        snprintf(out, n, "%s", tr("Updatecontrole staat uit", "Update checks are off"));
        break;
    default:
        break;
    }
}

static void apply_header(const upd_view_t * v, const snap_t * s, upd_inst_t ph, const upd_log_t * lg) {
    char st[160];
    uint32_t col;
    int spin;
    status_text(v, s, ph, lg, st, sizeof st, &col, &spin);
    char cut[160];
    fit_text(st, SF(14), s_w_status, 1, cut, sizeof cut);
    set_text(W.status, cut);
    set_color(W.status, col);
    spinner_want(&W.hdr_spin, s_pg.header, spin, SX(18), UI_OK);
    if (W.hdr_spin) {                           /* left of the text, which is right-aligned in its box */
        lv_point_t sz;
        lv_txt_get_size(&sz, cut, SF(14), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        lv_obj_set_pos(W.hdr_spin, lv_obj_get_x2(W.status) + 1 - sz.x - SX(18) - SX(8),
                       lv_obj_get_y(W.status) + (lv_obj_get_height(W.status) - SX(18)) / 2);
    }
}

/* A version row: the value right of its label when it fits there in the big
 * font; a longer one (a build between releases, "1.0.40-35-ga8b58203") goes
 * under the label, smaller and the full width, so it is shown whole. */
static lv_coord_t s_ver_fw, s_ver_pad, s_ver_y[2];
static lv_obj_t * s_ver_obj[2];
static char s_ver_key[2][128];          /* value + label last placed: re-place only on a change */
static void set_version(int row, lv_obj_t * val, lv_obj_t * lbl, const char * t) {
    if (!val || !lbl || row < 0 || row > 1) return;
    char key[128];
    snprintf(key, sizeof key, "%s\x01%s", t, lv_label_get_text(lbl));
    if (s_ver_obj[row] == val && !strcmp(key, s_ver_key[row])) return;   /* no redraw when nothing changed */
    s_ver_obj[row] = val;
    snprintf(s_ver_key[row], sizeof s_ver_key[row], "%s", key);
    set_text(val, t);
    lv_point_t ls, vs;
    lv_txt_get_size(&ls, lv_label_get_text(lbl), SF(16), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_txt_get_size(&vs, t, SF(22), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_coord_t side = s_ver_fw - 2 * s_ver_pad - ls.x - SX(12);
    if (vs.x <= side) {
        lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, s_ver_pad, s_ver_y[row] + SY(6));
        lv_obj_set_style_text_font(val, SF(22), 0);
        lv_obj_set_size(val, side, lv_font_get_line_height(SF(22)));
        lv_obj_set_style_text_align(val, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_align(val, LV_ALIGN_TOP_RIGHT, -s_ver_pad, s_ver_y[row]);
    } else {
        /* two lines above the row's separator (SY(42)): the label at the top */
        lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, s_ver_pad, s_ver_y[row]);
        lv_obj_set_style_text_font(val, SF(14), 0);
        lv_obj_set_size(val, s_ver_fw - 2 * s_ver_pad, lv_font_get_line_height(SF(14)));
        lv_obj_set_style_text_align(val, LV_TEXT_ALIGN_LEFT, 0);
        lv_obj_align(val, LV_ALIGN_TOP_LEFT, s_ver_pad, s_ver_y[row] + lv_font_get_line_height(SF(16)));
    }
}

static void apply_facts(const upd_view_t * v, const snap_t * s) {
    /* A skipped release: the row says so (in amber) instead of getting a line of its own. */
    set_text(W.latest_lbl, v->show_skipped_row ? tr("Overgeslagen versie", "Skipped version")
                                               : tr("Nieuwste versie", "Latest version"));
    set_version(0, W.cur_val, W.cur_lbl, BUILD_VERSION);
    /* The check failed and no earlier one found a newer release: do not call the running version the newest one. */
    int unknown = v->check == UPD_CHK_FAIL || v->check == UPD_CHK_SERVER || v->check == UPD_CHK_LIMIT;
    set_version(1, W.latest_val, W.latest_lbl, (s->update_available || s->dev_release) ? s->latest
                                               : unknown ? tr("onbekend", "unknown") : BUILD_VERSION);
    set_color(W.latest_lbl, v->show_skipped_row ? UI_AMBER : THEME_TEXT_DIM);
    set_color(W.latest_val, v->show_skipped_row ? UI_AMBER : s->update_available ? UI_OK : THEME_TEXT_HI);

    int beta = settings.update_channel ? 1 : 0;
    lv_obj_set_style_bg_color(W.seg_stable, lv_color_hex(beta ? THEME_BTN_BG : c_blue()), 0);
    lv_obj_set_style_bg_color(W.seg_beta, lv_color_hex(beta ? c_blue() : THEME_BTN_BG), 0);
    /* white text on the blue half, the normal text colour on the grey half (white on light grey is unreadable) */
    set_color(lv_obj_get_child(W.seg_stable, 0), beta ? THEME_TEXT_HI : 0xffffff);
    set_color(lv_obj_get_child(W.seg_beta, 0), beta ? 0xffffff : THEME_TEXT_HI);
    set_usable(W.seg, v->controls_enabled);
    set_usable(W.seg_stable, v->controls_enabled);   /* a disabled parent does not block its children */
    set_usable(W.seg_beta, v->controls_enabled);
}

static void apply_notes(const snap_t * s) {
    snprintf(W.notes_tag, sizeof W.notes_tag, "%s", s->notes_tag);
    snprintf(W.notes_title, sizeof W.notes_title, tr("Release-notes %s", "Release notes %s"), s->notes_tag);
    snprintf(W.notes_body, sizeof W.notes_body, "%s", s->notes);
}

static void apply_switches(const upd_view_t * v, const upd_in_t * in) {
    set_usable(W.sw_ft, v->controls_enabled);
    set_usable(W.sw_apps, v->controls_enabled);
    set_usable(W.pick_bar, v->controls_enabled);
    set_usable(W.pick_num, v->controls_enabled);

    char line[200], names[160];
    if (in->apps_updating) {
        snprintf(line, sizeof line, "%s", tr("Apps worden bijgewerkt...", "Updating apps..."));
    } else if (in->apps_n > 0) {
        apps_names(names, sizeof names);
        if (in->apps_n == 1) snprintf(line, sizeof line, tr("1 app-update: %s", "1 app update: %s"), names);
        else snprintf(line, sizeof line, tr("%d app-updates: %s", "%d app updates: %s"), in->apps_n, names);
    } else {
        snprintf(line, sizeof line, "%s", tr("Alle apps zijn up-to-date", "All apps are up to date"));
    }
    char cut[200];
    fit_text(line, SF(16), s_w_apps, 1, cut, sizeof cut);
    set_text(W.apps_line, cut);
    set_color(W.apps_line, in->apps_n > 0 ? UI_AMBER : THEME_TEXT_DIM);
}

/* The buttons, each in its card: Update FreeToon right of Release-notes in the FreeToon card, "Alle apps bijwerken" in Apps,
 * Update ReToon in ReToon. A card without something to do shows no button. */
static void apply_buttons(const upd_view_t * v, const upd_in_t * in) {
    char t[96];
    set_hidden(W.b_install, !v->show_install_btn);
    if (v->show_install_btn) {
        /* The longest text that fits the button (with room for a spinner while busy); the version stands above it too. */
        char c0[64], c1[64];
        const char * c2;
        if (v->install_busy) {
            snprintf(c0, sizeof c0, "%s", tr("FreeToon bijwerken", "Updating FreeToon"));
            snprintf(c1, sizeof c1, "%s", tr("Bijwerken", "Updating"));
            c2 = c1;
        } else if (v->install_anyway) {              /* a release the Toon rolled back from */
            snprintf(c0, sizeof c0, tr("Toch %s installeren", "Install %s anyway"), in->latest);
            snprintf(c1, sizeof c1, tr("Toch %s", "%s anyway"), in->latest);
            c2 = tr("Toch installeren", "Install anyway");
        } else if (v->install_release) {
            snprintf(c0, sizeof c0, tr("Installeer release %s", "Install release %s"), in->latest);
            snprintf(c1, sizeof c1, tr("Installeer %s", "Install %s"), in->latest);
            c2 = tr("Installeer", "Install");
        } else {
            snprintf(c0, sizeof c0, "%s", tr("Update FreeToon", "Update FreeToon"));
            snprintf(c1, sizeof c1, "%s", tr("Bijwerken", "Update"));
            c2 = c1;
        }
        const char * cand[3] = { c0, c1, c2 };
        lv_coord_t room = lv_obj_get_width(W.b_install) - SX(24) - (v->install_busy ? SX(26) + SX(18) : 0);
        const char * pick = c2;
        for (int i = 0; i < 3; i++)
            if (lv_txt_get_width(cand[i], (uint32_t)strlen(cand[i]), lv_obj_get_style_text_font(W.b_install_lbl, 0), 0, LV_TEXT_FLAG_NONE) <= room) { pick = cand[i]; break; }
        snprintf(t, sizeof t, "%s", pick);
        btn_text(W.b_install, W.b_install_lbl, &W.b_install_spin, t, v->install_busy);
        set_usable(W.b_install, v->install_busy ? 1 : v->buttons_enabled);
    }
    /* Release-notes alone takes the whole row; next to Update FreeToon the left half */
    {
        lv_coord_t full = lv_obj_get_width(lv_obj_get_parent(W.more_btn)) - 2 * SX(18);
        lv_coord_t half = (full - SX(10)) / 2;
        lv_coord_t want = v->show_install_btn ? half : full;
        if (lv_obj_get_width(W.more_btn) != want) lv_obj_set_width(W.more_btn, want);
    }

    set_hidden(W.b_apps, !v->show_apps_btn);
    if (v->show_apps_btn) {
        if (v->apps_busy) snprintf(t, sizeof t, "%s", tr("Apps bijwerken", "Updating apps"));
        else snprintf(t, sizeof t, tr("Alle apps bijwerken (%d)", "Update all apps (%d)"), in->apps_n);
        btn_text(W.b_apps, W.b_apps_lbl, &W.b_apps_spin, t, v->apps_busy);
        set_usable(W.b_apps, v->apps_busy ? 1 : v->buttons_enabled);   /* the busy one stays bright */
    }

    if (W.b_retoon) {
        rt_status_t rt;
        int rt_has = read_retoon_status(&rt);
        int rt_busy = (__atomic_load_n(&s_rt_installing, __ATOMIC_ACQUIRE) &&
                       __atomic_load_n(&s_rt_running, __ATOMIC_ACQUIRE)) ||
                      (rt_has && !strcmp(rt.state, "working"));
        int rt_done = rt_has && !strcmp(rt.state, "done");
        int rt_avail = rt_has && (!strcmp(rt.state, "available") || !strcmp(rt.state, "error"));
        int show_rt = rt_busy || rt_done || rt_avail;
        set_hidden(W.b_retoon, !show_rt);
        if (show_rt) {
            if (rt_busy) snprintf(t, sizeof t, "%s", tr("ReToon bijwerken", "Updating ReToon"));
            else if (rt_done) snprintf(t, sizeof t, "%s", tr("Herstarten", "Restart"));
            else snprintf(t, sizeof t, "%s", tr("Update ReToon", "Update ReToon"));
            btn_text(W.b_retoon, W.b_retoon_lbl, &W.b_retoon_spin, t, rt_busy);
            set_usable(W.b_retoon, rt_busy ? 1 : v->buttons_enabled);
        }
    }
}

/* Bring every widget in step with the state. Runs every 500 ms and after each press, so it only
 * touches a widget when its value changed (set_text, set_hidden, set_usable, place compare first). */
static void refresh(void) {
    if (!s_pg.root) return;

    /* the installer: from its log, or the grace period after the user pressed Install.
     * A log that reached step 6 only means "restarting" in the process that started the
     * install: after the restart the new process sees the same log (written seconds ago) and
     * must not restart again, nor lock the screen for 5 minutes. */
    upd_log_t lg;
    upd_inst_t ph = read_install(&lg);
    long now = mono_s();
    if (s_install_pinned && now - s_install_t0 >= UPD_PINNED_MAX_S) s_install_pinned = 0;   /* it never finished: let go */
    int installing = ph == UPD_INST_RUNNING || (ph == UPD_INST_DONE && s_install_pinned) ||
                     (s_install_pinned && ph == UPD_INST_IDLE && now - s_install_t0 < UPD_START_GRACE_S);
    /* Pressed, but the installer never wrote a line (no network, no space, curl missing): say so. */
    if (s_install_pinned && ph == UPD_INST_IDLE && now - s_install_t0 >= UPD_START_GRACE_S) s_install_not_started = 1;
    if (ph != UPD_INST_IDLE) s_install_not_started = 0;
    if (!installing) s_install_pinned = 0;
    if (installing && s_install_pinned && lg.step >= UPD_STEP_COUNT && !s_restart_asked && ++s_restart_ticks >= 8) {
        s_restart_asked = 1;            /* step 6 restarts the UI by itself; this helps it along */
        request_restart();
    }

    static snap_t snap;                 /* ~2 KB: static, like the other buffers of the UI thread */
    snapshot(&snap);

    upd_in_t in;
    memset(&in, 0, sizeof in);
    in.checks_enabled = settings.update_check_enabled;
    in.checking = snap.checking;
    in.last_epoch = snap.last_epoch;
    in.last_ok = snap.last_ok;
    in.last_net = snap.last_net;
    in.opened_epoch = s_opened_epoch;
    in.update_available = snap.update_available;
    in.dev_release = snap.dev_release;
    snprintf(in.latest, sizeof in.latest, "%s", snap.latest);
    snprintf(in.skipped, sizeof in.skipped, "%s", settings.update_skipped_version);
    in.installing = installing;
    int apps_up = __atomic_load_n(&s_apps_updating, __ATOMIC_ACQUIRE);
    in.apps_updating = apps_up;
    in.apps_n = app_updates_get(NULL, 0);
    int rt_on = platform_is_retoon();
    rt_status_t rt;
    int rt_has = rt_on ? read_retoon_status(&rt) : 0;
    int rt_running = rt_on ? __atomic_load_n(&s_rt_running, __ATOMIC_ACQUIRE) : 0;
    int rt_working = rt_on && ((rt_running && __atomic_load_n(&s_rt_installing, __ATOMIC_ACQUIRE)) ||
                               (rt_has && !strcmp(rt.state, "working")));
    upd_view_t v;
    upd_view_compute(&in, &v);
    if (rt_working) {
        v.buttons_enabled = 0;
        v.controls_enabled = 0;
    }
    s_busy = installing || apps_up || rt_working;

    apply_header(&v, &snap, ph, &lg);
    apply_facts(&v, &snap);
    if (W.retoon_cur) {
        const char * rtxt = "-";
        uint32_t rcol = THEME_TEXT_HI;
        char cur[32];
        read_retoon_version(cur, sizeof cur);
        set_text(W.retoon_cur, cur[0] ? cur : "-");
        if (rt_working) { rtxt = tr("installeren...", "installing..."); rcol = UI_AMBER; }
        else if (rt_has && !strcmp(rt.state, "done")) { rtxt = tr("herstart nodig", "restart needed"); rcol = UI_AMBER; }
        else if (rt_has && !strcmp(rt.state, "available")) { rtxt = rt.app[0] ? rt.app : tr("beschikbaar", "available"); rcol = UI_OK; }
        else if (rt_has && !strcmp(rt.state, "current")) { rtxt = cur[0] ? cur : tr("actueel", "up to date"); }
        else if (rt_has && !strcmp(rt.state, "error")) { rtxt = rt.text[0] ? rt.text : tr("fout", "error"); rcol = UI_AMBER; }
        else if (rt_running || (rt_has && !strcmp(rt.state, "checking"))) { rtxt = tr("controleren...", "checking..."); rcol = THEME_TEXT_DIM; }
        set_text(W.retoon_latest, rtxt);
        set_color(W.retoon_latest, rcol);
    }
    apply_notes(&snap);
    apply_switches(&v, &in);
    apply_buttons(&v, &in);
}

void update_modal_tick(void) { refresh(); }

static void on_timer(lv_timer_t * t) { (void)t; refresh(); }

/* ------------------------------------------------------------------------- open / close */

static void cleanup(void) {
    if (s_timer) { lv_timer_del(s_timer); s_timer = NULL; }
    memset(&W, 0, sizeof W);
    memset(&s_pg, 0, sizeof s_pg);
}

/* Only the open screen's own deletion cleans up: a screen that update_modal_close() let go of
 * is deleted a moment later, and by then a new one may be open. */
static void on_root_delete(lv_event_t * e) {
    if (lv_event_get_target(e) == s_pg.root) cleanup();
}

void update_modal_close(void) {
    if (!s_pg.root) return;
    lv_obj_t * root = s_pg.root;
    cleanup();                        /* now: nothing may touch the widgets while the delete waits */
    lv_obj_del_async(root);
}

/* One choice of "Update melden met": a small drawing of the home screen (its tiles, the gear at the top right) with the green bar
 * at the top in the middle, or the red number on the gear, and the name under it. The chosen one is lit with a blue outline. */
static lv_obj_t * mk_pick(lv_obj_t * parent, lv_coord_t x, lv_coord_t y, lv_coord_t w, lv_coord_t h, int bar, const char * name) {
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, RAD_CARD, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(b, on_pick, LV_EVENT_CLICKED, (void *)(intptr_t)bar);
    const lv_coord_t m = SX(8), sw = w - 2 * m, sh = sw * 480 / 800;        /* the drawing has the shape of the screen */
    lv_obj_t * scr = lv_obj_create(b);
    lv_obj_remove_style_all(scr);
    lv_obj_set_pos(scr, m, m);
    lv_obj_set_size(scr, sw, sh);
    lv_obj_set_style_bg_color(scr, lv_color_hex(THEME_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(scr, 4, 0);
    lv_obj_set_style_border_width(scr, 1, 0);
    lv_obj_set_style_border_color(scr, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_border_opa(scr, LV_OPA_50, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    /* the tiles of the home screen, in parts of the drawing (x, y, w, h in 1/100) */
    static const uint8_t T[][4] = { {2,4,30,22}, {2,29,30,36}, {34,4,24,61}, {60,4,17,30}, {60,37,17,28},
                                    {79,4,19,20}, {79,27,19,17}, {79,47,19,18}, {2,70,96,26} };
    for (unsigned i = 0; i < sizeof T / sizeof T[0]; i++) {
        lv_obj_t * t = lv_obj_create(scr);
        lv_obj_remove_style_all(t);
        lv_obj_set_pos(t, sw * T[i][0] / 100, sh * T[i][1] / 100);
        lv_obj_set_size(t, sw * T[i][2] / 100, sh * T[i][3] / 100);
        lv_obj_set_style_bg_color(t, lv_color_hex(THEME_CARD_BG), 0);
        lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(t, 3, 0);
        lv_obj_clear_flag(t, LV_OBJ_FLAG_CLICKABLE);
    }
    const lv_coord_t gr = SX(5);                                            /* the gear: a ring at the top right */
    lv_obj_t * g = lv_obj_create(scr);
    lv_obj_remove_style_all(g);
    lv_obj_set_size(g, 2 * gr, 2 * gr);
    lv_obj_set_pos(g, sw * 945 / 1000 - gr, sh * 95 / 1000 - gr);
    lv_obj_set_style_radius(g, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(g, 2, 0);
    lv_obj_set_style_border_color(g, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_bg_color(g, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_bg_opa(g, LV_OPA_COVER, 0);
    lv_obj_clear_flag(g, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t * mk = lv_obj_create(scr);
    lv_obj_remove_style_all(mk);
    lv_obj_clear_flag(mk, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(mk, LV_OPA_COVER, 0);
    if (bar) {                                                              /* 380 of 800 wide, 6 px from the top */
        lv_obj_set_size(mk, sw * 380 / 800, LV_MAX(sh * 36 / 480, 4));
        lv_obj_set_pos(mk, (sw - sw * 380 / 800) / 2, sh * 6 / 480);
        lv_obj_set_style_bg_color(mk, lv_color_hex(UI_OK_BG), 0);
        lv_obj_set_style_radius(mk, 2, 0);
    } else {                                                                /* the red number on the gear */
        lv_obj_set_size(mk, SX(8), SX(8));
        lv_obj_set_pos(mk, sw * 945 / 1000 + gr - SX(4), sh * 95 / 1000 - gr - SX(4));
        lv_obj_set_style_bg_color(mk, lv_color_hex(0xff3344), 0);
        lv_obj_set_style_radius(mk, LV_RADIUS_CIRCLE, 0);
    }
    lv_obj_t * l = mk_label(b, SF(16), THEME_TEXT_HI, name);
    lv_obj_set_size(l, w - 2 * m, lv_font_get_line_height(SF(16)));
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -SY(8));
    return b;
}

static void paint_picks(void) {
    lv_obj_t * p[2] = { W.pick_num, W.pick_bar };
    for (int i = 0; i < 2; i++) {
        if (!p[i]) continue;
        int on = (settings.update_banner ? 1 : 0) == i;
        lv_obj_set_style_bg_color(p[i], lv_color_hex(on ? c_blue() : THEME_ROW_BG_ALT), 0);
        lv_obj_set_style_outline_width(p[i], on ? 2 : 0, 0);
        lv_obj_set_style_outline_color(p[i], lv_color_hex(THEME_ACCENT_BLUE), 0);
        lv_obj_set_style_outline_pad(p[i], 0, 0);
    }
}

void update_modal_open(lv_obj_t * parent) {
    (void)parent;
    if (s_pg.root) return;            /* already open */
    memset(&W, 0, sizeof W);
    s_opened_epoch = (long)time(NULL);
    __atomic_store_n(&s_apps_failed, 0, __ATOMIC_RELEASE);
    s_install_not_started = 0;
    /* A release that was skipped and is now the running one (the user installed it, or put it on
     * by hand) is no longer "skipped": forget it, so a later build is not compared with it. */
    if (settings.update_skipped_version[0] && tag_is_running_build(settings.update_skipped_version))
        update_modal_set_skipped_version("");
    s_restart_ticks = 0;
    s_restart_asked = 0;

    s_pg = ui_page_create(tr("Updates", "Updates"), UI_PAGE_OVERLAY);
    lv_obj_add_event_cb(s_pg.root, on_root_delete, LV_EVENT_DELETE, NULL);
    ui_page_set_on_close(&s_pg, on_page_close, NULL);
    ui_page_set_subtitle(&s_pg, tr("Versie en updates", "Version and updates"));
    lv_obj_t * root = s_pg.root;
    const lv_coord_t M = SX(24);

    /* status top right, left of the X */
    {
        const lv_coord_t x_w = (DISP_VER < 600) ? 60 : 70;
        const lv_coord_t bh = (DISP_VER < 600) ? 46 : 50;
        W.status = lv_label_create(s_pg.header);
        lv_obj_set_style_text_font(W.status, SF(14), 0);
        lv_obj_set_style_text_color(W.status, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_align(W.status, LV_TEXT_ALIGN_RIGHT, 0);
        s_w_status = SX(440);
        lv_label_set_long_mode(W.status, LV_LABEL_LONG_CLIP);
        lv_obj_set_size(W.status, s_w_status, lv_font_get_line_height(SF(14)));
        lv_label_set_text(W.status, "");
        lv_obj_align(W.status, LV_ALIGN_TOP_RIGHT, -(SX(12) + x_w + SX(18)), SY(12) + (bh - lv_font_get_line_height(SF(14))) / 2);
    }

    const lv_coord_t top = SY(86), pad = SX(18), gap = SX(16);
    const lv_coord_t fw = (DISP_HOR - 2 * M - gap) / 2, rx = M + fw + gap;
    const lv_coord_t bh = SY(UI_FORM_BTN_H), row = SY(34);

    /* ---- FreeToon (left) ---- */
    lv_obj_t * ft = mk_card(root, M, top, fw, DISP_VER - top - SY(16), c_card());
    W.card_ft = ft;
    lv_obj_t * hd = mk_label(ft, SF(12), THEME_TEXT_DIM, "FREETOON");
    lv_obj_set_pos(hd, pad, SY(10));
    lv_coord_t y = SY(34);
    struct { const char * nl; const char * en; lv_obj_t ** val; lv_obj_t ** lbl; } R[2] = {
        {"Je draait", "You run", &W.cur_val, &W.cur_lbl},
        {"Nieuwste versie", "Latest version", &W.latest_val, &W.latest_lbl},
    };
    for (int i = 0; i < 2; i++) {
        *R[i].lbl = mk_label(ft, SF(16), THEME_TEXT_DIM, tr(R[i].nl, R[i].en));
        *R[i].val = mk_label(ft, SF(18), THEME_TEXT_HI, "");
        lv_label_set_long_mode(*R[i].val, LV_LABEL_LONG_DOT);
        s_ver_fw = fw; s_ver_pad = pad; s_ver_y[i] = y + i * row;
        set_version(i, *R[i].val, *R[i].lbl, "");
    }
    y += 2 * row + SY(4);
    lv_obj_t * chl = mk_label(ft, SF(16), THEME_TEXT_DIM, tr("Kanaal", "Channel"));
    lv_obj_set_pos(chl, pad, y + (SY(44) - lv_font_get_line_height(SF(16))) / 2);
    W.seg = lv_obj_create(ft);
    lv_obj_remove_style_all(W.seg);
    lv_obj_set_size(W.seg, SX(248), SY(44));
    lv_obj_set_pos(W.seg, fw - pad - SX(248), y);
    lv_obj_clear_flag(W.seg, LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < 2; i++) {
        lv_obj_t * lbl;
        lv_obj_t * b = mk_btn(W.seg, THEME_BTN_BG, on_channel, &lbl);
        lv_obj_remove_event_cb(b, on_channel);
        lv_obj_add_event_cb(b, on_channel, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_set_size(b, SX(120), SY(44));
        lv_obj_set_pos(b, i * SX(128), 0);
        lv_obj_set_style_radius(b, RAD_CHIP, 0);
        lv_obj_set_style_text_font(lbl, SF(16), 0);
        lv_label_set_text(lbl, i == 0 ? tr("Stabiel", "Stable") : "Beta");
        lv_obj_center(lbl);
        if (i == 0) W.seg_stable = b; else W.seg_beta = b;
    }
    y += SY(44) + SY(12);
    lv_obj_t * ln = mk_card(ft, pad, y, fw - 2 * pad, 1, THEME_BORDER);
    lv_obj_set_style_radius(ln, 0, 0);
    y += SY(10);
    lv_obj_t * ml = mk_label(ft, SF(18), THEME_TEXT_HI, tr("Update melden met", "Announce an update with"));
    lv_obj_set_pos(ml, pad, y);
    y += SY(30);
    const lv_coord_t pw = (fw - 2 * pad - SX(10)) / 2;
    const lv_coord_t ph = SX(8) + (pw - 2 * SX(8)) * 480 / 800 + SY(8) + lv_font_get_line_height(SF(16)) + SY(10);   /* drawing + name */
    W.pick_bar = mk_pick(ft, pad, y, pw, ph, 1, tr("Groene balk", "Green bar"));
    W.pick_num = mk_pick(ft, pad + pw + SX(10), y, pw, ph, 0, tr("Cijfer bij tandwiel", "Number on gear"));
    y += ph + SY(12);
    lv_obj_t * al = mk_label(ft, SF(16), THEME_TEXT_HI, tr("Automatisch bijwerken", "Update automatically"));
    lv_obj_set_pos(al, pad, y + SY(6));
    W.sw_ft = lv_switch_create(ft);
    lv_obj_update_layout(W.sw_ft);
    lv_obj_set_pos(W.sw_ft, fw - pad - lv_obj_get_width(W.sw_ft), y + SY(6) + (lv_font_get_line_height(SF(16)) - lv_obj_get_height(W.sw_ft)) / 2);
    if (settings.auto_update_enabled) lv_obj_add_state(W.sw_ft, LV_STATE_CHECKED);
    lv_obj_add_event_cb(W.sw_ft, on_auto_update_toggle, LV_EVENT_VALUE_CHANGED, NULL);
    const lv_coord_t by = lv_obj_get_height(ft) - SY(16) - bh;
    W.more_btn = mk_btn(ft, THEME_BTN_BG, on_more, NULL);
    lv_obj_t * mbl = lv_obj_get_child(W.more_btn, 0);
    lv_label_set_text(mbl, tr("Release-notes...", "Release notes..."));
    lv_obj_set_style_text_color(mbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(mbl, SF(16), 0);
    lv_obj_set_size(W.more_btn, (fw - 2 * pad - SX(10)) / 2, bh);
    lv_obj_set_pos(W.more_btn, pad, by);
    W.b_install = mk_btn(ft, UI_OK_BG, on_install, &W.b_install_lbl);
    lv_obj_set_style_text_font(W.b_install_lbl, SF(16), 0);
    lv_obj_set_size(W.b_install, (fw - 2 * pad - SX(10)) / 2, bh);
    lv_obj_set_pos(W.b_install, fw - pad - (fw - 2 * pad - SX(10)) / 2, by);

    /* ---- ReToon (right, top; only on ReToon) ---- */
    lv_coord_t ry = top;
    if (platform_is_retoon()) {
        const lv_coord_t rh = SY(34) + 2 * row + SY(8) + bh + SY(16);
        lv_obj_t * rc = mk_card(root, rx, ry, fw, rh, c_card());
        W.g_retoon = rc;
        lv_obj_t * rhd = mk_label(rc, SF(12), THEME_TEXT_DIM, "RETOON");
        lv_obj_set_pos(rhd, pad, SY(10));
        const char * names[2][2] = { {"Je draait", "You run"}, {"Nieuwste versie", "Latest version"} };
        for (int i = 0; i < 2; i++) {
            lv_obj_t * l = mk_label(rc, SF(16), THEME_TEXT_DIM, tr(names[i][0], names[i][1]));
            lv_obj_set_pos(l, pad, SY(34) + i * row + SY(2));
            lv_obj_t * v = mk_label(rc, SF(18), THEME_TEXT_HI, "-");
            lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
            lv_obj_set_size(v, fw - 2 * pad - SX(170), lv_font_get_line_height(SF(18)));
            lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
            lv_obj_set_pos(v, pad + SX(170), SY(34) + i * row);
            if (i == 0) W.retoon_cur = v; else W.retoon_latest = v;
        }
        W.b_retoon = mk_btn(rc, UI_OK_BG, on_retoon, &W.b_retoon_lbl);
        lv_obj_set_style_text_font(W.b_retoon_lbl, SF(16), 0);
        lv_obj_set_size(W.b_retoon, fw - 2 * pad, bh);
        lv_obj_set_pos(W.b_retoon, pad, rh - SY(16) - bh);
        lv_obj_add_flag(W.b_retoon, LV_OBJ_FLAG_HIDDEN);
        ry += rh + SY(12);
    }

    /* ---- Apps (right): tap the card for the list ---- */
    const lv_coord_t ah = SY(34) + row + SY(44) + SY(8) + bh + SY(16);
    W.card_apps = mk_card(root, rx, ry, fw, ah, c_card());
    lv_obj_add_flag(W.card_apps, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(W.card_apps, on_apps_list, LV_EVENT_CLICKED, NULL);
    lv_obj_t * ahd = mk_label(W.card_apps, SF(12), THEME_TEXT_DIM, "APPS");
    lv_obj_set_pos(ahd, pad, SY(10));
    W.apps_line = mk_label(W.card_apps, SF(16), THEME_TEXT_DIM, "");
    s_w_apps = fw - 2 * pad;
    lv_label_set_long_mode(W.apps_line, LV_LABEL_LONG_CLIP);
    lv_obj_set_size(W.apps_line, s_w_apps, lv_font_get_line_height(SF(16)));
    lv_obj_set_pos(W.apps_line, pad, SY(34));
    lv_obj_t * al2 = mk_label(W.card_apps, SF(16), THEME_TEXT_HI, tr("Automatisch bijwerken", "Update automatically"));
    lv_obj_set_pos(al2, pad, SY(34) + row + SY(10));
    W.sw_apps = lv_switch_create(W.card_apps);
    lv_obj_update_layout(W.sw_apps);
    lv_obj_set_pos(W.sw_apps, fw - pad - lv_obj_get_width(W.sw_apps), SY(34) + row + SY(10) + (lv_font_get_line_height(SF(16)) - lv_obj_get_height(W.sw_apps)) / 2);
    if (settings.auto_update_apps) lv_obj_add_state(W.sw_apps, LV_STATE_CHECKED);
    lv_obj_add_event_cb(W.sw_apps, on_auto_update_apps_toggle, LV_EVENT_VALUE_CHANGED, NULL);
    W.b_apps = mk_btn(W.card_apps, UI_OK_BG, on_apps, &W.b_apps_lbl);
    lv_obj_set_style_text_font(W.b_apps_lbl, SF(16), 0);
    lv_obj_set_size(W.b_apps, fw - 2 * pad, bh);
    lv_obj_set_pos(W.b_apps, pad, ah - SY(16) - bh);
    lv_obj_add_flag(W.b_apps, LV_OBJ_FLAG_HIDDEN);
    paint_picks();

    refresh();
    s_timer = lv_timer_create(on_timer, 500, NULL);
    /* The check when the screen opens. Not while something updates: the answer would not change
     * what that does, and the network is busy. */
    if (!s_install_pinned && !__atomic_load_n(&s_apps_updating, __ATOMIC_ACQUIRE)) {
        start_check();
        if (platform_is_retoon() && !s_test_no_check) start_retoon_cmd(0);
    }
    refresh();
}

/* ------------------------------------------------------------------------- tests */

void update_modal_test_hooks(int no_check, int apps_updating, int no_spawn) {
    s_test_no_check = no_check;
    s_test_no_spawn = no_spawn;
    s_install_pinned = 0;        /* a test starts from an idle screen */
    s_install_not_started = 0;
    s_busy = 0;
    if (apps_updating >= 0) __atomic_store_n(&s_apps_updating, apps_updating, __ATOMIC_RELEASE);
}

/* Press a button of the screen as a finger would (the click handler runs; a greyed-out button
 * is not pressed, as the touch driver does not send a click to a disabled object). */
int update_modal_test_click(const char * what) {
    lv_obj_t * o = NULL;
    if (!s_pg.root) return 0;
    if (!strcmp(what, "install")) o = W.b_install;
    else if (!strcmp(what, "apps")) o = W.b_apps;
    else if (!strcmp(what, "stable")) o = W.seg_stable;
    else if (!strcmp(what, "beta")) o = W.seg_beta;
    else if (!strcmp(what, "more")) o = W.more_btn;
    else if (!strcmp(what, "appscard")) o = W.card_apps;
    else if (!strcmp(what, "close")) o = s_pg.close;
    else if (!strcmp(what, "sw_ft")) o = W.sw_ft;
    else if (!strcmp(what, "sw_apps")) o = W.sw_apps;
    else if (!strcmp(what, "pick_bar")) o = W.pick_bar;
    else if (!strcmp(what, "pick_num")) o = W.pick_num;
    else if (!strcmp(what, "sw_banner")) o = settings.update_banner ? W.pick_num : W.pick_bar;   /* the old switch: the other choice */
    if (!o || lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return 0;
    if (lv_obj_has_state(o, LV_STATE_DISABLED)) return 0;
    if (!strncmp(what, "sw_", 3) && strcmp(what, "sw_banner")) {      /* a switch: flip it, then send what it sends */
        if (lv_obj_has_state(o, LV_STATE_CHECKED)) lv_obj_clear_state(o, LV_STATE_CHECKED);
        else lv_obj_add_state(o, LV_STATE_CHECKED);
        lv_event_send(o, LV_EVENT_VALUE_CHANGED, NULL);
    } else {
        lv_event_send(o, LV_EVENT_CLICKED, NULL);
    }
    return 1;
}

int update_modal_test_checks(void) { return s_test_checks; }
int update_modal_test_restarts(void) { return __atomic_load_n(&s_test_restarts, __ATOMIC_RELAXED); }

/* Pretend the install was started this many seconds ago (the grace and give-up times are minutes). */
void update_modal_test_age_install(int seconds) { s_install_t0 -= seconds; }

int update_modal_probe(update_modal_probe_t * o) {
    memset(o, 0, sizeof *o);
    if (!s_pg.root) return 0;
    o->open = 1;
    o->skip_vis = 0;                           /* there is no Skip button any more */
    o->install_vis = !lv_obj_has_flag(W.b_install, LV_OBJ_FLAG_HIDDEN);
    {
        const char * it = lv_label_get_text(W.b_install_lbl);
        lv_coord_t tw = lv_txt_get_width(it, (uint32_t)strlen(it), lv_obj_get_style_text_font(W.b_install_lbl, 0), 0, LV_TEXT_FLAG_NONE);
        o->install_fits = tw + (W.b_install_spin ? SX(26) + SX(18) : 0) <= lv_obj_get_width(W.b_install) - SX(12);
    }
    o->apps_vis = !lv_obj_has_flag(W.b_apps, LV_OBJ_FLAG_HIDDEN);
    o->latest_is_skipped = strcmp(lv_label_get_text(W.latest_lbl), tr("Overgeslagen versie", "Skipped version")) == 0;
    o->more_vis = !lv_obj_has_flag(W.more_btn, LV_OBJ_FLAG_HIDDEN);
    o->skip_dis = 1;
    o->install_dis = lv_obj_has_state(W.b_install, LV_STATE_DISABLED);
    o->apps_dis = lv_obj_has_state(W.b_apps, LV_STATE_DISABLED);
    o->seg_dis = lv_obj_has_state(W.seg, LV_STATE_DISABLED);
    o->sw_freetoon_dis = lv_obj_has_state(W.sw_ft, LV_STATE_DISABLED);
    o->sw_apps_dis = lv_obj_has_state(W.sw_apps, LV_STATE_DISABLED);
    o->ch_beta = lv_obj_get_style_bg_color(W.seg_beta, 0).full == lv_color_hex(c_blue()).full;
    o->hdr_spinner = W.hdr_spin != NULL;
    o->install_spinner = W.b_install_spin != NULL;
    o->apps_spinner = W.b_apps_spin != NULL;
    o->close_enabled = !lv_obj_has_state(s_pg.close, LV_STATE_DISABLED);
    o->skip_x1 = o->skip_x2 = 0;
    {   /* on the screen: the buttons sit in their cards */
        lv_area_t a;
        lv_obj_update_layout(s_pg.root);
        lv_obj_get_coords(W.b_apps, &a);    o->apps_x1 = a.x1;    o->apps_x2 = a.x2;
        lv_obj_get_coords(W.b_install, &a); o->install_x1 = a.x1; o->install_x2 = a.x2; o->btn_y1 = a.y1; o->btn_y2 = a.y2;
    }
    snprintf(o->status, sizeof o->status, "%s", lv_label_get_text(W.status));
    snprintf(o->current, sizeof o->current, "%s", lv_label_get_text(W.cur_val));
    snprintf(o->latest, sizeof o->latest, "%s", lv_label_get_text(W.latest_val));
    snprintf(o->latest_lbl, sizeof o->latest_lbl, "%s", lv_label_get_text(W.latest_lbl));
    snprintf(o->current_lbl, sizeof o->current_lbl, "%s", lv_label_get_text(W.cur_lbl));
    o->skip_txt[0] = 0;
    snprintf(o->install_txt, sizeof o->install_txt, "%s", lv_label_get_text(W.b_install_lbl));
    snprintf(o->apps_txt, sizeof o->apps_txt, "%s", lv_label_get_text(W.b_apps_lbl));
    snprintf(o->notes_title, sizeof o->notes_title, "%s", W.notes_title);
    snprintf(o->notes_body, sizeof o->notes_body, "%s", W.notes_body);
    snprintf(o->apps_line, sizeof o->apps_line, "%s", lv_label_get_text(W.apps_line));
    return 1;
}
