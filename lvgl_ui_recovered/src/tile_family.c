/* tile_family.c - see tile_family.h. The build, refresh and map code moved unchanged out of
 * screen_home.c (#104, step 2). */
#include "tile_family.h"
#include "screens.h"
#include "wxblock.h"
#include "flame_anim.h"
#include "ui_lazy.h"
#include "i18n.h"
#include "display.h"   /* SX()/SY() scaling for Toon 1 (800x480) vs Toon 2 (1024x600) */
#include "video.h"
#include "inbox.h"
#include "boxtalk.h"
#include "thermostat.h"
#ifdef WASM_BUILD
#  include <emscripten.h>   /* EM_JS (Life360 map JS-fetch path) */
#endif
#include "icons.h"
#include "homewizard.h"
#include "energy.h"
#include "meteradapter.h"
#include "settings.h"
#include "weather.h"
#include "wastecollection.h"
#include "ventilation.h"
#include "homeassistant.h"
#include "client_link.h"
#include "news.h"
#include "calendar.h"
#include "packages.h"
#include "tile_slots.h"
#include "tile_ext.h"
#include "tile_wifiqr.h"
#include "tile_water.h"
#include "tile_energy.h"
#include "radar_view.h"
#include "homey_parse.h"   /* hy_fold_text */
#include "layout.h"
#include "clock_studio.h"
#include "tile_flows.h"
#include "tile_dial.h"
#include "vent_homey.h"
#include "energy_prices.h"
#include "update_check.h"
#include "pin_modal.h"
#include "update_modal.h"
#include "app_updates.h"
#include "efanlamp.h"
#include "domoticz.h"
#include "homey.h"
#include "tile_lights.h"
#include "hue.h"
#include "templogger.h"
#include "blesens.h"
#include "screen_chart_24h.h"
#include "plugin_loader.h"
#include "theme.h"
#include "buienradar_rain.h"
#include "rain_graph.h"
#include "screen_zwave.h"
#include "retoon_hvac_ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include <unistd.h>

static lv_obj_t * lbl_life360_a = NULL;
static lv_obj_t * lbl_life360_b = NULL;
static lv_obj_t * lbl_life360_c = NULL;
static lv_obj_t * map_modal      = NULL;

void fam_tile_build(lv_obj_t * tile, lv_obj_t ** a_out, lv_obj_t ** b_out) {
    lv_obj_update_layout(tile);
    int lw = lv_obj_get_content_width(tile);          /* the labels are as wide as the tile, at most 194 px (the home tile's) */
    if (lw > 194 || lw <= 0) lw = 194;
    /* Scrolling labels (one per person) — the formatted address ("City > Street > Num")
     * almost always exceeds the 194-px tile width, so we use
     * SCROLL_CIRCULAR to slide the full string through the label area
     * with a short gap between repeats. Looks tidier than chopping with
     * an ellipsis and the user can read the entire address without
     * tapping into a detail view. */
    /* Person 1 — blue (matches dim screen's first row colour). The two
     * scrolling labels are coloured rather than name-prefixed; the colour
     * carries the identity so the scroll has full width for the address. */
    lbl_life360_a = lv_label_create(tile);
    ui_obj_set_style_text_color(lbl_life360_a, lv_color_hex(settings.home_light_mode ? 0x2563eb : 0x88aaff), 0);
    ui_obj_set_style_text_font(lbl_life360_a, SF(16), 0);
    lv_obj_set_width(lbl_life360_a, lw);
    lv_label_set_long_mode(lbl_life360_a, LV_LABEL_LONG_SCROLL_CIRCULAR);
    ui_label_set_text(lbl_life360_a, "?");
    ui_obj_align(lbl_life360_a, LV_ALIGN_TOP_LEFT, 0, 40);

    /* Person 2 — pink (mirrors dim screen). */
    lbl_life360_b = lv_label_create(tile);
    ui_obj_set_style_text_color(lbl_life360_b, lv_color_hex(settings.home_light_mode ? 0xd946ef : 0xff88cc), 0);
    ui_obj_set_style_text_font(lbl_life360_b, SF(16), 0);
    lv_obj_set_width(lbl_life360_b, lw);
    lv_label_set_long_mode(lbl_life360_b, LV_LABEL_LONG_SCROLL_CIRCULAR);
    ui_label_set_text(lbl_life360_b, "?");
    ui_obj_align(lbl_life360_b, LV_ALIGN_TOP_LEFT, 0, 68);

    /* Person 3 — green. */
    lbl_life360_c = lv_label_create(tile);
    ui_obj_set_style_text_color(lbl_life360_c, lv_color_hex(settings.home_light_mode ? 0x16a34a : 0x66cc88), 0);
    ui_obj_set_style_text_font(lbl_life360_c, SF(16), 0);
    lv_obj_set_width(lbl_life360_c, lw);
    lv_label_set_long_mode(lbl_life360_c, LV_LABEL_LONG_SCROLL_CIRCULAR);
    ui_label_set_text(lbl_life360_c, "");
    ui_obj_align(lbl_life360_c, LV_ALIGN_TOP_LEFT, 0, 96);
    /* a one-row tile has no room under the title: the first person takes the title's place, the others are left out */
    if (lv_obj_get_content_height(tile) < 60) {
        lv_obj_t * ttl = lv_obj_get_child(tile, 1);        /* make_tile(): child 0 the accent bar, child 1 the title */
        if (ttl) ui_obj_add_flag(ttl, LV_OBJ_FLAG_HIDDEN);
        ui_obj_align(lbl_life360_a, LV_ALIGN_LEFT_MID, 0, 0);
        ui_obj_add_flag(lbl_life360_b, LV_OBJ_FLAG_HIDDEN);
        ui_obj_add_flag(lbl_life360_c, LV_OBJ_FLAG_HIDDEN);
    }
    if (a_out) *a_out = lbl_life360_a;
    if (b_out) *b_out = lbl_life360_b;
}

