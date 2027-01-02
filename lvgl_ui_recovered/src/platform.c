/* Stock Toon software vs. ReToon OS - see platform.h. */
#include "platform.h"
#include "quit_now.h"
#include "minijson.h"
#include "hist.h"
#include "hist_shadow.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

int platform_is_retoon(void) {
    static int cached = -1;
    if (cached < 0) {
        const char * sim = getenv("SIM_RETOON");
        if (sim && *sim) cached = atoi(sim) != 0;
        else cached = access("/etc/retoon-version", F_OK) == 0;
    }
    return cached;
}

const char * platform_touch_device(char * buf, size_t n, const char * dflt) {
    for (int i = 0; i < 16; i++) {
        char path[64], name[128] = "";
        snprintf(path, sizeof path, "/sys/class/input/event%d/device/name", i);
        FILE * f = fopen(path, "r");
        if (!f) continue;
        int got = fgets(name, sizeof name, f) != NULL;
        fclose(f);
        if (got && strstr(name, "ouchscreen")) {   /* "Touchscreen" or "touchscreen" */
            snprintf(buf, n, "/dev/input/event%d", i);
            return buf;
        }
    }
    snprintf(buf, n, "%s", dflt);
    return buf;
}

void platform_exit_to_retoon(void) {
    hist_shadow_stop();                     /* own history store: everything to flash (#121) */
    FILE * f = fopen(PLATFORM_TO_RETOON_MARKER, "w");
    if (f) fclose(f);
    fprintf(stderr, "[platform] back to ReToon's own UI - exiting\n");
    quit_now(0);
}

/* ---- stock -> ReToon with FreeToon on top (see platform.h) ---- */
#define RETOON_STATUS "/tmp/retoon.status"

int platform_retoon_install_available(void) {
    if (getenv("SIM_RETOON_APP")) return !platform_is_retoon();     /* sim: show the button */
#ifdef SIM
    return 0;
#else
    /* the original software: its /qmf is there (ReToon has none) */
    return !platform_is_retoon() && access("/qmf", F_OK) == 0;
#endif
}

int platform_retoon_present(void) {
#ifdef SIM
    return getenv("SIM_RETOON_PRESENT") != NULL;
#elif defined(TOON1)
    return access("/mnt/data/toon-os/rootfs.squashfs", R_OK) == 0 && access("/mnt/data/toon-os/uImage-toon1-flash", R_OK) == 0;
#else
    return access("/mnt/data/toon-os/rootfs.squashfs", R_OK) == 0 && access("/mnt/data/toon-os/boot.scr", R_OK) == 0;
#endif
}

int platform_start_retoon(int update) {
    if (!platform_retoon_install_available()) return -1;
    /* the statistics must be in FreeToon's own store first: ReToon has no
     * hcb_rrd (backlog #121; the screen shows hist_ready_for_retoon's text) */
    const char * why = hist_ready_for_retoon();
    if (why) {
        fprintf(stderr, "[platform] ReToon not started: %s\n", why);
        return -2;
    }
    /* FreeToon's boot script into ReToon's boot script folder first: the
     * ReToon app leaves /mnt/data/toon-os/bootscripts alone, so it is there
     * at the first ReToon start (a newer one stays; one switched off with
     * chmod -x is switched on: the user asks for FreeToon on ReToon). */
#ifdef SIM
    const char * simfail = getenv("SIM_RETOON_NOBOOT");    /* "3" or "4": test the messages */
    if (simfail && *simfail) {
        fprintf(stderr, "[platform] sim: boot script not placed (%s)\n", simfail);
        return atoi(simfail) == 4 ? -4 : -3;
    }
    fprintf(stderr, "[platform] sim: would place the boot script and %s now\n", update ? "start the ReToon installer" : "start the ReToon that is here");
    return 0;
#else
    /* a helper from before start-retoon (it comes with FreeToon's update) */
    if (access(PLATFORM_RETOON_HELPER, R_OK) != 0 ||
        system("grep -q start-retoon " PLATFORM_RETOON_HELPER) != 0) {
        fprintf(stderr, "[platform] ReToon not started: %s missing or too old (update FreeToon)\n",
                PLATFORM_RETOON_HELPER);
        return -3;
    }
    int rc = system("sh " PLATFORM_RETOON_HELPER " place --enable >> /var/volatile/tmp/toonui_retoon.log 2>&1");
    int code = (rc != -1 && WIFEXITED(rc)) ? WEXITSTATUS(rc) : -1;
    if (code != 0) {
        fprintf(stderr, "[platform] ReToon not started: boot script not placed (rc %d, see "
                        "/var/volatile/tmp/toonui_retoon.log)\n", code);
        return code == 3 ? -4 : -3;
    }
    fprintf(stderr, "[platform] FreeToon's boot script is in ReToon's boot script folder\n");
#endif
    unlink(RETOON_STATUS);                 /* no status from an earlier run */
#ifdef TOON1
#define RETOON_BOARD "toon1"
#else
#define RETOON_BOARD "toon2"
#endif
    /* In the background: the download and the install take minutes and end
     * in a restart. The helper writes /tmp/retoon.status from its first
     * step on (retoon.sh carries on there); the dialog polls it. */
    int irc = update ? system("sh " PLATFORM_RETOON_HELPER " install-retoon " RETOON_BOARD
                              " < /dev/null >> /var/volatile/tmp/toonui_retoon.log 2>&1 &")
                     : system("sh " PLATFORM_RETOON_HELPER " start-retoon " RETOON_BOARD
                              " < /dev/null >> /var/volatile/tmp/toonui_retoon.log 2>&1 &");
    if (irc != 0) {
        fprintf(stderr, "[platform] could not start the ReToon installer (rc %d)\n", irc);
        return -1;
    }
    fprintf(stderr, "[platform] %s (%s, log /var/volatile/tmp/toonui_retoon.log)\n",
            update ? "ReToon installer started" : "starting the ReToon that is here", RETOON_BOARD);
    return 0;
}

