/*
 * Toon LVGL UI — boot entry. Initializes LVGL, display, input,
 * starts the BoxTalk client, then hands off to the screen stack.
 */
#include "wallpaper.h"
#include "logstamp.h"
#include "platform.h"
#include "retoon_bridge.h"
#include "msgstore.h"
#include "toonui_good.h"
#include "tile_app.h"
#include "lvgl/lvgl.h"
#include "fbdev.h"   /* vendored copy: Toon 1 RGB565 mode, video cutout, pan reset (not the submodule's) */
#include "lv_drivers/indev/evdev.h"
#include "bootpick.h"
#include "boxtalk.h"
#include "display.h"
#include "screens.h"
#include "settings.h"
#include "layout.h"
#include "tile_slots.h"
#include "update_check.h"
#include "backlight.h"
#include "homewizard.h"
#include "weather.h"
#include "otgw.h"
#include "wastecollection.h"
#include "ventilation.h"
#include "homeassistant.h"
#include "doorbell.h"
#include "camera.h"
#include "video.h"
#include "ui_cmd.h"
#include "anim_overlay.h"
#include "healthcheck.h"
#include "pwa_server.h"
#include "packages.h"
#include "loopstat.h"
#include "devoverlay.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <signal.h>
#include <poll.h>

/* DISP_HOR / DISP_VER come from display.h (per-target geometry).
 *
 * FULL-SCREEN draw buffer: each changed area is drawn off-screen whole and
 * flushed in one memcpy, so a scrolling list no longer reaches the live
 * framebuffer in 100-line bands (half-drawn frames). Buffer size does not
 * change render speed (pixel-bound). 1.5 MB on a Toon 2 (32 bpp), 768 KB on
 * a Toon 1 (16 bpp). */
#define DRAW_BUF_LINES DISP_VER

static lv_color_t buf1[DISP_HOR * DRAW_BUF_LINES];

/* Framebuffer + LVGL + touch bring-up. Skipped entirely in headless WASM-host
 * mode so the stock qt-gui can own the panel while we still run the data
 * daemons + pwa_server. The disp/indev driver structs are static so LVGL's
 * retained pointers stay valid after this returns. */
static lv_indev_t * g_touch_indev = NULL;

static void init_display_and_input(void) {
    lv_init();

    /* Load config up front: the VNC state, the Toon 1 touch calibration below
     * and everything after read the saved settings, not the compiled-in
     * defaults. (It was once loaded further down, where code here still saw
     * the defaults.) */
    settings_load();
    vnc_apply_state(settings.vnc_enabled);

    fbdev_init();

    /* Partial-mode buffer in cached RAM, then memcpy to the fb in
     * flush. We tried hardware page-flip (render straight into the fb pages +
     * FBIOPAN_DISPLAY) but it was a net loss: the i.MX27 fb is uncached, so
     * LVGL's blend/AA read-modify-write rendering into it is slower than
     * rendering cached + one streaming memcpy. See git history if revisiting
     * (e.g. on a cached-fb platform). */
    static lv_disp_draw_buf_t draw_buf;
    /* Single buffer: the flush is synchronous, a second one cannot overlap. */
    lv_disp_draw_buf_init(&draw_buf, buf1, NULL, DISP_HOR * DRAW_BUF_LINES);
    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.draw_buf = &draw_buf;
    disp_drv.flush_cb = fbdev_flush;
    disp_drv.hor_res  = DISP_HOR;
    disp_drv.ver_res  = DISP_VER;
    lv_disp_drv_register(&disp_drv);

    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type    = LV_INDEV_TYPE_POINTER;
#ifdef TOON1
    /* Toon 1's TSC2007 resistive panel needs a different device path AND
     * linear scaling of raw ADC values to pixel coords — see toon1_touch.c. */
    extern int  toon1_touch_init(void);
    extern void toon1_touch_read(lv_indev_drv_t *, lv_indev_data_t *);
    toon1_touch_init();
    indev_drv.read_cb = toon1_touch_read;
#else
    {   /* the touchscreen by name: event1 on a stock Toon 2, event0 under ReToon (platform.h) */
        char tdev[32];
        platform_touch_device(tdev, sizeof tdev, EVDEV_NAME);
        fprintf(stderr, "[touch] %s\n", tdev);
        evdev_set_file(tdev);
    }
    extern void toon2_touch_read(lv_indev_drv_t *, lv_indev_data_t *);
    indev_drv.read_cb = toon2_touch_read;
#endif
    g_touch_indev = lv_indev_drv_register(&indev_drv);
}

