/*
 * settings_camera.c - Settings window "Camera's" (Smart home): one tab per camera (camera.h, BACKLOG 154).
 *
 *   CAMERA 1 (DEURBEL)                       BEELD
 *   Naam                                     Start bij openen           [entity]
 *   Camera in Home Assistant   [entity]      Beeld op de tegel          [Elke 10 seconden]
 *   Camera-URL (MJPEG of JPEG)               Ook starten voor de tegel  (switch)
 *
 * The fifth tab "Hoofdscherm" has the switch of the camera button on the home screen (Toon 1; it acts at once).
 * "Opslaan & sluiten" saves the four tabs at once. Camera 1 is the one a ring of the doorbell opens; what rings is set
 * in Home Assistant > Deurbel. Not in the web version: the browser does not get the cameras' addresses.
 */
#include "screens.h"
#include "settings.h"
#include "settings_internal.h"
#include "camera.h"
#include "tile_camera.h"
#include "display.h"
#include "i18n.h"
#include "ui_form.h"
#include "video.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CAMS_PAGE_H 330                   /* design px of a tab: three fields in a block, as in the Home Assistant window */

static ui_tabs_t g_tabs;
static struct { lv_obj_t * name, * entity, * url, * start, * secs, * tile; int secs_sel; } g[CAM_MAX];
static lv_obj_t * g_save;

/* "Beeld op de tegel" */
static const int SECS[] = { 0, 5, 10, 30, 60 };
#define SECS_N ((int)(sizeof SECS / sizeof SECS[0]))
static int secs_index(int s) {            /* the nearest one: another number may be set in toonui.cfg */
    int best = 0;
    for (int i = 1; i < SECS_N && s > 0; i++)
        if (best == 0 || LV_ABS(SECS[i] - s) < LV_ABS(SECS[best] - s)) best = i;
    return best;
}

/* The field's text into a setting: 1 when it changed. */
static int take(lv_obj_t * ta, char * to, size_t n) {
    char was[256];
    snprintf(was, sizeof was, "%s", to);
    snprintf(to, n, "%s", lv_textarea_get_text(ta));
    settings_sanitize_str(to);
    return strcmp(was, to) != 0;
}

static void on_save(lv_event_t * e) {
    int had = 0, has = 0;
    for (int k = 0; k < CAM_MAX; k++) {
        had |= cam_configured(k) << k;
        int ch = take(g[k].name, settings.cam_name[k], sizeof settings.cam_name[k]);
        if (k == 0) {
            ch |= take(g[k].entity, settings.doorbell_camera, sizeof settings.doorbell_camera);
            ch |= take(g[k].url, settings.doorbell_stream_url, sizeof settings.doorbell_stream_url);
            ch |= take(g[k].start, settings.doorbell_start, sizeof settings.doorbell_start);
        } else {
            ch |= take(g[k].entity, settings.cam_entity[k - 1], sizeof settings.cam_entity[k - 1]);
            ch |= take(g[k].url, settings.cam_url[k - 1], sizeof settings.cam_url[k - 1]);
            ch |= take(g[k].start, settings.cam_start[k - 1], sizeof settings.cam_start[k - 1]);
        }
        int sel = (int)lv_dropdown_get_selected(g[k].secs);
        if (sel != g[k].secs_sel && sel < SECS_N) { settings.cam_tile_secs[k] = SECS[sel]; ch = 1; }
        int on = lv_obj_has_state(g[k].tile, LV_STATE_CHECKED) ? 1 : 0;
        if (on != settings.cam_tile_start[k]) { settings.cam_tile_start[k] = on; ch = 1; }
        has |= cam_configured(k) << k;
        if (ch) camtile_reset(k);
    }
    camera_worker_start();
    modal_close(e);                       /* saves the settings, and closes the window */
    if (had != has) ui_refresh_home();    /* the camera button in the thermostat tile (video.c) */
}

/* tab Hoofdscherm: the camera button next to the "+" of the thermostat tile (video.c). Acts at once, like before. */
static void on_video(lv_event_t * e) {
    settings.video_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    video_set_enabled(settings.video_enabled);   /* Toon 1: warm pipeline on / off now */
    ui_refresh_home();                           /* the button comes or goes now, not after a restart */
}
static void tab_home_build(int W) {
    ui_form_t f = ui_form_begin(g_tabs.page[CAM_MAX], 0, 0, W);
#ifdef TOON1
    ui_form_t d = ui_form_group_begin(&f, 1, tr("CAMERA-KNOP OP HET HOOFDSCHERM", "CAMERA BUTTON ON THE HOME SCREEN"));
#else
    ui_form_t d = ui_form_group_begin(&f, 1, tr("CAMERA-KNOP OP HET HOOFDSCHERM (ALLEEN TOON 1)", "CAMERA BUTTON ON THE HOME SCREEN (TOON 1 ONLY)"));
#endif
    ui_form_toggle(&d, 1, tr("Camera-knop tonen", "Show the camera button"), settings.video_enabled, on_video, NULL, 0);
    ui_form_note(&d, tr("Een tik op de knop toont camera 1. Zonder camera komt er geen knop. De camera-tegels hebben deze knop niet nodig.",
                        "A tap on the button shows camera 1. Without a camera there is no button. The camera tiles do not need this button."));
    ui_form_group_end(&d);
#ifndef TOON1
    ui_form_enable(d.card, 0);                    /* the video decoder is in a Toon 1 only */
#endif
    ui_form_end(&f);
}