int platform_retoon_status(char * state, size_t sn, int * step, int * steps, char * text, size_t tn) {
    char buf[1024];
    FILE * f = fopen(RETOON_STATUS, "r");
    if (!f) return 0;
    size_t k = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[k] = 0;
    double v;
    state[0] = text[0] = 0;
    *step = *steps = 0;
    mj_str(buf, "state", state, sn);
    mj_str(buf, "text", text, tn);
    if (mj_num(buf, "step", &v)) *step = (int)v;
    if (mj_num(buf, "steps", &v)) *steps = (int)v;
    return state[0] != 0 || text[0] != 0;
}

/* ---- ReToon start-up (main.c, before the thermostat sources start) ---- */
#include "settings.h"
int platform_client_mode_kept = 0;

void platform_retoon_startup(void) {
    if (!platform_is_retoon()) return;
    if (!getenv("SIM_RETOON")) {
        /* Disable ReToon's own auto-updater (toon-autoupdate) when FreeToon runs:
         * toon-autoupdate expects ReToon's toon-ui on toon-bus, and ReToon OS
         * updates are handled manually from FreeToon's Updates screen. */
        const char * uconf = "/mnt/data/toon-os/config/update.conf";
        FILE * uf = fopen(uconf, "r");
        if (uf) {
            char buf[256];
            size_t n = fread(buf, 1, sizeof buf - 1, uf);
            fclose(uf);
            buf[n] = '\0';
            if (!strstr(buf, "auto=off")) {
                FILE * wf = fopen(uconf, "w");
                if (wf) {
                    fputs("auto=off\n", wf);
                    fclose(wf);
                    fprintf(stderr, "[platform] ReToon: set auto=off in %s\n", uconf);
                }
            }
        }
    }
    if (settings.client_mode && access(PLATFORM_RETOON_CLIENT_FLAG, F_OK) == 0) {
        fprintf(stderr, "[platform] ReToon: client mode of %s kept (%s): the thermostat is the "
                        "master's, this Toon's toon-boilerd is left alone\n",
                settings.master_host, PLATFORM_RETOON_CLIENT_FLAG);
        return;
    }
    if (settings.client_mode) {
        platform_client_mode_kept = 1;
        settings.client_mode = 0;
        fprintf(stderr, "[platform] ReToon: client mode off for this run (the thermostat is ReToon's); "
                        "kept in the settings file for the original software\n");
    }
}

/* ReToon: the user switched client mode on or off (Clientmodus, the web
 * page /client, /api/settings). On: the opt-in file, so the next start keeps
 * this Toon a client of its master (tested on .16, 2026-12-17); off: the file
 * goes. Either way what the switch says is what is saved, also for the
 * original software (platform_client_mode_kept no longer overrides it). */
void platform_retoon_client_set(int on) {
    if (!platform_is_retoon()) return;
    platform_client_mode_kept = 0;
#ifdef SIM
    fprintf(stderr, "[platform] sim: would %s %s\n", on ? "create" : "remove", PLATFORM_RETOON_CLIENT_FLAG);
#else
    if (on) {
        FILE * f = fopen(PLATFORM_RETOON_CLIENT_FLAG, "w");
        if (f) fclose(f);
        else fprintf(stderr, "[platform] ReToon: cannot create %s\n", PLATFORM_RETOON_CLIENT_FLAG);
    } else {
        unlink(PLATFORM_RETOON_CLIENT_FLAG);
    }
    fprintf(stderr, "[platform] ReToon: client mode %s (%s)\n", on ? "on, kept over restarts" : "off",
            PLATFORM_RETOON_CLIENT_FLAG);
#endif
}

/* ReToon: end its start-up picture (toon-splash, left running by
 * S50toon-ui stop while FreeToon builds its screens) and wait until it has
 * really exited: on SIGTERM it first runs its bar full, redrawing the
 * picture, and would otherwise paint over FreeToon's first frame. */
void platform_end_retoon_splash(void) {
    if (!platform_is_retoon()) return;
    if (system("killall toon-splash 2>/dev/null") != 0) return;     /* not running */
    for (int i = 0; i < 30; i++) {                                  /* at most 3 s */
        usleep(100 * 1000);
        if (system("pidof toon-splash >/dev/null 2>&1") != 0) break;
    }
    fprintf(stderr, "[platform] ReToon start-up picture ended\n");
}