/* The touchscreen's file descriptor, for waiting on it while dimmed. */
static int touch_fd(void) {
#ifdef TOON1
    extern int toon1_touch_fd(void);
    return toon1_touch_fd();
#else
    extern int evdev_fd;   /* lv_drivers/indev/evdev.c */
    return evdev_fd;
#endif
}

/* Sleep until LVGL's next timer is due. While the dim screen is up the
   touch read only runs once a second, so wait on the touchscreen instead:
   a touch ends the wait at once and its read timer runs on the next pass.
   Returns 1 when a touch ended the wait. */
static int wait_for_next(uint32_t delay_ms) {
    int fd = ui_is_dimmed() ? touch_fd() : -1;
    if (fd < 0) {
        usleep(delay_ms * 1000u);
        return 0;
    }
    struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
    int n = poll(&pfd, 1, (int)delay_ms);
    if (n > 0 && (pfd.revents & POLLIN)) {
        if (g_touch_indev && g_touch_indev->driver && g_touch_indev->driver->read_timer)
            lv_timer_ready(g_touch_indev->driver->read_timer);
        return 1;
    }
    /* A broken fd (device gone: POLLERR/POLLHUP/POLLNVAL) makes poll()
       return at once on every pass; sleep normally so that can never
       turn into a busy loop. */
    if (n > 0) usleep(delay_ms * 1000u);
    return 0;
}

static volatile sig_atomic_t g_stop_sig = 0;
static void on_sigterm(int sig) { g_stop_sig = sig; }