void fam_tile_update(int slot_active) {
    /* Family tile (Life360). Name prefix + scrolling address. When HA
     * integration is off there's no poller to populate ha_state, so
     * surface that explicitly instead of leaving a pair of stale "?"s
     * that could be mistaken for "in transit" or "out of range".
     * Skip when a marketplace integration owns this slot. */
    if (!slot_active) {
        int ha_up = settings.enable_ha || (settings.client_mode && (ha_state.connected || ha_state.loc_a[0]));
        if (lbl_life360_a) {
            if (!ha_up)
                ui_label_set_text(lbl_life360_a, tr("HA offline", "HA offline"));
            else
                ui_label_set_text_fmt(lbl_life360_a, "%s: %s",
                    settings.life360_a_name[0] ? settings.life360_a_name : "A",
                    ha_state.loc_a[0] ? ha_state.loc_a : "?");
        }
        if (lbl_life360_b) {
            if (!ha_up)
                ui_label_set_text(lbl_life360_b, "");
            else
                ui_label_set_text_fmt(lbl_life360_b, "%s: %s",
                    settings.life360_b_name[0] ? settings.life360_b_name : "B",
                    ha_state.loc_b[0]   ? ha_state.loc_b   : "?");
        }
        if (lbl_life360_c) {
            if (!ha_up || !settings.life360_c_entity[0])
                ui_label_set_text(lbl_life360_c, "");
            else
                ui_label_set_text_fmt(lbl_life360_c, "%s: %s",
                    settings.life360_c_name[0] ? settings.life360_c_name : "C",
                    ha_state.loc_c[0]   ? ha_state.loc_c   : "?");
        }
    }
}

lv_obj_t * fam_tile_label_c(void) { return lbl_life360_c; }

/* A preview of the tile for the "Tegel toevoegen" window (tile_preview.c); leaves the home tile's labels alone. */
void fam_tile_preview(lv_obj_t * t) {
    lv_obj_t * a = lbl_life360_a, * b = lbl_life360_b, * c = lbl_life360_c;
    fam_tile_build(t, NULL, NULL);
    fam_tile_update(0);
    lbl_life360_a = a; lbl_life360_b = b; lbl_life360_c = c;
}

void fam_tile_forget(void) { lbl_life360_a = lbl_life360_b = lbl_life360_c = NULL; }

/* ===================== Life360 location map ===========================
 * Tapping the Family tile opens a map of the tracked person's current GPS.
 * We fetch a 2x2 block of OpenStreetMap raster tiles around their coordinate
 * (off the UI thread — downloads must never block LVGL) and overlay a marker.
 * A/B/C buttons switch between the (up to three) tracked people. */
