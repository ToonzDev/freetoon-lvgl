/*
 * settings_camera.c - Settings window "Camera's" (Smart home): one tab per camera (camera.h, BACKLOG 154).
 *
 *   CAMERA 1 (DEURBEL)                       BEELD
 *   Naam                                     Start bij openen           [entity]
 *   Camera in Home Assistant   [entity]      Beeld op de tegel          [Elke 10 seconden]
 *   Camera-URL (MJPEG of JPEG)               Ook starten voor de tegel  (switch)
 *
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
#include <stdio.h>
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
    static const char * const names[CAM_MAX] = { "Camera 1", "Camera 2", "Camera 3", "Camera 4" };
    ui_tabs_create(&g_tabs, p, 4, 70, W, CAMS_PAGE_H, names, CAM_MAX);
    for (int k = 0; k < CAM_MAX; k++) tab_build(k, W);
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