static void on_sigpipe(int sig) { (void)sig; }

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    logstamp_start();      /* "YYYY-MM-DD HH:MM:SS " in front of every log line */

    /* Boot-picker mode: ui_launcher.sh runs us with --bootpick at boot.
     * We render only the picker screen and exit with rc 0 (freetoon)
     * or 99 (qt-gui) so the launcher can dispatch to the chosen binary.
     * No pollers, no full UI — keeps the picker snappy and avoids
     * touching the BoxTalk client which would race with the real toonui
     * we spawn right after. */
    if (argc > 1 && strcmp(argv[1], "--bootpick") == 0) {
        return bootpick_run();
    }

    /* Headless WASM-host mode (the toon_wasm_host.sh gate runs us as
     * `toonui --headless`): bring up the data daemons + pwa_server but NOT the
     * framebuffer/LVGL/touch, so the stock qt-gui owns the panel while this
     * Toon stays reachable on :10081 — as a master (serves its own state) or,
     * with client_mode set, as a slave re-serving another master. */
    int headless = (argc > 1 && strcmp(argv[1], "--headless") == 0);

    /* A send()/write() on a socket or pipe whose peer is gone (hcb_comm
     * restarting, a PWA tab closing mid-response) raises SIGPIPE, whose
     * default action kills toonui outright. Install a no-op handler rather
     * than SIG_IGN: a caught signal resets to default across exec, so the
     * curl/sh children we popen() keep normal SIGPIPE behaviour, while every
     * thread in this process just sees EPIPE and handles the error. */
    {
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = on_sigpipe;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_RESTART;
        sigaction(SIGPIPE, &sa, NULL);
        /* SIGTERM / SIGINT (killall, ui_launcher): the main loop writes the
         * history store to flash first, then stops as before. kill -9 (the
         * installer) cannot be caught: at most ~10 minutes of the 5-minute
         * and minute series are lost then. */
        sa.sa_handler = on_sigterm;
        sa.sa_flags = 0;
        sigaction(SIGTERM, &sa, NULL);
        sigaction(SIGINT, &sa, NULL);
    }
    loopstat_install_signal();   /* SIGUSR2: measure the UI loop (loopstat.h) */

    fprintf(stderr, "[main] starting toonui%s\n",
            headless ? " (headless WASM-host)" : "");

    /* Hygiene: clean up stale update directories and PID-stamped cookie files from tmpfs */
    system("rm -rf /tmp/freetoon.* /var/volatile/tmp/freetoon.* /var/volatile/tmp/.dz_cookies_* 2>/dev/null");

    if (!headless)
        init_display_and_input();

    layout_load_named(settings.active_layout);   /* home-tile layout: active preset */
    dim_layout_load();                            /* dim block layout */

    /* Marketplace registry — load before boxtalk so the handshake's
     * tile_slots_subscribe_all() has something to subscribe to. */
    tile_slots_init();

    platform_retoon_startup();      /* ReToon: client mode off for this run (platform.h) */

    /* BoxTalk client: maintains local HCB connection for WiFi (hcb_netcon) and system daemons */
    if (boxtalk_start() != 0)
        fprintf(stderr, "[main] boxtalk_start failed\n");

    extern int day_avg_start(void);     /* a normal day, for the bars of the dim screen (#189); also on a client */
    if (day_avg_start() != 0) fprintf(stderr, "[main] day_avg_start failed\n");

    if (settings.client_mode) {
        /* Slave: mirror a master Toon over its PWA API or stock HTTP API; start NO local
         * meter/boiler hardware integrations so we connect only to the master. */
        extern int client_link_start(void);
        if (client_link_start() != 0)
            fprintf(stderr, "[main] client_link_start failed\n");
    } else {
        if (homewizard_start() != 0)
            fprintf(stderr, "[main] homewizard_start failed\n");
        extern int p1esphome_start(void);
        if (p1esphome_start() != 0)
            fprintf(stderr, "[main] p1esphome_start failed\n");
        extern int energy_rrd_start(void);
        if (energy_rrd_start() != 0)
            fprintf(stderr, "[main] energy_rrd_start failed\n");
        extern int meteradapter_start(void);
        if (meteradapter_start() != 0)
            fprintf(stderr, "[main] meteradapter_start failed\n");
        extern int rrd_meter_loggers_start(void);
        if (rrd_meter_loggers_start() != 0)
            fprintf(stderr, "[main] rrd_meter_loggers_start failed\n");
        extern int solar_rrd_start(void);   /* Zon statistics from all solar sources (#60) */
        if (solar_rrd_start() != 0)
            fprintf(stderr, "[main] solar_rrd_start failed\n");
        extern int day_totals_start(void);   /* today: made by the panels, used by the house (#147) */
        if (day_totals_start() != 0)
            fprintf(stderr, "[main] day_totals_start failed\n");
        extern int hist_shadow_start(void);  /* own history store next to hcb_rrd (#121 B2) */
        if (hist_shadow_start() != 0)
            fprintf(stderr, "[main] hist_shadow_start failed\n");
        if (!platform_is_retoon() && otgw_start() != 0)   /* ReToon: toon-boilerd owns the boiler */
            fprintf(stderr, "[main] otgw_start failed\n");
    }
    if (platform_is_retoon() && !settings.client_mode) {   /* the thermostat from ReToon over MQTT;
                                                               a client shows its master's */
        if (retoon_bridge_start() != 0) fprintf(stderr, "[main] retoon_bridge_start failed\n");
    }
    msgstore_start();               /* ReToon: the Inbox from FreeToon's own file (msgstore.h) */
    tile_app_init();                /* an app tile that crashed the last run is switched off (#187) */
    { extern void energy_check_start(void); energy_check_start(); }   /* charts after a meter change: the night check */
    { extern void month_note_start(void); month_note_start(); }       /* the monthly report is ready: a message (month_note.c) */
    { extern void snight_start(void); snight_start(); }               /* more electricity at night: a message (stats_night.c) */
    toonui_good_start();            /* report a rollback by the crash guard; mark this version good after 150 s (#130) */
    /* Network, cloud & local smart home integrations — started only when configured and enabled */
    if (settings.enable_vent && settings.vent_host[0]) {
        if (vent_start() != 0) fprintf(stderr, "[main] vent_start failed\n");
    }
    if (settings.efanlamp_host[0]) {
        extern int efanlamp_start(void);
        if (efanlamp_start() != 0)
            fprintf(stderr, "[main] efanlamp_start failed\n");
    }
    /* the doorbell frame worker: also with only a camera URL and no HA
     * (the overlay is then opened through POST /api/doorbell) */
    camera_worker_start();
    if (settings.enable_ha && settings.ha_host[0]) {
        if (ha_start() != 0) fprintf(stderr, "[main] ha_start failed\n");
        extern int ha_mqtt_start(void);
        if (ha_mqtt_start() != 0) fprintf(stderr, "[main] ha_mqtt_start failed\n");
    }
    if (settings.enable_domoticz && settings.domoticz_host[0]) {
        extern int domoticz_start(void);
        if (domoticz_start() != 0) fprintf(stderr, "[main] domoticz_start failed\n");
    }
    if (settings.enable_homey && settings.homey_host[0]) {
        extern int homey_start(void);
        if (homey_start() != 0) fprintf(stderr, "[main] homey_start failed\n");
    }
    if (settings.hue_enabled && settings.hue_host[0]) {
        extern int hue_start(void);
        if (hue_start() != 0) fprintf(stderr, "[main] hue_start failed\n");
    }
    {
        /* Always started: idles until enabled + token set in Settings → Telegram,
         * and imports an existing ToonBot config on first run. */
        extern int telegram_start(void);
        if (telegram_start() != 0) fprintf(stderr, "[main] telegram_start failed\n");
    }
    if (weather_start() != 0)
        fprintf(stderr, "[main] weather_start failed\n");
    extern int buienradar_rain_start(void);
    if (buienradar_rain_start() != 0)
        fprintf(stderr, "[main] buienradar_rain_start failed\n");
    waste_ensure_started();   /* only when dim-waste or an address/ICS source is set */
    if (settings.news_enabled) {
        extern int news_start(void);
        news_start();
    }
    if (settings.calendar_enabled && (settings.calendar_ics_url[0] || settings.calendar_ha_entity[0])) {
        extern int calendar_start(void);
        calendar_start();
    }
    if (healthcheck_start() != 0)
        fprintf(stderr, "[main] healthcheck_start failed\n");
    wallpaper_start();
    if (pwa_start() != 0)
        fprintf(stderr, "[main] pwa_start failed\n");
    if (update_check_start() != 0)
        fprintf(stderr, "[main] update_check_start failed\n");
    packages_start();

    extern void airhist_start(void);
    airhist_start();   /* record eCO2/TVOC history (RRD doesn't) for Stats graphs */
    extern void templogger_start(void);
    templogger_start(); /* continuous 24h temperature logger */
    /* Boiler on another Toon: drive it (sender) / safety net (boiler side). */
    extern int boiler_remote_start(void);
    boiler_remote_start();
    if (headless) {
        /* No display: the daemons + pwa_server own their own threads, so just
         * stay alive and let init NOT respawn us. We deliberately skip the
         * ambient-light/backlight control (qt-gui owns the panel + brightness),
         * ui_init, the doorbell overlay, and the LVGL loop. healthcheck's daily
         * _exit restart is caught by the toon_wasm_host.sh respawn gate. */
        fprintf(stderr, "[main] headless WASM-host up — qt-gui owns the panel, "
                        "pwa_server serving :10081\n");
        while (!g_stop_sig) pause();             /* SIGTERM: stop as before */
        signal(g_stop_sig, SIG_DFL);
        raise(g_stop_sig);
        return 0;
    }

    backlight_als_start();  /* poll the ambient sensor off the UI thread (auto-brightness) */

    ui_init();

    /* Live video pipeline (Toon 1): warm-start vpu_stream so the Video tile
     * opens in well under a second, and the UNIX-socket command channel for
     * HA-style /show /hide triggers (doorbell_daemon -> /tmp/toonui.cmd).
     * No-ops on non-TOON1 builds and when video_enabled=0. */
    video_init();
    ui_cmd_start();

    /* Doorbell snapshot overlay — watches ha_state.doorbell_seq and shows the
     * camera snapshot fullscreen over any screen. No-op unless configured. */
    doorbell_ui_init();

    /* Animation overlay engine (balloons, snow, confetti, fireworks) */
    anim_overlay_init();

    /* The developer numbers (Settings > Info > Ontwikkelaar), when switched on. */
    devoverlay_apply();

    /* Schakelschema: switch plugs / lights at set times (LVGL timer, master only). */
    extern void sched_init(void);
    sched_init();

    /* Bluetooth sensors (ReToon, Toon 2; off unless switched on): listen-only
     * passive scan on hci0 (blesens.h). Needs the LVGL timer, so after ui_init. */
    extern void blesens_start(void);
    blesens_start();

    /* ReToon: its start-up picture has been up while the screens were built;
     * end it now and draw the whole screen over it (platform.h). */
    platform_end_retoon_splash();
    lv_obj_invalidate(lv_scr_act());

    fprintf(stderr, "[main] entering LVGL loop\n");
    uint32_t last_idle_check = 0;
    int touch_kick = 0;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint32_t last_tick_ms = (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
    lv_disp_t * main_disp = lv_disp_get_default();
    while (1) {
        /* kill -USR2: 40 s of where this loop's CPU goes, to the log (loopstat.h) */
        loopstat_pass_start(main_disp ? main_disp->driver : NULL);
        uint32_t delay_ms = lv_timer_handler();
        loopstat_after_handler();
        /* Sleep until the next timer is due, so animation frames keep a
         * regular cadence instead of a fixed 5 ms after a slow frame. Trust
         * LVGL's own "next timer due" (up to 1 s): every input reaches the
         * UI through an LVGL timer (the touch read runs every 30 ms awake),
         * so waking sooner only costs CPU. A 10 ms cap while awake added
         * ~35 wake-ups a second for nothing (Toon 2 home with the news
         * ticker: 149 -> 114 passes/s in the sim); while dimmed it woke the
         * CPU ~100x/s, which on a Toon 1 warms the room-temperature sensor. */
        if (delay_ms < 1)  delay_ms = 1;
        if (delay_ms > MAIN_LOOP_MAX_SLEEP_MS) delay_ms = MAIN_LOOP_MAX_SLEEP_MS;
        /* A touch seen in the previous wait has just been read by
         * lv_timer_handler(): run the idle tick now so a wake is not
         * held back until the next 200 ms check. */
        int force_idle = touch_kick;
        touch_kick = wait_for_next(delay_ms);
        if (g_stop_sig) {
            extern void hist_shadow_stop(void);
            hist_shadow_stop();
            /* the log goes through logstamp's pipe and reader thread: give
             * it a moment to write the last lines before the process ends */
            usleep(300000);
            signal(g_stop_sig, SIG_DFL);
            raise(g_stop_sig);                     /* stop as before */
        }
        /* Advance LVGL's clock by REAL elapsed wall time, not a fixed 5ms. A
         * slow render makes one iteration take far longer than 5ms; the old
         * fixed lv_tick_inc(5) then made lv_tick lag wall-clock badly, so
         * scroll-momentum animations ran in slow motion ("scrolling takes ages
         * to finish"). Driving the tick from CLOCK_MONOTONIC keeps animations
         * correctly timed no matter how slow a frame is. */
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint32_t now_ms = (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
        lv_tick_inc(now_ms - last_tick_ms);
        last_tick_ms = now_ms;
        /* Cheap idle check ~5x/sec; ui_idle_tick only acts on timeout. */
        uint32_t now = lv_tick_get();
        if (now - last_idle_check > 200 || force_idle) {
            loopstat_idle_tick(ui_idle_tick);
            last_idle_check = now;
        }
    }
    return 0;
}