#define MAP_TILE_DISP SX(200)      /* on-screen px per 256px OSM tile (downscaled to fit; SX-scaled for Toon 1) */
typedef struct { float lat, lon; int zoom; int gen; } map_req_t;

static int g_map_zoom   = 13;      /* OSM zoom level; lower = wider area / less detail */
static int g_map_person = 0;       /* which tracked person is shown */
static lv_obj_t  * map_box      = NULL;
static lv_obj_t  * map_imgs[4]  = {0};
static lv_obj_t  * map_marker   = NULL;
static lv_obj_t  * map_addr_lbl = NULL;
static lv_obj_t  * map_top_lbl  = NULL;   /* header: who + address */
static lv_obj_t  * map_btn_a    = NULL;
static lv_obj_t  * map_btn_b    = NULL;
static lv_obj_t  * map_btn_c    = NULL;
static lv_obj_t  * map_status   = NULL;
static lv_timer_t * map_timer   = NULL;
static volatile int g_map_ready = 0;            /* 0 loading, 1 ok, -1 fail */
static volatile int g_map_mx = 256, g_map_my = 256;  /* marker px in the 512 box */
/* Every zoom / person tap starts a new download thread. The generation lets
 * only the newest one publish: an older, slower fetch finishing last must
 * not overwrite the tiles or flip g_map_ready for the newer request. */
static volatile int g_map_gen = 0;

/* Where the map tiles go. On a Toon /var/volatile/tmp (RAM; the /tmp
 * symlink is broken on some Toons); the simulator may not have it, and the
 * web build writes /tmp in its own in-memory file system. */
#ifndef WASM_BUILD
#include <unistd.h>
#endif
static const char * map_dir(void) {
#ifdef WASM_BUILD
    return "/tmp";
#else
    return access("/var/volatile/tmp", W_OK) == 0 ? "/var/volatile/tmp" : "/tmp";
#endif
}

static void * map_fetch_thread(void * arg) {
    map_req_t r = *(map_req_t *)arg; free(arg);
    int z = r.zoom, n = 1 << z;
    double latrad = r.lat * M_PI / 180.0;
    double fx = (r.lon + 180.0) / 360.0 * n;
    double fy = (1.0 - asinh(tan(latrad)) / M_PI) / 2.0 * n;
    int left = (int)floor(fx - 0.5), top = (int)floor(fy - 0.5);
    int mx = (int)((fx - left) * 256.0);
    int my = (int)((fy - top) * 256.0);
    int ok = 1;
    const char * dir = map_dir();
    /* Download into per-generation files, then rename into place only if
     * this is still the current request. */
    for (int row = 0; row < 2 && r.gen == g_map_gen; row++)
        for (int col = 0; col < 2 && r.gen == g_map_gen; col++) {
            int tx = left + col, ty = top + row;
            tx = ((tx % n) + n) % n;
            if (ty < 0) ty = 0;
            if (ty >= n) ty = n - 1;
            char cmd[400];
            snprintf(cmd, sizeof cmd,
                "curl -fsSL -m 12 -A 'freetoon-map/1.0' -o %s/map_g%d_%d.png "
                "'https://tile.openstreetmap.org/%d/%d/%d.png'",
                dir, r.gen, row * 2 + col, z, tx, ty);
            if (system(cmd) != 0) ok = 0;
        }
    for (int i = 0; i < 4; i++) {
        char tmp[64], dst[64];
        snprintf(tmp, sizeof tmp, "%s/map_g%d_%d.png", dir, r.gen, i);
        snprintf(dst, sizeof dst, "%s/map_%d.png", dir, i);
        if (r.gen == g_map_gen && ok) rename(tmp, dst);
        else unlink(tmp);
    }
    if (r.gen != g_map_gen) return NULL;          /* superseded: publish nothing */
    g_map_mx = mx;
    g_map_my = my;
    g_map_ready = ok ? 1 : -1;
    return NULL;
}