static void tab_build(int k, int W) {
    char head[40];
    ui_form_t f = ui_form_begin(g_tabs.page[k], 0, 0, W);
    ui_form_cols(&f, 2);
    snprintf(head, sizeof head, k ? "CAMERA %d" : tr("CAMERA %d (DEURBEL)", "CAMERA %d (DOORBELL)"), k + 1);
    ui_form_t a = ui_form_group_begin(&f, 1, head);
    g[k].name = ui_form_field(&a, 1, tr("Naam", "Name"), 0);
    lv_textarea_set_max_length(g[k].name, 20);
    lv_textarea_set_placeholder_text(g[k].name, k ? tr("Achtertuin", "Garden") : tr("Voordeur", "Front door"));
    lv_textarea_set_text(g[k].name, cam_name(k));
    g[k].entity = ha_entity_field(&a, 1, tr("Camera in Home Assistant", "Camera in Home Assistant"), "camera", cam_entity(k),
                                  k ? tr("camera.achtertuin", "camera.garden") : tr("camera.voordeur", "camera.front_door"));
    g[k].url = ui_form_field(&a, 1, tr("of het adres (MJPEG of JPEG)", "or its address (MJPEG or JPEG)"), 0);
    lv_textarea_set_max_length(g[k].url, sizeof settings.doorbell_stream_url - 1);
    lv_textarea_set_placeholder_text(g[k].url, tr("http://.../stream.mjpeg of .../snapshot.jpg", "http://.../stream.mjpeg or .../snapshot.jpg"));
    lv_textarea_set_text(g[k].url, cam_url(k));
    ui_form_group_end(&a);

    ui_form_t b = ui_form_group_begin(&f, 1, tr("BEELD", "PICTURE"));
    g[k].secs_sel = secs_index(settings.cam_tile_secs[k]);
    g[k].secs = ui_form_dropdown(&b, 1, tr("Nieuw beeld op de tegel", "New picture on the tile"),
                                 tr("Uit, alleen een icoon\nElke 5 seconden\nElke 10 seconden\nElke 30 seconden\nElke minuut",
                                    "Off, only an icon\nEvery 5 seconds\nEvery 10 seconds\nEvery 30 seconds\nEvery minute"), g[k].secs_sel);
    /* the automation, script or button in Home Assistant that starts the stream first (a Eufy camera streams on request) */
    g[k].start = ha_entity_field(&b, 1, tr("Eerst starten (als dat nodig is)", "Start first (when needed)"), "automation,script,button,switch", cam_start(k),
                                 "automation.start_stream");
    g[k].tile = ui_form_toggle_sub(&b, 1, tr("Ook starten voor de tegel", "Also start for the tile"),
                                   tr("Niet voor een camera op een batterij", "Not for a camera on a battery"),
                                   settings.cam_tile_start[k], NULL, NULL);
    ui_form_group_end(&b);
    ui_form_end(&f);
}

void open_cameras_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Camera's", "Cameras"), 980);
    const int W = modal_form_w();
    static const char * names[CAM_MAX + 1] = { "Camera 1", "Camera 2", "Camera 3", "Camera 4" };
    names[CAM_MAX] = tr("Hoofdscherm", "Home screen");
    ui_tabs_create(&g_tabs, p, 4, 70, W, CAMS_PAGE_H, names, CAM_MAX + 1);
#ifdef SIM
    if (getenv("SIM_CAM_DATA")) {                 /* screenshots: camera 1 filled in */
        snprintf(settings.cam_name[0], sizeof settings.cam_name[0], "Voordeur");
        snprintf(settings.doorbell_camera, sizeof settings.doorbell_camera, "camera.voordeur");
        snprintf(settings.doorbell_stream_url, sizeof settings.doorbell_stream_url, "http://192.168.1.20:1984/api/stream.mjpeg?src=voordeur");
        snprintf(settings.doorbell_start, sizeof settings.doorbell_start, "automation.start_voordeur");
        settings.cam_tile_start[0] = 1;
    }
#endif
    for (int k = 0; k < CAM_MAX; k++) tab_build(k, W);
    tab_home_build(W);
#ifdef SIM
    if (getenv("SIM_CAM_TAB")) ui_tabs_select(&g_tabs, atoi(getenv("SIM_CAM_TAB")));   /* screenshots */
#endif
    ui_form_t fb = ui_form_begin(p, 4, 70 + UI_TABS_OVER + CAMS_PAGE_H + 8, W);
    ui_form_btn_t sb[1] = { { tr("Opslaan & sluiten", "Save & close"), 240, on_save, NULL, 0 } };
    ui_form_buttons(&fb, sb, 1, &g_save);
    ui_form_end(&fb);
}

void open_cameras_tab(int k) {
    open_cameras_modal(NULL);
    if (k > 0 && k < CAM_MAX) ui_tabs_select(&g_tabs, k);
}

#ifdef SIM
/* The controls of camera k's tab; which: 0 name, 1 entity, 2 URL, 3 start entity, 4 seconds, 5 "also start", 6 the save
 * button, 7 the tab's page */
lv_obj_t * settings_camera_sim_obj(int k, int which) {
    lv_obj_t * o[] = { g[k].name, g[k].entity, g[k].url, g[k].start, g[k].secs, g[k].tile, g_save, g_tabs.page[k] };
    return which >= 0 && which < (int)(sizeof o / sizeof o[0]) ? o[which] : NULL;
}
#endif