static void map_tick(lv_timer_t * t) {
    (void)t;
    if (g_map_ready == 0) return;                 /* still downloading */
    if (map_timer) { lv_timer_del(map_timer); map_timer = NULL; }
    if (g_map_ready < 0) {
        if (map_status) ui_label_set_text(map_status, tr("Kaart laden mislukt (geen internet?)", "Map load failed (no internet?)"));
        return;
    }
    static char paths[4][48];
    for (int i = 0; i < 4; i++) snprintf(paths[i], sizeof paths[i], "S:%s/map_%d.png", map_dir(), i);
    lv_img_cache_invalidate_src(NULL);            /* paths are reused — force reload */
    for (int i = 0; i < 4; i++) {
        if (!map_imgs[i]) continue;
        ui_img_set_src(map_imgs[i], paths[i]);
        lv_img_set_pivot(map_imgs[i], 0, 0);                  /* scale from top-left */
        lv_img_set_zoom(map_imgs[i], MAP_TILE_DISP);          /* 256 = 100%; downscale to fit */
        lv_obj_set_pos(map_imgs[i], (i % 2) * MAP_TILE_DISP, (i / 2) * MAP_TILE_DISP);
    }
    if (map_marker) {
        int mx = g_map_mx * MAP_TILE_DISP / 256;
        int my = g_map_my * MAP_TILE_DISP / 256;
        lv_obj_set_pos(map_marker, mx - 7, my - 7);
        ui_obj_clear_flag(map_marker, LV_OBJ_FLAG_HIDDEN);
    }
    if (map_status) ui_obj_add_flag(map_status, LV_OBJ_FLAG_HIDDEN);
}

static void start_map_fetch(int person) {
    if (person < 0 || person > 2) person = 0;
    g_map_person = person;
    float lat = person == 2 ? ha_state.lat_c : person == 1 ? ha_state.lat_b : ha_state.lat_a;
    float lon = person == 2 ? ha_state.lon_c : person == 1 ? ha_state.lon_b : ha_state.lon_a;
    const char * names[3] = { settings.life360_a_name, settings.life360_b_name, settings.life360_c_name };
    static const char * fallback[3] = { "A", "B", "C" };
    const char * who = names[person][0] ? names[person] : fallback[person];
    const char * loc = person == 2 ? (const char *)ha_state.loc_c
                     : person == 1 ? (const char *)ha_state.loc_b
                                   : (const char *)ha_state.loc_a;
    if (map_addr_lbl) ui_label_set_text_fmt(map_addr_lbl, "%s\n%s", who, loc[0] ? loc : "?");
    if (map_top_lbl)  ui_label_set_text_fmt(map_top_lbl, "%s  -  %s", who, loc[0] ? loc : "?");
    /* Highlight which person is selected. */
    if (map_btn_a) ui_obj_set_style_bg_color(map_btn_a,
                       lv_color_hex(person == 0 ? 0x2e6e3a : 0x2b3f5c), 0);
    if (map_btn_b) ui_obj_set_style_bg_color(map_btn_b,
                       lv_color_hex(person == 1 ? 0x2e6e3a : 0x2b3f5c), 0);
    if (map_btn_c) ui_obj_set_style_bg_color(map_btn_c,
                       lv_color_hex(person == 2 ? 0x2e6e3a : 0x2b3f5c), 0);
    if (map_marker)   ui_obj_add_flag(map_marker, LV_OBJ_FLAG_HIDDEN);
    if (map_status)   ui_obj_clear_flag(map_status, LV_OBJ_FLAG_HIDDEN);

    if (lat == 0.0f && lon == 0.0f) {
        if (map_status) ui_label_set_text(map_status, tr("Geen GPS-locatie bekend", "No GPS location known"));
        return;
    }
    if (map_status) ui_label_set_text(map_status, tr("Kaart laden...", "Loading map..."));
    g_map_ready = 0;
#ifdef WASM_BUILD
    /* WASM: no pthread + no system("curl"). Compute the 4 tile coords here
     * and hand them to wasm_map_kick (defined via EM_JS below), which fetches
     * the four OSM tiles in parallel and writes them into MEMFS at the same
     * /tmp/map_*.png paths map_tick reads (map_dir() is /tmp here). wasm_map_done() flips
     * g_map_ready so map_tick paints them. */
    {
        int z = g_map_zoom, n = 1 << z;
        double latrad = lat * M_PI / 180.0;
        double fx = (lon + 180.0) / 360.0 * n;
        double fy = (1.0 - asinh(tan(latrad)) / M_PI) / 2.0 * n;
        int left = (int)floor(fx - 0.5), topp = (int)floor(fy - 0.5);
        g_map_mx = (int)((fx - left) * 256.0);
        g_map_my = (int)((fy - topp) * 256.0);
        int tx[4], ty[4];
        for (int i = 0; i < 4; i++) {
            int rr = i / 2, cc = i % 2;
            int t  = ((left + cc) % n + n) % n;
            int v  = topp + rr;
            if (v < 0) v = 0; if (v >= n) v = n - 1;
            tx[i] = t; ty[i] = v;
        }
        extern void wasm_map_kick(int z,
            int tx0, int ty0, int tx1, int ty1,
            int tx2, int ty2, int tx3, int ty3);
        wasm_map_kick(z, tx[0],ty[0], tx[1],ty[1], tx[2],ty[2], tx[3],ty[3]);
    }
    if (!map_timer) map_timer = lv_timer_create(map_tick, 300, NULL);
    return;
#endif
    map_req_t * r = malloc(sizeof *r);
    if (!r) return;
    r->lat = lat; r->lon = lon; r->zoom = g_map_zoom;
    r->gen = ++g_map_gen;
    pthread_t th;
    if (pthread_create(&th, NULL, map_fetch_thread, r) == 0) pthread_detach(th);
    else { free(r); if (map_status) ui_label_set_text(map_status, tr("Kaart laden mislukt", "Map load failed")); return; }
    if (!map_timer) map_timer = lv_timer_create(map_tick, 300, NULL);
}

#ifdef WASM_BUILD
/* JS callback when the 4 OSM tile fetches finish (+1) or any fail (-1). */
EMSCRIPTEN_KEEPALIVE
void wasm_map_done(int rc) { g_map_ready = rc; }

/* JS-defined fetcher (EM_JS handles arbitrary commas in the body — EM_ASM
 * doesn't because the C preprocessor splits its args at top-level commas).
 * Goes through pwa_server's /api/tile proxy so the tile fetch is same-origin
 * (browsers block direct cross-origin fetches to tile.openstreetmap.org). */
EM_JS(void, wasm_map_kick, (int z,
                            int tx0, int ty0, int tx1, int ty1,
                            int tx2, int ty2, int tx3, int ty3), {
    var coords = [[tx0,ty0],[tx1,ty1],[tx2,ty2],[tx3,ty3]];
    Promise.all(coords.map(function(c, i) {
        var url  = '/api/tile?z=' + z + '&x=' + c[0] + '&y=' + c[1];
        var path = '/tmp/map_' + i + '.png';
        return fetch(url)
            .then(function(r) { return r.ok ? r.arrayBuffer() : Promise.reject(r.status); })
            .then(function(buf) {
                try { FS.unlink(path); } catch(e) {}
                FS.writeFile(path, new Uint8Array(buf));
            });
    })).then(function()  { Module._wasm_map_done(1); })
       .catch(function(e) { console.warn('[map] fetch fail:', e); Module._wasm_map_done(-1); });
});
#endif

/* Stop the map timer and forget every map widget. Must run whenever the
 * modal goes away: map_tick paints into map_imgs/map_status, so a timer
 * that outlives the modal writes into freed objects. */
static void map_forget(void) {
    if (map_timer) { lv_timer_del(map_timer); map_timer = NULL; }
    g_map_gen++;                                  /* in-flight download: publish nothing */
    map_modal = NULL;
    for (int i = 0; i < 4; i++) map_imgs[i] = NULL;
    map_box = map_marker = map_addr_lbl = map_status = NULL;
    map_top_lbl = map_btn_a = map_btn_b = map_btn_c = NULL;
}
/* Safety net for any other way the modal dies (e.g. the home screen being
 * deleted with the modal on it): clean up if it is still the current one. */
static void on_map_modal_delete(lv_event_t * e) {
    if (lv_event_get_target(e) == map_modal) map_forget();
}
static void map_close(lv_event_t * e) {
    (void)e;
    lv_obj_t * m = map_modal;
    map_forget();
    if (m) lv_obj_del(m);
}
static void on_map_a(lv_event_t * e) { (void)e; start_map_fetch(0); }
static void on_map_b(lv_event_t * e) { (void)e; start_map_fetch(1); }
static void on_map_c(lv_event_t * e) { (void)e; start_map_fetch(2); }
static void on_map_zoom_in(lv_event_t * e)  { (void)e; if (g_map_zoom < 18) { g_map_zoom++; start_map_fetch(g_map_person); } }
static void on_map_zoom_out(lv_event_t * e) { (void)e; if (g_map_zoom > 9)  { g_map_zoom--; start_map_fetch(g_map_person); } }

void fam_map_open(void) {
    if (map_modal) return;

    map_modal = lv_obj_create(lv_scr_act());
    lv_obj_remove_style_all(map_modal);
    lv_obj_set_size(map_modal, LV_HOR_RES, LV_VER_RES);
    ui_obj_set_style_bg_color(map_modal, lv_color_hex(0x000000), 0);
    ui_obj_set_style_bg_opa(map_modal, LV_OPA_70, 0);
    ui_obj_add_flag(map_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(map_modal, map_close, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(map_modal, on_map_modal_delete, LV_EVENT_DELETE, NULL);

    lv_obj_t * card = lv_obj_create(map_modal);
    lv_obj_set_size(card, SX(640), SY(500));
    lv_obj_center(card);
    ui_obj_set_style_bg_color(card, lv_color_hex(0x16243a), 0);
    lv_obj_set_style_radius(card, 16, 0);
    ui_obj_set_style_border_width(card, 0, 0);
    ui_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * h = lv_label_create(card);
    ui_obj_set_style_text_font(h, SF(28), 0);
    ui_obj_set_style_text_color(h, lv_color_hex(0xffffff), 0);
    ui_label_set_text(h, tr("Locatie", "Location"));
    ui_obj_align(h, LV_ALIGN_TOP_LEFT, SX(16), SY(10));

    /* Header subtitle: who is selected + their address. */
    map_top_lbl = lv_label_create(card);
    ui_obj_set_style_text_font(map_top_lbl, SF(18), 0);
    ui_obj_set_style_text_color(map_top_lbl, lv_color_hex(0x9fd0ff), 0);
    lv_label_set_long_mode(map_top_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(map_top_lbl, SX(420));
    ui_obj_align(map_top_lbl, LV_ALIGN_TOP_LEFT, SX(150), SY(18));
    ui_label_set_text(map_top_lbl, "");

    /* Map area — 2x2 OSM tiles downscaled to MAP_TILE_DISP each. */
    map_box = lv_obj_create(card);
    lv_obj_set_size(map_box, MAP_TILE_DISP * 2, MAP_TILE_DISP * 2);
    ui_obj_align(map_box, LV_ALIGN_TOP_LEFT, SX(16), SY(52));
    ui_obj_set_style_bg_color(map_box, lv_color_hex(0x0e1a2a), 0);
    ui_obj_set_style_border_width(map_box, 0, 0);
    lv_obj_set_style_pad_all(map_box, 0, 0);
    lv_obj_set_style_radius(map_box, 8, 0);
    ui_obj_clear_flag(map_box, LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < 4; i++) {
        map_imgs[i] = lv_img_create(map_box);
        lv_obj_set_pos(map_imgs[i], (i % 2) * MAP_TILE_DISP, (i / 2) * MAP_TILE_DISP);
    }
    map_marker = lv_obj_create(map_box);
    lv_obj_set_size(map_marker, 14, 14);
    lv_obj_set_style_radius(map_marker, LV_RADIUS_CIRCLE, 0);
    ui_obj_set_style_bg_color(map_marker, lv_color_hex(0xff3030), 0);
    ui_obj_set_style_border_width(map_marker, 2, 0);
    ui_obj_set_style_border_color(map_marker, lv_color_hex(0xffffff), 0);
    ui_obj_add_flag(map_marker, LV_OBJ_FLAG_HIDDEN);

    map_status = lv_label_create(map_box);
    ui_obj_set_style_text_color(map_status, lv_color_hex(0xcdd9e6), 0);
    ui_obj_set_style_text_font(map_status, SF(20), 0);
    lv_obj_center(map_status);
    ui_label_set_text(map_status, tr("Kaart laden...", "Loading map..."));

    /* Right column: address + zoom + A/B/C person buttons; the close X is top right. */
    int px = 16 + MAP_TILE_DISP * 2 + 16;     /* just right of the map */
    map_addr_lbl = lv_label_create(card);
    ui_obj_set_style_text_color(map_addr_lbl, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_text_font(map_addr_lbl, SF(18), 0);
    lv_label_set_long_mode(map_addr_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(map_addr_lbl, SX(168));
    ui_obj_align(map_addr_lbl, LV_ALIGN_TOP_LEFT, px, SY(56));

    /* Zoom −/+ */
    lv_obj_t * zo = lv_btn_create(card);
    lv_obj_set_size(zo, SX(78), SY(56));
    ui_obj_align(zo, LV_ALIGN_TOP_LEFT, px, SY(170));
    lv_obj_add_event_cb(zo, on_map_zoom_out, LV_EVENT_CLICKED, NULL);
    lv_obj_t * zol = lv_label_create(zo);
    ui_obj_set_style_text_font(zol, SF(28), 0);
    ui_label_set_text(zol, LV_SYMBOL_MINUS); lv_obj_center(zol);
    lv_obj_t * zi = lv_btn_create(card);
    lv_obj_set_size(zi, SX(78), SY(56));
    ui_obj_align(zi, LV_ALIGN_TOP_LEFT, px + SX(90), SY(170));
    lv_obj_add_event_cb(zi, on_map_zoom_in, LV_EVENT_CLICKED, NULL);
    lv_obj_t * zil = lv_label_create(zi);
    ui_obj_set_style_text_font(zil, SF(28), 0);
    ui_label_set_text(zil, LV_SYMBOL_PLUS); lv_obj_center(zil);

    map_btn_a = lv_btn_create(card);
    lv_obj_set_size(map_btn_a, SX(168), SY(50));
    ui_obj_align(map_btn_a, LV_ALIGN_TOP_LEFT, px, SY(240));
    lv_obj_add_event_cb(map_btn_a, on_map_a, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bal = lv_label_create(map_btn_a);
    ui_label_set_text(bal, settings.life360_a_name[0] ? settings.life360_a_name : "A");
    lv_obj_center(bal);

    if (settings.life360_b_entity[0]) {
        map_btn_b = lv_btn_create(card);
        lv_obj_set_size(map_btn_b, SX(168), SY(50));
        ui_obj_align(map_btn_b, LV_ALIGN_TOP_LEFT, px, SY(300));
        lv_obj_add_event_cb(map_btn_b, on_map_b, LV_EVENT_CLICKED, NULL);
        lv_obj_t * bbl = lv_label_create(map_btn_b);
        ui_label_set_text(bbl, settings.life360_b_name[0] ? settings.life360_b_name : "B");
        lv_obj_center(bbl);
    }

    if (settings.life360_c_entity[0]) {
        map_btn_c = lv_btn_create(card);
        lv_obj_set_size(map_btn_c, SX(168), SY(50));
        ui_obj_align(map_btn_c, LV_ALIGN_TOP_LEFT, px, SY(360));
        lv_obj_add_event_cb(map_btn_c, on_map_c, LV_EVENT_CLICKED, NULL);
        lv_obj_t * ccl = lv_label_create(map_btn_c);
        ui_label_set_text(ccl, settings.life360_c_name[0] ? settings.life360_c_name : "C");
        lv_obj_center(ccl);
    }

    lv_obj_t * x = lv_btn_create(card);
    int x_w = (DISP_HOR < 1000) ? 68 : 76;
    int x_h = (DISP_VER < 600) ? 46 : 50;
    lv_obj_set_size(x, x_w, x_h);
    ui_obj_align(x, LV_ALIGN_TOP_RIGHT, SX(-10), SY(6));
    ui_obj_set_style_bg_color(x, lv_color_hex(0x33445a), 0);
    lv_obj_set_style_radius(x, 12, 0);
    lv_obj_set_ext_click_area(x, 30);
    lv_obj_add_event_cb(x, map_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t * xl = lv_label_create(x);
    ui_label_set_text(xl, LV_SYMBOL_CLOSE);
    ui_obj_set_style_text_font(xl, SF(22), 0);
    ui_obj_set_style_text_color(xl, lv_color_hex(0xffffff), 0);
    lv_obj_center(xl);

    start_map_fetch(0);
}

/* Auto-dim / auto-home land here, possibly mid-download: stop the
 * map timer now, not just the modal (map_tick would paint freed objs). */
void fam_map_close_all(void) {
    if (map_modal) {
        lv_obj_t * m = map_modal;
        map_forget();
        lv_obj_del_async(m);
    }
}

/* screen_home_destroy(): the map's download timer stops with the home screen. */
void fam_map_stop_timer(void) {
    if (map_timer) { lv_timer_del(map_timer); map_timer = NULL; }
}
