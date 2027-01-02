/* See pwa_server.h.
 *
 * FreeToon's own HTTP server on :10081 (PWA_PORT). One detached thread per
 * accepted connection (at most PWA_MAX_CLIENTS at a time) so a long-lived SSE
 * stream doesn't block the accept loop or other clients. A request (headers +
 * body) is read into one 4 KB buffer before dispatch().
 *
 * What it serves:
 *   - "/" : the remote-control page (remote/index.html, compiled in as
 *     remote_page.h);
 *   - the /api/ endpoints the remote page, client-mode Toons (client_link.c)
 *     and other tools use, e.g.
 *       GET  /api/state         one-shot toon_state JSON
 *       GET  /api/state/stream  SSE: emits on state change + heartbeat
 *       GET  /api/rrd?...       history: FreeToon's own store (#121) or hcb_rrd
 *       POST /api/setpoint      body {"value": "18.50"} → roomSetpoint write
 *       POST /api/program       body {"state": -1 (Manual) | 0..3
 *                                     (Comfort/Home/Sleep/Away)}
 *       plus /api/v1/... (REST + SSE), /api/settings, /api/schedule, ...;
 *   - small HTML settings pages (/homey, /ha, /client, /agenda, /postnl,
 *     /solar, /schema, /logs, /diag, ...);
 *   - the web login (/login, /set-password), enforced by auth_gate().
 * The full list is dispatch(). Other paths answer 404. */
#define _GNU_SOURCE      /* strcasestr */
#include "notify_ext.h"
#include "telegram.h"
#include "backup.h"         /* GET /api/backup */
#include "wallpaper.h"      /* /foto */
#include "strutil.h"
#include "sonos_say.h"
#include "minijson.h"
#include "pwa_server.h"
#include "display.h"       /* the size of the screen, for /foto */
#include "platform.h"      /* platform_retoon_client_set */
#include "boxtalk.h"
#include "thermostat.h"
#include "homeassistant.h"
#include "camera.h"
#include "schedule.h"
#include "settings.h"
#include "i18n.h"
#include "weather.h"
#include "wastecollection.h"
#include "homewizard.h"
#include "meteradapter.h"
#include "ventilation.h"
#include "inbox.h"
#include "calendar.h"
#include "anim_overlay.h"
#include "domoticz.h"
#include "news.h"
#include "tile_slots.h"
#include "tile_rot.h"
#include "app_updates.h"
#include "layout.h"
#include "packages.h"
#include "screen_zwave.h"
#include "zwave.h"
#include "notify.h"
#include "update_check.h"
#include "canonical_state.h"
#include "daytemp.h"        /* GET /api/daytemp */
#include "month_report.h"   /* GET /maand */
#include "stock_api.h"      /* #138: the original software's HTTP calls */
#include "otgw.h"
#include "ha_mqtt.h"
#include "mqtt_client.h"
#include "buienradar_rain.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>          /* isalnum — install id sanity check */
#include <pthread.h>
#include "client_link.h"   /* /client page: client_link_check_master */
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <dirent.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/time.h>
#include "ketellog.h"
#include "homey.h"
#include "solar_app.h"
#include "app_settings.h"
#include "energy.h"
#include "day_totals.h"
#include "tile_lights.h"
#include "switch_schedule.h"
#include "boiler_remote.h"
#include "waste_providers.h"
#include "wastecollection.h"
#include "update_view.h"
#include "msgstore.h"       /* /api/inbox/delete (client mode, #121 step 9) */
#include "plugs.h"          /* /api/plugs (client mode, #121 step 9) */
#include "retoon_bridge.h"  /* rt_hvac in /api/state, /api/hvac */
#include "retoon_hvac_ui.h"

#define PWA_PORT  10081

static int sock_send_all(int fd, const char * buf, size_t n) {
    size_t off = 0;
    while (off < n) {
        ssize_t k = send(fd, buf + off, n - off, MSG_NOSIGNAL);
        if (k <= 0) return -1;
        off += (size_t)k;
    }
    return 0;
}

static int send_status(int fd, int code, const char * status, const char * body) {
    char hdr[256];
    int n = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\nContent-Type: text/plain\r\nContent-Length: %zu\r\n"
        "Connection: close\r\nAccess-Control-Allow-Origin: *\r\n\r\n",
        code, status, strlen(body));
    if (sock_send_all(fd, hdr, n) < 0) return -1;
    return sock_send_all(fd, body, strlen(body));
}

/* The remote-control page (remote/index.html), compiled in by the Makefile.
 * Builds without the generated header get a stub. */
#if defined(__has_include)
#  if __has_include("remote_page.h")
#    include "remote_page.h"
#    define HAVE_REMOTE_PAGE 1
#  endif
#endif
#ifndef HAVE_REMOTE_PAGE
static const char REMOTE_PAGE[] =
    "<!doctype html><meta charset=utf-8><title>FreeToon</title>"
    "<p>The remote page is not built into this binary.";
#endif

static int handle_remote_page(int fd) {
    size_t len = sizeof(REMOTE_PAGE) - 1;
    char hdr[256];
    int n = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
        "Content-Length: %u\r\nCache-Control: no-cache\r\n"
        "X-Frame-Options: DENY\r\nConnection: close\r\n\r\n", (unsigned)len);
    if (sock_send_all(fd, hdr, n) < 0) return -1;
    return sock_send_all(fd, REMOTE_PAGE, len);
}

/* Is "<prefix><id>" on one of the Verlichting tile's places? */
static int on_tile(char refs[TL_SLOTS][TL_REF_LEN + 4], const char * prefix, const char * id) {
    size_t pl = strlen(prefix);
    for (int k = 0; k < TL_SLOTS; k++)
        if (!strncmp(refs[k], prefix, pl) && !strcmp(refs[k] + pl, id)) return 1;
    return 0;
}

/* Append-helper for the JSON builders below: copies `src` into `dst` (cap
 * `dsz`) replacing JSON-troublesome chars (`"`, `\`, control bytes) with a
 * space. Cheap; good enough for free-text fields like family locations and
 * Itho's "last_source" labels. */
static void json_strcpy(char * dst, const char * src, size_t dsz) {
    size_t i = 0;
    for (; src && src[i] && i + 1 < dsz; i++) {
        unsigned char c = (unsigned char)src[i];
        dst[i] = (c == '"' || c == '\\' || c < 0x20) ? ' ' : (char)c;
    }
    dst[i] = 0;
}

/* Emit one weather_hour_t / weather_day_t object. Field names mirror the
 * struct member names (kept short — these are inside arrays of many objects). */
static int emit_wx_hour(char * p, char * end, const weather_hour_t * h) {
    char ic[16], dir[16];
    json_strcpy(ic, h->icon, sizeof ic);
    json_strcpy(dir, h->wind_dir, sizeof dir);
    return snprintf(p, end - p,
        "{\"label\":\"%s\",\"temp\":%.2f,\"bft\":%d,\"dir\":\"%s\",\"icon\":\"%s\"}",
        h->label, (double)h->temperature, h->wind_bft, dir, ic);
}
static int emit_wx_day(char * p, char * end, const weather_day_t * d) {
    char ic[16], dir[16];
    json_strcpy(ic, d->icon, sizeof ic);
    json_strcpy(dir, d->wind_dir, sizeof dir);
    return snprintf(p, end - p,
        "{\"day\":\"%s\",\"min\":%.1f,\"max\":%.1f,\"bft\":%d,\"dir\":\"%s\","
        "\"icon\":\"%s\",\"rain\":%d}",
        d->day, (double)d->min_temp, (double)d->max_temp, d->wind_bft, dir,
        ic, d->rain_chance);
}

/* Pure-function snapshot of the live state into JSON. Reads volatile shared
 * structs once; safe to call from any thread (the writers update atomically
 * field-by-field — readers tolerate a briefly inconsistent frame).
 *
 * Scalar fields come from state_fields.def via X-macros — adding a new scalar
 * to ANY state struct is a one-line change in that .def, no edits here.
 * Array fields (forecast hours/days, waste pickups, …) are appended below by
 * dedicated marshallers because their per-element schemas don't fit the
 * scalar X-macro shape. */
static int render_state_json(char * body, size_t sz) {
    char * p = body;
    char * end = body + sz;
    /* Scratch for JSON-escaped strings: largest STATE_STR field is the
     * Buienradar weather-report body at weather_state.weatherreport_text
     * (sizeof 2400), so we size for it with headroom. */
    char esc[3072];
    (void)esc;                              /* may go unused if no STATE_STR fires */

    if (p < end) *p++ = '{';

    /* ---- scalars: expand state_fields.def with macros that emit JSON ---- */
    #define STATE_NUM(g, f, j, fmt)  do { if (p < end) p += snprintf(p, end-p, \
        "\"" #j "\":" fmt ",", (double)g.f); } while (0);
    #define STATE_INT(g, f, j)       do { if (p < end) p += snprintf(p, end-p, \
        "\"" #j "\":%d,", (int)g.f); } while (0);
    #define STATE_STR(g, f, j)       do { json_strcpy(esc, (const char *)g.f, sizeof esc); \
        if (p < end) p += snprintf(p, end-p, "\"" #j "\":\"%s\",", esc); } while (0);
    #include "state_fields.def"
    #undef STATE_NUM
    #undef STATE_INT
    #undef STATE_STR

    /* ---- UI language (0 = NL, 1 = EN) and light tiles, for the remote page.
     * Not in state_fields.def: client_link applies every field there to the
     * client Toon, which must keep its own language and theme. */
    if (p < end) p += snprintf(p, end-p, "\"ui_language\":%d,\"ui_light\":%d,",
        settings.language, settings.home_light_mode);

    /* ---- ReToon's thermostat switch (retoon_bridge.h): "hvac" as ReToon
     * sends it ("heat" / "off", "" = not on ReToon or not known yet), its
     * "season", and 1 when the heating is off there (the warning on the
     * Toon's screens; the remote page shows it too). A client Toon (and the
     * original software) sends "" and 0: its master decides. Not in
     * state_fields.def, so client_link does not copy it onto a client. */
    {
        char hv[16] = "", ss[16] = "";
        if (rt_hvac_ui_active()) { retoon_hvac_raw(hv, sizeof hv); retoon_season_raw(ss, sizeof ss); }
        char e1[40], e2[40];
        json_strcpy(e1, hv, sizeof e1);
        json_strcpy(e2, ss, sizeof e2);
        if (p < end) p += snprintf(p, end-p, "\"rt_hvac\":\"%s\",\"rt_season\":\"%s\",\"rt_heating_off\":%d,",
            e1, e2, rt_hvac_ui_warn());
    }

    /* ---- today's electricity and gas as this Toon shows them, whatever the
     * source (meter adapter, P1, HA): a client shows them on its bars. The
     * state above carries only P1 meter readings, so a client of a master
     * with a meter adapter had "--" there. <0 = unknown. (The energy_*
     * functions lock their own state, so the HTTP thread may call them.) */
    if (p < end) p += snprintf(p, end-p, "\"day_kwh\":%.3f,\"day_gas\":%.3f,"
        "\"solar_connected\":%d,\"solar_w\":%.1f,\"dim_elec_max_kwh\":%d,\"dim_gas_max_m3\":%d,\"elec_full_w\":%.0f,",
        (double)energy_elec_today_kwh(), (double)energy_gas_today_m3(),
        energy_have_solar(), energy_have_solar() ? (double)energy_solar_w() : 0.0,
        settings.dim_elec_max_kwh, settings.dim_gas_max_m3, (double)energy_bar_full_w());   /* the bar's full power */

    /* made by the panels / used by the house today, in kWh, for a client Toon (day_totals.h; <0 = unknown) */
    {
        day_totals_t dt;
        day_totals_get(&dt);
        if (p < end) p += snprintf(p, end-p, "\"day_solar\":%.3f,\"day_house\":%.3f,\"day_in\":%.3f,\"day_out\":%.3f,\"home_batt\":%d,",
                                   (double)dt.sun_kwh, (double)dt.house_kwh, (double)dt.in_kwh, (double)dt.out_kwh, day_totals_battery());
    }

    /* ---- water from energy.h's one source (HomeWizard, the meter adapter,
     * Eneco's water reader): the names the HomeWizard fields had in
     * state_fields.def, so the remote page and older clients read them as
     * before. water_total_m3 is the raw meter (0 = unknown; a client adds
     * its own correction), day_water today's use in m3 (<0 = unknown). */
    {
        double wm = water_raw_m3();
        if (p < end) p += snprintf(p, end-p,
            "\"water_connected\":%d,\"water_total_m3\":%.3f,\"water_lpm\":%.2f,"
            "\"water_session_l\":%.2f,\"water_session_active\":%d,\"water_session_age_s\":%d,"
            "\"day_water\":%.3f,",
            water_available(), wm > 0 ? wm : 0.0, (double)water_now_lpm(),
            (double)water_session_l(), water_session_active(), water_session_age_s(),
            (double)energy_water_today_m3());
    }

    /* ---- home-screen layout, so the remote page mirrors it live: the visible
     * tiles of the custom layout (type, page, grid cell, span; a slot tile also
     * carries its bound integration id). Without a custom layout the home
     * screen uses its built-in arrangement, which the page knows itself. */
    /* What the four right-column tiles (Energie / Familie / Ventilatie /
     * Water = TILE_SLOT_ENERGY..WATER) are assigned to: an integration id or
     * "local:agenda" etc.; "" = the built-in function. */
    {
        char b[4][INTEG_ID_MAX];
        for (int i = 0; i < 4; i++) {
            const char * s = tile_slots_binding_raw(i);
            json_strcpy(b[i], s ? s : "", sizeof b[i]);
        }
        if (p < end) p += snprintf(p, end-p, "\"tile_bind\":[\"%s\",\"%s\",\"%s\",\"%s\"],",
            b[0], b[1], b[2], b[3]);
    }
    /* "layout_custom" is always 1 now (the home is always tiles); the web remote still
     * reads it, and older cached copies of the page need it to use "layout". */
    if (p < end) p += snprintf(p, end-p, "\"layout_custom\":1,\"layout\":[");
    int first = 1;
    for (int i = 0; i < g_layout.count && i < LAYOUT_MAX_TILES; i++) {
        const layout_tile_t * L = &g_layout.tiles[i];
        if (!L->visible) continue;
        char id[INTEG_ID_MAX] = "";
        if (L->type == LT_SLOT) {
            const char * b = tile_slots_binding_raw(L->slot);
            if (b) json_strcpy(id, b, sizeof id);
        }
        if (p < end) p += snprintf(p, end-p,
            "%s{\"t\":%d,\"p\":%d,\"c\":%d,\"r\":%d,\"w\":%d,\"h\":%d,\"id\":\"%s\"}",
            first ? "" : ",", L->type, L->page, L->col, L->row, L->w, L->h, id);
        first = 0;
    }
    if (p < end) p += snprintf(p, end-p, "],");

    /* ---- weather forecast: hourly array ---- */
    if (p < end) p += snprintf(p, end-p, "\"wx_hours\":[");
    for (int i = 0; i < weather_state.hour_count && i < WEATHER_FORECAST_HOURS; i++) {
        if (i && p < end) *p++ = ',';
        if (p < end) p += emit_wx_hour(p, end, &weather_state.hours[i]);
    }
    if (p < end) p += snprintf(p, end-p, "],");

    /* ---- weather forecast: daily array ---- */
    if (p < end) p += snprintf(p, end-p, "\"wx_days\":[");
    for (int i = 0; i < weather_state.day_count && i < WEATHER_FORECAST_DAYS; i++) {
        if (i && p < end) *p++ = ',';
        if (p < end) p += emit_wx_day(p, end, &weather_state.days[i]);
    }
    if (p < end) p += snprintf(p, end-p, "],");

    /* ---- next-up waste pickups: the few entries the home tile + dim use ---- */
    if (p < end) p += snprintf(p, end-p, "\"wt_next\":[");
    {
        /* As many as the waste tile shows (WASTE_TYPES), as far ahead as it looks: a client
         * without an address of its own showed only the pickups of the next 7 days. */
        waste_pickup_t wp[WASTE_TYPES];
        int nw = waste_next_n_windowed(365, wp, WASTE_TYPES);
        for (int i = 0; i < nw; i++) {
            char lbl[64];
            json_strcpy(lbl, wp[i].labels, sizeof lbl);
            if (i && p < end) *p++ = ',';
            if (p < end) p += snprintf(p, end-p,
                "{\"date\":\"%s\",\"labels\":\"%s\",\"days\":%ld}",
                wp[i].date, lbl, waste_days_until(wp[i].date));
        }
    }
    if (p < end) p += snprintf(p, end-p, "],");

    /* ---- waste connectivity (covers the dim/home tile's "configure waste"
     * fallback). The waste items array beyond next-up isn't shipped — the
     * UI uses waste_next_pickup / waste_next_n_windowed everywhere. */
    if (p < end) p += snprintf(p, end-p, "\"waste_connected\":%d,",
        waste_state.connected);

    /* ---- HA lights (configured set; ha_state-coupled live on/brightness) */
    if (p < end) p += snprintf(p, end-p, "\"ha_lights\":[");
    for (int i = 0; i < ha_light_count && i < HA_LIGHT_COUNT; i++) {
        const ha_light_t * L = &ha_lights[i];
        char name[40], area[40], eid[64];
        json_strcpy(name, L->name,      sizeof name);
        json_strcpy(area, L->area,      sizeof area);
        json_strcpy(eid,  L->entity_id, sizeof eid);
        if (i && p < end) *p++ = ',';
        if (p < end) p += snprintf(p, end-p,
            "{\"id\":\"%s\",\"name\":\"%s\",\"area\":\"%s\","
            "\"on\":%d,\"av\":%d,\"br\":%d}",
            eid, name, area, L->on, L->available, L->brightness);
    }
    if (p < end) p += snprintf(p, end-p, "],");

    /* ---- HA devices from the device manager (Settings > Home Assistant >
     * Apparaten beheren): the lights and switches, for the remote page's
     * Lampen tile (shown + switchable there; POST /api/ha/toggle). */
    /* What the Verlichting tile shows (tile_lights.h): those are "pin" below,
     * so the remote page lists them first. */
    char tile_ref[TL_SLOTS][TL_REF_LEN + 4];
    for (int k = 0; k < TL_SLOTS; k++) { tl_src_t s = tl_resolve(k); tl_ref(&s, tile_ref[k], sizeof tile_ref[k]); }
    if (p < end) p += snprintf(p, end-p, "\"ha_devs\":[");
    if (settings.enable_ha) {
        int first = 1;
        for (int i = 0; i < ha_device_count && i < HA_DEVICE_MAX; i++) {
            const ha_device_t * D = &ha_devices[i];
            if (D->type != HADEV_LIGHT && D->type != HADEV_SWITCH) continue;
            char name[72], eid[136];
            json_strcpy(name, D->name,      sizeof name);
            json_strcpy(eid,  D->entity_id, sizeof eid);
            if (!first && p < end) *p++ = ',';
            first = 0;
            if (p < end) p += snprintf(p, end-p,
                "{\"id\":\"%s\",\"name\":\"%s\",\"on\":%d,\"av\":%d,\"pin\":%d}",
                eid, name, D->on, D->available,
                D->pin_home || on_tile(tile_ref, "ha:", D->entity_id));
        }
    }
    if (p < end) p += snprintf(p, end-p, "],");

    /* ---- Homey on/off devices (#28) for the Lampen tile: the two pinned to
     * the Verlichting tile first, at most 40 (the page shows 12). Switched
     * with POST /api/homey/toggle. Locks and garage doors are never listed. */
    if (p < end) p += snprintf(p, end-p, "\"hy_devs\":[");
    if (settings.enable_homey) {
        int first = 1, count = 0;
        homey_lock();
        for (int pass = 0; pass < 2; pass++)
            for (int i = 0; i < homey_state.ndev && count < 40; i++) {
                const hy_dev_t * D = &homey_state.dev[i];
                if (!homey_switchable(D)) continue;
                int pin = on_tile(tile_ref, "hy:", D->id);
                if (pin != (pass == 0)) continue;
                const hy_cap_t * c = hy_dev_cap(D, "onoff");
                char name[HY_NAME_LEN];
                json_strcpy(name, D->name, sizeof name);
                if (!first && p < end) *p++ = ',';
                first = 0;
                count++;
                if (p < end) p += snprintf(p, end-p,
                    "{\"id\":\"%s\",\"name\":\"%s\",\"on\":%d,\"av\":%d,\"pin\":%d}",
                    D->id, name, c && c->num != 0, D->available, pin);
            }
        homey_unlock();
    }
    if (p < end) p += snprintf(p, end-p, "],");

    /* ---- schedule entries (target_state + day/hh:mm window) */
    if (p < end) p += snprintf(p, end-p, "\"schedule\":[");
    for (int i = 0; i < schedule_count && i < SCHEDULE_MAX; i++) {
        const schedule_entry_t * e = &schedule_entries[i];
        if (i && p < end) *p++ = ',';
        if (p < end) p += snprintf(p, end-p,
            "{\"s\":%d,\"sd\":%d,\"sh\":%d,\"sm\":%d,"
            "\"ed\":%d,\"eh\":%d,\"em\":%d}",
            e->target_state, e->start_day, e->start_hour, e->start_min,
            e->end_day, e->end_hour, e->end_min);
    }
    if (p < end) p += snprintf(p, end-p, "],");

    /* ---- inbox messages (unread flag + text) */
    if (p < end) p += snprintf(p, end-p, "\"inbox\":[");
    for (int i = 0; i < inbox_count && i < INBOX_MAX; i++) {
        const inbox_msg_t * m = &inbox_msgs[i];
        char text[INBOX_TEXT_LEN], type[INBOX_TYPE_LEN], sub[INBOX_TYPE_LEN];
        json_strcpy(text, m->text,     sizeof text);
        json_strcpy(type, m->type,     sizeof type);
        json_strcpy(sub,  m->sub_type, sizeof sub);
        if (i && p < end) *p++ = ',';
        if (p < end) p += snprintf(p, end-p,
            "{\"uuid\":\"%s\",\"type\":\"%s\",\"sub\":\"%s\","
            "\"text\":\"%s\",\"ts\":%ld,\"read\":%d}",
            m->uuid, type, sub, text, m->creation_date, m->read);
    }
    if (p < end) p += snprintf(p, end-p, "],\"inbox_unread\":%d,", inbox_unread);

    /* ---- calendar events (next-up) */
    if (p < end) p += snprintf(p, end-p, "\"cal\":[");
    /* PWA connection thread: calendar_state is written on the UI thread. */
    calendar_lock();
    for (int i = 0; i < calendar_state.count; i++) {
        const calendar_event_t * e = &calendar_state.ev[i];
        char sum[96];
        json_strcpy(sum, e->summary, sizeof sum);
        if (i && p < end) *p++ = ',';
        if (p < end) p += snprintf(p, end-p,
            "{\"date\":\"%s\",\"time\":\"%s\",\"sum\":\"%s\",\"feed\":%d}",
            e->date, e->time, sum, e->feed);
    }
    int cal_conn = calendar_state.connected;
    calendar_unlock();
    if (p < end) p += snprintf(p, end-p, "],\"cal_connected\":%d,", cal_conn);
    /* which calendar: colour and name per calendar, so a client shows the
     * master's (calendar_set_remote_feeds) */
    if (p < end) p += snprintf(p, end-p, "\"cal_feeds\":[");
    for (int f = 0, k = 0; f < CAL_FEEDS; f++) {
        if (!calendar_feed_exists(f)) continue;
        char nm[32], nmj[48];
        calendar_feed_name(f, nm, sizeof nm);
        json_strcpy(nmj, nm, sizeof nmj);
        if (p < end) p += snprintf(p, end-p, "%s{\"f\":%d,\"c\":\"%06x\",\"n\":\"%s\"}",
                                   k++ ? "," : "", f, calendar_feed_color(f), nmj);
    }
    if (p < end) p += snprintf(p, end-p, "],");

    /* ---- news ticker (title + link + body + feed index)
     * Body is the RSS <description> (HTML-stripped, up to ~900 chars). Without
     * it the article page of a client Toon has no text. Each item adds up to ~1.5 KB, and NEWS_MAX_ITEMS allows 144,
     * which would overrun the 64 KB frame — so stop adding items while 16 KB
     * is still free for the sections that follow. */
    if (p < end) p += snprintf(p, end-p, "\"news\":[");
    for (int i = 0, n = news_count(); i < n; i++) {
        if (p >= end || (size_t)(end - p) < 16384) break;
        char title[NEWS_TITLE_MAX], link[NEWS_LINK_MAX], body[1024];
        char title_esc[NEWS_TITLE_MAX], link_esc[NEWS_LINK_MAX], body_esc[1024];
        if (news_item(i, title, sizeof title, link, sizeof link) != 0) continue;
        body[0] = 0;
        news_body(i, body, sizeof body);
        json_strcpy(title_esc, title, sizeof title_esc);
        json_strcpy(link_esc,  link,  sizeof link_esc);
        json_strcpy(body_esc,  body,  sizeof body_esc);
        if (i && p < end) *p++ = ',';
        if (p < end) p += snprintf(p, end-p,
            "{\"t\":\"%s\",\"u\":\"%s\",\"b\":\"%s\",\"f\":%d}",
            title_esc, link_esc, body_esc, news_item_feed(i));
    }
    if (p < end) p += snprintf(p, end-p, "],");

    /* ---- installed marketplace integrations (registry + live values) ----
     * Sends each integration's manifest fields + latest_value / latest_subtitle
     * so a client Toon can mirror the registry without scanning a local
     * /mnt/data/integrations. New install on the master => next SSE frame
     * carries it => the client renders the new tile, no rebuild. */
    if (p < end) p += snprintf(p, end-p, "\"integrations\":[");
    for (int i = 0, ni = tile_slots_integration_count(); i < ni; i++) {
        const integration_meta_t * M = tile_slots_integration_at(i);
        if (!M) continue;
        char id[INTEG_ID_MAX], name[INTEG_NAME_MAX], svc[INTEG_SERVICE_MAX];
        char ttitle[INTEG_NAME_MAX], tcolor[16], ticon[24];
        char vfield[INTEG_FIELD_MAX], vunit[INTEG_UNIT_MAX];
        char sfield[INTEG_FIELD_MAX], sunit[INTEG_UNIT_MAX];
        char afield[INTEG_FIELD_MAX];
        char lval[INTEG_VALUE_MAX], lsub[INTEG_VALUE_MAX], lalrt[INTEG_VALUE_MAX];
        json_strcpy(id,     M->id,             sizeof id);
        json_strcpy(name,   M->name,           sizeof name);
        json_strcpy(svc,    M->service_id,     sizeof svc);
        json_strcpy(ttitle, M->tile_title,     sizeof ttitle);
        json_strcpy(tcolor, M->tile_color,     sizeof tcolor);
        json_strcpy(ticon,  M->tile_icon,      sizeof ticon);
        json_strcpy(vfield, M->value_field,    sizeof vfield);
        json_strcpy(vunit,  M->value_unit,     sizeof vunit);
        json_strcpy(sfield, M->subtitle_field, sizeof sfield);
        json_strcpy(sunit,  M->subtitle_unit,  sizeof sunit);
        json_strcpy(afield, M->alert_field,    sizeof afield);
        json_strcpy(lval,   (const char *)M->latest_value,    sizeof lval);
        json_strcpy(lsub,   (const char *)M->latest_subtitle, sizeof lsub);
        json_strcpy(lalrt,  (const char *)M->latest_alert,    sizeof lalrt);
        if (i && p < end) *p++ = ',';
        if (p < end) p += snprintf(p, end-p,
            "{\"id\":\"%s\",\"name\":\"%s\",\"svc\":\"%s\","
            "\"ttitle\":\"%s\",\"tcolor\":\"%s\",\"ticon\":\"%s\","
            "\"vfield\":\"%s\",\"vunit\":\"%s\","
            "\"sfield\":\"%s\",\"sunit\":\"%s\","
            "\"afield\":\"%s\","
            "\"lval\":\"%s\",\"lsub\":\"%s\",\"lalrt\":\"%s\",\"lts\":%ld}",
            id, name, svc, ttitle, tcolor, ticon,
            vfield, vunit, sfield, sunit, afield,
            lval, lsub, lalrt, M->latest_epoch);
    }
    if (p < end) p += snprintf(p, end-p, "],");

    /* ---- packages: delivery banner queue ----
     * The home + dim screens render the head of this queue as a banner.
     * Mirroring it makes the same notifications pop on every client Toon. */
    if (p < end) p += snprintf(p, end-p, "\"pkg_banners\":[");
    {
        int nb = packages_banner_count();
        packages_banner_t b;
        for (int i = 0; i < nb; i++) {
            if (!packages_banner_at(i, &b)) break;
            char key[100], title[80], msg[180], url[280];
            json_strcpy(key,   b.key,   sizeof key);
            json_strcpy(title, b.title, sizeof title);
            json_strcpy(msg,   b.msg,   sizeof msg);
            json_strcpy(url,   b.url,   sizeof url);
            if (i && p < end) *p++ = ',';
            if (p < end) p += snprintf(p, end-p,
                "{\"key\":\"%s\",\"title\":\"%s\",\"msg\":\"%s\",\"url\":\"%s\"}",
                key, title, msg, url);
        }
    }
    if (p < end) p += snprintf(p, end-p, "],");

    /* ---- Z-Wave controller device list (admin screen) ---- */
    if (p < end) p += snprintf(p, end-p, "\"zwave\":[");
    {
        int nz = zwave_dev_count();
        zwave_dev_t z;
        for (int i = 0; i < nz; i++) {
            if (!zwave_dev_at(i, &z)) break;
            char uuid[48], name[80], type[60];
            json_strcpy(uuid, z.uuid, sizeof uuid);
            {   /* FreeToon's name for it (hdrv_zwave does not know it); HTTP
                 * thread: the uncached lookup, not zwave_label() */
                char cn[64];
                json_strcpy(name, zwave_get_custom_name(z.uuid, z.node_id, cn, sizeof cn) && cn[0] ? cn : z.name, sizeof name);
            }
            json_strcpy(type, z.type, sizeof type);
            if (i && p < end) *p++ = ',';
            if (p < end) p += snprintf(p, end-p,
                "{\"uuid\":\"%s\",\"name\":\"%s\",\"type\":\"%s\","
                "\"node\":%d,\"sw\":%d,\"st\":%d}",
                uuid, name, type, z.node_id, z.is_switch, z.state);
        }
    }
    if (p < end) p += snprintf(p, end-p, "],");

    /* ---- domoticz devices (current on/level state). Only while Domoticz
     * is in use: the list survives switching Domoticz off at runtime, and the
     * remote page would keep showing those devices. */
    int dz_n = (settings.enable_domoticz || settings.client_mode) ? domoticz_state.count : 0;
    if (p < end) p += snprintf(p, end-p, "\"dz\":[");
    for (int i = 0; i < dz_n && i < DOMOTICZ_MAX_DEV; i++) {
        const domoticz_dev_t * d = &domoticz_state.dev[i];
        char name[40];
        json_strcpy(name, d->name, sizeof name);
        if (i && p < end) *p++ = ',';
        if (p < end) p += snprintf(p, end-p,
            "{\"idx\":%d,\"kind\":%d,\"name\":\"%s\",\"on\":%d,\"level\":%d}",
            d->idx, d->kind, name, d->on, d->level);
    }
    if (p < end) p += snprintf(p, end-p, "],\"dz_connected\":%d,",
        domoticz_state.connected);

    /* ---- HomeWizard Energy Sockets (#37), for client Toons */
    if (p < end) p += snprintf(p, end-p, "\"hws\":[");
    {
        int first = 1;
        for (int i = 0; i < HW_SOCKET_MAX; i++) {
            if (!settings.hw_socket_host[i][0]) continue;
            char name[48];
            json_strcpy(name, homewizard_socket_name(i), sizeof name);
            if (!first && p < end) *p++ = ',';
            first = 0;
            if (p < end) p += snprintf(p, end-p,
                "{\"i\":%d,\"n\":\"%s\",\"c\":%d,\"on\":%d,\"w\":%.0f}",
                i, name, hw_sockets[i].connected, hw_sockets[i].on, (double)hw_sockets[i].power_w);
        }
    }
    if (p < end) p += snprintf(p, end-p, "],");

    /* snprintf returns the length it *wanted*, so after a truncated write p
     * points past `end`. Then p[-1] and the returned length would both be out
     * of bounds (the SSE path memcpy'd n+1 bytes into a buffer of sz) —
     * report failure instead; callers skip the frame. */
    if (p >= end - 1) {
        fprintf(stderr, "[pwa] state JSON exceeded %zu bytes — frame dropped\n", sz);
        body[0] = 0;
        return -1;
    }
    /* Replace the trailing comma with a closing brace. */
    if (p > body + 1 && p[-1] == ',') p[-1] = '}';
    else *p++ = '}';
    *p = 0;
    return (int)(p - body);
}

static int handle_state(int fd) {
    char * body = malloc(65536); /* full state incl. lights/schedule/inbox/calendar/news/dz arrays */
    if (!body) return -1;
    int n = render_state_json(body, 65536);
    if (n < 0) { free(body); return send_status(fd, 500, "Server Error", "{\"err\":\"state too large\"}"); }
    char hdr[256];
    int hn = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %d\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n"
        "Access-Control-Allow-Origin: *\r\n\r\n", n);
    int rc = (sock_send_all(fd, hdr, hn) < 0) ? -1 : sock_send_all(fd, body, n);
    free(body);
    return rc;
}

/* Proxy /api/tile?z=Z&x=X&y=Y to OpenStreetMap, for a map on a web page: a
 * browser fetch direct to tile.openstreetmap.org gets blocked by cross-origin
 * / referrer-policy / OSM tile-usage rules. The Toon fetches the PNG tiles
 * itself (OSM is happy with a sane User-Agent) and serves them here. */
static int handle_tile_proxy(int fd, const char * query) {
    int z = -1, x = -1, y = -1;
    if (query) {
        const char * p;
        if ((p = strstr(query, "z=")))  z = atoi(p + 2);
        if ((p = strstr(query, "x=")))  x = atoi(p + 2);
        if ((p = strstr(query, "y=")))  y = atoi(p + 2);
    }
    if (z < 0 || z > 19 || x < 0 || y < 0)
        return send_status(fd, 400, "Bad Request", "{\"err\":\"need z/x/y\"}");

    /* Use curl: ships with the Toon firmware and has TLS already set up.
     * --tlsv1.2 because some Toon-firmware curls negotiate weaker defaults.
     * -A identifies us per OSM's tile-usage policy. */
    char cmd[400];
    char out[64];
    snprintf(out, sizeof out, "/tmp/_tile_%d_%d_%d.png", z, x, y);
    snprintf(cmd, sizeof cmd,
        "curl -fsSL -m 12 -A 'freetoon-master/1.0 (+https://github.com/ToonSoftwareCollective/freetoon-lvgl)' "
        "-o '%s' 'https://tile.openstreetmap.org/%d/%d/%d.png'",
        out, z, x, y);
    int rc = system(cmd);
    if (rc != 0)
        return send_status(fd, 502, "Bad Gateway", "{\"err\":\"osm fetch\"}");

    struct stat st;
    if (stat(out, &st) != 0)
        return send_status(fd, 502, "Bad Gateway", "{\"err\":\"no file\"}");
    FILE * f = fopen(out, "rb");
    if (!f) return send_status(fd, 502, "Bad Gateway", "{\"err\":\"fopen\"}");
    char hdr[256];
    int hn = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: %lld\r\n"
        "Cache-Control: public, max-age=86400\r\nConnection: close\r\n"
        "Access-Control-Allow-Origin: *\r\n\r\n",
        (long long)st.st_size);
    if (sock_send_all(fd, hdr, hn) < 0) { fclose(f); return -1; }
    char buf[4096]; size_t r;
    while ((r = fread(buf, 1, sizeof buf, f)) > 0)
        if (sock_send_all(fd, buf, r) < 0) { fclose(f); return -1; }
    fclose(f);
    unlink(out);  /* tmp tile — pwa_server doesn't keep a cache itself */
    return 0;
}

/* ==== #121 history without Eneco: /api/rrd from FreeToon's own store ====
 * On ReToon there is no hcb_rrd (nor lighttpd :10080): the web app and a
 * client Toon get the answer hcb_rrd would give, from the own store
 * (hist_rrd_answer, hist.h). On stock the same with read_own for imported
 * series; everything else still goes to hcb_rrd (handle_rrd_proxy).
 * Returns 1 when answered (*rc = the send result), 0 = not ours. */
#include "hist.h"
static int handle_rrd_own(int fd, const char * query, int * rc) {
    char * body = NULL;
    if (!hist_rrd_answer(query, &body)) return 0;
    size_t len = strlen(body);
    char hdr[256];
    int hn = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n"
        "Cache-Control: no-cache\r\nConnection: close\r\n"
        "Access-Control-Allow-Origin: *\r\n\r\n", len);
    *rc = 0;
    if (sock_send_all(fd, hdr, hn) < 0 || (len && sock_send_all(fd, body, len) < 0)) *rc = -1;
    free(body);
    return 1;
}
/* ==== end #121 history ==== */

/* Proxy /api/rrd?<qs> to local hcb_rrd's /hcb_rrd?<qs>. Lets a client Toon's
 * stats screen pull historical RRD archives — energy/water/gas/temps — without
 * needing localhost/raw sockets. The reply body (date-keyed JSON) is forwarded
 * unchanged so stats.c's existing parser works on both sides. */
static int handle_rrd_proxy(int fd, const char * query) {
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) return send_status(fd, 502, "Bad Gateway", "{\"err\":\"socket\"}");
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET; a.sin_port = htons(10080);
    a.sin_addr.s_addr = htonl(0x7f000001);
    if (connect(sock, (struct sockaddr *)&a, sizeof a) != 0) {
        close(sock);
        return send_status(fd, 502, "Bad Gateway", "{\"err\":\"hcb_rrd connect\"}");
    }
    char req[1024];
    int n = snprintf(req, sizeof req,
        "GET /hcb_rrd?%s HTTP/1.0\r\nHost: localhost\r\nConnection: close\r\n\r\n",
        query ? query : "");
    if (send(sock, req, n, MSG_NOSIGNAL) != n) { close(sock); return -1; }
    /* Per-request buffer: this handler runs on every connection thread, and a
     * shared static buffer let two parallel stats fetches corrupt each other
     * (strstr could then find the *other* request's header end beyond `total`
     * and body_len would wrap). */
    const size_t cap = 256 * 1024;
    char * buf = malloc(cap);
    if (!buf) { close(sock); return send_status(fd, 503, "Busy", "{\"err\":\"oom\"}"); }
    size_t total = 0;
    while (total < cap - 1) {
        ssize_t k = recv(sock, buf + total, cap - 1 - total, 0);
        if (k <= 0) break;
        total += (size_t)k;
    }
    close(sock);
    buf[total] = 0;
    const char * body = strstr(buf, "\r\n\r\n");
    body = body ? body + 4 : buf;
    size_t body_len = (body <= buf + total) ? total - (size_t)(body - buf) : 0;
    char hdr[256];
    int hn = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n"
        "Cache-Control: no-cache\r\nConnection: close\r\n"
        "Access-Control-Allow-Origin: *\r\n\r\n",
        body_len);
    int rc = 0;
    if (sock_send_all(fd, hdr, hn) < 0) rc = -1;
    else if (body_len) sock_send_all(fd, body, body_len);
    free(buf);
    return rc;
}

/* Serve the cached Buienradar radar GIF the weather thread writes to
 * /tmp/toonui_radar.gif. The web page's radar card fetches it every
 * 5 minutes while it is on show.
 * The weather thread only fetches the GIF while something shows it: a
 * request here counts (the moving map, for WEATHER_RADAR_WANT_WEB_S: until
 * the page's next look). What is on disk goes out at once — an old GIF too
 * (the page looks again soon); weather.c fetches a fresh one meanwhile. */
static int handle_radar_gif(int fd) {
    const char * path = WEATHER_RADAR_FILE;
    weather_radar_want(1, WEATHER_RADAR_WANT_WEB_S);
    struct stat st;
    if (stat(path, &st) != 0) return send_status(fd, 404, "Not Found", "no");
    FILE * f = fopen(path, "rb");
    if (!f) return send_status(fd, 404, "Not Found", "no");
    char hdr[256];
    int n = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 200 OK\r\nContent-Type: image/gif\r\nContent-Length: %lld\r\n"
        "Cache-Control: no-cache\r\nConnection: close\r\n"
        "Access-Control-Allow-Origin: *\r\n\r\n",
        (long long)st.st_size);
    if (sock_send_all(fd, hdr, n) < 0) { fclose(f); return -1; }
    char buf[4096]; size_t r;
    while ((r = fread(buf, 1, sizeof buf, f)) > 0)
        if (sock_send_all(fd, buf, r) < 0) { fclose(f); return -1; }
    fclose(f); return 0;
}

/* SSE stream — emits a `data: {…}` event whenever the JSON snapshot changes,
 * plus a `: keepalive\n\n` comment every ~10s so proxies don't drop the conn.
 * Loops until the client disconnects (sock_send_all returns -1). */
static int handle_state_stream(int fd) {
    const char * hdr =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/event-stream\r\n"
        "Cache-Control: no-cache\r\n"
        "Connection: keep-alive\r\n"
        "X-Accel-Buffering: no\r\n"
        "Access-Control-Allow-Origin: *\r\n\r\n";
    if (sock_send_all(fd, hdr, strlen(hdr)) < 0) return -1;
    /* Cap one-second send timeout so a dead peer surfaces fast. */
    struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    /* Dynamically allocate buffers to protect 256KB thread stack and prevent
     * buffer overflow (full state JSON routinely exceeds 4-16KB). */
    char * last = malloc(65536);
    char * body = malloc(65536);
    char * ev   = malloc(65800);
    if (!last || !body || !ev) {
        free(last); free(body); free(ev);
        return -1;
    }
    last[0] = '\0';
    int idle_ticks = 0;
    int ret = 0;

    /* Push the first frame immediately so the client doesn't sit on default values. */
    int n = render_state_json(body, 65536);
    if (n > 0) {
        int en = snprintf(ev, 65800, "data: %s\n\n", body);
        if (sock_send_all(fd, ev, en) < 0) {
            ret = -1;
            goto cleanup;
        }
        memcpy(last, body, (size_t)n + 1);
    }
    while (1) {
        usleep(1000 * 1000);   /* 1 Hz poll of shared state */
        n = render_state_json(body, 65536);
        if (n <= 0) continue;
        if (strcmp(body, last) != 0) {
            int en = snprintf(ev, 65800, "data: %s\n\n", body);
            if (sock_send_all(fd, ev, en) < 0) {
                ret = -1;
                break;
            }
            memcpy(last, body, (size_t)n + 1);
            idle_ticks = 0;
        } else if (++idle_ticks >= 10) {
            /* No state change for 10s — emit SSE comment line as a heartbeat. */
            if (sock_send_all(fd, ": ka\n\n", 6) < 0) {
                ret = -1;
                break;
            }
            idle_ticks = 0;
        }
    }
cleanup:
    free(last);
    free(body);
    free(ev);
    return ret;
}

/* Tiny extractor: find "key":<num> in flat JSON and return it as float.
 * Tolerates whitespace + optional quotes around the value. */
static int extract_float(const char * body, const char * key, float * out) {
    char needle[64];
    snprintf(needle, sizeof(needle), "\"%s\":", key);
    const char * p = strstr(body, needle);
    if (!p) return 0;
    p += strlen(needle);
    while (*p == ' ') p++;
    if (*p == '"') p++;
    char * end;
    float v = strtof(p, &end);
    if (end == p) return 0;
    *out = v; return 1;
}
static int extract_str(const char * body, const char * key,
                       char * out, size_t outsz) {
    char needle[64];
    snprintf(needle, sizeof(needle), "\"%s\":", key);
    const char * p = strstr(body, needle);
    if (!p) return 0;
    p += strlen(needle);
    while (*p == ' ') p++;
    if (*p != '"') return 0;
    p++;
    const char * e = strchr(p, '"');
    if (!e) return 0;
    size_t L = e - p; if (L > outsz - 1) L = outsz - 1;
    memcpy(out, p, L); out[L] = 0;
    /* Strip control chars (a non-browser client could send raw newlines etc.)
     * so PWA-supplied values can't corrupt the cfg or inject into shell-outs.
     * Mirrors settings_sanitize_str on the LVGL side. */
    char * w = out;
    for (char * r = out; *r; r++) if ((unsigned char)*r >= 0x20) *w++ = *r;
    *w = 0;
    return 1;
}

static int handle_setpoint(int fd, const char * body) {
    float v;
    if (!extract_float(body, "value", &v)) {
        return send_status(fd, 400, "Bad Request",
            "{\"err\":\"need {\\\"value\\\":18.50}\"}");
    }
    thermostat_set_setpoint(v);
    return send_status(fd, 200, "OK", "{\"ok\":1}");
}

/* -------- ventilation vremote command bridge ---------------------------
 * The web page and scripts POST {"cmd":"low|medium|high|auto|timer1|timer2|timer3"}
 * to /api/vent and the master forwards it to the local Itho via the existing
 * vent_send_vremote() (which can reach the Itho on the master's LAN). */
static int handle_vent_post(int fd, const char * body) {
    /* Two shapes: {"speed":N} (0..255 PWM, the slider) OR
     * {"cmd":"low|high|auto|timerN"} (legacy preset buttons). */
    float spd;
    if (extract_float(body, "speed", &spd)) {
        vent_set_speed_async((int)spd);
        return send_status(fd, 200, "OK", "{\"ok\":1}");
    }
    char cmd[24] = {0};
    extract_str(body, "cmd", cmd, sizeof cmd);
    if (!cmd[0])
        return send_status(fd, 400, "Bad Request",
            "{\"err\":\"need {\\\"speed\\\":N} or {\\\"cmd\\\":\\\"low|high|auto|timerN\\\"}\"}");
    vent_send_vremote_async(cmd);
    return send_status(fd, 200, "OK", "{\"ok\":1}");
}

/* -------- marketplace install / uninstall (plug-and-play bridge) --------
 * POST /api/install {"id":"<integration-id>"}   → run the install helper
 * POST /api/uninstall {"id":"<integration-id>"} → run helper with "remove"
 *
 * Lets a web client install apps without shell access. The
 * helper is the same `/mnt/data/integrations-install.sh` the Marketplace
 * screen on the Toon's own panel uses; we just give it an HTTP wrapper.
 * Both forks are detached so the request returns immediately — the next
 * SSE frame after install carries the new entry in `"integrations":[…]`
 * and the clients show the new tile. */
/* Install / remove a marketplace app for the web Marketplace, then do what the Toon's own
 * Marketplace screen does afterwards (screen_marketplace.c install_thread / uninstall_thread):
 * rescan the installed apps, so a new app's tile posts are taken in at once (before, they were
 * dropped until the next FreeToon start), unbind a removed app's tiles, and update the app-update
 * banner. The helper runs in this worker thread, not in the request. */
typedef struct { char id[64]; int uninstall; } install_job_t;

static void * install_job_thread(void * arg) {
    install_job_t * job = arg;
    char cmd[256];
    snprintf(cmd, sizeof cmd,
        "/mnt/data/integrations-install.sh %s %s >> /var/volatile/tmp/integ-install.log 2>&1",
        job->uninstall ? "remove" : "install", job->id);
    int rc = system(cmd);
    if (job->uninstall && rc == 0) {
        for (int s = 0; s < TILE_SLOT_COUNT; s++) {
            const char * b = tile_slots_binding_raw(s);
            if (b && (strcmp(b, job->id) == 0 || (strncmp(b, "local:", 6) == 0 && strcmp(b + 6, job->id) == 0)))
                tile_slots_bind(s, "");
            tile_slots_rot_set(s, job->id, 0);      /* and out of any rotating list */
        }
    }
    tile_slots_init();
    app_updates_recompute();
    fprintf(stderr, "[pwa] %s '%s' done (rc=%d), apps rescanned\n",
            job->uninstall ? "remove" : "install", job->id, rc);
    free(job);
    return NULL;
}

static int handle_install_post(int fd, const char * body, int uninstall) {
    char id[64] = {0};
    extract_str(body, "id", id, sizeof id);
    if (!id[0])
        return send_status(fd, 400, "Bad Request",
            "{\"err\":\"need {\\\"id\\\":\\\"<integration-id>\\\"}\"}");
    /* id sanity check — alnum + '-_/' only, prevents shell injection into
     * the system() call below. */
    for (const char * c = id; *c; c++) {
        if (!(isalnum((unsigned char)*c) || *c == '-' || *c == '_' || *c == '.')) {
            return send_status(fd, 400, "Bad Request",
                "{\"err\":\"id has illegal char\"}");
        }
    }
    install_job_t * job = malloc(sizeof *job);
    if (!job) return send_status(fd, 500, "Internal Server Error", "{\"err\":\"oom\"}");
    snprintf(job->id, sizeof job->id, "%s", id);
    job->uninstall = uninstall;
    pthread_t th;
    if (pthread_create(&th, NULL, install_job_thread, job) != 0) {
        free(job);
        return send_status(fd, 500, "Internal Server Error", "{\"err\":\"thread\"}");
    }
    pthread_detach(th);
    /* async: the registry (and so the SSE frames) changes when the helper is done */
    return send_status(fd, 202, "Accepted", "{\"ok\":1,\"async\":1}");
}

/* -------- weekly schedule (Comfort/Home/Sleep/Away) -------------------- */
/* GET → array of {state, start_day, start_hour, start_min, end_day, end_hour,
 *                 end_min}; POST replaces the whole list atomically. The LVGL
 * schedule screen and this endpoint share schedule_entries[] — both keep the
 * thermostat's copy (hcb_config, or thermostat.json on ReToon) in sync via
 * schedule_load/schedule_save. */
static int handle_schedule_get(int fd) {
    if (schedule_load() != 0)
        return send_status(fd, 502, "Bad Gateway", "{\"err\":\"load\"}");
    char body[8192];
    int off = snprintf(body, sizeof(body), "{\"entries\":[");
    for (int i = 0; i < schedule_count; i++) {
        const schedule_entry_t * e = &schedule_entries[i];
        off += snprintf(body + off, sizeof(body) - off,
            "%s{\"state\":%d,\"start_day\":%d,\"start_hour\":%d,\"start_min\":%d,"
            "\"end_day\":%d,\"end_hour\":%d,\"end_min\":%d}",
            i ? "," : "",
            e->target_state, e->start_day, e->start_hour, e->start_min,
            e->end_day, e->end_hour, e->end_min);
    }
    off += snprintf(body + off, sizeof(body) - off, "]}");
    char hdr[128];
    int hn = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
        "Content-Length: %d\r\nConnection: close\r\n"
        "Access-Control-Allow-Origin: *\r\n\r\n", off);
    if (sock_send_all(fd, hdr, hn) < 0) return -1;
    return sock_send_all(fd, body, off);
}

/* Parse one entry from a JSON object substring starting at `*p`. Advances
 * `*p` past the matching '}'. Returns 1 on success, 0 at end-of-list. */
static int sched_parse_entry(const char ** p, schedule_entry_t * e) {
    const char * q = strchr(*p, '{');
    if (!q) return 0;
    memset(e, 0, sizeof(*e));
    /* Each int field is "key":NN — small JSON, lookup-by-needle is fine. */
    struct { const char * key; int * out; } fields[] = {
        {"\"state\":",      &e->target_state},
        {"\"start_day\":",  &e->start_day},
        {"\"start_hour\":", &e->start_hour},
        {"\"start_min\":",  &e->start_min},
        {"\"end_day\":",    &e->end_day},
        {"\"end_hour\":",   &e->end_hour},
        {"\"end_min\":",    &e->end_min},
    };
    const char * end = strchr(q, '}');
    if (!end) return 0;
    for (size_t i = 0; i < sizeof(fields)/sizeof(fields[0]); i++) {
        const char * k = strstr(q, fields[i].key);
        if (!k || k > end) return 0;
        *fields[i].out = atoi(k + strlen(fields[i].key));
    }
    *p = end + 1;
    return 1;
}

static int handle_schedule_post(int fd, const char * body) {
    const char * arr = strstr(body, "\"entries\"");
    if (!arr) return send_status(fd, 400, "Bad Request",
        "{\"err\":\"need {\\\"entries\\\":[...]}\"}");
    const char * p = strchr(arr, '[');
    if (!p) return send_status(fd, 400, "Bad Request", "no [");
    p++;
    /* Parsed aside first, then taken over in one go (schedule_set_all): the
     * LVGL schedule screen may be open and redraws from schedule_entries
     * when they change (#125); a request without entries leaves the
     * program as it was. */
    schedule_entry_t tmp[SCHEDULE_MAX];
    int n = 0;
    while (n < SCHEDULE_MAX) {
        const char * cb = strchr(p, '{');
        const char * eb = strchr(p, ']');
        if (!cb || (eb && cb > eb)) break;
        if (!sched_parse_entry(&p, &tmp[n])) break;
        n++;
    }
    if (n == 0) return send_status(fd, 400, "Bad Request", "{\"err\":\"no entries\"}");
    schedule_set_all(tmp, n);
    if (schedule_save() != 0)
        return send_status(fd, 502, "Bad Gateway", "{\"err\":\"save\"}");
    char ok[64];
    snprintf(ok, sizeof(ok), "{\"ok\":1,\"count\":%d}", schedule_count);
    return send_status(fd, 200, "OK", ok);
}

/* POST /api/heating: the heating settings a client Toon may change on this
 * master (its own settings window does the same through BoxTalk):
 *   {"offset":-1.0}                        room temperature correction, -6..6
 *   {"preheat":0|1}                        pre-heating (voorverwarmen)
 *   {"ch_type":3|0,"ch_max":n,"ch_rate":n} Verwarmingsinstallatie
 * The values come back to the clients in the state frames. */
static int handle_heating(int fd, const char * body) {
    if (settings.client_mode)
        return send_status(fd, 409, "Conflict", "{\"err\":\"this Toon is a client\"}");
    float v, t, m, r;
    int done = 0, rc = 0;
    if (extract_float(body, "offset", &v)) {
        if (v < -6.0f || v > 6.0f)
            return send_status(fd, 400, "Bad Request", "{\"err\":\"offset must be -6..6\"}");
        rc |= thermostat_set_temp_offset(v); done = 1;
    }
    if (extract_float(body, "preheat", &v)) {
        rc |= thermostat_set_preheating(v != 0.0f); done = 1;
    }
    if (extract_float(body, "ch_type", &t)) {
        int type = (int)t;
        if (type != CH_INST_STANDARD && type != CH_INST_MANUAL)
            return send_status(fd, 400, "Bad Request", "{\"err\":\"ch_type must be 3 or 0\"}");
        if (!extract_float(body, "ch_max", &m))  m = 90.0f;
        if (!extract_float(body, "ch_rate", &r)) r = 3.0f;
        rc |= thermostat_set_ch_settings(type, (int)(m + 0.5f), (int)(r + 0.5f)); done = 1;
    }
    if (!done)
        return send_status(fd, 400, "Bad Request", "{\"err\":\"need offset, preheat or ch_type\"}");
    if (rc)
        return send_status(fd, 502, "Bad Gateway", "{\"err\":\"the thermostat did not take it\"}");
    return send_status(fd, 200, "OK", "{\"ok\":1}");
}

/* ReToon's thermostat switch: {"on":1} = "hvac heat", {"on":0} = "hvac off"
 * (retoon_bridge.h). Only on ReToon and not in client mode (the master
 * decides; its own page switches it). */
static int handle_hvac(int fd, const char * body) {
    if (!rt_hvac_ui_active())
        return send_status(fd, 409, "Conflict", "{\"err\":\"not the thermostat of a Toon on ReToon\"}");
    float v;
    if (!extract_float(body, "on", &v))
        return send_status(fd, 400, "Bad Request", "{\"err\":\"need {\\\"on\\\":0|1}\"}");
    if (retoon_set_hvac(v != 0.0f) != 0)
        return send_status(fd, 503, "Service Unavailable", "{\"err\":\"command queue full\"}");
    return send_status(fd, 200, "OK", "{\"ok\":1}");
}

static int handle_program(int fd, const char * body) {
    float v;
    /* {"resume":1}: back to the weekly program (the home tile's "Programma"). */
    if (extract_float(body, "resume", &v) && v != 0.0f) {
        thermostat_resume_schedule();
        return send_status(fd, 200, "OK", "{\"ok\":1}");
    }
    /* {"hold":0-3}: hold that preset until changed (a client's Holiday). */
    if (extract_float(body, "hold", &v)) {
        int s = (int)v;
        if (s < 0 || s > 3)
            return send_status(fd, 400, "Bad Request", "{\"err\":\"hold must be 0-3\"}");
        if (thermostat_hold_preset(s) != 0)
            return send_status(fd, 502, "Bad Gateway", "{\"err\":\"thermostat did not answer\"}");
        return send_status(fd, 200, "OK", "{\"ok\":1}");
    }
    /* {"preset":0-3}: a preset button, with the home tile's semantics — while
     * the program runs it switches until the next program point, in manual
     * mode it sets the preset's temperature and stays manual. */
    if (extract_float(body, "preset", &v)) {
        int s = (int)v;
        if (s < 0 || s > 3)
            return send_status(fd, 400, "Bad Request", "{\"err\":\"preset must be 0-3\"}");
        int ps = toon_state.program_state;
        int on_program = (ps == 1 || ps == 2 || ps == 3 || ps == 8) ||
                         (boxtalk_temp_override_origin() >= 0);
        if (!on_program || ps == 0) thermostat_set_manual_preset(s);
        else                        thermostat_set_program(s);
        return send_status(fd, 200, "OK", "{\"ok\":1}");
    }
    if (!extract_float(body, "state", &v)) {
        return send_status(fd, 400, "Bad Request",
            "{\"err\":\"need {\\\"state\\\":0-3 or -1}\"}");
    }
    int s = (int)v;
    if (s < 0) thermostat_set_manual();
    else       thermostat_set_program(s);
    return send_status(fd, 200, "OK", "{\"ok\":1}");
}

/* ==== Client-mode API (#121 step 9) =====================================
 * What a client Toon used to do on its master's Eneco software (the preset
 * temperatures on its happ_thermstat at :10080) or could not do at all
 * (delete one of the master's messages: it went to the client's own store
 * and the message came back), so client mode also works with a master on
 * ReToon. The weekly program already has /api/schedule. A Toon that is
 * itself a client answers 409: it has no thermostat of its own. */

/* GET /api/presets -> {"presets":[c0,c1,c2,c3]}: Comfort / Home / Sleep /
 * Away in centi-degrees, -1 where the thermostat gave none. */
static int handle_presets_get(int fd) {
    if (settings.client_mode)
        return send_status(fd, 409, "Conflict", "{\"err\":\"this Toon is a client\"}");
    int c[4];
    for (int i = 0; i < 4; i++) c[i] = boxtalk_get_state_value(i);   /* happ_thermstat or ReToon */
    char b[96];
    snprintf(b, sizeof b, "{\"presets\":[%d,%d,%d,%d]}", c[0], c[1], c[2], c[3]);
    return send_status(fd, 200, "OK", b);
}

/* POST /api/presets {"state":0-3,"centi":500-3000}: one preset temperature. */
static int handle_presets_post(int fd, const char * body) {
    if (settings.client_mode)
        return send_status(fd, 409, "Conflict", "{\"err\":\"this Toon is a client\"}");
    float st, ce;
    if (!extract_float(body, "state", &st) || !extract_float(body, "centi", &ce))
        return send_status(fd, 400, "Bad Request", "{\"err\":\"need state and centi\"}");
    int s = (int)st, c = (int)(ce + 0.5f);
    if (s < 0 || s > 3 || c < 500 || c > 3000)
        return send_status(fd, 400, "Bad Request", "{\"err\":\"state 0-3, centi 500-3000\"}");
    if (thermostat_set_state_value(s, c) != 0)
        return send_status(fd, 502, "Bad Gateway", "{\"err\":\"the thermostat did not take it\"}");
    return send_status(fd, 200, "OK", "{\"ok\":1}");
}

/* POST /api/inbox/delete {"uuid":".."}: delete one of this Toon's messages
 * for a client whose Inbox shows them. Only a message in this Toon's own
 * list, with its own type and subType (nothing from the request goes into
 * the store's request but a uuid that matched). The store's new list
 * reaches the clients in the next state frame. */
static int handle_inbox_delete(int fd, const char * body) {
    if (settings.client_mode)
        return send_status(fd, 409, "Conflict", "{\"err\":\"this Toon is a client\"}");
    char uuid[INBOX_UUID_LEN] = "", type[INBOX_TYPE_LEN] = "", sub[INBOX_TYPE_LEN] = "";
    extract_str(body, "uuid", uuid, sizeof uuid);
    if (!uuid[0])
        return send_status(fd, 400, "Bad Request", "{\"err\":\"need uuid\"}");
    int found = 0;
    for (int i = 0; i < inbox_count && i < INBOX_MAX; i++) {
        if (strcmp(inbox_msgs[i].uuid, uuid)) continue;
        found = 1;
        snprintf(type, sizeof type, "%s", inbox_msgs[i].type);
        snprintf(sub, sizeof sub, "%s", inbox_msgs[i].sub_type);
        break;
    }
    if (!found)
        return send_status(fd, 404, "Not Found", "{\"err\":\"no such message\"}");
    if (msgstore_delete(type, sub, uuid) != 0)
        return send_status(fd, 502, "Bad Gateway", "{\"err\":\"the message store did not take it\"}");
    return send_status(fd, 200, "OK", "{\"ok\":1}");
}
/* GET /api/plugs -> {"plugs":[{"logger","q","dev","name","hw","w","hp"}]}:
 * this Toon's smart plugs as its own Stats screen lists them (Z-Wave plugs
 * and HomeWizard sockets with a history logger), with live watts. A client's
 * Stats screen shows the master's plugs; it used to read them from the
 * master's hdrv_zwave on :80 / :10080, which a master on ReToon has not. */
static int handle_plugs_get(int fd) {
    if (settings.client_mode)
        return send_status(fd, 409, "Conflict", "{\"err\":\"this Toon is a client\"}");
    plug_t pl[PLUG_MAX];
    int n = plugs_scan(pl, PLUG_MAX);
    char b[PLUG_MAX * 520 + 32];
    size_t o = (size_t)snprintf(b, sizeof b, "{\"plugs\":[");
    for (int i = 0; i < n && o < sizeof b; i++) {
        char lg[140], q[200], dev[100], name[90];
        json_strcpy(lg, pl[i].logger, sizeof lg);
        json_strcpy(q, pl[i].logger_q, sizeof q);
        json_strcpy(dev, pl[i].dev_uuid, sizeof dev);
        json_strcpy(name, pl[i].name, sizeof name);
        o += (size_t)snprintf(b + o, sizeof b - o,
            "%s{\"logger\":\"%s\",\"q\":\"%s\",\"dev\":\"%s\",\"name\":\"%s\",\"hw\":%d,\"w\":%.1f,\"hp\":%d}",
            i ? "," : "", lg, q, dev, name, pl[i].hw_slot,
            pl[i].have_power ? (double)pl[i].power_w : 0.0, pl[i].have_power);
    }
    if (o < sizeof b) snprintf(b + o, sizeof b - o, "]}");
    return send_status(fd, 200, "OK", b);
}
/* ==== end of the client-mode API ======================================== */

/* -------------------------------------------------------------------- */
/* Carrier-agnostic delivery tracker. State lives in /mnt/data/packages.json
 * (JSON array of {id,label,eta,url,place,status,actual_place,added_at,
 * received_at}). pwa_server is the sole writer; the whole file must fit the
 * ~16 KB buffers below (an add that would not fit is refused). PWA + HA
 * webhook both POST here. Concurrency: a single coarse mutex around the
 * file, fine for handful-per-day write rate. */
#define PACKAGES_PATH "/mnt/data/packages.json"
static pthread_mutex_t g_pkg_mtx = PTHREAD_MUTEX_INITIALIZER;

static int pkg_read_all(char * out, size_t outsz) {
    FILE * f = fopen(PACKAGES_PATH, "r");
    if (!f) { snprintf(out, outsz, "[]"); return 0; }
    size_t n = fread(out, 1, outsz - 1, f);
    out[n] = 0;
    fclose(f);
    if (n == 0) snprintf(out, outsz, "[]");
    return 0;
}

static int pkg_write_all(const char * data) {
    char tmp[64];
    snprintf(tmp, sizeof(tmp), PACKAGES_PATH ".new");
    FILE * f = fopen(tmp, "w");
    if (!f) return -1;
    size_t n = strlen(data);
    int ok = fwrite(data, 1, n, f) == n;
    fclose(f);
    if (!ok) { unlink(tmp); return -1; }
    return rename(tmp, PACKAGES_PATH);
}

static int handle_packages_get(int fd) {
    char body[16384];
    pthread_mutex_lock(&g_pkg_mtx);
    pkg_read_all(body, sizeof(body));
    pthread_mutex_unlock(&g_pkg_mtx);
    char hdr[256];
    int hn = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n"
        "Access-Control-Allow-Origin: *\r\n\r\n", strlen(body));
    if (sock_send_all(fd, hdr, hn) < 0) return -1;
    return sock_send_all(fd, body, strlen(body));
}

/* Notify on package state change — a Toon notification (notify_show), no HA.
 * subType is keyed per package (the merchant) so a later delete could clear it. */
static void notify_pkg_state_change(const char * merchant, const char * label,
                                    const char * old_status, const char * new_status,
                                    const char * eta) {
    /* the status key ("shipped") in the UI language; an unknown one as sent */
    const char * st = !strcmp(new_status, "pending")   ? tr("in afwachting", "pending")
                    : !strcmp(new_status, "ordered")   ? tr("besteld", "ordered")
                    : !strcmp(new_status, "shipped")   ? tr("verzonden", "shipped")
                    : !strcmp(new_status, "delivered") ? tr("bezorgd", "delivered")
                    : !strcmp(new_status, "received")  ? tr("ontvangen", "received")
                    : new_status;
    char text[256];
    snprintf(text, sizeof text, tr("%s: %s — %s (verwacht %s)", "%s: %s — %s (expected %s)"),
             merchant, st, label, eta);
    notify_show("package", merchant, text);
    fprintf(stderr, "[pkg] notify (Toon): %s '%s' %s->%s\n",
            merchant, label, old_status, new_status);
}

/* Add the POSTed JSON object (a single object) to the list: generates id +
 * added_at, defaults status="pending". With merchant + order_id it first looks
 * for that order and updates it instead (status only moves forward). */
static int handle_packages_post(int fd, const char * body) {
    char label[128] = "", eta[16] = "", url[256] = "", place[64] = "",
         source[16] = "manual",
         tracking[64] = "", postal[16] = "",
         merchant[32] = "", order_id[32] = "",
         status[16] = "pending";
    extract_str(body, "label",       label,    sizeof(label));
    extract_str(body, "eta",         eta,      sizeof(eta));
    extract_str(body, "url",         url,      sizeof(url));
    extract_str(body, "place",       place,    sizeof(place));
    extract_str(body, "source",      source,   sizeof(source));
    extract_str(body, "tracking",    tracking, sizeof(tracking));
    extract_str(body, "postal_code", postal,   sizeof(postal));
    extract_str(body, "merchant",    merchant, sizeof(merchant));
    extract_str(body, "order_id",    order_id, sizeof(order_id));
    extract_str(body, "status",      status,   sizeof(status));
    if (!label[0]) return send_status(fd, 400, "Bad Request",
        "{\"err\":\"label required\"}");
    /* default eta = today */
    if (!eta[0]) {
        time_t now = time(NULL);
        struct tm tm; localtime_r(&now, &tm);
        strftime(eta, sizeof(eta), "%Y-%m-%d", &tm);
    }
    char ts[24]; time_t now = time(NULL);
    strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%S", localtime(&now));
    /* id needs sub-second resolution so rapid-fire adds don't collide
     * (the earlier seconds-only id duplicated when the email poller
     * dropped a batch). Use ms since epoch from gettimeofday. */
    struct timeval tv; gettimeofday(&tv, NULL);
    char id[32];
    snprintf(id, sizeof(id), "%lld%03d",
             (long long)tv.tv_sec, (int)(tv.tv_usec / 1000));

    /* If the caller supplied a (merchant + order_id) tuple, try upsert
     * first — finds an existing entry with the same pair and rebuilds it
     * (preserving id + added_at). On state advancement we fire HA notify.
     * If no match (or no merchant+order_id provided), fall through to
     * the append-as-new path below. */
    pthread_mutex_lock(&g_pkg_mtx);
    char cur[16384]; pkg_read_all(cur, sizeof(cur));

    if (merchant[0] && order_id[0]) {
        /* Scan objects for matching merchant+order_id. */
        const char * scan = cur;
        char target_m[64], target_o[64];
        snprintf(target_m, sizeof(target_m), "\"merchant\":\"%s\"", merchant);
        snprintf(target_o, sizeof(target_o), "\"order_id\":\"%s\"", order_id);
        while ((scan = strchr(scan, '{'))) {
            const char * obj_end = strchr(scan, '}');
            if (!obj_end) break;
            size_t L = (size_t)(obj_end - scan + 1);
            if (L < sizeof(cur) && memmem(scan, L, target_m, strlen(target_m))
                                && memmem(scan, L, target_o, strlen(target_o))) {
                /* HIT — extract the existing entry's preserved fields and
                 * its current status, then rebuild with new status/eta. */
                char obj[1024]; if (L >= sizeof(obj)) L = sizeof(obj) - 1;
                memcpy(obj, scan, L); obj[L] = 0;
                char xid[32]="", xadded[24]="", xplace[64]="", xactual[64]="",
                     xreceived[24]="", xstatus[16]="", xurl[256]="", xtrk[64]="",
                     xpostal[16]="";
                extract_str(obj, "id",         xid,      sizeof(xid));
                extract_str(obj, "added_at",   xadded,   sizeof(xadded));
                extract_str(obj, "place",      xplace,   sizeof(xplace));
                extract_str(obj, "actual_place", xactual,sizeof(xactual));
                extract_str(obj, "received_at",xreceived,sizeof(xreceived));
                extract_str(obj, "status",     xstatus,  sizeof(xstatus));
                extract_str(obj, "url",        xurl,     sizeof(xurl));
                extract_str(obj, "tracking",   xtrk,     sizeof(xtrk));
                extract_str(obj, "postal_code",xpostal,  sizeof(xpostal));
                /* Don't downgrade status (delivered > shipped > ordered > pending) */
                int rank_old = !strcmp(xstatus,"delivered")?4:
                               !strcmp(xstatus,"shipped")?3:
                               !strcmp(xstatus,"ordered")?2:
                               !strcmp(xstatus,"received")?5:1;
                int rank_new = !strcmp(status,"delivered")?4:
                               !strcmp(status,"shipped")?3:
                               !strcmp(status,"ordered")?2:
                               !strcmp(status,"received")?5:1;
                const char * eff_status = (rank_new > rank_old) ? status : xstatus;
                /* Keep first-seen added_at + existing place/url/etc if caller didn't override */
                if (!place[0])  strcpy(place,  xplace);
                if (!url[0])    strcpy(url,    xurl);
                if (!tracking[0]) strcpy(tracking, xtrk);
                if (!postal[0]) strcpy(postal, xpostal);
                if (!xadded[0]) strcpy(xadded, ts);

                char rebuilt[1024];
                snprintf(rebuilt, sizeof(rebuilt),
                    "{\"id\":\"%s\",\"label\":\"%s\",\"eta\":\"%s\",\"url\":\"%s\","
                    "\"place\":\"%s\",\"actual_place\":\"%s\",\"source\":\"%s\","
                    "\"tracking\":\"%s\",\"postal_code\":\"%s\","
                    "\"merchant\":\"%s\",\"order_id\":\"%s\","
                    "\"status\":\"%s\",\"added_at\":\"%s\",\"received_at\":\"%s\"}",
                    xid, label, eta, url, place, xactual, source,
                    tracking, postal, merchant, order_id,
                    eff_status, xadded, xreceived);
                char merged[17000];
                size_t pre = (size_t)(scan - cur);
                size_t post_len = strlen(obj_end + 1);
                size_t rb_len = strlen(rebuilt);
                if (pre + rb_len + post_len >= sizeof(merged)) {
                    /* Would overflow the stack buffer — refuse, keep the file. */
                    pthread_mutex_unlock(&g_pkg_mtx);
                    return send_status(fd, 413, "Payload Too Large", "{\"err\":\"packages store full\"}");
                }
                memcpy(merged, cur, pre);
                memcpy(merged + pre, rebuilt, rb_len);
                memcpy(merged + pre + rb_len, obj_end + 1, post_len);
                merged[pre + rb_len + post_len] = 0;
                pkg_write_all(merged);
                pthread_mutex_unlock(&g_pkg_mtx);
                /* Fire notify only on actual state advancement */
                if (rank_new > rank_old && strcmp(xstatus, status) != 0) {
                    notify_pkg_state_change(merchant, label, xstatus, status, eta);
                }
                return send_status(fd, 200, "OK", "{\"ok\":1,\"upsert\":\"updated\"}");
            }
            scan = obj_end + 1;
        }
    }

    /* No match — append as new */
    char merged[17000];
    char entry[1024];
    snprintf(entry, sizeof(entry),
        "{\"id\":\"%s\",\"label\":\"%s\",\"eta\":\"%s\",\"url\":\"%s\","
        "\"place\":\"%s\",\"actual_place\":\"\",\"source\":\"%s\","
        "\"tracking\":\"%s\",\"postal_code\":\"%s\","
        "\"merchant\":\"%s\",\"order_id\":\"%s\","
        "\"status\":\"%s\",\"added_at\":\"%s\",\"received_at\":\"\"}",
        id, label, eta, url, place, source, tracking, postal,
        merchant, order_id, status, ts);
    size_t L = strlen(cur);
    while (L > 0 && (cur[L-1] == '\n' || cur[L-1] == ' ')) L--;
    int mn;
    if (L < 2 || cur[L-1] != ']')      mn = snprintf(merged, sizeof(merged), "[%s]", entry);
    else if (L == 2)                   mn = snprintf(merged, sizeof(merged), "[%s]", entry);
    else {
        cur[L-1] = 0;
        mn = snprintf(merged, sizeof(merged), "%s,%s]", cur, entry);
    }
    if (mn < 0 || (size_t)mn >= sizeof(merged)) {
        /* Truncated JSON would be unparseable, and the next append would then
         * replace the whole file with [entry] — refuse instead. */
        pthread_mutex_unlock(&g_pkg_mtx);
        return send_status(fd, 413, "Payload Too Large", "{\"err\":\"packages store full\"}");
    }
    pkg_write_all(merged);
    pthread_mutex_unlock(&g_pkg_mtx);
    if (merchant[0] && !strcmp(status, "ordered")) {
        /* First time we hear of an order — fire a notify too */
        notify_pkg_state_change(merchant, label, "(new)", status, eta);
    }
    return send_status(fd, 200, "OK", "{\"ok\":1,\"upsert\":\"created\"}");
}

/* Surgical edit: find the {…} object whose "id":"<id>" matches, then
 * either delete it (DELETE) or rewrite its status to received (PATCH-ish).
 * We do this with string ops instead of a real JSON parser to avoid
 * pulling in a JSON dep on Toon. The objects we write are flat so this
 * is safe — no nested braces. */
static const char * find_obj_by_id(const char * json, const char * id) {
    char needle[64];
    snprintf(needle, sizeof(needle), "\"id\":\"%s\"", id);
    return strstr(json, needle);
}

static int handle_packages_delete(int fd, const char * id) {
    pthread_mutex_lock(&g_pkg_mtx);
    char cur[16384]; pkg_read_all(cur, sizeof(cur));
    const char * needle = find_obj_by_id(cur, id);
    if (!needle) {
        pthread_mutex_unlock(&g_pkg_mtx);
        return send_status(fd, 404, "Not Found", "{\"err\":\"id not found\"}");
    }
    /* Walk back to the opening '{' */
    const char * start = needle;
    while (start > cur && *start != '{') start--;
    /* Walk forward to the closing '}' */
    const char * end = needle;
    while (*end && *end != '}') end++;
    if (!*end) {
        pthread_mutex_unlock(&g_pkg_mtx);
        return send_status(fd, 500, "Server Error", "{\"err\":\"parse fail\"}");
    }
    end++;
    /* Eat a trailing or preceding comma so we don't leave [,] or [..,,..]. */
    if (*end == ',') end++;
    else if (start > cur && *(start - 1) == ',') start--;

    char out[16384];
    size_t pre = (size_t)(start - cur);
    size_t post_len = strlen(end);
    if (pre + post_len + 1 > sizeof(out)) {
        pthread_mutex_unlock(&g_pkg_mtx);
        return send_status(fd, 500, "Server Error", "{\"err\":\"too large\"}");
    }
    memcpy(out, cur, pre);
    memcpy(out + pre, end, post_len);
    out[pre + post_len] = 0;
    pkg_write_all(out);
    pthread_mutex_unlock(&g_pkg_mtx);
    return send_status(fd, 200, "OK", "{\"ok\":1}");
}

/* POST /api/packages/<id>/receive  body: {"actual_place":"keuken"} */
static int handle_packages_receive(int fd, const char * id, const char * body) {
    char place[64] = "";
    extract_str(body, "actual_place", place, sizeof(place));

    pthread_mutex_lock(&g_pkg_mtx);
    char cur[16384]; pkg_read_all(cur, sizeof(cur));
    char * needle = (char *)find_obj_by_id(cur, id);
    if (!needle) {
        pthread_mutex_unlock(&g_pkg_mtx);
        return send_status(fd, 404, "Not Found", "{\"err\":\"id not found\"}");
    }
    char * start = needle;
    while (start > cur && *start != '{') start--;
    char * end = needle;
    while (*end && *end != '}') end++;
    if (!*end) {
        pthread_mutex_unlock(&g_pkg_mtx);
        return send_status(fd, 500, "Server Error", "{\"err\":\"parse fail\"}");
    }
    /* Pull existing label/eta/url/place out of the matched object so we
     * can rebuild it with status=received + the new actual_place + a
     * received_at timestamp. Bounded by '{' .. '}'. */
    char obj[1024];
    size_t L = (size_t)(end - start + 1);
    if (L >= sizeof(obj)) L = sizeof(obj) - 1;
    memcpy(obj, start, L); obj[L] = 0;
    char xid[32] = "", xlabel[128] = "", xeta[16] = "", xurl[256] = "",
         xplace[64] = "", xsource[16] = "", xadded[24] = "",
         xtracking[64] = "", xpostal[16] = "";
    extract_str(obj, "id",          xid,      sizeof(xid));
    extract_str(obj, "label",       xlabel,   sizeof(xlabel));
    extract_str(obj, "eta",         xeta,     sizeof(xeta));
    extract_str(obj, "url",         xurl,     sizeof(xurl));
    extract_str(obj, "place",       xplace,   sizeof(xplace));
    extract_str(obj, "source",      xsource,  sizeof(xsource));
    extract_str(obj, "added_at",    xadded,   sizeof(xadded));
    extract_str(obj, "tracking",    xtracking,sizeof(xtracking));
    extract_str(obj, "postal_code", xpostal,  sizeof(xpostal));
    if (!place[0]) snprintf(place, sizeof(place), "%s", xplace);
    char ts[24]; time_t now = time(NULL);
    strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%S", localtime(&now));
    char rebuilt[1024];
    snprintf(rebuilt, sizeof(rebuilt),
        "{\"id\":\"%s\",\"label\":\"%s\",\"eta\":\"%s\",\"url\":\"%s\","
        "\"place\":\"%s\",\"actual_place\":\"%s\",\"source\":\"%s\","
        "\"tracking\":\"%s\",\"postal_code\":\"%s\","
        "\"status\":\"received\",\"added_at\":\"%s\",\"received_at\":\"%s\"}",
        xid, xlabel, xeta, xurl, xplace, place, xsource,
        xtracking, xpostal, xadded, ts);

    char merged[17000];
    size_t pre = (size_t)(start - cur);
    size_t post_len = strlen(end + 1);
    if (pre + strlen(rebuilt) + post_len + 1 > sizeof(merged)) {
        pthread_mutex_unlock(&g_pkg_mtx);
        return send_status(fd, 500, "Server Error", "{\"err\":\"too large\"}");
    }
    memcpy(merged, cur, pre);
    memcpy(merged + pre, rebuilt, strlen(rebuilt));
    memcpy(merged + pre + strlen(rebuilt), end + 1, post_len);
    merged[pre + strlen(rebuilt) + post_len] = 0;
    pkg_write_all(merged);
    pthread_mutex_unlock(&g_pkg_mtx);
    return send_status(fd, 200, "OK", "{\"ok\":1}");
}

/* POST /api/email — accepts {"from":"...", "subject":"...", "body":"..."}
 * (as fired by HA's imap_content event after Jinja substitution). Pipes
 * the JSON to /mnt/data/parse_email.py via popen; the script extracts
 * merchant + status + order_id and POSTs back to /api/packages here.
 * Synchronous — returns the script's stdout so the caller (HA) gets
 * a readable trace in the log. */
static int handle_email_post(int fd, const char * body) {
    if (!body || !body[0]) return send_status(fd, 400, "Bad Request",
        "{\"err\":\"empty body\"}");
    /* Write the body to a temp file so we don't have to escape it through
     * the shell. parse_email.py reads JSON from stdin. */
    char tmp[64];
    snprintf(tmp, sizeof(tmp), "/tmp/email-%ld.json", (long)time(NULL));
    FILE * t = fopen(tmp, "w");
    if (!t) return send_status(fd, 500, "Server Error", "{\"err\":\"tmp\"}");
    fwrite(body, 1, strlen(body), t);
    fclose(t);
    char cmd[256];
    snprintf(cmd, sizeof(cmd),
        "TARGET_URL=http://127.0.0.1:10081/api/packages "
        "python3 /mnt/data/parse_email.py < %s 2>&1; rm -f %s", tmp, tmp);
    FILE * p = popen(cmd, "r");
    if (!p) return send_status(fd, 500, "Server Error", "{\"err\":\"popen\"}");
    char out[2048]; size_t n = fread(out, 1, sizeof(out) - 1, p);
    out[n] = 0;
    pclose(p);
    /* Pass through whatever parse_email.py printed. */
    char hdr[256];
    int hn = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n"
        "Connection: close\r\nAccess-Control-Allow-Origin: *\r\n\r\n", n);
    if (sock_send_all(fd, hdr, hn) < 0) return -1;
    return sock_send_all(fd, out, n);
}

static int handle_curtain(int fd, const char * body) {
    char action[16];
    if (!extract_str(body, "action", action, sizeof(action))) {
        return send_status(fd, 400, "Bad Request",
            "{\"err\":\"need {\\\"action\\\":\\\"open|close|stop\\\"}\"}");
    }
    if      (!strcmp(action, "open"))  ha_curtain_open_async();
    else if (!strcmp(action, "close")) ha_curtain_close_async();
    else if (!strcmp(action, "stop"))  ha_curtain_stop_async();
    else return send_status(fd, 400, "Bad Request",
        "{\"err\":\"action must be open/close/stop\"}");
    return send_status(fd, 200, "OK", "{\"ok\":1}");
}

static int extract_int(const char * body, const char * key, int * out);

/* POST /api/hw/socket {"i":0,"on":1} — switch a HomeWizard Energy Socket
 * (used by client Toons, which have no direct access to the device). */
static int handle_hw_socket(int fd, const char * body) {
    int i, on;
    if (!extract_int(body, "i", &i) || !extract_int(body, "on", &on) ||
        i < 0 || i >= HW_SOCKET_MAX || !settings.hw_socket_host[i][0])
        return send_status(fd, 400, "Bad Request", "{\"err\":\"need {\\\"i\\\":slot,\\\"on\\\":0|1}\"}");
    homewizard_socket_set_async(i, on);
    return send_status(fd, 200, "OK", "{\"ok\":1}");
}

/* POST /api/zwave/switch {"uuid":"...","on":0|1} — switch one of this Toon's
 * Z-Wave switches for a client Toon (client_link_zwave_set), which shows the
 * master's plugs next to its own. Only a switch in this Toon's own list. */
static int handle_zwave_switch(int fd, const char * body) {
    char uuid[40];
    int on;
    if (!extract_str(body, "uuid", uuid, sizeof uuid) || !uuid[0] || !extract_int(body, "on", &on))
        return send_status(fd, 400, "Bad Request", "{\"err\":\"need {\\\"uuid\\\":\\\"...\\\",\\\"on\\\":0|1}\"}");
    zwave_dev_t z;
    for (int i = 0; zwave_dev_at(i, &z); i++) {
        if (!z.is_switch || strcmp(z.uuid, uuid)) continue;
        zwave_switch(z.uuid, z.node_id, on ? 1 : 0);   /* zwave.h; send_msg is locked */
        return send_status(fd, 200, "OK", "{\"ok\":1}");
    }
    return send_status(fd, 404, "Not Found", "{\"err\":\"no such Z-Wave switch\"}");
}

/* POST /api/ha/toggle {"id":"switch.x"} — toggle a Home Assistant light or
 * switch from the remote page. Only entities the user added in the device
 * manager can be switched: the id is looked up there, never passed on as-is. */
static int handle_ha_toggle(int fd, const char * body) {
    char id[64];
    if (!settings.enable_ha || !extract_str(body, "id", id, sizeof id) || !id[0])
        return send_status(fd, 400, "Bad Request", "{\"err\":\"need {\\\"id\\\":\\\"entity_id\\\"}\"}");
    for (int i = 0; i < ha_device_count && i < HA_DEVICE_MAX; i++) {
        const ha_device_t * D = &ha_devices[i];
        if ((D->type == HADEV_LIGHT || D->type == HADEV_SWITCH) && strcmp(D->entity_id, id) == 0) {
            ha_device_toggle_async(D->type, D->entity_id);
            return send_status(fd, 200, "OK", "{\"ok\":1}");
        }
    }
    return send_status(fd, 404, "Not Found", "{\"err\":\"not a managed light or switch\"}");
}

/* POST /api/homey/toggle {"id":"<device id>"} — switch a Homey on/off device
 * from the remote page. The id must be a switchable device in the polled
 * list (never a lock or garage door); homey_onoff() validates again. */
static int handle_homey_toggle(int fd, const char * body) {
    char id[64];
    if (!settings.enable_homey || !extract_str(body, "id", id, sizeof id) || !id[0])
        return send_status(fd, 400, "Bad Request", "{\"err\":\"need {\\\"id\\\":\\\"device id\\\"}\"}");
    int on = -1;
    homey_lock();
    for (int i = 0; i < homey_state.ndev; i++) {
        const hy_dev_t * D = &homey_state.dev[i];
        if (strcmp(D->id, id) || !homey_switchable(D)) continue;
        if (D->available) on = hy_dev_cap(D, "onoff")->num != 0;
        else on = -2;
        break;
    }
    homey_unlock();
    if (on == -1) return send_status(fd, 404, "Not Found", "{\"err\":\"not a Homey on/off device\"}");
    if (on == -2 || homey_onoff(id, !on) != 0)
        return send_status(fd, 409, "Conflict", "{\"err\":\"device unavailable\"}");
    return send_status(fd, 200, "OK", "{\"ok\":1}");
}

/* POST /api/dz/toggle {"idx":N} — toggle a Domoticz switch that is in the
 * current device list. */
static int handle_dz_toggle(int fd, const char * body) {
    int idx;
    if (!settings.enable_domoticz || !extract_int(body, "idx", &idx))
        return send_status(fd, 400, "Bad Request", "{\"err\":\"need {\\\"idx\\\":N}\"}");
    for (int i = 0; i < domoticz_state.count && i < DOMOTICZ_MAX_DEV; i++) {
        if (domoticz_state.dev[i].idx == idx) {
            domoticz_switch_async(idx, "Toggle");
            return send_status(fd, 200, "OK", "{\"ok\":1}");
        }
    }
    return send_status(fd, 404, "Not Found", "{\"err\":\"unknown Domoticz device\"}");
}

/* -------- /api/settings: the Settings screen's values as JSON (GET), and
 * changes to them (POST, only the keys that are present) ---------- */
static int extract_int(const char * body, const char * key, int * out) {
    float v;
    if (!extract_float(body, key, &v)) return 0;
    *out = (int)v;
    return 1;
}

static int handle_settings_get(int fd) {
    char rot_csv[768];
    tile_rot_members_csv(TILE_SLOT_P1_0, rot_csv, sizeof rot_csv);   /* the web remote's one list: page 2, tile 1 */
    char body[6144];   /* ~3.5 KB of settings + the HomeWizard block */
    int n = snprintf(body, sizeof body,
        "{"
        "\"auto_dim_enabled\":%d,\"auto_dim_seconds\":%d,"
        "\"active_brightness\":%d,\"dim_brightness\":%d,\"dim_sleep_away_black\":%d,\"dim_home_black\":%d,\"auto_brightness\":%d,"
        "\"temp_offset_centi\":%d,\"show_dim_weather\":%d,"
        "\"show_dim_waste\":%d,\"dim_waste_lead_days\":%d,\"dim_waste_hour\":%d,"
        "\"waste_postcode\":\"%s\",\"waste_housenr\":\"%s\","
        "\"waste_provider\":%d,\"waste_ics_url\":\"%s\","
        "\"waste_plugin\":\"%s\",\"waste_icsid\":\"%s\",\"waste_street\":\"%s\",\"waste_city\":\"%s\","
        "\"weather_location\":\"%s\",\"weather_location_id\":%d,"
        "\"forecast_mode\":%d,\"weather_use_feel\":%d,\"ot_bridge_mode\":\"%s\",\"otgw_host\":\"%s\","
        "\"mqtt_enabled\":%d,\"mqtt_host\":\"%s\",\"mqtt_port\":%d,\"mqtt_user\":\"%s\","
        "\"enable_p1_elec\":%d,\"enable_p1_water\":%d,\"enable_vent\":%d,"
        "\"enable_ha\":%d,\"enable_zwave\":%d,\"vnc_enabled\":%d,"
        "\"enable_domoticz\":%d,\"domoticz_host\":\"%s\",\"domoticz_user\":\"%s\","
        "\"boot_picker_enabled\":%d,"
        "\"update_check_enabled\":%d,\"update_channel\":%d,"
        "\"ha_host\":\"%s\",\"life360_a_entity\":\"%s\",\"life360_a_name\":\"%s\","
        "\"life360_b_entity\":\"%s\",\"life360_b_name\":\"%s\","
        "\"life360_c_entity\":\"%s\",\"life360_c_name\":\"%s\","
        "\"curtain_entity\":\"%s\",\"curtain_bat_a\":\"%s\",\"curtain_bat_b\":\"%s\","
        "\"doorbell_entity\":\"%s\",\"doorbell_camera\":\"%s\",\"doorbell_seconds\":%d,"
        "\"doorbell_stream_url\":\"%s\","
        "\"p1_elec_host\":\"%s\",\"p1_water_host\":\"%s\",\"vent_host\":\"%s\",\"opnsense_host\":\"%s\","
        "\"energy_source\":%d,\"auto_update_enabled\":%d,\"auto_update_hour\":%d,"
        "\"news_enabled\":%d,\"news_rss_url\":\"%s\",\"news_scroll_speed\":%d,"
        "\"calendar_enabled\":%d,\"calendar_ha_entity\":\"%s\",\"calendar_ics_url\":\"%s\","
        "\"tile_rotate_enabled\":%d,\"tile_rotate_seconds\":%d,\"tile_rotate_members\":\"%s\","
        "\"client_mode\":%d,\"master_host\":\"%s\","
        "\"home_theme\":%d"
        "}",
        settings.auto_dim_enabled, settings.auto_dim_seconds,
        settings.active_brightness, settings.dim_brightness, settings.dim_sleep_away_black, settings.dim_home_black, settings.auto_brightness,
        (int)(toon_state.temp_offset * 100.0f + (toon_state.temp_offset < 0 ? -0.5f : 0.5f)), settings.show_dim_weather,
        settings.show_dim_waste, settings.dim_waste_lead_days, settings.dim_waste_hour,
        settings.waste_postcode, settings.waste_housenr,
        settings.waste_provider, settings.waste_ics_url,
        settings.waste_plugin, settings.waste_icsid, settings.waste_street, settings.waste_city,
        settings.weather_location, settings.weather_location_id,
        settings.forecast_mode, settings.weather_use_feel, settings.ot_bridge_mode, settings.otgw_host,
        settings.mqtt_enabled, settings.mqtt_host, settings.mqtt_port, settings.mqtt_user,
        settings.enable_p1_elec, settings.enable_p1_water, settings.enable_vent,
        settings.enable_ha, settings.enable_zwave, settings.vnc_enabled,
        settings.enable_domoticz, settings.domoticz_host, settings.domoticz_user,
        settings.boot_picker_enabled,
        settings.update_check_enabled, settings.update_channel,
        settings.ha_host, settings.life360_a_entity, settings.life360_a_name,
        settings.life360_b_entity, settings.life360_b_name,
        settings.life360_c_entity, settings.life360_c_name,
        settings.curtain_entity, settings.curtain_bat_a, settings.curtain_bat_b,
        settings.doorbell_entity, settings.doorbell_camera, settings.doorbell_seconds,
        settings.doorbell_stream_url,
        settings.p1_elec_host, settings.p1_water_host, settings.vent_host, settings.opnsense_host,
        settings.energy_source, settings.auto_update_enabled, settings.auto_update_hour,
        settings.news_enabled, settings.news_rss_url, settings.news_scroll_speed,
        settings.calendar_enabled, settings.calendar_ha_entity, settings.calendar_ics_url,
        tile_rot_is_on_flag(TILE_SLOT_P1_0), tile_rot_secs(TILE_SLOT_P1_0), rot_csv,
        settings.client_mode, settings.master_host,
        settings.home_theme);
    /* HomeWizard kWh meter + Energy Sockets (#37): appended in place of the
     * closing brace, JSON-escaped. */
    if (n > 1 && n < (int)sizeof body && body[n - 1] == '}') {
        char kwh[48], kwh2[48];
        json_strcpy(kwh, settings.hw_kwh_host, sizeof kwh);
        json_strcpy(kwh2, settings.hw_kwh2_host, sizeof kwh2);
        n--;
        n += snprintf(body + n, sizeof body - (size_t)n, ",\"src_power\":%d,\"src_elec\":%d,\"src_gas\":%d",
                      settings.src_power, settings.src_elec, settings.src_gas);
        n += snprintf(body + n, sizeof body - (size_t)n, ",\"hw_kwh_host\":\"%s\",\"hw_kwh2_host\":\"%s\"", kwh, kwh2);
        for (int i = 0; i < HW_SOCKET_MAX && n < (int)sizeof body; i++) {
            char nm[48], ip[48];
            json_strcpy(nm, settings.hw_socket_name[i], sizeof nm);
            json_strcpy(ip, settings.hw_socket_host[i], sizeof ip);
            n += snprintf(body + n, sizeof body - (size_t)n,
                          ",\"hw_socket_name_%d\":\"%s\",\"hw_socket_host_%d\":\"%s\"", i, nm, i, ip);
        }
        if (n < (int)sizeof body - 1) { body[n++] = '}'; body[n] = 0; }
    }
    if (n >= (int)sizeof body) n = (int)sizeof body - 1;
    char hdr[160];
    int hn = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
        "Access-Control-Allow-Origin: *\r\nContent-Length: %d\r\n\r\n", n);
    if (sock_send_all(fd, hdr, hn) < 0) return -1;
    return sock_send_all(fd, body, n);
}

static int handle_settings_post(int fd, const char * body) {
    int iv; char sv[1024];
    /* MQTT before the update: a client may re-send these on every save,
     * so only a real change may rewrite mqtt.cfg and reconnect (see below). */
    char mq_before[sizeof settings.mqtt_host + sizeof settings.mqtt_user + sizeof settings.mqtt_pass + 32];
    snprintf(mq_before, sizeof mq_before, "%s|%s|%s|%d|%d", settings.mqtt_host, settings.mqtt_user,
             settings.mqtt_pass, settings.mqtt_port, settings.mqtt_enabled);
    if (extract_int(body, "auto_dim_enabled", &iv))   settings.auto_dim_enabled = !!iv;
    if (extract_int(body, "auto_dim_seconds", &iv))   settings.auto_dim_seconds = iv < 5 ? 5 : (iv > 300 ? 300 : iv);
    if (extract_int(body, "active_brightness", &iv))  settings.active_brightness = iv < 0 ? 0 : (iv > 1000 ? 1000 : iv);
    if (extract_int(body, "dim_brightness", &iv))     settings.dim_brightness = iv < 0 ? 0 : (iv > 1000 ? 1000 : iv);
    if (extract_int(body, "dim_sleep_away_black", &iv)) settings.dim_sleep_away_black = !!iv;
    if (extract_int(body, "dim_home_black", &iv))       settings.dim_home_black = !!iv;
    if (extract_int(body, "auto_brightness", &iv))    settings.auto_brightness = !!iv;
    /* Room-temp correction lives in happ_thermstat (shared with qt-gui); only
       write it when it actually changes, since a settings POST carries every
       field. Centi-°C on the wire for API compatibility. */
    if (extract_int(body, "temp_offset_centi", &iv) && !settings.client_mode) {
        int cur = (int)(toon_state.temp_offset * 100.0f + (toon_state.temp_offset < 0 ? -0.5f : 0.5f));
        if (toon_state.temp_offset_valid && iv / 10 != cur / 10)
            thermostat_set_temp_offset(iv / 100.0f);
    }
    if (extract_int(body, "show_dim_weather", &iv))   settings.show_dim_weather = !!iv;
    if (extract_int(body, "show_dim_waste", &iv))     settings.show_dim_waste = !!iv;
    if (extract_int(body, "dim_waste_lead_days", &iv))settings.dim_waste_lead_days = iv < 0 ? 0 : (iv > 7 ? 7 : iv);
    if (extract_int(body, "dim_waste_hour", &iv))     settings.dim_waste_hour = iv < 0 ? 0 : (iv > 23 ? 23 : iv);
    if (extract_str(body, "waste_postcode", sv, sizeof sv))
        str_copy(settings.waste_postcode, sizeof settings.waste_postcode, sv);
    if (extract_str(body, "waste_housenr", sv, sizeof sv))
        str_copy(settings.waste_housenr, sizeof settings.waste_housenr, sv);
    if (extract_int(body, "waste_provider", &iv)) settings.waste_provider = !!iv;
    if (extract_str(body, "waste_ics_url", sv, sizeof sv))
        str_copy(settings.waste_ics_url, sizeof settings.waste_ics_url, sv);
    if (extract_str(body, "waste_plugin", sv, sizeof sv))
        str_copy(settings.waste_plugin, sizeof settings.waste_plugin, sv);
    if (extract_str(body, "waste_icsid", sv, sizeof sv))
        str_copy(settings.waste_icsid, sizeof settings.waste_icsid, sv);
    if (extract_str(body, "waste_street", sv, sizeof sv))
        str_copy(settings.waste_street, sizeof settings.waste_street, sv);
    if (extract_str(body, "waste_city", sv, sizeof sv))
        str_copy(settings.waste_city, sizeof settings.waste_city, sv);
    if (extract_int(body, "forecast_mode", &iv))      settings.forecast_mode = iv;
    if (extract_int(body, "weather_use_feel", &iv))   settings.weather_use_feel = !!iv;
    if (extract_int(body, "mqtt_port", &iv))          settings.mqtt_port = iv;
    if (extract_int(body, "enable_p1_elec", &iv))     settings.enable_p1_elec = !!iv;
    if (extract_int(body, "enable_p1_water", &iv))  { settings.enable_p1_water = !!iv; settings.water_src = -1; }   /* follow the web page's choice */
    if (extract_int(body, "enable_vent", &iv))        settings.enable_vent = !!iv;
    if (extract_int(body, "enable_ha", &iv))          settings.enable_ha = !!iv;
    if (extract_int(body, "enable_domoticz", &iv))    settings.enable_domoticz = !!iv;
    {
        int dz_changed = 0;
        if (extract_str(body, "domoticz_host", sv, sizeof sv) && strcmp(sv, settings.domoticz_host)) {
            str_copy(settings.domoticz_host, sizeof settings.domoticz_host, sv); dz_changed = 1; }
        if (extract_str(body, "domoticz_user", sv, sizeof sv) && strcmp(sv, settings.domoticz_user)) {
            str_copy(settings.domoticz_user, sizeof settings.domoticz_user, sv); dz_changed = 1; }
        if (extract_str(body, "domoticz_pass", sv, sizeof sv) && strcmp(sv, settings.domoticz_pass)) {
            str_copy(settings.domoticz_pass, sizeof settings.domoticz_pass, sv); dz_changed = 1; }
        if (dz_changed) domoticz_reset_session();   /* next request logs in with the new values */
    }
    if (extract_int(body, "enable_zwave", &iv))       settings.enable_zwave = !!iv;
    if (extract_int(body, "vnc_enabled", &iv)) {
        int nv = !!iv;
        if (settings.vnc_enabled != nv) {
            settings.vnc_enabled = nv;
            vnc_apply_state(settings.vnc_enabled);
        }
    }
    if (extract_int(body, "boot_picker_enabled", &iv))settings.boot_picker_enabled = !!iv;
    if (extract_int(body, "update_check_enabled", &iv))settings.update_check_enabled = !!iv;
    if (extract_int(body, "update_channel", &iv))      settings.update_channel = !!iv;
    if (extract_int(body, "mqtt_enabled", &iv))       settings.mqtt_enabled = !!iv;
    if (extract_int(body, "pwa_login_enabled", &iv))  settings.pwa_login_enabled = !!iv;
    if (extract_str(body, "pwa_login_user", sv, sizeof sv) && sv[0])
        str_copy(settings.pwa_login_user, sizeof settings.pwa_login_user, sv);
    /* Only accept a NON-EMPTY password here: a client that sends all its
     * fields has none to send, and "" would wipe the password. It is cleared
     * only through the /set-password flow. */
    if (extract_str(body, "pwa_login_pass", sv, sizeof sv) && sv[0])
        str_copy(settings.pwa_login_pass, sizeof settings.pwa_login_pass, sv);
    if (extract_int(body, "pin_enabled", &iv))        settings.pin_enabled = !!iv;
    if (extract_str(body, "pin_code", sv, sizeof sv))
        str_copy(settings.pin_code, sizeof settings.pin_code, sv);
    /* City name is authoritative: when it changes, auto-resolve the Buienradar
     * location id (Open-Meteo geocoding). Only fall back to a manually-entered
     * id when the city is unchanged, so the id field still allows an override. */
    {
        int city_changed = 0;
        if (extract_str(body, "weather_location", sv, sizeof sv)) {
            city_changed = strcmp(sv, settings.weather_location) != 0;
            str_copy(settings.weather_location, sizeof settings.weather_location, sv);
        }
        if (city_changed && settings.weather_location[0]) {
            int gid = weather_geocode(settings.weather_location);
            if (gid > 0) settings.weather_location_id = gid;
            else if (extract_int(body, "weather_location_id", &iv) && iv > 0)
                settings.weather_location_id = iv;   /* name not found: keep the given id */
            weather_relocate_async();
            buienradar_rain_refresh_async();   /* rain tile follows, as on the device */
        } else if (extract_int(body, "weather_location_id", &iv) && iv > 0 &&
                   iv != settings.weather_location_id) {
            settings.weather_location_id = iv;
            weather_relocate_async();          /* was: stored, used only after a restart */
            buienradar_rain_refresh_async();
        }
    }
    if (extract_str(body, "otgw_host", sv, sizeof sv))
        str_copy(settings.otgw_host, sizeof settings.otgw_host, sv);
    /* proxy mode removed; wireless (Via OTGW) only with an OTGW host, else
     * the bridge answers for the keteladapter and the boiler never fires. */
    if (extract_str(body, "ot_bridge_mode", sv, sizeof sv) &&
        (!strcmp(sv, "off") || (!strcmp(sv, "wireless") && settings.otgw_host[0])))
        str_copy(settings.ot_bridge_mode, sizeof settings.ot_bridge_mode, sv);
    if (extract_str(body, "mqtt_host", sv, sizeof sv))
        str_copy(settings.mqtt_host, sizeof settings.mqtt_host, sv);
    if (extract_str(body, "mqtt_user", sv, sizeof sv))
        str_copy(settings.mqtt_user, sizeof settings.mqtt_user, sv);
    if (extract_str(body, "mqtt_pass", sv, sizeof sv))     /* was sent but never read */
        str_copy(settings.mqtt_pass, sizeof settings.mqtt_pass, sv);
    if (extract_int(body, "auto_home_enabled", &iv))  settings.auto_home_enabled = !!iv;
    if (extract_int(body, "auto_home_seconds", &iv))  settings.auto_home_seconds = iv < 5 ? 5 : (iv > 600 ? 600 : iv);
    if (extract_int(body, "client_mode", &iv)) {
        settings.client_mode = !!iv;
        platform_retoon_client_set(settings.client_mode);   /* ReToon: kept over restarts */
    }
    if (extract_str(body, "master_host", sv, sizeof sv))
        str_copy(settings.master_host, sizeof settings.master_host, sv);
    if (extract_int(body, "home_theme", &iv))         settings.home_theme = !!iv;
    /* Home Assistant host + Life360 + curtain entities */
    if (extract_str(body, "ha_host", sv, sizeof sv))
        str_copy(settings.ha_host, sizeof settings.ha_host, sv);
    if (extract_str(body, "life360_a_entity", sv, sizeof sv))
        str_copy(settings.life360_a_entity, sizeof settings.life360_a_entity, sv);
    if (extract_str(body, "life360_a_name", sv, sizeof sv))
        str_copy(settings.life360_a_name, sizeof settings.life360_a_name, sv);
    if (extract_str(body, "life360_b_entity", sv, sizeof sv))
        str_copy(settings.life360_b_entity, sizeof settings.life360_b_entity, sv);
    if (extract_str(body, "life360_b_name", sv, sizeof sv))
        str_copy(settings.life360_b_name, sizeof settings.life360_b_name, sv);
    if (extract_str(body, "life360_c_entity", sv, sizeof sv))
        str_copy(settings.life360_c_entity, sizeof settings.life360_c_entity, sv);
    if (extract_str(body, "life360_c_name", sv, sizeof sv))
        str_copy(settings.life360_c_name, sizeof settings.life360_c_name, sv);
    if (extract_str(body, "curtain_entity", sv, sizeof sv))
        str_copy(settings.curtain_entity, sizeof settings.curtain_entity, sv);
    if (extract_str(body, "curtain_bat_a", sv, sizeof sv))
        str_copy(settings.curtain_bat_a, sizeof settings.curtain_bat_a, sv);
    if (extract_str(body, "curtain_bat_b", sv, sizeof sv))
        str_copy(settings.curtain_bat_b, sizeof settings.curtain_bat_b, sv);
    if (extract_str(body, "doorbell_entity", sv, sizeof sv))
        str_copy(settings.doorbell_entity, sizeof settings.doorbell_entity, sv);
    if (extract_str(body, "doorbell_camera", sv, sizeof sv))
        str_copy(settings.doorbell_camera, sizeof settings.doorbell_camera, sv);
    if (extract_int(body, "doorbell_seconds", &iv))
        settings.doorbell_seconds = (iv < 3 || iv > 300) ? 30 : iv;
    if (extract_str(body, "doorbell_stream_url", sv, sizeof sv))
        str_copy(settings.doorbell_stream_url, sizeof settings.doorbell_stream_url, sv);
    /* Integration LAN hosts */
    if (extract_str(body, "p1_elec_host", sv, sizeof sv))
        str_copy(settings.p1_elec_host, sizeof settings.p1_elec_host, sv);
    if (extract_str(body, "p1_water_host", sv, sizeof sv))
        str_copy(settings.p1_water_host, sizeof settings.p1_water_host, sv);
    if (extract_str(body, "vent_host", sv, sizeof sv))
        str_copy(settings.vent_host, sizeof settings.vent_host, sv);
    if (extract_str(body, "opnsense_host", sv, sizeof sv))
        str_copy(settings.opnsense_host, sizeof settings.opnsense_host, sv);
    /* 0=meteradapter 1=HomeWizard 2=ESPHome/Zuidwijk 3=HA — not a boolean */
    if (extract_int(body, "energy_source", &iv) && iv >= 0 && iv <= 3)
        settings.energy_source = iv;
    /* per value: 0 = follow energy_source, else 1 + that number (energy_loggers.h) */
    if (extract_int(body, "src_power", &iv) && iv >= 0 && iv <= 4) settings.src_power = iv;
    if (extract_int(body, "src_elec", &iv)  && iv >= 0 && iv <= 4) settings.src_elec  = iv;
    if (extract_int(body, "src_gas", &iv)   && iv >= 0 && iv <= 4) settings.src_gas   = iv;
    /* Auto-update */
    if (extract_int(body, "auto_update_enabled", &iv))settings.auto_update_enabled = !!iv;
    if (extract_int(body, "auto_update_hour", &iv))   settings.auto_update_hour = (iv < 0 || iv > 23) ? 2 : iv;
    /* Newsreader */
    if (extract_int(body, "news_enabled", &iv))       settings.news_enabled = !!iv;
    if (extract_str(body, "news_rss_url", sv, sizeof sv))
        str_copy(settings.news_rss_url, sizeof settings.news_rss_url, sv);
    int cal_touched = 0;
    if (extract_int(body, "calendar_enabled", &iv)) { settings.calendar_enabled = !!iv; cal_touched = 1; }
    if (extract_str(body, "calendar_ha_entity", sv, sizeof sv)) {
        str_copy(settings.calendar_ha_entity, sizeof settings.calendar_ha_entity, sv); cal_touched = 1; }
    if (extract_str(body, "calendar_ics_url", sv, sizeof sv)) {
        snprintf(settings.calendar_ics_url, sizeof settings.calendar_ics_url, "%s", sv); cal_touched = 1; }
    if (cal_touched) { extern void calendar_refresh_async(void); calendar_refresh_async(); }
    if (extract_int(body, "news_scroll_speed", &iv)) settings.news_scroll_speed = (iv > 0 && iv < 30) ? 30 : (iv > 150 ? 150 : iv);
    /* Tile auto-rotate */
    if (extract_int(body, "tile_rotate_enabled", &iv))tile_rot_set_on(TILE_SLOT_P1_0, !!iv);
    if (extract_int(body, "tile_rotate_seconds", &iv))tile_rot_set_secs(TILE_SLOT_P1_0, iv);
    if (extract_str(body, "tile_rotate_members", sv, sizeof sv))
        tile_rot_set_members_csv(TILE_SLOT_P1_0, sv);
    /* HomeWizard kWh meter + Energy Sockets (#37). IPs: digits and dots only,
     * like the device field (homewizard.c connects by IPv4 address). */
    #define HW_IP_COPY(dst) do { size_t o_ = 0; \
        for (const char * c_ = sv; *c_ && o_ + 1 < sizeof(dst); c_++) \
            if ((*c_ >= '0' && *c_ <= '9') || *c_ == '.') (dst)[o_++] = *c_; \
        (dst)[o_] = 0; } while (0)
    int hw_touched = 0;
    if (extract_str(body, "hw_kwh_host", sv, sizeof sv)) { HW_IP_COPY(settings.hw_kwh_host); hw_touched = 1; }
    if (extract_str(body, "hw_kwh2_host", sv, sizeof sv)) { HW_IP_COPY(settings.hw_kwh2_host); hw_touched = 1; }
    for (int i = 0; i < HW_SOCKET_MAX; i++) {
        char key[24];
        snprintf(key, sizeof key, "hw_socket_name_%d", i);
        if (extract_str(body, key, sv, sizeof sv)) {
            str_copy(settings.hw_socket_name[i], sizeof settings.hw_socket_name[i], sv);
            hw_touched = 1;
        }
        snprintf(key, sizeof key, "hw_socket_host_%d", i);
        if (extract_str(body, key, sv, sizeof sv)) { HW_IP_COPY(settings.hw_socket_host[i]); hw_touched = 1; }
    }
    #undef HW_IP_COPY
    settings_save();

    /* Apply what changed now, like the device's own Settings screens do —
     * a client may ignore the "restart" note below, so values used to sit
     * unused until the next UI restart (backlog #36). Each call is a no-op
     * or a start-once/wake, so re-sending unchanged fields is harmless. */
    if (strstr(body, "\"waste_") || strstr(body, "\"show_dim_waste\""))
        waste_ensure_started();
    if (strstr(body, "\"news_"))
        news_wake_fetch();
    if (!settings.client_mode) {
        if (hw_touched || strstr(body, "\"enable_p1_") || strstr(body, "\"p1_elec_host\"") ||
            strstr(body, "\"p1_water_host\""))
            homewizard_ensure_started();
        if (strstr(body, "\"otgw_host\""))
            otgw_start();
        if (settings.enable_domoticz && (strstr(body, "\"enable_domoticz\"") || strstr(body, "\"domoticz_")))
            domoticz_start();
        if (settings.enable_ha && settings.ha_host[0] &&
            (strstr(body, "\"ha_host\"") || strstr(body, "\"doorbell_")))
            ha_start();
    }
    char mq_after[sizeof mq_before];
    snprintf(mq_after, sizeof mq_after, "%s|%s|%s|%d|%d", settings.mqtt_host, settings.mqtt_user,
             settings.mqtt_pass, settings.mqtt_port, settings.mqtt_enabled);
    if (strcmp(mq_before, mq_after) != 0) {
        /* mirror for the Itho subscriber + HA discovery, as Settings > MQTT does */
        FILE * mf = fopen("/mnt/data/mqtt.cfg", "w");
        if (mf) {
            fprintf(mf, "%s:%s:%s\n", settings.mqtt_host, settings.mqtt_user, settings.mqtt_pass);
            fclose(mf); chmod("/mnt/data/mqtt.cfg", 0600);
        }
        mqtt_client_restart();
        vent_mqtt_reload();
        ha_mqtt_reload();
    }
    return send_status(fd, 200, "OK", "{\"ok\":1,\"note\":\"theme, client mode, OT bridge mode, "
                                      "ventilation, HA on/off and the energy source apply after a toonui restart\"}");
}

/* GET /api/update/status — current build + whether the background poll has
 * found a newer release (so the PWA can show "v0.9.13 → v0.9.14"). */
static int handle_update_status(int fd) {
    char body[512];
    snprintf(body, sizeof body,
        "{\"build\":\"%s\",\"available\":%d,\"latest\":\"%s\",\"channel\":%d,"
        "\"last_check_ok\":%d}",
        BUILD_VERSION, g_update_state.available,
        g_update_state.latest_version, settings.update_channel,
        g_update_state.last_check_ok);
    return send_status(fd, 200, "OK", body);
}

/* POST /api/update — kick the self-installer now (detached), same path as the
 * on-device "Update now" button. Pulls the newest matching release. */
static int handle_update_post(int fd) {
    update_install_now();
    return send_status(fd, 200, "OK", "{\"ok\":1}");
}

/* GET /api/animation[?effect=name[&duration=s]|stop=1] */
static int handle_animation_get(int fd, const char * path) {
    const char * q = strchr(path, '?');
    if (q) {
        q++;
        if (strstr(q, "stop=1") || strstr(q, "action=stop")) {
            anim_overlay_stop();
            return send_status(fd, 200, "OK", "{\"ok\":true,\"action\":\"stop\"}");
        }
        const char * ef = strstr(q, "effect=");
        if (ef) {
            ef += 7;
            char eff_name[32] = "";
            int i = 0;
            while (ef[i] && ef[i] != '&' && i < (int)sizeof(eff_name) - 1) {
                eff_name[i] = ef[i];
                i++;
            }
            eff_name[i] = 0;
            int dur = 25;
            const char * du = strstr(q, "duration=");
            if (du) dur = atoi(du + 9);
            if (dur <= 0) dur = 25;
            anim_overlay_trigger_by_name(eff_name, dur);
            char resp[128];
            snprintf(resp, sizeof resp, "{\"ok\":true,\"effect\":\"%s\",\"duration\":%d}", eff_name, dur);
            return send_status(fd, 200, "OK", resp);
        }
    }
    char resp[128];
    snprintf(resp, sizeof resp, "{\"ok\":true,\"active\":%d,\"effect\":\"%s\"}",
             anim_overlay_is_active(), anim_effect_name(anim_overlay_get_current()));
    return send_status(fd, 200, "OK", resp);
}

/* POST /api/animation — body: {"effect":"balloons","duration":25} or {"action":"stop"} */
static int handle_animation_post(int fd, const char * body) {
    if (!body) return send_status(fd, 400, "Bad Request", "{\"err\":\"missing body\"}");
    char act[32] = "", eff[32] = "";
    int dur = 25;
    extract_str(body, "action", act, sizeof act);
    extract_str(body, "effect", eff, sizeof eff);
    extract_int(body, "duration", &dur);
    if (dur <= 0) dur = 25;

    if (!strcmp(act, "stop") || !strcmp(eff, "stop")) {
        anim_overlay_stop();
        return send_status(fd, 200, "OK", "{\"ok\":true,\"action\":\"stop\"}");
    }
    if (eff[0]) {
        anim_overlay_trigger_by_name(eff, dur);
        char resp[128];
        snprintf(resp, sizeof resp, "{\"ok\":true,\"effect\":\"%s\",\"duration\":%d}", eff, dur);
        return send_status(fd, 200, "OK", resp);
    }
    return send_status(fd, 400, "Bad Request", "{\"err\":\"missing effect or action\"}");
}


/* ============================================================
 *  PWA login: cookie-session auth
 * ============================================================
 *
 * Default-enabled (settings.pwa_login_enabled). Two states:
 *   1. pwa_login_pass is empty  → every route 302s to /set-password
 *      until the user mints a password (form posts back to /set-password).
 *   2. pwa_login_pass is set    → /login form gates everything; valid
 *      submission mints a random session token, sent as an HttpOnly
 *      cookie. Subsequent requests carry it; dispatch() verifies before
 *      handing off to the normal route handlers.
 *
 * A few session tokens in memory (one per browser — phone, tablet, PC — so
 * signing in on one doesn't sign out another; the oldest is dropped when all
 * slots are used). 30-day expiry: the remote page is meant to stay usable on
 * a phone. /logout ends only the session of the browser that asks.
 *
 * Login body is application/x-www-form-urlencoded (so the login page
 * works in any browser without JS), not the JSON the rest of the API
 * uses. form_get below decodes it.
 */
#include <pthread.h>

static pthread_mutex_t g_sess_mu = PTHREAD_MUTEX_INITIALIZER;
#define SESS_SLOTS 8
static struct {
    char   token[33];                        /* 32 hex chars + NUL, "" = free */
    time_t expires;
} g_sess[SESS_SLOTS];

#define SESS_TTL_SECONDS (30 * 24 * 3600)
#define SESS_COOKIE_NAME "ft_sess"

/* URL-decode a single byte sequence in-place (length adjusts). */
static int hexv(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static void url_decode(char * s) {
    char * w = s;
    for (char * r = s; *r; ) {
        if (*r == '+')      { *w++ = ' '; r++; }
        else if (*r == '%' && r[1] && r[2]) {
            int a = hexv(r[1]), b = hexv(r[2]);
            if (a >= 0 && b >= 0) { *w++ = (char)((a << 4) | b); r += 3; }
            else                  { *w++ = *r++; }
        } else *w++ = *r++;
    }
    *w = 0;
}

/* Form-encoded key extraction (a=1&b=hello%20world). out is URL-decoded. */
static int form_get(const char * body, const char * key, char * out, size_t outsz) {
    if (!body || !*body) return 0;
    size_t klen = strlen(key);
    const char * p = body;
    while (p && *p) {
        const char * eq = strchr(p, '=');
        const char * amp = strchr(p, '&');
        if (!eq || (amp && eq > amp)) {
            p = amp ? amp + 1 : NULL; continue;
        }
        if ((size_t)(eq - p) == klen && strncmp(p, key, klen) == 0) {
            const char * vstart = eq + 1;
            const char * vend   = amp ? amp : vstart + strlen(vstart);
            size_t L = (size_t)(vend - vstart);
            if (L > outsz - 1) L = outsz - 1;
            memcpy(out, vstart, L); out[L] = 0;
            url_decode(out);
            return 1;
        }
        p = amp ? amp + 1 : NULL;
    }
    return 0;
}

/* Cookie header parser — find SESS_COOKIE_NAME=<value> in a Cookie line.
 * The whole request (`req`) is passed; we look for the Cookie: header. */
static int extract_cookie(const char * req, const char * name,
                          char * out, size_t outsz) {
    const char * h = strcasestr(req, "\nCookie:");
    if (!h) return 0;
    h += 8;  /* past "\nCookie:" */
    /* The Cookie line continues until CRLF. Scan name=value pairs. */
    const char * eol = strchr(h, '\n');
    size_t llen = eol ? (size_t)(eol - h) : strlen(h);
    size_t nlen = strlen(name);
    for (size_t i = 0; i < llen; ) {
        while (i < llen && (h[i] == ' ' || h[i] == ';')) i++;
        if (i + nlen + 1 > llen) break;
        if (strncmp(h + i, name, nlen) == 0 && h[i + nlen] == '=') {
            size_t j = i + nlen + 1, k = j;
            while (k < llen && h[k] != ';' && h[k] != '\r') k++;
            size_t L = k - j; if (L > outsz - 1) L = outsz - 1;
            memcpy(out, h + j, L); out[L] = 0;
            return 1;
        }
        while (i < llen && h[i] != ';') i++;
    }
    return 0;
}

/* Cryptographically-ish-random 32 hex chars from /dev/urandom (good enough
 * for a single-device session token; we're not minting JWTs). */
static void mint_session_token(char out[33]) {
    unsigned char buf[16];
    FILE * f = fopen("/dev/urandom", "rb");
    if (f) { (void)fread(buf, 1, sizeof buf, f); fclose(f); }
    else { for (int i = 0; i < 16; i++) buf[i] = (unsigned char)(rand() & 0xff); }
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 16; i++) {
        out[i*2]   = hex[(buf[i] >> 4) & 0xf];
        out[i*2+1] = hex[ buf[i]       & 0xf];
    }
    out[32] = 0;
}

/* True if the request carries a valid, unexpired session cookie. */
static int request_is_authed(const char * req) {
    char tok[33] = "";
    if (!extract_cookie(req, SESS_COOKIE_NAME, tok, sizeof tok) || strlen(tok) != 32) return 0;
    int ok = 0;
    time_t now = time(NULL);
    pthread_mutex_lock(&g_sess_mu);
    for (int i = 0; i < SESS_SLOTS && !ok; i++)
        ok = (g_sess[i].token[0] && strcmp(tok, g_sess[i].token) == 0 && now < g_sess[i].expires);
    pthread_mutex_unlock(&g_sess_mu);
    return ok;
}

/* New session in a free or expired slot, else the one expiring first.
 * Copies the token to out. */
static void session_create(char out[33]) {
    time_t now = time(NULL);
    pthread_mutex_lock(&g_sess_mu);
    int pick = 0;
    for (int i = 0; i < SESS_SLOTS; i++) {
        if (!g_sess[i].token[0] || g_sess[i].expires <= now) { pick = i; break; }
        if (g_sess[i].expires < g_sess[pick].expires) pick = i;
    }
    mint_session_token(g_sess[pick].token);
    g_sess[pick].expires = now + SESS_TTL_SECONDS;
    memcpy(out, g_sess[pick].token, 33);
    pthread_mutex_unlock(&g_sess_mu);
}

/* Ends the session named by the request's cookie (if any). */
static void session_end(const char * req) {
    char tok[33] = "";
    if (!extract_cookie(req, SESS_COOKIE_NAME, tok, sizeof tok) || strlen(tok) != 32) return;
    pthread_mutex_lock(&g_sess_mu);
    for (int i = 0; i < SESS_SLOTS; i++)
        if (g_sess[i].token[0] && strcmp(tok, g_sess[i].token) == 0) {
            g_sess[i].token[0] = 0;
            g_sess[i].expires = 0;
        }
    pthread_mutex_unlock(&g_sess_mu);
}

/* All sessions end — the password was changed or reset on the Toon. */
void pwa_sessions_clear(void) {
    pthread_mutex_lock(&g_sess_mu);
    memset(g_sess, 0, sizeof g_sess);
    pthread_mutex_unlock(&g_sess_mu);
}

/* Per-path allowlist — these routes never require auth: the login and
 * set-password forms, the support pages without secrets (logs, diag,
 * ketellog), and the endpoints that programs post to without a session
 * (marketplace app daemons, the boiler-remote heartbeat, notifications);
 * those handlers do their own checks where noted. */
static int path_is_public(const char * path) {
    if (!strcmp(path, "/login"))         return 1;
    /* Only public while no password exists (first-run setup). Once one is
     * set, an unauthenticated /set-password would let any LAN host replace
     * it and lock the owner out. */
    if (!strcmp(path, "/set-password"))  return !settings.pwa_login_pass[0];
    if (!strcmp(path, "/logout"))        return 1;
    if (!strcmp(path, "/logs") || !strcmp(path, "/logs/") || !strcmp(path, "/api/logs")) return 1;
    if (!strcmp(path, "/diag") || !strcmp(path, "/diag?view")) return 1;   /* no secrets in it */
    /* Boiler serial log (#64): frames + thermostat values only; port 80
     * serves the same file without login anyway. */
    if (!strcmp(path, "/ketellog") || !strcmp(path, "/ketellog?view")) return 1;
    if (!strcmp(path, "/log") || !strcmp(path, "/api/log") || !strncmp(path, "/log?", 5) || !strncmp(path, "/api/log?", 9) || !strncmp(path, "/log/", 5) || !strncmp(path, "/api/log/", 9)) return 1;
    if (!strncmp(path, "/api/v1/marketplace/", 20)) return 1;   /* app daemons post their tile state; the handler wants loopback or a session */
    /* inverter app daemon on the Toon itself; the handler refuses other peers */
    if (!strcmp(path, "/api/v1/solar/source")) return 1;
    if (!strncmp(path, "/api/v1/domoticz/device?", 24)) return 1;   /* the same: loopback only */
    /* heartbeat of the Toon that drives this Toon's boiler; the handler
     * only takes private addresses (and only the master when one is set) */
    if (!strcmp(path, "/api/v1/boiler/remote")) return 1;
    /* notifications from outside (#102): the handler wants the token and a
     * private address, not a login */
    if (!strcmp(path, "/api/notify")) return 1;
    if (!strcmp(path, "/api/doorbell")) return 1;     /* the same checks as /api/notify */
    if (!strcmp(path, "/api/sonos/say")) return 1;    /* the same checks as /api/notify (#127) */
    /* the backup: a NAS has no session; the handler wants the own network and a session or HTTP Basic */
    if (!strcmp(path, "/api/backup")) return 1;
    return 0;
}

/* Send a 302 redirect with optional Set-Cookie. */
static int send_redirect(int fd, const char * location, const char * set_cookie) {
    char hdr[512];
    int n = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 302 Found\r\n"
        "Location: %s\r\n"
        "%s%s%s"
        "Content-Length: 0\r\n"
        "Connection: close\r\n\r\n",
        location,
        set_cookie ? "Set-Cookie: " : "",
        set_cookie ? set_cookie     : "",
        set_cookie ? "\r\n"         : "");
    return sock_send_all(fd, hdr, (size_t)n);
}

/* Tiny HTML page shell — title + body — for /login and /set-password. */
static int send_html(int fd, int code, const char * status, const char * html) {
    char hdr[160];
    int hn = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 %d %s\r\nContent-Type: text/html; charset=utf-8\r\n"
        "Content-Length: %zu\r\nConnection: close\r\n\r\n",
        code, status, strlen(html));
    if (sock_send_all(fd, hdr, (size_t)hn) < 0) return -1;
    return sock_send_all(fd, html, strlen(html));
}

static const char * LOGIN_PAGE_FMT =
    "<!doctype html><html><head><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>freetoon login</title>"
    "<style>body{font-family:system-ui,sans-serif;background:#181818;color:#eee;"
    "display:flex;align-items:center;justify-content:center;min-height:100vh;margin:0}"
    "form{background:#222;padding:24px;border-radius:8px;min-width:280px}"
    "h1{margin:0 0 16px;font-size:20px}"
    "label{display:block;margin:12px 0 4px;font-size:13px;color:#aaa}"
    "input{width:100%%;padding:10px;border:1px solid #444;background:#111;color:#fff;"
    "border-radius:4px;box-sizing:border-box;font-size:14px}"
    "button{margin-top:16px;width:100%%;padding:12px;background:#3a8;color:#fff;"
    "border:0;border-radius:4px;font-size:14px;cursor:pointer}"
    "button:hover{background:#4b9}.err{color:#f77;margin-top:8px;font-size:13px}</style>"
    "</head><body><form method=POST action=/login>"
    "<h1>freetoon</h1>"
    "<label>Username</label><input name=user autofocus value=\"%s\">"
    "<label>Password</label><input name=pass type=password>"
    "<button type=submit>Sign in</button>"
    "%s"
    "</form></body></html>";

/* HTML-attribute escape (the stored username is echoed into value="..."). */
static void html_attr_esc(char * dst, size_t dstsz, const char * s) {
    size_t o = 0;
    for (; s && *s && o + 7 < dstsz; s++) {
        switch (*s) {
        case '&':  memcpy(dst + o, "&amp;", 5);  o += 5; break;
        case '<':  memcpy(dst + o, "&lt;", 4);   o += 4; break;
        case '>':  memcpy(dst + o, "&gt;", 4);   o += 4; break;
        case '"':  memcpy(dst + o, "&quot;", 6); o += 6; break;
        case '\'': memcpy(dst + o, "&#39;", 5);  o += 5; break;
        default:   dst[o++] = *s;
        }
    }
    if (dstsz) dst[o < dstsz ? o : dstsz - 1] = 0;
}

static int handle_login_get(int fd, int wrong) {
    char html[2048], user_esc[200];
    html_attr_esc(user_esc, sizeof user_esc, settings.pwa_login_user);
    snprintf(html, sizeof html, LOGIN_PAGE_FMT,
             user_esc,
             wrong ? "<div class=err>Wrong username or password.</div>" : "");
    return send_html(fd, 200, "OK", html);
}

static int handle_login_post(int fd, const char * body) {
    char user[32] = "", pass[32] = "";
    form_get(body, "user", user, sizeof user);
    form_get(body, "pass", pass, sizeof pass);
    if (strcmp(user, settings.pwa_login_user) != 0 ||
        strcmp(pass, settings.pwa_login_pass) != 0) {
        return handle_login_get(fd, 1);
    }
    /* Auth OK — mint session, set cookie, redirect home. */
    char tok[33];
    session_create(tok);
    char cookie[128];
    snprintf(cookie, sizeof cookie,
             "%s=%s; Path=/; Max-Age=%d; HttpOnly; SameSite=Lax",
             SESS_COOKIE_NAME, tok, SESS_TTL_SECONDS);
    return send_redirect(fd, "/", cookie);
}

static int handle_logout(int fd, const char * req) {
    session_end(req);
    char cookie[128];
    snprintf(cookie, sizeof cookie,
             "%s=; Path=/; Max-Age=0; HttpOnly; SameSite=Lax", SESS_COOKIE_NAME);
    return send_redirect(fd, "/login", cookie);
}

static const char * SETPASS_PAGE_FMT =
    "<!doctype html><html><head><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>freetoon — set password</title>"
    "<style>body{font-family:system-ui,sans-serif;background:#181818;color:#eee;"
    "display:flex;align-items:center;justify-content:center;min-height:100vh;margin:0}"
    "form{background:#222;padding:24px;border-radius:8px;min-width:320px}"
    "h1{margin:0 0 8px;font-size:20px}"
    "p{margin:0 0 16px;color:#aaa;font-size:13px}"
    "label{display:block;margin:12px 0 4px;font-size:13px;color:#aaa}"
    "input{width:100%%;padding:10px;border:1px solid #444;background:#111;color:#fff;"
    "border-radius:4px;box-sizing:border-box;font-size:14px}"
    "button{margin-top:16px;width:100%%;padding:12px;background:#3a8;color:#fff;"
    "border:0;border-radius:4px;font-size:14px;cursor:pointer}"
    ".err{color:#f77;margin-top:8px;font-size:13px}</style>"
    "</head><body><form method=POST action=/set-password>"
    "<h1>Set a password</h1>"
    "<p>Web access is enabled but no password is set yet. Choose one now to "
    "continue. You can change it later in Settings &rarr; Web Access.</p>"
    "<label>Username</label><input name=user value=\"%s\">"
    "<label>Password (min 8 chars)</label><input name=pass type=password autofocus>"
    "<label>Confirm</label><input name=pass2 type=password>"
    "<button type=submit>Save &amp; sign in</button>"
    "%s"
    "</form></body></html>";

static int handle_setpass_get(int fd, const char * err) {
    char html[2048], user_esc[200];
    html_attr_esc(user_esc, sizeof user_esc,
                  settings.pwa_login_user[0] ? settings.pwa_login_user : "admin");
    snprintf(html, sizeof html, SETPASS_PAGE_FMT,
             user_esc,
             err ? err : "");
    return send_html(fd, 200, "OK", html);
}

static int handle_setpass_post(int fd, const char * body) {
    /* First-run only. Changing an existing password goes through Settings
     * (authenticated); this form must never overwrite one. */
    if (settings.pwa_login_pass[0])
        return send_status(fd, 403, "Forbidden",
            "A password is already set. Change it in Settings -> Web Access.");
    char user[32] = "", pass[32] = "", pass2[32] = "";
    form_get(body, "user", user, sizeof user);
    form_get(body, "pass", pass, sizeof pass);
    form_get(body, "pass2", pass2, sizeof pass2);
    if (!user[0]) snprintf(user, sizeof user, "admin");
    /* The username is echoed back into the login page's HTML — keep it to
     * characters that need no escaping. */
    for (const char * p = user; *p; p++) {
        char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-' || c == '@'))
            return handle_setpass_get(fd, "<div class=err>Username may only contain letters, digits and . _ - @</div>");
    }
    if (strlen(pass) < 8)
        return handle_setpass_get(fd, "<div class=err>Password must be at least 8 characters.</div>");
    if (strcmp(pass, pass2) != 0)
        return handle_setpass_get(fd, "<div class=err>Passwords don't match.</div>");
    /* Persist + auto-login. */
    snprintf(settings.pwa_login_user, sizeof settings.pwa_login_user, "%s", user);
    snprintf(settings.pwa_login_pass, sizeof settings.pwa_login_pass, "%s", pass);
    settings_save();
    return handle_login_post(fd, body);
}

/* Returns 1 if dispatch may proceed with normal route handling, 0 if
 * this function already wrote the response (auth gate fired). */
static int auth_gate(int fd, const char * method, const char * path, const char * req) {
    if (!settings.pwa_login_enabled) return 1;
    if (path_is_public(path)) {
        /* Even public paths need to dispatch to their handlers — but the
         * login handlers live in dispatch() too, so we just return 1 and
         * let the route table handle them. */
        return 1;
    }
    /* If no password set, force the set-password flow. */
    if (!settings.pwa_login_pass[0]) {
        send_redirect(fd, "/set-password", NULL);
        return 0;
    }
    if (!request_is_authed(req)) {
        send_redirect(fd, "/login", NULL);
        return 0;
    }
    (void)method;
    return 1;
}

/* -------------------------------------------------------------------------
 * /api/v1 Core REST & SSE Event Stream
 * ------------------------------------------------------------------------- */

static int send_json_response(int fd, int code, const char * body) {
    size_t len = body ? strlen(body) : 0;
    char hdr[256];
    int hn = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n"
        "Access-Control-Allow-Origin: *\r\n\r\n",
        code, (code == 200) ? "OK" : "Error", len);
    if (sock_send_all(fd, hdr, hn) < 0) return -1;
    return len ? sock_send_all(fd, body, len) : 0;
}

static int handle_v1_state(int fd) {
    char buf[4096];
    canonical_state_render_full_json(buf, sizeof(buf));
    return send_json_response(fd, 200, buf);
}

static int handle_v1_thermostat_get(int fd) {
    char buf[512];
    canonical_state_render_thermostat_json(buf, sizeof(buf));
    return send_json_response(fd, 200, buf);
}

static int handle_v1_setpoint_post(int fd, const char * body) {
    float v;
    if (!extract_float(body, "value", &v)) {
        return send_json_response(fd, 400, "{\"error\":\"Missing or invalid 'value' (expected e.g. 20.5)\"}");
    }
    if (canonical_state_set_setpoint(v) != 0) {
        return send_json_response(fd, 500, "{\"error\":\"Failed to apply setpoint\"}");
    }
    return send_json_response(fd, 200, "{\"ok\":true}");
}

static int handle_v1_preset_post(int fd, const char * body) {
    int s;
    if (!extract_int(body, "state", &s)) {
        return send_json_response(fd, 400, "{\"error\":\"Missing 'state' (0=Comfort, 1=Home, 2=Sleep, 3=Away, -1=Manual)\"}");
    }
    if (canonical_state_set_preset(s) != 0) {
        return send_json_response(fd, 500, "{\"error\":\"Failed to apply preset\"}");
    }
    return send_json_response(fd, 200, "{\"ok\":true}");
}

static int handle_v1_boiler_get(int fd) {
    char buf[512];
    canonical_state_render_boiler_json(buf, sizeof(buf));
    return send_json_response(fd, 200, buf);
}

static int handle_v1_boiler_mode_post(int fd, const char * body) {
    int mode;
    if (!extract_int(body, "mode", &mode)) {
        return send_json_response(fd, 400, "{\"error\":\"Missing 'mode' (0=OpenTherm, 1=On/Off)\"}");
    }
    if (canonical_state_set_boiler_mode(mode) != 0) {
        return send_json_response(fd, 500, "{\"error\":\"Failed to set boiler mode\"}");
    }
    return send_json_response(fd, 200, "{\"ok\":true}");
}

static int handle_v1_sensors_get(int fd) {
    char buf[512];
    canonical_state_render_sensors_json(buf, sizeof(buf));
    return send_json_response(fd, 200, buf);
}

static int handle_v1_energy_live_get(int fd) {
    char buf[512];
    canonical_state_render_energy_json(buf, sizeof(buf));
    return send_json_response(fd, 200, buf);
}

static int handle_v1_events(int fd) {
    const char * hdr =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/event-stream\r\n"
        "Cache-Control: no-cache\r\n"
        "Connection: keep-alive\r\n"
        "X-Accel-Buffering: no\r\n"
        "Access-Control-Allow-Origin: *\r\n\r\n";
    if (sock_send_all(fd, hdr, strlen(hdr)) < 0) return -1;
    struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    char * buf = malloc(8192);
    char * last_therm = malloc(512);
    char * last_boiler = malloc(512);
    char * last_sensors = malloc(512);
    char * last_energy = malloc(512);
    char * cur = malloc(512);

    if (!buf || !last_therm || !last_boiler || !last_sensors || !last_energy || !cur) {
        free(buf); free(last_therm); free(last_boiler);
        free(last_sensors); free(last_energy); free(cur);
        return -1;
    }

    last_therm[0] = last_boiler[0] = last_sensors[0] = last_energy[0] = 0;

    /* Push full initial canonical state */
    int n = canonical_state_render_full_json(buf, 8192);
    if (n > 0) {
        char prefix[64];
        int pn = snprintf(prefix, sizeof(prefix), "event: state\ndata: ");
        if (sock_send_all(fd, prefix, pn) < 0 ||
            sock_send_all(fd, buf, n) < 0 ||
            sock_send_all(fd, "\n\n", 2) < 0) {
            goto cleanup;
        }
    }

    /* Baseline snapshots */
    canonical_state_render_thermostat_json(last_therm, 512);
    canonical_state_render_boiler_json(last_boiler, 512);
    canonical_state_render_sensors_json(last_sensors, 512);
    canonical_state_render_energy_json(last_energy, 512);

    int ticks = 0;
    while (1) {
        usleep(1000 * 1000); /* 1 Hz event loop */
        ticks++;

        /* Thermostat diff */
        canonical_state_render_thermostat_json(cur, 512);
        if (strcmp(cur, last_therm) != 0) {
            int en = snprintf(buf, 8192, "event: thermostat\ndata: %s\n\n", cur);
            if (sock_send_all(fd, buf, en) < 0) break;
            strcpy(last_therm, cur);
        }

        /* Boiler diff */
        canonical_state_render_boiler_json(cur, 512);
        if (strcmp(cur, last_boiler) != 0) {
            int en = snprintf(buf, 8192, "event: boiler\ndata: %s\n\n", cur);
            if (sock_send_all(fd, buf, en) < 0) break;
            strcpy(last_boiler, cur);
        }

        /* Sensors diff */
        canonical_state_render_sensors_json(cur, 512);
        if (strcmp(cur, last_sensors) != 0) {
            int en = snprintf(buf, 8192, "event: sensors\ndata: %s\n\n", cur);
            if (sock_send_all(fd, buf, en) < 0) break;
            strcpy(last_sensors, cur);
        }

        /* Energy diff */
        canonical_state_render_energy_json(cur, 512);
        if (strcmp(cur, last_energy) != 0) {
            int en = snprintf(buf, 8192, "event: energy\ndata: %s\n\n", cur);
            if (sock_send_all(fd, buf, en) < 0) break;
            strcpy(last_energy, cur);
        }

        /* Heartbeat every 10 seconds */
        if (ticks >= 10) {
            ticks = 0;
            if (sock_send_all(fd, ": keepalive\n\n", 13) < 0) break;
        }
    }

cleanup:
    free(buf);
    free(last_therm);
    free(last_boiler);
    free(last_sensors);
    free(last_energy);
    free(cur);
    return 0;
}

/* POST /api/v1/marketplace/apps/<id>/state. The path is public so the app
 * daemons on the Toon itself can post without a session; with the web login
 * on, any other peer needs a logged-in session, or every LAN host could set
 * tile texts. */
static int handle_v1_app_state_post(int fd, const char * req, const char * app_id, const char * body) {
    if (settings.pwa_login_enabled && !request_is_authed(req)) {
        struct sockaddr_in peer;
        socklen_t pl = sizeof peer;
        if (getpeername(fd, (struct sockaddr *)&peer, &pl) != 0 || peer.sin_family != AF_INET ||
            (ntohl(peer.sin_addr.s_addr) >> 24) != 127)
            return send_status(fd, 403, "Forbidden", "{\"err\":\"local or logged in only\"}");
    }
    char val[INTEG_VALUE_MAX] = "";
    char sub[INTEG_VALUE_MAX] = "";
    char alert[INTEG_VALUE_MAX] = "";
    char title[INTEG_NAME_MAX] = "";
    extract_str(body, "value", val, sizeof(val));
    extract_str(body, "subtitle", sub, sizeof(sub));
    extract_str(body, "alert", alert, sizeof(alert));
    extract_str(body, "title", title, sizeof(title));

    tile_slots_set_value(app_id, val[0] ? val : NULL, sub[0] ? sub : NULL, alert[0] ? alert : NULL);
    if (title[0]) tile_slots_set_title(app_id, title);
    return send_json_response(fd, 200, "{\"ok\":true}");
}

/* Marketplace app logs: /var/volatile/tmp/integration-<id>.log (each app's
 * daemon, from its inittab row) and integration_install.log. 1 = name is one. */
static int integ_log_name_ok(const char * n) {
    size_t l = strlen(n);
    if (l < 16 || l > 60 || strncmp(n, "integration", 11) || strcmp(n + l - 4, ".log")) return 0;
    for (const char * c = n; *c; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-' || *c == '_' || *c == '.')) return 0;
    return !strstr(n, "..");
}

static int handle_log_get(int fd, const char * path) {
    const char * filename = "toonui.log";
    char integ[64] = "";
    const char * q = strstr(path, "file=");
    if (q) {                                        /* file=integration-<id>.log */
        q += 5;
        size_t l = strcspn(q, "&");
        if (l < sizeof integ) { memcpy(integ, q, l); integ[l] = 0; }
        if (!integ_log_name_ok(integ)) integ[0] = 0;
    }
    if (integ[0]) filename = integ;
    else if (strstr(path, "toonui.log.1")) filename = "toonui.log.1";
    else if (strstr(path, "ui_launcher.log")) filename = "ui_launcher.log";
    else if (strstr(path, "x11vnc.log")) filename = "x11vnc.log";
    else if (strstr(path, "selfinstall.log")) filename = "selfinstall.log";   /* the last update (install.sh) */
    else if (strstr(path, "retoon-update.log")) filename = "retoon-update.log"; /* toon-update check / install */

    char filepath[128];
    snprintf(filepath, sizeof(filepath), "/var/volatile/tmp/%s", filename);

    FILE * f = fopen(filepath, "rb");
    if (!f) {
        snprintf(filepath, sizeof(filepath), "/tmp/%s", filename);
        f = fopen(filepath, "rb");
    }
    if (!f) return send_status(fd, 404, "Not Found", "Log file not found\n");

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);

    char hdr[384];
    int hn = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/plain; charset=utf-8\r\n"
        "Content-Disposition: inline; filename=\"%s\"\r\n"
        "Content-Length: %ld\r\n"
        "Cache-Control: no-cache\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Connection: close\r\n\r\n", filename, sz);
    if (sock_send_all(fd, hdr, hn) < 0) { fclose(f); return -1; }

    char buf[4096];
    size_t rd;
    while ((rd = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (sock_send_all(fd, buf, rd) < 0) break;
    }
    fclose(f);
    return 0;
}

/* /diag: run /mnt/data/freetoon_diag.sh now and stream its report as a
 * download (support without SSH). The same report is refreshed every minute
 * on port 80 as /freetoon-diag.txt by ui_launcher.sh, also under the stock
 * UI, so users can send one from each UI. Public like /logs: the script only
 * prints process names and a fixed set of non-secret settings. Each
 * connection has its own thread, so the few seconds it takes block nothing. */
static int handle_diag_get(int fd, int inline_view) {
    /* Via sh, so a copy without the exec bit (scp/sftp from Windows) works. */
    if (access("/mnt/data/freetoon_diag.sh", R_OK) != 0)
        return send_status(fd, 404, "Not Found", "freetoon_diag.sh is not installed\n");
    FILE * p = popen("sh /mnt/data/freetoon_diag.sh 2>&1", "r");
    if (!p) return send_status(fd, 500, "Internal Server Error", "cannot run freetoon_diag.sh\n");

    char fname[64];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(fname, sizeof fname, "freetoon-diag-%Y%m%d-%H%M.txt", &tm);

    /* No Content-Length (the size isn't known up front): the body ends when
     * the connection closes. */
    char hdr[384];
    int hn = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/plain; charset=utf-8\r\n"
        "Content-Disposition: %s; filename=\"%s\"\r\n"
        "Cache-Control: no-cache\r\n"
        "Connection: close\r\n\r\n", inline_view ? "inline" : "attachment", fname);
    if (sock_send_all(fd, hdr, hn) < 0) { pclose(p); return -1; }

    char buf[4096];
    size_t rd;
    while ((rd = fread(buf, 1, sizeof(buf), p)) > 0) {
        if (sock_send_all(fd, buf, rd) < 0) break;
    }
    pclose(p);
    return 0;
}

/* /ketellog: the boiler serial capture (#64) as a view or a download. */
static int handle_ketellog_get(int fd, int inline_view) {
    FILE * f = fopen(KETELLOG_LOG, "r");
    if (!f) return send_status(fd, 404, "Not Found", "no boiler log yet (start one first)\n");
    struct stat st;
    long sz = (fstat(fileno(f), &st) == 0) ? (long)st.st_size : 0;
    char fname[64];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(fname, sizeof fname, "freetoon-ketellog-%Y%m%d-%H%M.txt", &tm);
    /* No Content-Length: the tap may still append while we send. */
    char hdr[384];
    int hn = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/plain; charset=utf-8\r\n"
        "Content-Disposition: %s; filename=\"%s\"\r\n"
        "Cache-Control: no-cache\r\n"
        "Connection: close\r\n\r\n", inline_view ? "inline" : "attachment", fname);
    if (sock_send_all(fd, hdr, hn) < 0) { fclose(f); return -1; }
    char buf[4096];
    size_t rd;
    long sent = 0;
    while (sent < sz && (rd = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (sock_send_all(fd, buf, rd) < 0) break;
        sent += (long)rd;
    }
    fclose(f);
    return 0;
}

static int handle_logs_index_get(int fd) {
    const char * files[] = {
        "toonui.log",
        "toonui.log.1",
        "ui_launcher.log",
        "x11vnc.log",
        "selfinstall.log",     /* the last update; in RAM, gone after a restart of the Toon */
        "retoon-update.log"    /* ReToon OS updater (toon-update) output */
    };
    int nfiles = sizeof(files) / sizeof(files[0]);

    char body[20480];  /* fixed logs + app logs + the diagnose and ketel-log blocks */
    int pos = snprintf(body, sizeof(body),
        "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>FreeToon Logs</title>"
        "<style>"
        "body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;background:#0f1a2a;color:#e2e8f0;margin:0;padding:24px;line-height:1.5}"
        ".card{max-width:600px;margin:0 auto;background:#1e293b;border-radius:12px;padding:24px;box-shadow:0 4px 12px rgba(0,0,0,0.3)}"
        "h1{margin-top:0;font-size:22px;color:#38bdf8;display:flex;align-items:center;gap:10px}"
        "p{color:#94a3b8;font-size:14px;margin-bottom:20px}"
        "ul{list-style:none;padding:0;margin:0}"
        "li{display:flex;justify-content:space-between;align-items:center;padding:12px 14px;background:#0f172a;border-radius:8px;margin-bottom:10px}"
        ".fname{font-weight:600;font-family:monospace;font-size:15px;color:#f8fafc}"
        ".fsize{font-size:13px;color:#64748b;margin-left:8px}"
        ".actions{display:flex;gap:8px}"
        ".btn{background:#2563eb;color:#fff;text-decoration:none;padding:6px 14px;border-radius:6px;font-size:13px;font-weight:500;transition:background 0.2s}"
        ".btn:hover{background:#1d4ed8}"
        ".btn-sec{background:#334155;color:#e2e8f0}"
        ".btn-sec:hover{background:#475569}"
        "</style></head><body><div class=\"card\">"
        "<h1><svg width=\"24\" height=\"24\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\"><path d=\"M14 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V8z\"/><polyline points=\"14 2 14 8 20 8\"/><line x1=\"16\" y1=\"13\" x2=\"8\" y2=\"13\"/><line x1=\"16\" y1=\"17\" x2=\"8\" y2=\"17\"/><polyline points=\"10 9 9 9 8 9\"/></svg> FreeToon Logs</h1>"
        "<p>Logfiles direct vanuit het geheugen (max. 256 KB per bestand):</p><ul>");

    for (int i = 0; i < nfiles; i++) {
        char path[128];
        snprintf(path, sizeof(path), "/var/volatile/tmp/%s", files[i]);
        struct stat st;
        if (stat(path, &st) != 0) {
            snprintf(path, sizeof(path), "/tmp/%s", files[i]);
            if (stat(path, &st) != 0) st.st_size = -1;
        }

        if (st.st_size >= 0) {
            char sz_str[32];
            if (st.st_size < 1024) snprintf(sz_str, sizeof(sz_str), "%ld B", (long)st.st_size);
            else snprintf(sz_str, sizeof(sz_str), "%.1f KB", (double)st.st_size / 1024.0);

            pos += snprintf(body + pos, sizeof(body) - pos,
                "<li><div><span class=\"fname\">%s</span><span class=\"fsize\">(%s)</span></div>"
                "<div class=\"actions\"><a class=\"btn btn-sec\" href=\"/log?file=%s\" target=\"_blank\">Bekijken</a>"
                "<a class=\"btn\" href=\"/log?file=%s\" download=\"%s\">Download</a></div></li>",
                files[i], sz_str, files[i], files[i], files[i]);
        }
    }

    /* Marketplace apps (Omvormers, Verkeer, ...): their daemons' logs. */
    {
        char names[16][64];
        int nn = 0;
        DIR * d = opendir("/var/volatile/tmp");
        struct dirent * de;
        while (d && (de = readdir(d)) && nn < 16)
            if (integ_log_name_ok(de->d_name)) str_copy(names[nn++], sizeof names[0], de->d_name);
        if (d) closedir(d);
        for (int a = 1; a < nn; a++)                   /* sorted, few entries */
            for (int b = a; b > 0 && strcmp(names[b - 1], names[b]) > 0; b--) {
                char t[64];
                memcpy(t, names[b], sizeof t); memcpy(names[b], names[b - 1], sizeof t); memcpy(names[b - 1], t, sizeof t);
            }
        if (nn)
            pos += snprintf(body + pos, sizeof(body) - pos,
                "</ul><p style=\"margin-top:20px\">Apps uit Marktplaats:</p><ul>");
        for (int i = 0; i < nn && pos < (int)sizeof(body) - 600; i++) {
            char fp[128];
            struct stat st;
            str_printf(fp, sizeof fp, "/var/volatile/tmp/%s", names[i]);
            if (stat(fp, &st) != 0) continue;
            char sz_str[32];
            if (st.st_size < 1024) snprintf(sz_str, sizeof(sz_str), "%ld B", (long)st.st_size);
            else snprintf(sz_str, sizeof(sz_str), "%.1f KB", (double)st.st_size / 1024.0);
            pos += snprintf(body + pos, sizeof(body) - pos,
                "<li><div><span class=\"fname\">%s</span><span class=\"fsize\">(%s)</span></div>"
                "<div class=\"actions\"><a class=\"btn btn-sec\" href=\"/log?file=%s\" target=\"_blank\">Bekijken</a>"
                "<a class=\"btn\" href=\"/log?file=%s\" download=\"%s\">Download</a></div></li>",
                names[i], sz_str, names[i], names[i], names[i]);
        }
    }

    pos += snprintf(body + pos, sizeof(body) - pos,
        "</ul>"
        "<p style=\"margin-top:20px\">Diagnose voor support: processen, OT Bridge, ketelstatus en "
        "de laatste ketelregels uit de logs, zonder wachtwoorden. Werkt ook onder de Eneco-software: "
        "<span style=\"font-family:monospace\">http://&lt;ip-van-de-toon&gt;/freetoon-diag.txt</span> "
        "(elke minuut ververst).</p>"
        "<ul><li><div><span class=\"fname\">freetoon-diag.txt</span></div>"
        "<div class=\"actions\"><a class=\"btn btn-sec\" href=\"/diag?view\" target=\"_blank\">Bekijken</a>"
        "<a class=\"btn\" href=\"/diag\" download>Download</a></div></li></ul>");

    /* Boiler serial capture (#64): only where the tap is installed. */
    ketellog_status_t kl;
    ketellog_get_status(&kl);
    if (kl.available) {
        char state[200];
        if (kl.starting)
            snprintf(state, sizeof state, "Bezig met starten (happ_thermstat herstart, max. 1 minuut)...");
        else if (kl.active)
            snprintf(state, sizeof state, "Loopt nog %ld min, %ld kB.", kl.minutes_left, kl.log_bytes / 1024);
        else if (kl.result[0] && strncmp(kl.result, "OK", 2) && strcmp(kl.result, "stopped"))
            snprintf(state, sizeof state, "Fout: %s", kl.result);   /* script text, no user input */
        else if (kl.log_bytes > 0)
            snprintf(state, sizeof state, "Gestopt, log %ld kB.", kl.log_bytes / 1024);
        else
            snprintf(state, sizeof state, "Uit.");
        pos += snprintf(body + pos, sizeof(body) - pos,
            "<p style=\"margin-top:20px\">Ketel-log voor support: legt 60 minuten vast wat de thermostaat "
            "via de seri&euml;le lijn met de ketelmodule uitwisselt, ook na wisselen naar de Eneco-software "
            "(ophalen: <span style=\"font-family:monospace\">http://&lt;ip-van-de-toon&gt;/freetoon-ketellog.txt</span>). "
            "Starten herstart happ_thermstat even.<br><b>%s</b></p>"
            "<ul><li><div><span class=\"fname\">freetoon-ketellog.txt</span></div>"
            "<div class=\"actions\">"
            "<form method=\"post\" action=\"/ketellog/%s\" style=\"margin:0\">"
            "<button class=\"btn btn-sec\" style=\"border:0;cursor:pointer\">%s</button></form>"
            "%s</div></li></ul>",
            state, (kl.active || kl.starting) ? "stop" : "start",
            (kl.active || kl.starting) ? "Stoppen" : "Starten (60 min)",
            kl.log_bytes > 0 ? "<a class=\"btn btn-sec\" href=\"/ketellog?view\" target=\"_blank\">Bekijken</a>"
                               "<a class=\"btn\" href=\"/ketellog\" download>Download</a>" : "");
    }

    pos += snprintf(body + pos, sizeof(body) - pos,
        "<p style=\"margin-top:20px\">Koppelingen: <a href=\"/homey\" style=\"color:#38bdf8\">Homey (adres en API-sleutel)</a>"
        " &middot; <a href=\"/solar\" style=\"color:#38bdf8\">Zonnepanelen (omvormer)</a>"
        " &middot; <a href=\"/schema\" style=\"color:#38bdf8\">Schakelschema</a>"
        " &middot; <a href=\"/postnl\" style=\"color:#38bdf8\">PostNL &amp; DHL</a></p>"
        "<p style=\"margin-top:20px;text-align:center\"><a href=\"/\" class=\"btn btn-sec\">&larr; Terug naar Toon</a></p>"
        "</div></body></html>");

    char hdr[256];
    int hn = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/html; charset=utf-8\r\n"
        "Content-Length: %d\r\n"
        "Cache-Control: no-cache\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Connection: close\r\n\r\n", pos);

    if (sock_send_all(fd, hdr, hn) < 0) return -1;
    return sock_send_all(fd, body, pos);
}

/* ---------------------------------------------------------------- /homey
 * Homey address + API key from a browser (BACKLOG #28): a ~110-character key
 * is tedious on the Toon keyboard. Behind the normal login gate. The key is
 * write-only: the page shows only whether one is set.
 *
 * With the web login off, port 10081 is open to the whole LAN and any web
 * page can make the browser POST a form here. Two rules keep the key from
 * being redirected to somebody else's server:
 *   - a cross-site POST (Origin/Referer host != Host) is refused;
 *   - changing the address requires entering the key again in the same
 *     submit, so the stored key is never sent to a new address unasked. */

/* Host part of the request's Host header, or of an Origin/Referer URL. */
static int req_header(const char * req, const char * name, char * out, size_t n) {
    char pat[32];
    snprintf(pat, sizeof pat, "\n%s:", name);
    const char * h = strcasestr(req, pat);
    if (!h) return 0;
    h += strlen(pat);
    while (*h == ' ' || *h == '\t') h++;
    size_t L = strcspn(h, "\r\n");
    if (L >= n) L = n - 1;
    memcpy(out, h, L); out[L] = 0;
    return 1;
}
static void url_hostport(const char * url, char * out, size_t n) {
    const char * p = strstr(url, "://");
    p = p ? p + 3 : url;
    size_t L = strcspn(p, "/?#");
    if (L >= n) L = n - 1;
    memcpy(out, p, L); out[L] = 0;
}
static int homey_same_origin(const char * req) {
    char host[128] = "", src[256] = "", hp[128];
    if (!req_header(req, "Host", host, sizeof host)) return 0;
    if (req_header(req, "Origin", src, sizeof src)) {
        if (!strcmp(src, "null")) return 0;   /* sandboxed/opaque origin: never ours */
    } else if (!req_header(req, "Referer", src, sizeof src)) {
        return 1;   /* no Origin and no Referer: not a cross-site browser form (curl, scripts) */
    }
    url_hostport(src, hp, sizeof hp);
    return strcasecmp(hp, host) == 0;
}

static int homey_host_ok(const char * h) {
    if (!*h) return 1;   /* empty = clear */
    for (const char * p = h; *p; p++)
        if (!(isalnum((unsigned char)*p) || strchr(".:-_/[]", *p))) return 0;
    return 1;
}

static int handle_homey_get(int fd, const char * msg) {
    char host_esc[200], key[1200], cid[64], cid_esc[128], status[200];
    int has_refresh = 0;
    html_attr_esc(host_esc, sizeof host_esc, settings.homey_host);
    homey_get_key(key, sizeof key);
    homey_get_cloud(cid, sizeof cid, &has_refresh, NULL);
    html_attr_esc(cid_esc, sizeof cid_esc, cid);
    int st = homey_state.status;
    homey_lock();
    int nd = homey_state.ndev, nf = homey_state.nflow;
    homey_unlock();
    if (!settings.homey_host[0] && (key[0] || (cid[0] && has_refresh)))
        snprintf(status, sizeof status, "Uit: vul het adres (ip) van de Homey in.");
    else if (!settings.enable_homey || !settings.homey_host[0]) snprintf(status, sizeof status, "Uit.");
    else if (st == HOMEY_ST_OK)
        snprintf(status, sizeof status, "Verbonden: %d apparaten, %d flows (%lds geleden bijgewerkt).",
                 nd, nf, (long)time(NULL) - homey_state.last_ok);
    else if (st == HOMEY_ST_AUTH && cid[0] && has_refresh && homey_renew_fail() == HOMEY_RENEW_FAIL_REFRESH)
        snprintf(status, sizeof status, "Athom weigert de vernieuwsleutel. Draai tools/homey-login.sh opnieuw en plak de nieuwe vernieuwsleutel.");
    else if (st == HOMEY_ST_AUTH && cid[0] && has_refresh && homey_renew_fail() == HOMEY_RENEW_FAIL_HOMEY_ID)
        snprintf(status, sizeof status, "Athom kent deze Homey-id niet bij dit account. Gebruik de Homey-id die homey-login.sh toont.");
    else if (st == HOMEY_ST_AUTH && cid[0] && has_refresh && homey_renew_fail() == HOMEY_RENEW_FAIL_LOCAL)
        snprintf(status, sizeof status, "De Homey weigert de login. Klopt het adres, en hoort de Homey-id bij deze Homey?");
    else if (st == HOMEY_ST_AUTH)    snprintf(status, sizeof status, "API-sleutel geweigerd (verkeerde sleutel of te weinig rechten).");
    else if (st == HOMEY_ST_NOCONN)  snprintf(status, sizeof status, "Geen verbinding - controleer het adres.");
    else if (st == HOMEY_ST_BADDATA) snprintf(status, sizeof status, "Onverwacht antwoord - is dit een Homey Pro?");
    else                             snprintf(status, sizeof status, "Verbinden...");
    /* While the outcome is not known yet (just saved, or the poller is still
     * trying the new address/key), reload every 2 s until it is. */
    int refresh = settings.enable_homey && settings.homey_host[0] && st == HOMEY_ST_OFF;

    char body[8192];
    int pos = snprintf(body, sizeof body,
        "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">%s"
        "<title>FreeToon - Homey</title><style>"
        "body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;background:#0f1a2a;color:#e2e8f0;margin:0;padding:24px;line-height:1.5}"
        ".card{max-width:600px;margin:0 auto;background:#1e293b;border-radius:12px;padding:24px}"
        "h1{margin-top:0;font-size:22px;color:#38bdf8}h2{margin:20px 0 6px;font-size:16px;color:#94a3b8}p{color:#94a3b8;font-size:14px}"
        "label{display:block;margin:14px 0 4px;font-size:14px}"
        "input[type=text],input[type=password]{width:100%%;box-sizing:border-box;padding:9px;border-radius:6px;border:1px solid #334155;background:#0f172a;color:#f8fafc;font-size:15px}"
        ".btn{background:#2563eb;color:#fff;border:0;padding:9px 18px;border-radius:6px;font-size:14px;cursor:pointer;margin-top:18px;text-decoration:none;display:inline-block}"
        ".btn-sec{background:#334155;color:#e2e8f0}.st{background:#0f172a;border-radius:8px;padding:10px 14px;margin-top:18px}"
        ".msg{color:#fbbf24}</style></head><body><div class=\"card\"><h1>Homey</h1>"
        "<p>Adres en API-sleutel van een Homey Pro (2019+/2023). Een API-sleutel maak je in de Homey web-app "
        "(my.homey.app) &gt; Instellingen &gt; API-sleutels, met de rechten: apparaten bekijken en bedienen, "
        "zones bekijken, flows bekijken en starten.</p>"
        "%s%s%s"
        "<form method=\"post\" action=\"/homey\">"
        "<label>Adres (ip of ip:poort)</label>"
        "<input type=\"text\" name=\"host\" value=\"%s\" placeholder=\"192.168.1.50\" autocomplete=\"off\">"
        "<label>API-sleutel%s</label>"
        "<input type=\"password\" name=\"key\" placeholder=\"%s\" autocomplete=\"off\">"
        "<h2>Oudere Homey (Early 2016/2018, zonder API-sleutel)</h2>"
        "<p>Gebruik <code>tools/homey-login.sh</code> op een pc met Homey CLI om onderstaande twee waarden eenmalig op te halen; FreeToon vernieuwt de 24-uurs sessie daarna automatisch. "
        "Vul ook hierboven het <b>adres</b> van de Homey in: FreeToon praat daarna met de Homey in je eigen netwerk. Het veld API-sleutel blijft dan leeg.</p>"
        "<label>Homey-id</label>"
        "<input type=\"text\" name=\"homey_id\" value=\"%s\" placeholder=\"24 hex tekens\" autocomplete=\"off\">"
        "<label>Vernieuwsleutel (refresh token)%s</label>"
        "<input type=\"password\" name=\"cloud_refresh\" placeholder=\"%s\" autocomplete=\"off\">"
        "<button class=\"btn\">Opslaan + verbinden</button></form>"
        "<div class=\"st\"><b>Status:</b> %s</div>"
        "<p style=\"margin-top:20px;text-align:center\"><a href=\"/\" class=\"btn btn-sec\">&larr; Terug naar Toon</a></p>"
        "</div></body></html>",
        refresh ? "<meta http-equiv=\"refresh\" content=\"2\">" : "",
        msg ? "<p class=\"msg\">" : "", msg ? msg : "", msg ? "</p>" : "",
        host_esc,
        key[0] ? " (ingesteld - leeg laten om te houden)" : "",
        key[0] ? "********" : "API key",
        cid_esc,
        has_refresh ? " (ingesteld - leeg laten om te houden)" : "",
        has_refresh ? "********" : "refresh token",
        status);
    if (pos < 0 || pos >= (int)sizeof body) return send_status(fd, 500, "Internal Server Error", "page too large");
    char hdr[200];
    int hn = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %d\r\n"
        "Cache-Control: no-store\r\nX-Frame-Options: DENY\r\nConnection: close\r\n\r\n", pos);
    if (sock_send_all(fd, hdr, hn) < 0) return -1;
    return sock_send_all(fd, body, pos);
}

/* ---- /ha: Home Assistant address and key (backlog #123) ------------------
 * The long-lived access token is ~180 characters: pasted here instead of typed
 * on the Toon's keyboard. Same login and cross-site rule as /client. The key
 * is never sent back to the browser: empty = keep the stored one. Saving
 * first tests the address and key (GET /api/), as the Toon would use them. */
static int handle_ha_get(int fd, const char * msg, int msg_ok) {
    char host_esc[200], status[200], tok[8];
    html_attr_esc(host_esc, sizeof host_esc, settings.ha_host);
    ha_get_token(tok, sizeof tok);                 /* only "set or not" */
    if (!settings.enable_ha)
        snprintf(status, sizeof status, "Uit.");
    else if (!settings.ha_host[0] || !tok[0])
        snprintf(status, sizeof status, "Aan, maar adres of sleutel ontbreekt.");
    else if (ha_state.connected)
        snprintf(status, sizeof status, "Verbonden met Home Assistant.");
    else if (msg_ok == 2)     /* just tested and saved; the connection is being rebuilt */
        snprintf(status, sizeof status, "Verbonden met Home Assistant (zojuist getest).");
    else
        snprintf(status, sizeof status, "Aan, maar (nog) niet verbonden.");

    char body[5120];
    int pos = snprintf(body, sizeof body,
        "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>FreeToon - Home Assistant</title><style>"
        "body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;background:#0f1a2a;color:#e2e8f0;margin:0;padding:24px;line-height:1.5}"
        ".card{max-width:600px;margin:0 auto;background:#1e293b;border-radius:12px;padding:24px}"
        "h1{margin-top:0;font-size:22px;color:#38bdf8}p{color:#94a3b8;font-size:14px}"
        "label{display:block;margin:14px 0 4px;font-size:14px}"
        "input[type=text],input[type=password]{width:100%%;box-sizing:border-box;padding:9px;border-radius:6px;border:1px solid #334155;background:#0f172a;color:#f8fafc;font-size:15px}"
        ".chk{display:flex;gap:8px;align-items:center;margin-top:14px}"
        ".btn{background:#2563eb;color:#fff;border:0;padding:9px 18px;border-radius:6px;font-size:14px;cursor:pointer;margin-top:18px;text-decoration:none;display:inline-block}"
        ".btn-sec{background:#334155;color:#e2e8f0}.st{background:#0f172a;border-radius:8px;padding:10px 14px;margin-top:18px}"
        ".ok{color:#4ade80}.err{color:#f87171}</style></head><body><div class=\"card\"><h1>Home Assistant</h1>"
        "<p>Adres van Home Assistant en een sleutel (long-lived access token). Een sleutel maak je in "
        "Home Assistant via je profiel (linksonder) &gt; Beveiliging &gt; Langdurige toegangstokens &gt; "
        "Token aanmaken. Kopieer de hele sleutel en plak hem hieronder. Bij Opslaan wordt de verbinding "
        "eerst getest; alleen als die werkt, wordt er iets opgeslagen.</p>"
        "%s%s%s%s%s"
        "<form method=\"post\" action=\"/ha\">"
        "<label class=\"chk\"><input type=\"checkbox\" name=\"on\" value=\"1\"%s> Home Assistant aan</label>"
        "<label>Adres (ip:poort, of https://naam:poort)</label>"
        "<input type=\"text\" name=\"host\" value=\"%s\" placeholder=\"192.168.1.10:8123\" autocomplete=\"off\">"
        "<label>Sleutel (token)%s</label>"
        "<input type=\"password\" name=\"key\" placeholder=\"%s\" autocomplete=\"new-password\">"
        "<button class=\"btn\">Testen en opslaan</button></form>"
        "<div class=\"st\"><b>Status:</b> %s</div>"
        "<p>De rest van de Home Assistant-instellingen (deurbel, gordijnen, lampen) staat op de Toon onder "
        "Instellingen &gt; Home Assistant.</p>"
        "<p style=\"margin-top:20px;text-align:center\"><a href=\"/\" class=\"btn btn-sec\">&larr; Terug naar Toon</a></p>"
        "</div></body></html>",
        msg ? "<p class=\"" : "", msg ? (msg_ok ? "ok" : "err") : "", msg ? "\">" : "", msg ? msg : "", msg ? "</p>" : "",
        settings.enable_ha ? " checked" : "",
        host_esc,
        tok[0] ? " (ingesteld - leeg laten om te houden)" : "",
        tok[0] ? "********" : "eyJhbGciOi...",
        status);
    if (pos < 0 || pos >= (int)sizeof body) return send_status(fd, 500, "Internal Server Error", "page too large");
    char hdr[200];
    int hn = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %d\r\n"
        "Cache-Control: no-store\r\nX-Frame-Options: DENY\r\nConnection: close\r\n\r\n", pos);
    if (sock_send_all(fd, hdr, hn) < 0) return -1;
    return sock_send_all(fd, body, pos);
}

static int handle_ha_post(int fd, const char * req, const char * body) {
    if (!homey_same_origin(req))
        return send_status(fd, 403, "Forbidden", "cross-site request refused");
    char on[8] = "", host[sizeof settings.ha_host] = "", key[600] = "";
    form_get(body, "on", on, sizeof on);
    form_get(body, "host", host, sizeof host);
    form_get(body, "key", key, sizeof key);
    settings_sanitize_str(host);
    char * h = host; while (*h == ' ') h++;
    memmove(host, h, strlen(h) + 1);
    for (size_t L = strlen(host); L && host[L - 1] == ' '; ) host[--L] = 0;
    int want = on[0] != 0;

    if (want) {
        char msg[300];
        if (ha_check_login(host, key, msg, sizeof msg) != 0) {
            char m2[360];
            snprintf(m2, sizeof m2, "%s Niets opgeslagen.", msg);
            return handle_ha_get(fd, m2, 0);
        }
    }
    if (key[0] && ha_set_token(key) != 0)
        return handle_ha_get(fd, "De sleutel kon niet worden opgeslagen. Niets opgeslagen.", 0);
    settings.enable_ha = want;
    snprintf(settings.ha_host, sizeof settings.ha_host, "%s", host);
    settings_save();
    ha_start();                                   /* starts, or reconnects with the new values */
    extern int ha_mqtt_start(void);
    if (want && settings.ha_host[0] && !settings.client_mode) ha_mqtt_start();
    fprintf(stderr, "[pwa] Home Assistant saved via /ha (on %d, key %s)\n", want, key[0] ? "changed" : "kept");
    return handle_ha_get(fd, want ? "Verbinding getest en opgeslagen. Home Assistant is verbonden."
                                   : "Home Assistant uit, opgeslagen.", want ? 2 : 1);
}

/* ---- /client: Clientmodus (master Toon and its web login) ----------------
 * The same settings as Instellingen > Clientmodus on the Toon, including the
 * master check before saving (client_link_check_master); saving restarts the
 * UI, as client mode only takes effect at start-up. The password is never
 * sent back to the browser: empty = keep the stored one. */
static int handle_client_get(int fd, const char * msg, int msg_ok) {
    char host_esc[200], user_esc[200], status[240];
    html_attr_esc(host_esc, sizeof host_esc, settings.master_host);
    html_attr_esc(user_esc, sizeof user_esc, settings.master_web_user[0] ? settings.master_web_user : "admin");
    if (!settings.client_mode)
        snprintf(status, sizeof status, "Uit: deze Toon is zelf de master of staat alleen.");
    else if (!toon_state.connected)
        snprintf(status, sizeof status, "Aan, maar niet verbonden met %s.", settings.master_host);
    else if (client_link_master_is_freetoon())
        snprintf(status, sizeof status, "Verbonden met FreeToon-master %s.", settings.master_host);
    else
        snprintf(status, sizeof status, "Verbonden met %s als standaard Toon (geen FreeToon, of de login klopt niet).",
                 settings.master_host);

    char body[5120];
    int pos = snprintf(body, sizeof body,
        "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>FreeToon - Clientmodus</title><style>"
        "body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;background:#0f1a2a;color:#e2e8f0;margin:0;padding:24px;line-height:1.5}"
        ".card{max-width:600px;margin:0 auto;background:#1e293b;border-radius:12px;padding:24px}"
        "h1{margin-top:0;font-size:22px;color:#38bdf8}p{color:#94a3b8;font-size:14px}"
        "label{display:block;margin:14px 0 4px;font-size:14px}"
        "input[type=text],input[type=password]{width:100%%;box-sizing:border-box;padding:9px;border-radius:6px;border:1px solid #334155;background:#0f172a;color:#f8fafc;font-size:15px}"
        ".chk{display:flex;gap:8px;align-items:center;margin-top:14px}"
        ".btn{background:#2563eb;color:#fff;border:0;padding:9px 18px;border-radius:6px;font-size:14px;cursor:pointer;margin-top:18px;text-decoration:none;display:inline-block}"
        ".btn-sec{background:#334155;color:#e2e8f0}.st{background:#0f172a;border-radius:8px;padding:10px 14px;margin-top:18px}"
        ".ok{color:#4ade80}.err{color:#f87171}</style></head><body><div class=\"card\"><h1>Clientmodus</h1>"
        "<p>Als client toont deze Toon de thermostaat en ketel van een master-Toon en stuurt de bediening "
        "daarheen. Gebruiker en wachtwoord zijn die van Webtoegang op de master (leeg als die geen login heeft). "
        "Bij Opslaan wordt de master eerst gecontroleerd; daarna herstart de FreeToon-weergave.</p>"
        "%s%s%s%s%s"
        "<form method=\"post\" action=\"/client\">"
        "<label class=\"chk\"><input type=\"checkbox\" name=\"on\" value=\"1\"%s> Clientmodus aan</label>"
        "<label>IP-adres van de master</label>"
        "<input type=\"text\" name=\"host\" value=\"%s\" placeholder=\"192.168.1.20\" autocomplete=\"off\">"
        "<label>Web-gebruiker van de master</label>"
        "<input type=\"text\" name=\"user\" value=\"%s\" autocomplete=\"off\">"
        "<label>Web-wachtwoord van de master%s</label>"
        "<input type=\"password\" name=\"pass\" placeholder=\"%s\" autocomplete=\"new-password\">"
        "<button class=\"btn\">Opslaan</button></form>"
        "<div class=\"st\"><b>Status:</b> %s</div>"
        "<p style=\"margin-top:20px;text-align:center\"><a href=\"/\" class=\"btn btn-sec\">&larr; Terug naar Toon</a></p>"
        "</div></body></html>",
        msg ? "<p class=\"" : "", msg ? (msg_ok ? "ok" : "err") : "", msg ? "\">" : "", msg ? msg : "", msg ? "</p>" : "",
        settings.client_mode ? " checked" : "",
        host_esc, user_esc,
        settings.master_web_pass[0] ? " (ingesteld - leeg laten om te houden)" : "",
        settings.master_web_pass[0] ? "********" : "",
        status);
    if (pos < 0 || pos >= (int)sizeof body) return send_status(fd, 500, "Internal Server Error", "page too large");
    char hdr[200];
    int hn = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %d\r\n"
        "Cache-Control: no-store\r\nX-Frame-Options: DENY\r\nConnection: close\r\n\r\n", pos);
    if (sock_send_all(fd, hdr, hn) < 0) return -1;
    return sock_send_all(fd, body, pos);
}

static void * client_restart_thread(void * a) {
    (void)a;
    sleep(2);                         /* let the answer reach the browser first */
    extern void ui_request_restart(void);
    fprintf(stderr, "[pwa] client mode saved via /client - restarting the UI\n");
    ui_request_restart();
    return NULL;
}

static int handle_client_post(int fd, const char * req, const char * body) {
    if (!homey_same_origin(req))
        return send_status(fd, 403, "Forbidden", "cross-site request refused");
    char on[8] = "", host[sizeof settings.master_host] = "", user[sizeof settings.master_web_user] = "";
    char pass[sizeof settings.master_web_pass] = "";
    form_get(body, "on", on, sizeof on);
    form_get(body, "host", host, sizeof host);
    form_get(body, "user", user, sizeof user);
    form_get(body, "pass", pass, sizeof pass);
    settings_sanitize_str(host); settings_sanitize_str(user); settings_sanitize_str(pass);
    char * h = host; while (*h == ' ') h++;
    memmove(host, h, strlen(h) + 1);
    for (size_t L = strlen(host); L && host[L - 1] == ' '; ) host[--L] = 0;
    if (!user[0]) snprintf(user, sizeof user, "admin");
    if (!pass[0]) snprintf(pass, sizeof pass, "%s", settings.master_web_pass);   /* keep */
    int want = on[0] != 0;

    if (want) {
        char msg[200];
        int rc = client_link_check_master(host, user, pass, msg, sizeof msg);
        if (rc != CL_CHECK_OK && rc != CL_CHECK_STOCK) {
            char m2[260];
            snprintf(m2, sizeof m2, "%s Niets opgeslagen.", msg);
            return handle_client_get(fd, m2, 0);
        }
    }
    settings.client_mode = want;
    platform_retoon_client_set(want);   /* ReToon: kept over restarts */
    snprintf(settings.master_host, sizeof settings.master_host, "%s", host);
    snprintf(settings.master_web_user, sizeof settings.master_web_user, "%s", user);
    snprintf(settings.master_web_pass, sizeof settings.master_web_pass, "%s", pass);
    settings_save();
    pthread_t t;
    if (pthread_create(&t, NULL, client_restart_thread, NULL) == 0) pthread_detach(t);
    return handle_client_get(fd, want ? "Master gecontroleerd en opgeslagen. De FreeToon-weergave herstart nu; "
                                        "vernieuw deze pagina over een halve minuut."
                                      : "Clientmodus uit, opgeslagen. De FreeToon-weergave herstart nu.", 1);
}

static int handle_homey_post(int fd, const char * req, const char * body) {
    if (!homey_same_origin(req))
        return send_status(fd, 403, "Forbidden", "cross-site request refused");
    char host[sizeof settings.homey_host], key[1200] = "", homey_id[64] = "", cloud_refresh[1100] = "";
    if (!form_get(body, "host", host, sizeof host)) host[0] = 0;
    form_get(body, "key", key, sizeof key);
    form_get(body, "homey_id", homey_id, sizeof homey_id);
    form_get(body, "cloud_refresh", cloud_refresh, sizeof cloud_refresh);
    /* trim */
    char * h = host; while (*h == ' ') h++;
    memmove(host, h, strlen(h) + 1);
    for (size_t L = strlen(host); L && host[L - 1] == ' '; ) host[--L] = 0;

    if (!homey_host_ok(host))
        return handle_homey_get(fd, "Ongeldig adres: alleen letters, cijfers en . : - _ / [ ].");
    /* A key or a Homey-id + refresh token without an address switched Homey off without a word
     * (user report 2026-12-21: an older Homey, only the two lower fields filled in, status "Uit").
     * Both ways talk to the Homey in the home network, so the address is needed. */
    if (!host[0] && (key[0] || homey_id[0] || cloud_refresh[0]))
        return handle_homey_get(fd, "Vul ook het adres (ip) van de Homey in: FreeToon praat met de Homey in je eigen netwerk, ook bij een oudere Homey.");
    if (strcmp(host, settings.homey_host) != 0 && !key[0] && !cloud_refresh[0]) {
        char cur[1200]; homey_get_key(cur, sizeof cur);
        int has_ref = 0; homey_get_cloud(NULL, 0, &has_ref, NULL);
        if (cur[0] || has_ref)
            return handle_homey_get(fd, "Vul bij een nieuw adres ook de API-sleutel of vernieuwsleutel opnieuw in.");
    }
    if (key[0] && homey_set_key(key) != 0)
        return handle_homey_get(fd, "Dit is geen geldige API-sleutel (alleen letters, cijfers en : . _ -).");
    if ((homey_id[0] || cloud_refresh[0]) && homey_set_cloud(homey_id, cloud_refresh) != 0)
        return handle_homey_get(fd, "Ongeldige Homey-id (hex) of vernieuwsleutel.");
    snprintf(settings.homey_host, sizeof settings.homey_host, "%s", host);
    settings.enable_homey = host[0] ? 1 : 0;
    settings_save();
    if (settings.enable_homey) homey_start();   /* starts, or wakes it with the new values */
    fprintf(stderr, "[pwa] homey settings saved via web (host %s, key %s)\n",
            host[0] ? host : "-", key[0] ? "changed" : "kept");
    return send_redirect(fd, "/homey?saved", NULL);
}

/* ---------------------------------------------------------------- /agenda
 * Calendar settings in a browser: the long private .ics links are pasted
 * here instead of typed on the Toon's keyboard. Same login and cross-site
 * rule as /homey. Links one per line; webcal:// and a missing scheme become
 * https:// (as the Toon's own dialog does). */
static void html_text_esc(char * dst, size_t n, const char * s) {   /* for <textarea> */
    size_t o = 0;
    for (; s && *s && o + 6 < n; s++) {
        if (*s == '<') { memcpy(dst + o, "&lt;", 4); o += 4; }
        else if (*s == '>') { memcpy(dst + o, "&gt;", 4); o += 4; }
        else if (*s == '&') { memcpy(dst + o, "&amp;", 5); o += 5; }
        else dst[o++] = *s;
    }
    if (n) dst[o] = 0;
}

/* "Kleuren per agenda": one row per calendar set up (feed 0 = HA, 1..8 =
 * the iCal links): its host, a name and a colour (Automatisch or one of the
 * palette). Only the host of a link is shown, never its secret path. */
static const char * const CAL_COL_NAMES[CAL_PALETTE_N] = {
    "Blauw", "Groen", "Oranje", "Rood", "Paars", "Turkoois", "Roze", "Grijs",
    "Helder blauw", "Helder groen", "Geel", "Helder rood", "Helder paars", "Cyaan",
    "Helder oranje", "Wit" };

/* 1 = this calendar has a colour of its own (not Automatisch) */
static int cal_style_has(int feed) {
    char key[8];
    snprintf(key, sizeof key, "%d=", feed);
    const char * s = settings.calendar_feed_style;
    while (*s) {
        if (!strncmp(s, key, strlen(key))) return isxdigit((unsigned char)s[strlen(key)]) != 0;
        s = strchr(s, ';');
        if (!s) break;
        s++;
    }
    return 0;
}

static int agenda_feed_rows(char * out, size_t n) {
    size_t pos = 0;
    out[0] = 0;
    char urls[sizeof settings.calendar_ics_url];
    snprintf(urls, sizeof urls, "%s", settings.calendar_ics_url);
    char host[CAL_FEEDS][64];
    memset(host, 0, sizeof host);
    char * save = NULL;
    int k = 0;
    for (char * u = strtok_r(urls, "\r\n;,", &save); u && k < CAL_FEEDS - 1; u = strtok_r(NULL, "\r\n;,", &save)) {
        while (*u == ' ' || *u == '\t') u++;
        const char * h = !strncmp(u, "webcal://", 9) ? u + 9 : !strncmp(u, "https://", 8) ? u + 8
                       : !strncmp(u, "http://", 7) ? u + 7 : NULL;
        if (!h) continue;
        k++;
        size_t j = 0;
        while (h[j] && h[j] != '/' && h[j] != '?' && j < sizeof host[k] - 1) { host[k][j] = h[j]; j++; }
        host[k][j] = 0;
    }
    if (settings.calendar_ha_entity[0]) snprintf(host[0], sizeof host[0], "%s", settings.calendar_ha_entity);
    for (int f = 1; f <= CAL_FEEDS; f++) {
        int feed = f % CAL_FEEDS;                 /* the iCal links first, the HA calendar last */
        if (!host[feed][0]) continue;
        char nm[32], nme[96], he[160];
        calendar_feed_name(feed, nm, sizeof nm);
        html_attr_esc(nme, sizeof nme, nm);
        html_text_esc(he, sizeof he, host[feed]);
        int none = calendar_feed_none(feed);
        int sel = cal_style_has(feed) && !none ? calendar_feed_color_index(feed) : -1;
        int r = snprintf(out + pos, n - pos,
            "<div class=\"cf\"><span class=\"sw\" style=\"background:#%06x\"></span>"
            "<span class=\"src\">%s %s</span>"
            "<input type=\"text\" name=\"n%d\" value=\"%s\" placeholder=\"naam\" maxlength=\"24\" autocomplete=\"off\">"
            "<select name=\"c%d\"><option value=\"a\"%s>Automatisch</option><option value=\"x\"%s>Geen</option>",
            calendar_feed_color(feed), feed ? "iCal" : "HA", he, feed, nme, feed, sel < 0 && !none ? " selected" : "",
            none ? " selected" : "");
        if (r < 0 || (size_t)r >= n - pos) return -1;
        pos += (size_t)r;
        for (int c = 0; c < CAL_PALETTE_N; c++) {
            r = snprintf(out + pos, n - pos, "<option value=\"%d\"%s>%s</option>", c, sel == c ? " selected" : "",
                         CAL_COL_NAMES[c]);
            if (r < 0 || (size_t)r >= n - pos) return -1;
            pos += (size_t)r;
        }
        r = snprintf(out + pos, n - pos, "</select></div>");
        if (r < 0 || (size_t)r >= n - pos) return -1;
        pos += (size_t)r;
    }
    return (int)pos;
}

static int handle_agenda_get(int fd, const char * msg) {
    char ics[sizeof settings.calendar_ics_url * 2], ha[sizeof settings.calendar_ha_entity * 6], status[200];
    char rows[6144];                          /* on the connection thread's stack (256 KB) */
    if (agenda_feed_rows(rows, sizeof rows) < 0) rows[0] = 0;
    html_text_esc(ics, sizeof ics, settings.calendar_ics_url);
    html_attr_esc(ha, sizeof ha, settings.calendar_ha_entity);
    calendar_lock();
    int cnt = calendar_state.count, con = calendar_state.connected;
    calendar_unlock();
    if (!settings.calendar_enabled) snprintf(status, sizeof status, "Agenda staat uit.");
    else if (!settings.calendar_ics_url[0] && !settings.calendar_ha_entity[0]) snprintf(status, sizeof status, "Nog geen kalender ingesteld.");
    else if (con) snprintf(status, sizeof status, "Geladen: %d komende afspraken.", cnt);
    else snprintf(status, sizeof status, "Nog niet geladen (bezig, of de link werkt niet - zie het logboek).");
    /* just saved: reload a few times until the first fetch is in */
    int refresh = msg && settings.calendar_enabled && !con;

    char body[16384];
    int pos = snprintf(body, sizeof body,
        "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">%s"
        "<title>FreeToon - Agenda</title><style>"
        ".cf{display:flex;align-items:center;gap:8px;margin-top:8px;flex-wrap:wrap}"
        ".cf .sw{width:14px;height:28px;border-radius:3px;flex:none}"
        ".cf .src{flex:1 1 180px;font-size:13px;color:#94a3b8;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}"
        ".cf input{flex:1 1 140px;width:auto}.cf select{padding:8px;border-radius:6px;border:1px solid #334155;background:#0f172a;color:#f8fafc}"
        "body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;background:#0f1a2a;color:#e2e8f0;margin:0;padding:24px;line-height:1.5}"
        ".card{max-width:720px;margin:0 auto;background:#1e293b;border-radius:12px;padding:24px}"
        "h1{margin-top:0;font-size:22px;color:#38bdf8}p{color:#94a3b8;font-size:14px}"
        "label{display:block;margin:14px 0 4px;font-size:14px}"
        "input[type=text],input[type=number],textarea{width:100%%;box-sizing:border-box;padding:9px;border-radius:6px;border:1px solid #334155;background:#0f172a;color:#f8fafc;font-size:14px}"
        "textarea{height:150px;font-family:monospace;font-size:13px;white-space:pre;overflow-x:auto}"
        ".row{display:flex;align-items:center;gap:8px;margin-top:14px}.row label{margin:0}"
        ".btn{background:#2563eb;color:#fff;border:0;padding:9px 18px;border-radius:6px;font-size:14px;cursor:pointer;margin-top:18px;text-decoration:none;display:inline-block}"
        ".btn-sec{background:#334155;color:#e2e8f0}.st{background:#0f172a;border-radius:8px;padding:10px 14px;margin-top:18px}"
        ".msg{color:#fbbf24}</style></head><body><div class=\"card\"><h1>Agenda</h1>"
        "<p>De afspraken op de Toon komen uit iCal-links (.ics) en/of een Home Assistant-kalender. "
        "Een geheime iCal-link vind je bij Google Agenda onder Instellingen &gt; je agenda &gt; "
        "&quot;Geheim adres in iCal-indeling&quot;, bij Outlook.com onder Agenda delen &gt; ICS-link.</p>"
        "%s%s%s"
        "<form method=\"post\" action=\"/agenda\">"
        "<div class=\"row\"><input type=\"checkbox\" id=\"en\" name=\"enabled\" value=\"1\"%s><label for=\"en\">Agenda aan</label></div>"
        "<label>iCal-links (.ics), &eacute;&eacute;n per regel</label>"
        "<textarea name=\"ics\" spellcheck=\"false\" placeholder=\"https://calendar.google.com/calendar/ical/.../basic.ics\">%s</textarea>"
        "<label>Home Assistant-kalender (optioneel)</label>"
        "<input type=\"text\" name=\"ha\" value=\"%s\" placeholder=\"calendar.familie\" autocomplete=\"off\">"
        "<div class=\"row\"><input type=\"checkbox\" id=\"nt\" name=\"notify\" value=\"1\"%s><label for=\"nt\">Melding op de Toon voor een afspraak begint</label></div>"
        "<label>Hoeveel minuten van tevoren</label>"
        "<input type=\"number\" name=\"lead\" min=\"1\" max=\"1440\" value=\"%d\" style=\"max-width:140px\">"
        "<div class=\"row\"><input type=\"checkbox\" id=\"cc\" name=\"colors\" value=\"1\"%s><label for=\"cc\">"
        "Kleur per agenda (een gekleurd balkje bij elke afspraak, bij twee of meer agenda's)</label></div>"
        "%s%s%s"
        "<br><button class=\"btn\">Opslaan</button></form>"
        "<div class=\"st\"><b>Status:</b> %s</div>"
        "<p style=\"margin-top:20px;text-align:center\"><a href=\"/\" class=\"btn btn-sec\">&larr; Terug naar Toon</a></p>"
        "</div></body></html>",
        refresh ? "<meta http-equiv=\"refresh\" content=\"3\">" : "",
        msg ? "<p class=\"msg\">" : "", msg ? msg : "", msg ? "</p>" : "",
        settings.calendar_enabled ? " checked" : "",
        ics, ha,
        settings.calendar_notify_enabled ? " checked" : "",
        settings.calendar_notify_lead_min > 0 ? settings.calendar_notify_lead_min : 15,
        settings.calendar_colors ? " checked" : "",
        rows[0] ? "<p style=\"margin:8px 0 0\">Per agenda een naam en kleur (Automatisch = op volgorde). "
                  "Heb je de links hierboven gewijzigd? Sla dan eerst op.</p>" : "",
        rows, "",
        status);
    if (pos < 0 || pos >= (int)sizeof body) return send_status(fd, 500, "Internal Server Error", "page too large");
    char hdr[200];
    int hn = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %d\r\n"
        "Cache-Control: no-store\r\nX-Frame-Options: DENY\r\nConnection: close\r\n\r\n", pos);
    if (sock_send_all(fd, hdr, hn) < 0) return -1;
    return sock_send_all(fd, body, pos);
}

static int handle_agenda_post(int fd, const char * req, const char * body) {
    if (!homey_same_origin(req))
        return send_status(fd, 403, "Forbidden", "cross-site request refused");
    const char * cl = strcasestr(req, "Content-Length:");
    if (cl && strlen(body) < (size_t)atoi(cl + 15))
        return handle_agenda_get(fd, "Het formulier was te groot en is niet opgeslagen.");
    static char raw[4096];
    char ha[sizeof settings.calendar_ha_entity] = "", lead[16] = "", v[8];
    if (!form_get(body, "ics", raw, sizeof raw)) raw[0] = 0;
    form_get(body, "ha", ha, sizeof ha);
    form_get(body, "lead", lead, sizeof lead);
    /* the links, one per line: normalised, checked, duplicates dropped */
    char out[sizeof settings.calendar_ics_url] = "";
    char * save = NULL;
    for (char * u = strtok_r(raw, "\r\n", &save); u; u = strtok_r(NULL, "\r\n", &save)) {
        while (*u == ' ' || *u == '\t') u++;
        for (size_t L = strlen(u); L && (u[L - 1] == ' ' || u[L - 1] == '\t'); ) u[--L] = 0;
        if (!*u) continue;
        char url[700];
        if (!strncmp(u, "webcal://", 9)) snprintf(url, sizeof url, "https://%s", u + 9);
        else if (!strncmp(u, "http://", 7) || !strncmp(u, "https://", 8)) snprintf(url, sizeof url, "%s", u);
        else if (strchr(u, '.')) snprintf(url, sizeof url, "https://%s", u);
        else return handle_agenda_get(fd, "Een regel is geen link (begin met https://, http:// of webcal://).");
        for (const char * c = url; *c; c++)
            if ((unsigned char)*c <= ' ' || *c == '"' || *c == '\'' || *c == '<' || *c == '>' || *c == '\\' || *c == '`')
                return handle_agenda_get(fd, "Een link bevat een spatie of een teken dat niet in een link hoort.");
        if (strlen(url) > 640)
            return handle_agenda_get(fd, "Een link is langer dan 640 tekens.");
        if (strstr(out, url)) continue;
        if (strlen(out) + strlen(url) + 2 > sizeof out)
            return handle_agenda_get(fd, "Te veel of te lange links: samen mogen ze 1000 tekens zijn.");
        if (out[0]) strncat(out, "\n", sizeof out - strlen(out) - 1);
        strncat(out, url, sizeof out - strlen(out) - 1);
    }
    /* a Home Assistant entity: calendar.<name> */
    char * h = ha; while (*h == ' ') h++;
    memmove(ha, h, strlen(h) + 1);
    for (size_t L = strlen(ha); L && ha[L - 1] == ' '; ) ha[--L] = 0;
    for (const char * c = ha; *c; c++)
        if (!(islower((unsigned char)*c) || isdigit((unsigned char)*c) || *c == '_' || *c == '.'))
            return handle_agenda_get(fd, "De Home Assistant-kalender heet bijvoorbeeld calendar.familie (kleine letters, cijfers, _ en .).");
    int m = lead[0] ? atoi(lead) : 15;
    if (m < 1) m = 1;
    if (m > 1440) m = 1440;

    snprintf(settings.calendar_ics_url, sizeof settings.calendar_ics_url, "%s", out);
    snprintf(settings.calendar_ha_entity, sizeof settings.calendar_ha_entity, "%s", ha);
    settings.calendar_enabled = form_get(body, "enabled", v, sizeof v) ? 1 : 0;
    settings.calendar_notify_enabled = form_get(body, "notify", v, sizeof v) ? 1 : 0;
    settings.calendar_notify_lead_min = m;
    settings.calendar_colors = form_get(body, "colors", v, sizeof v) ? 1 : 0;
    /* per calendar a name and a colour: "<feed>=<RRGGBB>|<name>;..." (a feed
     * left on Automatisch with no name is left out) */
    {
        char style[sizeof settings.calendar_feed_style] = "";
        size_t sp = 0;
        for (int f = 0; f < CAL_FEEDS; f++) {
            char kn[8], kc[8], nm[40] = "", cv[8] = "";
            snprintf(kn, sizeof kn, "n%d", f);
            snprintf(kc, sizeof kc, "c%d", f);
            int have_n = form_get(body, kn, nm, sizeof nm);
            int have_c = form_get(body, kc, cv, sizeof cv);
            if (!have_n && !have_c) continue;
            settings_sanitize_str(nm);
            for (char * c = nm; *c; c++) if (*c == ';' || *c == '|' || *c == '=') *c = ' ';
            nm[24] = 0;
            int none = cv[0] == 'x';              /* "Geen": no bar for this calendar (stored as 000000) */
            int ci = (cv[0] >= '0' && cv[0] <= '9') ? atoi(cv) : -1;
            if (ci >= CAL_PALETTE_N) ci = -1;
            if (ci < 0 && !none && !nm[0]) continue;
            char colhex[8] = "";                  /* empty: the automatic colour */
            if (ci >= 0) snprintf(colhex, sizeof colhex, "%06x", cal_palette[ci]);
            else if (none) snprintf(colhex, sizeof colhex, "000000");
            int r = snprintf(style + sp, sizeof style - sp, "%s%d=%s|%s", sp ? ";" : "", f, colhex, nm);
            if (r > 0 && (size_t)r < sizeof style - sp) sp += (size_t)r;
        }
        snprintf(settings.calendar_feed_style, sizeof settings.calendar_feed_style, "%s", style);
    }
    settings_save();
    if (settings.calendar_enabled) calendar_refresh_async();
    int n = 0;
    for (const char * c = out; *c; c++) n += *c == '\n';
    fprintf(stderr, "[pwa] calendar settings saved via web (%d link(s), HA %s, %s)\n",
            out[0] ? n + 1 : 0, ha[0] ? ha : "-", settings.calendar_enabled ? "on" : "off");
    return send_redirect(fd, "/agenda?saved", NULL);
}

/* ---------------------------------------------------------------- /afval
 * The Afval settings on a phone or computer, for the long inputs (an iCal link, a calendar number): the waste collector
 * (a drop-down; the fields shown follow it), an own iCal link, and when the dim screen shows the next pickup. The same
 * choices as the window "Afval" on the Toon (settings_waste.c); the QR code in that window points here. */

static int afval_clean(const char * s) {          /* printable text without quotes, backslash, backtick or angle brackets */
    for (; *s; s++)
        if ((unsigned char)*s < 0x20 || *s == '"' || *s == '\\' || *s == '`' || *s == '<' || *s == '>') return 0;
    return 1;
}

static int handle_afval_get(int fd, const char * msg) {
    waste_prov_init();
    if (waste_prov_count() == 0) waste_prov_refresh_async(0);
    const size_t cap = 48000;
    char * body = (char *)malloc(cap);
    if (!body) return send_status(fd, 500, "Internal Server Error", "out of memory");
    size_t pos = 0;
#define AP(...) do { if (pos < cap) { int r_ = snprintf(body + pos, cap - pos, __VA_ARGS__); if (r_ > 0) pos += (size_t)r_; } } while (0)
    waste_fetch_status_t * st = &waste_fetch_status;
    char status[160], when[48];
    if (st->fetching) snprintf(status, sizeof status, "Ophalen...");
    else if (st->last_result == 2) snprintf(status, sizeof status, "Ophalen mislukt - controleer de gegevens.");
    else if (st->last_result == 1) {
        upd_fmt_when(st->last_ok_epoch, (long)time(NULL), 1, when, sizeof when);
        snprintf(status, sizeof status, "Bijgewerkt %s.", when);
    } else snprintf(status, sizeof status, "Nog niets opgehaald.");
    const char * sel = settings.waste_plugin[0] ? settings.waste_plugin : "33";
    AP("<!DOCTYPE html><html><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">%s"
       "<title>FreeToon - Afval</title><style>"
       "body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;background:#0f1a2a;color:#e2e8f0;margin:0;padding:24px;line-height:1.5}"
       ".card{max-width:720px;margin:0 auto;background:#1e293b;border-radius:12px;padding:24px}"
       "h1{margin-top:0;font-size:22px;color:#38bdf8}h2{font-size:16px;color:#38bdf8;margin:26px 0 0}p{color:#94a3b8;font-size:14px}"
       "label{display:block;margin:14px 0 4px;font-size:14px}"
       "input[type=text],select{width:100%%;box-sizing:border-box;padding:9px;border-radius:6px;border:1px solid #334155;background:#0f172a;color:#f8fafc;font-size:14px}"
       ".btn{background:#2563eb;color:#fff;border:0;padding:9px 18px;border-radius:6px;font-size:14px;cursor:pointer;margin-top:18px;text-decoration:none;display:inline-block}"
       ".btn-sec{background:#334155;color:#e2e8f0}.st{background:#0f172a;border-radius:8px;padding:10px 14px;margin-top:18px}.msg{color:#fbbf24}"
       "</style></head><body><div class=\"card\"><h1>Afval</h1>"
       "<p>Kies de afvalverwerker. Dat is de website van het afvalbedrijf of de gemeente, niet de naam van je gemeente. "
       "Staat die van jou er niet bij? Kies dan &quot;overige gemeentes&quot; (postcode en huisnummer) of vul een eigen iCal-link in.</p>",
       st->fetching ? "<meta http-equiv=\"refresh\" content=\"3\">" : "");
    if (msg) { char e[300]; html_text_esc(e, sizeof e, msg); AP("<p class=\"msg\">%s</p>", e); }
    AP("<form method=\"post\" action=\"/afval\"><label>Afvalverwerker</label><select name=\"plugin\" id=\"pv\" onchange=\"sw()\">"
       "<option value=\"0\" data-n=\"own\"%s>Eigen kalender-link (iCal / ICS)</option>", !strcmp(sel, "0") ? " selected" : "");
    for (int i = 0; i < waste_prov_count(); i++) {
        const waste_prov_t * pv = waste_prov_get(i);
        if (!strcmp(pv->id, "0")) continue;
        const char * n = (pv->flags & WPF_ZIP) ? "zip" : (pv->flags & WPF_ICSID) ? "ics" : (pv->flags & WPF_CITY) ? "city" : "other";
        char nm[120];
        html_text_esc(nm, sizeof nm, pv->name);
        AP("<option value=\"%s\" data-n=\"%s\"%s>%s</option>", pv->id, n, !strcmp(sel, pv->id) ? " selected" : "", nm);
    }
    if (waste_prov_count() == 0 && strcmp(sel, "0")) {
        char e[24]; html_attr_esc(e, sizeof e, sel);
        AP("<option value=\"%s\" data-n=\"other\" selected>Afvalverwerker %s (de lijst is niet beschikbaar)</option>", e, e);
    }
    AP("</select>");
    char a[300], b[300];
    html_attr_esc(a, sizeof a, settings.waste_postcode); html_attr_esc(b, sizeof b, settings.waste_housenr);
    AP("<div id=\"f-zip\"><label>Postcode</label><input type=\"text\" name=\"zip\" value=\"%s\" placeholder=\"1234AB\" autocomplete=\"off\">"
       "<label>Huisnummer</label><input type=\"text\" name=\"nr\" value=\"%s\" autocomplete=\"off\"></div>", a, b);
    html_attr_esc(a, sizeof a, settings.waste_icsid);
    AP("<div id=\"f-ics\"><label>Kalendernummer</label><input type=\"text\" name=\"icsid\" value=\"%s\" placeholder=\"1234567890123456\" autocomplete=\"off\">"
       "<p>Log in op de website van de afvalverwerker en zoek de downloadlink van je kalender. Het nummer aan het eind van de link is je "
       "kalendernummer (meestal 16 cijfers).</p></div>", a);
    html_attr_esc(a, sizeof a, settings.waste_city); html_attr_esc(b, sizeof b, settings.waste_street);
    AP("<div id=\"f-city\"><label>Plaats</label><input type=\"text\" name=\"city\" value=\"%s\" autocomplete=\"off\">"
       "<label>Straat</label><input type=\"text\" name=\"street\" value=\"%s\" autocomplete=\"off\"><p>De eerste letters van de straat zijn genoeg.</p></div>", a, b);
    char u[600];
    html_attr_esc(u, sizeof u, settings.waste_ics_url);
    AP("<div id=\"f-own\"><label>Link naar de kalender (.ics)</label><input type=\"text\" name=\"ics\" value=\"%s\" placeholder=\"https://... .ics\" autocomplete=\"off\">"
       "<p>Je afvalbedrijf of gemeente geeft meestal een link om de kalender aan je agenda toe te voegen. Vul die hier in.</p></div>"
       "<div id=\"f-other\"><p>Deze afvalverwerker vraagt iets anders: een link of een bestand dat je zelf op de Toon zet. "
       "De uitleg staat bij de instellingen op de Toon. Heb je een iCal-link? Kies dan &quot;Eigen kalender-link&quot;.</p></div>", u);
    int mode = !settings.show_dim_waste ? 0 : settings.dim_waste_lead_days <= 0 ? 1 : 2;
    AP("<h2>Meldingen ophaaldag</h2><label>Op het dimscherm tonen</label><select name=\"days\">"
       "<option value=\"n\"%s>Nooit</option><option value=\"a\"%s>Altijd</option>", mode == 0 ? " selected" : "", mode == 1 ? " selected" : "");
    for (int d = 1; d <= 7; d++)
        AP("<option value=\"%d\"%s>%d %s vooraf</option>", d, (mode == 2 && settings.dim_waste_lead_days == d) ? " selected" : "", d, d == 1 ? "dag" : "dagen");
    AP("</select><label>Vanaf en tot hoe laat (op de ophaaldag)</label><select name=\"hour\">");
    for (int h = 0; h < 24; h++) AP("<option value=\"%d\"%s>%02d:00</option>", h, settings.dim_waste_hour == h ? " selected" : "", h);
    char se[200];
    html_text_esc(se, sizeof se, status);
    AP("</select><br><button class=\"btn\">Opslaan</button></form><div class=\"st\"><b>Status:</b> %s</div>"
       "<p style=\"margin-top:20px;text-align:center\"><a href=\"/\" class=\"btn btn-sec\">&larr; Terug naar Toon</a></p></div>"
       "<script>function sw(){var o=document.getElementById('pv');var n=o.options[o.selectedIndex].getAttribute('data-n');"
       "['zip','ics','city','own','other'].forEach(function(k){document.getElementById('f-'+k).style.display=(k==n)?'block':'none';});}sw();</script>"
       "</body></html>", se);
#undef AP
    if (pos >= cap) { free(body); return send_status(fd, 500, "Internal Server Error", "page too large"); }
    char hdr[200];
    int hn = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %d\r\n"
        "Cache-Control: no-store\r\nX-Frame-Options: DENY\r\nConnection: close\r\n\r\n", (int)pos);
    int rc = sock_send_all(fd, hdr, hn);
    if (rc >= 0) rc = sock_send_all(fd, body, (int)pos);
    free(body);
    return rc;
}

static int handle_afval_post(int fd, const char * req, const char * body) {
    if (!homey_same_origin(req))
        return send_status(fd, 403, "Forbidden", "cross-site request refused");
    const char * cl = strcasestr(req, "Content-Length:");
    if (cl && strlen(body) < (size_t)atoi(cl + 15))
        return handle_afval_get(fd, "Het formulier was te groot en is niet opgeslagen.");
    char plugin[8] = "", zip[24] = "", nr[16] = "", icsid[64] = "", city[64] = "", street[64] = "", ics[400] = "", days[8] = "", hour[8] = "";
    form_get(body, "plugin", plugin, sizeof plugin);
    form_get(body, "zip", zip, sizeof zip);
    form_get(body, "nr", nr, sizeof nr);
    form_get(body, "icsid", icsid, sizeof icsid);
    form_get(body, "city", city, sizeof city);
    form_get(body, "street", street, sizeof street);
    form_get(body, "ics", ics, sizeof ics);
    form_get(body, "days", days, sizeof days);
    form_get(body, "hour", hour, sizeof hour);
    if (!afval_clean(zip) || !afval_clean(nr) || !afval_clean(icsid) || !afval_clean(city) || !afval_clean(street) || !afval_clean(ics))
        return handle_afval_get(fd, "Een veld bevat een teken dat daar niet in hoort.");
    for (const char * c = plugin; *c; c++) if (!isdigit((unsigned char)*c)) return handle_afval_get(fd, "Onbekende afvalverwerker.");
    if (!plugin[0]) return handle_afval_get(fd, "Kies een afvalverwerker.");
    waste_prov_init();
    const waste_prov_t * pv = strcmp(plugin, "0") ? waste_prov_get(waste_prov_find(plugin)) : NULL;
    unsigned flags = pv ? pv->flags : 0;
    if (strcmp(plugin, "0") && waste_prov_count() > 0 && !pv) return handle_afval_get(fd, "Onbekende afvalverwerker.");
    if (!strcmp(plugin, "0")) {
        char u[sizeof settings.waste_ics_url];
        int r = calendar_ics_normalize(ics, u, sizeof u);
        if (r == CAL_ICS_EMPTY) return handle_afval_get(fd, "Vul de link naar de kalender in.");
        if (r != CAL_ICS_OK) return handle_afval_get(fd, "Dat is geen geldige link. Begin met https://, http:// of webcal://.");
        snprintf(settings.waste_ics_url, sizeof settings.waste_ics_url, "%s", u);
    } else {
        if ((flags & WPF_ZIP) && (!zip[0] || !nr[0])) return handle_afval_get(fd, "Vul je postcode en huisnummer in.");
        if ((flags & WPF_ICSID) && !icsid[0]) return handle_afval_get(fd, "Vul het kalendernummer in.");
        if ((flags & WPF_CITY) && (!city[0] || !street[0])) return handle_afval_get(fd, "Vul de plaats en de straat in.");
        if (flags & WPF_ZIP) {
            size_t o = 0;
            for (const char * q = zip; *q && o + 1 < sizeof settings.waste_postcode; q++)
                if (*q != ' ') settings.waste_postcode[o++] = (*q >= 'a' && *q <= 'z') ? (char)(*q - 32) : *q;   /* not toupper(): a new glibc import */
            settings.waste_postcode[o] = 0;
            snprintf(settings.waste_housenr, sizeof settings.waste_housenr, "%s", nr);
        }
        if (flags & WPF_ICSID) snprintf(settings.waste_icsid, sizeof settings.waste_icsid, "%s", icsid);
        if (flags & WPF_CITY) {
            snprintf(settings.waste_city, sizeof settings.waste_city, "%s", city);
            snprintf(settings.waste_street, sizeof settings.waste_street, "%s", street);
        }
    }
    snprintf(settings.waste_plugin, sizeof settings.waste_plugin, "%s", plugin);
    if (!strcmp(days, "n")) settings.show_dim_waste = 0;
    else if (!strcmp(days, "a")) { settings.show_dim_waste = 1; settings.dim_waste_lead_days = 0; }
    else if (days[0] >= '1' && days[0] <= '7' && !days[1]) { settings.show_dim_waste = 1; settings.dim_waste_lead_days = days[0] - '0'; }
    int hh = hour[0] ? atoi(hour) : settings.dim_waste_hour;
    settings.dim_waste_hour = hh < 0 ? 0 : hh > 23 ? 23 : hh;
    settings_save();
    waste_ensure_started();
    return send_redirect(fd, "/afval?saved", NULL);
}


/* ---------------------------------------------------------------- /telegram
 * The Telegram settings on a phone or computer: the bot token cannot be pasted on the Toon, so it is typed or pasted here.
 * The same choices as the window "Telegram" (settings_telegram.c); the QR code in its tab Bot points here. The token is
 * never sent back to the browser: the page shows the bot id and the last four characters, as the window does. */

static int handle_telegram_get(int fd, const char * msg) {
    const size_t cap = 24000;
    char * body = (char *)malloc(cap);
    if (!body) return send_status(fd, 500, "Internal Server Error", "out of memory");
    size_t pos = 0;
#define TP(...) do { if (pos < cap) { int r_ = snprintf(body + pos, cap - pos, __VA_ARGS__); if (r_ > 0) pos += (size_t)r_; } } while (0)
    char st[200], se[260];
    telegram_status(st, sizeof st);
    html_text_esc(se, sizeof se, st);
    char tok[96];
    {
        const char * t = settings.telegram_token;
        const char * colon = strchr(t, ':');
        size_t len = strlen(t);
        if (!t[0]) snprintf(tok, sizeof tok, "Nog geen token ingesteld.");
        else snprintf(tok, sizeof tok, "Token ingesteld: %.*s:****%s", colon ? (int)(colon - t) : 0, t, len > 4 ? t + len - 4 : "");
    }
    TP("<!DOCTYPE html><html><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
       "<title>FreeToon - Telegram</title><style>"
       "body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;background:#0f1a2a;color:#e2e8f0;margin:0;padding:24px;line-height:1.5}"
       ".card{max-width:720px;margin:0 auto;background:#1e293b;border-radius:12px;padding:24px}"
       "h1{margin-top:0;font-size:22px;color:#38bdf8}h2{font-size:16px;color:#38bdf8;margin:26px 0 0}p{color:#94a3b8;font-size:14px}"
       "label{display:block;margin:14px 0 4px;font-size:14px}label.c{display:flex;gap:10px;align-items:center}"
       "input[type=text],input[type=password]{width:100%%;box-sizing:border-box;padding:9px;border-radius:6px;border:1px solid #334155;background:#0f172a;color:#f8fafc;font-size:14px}"
       ".btn{background:#2563eb;color:#fff;border:0;padding:9px 18px;border-radius:6px;font-size:14px;cursor:pointer;margin-top:12px;text-decoration:none;display:inline-block}"
       ".btn-sec{background:#334155;color:#e2e8f0}.btn-ok{background:#2e6e3a}.btn-bad{background:#7f2a2a}"
       ".st{background:#0f172a;border-radius:8px;padding:10px 14px;margin-top:18px}.msg{color:#fbbf24}"
       ".chat{background:#0f172a;border-radius:8px;padding:10px 14px;margin-top:8px;display:flex;gap:8px;align-items:center;flex-wrap:wrap}"
       ".chat .n{flex:1;min-width:160px}.chat small{display:block;color:#94a3b8}.chat form{margin:0}.chat .btn{margin:0;padding:7px 12px}"
       "</style></head><body><div class=\"card\"><h1>Telegram</h1>"
       "<p>Bedien de Toon en krijg meldingen via een Telegram-bot. Maak de bot met @BotFather in Telegram en zet het token hieronder.</p>");
    if (msg) { char e[300]; html_text_esc(e, sizeof e, msg); TP("<p class=\"msg\">%s</p>", e); }
    TP("<form method=\"post\" action=\"/telegram\"><input type=\"hidden\" name=\"action\" value=\"save\">"
       "<label class=\"c\"><input type=\"checkbox\" name=\"on\" value=\"1\"%s> Inschakelen</label>"
       "<label>Token van @BotFather</label><input type=\"password\" name=\"token\" placeholder=\"123456789:AAH...\" autocomplete=\"off\">"
       "<p>%s Laat het veld leeg om het token te houden.</p>"
       "<h2>Meldingen sturen bij</h2>"
       "<label class=\"c\"><input type=\"checkbox\" name=\"a1\" value=\"1\"%s> Ketelstoring (OpenTherm)</label>"
       "<label class=\"c\"><input type=\"checkbox\" name=\"a2\" value=\"1\"%s> Lage waterdruk (&lt; 0,8 bar)</label>"
       "<label class=\"c\"><input type=\"checkbox\" name=\"a4\" value=\"1\"%s> Thermostaat niet bereikbaar</label>"
       "<button class=\"btn\">Opslaan</button></form>",
       settings.telegram_enabled ? " checked" : "", tok,
       (settings.telegram_alerts & TG_ALERT_BOILER) ? " checked" : "",
       (settings.telegram_alerts & TG_ALERT_PRESSURE) ? " checked" : "",
       (settings.telegram_alerts & TG_ALERT_OFFLINE) ? " checked" : "");
    tg_chat_t chats[TG_MAX_CHATS];
    int n = telegram_get_chats(chats, TG_MAX_CHATS);
    TP("<h2>Chats</h2>");
    if (n == 0) TP("<p>Nog geen chats. Stuur /start naar je bot in Telegram: de chat verschijnt hier om goed te keuren.</p>");
    for (int pass = 0; pass < 3; pass++)
        for (int i = 0; i < n; i++) {
            int want = pass == 0 ? TG_CHAT_PENDING : pass == 1 ? TG_CHAT_ALLOWED : TG_CHAT_DENIED;
            if (chats[i].state != want) continue;
            char nm[160];
            html_text_esc(nm, sizeof nm, chats[i].name);
            const char * stt = want == TG_CHAT_PENDING ? "wacht op goedkeuring" : want == TG_CHAT_ALLOWED ? (chats[i].alerts ? "toegestaan, meldingen aan" : "toegestaan, meldingen uit") : "geweigerd";
            TP("<div class=\"chat\"><div class=\"n\">%s<small>%lld - %s</small></div>", nm, chats[i].id, stt);
#define CB(act, cls, txt) TP("<form method=\"post\" action=\"/telegram\"><input type=\"hidden\" name=\"action\" value=\"chat\">" \
                             "<input type=\"hidden\" name=\"id\" value=\"%lld\"><input type=\"hidden\" name=\"do\" value=\"" act "\">" \
                             "<button class=\"btn " cls "\">" txt "</button></form>", chats[i].id)
            if (want == TG_CHAT_PENDING) { CB("deny", "btn-bad", "Weigeren"); CB("allow", "btn-ok", "Toestaan"); }
            else if (want == TG_CHAT_ALLOWED) {
                if (chats[i].alerts) CB("alerts_off", "btn-sec", "Meldingen uit"); else CB("alerts_on", "btn-sec", "Meldingen aan");
                CB("remove", "btn-bad", "Verwijderen");
            } else { CB("allow", "btn-sec", "Toch toestaan"); CB("remove", "btn-bad", "Verwijderen"); }
#undef CB
            TP("</div>");
        }
    TP("<form method=\"post\" action=\"/telegram\"><input type=\"hidden\" name=\"action\" value=\"test\"><button class=\"btn btn-sec\">Testmelding sturen</button></form>"
       "<div class=\"st\"><b>Status:</b> %s</div>"
       "<p style=\"margin-top:20px;text-align:center\"><a href=\"/\" class=\"btn btn-sec\">&larr; Terug naar Toon</a></p></div></body></html>", se);
#undef TP
    if (pos >= cap) { free(body); return send_status(fd, 500, "Internal Server Error", "page too large"); }
    char hdr[200];
    int hn = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %d\r\n"
        "Cache-Control: no-store\r\nX-Frame-Options: DENY\r\nConnection: close\r\n\r\n", (int)pos);
    int rc = sock_send_all(fd, hdr, hn);
    if (rc >= 0) rc = sock_send_all(fd, body, (int)pos);
    free(body);
    return rc;
}

static int handle_telegram_post(int fd, const char * req, const char * body) {
    if (!homey_same_origin(req))
        return send_status(fd, 403, "Forbidden", "cross-site request refused");
    char action[16] = "";
    form_get(body, "action", action, sizeof action);
    if (!strcmp(action, "save")) {
        char token[96] = "", on[4] = "", a1[4] = "", a2[4] = "", a4[4] = "";
        form_get(body, "token", token, sizeof token);
        form_get(body, "on", on, sizeof on);
        form_get(body, "a1", a1, sizeof a1); form_get(body, "a2", a2, sizeof a2); form_get(body, "a4", a4, sizeof a4);
        if (!afval_clean(token) || strchr(token, ' '))
            return handle_telegram_get(fd, "Het token bevat een teken dat daar niet in hoort.");
        if (token[0] && (!strchr(token, ':') || strlen(token) >= sizeof settings.telegram_token))
            return handle_telegram_get(fd, "Vul het hele token in, bijvoorbeeld 123456789:AAH...");
        settings.telegram_alerts = (a1[0] ? TG_ALERT_BOILER : 0) | (a2[0] ? TG_ALERT_PRESSURE : 0) | (a4[0] ? TG_ALERT_OFFLINE : 0);
        if (token[0]) { telegram_set_token(token); if (!on[0] && !settings.telegram_enabled) on[0] = '1'; }
        telegram_set_enabled(on[0] ? 1 : 0);
        settings_save();
        fprintf(stderr, "[pwa] telegram settings saved via web (%s)\n", token[0] ? "new token" : "token kept");
        return send_redirect(fd, "/telegram?saved", NULL);
    }
    if (!strcmp(action, "chat")) {
        char id[24] = "", dd[16] = "";
        form_get(body, "id", id, sizeof id);
        form_get(body, "do", dd, sizeof dd);
        long long cid = strtoll(id, NULL, 10);
        if (cid == 0) return handle_telegram_get(fd, "Onbekende chat.");
        if (!strcmp(dd, "allow")) telegram_chat_set_state(cid, TG_CHAT_ALLOWED);
        else if (!strcmp(dd, "deny")) telegram_chat_set_state(cid, TG_CHAT_DENIED);
        else if (!strcmp(dd, "alerts_on")) telegram_chat_set_alerts(cid, 1);
        else if (!strcmp(dd, "alerts_off")) telegram_chat_set_alerts(cid, 0);
        else if (!strcmp(dd, "remove")) telegram_chat_remove(cid);
        else return handle_telegram_get(fd, "Onbekende actie.");
        return send_redirect(fd, "/telegram?done", NULL);
    }
    if (!strcmp(action, "test")) {
        int n = telegram_send_test();
        return send_redirect(fd, n > 0 ? "/telegram?tested" : "/telegram?notested", NULL);
    }
    return handle_telegram_get(fd, "Onbekende actie.");
}


/* ---------------------------------------------------------------- /foto
 * The user's own photo for behind the dim screen (#165, wallpaper.h). The browser cuts the photo to the size of this Toon's
 * screen and sends only that, as a JPEG: a 5 MB phone photo, a PNG or a HEIC is no problem then. */

static int handle_foto_get(int fd, const char * msg) {
    const size_t cap = 9000;
    char * body = malloc(cap), have[900] = "";
    if (!body) return send_status(fd, 500, "Internal Server Error", "out of memory");
    if (wallpaper_own_path(NULL, 0))
        snprintf(have, sizeof have,
            "<h2>Je foto op de Toon</h2><img class=\"p\" src=\"/api/dimphoto?%u\" alt=\"Je eigen foto\">"
            "<form method=\"post\" action=\"/foto\"><input type=\"hidden\" name=\"action\" value=\"delete\">"
            "<button class=\"btn btn-bad\">Verwijderen</button></form>", (unsigned)time(NULL));
    int n = snprintf(body, cap,
        "<!DOCTYPE html><html lang=\"nl\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>FreeToon - Foto</title><style>"
        "body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;background:#0f1a2a;color:#e2e8f0;margin:0;padding:24px;line-height:1.5}"
        ".card{max-width:720px;margin:0 auto;background:#1e293b;border-radius:12px;padding:24px}"
        "h1{margin-top:0;font-size:22px;color:#38bdf8}h2{font-size:16px;color:#38bdf8;margin:26px 0 8px}p{color:#94a3b8;font-size:14px}"
        ".btn{background:#2563eb;color:#fff;border:0;padding:11px 18px;border-radius:6px;font-size:15px;cursor:pointer;margin-top:12px;text-decoration:none;display:inline-block}"
        ".btn-sec{background:#334155;color:#e2e8f0}.btn-ok{background:#2e6e3a}.btn-bad{background:#7f2a2a}.msg{color:#fbbf24;min-height:1.5em}"
        "canvas,img.p{width:100%%;border-radius:8px;display:block;background:#000}canvas{touch-action:none;cursor:move}"
        "input[type=range]{width:100%%;margin-top:14px}#ed{display:none;margin-top:16px}input[type=file]{display:none}"
        "</style></head><body><div class=\"card\"><h1>Foto achter het dimscherm</h1>"
        "<p>Kies een foto. Hij gaat rechtstreeks naar je Toon en blijft daar. De Toon maakt hem vanzelf donkerder, zodat je de klok goed kunt lezen.</p>"
        "<label class=\"btn\">Foto kiezen<input type=\"file\" id=\"f\" accept=\"image/*\"></label>"
        "<div id=\"ed\"><canvas id=\"c\" width=\"%d\" height=\"%d\"></canvas>"
        "<p>Versleep de foto om hem te verschuiven. Met de schuif maak je hem groter.</p>"
        "<input type=\"range\" id=\"z\" min=\"1\" max=\"4\" step=\"0.02\" value=\"1\" aria-label=\"Vergroten\">"
        "<button class=\"btn btn-ok\" id=\"s\">Naar de Toon sturen</button></div>"
        "<p class=\"msg\" id=\"m\">%s</p>%s"
        "<p style=\"margin-top:20px;text-align:center\"><a href=\"/\" class=\"btn btn-sec\">&larr; Terug naar Toon</a></p></div><script>"
        "const $=i=>document.getElementById(i),c=$('c'),g=c.getContext('2d'),W=c.width,H=c.height;let im=null,px=.5,py=.5,d=null;"
        "function sz(){const k=Math.max(W/im.naturalWidth,H/im.naturalHeight)*$('z').value;return[W/k,H/k]}"
        "function draw(){const[w,h]=sz();g.fillStyle='#000';g.fillRect(0,0,W,H);g.imageSmoothingQuality='high';"
        "g.drawImage(im,(im.naturalWidth-w)*px,(im.naturalHeight-h)*py,w,h,0,0,W,H)}"
        "$('f').onchange=e=>{const f=e.target.files[0];if(!f)return;const i=new Image();$('m').textContent='';"
        "i.onload=()=>{im=i;px=py=.5;$('z').value=1;$('ed').style.display='block';draw()};"
        "i.onerror=()=>{$('m').textContent='Deze foto kan je browser niet lezen. Probeer een andere.'};i.src=URL.createObjectURL(f)};"
        "$('z').oninput=()=>im&&draw();"
        "c.onpointerdown=e=>{d=[e.clientX,e.clientY];c.setPointerCapture(e.pointerId)};c.onpointerup=c.onpointercancel=()=>{d=null};"
        "c.onpointermove=e=>{if(!d||!im)return;const[w,h]=sz(),r=c.getBoundingClientRect(),X=im.naturalWidth-w,Y=im.naturalHeight-h,L=v=>Math.min(1,Math.max(0,v));"
        "if(X>1)px=L(px-(e.clientX-d[0])*w/r.width/X);if(Y>1)py=L(py-(e.clientY-d[1])*h/r.height/Y);d=[e.clientX,e.clientY];draw()};"
        "$('s').onclick=()=>{const b=$('s'),no=t=>{b.disabled=false;$('m').textContent=t};b.disabled=true;$('m').textContent='Bezig met sturen...';"
        "c.toBlob(p=>fetch('/api/dimphoto',{method:'POST',headers:{'Content-Type':'image/jpeg'},body:p}).then(r=>r.json())"
        ".then(j=>{if(j.ok)location.href='/foto?saved';else no(j.error)}).catch(()=>no('Sturen is niet gelukt. Ben je nog ingelogd en is de Toon bereikbaar?')),'image/jpeg',.86)};"
        "</script></body></html>",
        DISP_HOR, DISP_VER, msg ? msg : "", have);
    int rc = n > 0 && (size_t)n < cap ? send_html(fd, 200, "OK", body) : send_status(fd, 500, "Internal Server Error", "page too large");
    free(body);
    return rc;
}

static int handle_foto_post(int fd, const char * req, const char * body) {
    char action[16] = "";
    if (!homey_same_origin(req)) return send_status(fd, 403, "Forbidden", "cross-site request refused");
    form_get(body, "action", action, sizeof action);
    if (strcmp(action, "delete") != 0) return handle_foto_get(fd, "Onbekende actie.");
    wallpaper_own_delete();
    return send_redirect(fd, "/foto?gone", NULL);
}

/* GET /api/dimphoto: the own photo, for the page above. */
static int handle_dimphoto_get(int fd) {
    char p[300], buf[4096], hdr[200];
    struct stat st;
    FILE * f = wallpaper_own_path(p, sizeof p) && stat(p, &st) == 0 ? fopen(p, "rb") : NULL;
    if (!f) return send_status(fd, 404, "Not Found", "no photo");
    int hn = snprintf(hdr, sizeof hdr, "HTTP/1.1 200 OK\r\nContent-Type: image/jpeg\r\nContent-Length: %ld\r\n"
                      "Cache-Control: no-store\r\nConnection: close\r\n\r\n", (long)st.st_size);
    int rc = sock_send_all(fd, hdr, hn);
    for (size_t k; rc >= 0 && (k = fread(buf, 1, sizeof buf, f)) > 0; ) rc = sock_send_all(fd, buf, k);
    fclose(f);
    return rc;
}

/* POST /api/dimphoto: a JPEG as the body, so not a text request: conn_thread() calls this as soon as the headers are in.
 * `req` holds them and the first `extra` bytes of the photo, at `data`. */
#define DIMPHOTO_POST "POST /api/dimphoto "
static int handle_dimphoto_post(int fd, char * req, char * data, size_t extra) {
    const char * why = NULL;
    data[-2] = 0;                                    /* the headers are text up to here */
    if (!auth_gate(fd, "POST", "/api/dimphoto", req)) return 0;
    if (!homey_same_origin(req)) return send_status(fd, 403, "Forbidden", "cross-site request refused");
    const char * cl = strcasestr(req, "Content-Length:");
    long need = cl ? atol(cl + 15) : 0;
    if (need <= 0) return send_json_response(fd, 411, "{\"ok\":false,\"error\":\"Geen foto ontvangen.\"}");
    if (need > WALL_OWN_MAX) return send_json_response(fd, 413, "{\"ok\":false,\"error\":\"De foto is te groot (hoogstens 2 MB).\"}");
    char tmp[80], buf[4096];
#ifdef SIM
    snprintf(tmp, sizeof tmp, "/tmp/toonui_dimphoto_%d_%d", (int)getpid(), fd);
#else
    snprintf(tmp, sizeof tmp, "/var/volatile/tmp/toonui_dimphoto_%d", fd);
#endif
    FILE * f = fopen(tmp, "wb");
    long have = (long)extra > need ? need : (long)extra;
    int ok = f && fwrite(data, 1, (size_t)have, f) == (size_t)have;
    while (ok && have < need) {
        size_t want = (size_t)(need - have) < sizeof buf ? (size_t)(need - have) : sizeof buf;
        ssize_t k = recv(fd, buf, want, 0);
        if (k <= 0) { why = "De foto kwam niet helemaal aan. Probeer het nog eens."; break; }
        ok = fwrite(buf, 1, (size_t)k, f) == (size_t)k;
        have += k;
    }
    if (f && fclose(f) != 0) ok = 0;
    if (!ok) why = "Er is te weinig ruimte op de Toon.";
    if (why) unlink(tmp);
    else {
        int rc = wallpaper_own_save(tmp);
        if (rc == -1) why = "Dit is geen foto die de Toon kan lezen (alleen een gewone JPEG).";
        if (rc == -2) why = "De Toon kon de foto niet opslaan. Probeer het nog eens.";
    }
    fprintf(stderr, "[pwa] own photo for the dim screen, %ld KB: %s\n", have / 1024, why ? "refused" : "stored");
    if (!why) return send_json_response(fd, 200, "{\"ok\":true}");
    char out[200];
    snprintf(out, sizeof out, "{\"ok\":false,\"error\":\"%s\"}", why);
    return send_json_response(fd, 400, out);
}


/* ---------------------------------------------------------------- /postnl
 * PostNL & DHL settings page — lets the user paste credentials from a
 * browser/password manager into /mnt/data/integrations/postnl/postnl.conf.
 * Up to two PostNL and two DHL accounts (app 1.2.0): account 2 is stored as
 * username2= / password2= / dhl_username2= / dhl_password2=. Saving keeps
 * every line the page does not know, so a newer app's keys survive. */
#define POSTNL_CONF_DIR  "/mnt/data/integrations/postnl"
#define POSTNL_CONF_FILE POSTNL_CONF_DIR "/postnl.conf"
#define POSTNL_TRIG_FILE POSTNL_CONF_DIR "/reload.trig"
#define POSTNL_STAT_FILE POSTNL_CONF_DIR "/state.json"

typedef struct {
    char user[128];
    char pass[128];
    char dhl_user[128];
    char dhl_pass[128];
    char user2[128];
    char pass2[128];
    char dhl_user2[128];
    char dhl_pass2[128];
    char other[1024];            /* lines of the file this page does not edit */
    int  interval;
    int  months;
    int  custom_name;
    int  notify;
} postnl_web_cfg_t;

static void postnl_web_load(postnl_web_cfg_t * c) {
    memset(c, 0, sizeof *c);
    c->interval = 120;
    c->months = 1;
    c->custom_name = 1;
    FILE * f = fopen(POSTNL_CONF_FILE, "r");
    if (!f) return;
    char line[320];
    while (fgets(line, sizeof line, f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = 0;
        if (!strncmp(line, "username=", 9)) str_copy(c->user, sizeof c->user, line + 9);
        else if (!strncmp(line, "password=", 9)) str_copy(c->pass, sizeof c->pass, line + 9);
        else if (!strncmp(line, "dhl_username=", 13)) str_copy(c->dhl_user, sizeof c->dhl_user, line + 13);
        else if (!strncmp(line, "dhl_password=", 13)) str_copy(c->dhl_pass, sizeof c->dhl_pass, line + 13);
        else if (!strncmp(line, "username2=", 10)) str_copy(c->user2, sizeof c->user2, line + 10);
        else if (!strncmp(line, "password2=", 10)) str_copy(c->pass2, sizeof c->pass2, line + 10);
        else if (!strncmp(line, "dhl_username2=", 14)) str_copy(c->dhl_user2, sizeof c->dhl_user2, line + 14);
        else if (!strncmp(line, "dhl_password2=", 14)) str_copy(c->dhl_pass2, sizeof c->dhl_pass2, line + 14);
        else if (!strncmp(line, "interval=", 9)) {
            int v = atoi(line + 9);
            c->interval = (v < 20) ? 20 : (v > 1440 ? 1440 : v);
        } else if (!strncmp(line, "history_months=", 15)) {
            int v = atoi(line + 15);
            c->months = (v < 1) ? 1 : (v > 24 ? 24 : v);
        } else if (!strncmp(line, "custom_name=", 12)) {
            c->custom_name = atoi(line + 12) ? 1 : 0;
        } else if (!strncmp(line, "notify=", 7)) {
            c->notify = atoi(line + 7) ? 1 : 0;
        } else if (line[0]) {
            size_t ol = strlen(c->other);
            if (ol + len + 2 < sizeof c->other) snprintf(c->other + ol, sizeof c->other - ol, "%s\n", line);
        }
    }
    fclose(f);
}

static void postnl_strip_nl(char * s) {
    for (char * p = s; *p; p++) if (*p == '\r' || *p == '\n') *p = ' ';
}

static int handle_postnl_get(int fd, const char * msg) {
    postnl_web_cfg_t c;
    postnl_web_load(&c);

    char eu[256], edu[256], eu2[256], edu2[256], status[256] = "Nog geen gegevens opgehaald.";
    html_attr_esc(eu, sizeof eu, c.user);
    html_attr_esc(edu, sizeof edu, c.dhl_user);
    html_attr_esc(eu2, sizeof eu2, c.user2);
    html_attr_esc(edu2, sizeof edu2, c.dhl_user2);

    FILE * sf = fopen(POSTNL_STAT_FILE, "r");
    if (sf) {
        char sbuf[512];
        size_t n = fread(sbuf, 1, sizeof sbuf - 1, sf);
        sbuf[n] = 0;
        fclose(sf);
        char lu[64] = "", failed[100] = "", efailed[200];
        int err = 0;
        extract_str(sbuf, "lastupdate", lu, sizeof lu);
        extract_str(sbuf, "failed", failed, sizeof failed);   /* app 1.2.0: accounts that failed */
        html_attr_esc(efailed, sizeof efailed, failed);
        const char * ep = strstr(sbuf, "\"error\":");
        if (ep) err = atoi(ep + 8);
        if (err) snprintf(status, sizeof status, "Fout bij ophalen (controleer inloggegevens).");
        else if (lu[0] && failed[0]) snprintf(status, sizeof status, "Laatste update: %s. Inloggen mislukt bij: %s.", lu, efailed);
        else if (lu[0]) snprintf(status, sizeof status, "Laatste update: %s", lu);
    }

    char body[12288];
    int pos = snprintf(body, sizeof body,
        "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>FreeToon - PostNL &amp; DHL</title><style>"
        "body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;background:#0f1a2a;color:#e2e8f0;margin:0;padding:24px;line-height:1.5}"
        ".card{max-width:620px;margin:0 auto;background:#1e293b;border-radius:12px;padding:24px}"
        "h1{margin-top:0;font-size:22px;color:#fb923c}h2{font-size:16px;color:#38bdf8;margin:20px 0 6px}"
        "p{color:#94a3b8;font-size:14px}label{display:block;margin:10px 0 4px;font-size:14px}"
        "input[type=text],input[type=password],input[type=number]{width:100%%;box-sizing:border-box;padding:9px;border-radius:6px;border:1px solid #334155;background:#0f172a;color:#f8fafc;font-size:14px}"
        ".row{display:flex;align-items:center;gap:8px;margin-top:12px}.row label{margin:0}"
        ".grid{display:grid;grid-template-columns:1fr 1fr;gap:12px}"
        ".btn{background:#ea580c;color:#fff;border:0;padding:10px 20px;border-radius:6px;font-size:14px;cursor:pointer;margin-top:18px;text-decoration:none;display:inline-block}"
        ".btn-sec{background:#334155;color:#e2e8f0}.st{background:#0f172a;border-radius:8px;padding:10px 14px;margin-top:18px}"
        ".msg{color:#4ade80;font-weight:500}</style></head><body><div class=\"card\">"
        "<h1>PostNL &amp; DHL Pakketten</h1>"
        "<p>Vul hieronder uw Mijn PostNL en/of Mijn DHL accountgegevens in, van elk maximaal twee accounts; "
        "de pakketten van alle accounts staan samen in de lijst. "
        "Laat een wachtwoord op <code>********</code> staan om het huidige wachtwoord te behouden. "
        "Maak het e-mailadres leeg om een account weg te halen.</p>"
        "%s%s%s"
        "<form method=\"post\" action=\"/postnl\">"
        "<h2>PostNL</h2>"
        "<label>PostNL E-mailadres</label>"
        "<input type=\"text\" name=\"username\" value=\"%s\" autocomplete=\"email\">"
        "<label>PostNL Wachtwoord</label>"
        "<input type=\"password\" name=\"password\" value=\"%s\" autocomplete=\"current-password\">"
        "<h2>PostNL, tweede account (optioneel)</h2>"
        "<label>PostNL E-mailadres</label>"
        "<input type=\"text\" name=\"username2\" value=\"%s\" autocomplete=\"off\">"
        "<label>PostNL Wachtwoord</label>"
        "<input type=\"password\" name=\"password2\" value=\"%s\" autocomplete=\"new-password\">"
        "<h2>DHL (optioneel)</h2>"
        "<label>DHL E-mailadres</label>"
        "<input type=\"text\" name=\"dhl_username\" value=\"%s\" autocomplete=\"email\">"
        "<label>DHL Wachtwoord</label>"
        "<input type=\"password\" name=\"dhl_password\" value=\"%s\" autocomplete=\"current-password\">"
        "<h2>DHL, tweede account (optioneel)</h2>"
        "<label>DHL E-mailadres</label>"
        "<input type=\"text\" name=\"dhl_username2\" value=\"%s\" autocomplete=\"off\">"
        "<label>DHL Wachtwoord</label>"
        "<input type=\"password\" name=\"dhl_password2\" value=\"%s\" autocomplete=\"new-password\">"
        "<h2>Opties</h2>"
        "<div class=\"grid\">"
        "<div><label>Interval (min, 20-1440)</label>"
        "<input type=\"number\" name=\"interval\" min=\"20\" max=\"1440\" value=\"%d\"></div>"
        "<div><label>Historie (maanden, 1-24)</label>"
        "<input type=\"number\" name=\"history_months\" min=\"1\" max=\"24\" value=\"%d\"></div>"
        "</div>"
        "<div class=\"row\"><input type=\"checkbox\" id=\"cn\" name=\"custom_name\" value=\"1\"%s>"
        "<label for=\"cn\">Eigen pakketnaam tonen (indien beschikbaar)</label></div>"
        "<div class=\"row\"><input type=\"checkbox\" id=\"nt\" name=\"notify\" value=\"1\"%s>"
        "<label for=\"nt\">Pop-up melding op Toon bij nieuw pakket</label></div>"
        "<button class=\"btn\">Opslaan</button></form>"
        "<div class=\"st\"><b>Status:</b> %s</div>"
        "<p style=\"margin-top:20px;text-align:center\"><a href=\"/\" class=\"btn btn-sec\">&larr; Terug naar Toon</a></p>"
        "</div></body></html>",
        msg ? "<p class=\"msg\">" : "", msg ? msg : "", msg ? "</p>" : "",
        eu, c.pass[0] ? "********" : "",
        eu2, c.pass2[0] ? "********" : "",
        edu, c.dhl_pass[0] ? "********" : "",
        edu2, c.dhl_pass2[0] ? "********" : "",
        c.interval, c.months,
        c.custom_name ? " checked" : "",
        c.notify ? " checked" : "",
        status);
    if (pos < 0 || pos >= (int)sizeof body) return send_status(fd, 500, "Internal Server Error", "page too large");
    char hdr[200];
    int hn = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %d\r\n"
        "Cache-Control: no-store\r\nX-Frame-Options: DENY\r\nConnection: close\r\n\r\n", pos);
    if (sock_send_all(fd, hdr, hn) < 0) return -1;
    return sock_send_all(fd, body, pos);
}

static int handle_postnl_post(int fd, const char * req, const char * body) {
    if (!homey_same_origin(req))
        return send_status(fd, 403, "Forbidden", "cross-site request refused");
    postnl_web_cfg_t c;
    postnl_web_load(&c);

    char tmp[128], iv[16] = "", hm[16] = "", v[8] = "";
    if (form_get(body, "username", tmp, sizeof tmp)) {
        postnl_strip_nl(tmp);
        snprintf(c.user, sizeof c.user, "%s", tmp);
    }
    if (form_get(body, "password", tmp, sizeof tmp)) {
        postnl_strip_nl(tmp);
        if (strcmp(tmp, "********") != 0) snprintf(c.pass, sizeof c.pass, "%s", tmp);
    }
    if (form_get(body, "dhl_username", tmp, sizeof tmp)) {
        postnl_strip_nl(tmp);
        snprintf(c.dhl_user, sizeof c.dhl_user, "%s", tmp);
    }
    if (form_get(body, "dhl_password", tmp, sizeof tmp)) {
        postnl_strip_nl(tmp);
        if (strcmp(tmp, "********") != 0) snprintf(c.dhl_pass, sizeof c.dhl_pass, "%s", tmp);
    }
    if (form_get(body, "username2", tmp, sizeof tmp)) {
        postnl_strip_nl(tmp);
        snprintf(c.user2, sizeof c.user2, "%s", tmp);
    }
    if (form_get(body, "password2", tmp, sizeof tmp)) {
        postnl_strip_nl(tmp);
        if (strcmp(tmp, "********") != 0) snprintf(c.pass2, sizeof c.pass2, "%s", tmp);
    }
    if (form_get(body, "dhl_username2", tmp, sizeof tmp)) {
        postnl_strip_nl(tmp);
        snprintf(c.dhl_user2, sizeof c.dhl_user2, "%s", tmp);
    }
    if (form_get(body, "dhl_password2", tmp, sizeof tmp)) {
        postnl_strip_nl(tmp);
        if (strcmp(tmp, "********") != 0) snprintf(c.dhl_pass2, sizeof c.dhl_pass2, "%s", tmp);
    }
    /* an account whose e-mail address was cleared is gone, password too */
    if (!c.user[0]) c.pass[0] = 0;
    if (!c.user2[0]) c.pass2[0] = 0;
    if (!c.dhl_user[0]) c.dhl_pass[0] = 0;
    if (!c.dhl_user2[0]) c.dhl_pass2[0] = 0;
    if (form_get(body, "interval", iv, sizeof iv) && iv[0]) {
        int n = atoi(iv);
        c.interval = (n < 20) ? 20 : (n > 1440 ? 1440 : n);
    }
    if (form_get(body, "history_months", hm, sizeof hm) && hm[0]) {
        int n = atoi(hm);
        c.months = (n < 1) ? 1 : (n > 24 ? 24 : n);
    }
    c.custom_name = form_get(body, "custom_name", v, sizeof v) ? 1 : 0;
    c.notify = form_get(body, "notify", v, sizeof v) ? 1 : 0;

    FILE * f = fopen(POSTNL_CONF_FILE, "w");
    if (!f) {
        if (system("mkdir -p " POSTNL_CONF_DIR) == 0) f = fopen(POSTNL_CONF_FILE, "w");
    }
    if (!f) return handle_postnl_get(fd, "Kon instellingen niet opslaan (schrijffout).");
    fprintf(f, "username=%s\npassword=%s\ndhl_username=%s\ndhl_password=%s\n"
               "username2=%s\npassword2=%s\ndhl_username2=%s\ndhl_password2=%s\n"
               "interval=%d\nhistory_months=%d\ncustom_name=%d\nnotify=%d\n%s",
            c.user, c.pass, c.dhl_user, c.dhl_pass,
            c.user2, c.pass2, c.dhl_user2, c.dhl_pass2,
            c.interval, c.months, c.custom_name, c.notify, c.other);
    fclose(f);

    FILE * t = fopen(POSTNL_TRIG_FILE, "w");
    if (t) { fprintf(t, "1\n"); fclose(t); }

    return send_redirect(fd, "/postnl?saved", NULL);
}

/* ---------------------------------------------------------------- /solar
 * Solar production (BACKLOG #60). An inverter app (marketplace, e.g.
 * "inverters") POSTs its readings to /api/v1/solar/source; this page shows
 * which source the core uses and the app's settings form, generated from
 * the "settings" block in its manifest (app_settings.c). Same cross-site
 * rule as /homey, and a changed address needs its secrets typed again. */

/* POST /api/v1/boiler/remote: heartbeat of the Toon that drives this Toon's
 * boiler (boiler_remote.h). Private IPv4 peers only; when this Toon is a
 * client of a master given by IP, only that master. */
static int handle_boiler_remote_post(int fd, const char * body) {
    struct sockaddr_in peer;
    socklen_t pl = sizeof peer;
    if (getpeername(fd, (struct sockaddr *)&peer, &pl) != 0 || peer.sin_family != AF_INET)
        return send_status(fd, 403, "Forbidden", "{\"err\":\"ipv4 only\"}");
    uint32_t a = ntohl(peer.sin_addr.s_addr);
    int priv = (a >> 24) == 10 || (a >> 20) == 0xac1 || (a >> 16) == 0xc0a8 || (a >> 24) == 127;
    char ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof ip);
    struct in_addr m;
    /* a client Toon: only its master (master_host is kept when client mode is off) */
    if (!priv || (settings.client_mode && settings.master_host[0] && inet_pton(AF_INET, settings.master_host, &m) == 1 &&
                  m.s_addr != peer.sin_addr.s_addr && (a >> 24) != 127))
        return send_status(fd, 403, "Forbidden", "{\"err\":\"not from this LAN / master\"}");
    int hb = boiler_remote_heartbeat(ip, body);
    if (hb == -2) return send_status(fd, 403, "Forbidden", "{\"err\":\"not the room Toon set on this Toon\"}");
    if (hb != 0)
        return send_status(fd, 400, "Bad Request", "{\"err\":\"need {\\\"on\\\":0|1}\"}");
    return send_json_response(fd, 200, "{\"ok\":true}");
}

/* POST /api/notify (#102): a large notification on the screen. Needs
 * notifications switched on, a private (LAN) address and the token: header
 * "X-FreeToon-Token: <t>", "Authorization: Bearer <t>" or "token" in the
 * JSON. Body: see notify_ext.h. */
static int token_eq(const char * a, const char * b) {       /* no early exit */
    size_t la = strlen(a), lb = strlen(b);
    unsigned d = (unsigned)(la ^ lb);
    for (size_t i = 0; i < la && i < lb; i++) d |= (unsigned)(a[i] ^ b[i]);
    return la > 0 && d == 0;
}
/* The checks of a push from outside (/api/notify, /api/doorbell):
 * notifications switched on, a private (LAN) address and the token. 0 = ok;
 * otherwise the error answer has been sent and its result is in *sent. */
static int ext_push_auth(int fd, const char * req, const char * body, int * sent) {
    if (!settings.notify_enabled || !settings.notify_token[0]) {
        *sent = send_json_response(fd, 403, "{\"error\":\"notifications are off (Instellingen > Meldingen)\"}");
        return -1;
    }
    struct sockaddr_in peer;
    socklen_t pl = sizeof peer;
    if (getpeername(fd, (struct sockaddr *)&peer, &pl) != 0 || peer.sin_family != AF_INET) {
        *sent = send_json_response(fd, 403, "{\"error\":\"ipv4 only\"}");
        return -1;
    }
    uint32_t a = ntohl(peer.sin_addr.s_addr);
    if (!((a >> 24) == 10 || (a >> 20) == 0xac1 || (a >> 16) == 0xc0a8 || (a >> 24) == 127)) {
        *sent = send_json_response(fd, 403, "{\"error\":\"LAN only\"}");
        return -1;
    }
    char tok[100] = "";
    if (!req_header(req, "X-FreeToon-Token", tok, sizeof tok)) {
        char au[96];
        if (req_header(req, "Authorization", au, sizeof au) && !strncasecmp(au, "Bearer ", 7))
            snprintf(tok, sizeof tok, "%s", au + 7);
        else if (body)
            extract_str(body, "token", tok, sizeof tok);
    }
    if (!token_eq(tok, settings.notify_token)) {
        *sent = send_json_response(fd, 401, "{\"error\":\"bad or missing token\"}");
        return -1;
    }
    return 0;
}

/* POST /api/doorbell: open the doorbell overlay with the camera picture at
 * once, as a ring does (a doorbell, Node-RED, a script...). Same checks as
 * /api/notify. Needs a camera: the camera URL or a Home Assistant camera. */
static int handle_doorbell_post(int fd, const char * req, const char * body) {
    int sent;
    if (ext_push_auth(fd, req, body, &sent) != 0) return sent;
    if (!cam_configured(0))
        return send_json_response(fd, 409, "{\"error\":\"no camera set (Instellingen > Home Assistant > deurbel)\"}");
    camera_open(0);            /* starts the camera's stream in HA if set, opens the overlay */
    fprintf(stderr, "[doorbell] ring via /api/doorbell\n");
    return send_json_response(fd, 200, "{\"ok\":true}");
}

/* POST /api/sonos/say (#127): a Sonos speaker reads a text out loud, over
 * what is playing. Same checks as /api/notify (notifications on, LAN, the
 * token). Body: {"text": "...", "room": "Keuken" | "all" (default: the Sonos
 * app's room), "volume": 1..100 (default: the speaker's own)}. At most 10 a
 * minute. Answers {"ok":true,"rooms":"Keuken"} or {"error": ...}. */
static int handle_sonos_say_post(int fd, const char * req, const char * body) {
    int sent;
    if (ext_push_auth(fd, req, body, &sent) != 0) return sent;
    static time_t win_start;
    static int win_n;
    time_t now = time(NULL);
    if (now - win_start >= 60) { win_start = now; win_n = 0; }
    if (++win_n > 10) return send_json_response(fd, 429, "{\"error\":\"too many (10 per minute)\"}");

    char text[4 * SONOS_SAY_MAX_TEXT + 8] = "", room[64] = "";
    int volume = 0;
    if (!body || !mj_str(body, "text", text, sizeof text) || !text[0])
        return send_json_response(fd, 400, "{\"error\":\"need text\"}");
    mj_str(body, "room", room, sizeof room);
    extract_int(body, "volume", &volume);
    if (volume < 0) volume = 0;
    if (volume > 100) volume = 100;

    char msg[256], done[256], em[256], ed[256], out[700];
    int rc = sonos_say(text, volume, room, msg, sizeof msg, done, sizeof done);
    json_strcpy(em, msg, sizeof em);
    json_strcpy(ed, done, sizeof ed);
    fprintf(stderr, "[sonos_say] via /api/sonos/say: %s (%s)\n", msg, done[0] ? done : "-");
    if (rc < 0) {
        snprintf(out, sizeof out, "{\"error\":\"%s\"}", em);
        return send_json_response(fd, 409, out);
    }
    if (rc == 0) {
        snprintf(out, sizeof out, "{\"error\":\"%s\"}", em);
        return send_json_response(fd, 502, out);
    }
    if (strcmp(msg, "ok")) snprintf(out, sizeof out, "{\"ok\":true,\"rooms\":\"%s\",\"error\":\"%s\"}", ed, em);
    else snprintf(out, sizeof out, "{\"ok\":true,\"rooms\":\"%s\"}", ed);
    return send_json_response(fd, 200, out);
}

static int handle_notify_post(int fd, const char * req, const char * body) {
    int sent;
    if (ext_push_auth(fd, req, body, &sent) != 0) return sent;
    int rc = notify_ext_post_json(body, strlen(body), "HTTP");
    if (rc == NOTIFY_ERR_BAD)  return send_json_response(fd, 400, "{\"error\":\"need title or text\"}");
    if (rc == NOTIFY_ERR_RATE) return send_json_response(fd, 429, "{\"error\":\"too many (10 per minute)\"}");
    if (rc != NOTIFY_OK)       return send_json_response(fd, 403, "{\"error\":\"notifications are off\"}");
    return send_json_response(fd, 200, "{\"ok\":true}");
}

/* POST /api/v1/solar/source: only from the Toon itself (the app's daemon). */
static int handle_solar_source_post(int fd, const char * body) {
    struct sockaddr_in peer;
    socklen_t pl = sizeof peer;
    if (getpeername(fd, (struct sockaddr *)&peer, &pl) != 0 || peer.sin_family != AF_INET ||
        ntohl(peer.sin_addr.s_addr) != 0x7f000001)
        return send_status(fd, 403, "Forbidden", "{\"err\":\"local only\"}");
    if (solar_app_post(body) != 0)
        return send_status(fd, 400, "Bad Request", "{\"err\":\"need {\\\"app\\\":...}\"}");
    /* "slots": this core keeps a second system apart (the app only starts it then) */
    return send_json_response(fd, 200, "{\"ok\":true,\"slots\":2}");
}

/* GET /api/backup: one .tar.gz with what a new Toon needs to come back with your data (backup.h: FreeToon's
 * settings and history, the ToonStore apps, the system's own settings), for a NAS or a browser:
 *     curl -u <user>:<password> -o toon-backup.tar.gz http://<toon>:10081/api/backup
 * It holds passwords and keys, so: the own network only (10/8, 172.16/12, 192.168/16, the Toon itself), and
 * with the web login on a logged-in session or HTTP Basic with the web login's user and password. With the
 * web login off the whole web page is open to the network, and so is this. One backup at a time. */
static int handle_backup_get(int fd, const char * req) {
    struct sockaddr_in peer;
    socklen_t pl = sizeof peer;
    if (getpeername(fd, (struct sockaddr *)&peer, &pl) != 0 || peer.sin_family != AF_INET)
        return send_status(fd, 403, "Forbidden", "{\"err\":\"ipv4 only\"}");
    uint32_t a = ntohl(peer.sin_addr.s_addr);
    if (!((a >> 24) == 10 || (a >> 20) == 0xac1 || (a >> 16) == 0xc0a8 || (a >> 24) == 127))
        return send_status(fd, 403, "Forbidden", "{\"err\":\"own network only\"}");
    if (settings.pwa_login_enabled && !request_is_authed(req)) {
        char au[200] = "";
        if (!req_header(req, "Authorization", au, sizeof au) ||
            !backup_basic_auth_ok(au, settings.pwa_login_user, settings.pwa_login_pass)) {
            static const char H[] =
                "HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"FreeToon backup\"\r\n"
                "Content-Type: text/plain\r\nContent-Length: 61\r\nConnection: close\r\n\r\n"
                "log in, or HTTP Basic with the web login's user and password\n";
            return sock_send_all(fd, H, sizeof H - 1);
        }
    }
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;  /* a busy flag behind a lock (pthread's try-lock */
    static int busy = 0;                                   /* would be a new import for the Toons) */
    pthread_mutex_lock(&mu);
    int was_busy = busy;
    busy = 1;
    pthread_mutex_unlock(&mu);
    if (was_busy)
        return send_status(fd, 503, "Service Unavailable", "{\"err\":\"a backup is being made, try again\"}");
#ifdef SIM
    const char * list = "/tmp/toon-backup.list";
#else
    const char * list = "/var/volatile/tmp/toon-backup.list";
#endif
    FILE * lf = fopen(list, "w");
    if (!lf) { pthread_mutex_lock(&mu); busy = 0; pthread_mutex_unlock(&mu); return send_status(fd, 500, "Internal Server Error", "{\"err\":\"no room for the list\"}"); }
    int items = backup_write_list(lf, "", platform_is_retoon());
    fclose(lf);
    char cmd[200];
    snprintf(cmd, sizeof cmd, "tar -czf - -C / -T %s 2>/dev/null", list);
    FILE * tp = popen(cmd, "r");
    if (!tp) { unlink(list); pthread_mutex_lock(&mu); busy = 0; pthread_mutex_unlock(&mu); return send_status(fd, 500, "Internal Server Error", "{\"err\":\"tar did not start\"}"); }
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char hdr[300];
    int hn = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 200 OK\r\nContent-Type: application/gzip\r\n"
        "Content-Disposition: attachment; filename=\"toon-backup-%04d-%02d-%02d.tar.gz\"\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
        tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    long total = 0;
    int ok = sock_send_all(fd, hdr, (size_t)hn) == 0;
    char buf[8192];
    size_t r;
    while ((r = fread(buf, 1, sizeof buf, tp)) > 0) {
        if (ok && sock_send_all(fd, buf, r) != 0) ok = 0;   /* the client left: read tar to its end anyway */
        total += (long)r;
    }
    int rc = pclose(tp);
    unlink(list);
    pthread_mutex_lock(&mu);
    busy = 0;
    pthread_mutex_unlock(&mu);
    fprintf(stderr, "[pwa] backup: %d items, %ld bytes to %u.%u.%u.%u%s%s\n", items, total,
            a >> 24, (a >> 16) & 255, (a >> 8) & 255, a & 255, rc ? " (tar reported an error)" : "",
            ok ? "" : " (the client left early)");
    return 0;
}

/* GET /api/v1/domoticz/device?idx=N: one Domoticz device, fetched with
 * FreeToon's own Domoticz login. Only from the Toon itself: the Omvormers
 * app's Domoticz source asks here when its own (login-less) request finds
 * nothing, e.g. once the Toon is no longer a trusted network in Domoticz. */
static int handle_domoticz_device_get(int fd, const char * path) {
    struct sockaddr_in peer;
    socklen_t pl = sizeof peer;
    if (getpeername(fd, (struct sockaddr *)&peer, &pl) != 0 || peer.sin_family != AF_INET ||
        ntohl(peer.sin_addr.s_addr) != 0x7f000001)
        return send_status(fd, 403, "Forbidden", "{\"err\":\"local only\"}");
    const char * q = strstr(path, "idx=");
    int idx = q ? atoi(q + 4) : 0;
    if (idx <= 0) return send_status(fd, 400, "Bad Request", "{\"err\":\"need idx\"}");
    static char body[16384];                 /* one device; only this thread at a time */
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&mu);
    int rc = settings.enable_domoticz ? domoticz_get_device(idx, body, sizeof body) : -1;
    int ret = rc == 0 ? send_json_response(fd, 200, body)
                      : send_status(fd, 502, "Bad Gateway", "{\"err\":\"Domoticz did not give this device\"}");
    pthread_mutex_unlock(&mu);
    return ret;
}

static time_t g_solar_saved_at;

/* Every source that counts now (they add up, see energy_solar_w()). */
static const char * solar_source_name(char * buf, size_t n) {
    size_t o = 0;
    buf[0] = 0;
#define SRC_ADD(...) do { if (o < n) { if (o) o += (size_t)snprintf(buf + o, n - o, " + "); \
                          if (o < n) o += (size_t)snprintf(buf + o, n - o, __VA_ARGS__); } } while (0)
    for (int slot = 1; slot <= SOLAR_APP_SLOTS; slot++) {
        if (!solar_app_slot_active(slot) || !solar_counts(SOLAR_SRC_APP1 + slot - 1)) continue;
        solar_app_state_t a;
        solar_app_get(slot, &a);
        SRC_ADD("Omvormer-app (%s)", a.brand);
    }
    {
        int k1 = settings.hw_kwh_host[0] && solar_counts(SOLAR_SRC_KWH1), k2 = settings.hw_kwh2_host[0] && solar_counts(SOLAR_SRC_KWH2);
        if ((k1 || k2) && hw_state.connected_kwh) SRC_ADD("HomeWizard kWh-meter%s", k1 && k2 ? "s" : "");
    }
    if (settings.enable_ha && (ha_state.have_solar || ha_state.have_solar_total) && solar_counts(SOLAR_SRC_HA))
        SRC_ADD("Home Assistant%s", ha_state.have_solar_total ? " (totaal)" : "");
    if (meteradapter_have_solar() && solar_counts(SOLAR_SRC_ADAPTER)) SRC_ADD("Zonnesensor op de meteradapter");
#undef SRC_ADD
    if (!buf[0]) snprintf(buf, n, "geen");
    return buf;
}

/* The OAuth callback on this Toon as the browser reaches it ("http://<Host>/solar/callback"),
 * for an app's "Koppelen" button (app_settings.c {REDIRECT}). */
static void solar_redirect_uri(const char * req, int inst, char * out, size_t n) {
    char host[128] = "";
    if (req) req_header(req, "Host", host, sizeof host);
    for (const char * p = host; *p; p++)
        if (!(isalnum((unsigned char)*p) || strchr(".:-[]", *p))) { host[0] = 0; break; }
    if (!host[0]) snprintf(host, sizeof host, "toon:10081");
    snprintf(out, n, "http://%s/solar/callback%s", host, inst == 2 ? "2" : "");
}

/* Status line of one inverter-app system. */
static void solar_slot_status(char * body, size_t cap, int * pos, int slot, const char * label, time_t now) {
    solar_app_state_t a;
    solar_app_get(slot, &a);
    if (!a.last_post) {
        *pos += snprintf(body + *pos, cap - *pos, "<br><b>%s:</b> nog geen bericht van de app", label);
        return;
    }
    char m[200];
    html_attr_esc(m, sizeof m, a.msg);
    if (a.ok) *pos += snprintf(body + *pos, cap - *pos, "<br><b>%s:</b> %.0f W", label, a.power_w);
    else *pos += snprintf(body + *pos, cap - *pos, "<br><b>%s:</b> <span class=\"msg\">%s</span>", label, m);
    if (a.today_wh >= 0) *pos += snprintf(body + *pos, cap - *pos, ", vandaag %.1f kWh", a.today_wh / 1000.0);
    if (a.total_wh >= 0) *pos += snprintf(body + *pos, cap - *pos, ", totaal %.0f kWh", a.total_wh / 1000.0);
    *pos += snprintf(body + *pos, cap - *pos, " <small>(%lds geleden)</small>", (long)(now - a.last_post));
}

static int handle_solar_get(int fd, const char * req, const char * msg) {
    size_t cap = 96 * 1024;      /* two forms (two systems) */
    char * body = malloc(cap);
    if (!body) return send_status(fd, 500, "Internal Server Error", "oom");
    char app_id[48] = "", app_name[80] = "", src[160], ename[200];
    int have_app = app_settings_find_solar(app_id, sizeof app_id, app_name, sizeof app_name);
    int ninst = have_app ? app_settings_instances(app_id) : 0;
    char type2[64] = "";
    if (ninst >= 2) app_settings_get(app_id, 2, "TYPE", type2, sizeof type2);
    solar_app_state_t a, a2;
    solar_app_get(1, &a);
    solar_app_get(2, &a2);
    int two = ninst >= 2 && (type2[0] || solar_app_slot_posting(2));
    time_t now = time(NULL);
    /* Just saved: reload every 3 s until the app has posted with the new settings (max 30 s). */
    time_t last_post = a.last_post > a2.last_post ? a.last_post : a2.last_post;
    int refresh = g_solar_saved_at && now - g_solar_saved_at < 30 && last_post <= g_solar_saved_at;

    int pos = snprintf(body, cap,
        "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">%s"
        "<title>FreeToon - Zonnepanelen</title><style>"
        "body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;background:#0f1a2a;color:#e2e8f0;margin:0;padding:24px;line-height:1.5}"
        ".card{max-width:600px;margin:0 auto;background:#1e293b;border-radius:12px;padding:24px}"
        "h1{margin-top:0;font-size:22px;color:#38bdf8}h2{font-size:17px;color:#38bdf8;margin:24px 0 4px}p{color:#94a3b8;font-size:14px}"
        "label{display:block;margin:14px 0 4px;font-size:14px}.cb label{display:inline;margin-left:6px}"
        "input[type=text],input[type=password],select{width:100%%;box-sizing:border-box;padding:9px;border-radius:6px;border:1px solid #334155;background:#0f172a;color:#f8fafc;font-size:15px}"
        ".help{margin:4px 0 0;font-size:13px}"
        ".btn{background:#2563eb;color:#fff;border:0;padding:9px 18px;border-radius:6px;font-size:14px;cursor:pointer;margin-top:18px;text-decoration:none;display:inline-block}"
        ".btn-sec{background:#334155;color:#e2e8f0}.st{background:#0f172a;border-radius:8px;padding:10px 14px;margin-top:14px}"
        ".msg{color:#fbbf24}</style></head><body><div class=\"card\"><h1>Zonnepanelen</h1>",
        refresh ? "<meta http-equiv=\"refresh\" content=\"3\">" : "");
    if (msg) {
        html_attr_esc(ename, sizeof ename, msg);
        pos += snprintf(body + pos, cap - pos, "<p class=\"msg\">%s</p>", ename);
    }
    pos += snprintf(body + pos, cap - pos,
        "<div class=\"st\"><b>Bron:</b> %s<br><b>Nu:</b> %.0f W", solar_source_name(src, sizeof src),
        energy_have_solar() ? (double)energy_solar_w() : 0.0);
    if (have_app) {
        solar_slot_status(body, cap, &pos, 1, two ? "Omvormer 1" : "Omvormer", now);
        if (two) solar_slot_status(body, cap, &pos, 2, "Omvormer 2", now);
    }
    pos += snprintf(body + pos, cap - pos, "</div>");

    if (have_app) {
        html_attr_esc(ename, sizeof ename, app_name);
        char redir[200];
        solar_redirect_uri(req, 1, redir, sizeof redir);
        pos += snprintf(body + pos, cap - pos, "<h2>Omvormer%s (app %s)</h2>", ninst >= 2 ? " 1" : "", ename);
        if (app_settings_form(app_id, 1, "/solar", redir, body, cap, &pos) != 0)
            pos += snprintf(body + pos, cap - pos, "<p>De app heeft geen instellingen.</p>");
        if (ninst >= 2) {
            /* A second system (e.g. SolarEdge + GoodWe): its production is added
             * to the first one. Folded away until it is set up. */
            solar_redirect_uri(req, 2, redir, sizeof redir);
            pos += snprintf(body + pos, cap - pos,
                "<details%s style=\"margin-top:24px\"><summary style=\"cursor:pointer;color:#38bdf8;font-size:17px;font-weight:bold\">"
                "Omvormer 2 (tweede installatie)</summary>"
                "<p>Heb je twee installaties, bijvoorbeeld een SolarEdge en een GoodWe? Stel de tweede hier in; "
                "FreeToon telt de opbrengst van beide op. Kies hier niet dezelfde omvormer als hierboven, "
                "en geen HomeWizard kWh-meter die dezelfde panelen meet: dan telt de opbrengst dubbel.</p>",
                type2[0] ? " open" : "");
            if (app_settings_form(app_id, 2, "/solar", redir, body, cap, &pos) != 0)
                pos += snprintf(body + pos, cap - pos, "<p>De app heeft geen instellingen.</p>");
            pos += snprintf(body + pos, cap - pos, "</details>");
        }
    } else {
        pos += snprintf(body + pos, cap - pos,
            "<h2>Omvormer</h2><p>Wil je je omvormer rechtstreeks uitlezen (Enphase, Solis, Omnik)? "
            "Installeer dan de app <b>Omvormers</b> via Marktplaats op de Toon. "
            "Daarna stel je hem hier in.</p>");
    }
    pos += snprintf(body + pos, cap - pos,
        "<p style=\"margin-top:20px;text-align:center\"><a href=\"/\" class=\"btn btn-sec\">&larr; Terug naar Toon</a></p>"
        "</div></body></html>");
    if (pos < 0 || (size_t)pos >= cap) { free(body); return send_status(fd, 500, "Internal Server Error", "page too large"); }
    char hdr[200];
    int hn = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %d\r\n"
        "Cache-Control: no-store\r\nX-Frame-Options: DENY\r\nConnection: close\r\n\r\n", pos);
    int rc = sock_send_all(fd, hdr, hn) < 0 ? -1 : sock_send_all(fd, body, pos);
    free(body);
    return rc;
}

static int handle_solar_post(int fd, const char * req, const char * body) {
    if (!homey_same_origin(req))
        return send_status(fd, 403, "Forbidden", "cross-site request refused");
    const char * cl = strcasestr(req, "Content-Length:");
    if (cl && strlen(body) < (size_t)atoi(cl + 15))
        return handle_solar_get(fd, req, "Het formulier was te groot en is niet opgeslagen.");
    char app_id[48] = "", app_name[80] = "", msg[300];
    if (!app_settings_find_solar(app_id, sizeof app_id, app_name, sizeof app_name))
        return handle_solar_get(fd, req, "Geen omvormer-app geïnstalleerd.");
    /* the second system's form starts with the hidden field _inst=2 */
    int inst = (!strncmp(body, "_inst=2", 7) || strstr(body, "&_inst=2")) && app_settings_instances(app_id) >= 2 ? 2 : 1;
    if (app_settings_save(app_id, inst, body, msg, sizeof msg) != 0)
        return handle_solar_get(fd, req, msg);
    g_solar_saved_at = time(NULL);
    fprintf(stderr, "[pwa] solar: settings of app %s (system %d) saved via web\n", app_id, inst);
    return send_redirect(fd, "/solar?saved", NULL);
}

/* GET /solar/callback?code=...&site_id=... : where a cloud (OAuth) provider
 * sends the browser back after the user approved access. The query goes as
 * it is to the solar app (file oauth_callback in its directory), which trades
 * the code for tokens itself; the core keeps no secrets. Read from the
 * request line, not `path`: that one is cut at 255 characters. */
static int handle_solar_callback(int fd, const char * req) {
    char app_id[48] = "", app_name[80] = "", dir[256], path[300], tmp[310];
    if (!app_settings_find_solar(app_id, sizeof app_id, app_name, sizeof app_name) ||
        app_settings_dir(app_id, dir, sizeof dir) != 0)
        return handle_solar_get(fd, req, "Geen omvormer-app geïnstalleerd.");
    /* request line "GET /solar/callback?<query> HTTP/1.1" */
    const char * q = strchr(req, '?');
    const char * sp = strchr(req, ' ');
    const char * end = sp ? strpbrk(sp + 1, " \r\n") : NULL;
    if (!q || !end || q > end) return handle_solar_get(fd, req, "Terugkeeradres zonder gegevens.");
    char qs[2100];
    size_t o = 0;
    for (const char * p = q + 1; p < end && o + 1 < sizeof qs; p++)
        if (isalnum((unsigned char)*p) || strchr("-._~%&=+", *p)) qs[o++] = *p;
    qs[o] = 0;
    /* /solar/callback2: the second system (its daemon reads oauth_callback_2) */
    int inst = !strncmp(sp ? sp + 1 : "", "/solar/callback2", 16) ? 2 : 1;
    snprintf(path, sizeof path, "%s/oauth_callback%s", dir, inst == 2 ? "_2" : "");
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int wfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (wfd < 0 || write(wfd, qs, o) != (ssize_t)o) {
        if (wfd >= 0) close(wfd);
        return handle_solar_get(fd, req, "Kon het terugkeeradres niet aan de app doorgeven.");
    }
    close(wfd);
    rename(tmp, path);
    g_solar_saved_at = time(NULL);
    fprintf(stderr, "[pwa] solar: OAuth callback handed to app %s (%u bytes%s)\n",
            app_id, (unsigned)o, strstr(qs, "code=") ? ", with code" : "");
    return send_redirect(fd, "/solar?linked", NULL);
}

/* --------------------------------------------------------------- /schema
 * Schakelschema (switch_schedule.c): the rules that switch plugs and lights
 * on or off at set times, also editable on the Toon (Apparaten ->
 * Schakelschema). Behind the web login like /homey; POSTs only from this
 * page (same origin). */
struct sched_opts { char * buf; size_t cap; int pos; const char * sel; char group[48]; int open; };
static void sched_opt(void * ctx, const char * group, const char * ref,
                      const char * name, int available, int dimmable) {
    (void)dimmable;
    struct sched_opts * o = ctx;
    if (o->pos < 0 || (size_t)o->pos + 1024 > o->cap) return;   /* page full: stop adding */
    char g[96], r[160], n[200];
    if (strcmp(group, o->group)) {
        html_attr_esc(g, sizeof g, group);
        o->pos += snprintf(o->buf + o->pos, o->cap - o->pos, "%s<optgroup label=\"%s\">",
                           o->open ? "</optgroup>" : "", g);
        snprintf(o->group, sizeof o->group, "%s", group);
        o->open = 1;
    }
    html_attr_esc(r, sizeof r, ref);
    html_attr_esc(n, sizeof n, name);
    o->pos += snprintf(o->buf + o->pos, o->cap - o->pos, "<option value=\"%s\"%s>%s%s</option>",
                       r, (o->sel && !strcmp(o->sel, ref)) ? " selected" : "", n, available ? "" : " (offline)");
}

static int handle_schema_get(int fd, const char * query, const char * msg) {
    size_t cap = 96 * 1024;
    char * body = malloc(cap);
    if (!body) return send_status(fd, 500, "Internal Server Error", "oom");
    int edit = -2;                                   /* -2 none, -1 new, >= 0 rule */
    if (query && !strncmp(query, "edit=", 5)) edit = atoi(query + 5);
    else if (query && !strcmp(query, "new")) edit = -1;
    ss_rule_t er;
    if (edit >= 0 && !sched_get(edit, &er)) edit = -2;
    if (edit == -1) {
        memset(&er, 0, sizeof er);
        er.active = 1; er.on = 1; er.mode = SS_CLOCK; er.hhmm = 700; er.days = SS_ALL_DAYS;
    }

    int pos = snprintf(body, cap,
        "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>FreeToon - Schakelschema</title><style>"
        "body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;background:#0f1a2a;color:#e2e8f0;margin:0;padding:24px;line-height:1.5}"
        ".card{max-width:680px;margin:0 auto;background:#1e293b;border-radius:12px;padding:24px}"
        "h1{margin-top:0;font-size:22px;color:#38bdf8}h2{font-size:17px;color:#38bdf8;margin:24px 0 4px}p{color:#94a3b8;font-size:14px}"
        "label{display:block;margin:12px 0 4px;font-size:14px}.days label,.cb label{display:inline-block;margin:4px 12px 0 0}"
        "select,input[type=time],input[type=number]{box-sizing:border-box;padding:8px;border-radius:6px;border:1px solid #334155;background:#0f172a;color:#f8fafc;font-size:15px}"
        "select{width:100%%}"
        ".btn{background:#2563eb;color:#fff;border:0;padding:8px 16px;border-radius:6px;font-size:14px;cursor:pointer;margin-top:16px;text-decoration:none;display:inline-block}"
        ".btn-sec{background:#334155;color:#e2e8f0}.btn-del{background:#b94a48}.sm{padding:4px 10px;margin:0 0 0 6px;font-size:13px}"
        ".rule{display:flex;align-items:center;justify-content:space-between;background:#0f172a;border-radius:8px;padding:8px 12px;margin-top:8px}"
        ".rule .t{color:#94a3b8;font-size:13px}.off{opacity:.55}.msg{color:#fbbf24}.st{background:#0f172a;border-radius:8px;padding:10px 14px;margin-top:8px}"
        "form.inl{display:inline}</style></head><body><div class=\"card\"><h1>Schakelschema</h1>"
        "<p>Zet stekkers en lampen op vaste tijden, of bij zonsopkomst of zonsondergang, aan of uit. "
        "Ook in te stellen op de Toon: Apparaten &rarr; Schakelschema.</p>");
    if (msg) {
        char m[300];
        html_attr_esc(m, sizeof m, msg);
        pos += snprintf(body + pos, cap - pos, "<p class=\"msg\">%s</p>", m);
    }
    char nx[200], nxe[400];
    if (settings.client_mode)
        snprintf(nx, sizeof nx, "Deze Toon is een client: het schema draait op de hoofd-Toon.");
    else if (sched_next_text(nx, sizeof nx) < 0) snprintf(nx, sizeof nx, "geen actieve regels");
    html_attr_esc(nxe, sizeof nxe, nx);
    pos += snprintf(body + pos, cap - pos, "<div class=\"st\"><b>Volgende:</b> %s</div>", nxe);

    int n = sched_count();
    for (int i = 0; i < n && pos < (int)cap - 2048; i++) {
        ss_rule_t r;
        if (!sched_get(i, &r)) continue;
        char name[80], txt[120], ne[200], te[260];
        sched_device_name(r.ref, name, sizeof name);
        sched_rule_text(&r, txt, sizeof txt);
        html_attr_esc(ne, sizeof ne, name);
        html_attr_esc(te, sizeof te, txt);
        pos += snprintf(body + pos, cap - pos,
            "<div class=\"rule%s\"><div><b>%s</b><br><span class=\"t\">%s%s</span></div><div>"
            "<a class=\"btn btn-sec sm\" href=\"/schema?edit=%d\">Bewerken</a>"
            "<form class=\"inl\" method=\"post\" action=\"/schema\"><input type=\"hidden\" name=\"act\" value=\"toggle\">"
            "<input type=\"hidden\" name=\"i\" value=\"%d\"><button class=\"btn btn-sec sm\">%s</button></form>"
            "<form class=\"inl\" method=\"post\" action=\"/schema\" onsubmit=\"return confirm('Regel verwijderen?')\">"
            "<input type=\"hidden\" name=\"act\" value=\"delete\"><input type=\"hidden\" name=\"i\" value=\"%d\">"
            "<button class=\"btn btn-del sm\">Verwijderen</button></form></div></div>",
            r.active ? "" : " off", ne, te, r.active ? "" : " (uit)", i, i, r.active ? "Uitzetten" : "Aanzetten", i);
    }
    if (!n) pos += snprintf(body + pos, cap - pos, "<p>Nog geen regels.</p>");
    if (edit == -2)
        pos += snprintf(body + pos, cap - pos, "<a class=\"btn\" href=\"/schema?new\">+ Nieuwe regel</a>");

    if (edit >= -1) {
        pos += snprintf(body + pos, cap - pos,
            "<h2>%s</h2><form method=\"post\" action=\"/schema\">"
            "<input type=\"hidden\" name=\"act\" value=\"save\"><input type=\"hidden\" name=\"i\" value=\"%d\">"
            "<label>Apparaat</label><select name=\"ref\"><option value=\"\">(kies een apparaat)</option>",
            edit < 0 ? "Nieuwe regel" : "Regel bewerken", edit);
        struct sched_opts o = { body, cap, pos, er.ref, "", 0 };
        tl_enumerate(sched_opt, &o);
        pos = o.pos;
        if (o.open) pos += snprintf(body + pos, cap - pos, "</optgroup>");
        static const char * const dn[7] = { "ma", "di", "wo", "do", "vr", "za", "zo" };
        pos += snprintf(body + pos, cap - pos,
            "</select>"
            "<label>Actie</label><select name=\"on\"><option value=\"1\"%s>Aan</option><option value=\"0\"%s>Uit</option></select>"
            "<label>Moment</label><select name=\"mode\"><option value=\"0\"%s>Vaste tijd</option>"
            "<option value=\"1\"%s>Zonsopkomst</option><option value=\"2\"%s>Zonsondergang</option></select>"
            "<label>Tijd (bij vaste tijd)</label><input type=\"time\" name=\"time\" value=\"%02d:%02d\">"
            "<label>Verschuiving in minuten (bij zon, -180..180)</label><input type=\"number\" name=\"offset\" min=\"-180\" max=\"180\" step=\"5\" value=\"%d\">"
            "<label>Dagen</label><div class=\"days\">",
            er.on ? " selected" : "", er.on ? "" : " selected",
            er.mode == SS_CLOCK ? " selected" : "", er.mode == SS_SUNRISE ? " selected" : "",
            er.mode == SS_SUNSET ? " selected" : "", er.hhmm / 100, er.hhmm % 100, er.offset);
        for (int d = 0; d < 7; d++)
            pos += snprintf(body + pos, cap - pos, "<label><input type=\"checkbox\" name=\"d%d\" value=\"1\"%s> %s</label>",
                            d, (er.days >> d) & 1 ? " checked" : "", dn[d]);
        pos += snprintf(body + pos, cap - pos,
            "</div><div class=\"cb\"><label><input type=\"checkbox\" name=\"random\" value=\"1\"%s> "
            "Willekeurig &plusmn;20 min (elke dag anders, voor vakanties)</label></div>"
            "<div class=\"cb\"><label><input type=\"checkbox\" name=\"active\" value=\"1\"%s> Actief</label></div>"
            "<button class=\"btn\">Opslaan</button> <a class=\"btn btn-sec\" href=\"/schema\">Annuleren</a></form>",
            er.random ? " checked" : "", er.active ? " checked" : "");
    }
    pos += snprintf(body + pos, cap - pos,
        "<p style=\"margin-top:24px;text-align:center\"><a href=\"/\" class=\"btn btn-sec\">&larr; Terug naar Toon</a></p>"
        "</div></body></html>");
    if (pos < 0 || pos >= (int)cap) { free(body); return send_status(fd, 500, "Internal Server Error", "page too large"); }
    char hdr[200];
    int hn = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %d\r\n"
        "Cache-Control: no-store\r\nX-Frame-Options: DENY\r\nConnection: close\r\n\r\n", pos);
    int rc = sock_send_all(fd, hdr, hn) < 0 ? -1 : sock_send_all(fd, body, pos);
    free(body);
    return rc;
}

static int handle_schema_post(int fd, const char * req, const char * body) {
    if (!homey_same_origin(req))
        return send_status(fd, 403, "Forbidden", "cross-site request refused");
    char act[16] = "", v[96];
    form_get(body, "act", act, sizeof act);
    int i = form_get(body, "i", v, sizeof v) ? atoi(v) : -1;
    if (!strcmp(act, "delete")) {
        if (sched_delete(i) != 0) return handle_schema_get(fd, NULL, "Regel niet gevonden.");
        fprintf(stderr, "[pwa] schema: rule %d deleted via web\n", i);
        return send_redirect(fd, "/schema", NULL);
    }
    if (!strcmp(act, "toggle")) {
        ss_rule_t r;
        if (!sched_get(i, &r)) return handle_schema_get(fd, NULL, "Regel niet gevonden.");
        r.active = !r.active;
        sched_put(i, &r);
        return send_redirect(fd, "/schema", NULL);
    }
    if (strcmp(act, "save")) return send_status(fd, 400, "Bad Request", "unknown action");
    ss_rule_t r;
    memset(&r, 0, sizeof r);
    form_get(body, "ref", r.ref, sizeof r.ref);
    r.on = form_get(body, "on", v, sizeof v) && atoi(v) ? 1 : 0;
    r.mode = form_get(body, "mode", v, sizeof v) ? atoi(v) : SS_CLOCK;
    int hh = 0, mm = 0;
    if (form_get(body, "time", v, sizeof v)) sscanf(v, "%d:%d", &hh, &mm);
    r.hhmm = hh * 100 + mm;
    r.offset = form_get(body, "offset", v, sizeof v) ? atoi(v) : 0;
    for (int d = 0; d < 7; d++) {
        char k[4];
        snprintf(k, sizeof k, "d%d", d);
        if (form_get(body, k, v, sizeof v)) r.days |= 1 << d;
    }
    r.active = form_get(body, "active", v, sizeof v) ? 1 : 0;
    r.random = form_get(body, "random", v, sizeof v) ? 1 : 0;
    char q[24];
    snprintf(q, sizeof q, i >= 0 ? "edit=%d" : "new", i);
    if (!r.ref[0]) return handle_schema_get(fd, q, "Kies een apparaat.");
    if (!r.days) return handle_schema_get(fd, q, "Kies minstens een dag.");
    if (hh < 0 || hh > 23 || mm < 0 || mm > 59 || r.mode < SS_CLOCK || r.mode > SS_SUNSET ||
        r.offset < -180 || r.offset > 180 || sched_put(i >= 0 ? i : -1, &r) != 0)
        return handle_schema_get(fd, q, "Ongeldige regel, niet opgeslagen.");
    fprintf(stderr, "[pwa] schema: rule %s via web (%s)\n", i >= 0 ? "changed" : "added", r.ref);
    return send_redirect(fd, "/schema", NULL);
}

/* GET /happ_thermstat, /hcb_config, /hdrv_zwave, /hcb_rrd,
 * /boilerstatus/boilervalues.txt and POST /hdrv_zwave in the stock shape
 * (backlog #138). Only with Instellingen > Webtoegang > "Toon-API voor
 * Domoticz e.d." on, and only from the LAN or the Toon itself: these calls
 * have no login. Off, they get the 404 a Toon without them gives. */
static int send_typed(int fd, int code, const char * ctype, const char * body) {
    size_t len = strlen(body);
    char hdr[256];
    int hn = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
        code, code == 200 ? "OK" : "Error", ctype, len);
    if (sock_send_all(fd, hdr, hn) < 0) return -1;
    return len ? sock_send_all(fd, body, len) : 0;
}

/* GET /api/daytemp: the daily outdoor temperatures this Toon has (daytemp.h), as text.
 * Asking starts a fetch when they are behind; the first line says whether one is running. */
static int handle_daytemp_get(int fd) {
    daytemp_want();
    char * buf = malloc(DAYTEMP_TEXT_MAX);
    if (!buf || daytemp_text(buf, DAYTEMP_TEXT_MAX) < 0) { free(buf); return send_status(fd, 503, "Busy", "{\"err\":\"oom\"}"); }
    int rc = send_typed(fd, 200, "text/plain; charset=utf-8", buf);
    free(buf);
    return rc;
}

/* GET /maand[?m=2026-11]: one month on one A4, and GET /jaar[?j=2026]: a year (month_report.h). One at a time: it reads
 * years of meter readings. */
static int handle_report_get(int fd, const char * query, char * (*html_of)(const char * query)) {
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&mu);
    char * html = html_of(query);
    pthread_mutex_unlock(&mu);
    if (!html) return send_status(fd, 503, "Busy", "{\"err\":\"oom\"}");
    int rc = send_typed(fd, 200, "text/html; charset=utf-8", html);
    free(html);
    return rc;
}

static int handle_stock_api(int fd, const char * method, const char * path, const char * body) {
    struct sockaddr_in peer;
    socklen_t pl = sizeof peer;
    if (getpeername(fd, (struct sockaddr *)&peer, &pl) != 0 || peer.sin_family != AF_INET)
        return send_status(fd, 403, "Forbidden", "ipv4 only");
    uint32_t a = ntohl(peer.sin_addr.s_addr);
    /* The switch is about the home network. Programs on the Toon itself (the
     * Matter Bridge app on ReToon) may always ask. */
    if (!settings.stock_api && (a >> 24) != 127)
        return send_status(fd, 404, "Not Found", "not found (Instellingen > Webtoegang > Toon-API)");
    if (!((a >> 24) == 10 || (a >> 20) == 0xac1 || (a >> 16) == 0xc0a8 || (a >> 24) == 127))
        return send_status(fd, 403, "Forbidden", "LAN only");
    static char out[16384];                   /* one call at a time; the device list with 24 plugs */
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    int code = 404, rc = 0;
    pthread_mutex_lock(&mu);
    int kind = !strcmp(method, "POST") ? stock_api_post(path, body, out, sizeof out, &code)
                                       : stock_api_answer(path, out, sizeof out, &code);
    if (kind == STOCK_API_JSON) rc = send_typed(fd, code, stock_api_ctype(path), out);
    pthread_mutex_unlock(&mu);
    if (kind == STOCK_API_JSON) return rc;
    if (kind == STOCK_API_RRD) {               /* the same as /api/rrd */
        const char * q = strchr(path, '?');
        if (!handle_rrd_own(fd, q ? q + 1 : "", &rc)) rc = handle_rrd_proxy(fd, q ? q + 1 : "");
        return rc;
    }
    return send_status(fd, 404, "Not Found", "not found");
}

static int dispatch(int fd, char * req) {
    char method[8] = "", path[256] = "";
    if (sscanf(req, "%7s %255s", method, path) != 2) {
        return send_status(fd, 400, "Bad Request", "bad request line");
    }
    char * body = strstr(req, "\r\n\r\n");
    if (body) body += 4; else body = "";

    /* The original software's calls (#138, stock_api.c), before the auth
     * gate: the tools that use them never log in. */
    if ((!strcmp(method, "GET") || !strcmp(method, "POST")) && stock_api_path(path))
        return handle_stock_api(fd, method, path, body);

    /* Auth gate — redirects to /login or /set-password and returns 0
     * if the request shouldn't reach the normal route handlers.
     * Login routes themselves are on the public allowlist so the user
     * can actually see the form. */
    if (!auth_gate(fd, method, path, req)) return 0;

    /* Login / set-password / logout — explicit routes (even though they
     * land here only for public-allowlisted paths, dispatch still needs
     * to know which handler to invoke). */
    if (!strcmp(method, "GET")) {
        if (!strcmp(path, "/login"))         return handle_login_get(fd, 0);
        if (!strcmp(path, "/set-password"))  return handle_setpass_get(fd, NULL);
        if (!strcmp(path, "/logout"))        return handle_logout(fd, req);
    }
    if (!strcmp(method, "POST")) {
        if (!strcmp(path, "/login"))         return handle_login_post(fd, body);
        if (!strcmp(path, "/set-password"))  return handle_setpass_post(fd, body);
    }

    if (!strcmp(method, "GET")) {
        /* ---- /api/v1 REST & SSE Engine ---- */
        if (!strcmp(path, "/api/v1/state"))              return handle_v1_state(fd);
        if (!strcmp(path, "/api/v1/events"))             return handle_v1_events(fd);
        if (!strcmp(path, "/api/v1/thermostat"))         return handle_v1_thermostat_get(fd);
        if (!strcmp(path, "/api/v1/boiler"))             return handle_v1_boiler_get(fd);
        if (!strcmp(path, "/api/v1/sensors"))            return handle_v1_sensors_get(fd);
        if (!strcmp(path, "/api/v1/energy/live"))        return handle_v1_energy_live_get(fd);
        if (!strncmp(path, "/api/v1/domoticz/device?", 24)) return handle_domoticz_device_get(fd, path);

        /* ---- Legacy / PWA endpoints ---- */
        if (!strcmp(path, "/api/state"))         return handle_state(fd);
        if (!strcmp(path, "/api/state/stream"))  return handle_state_stream(fd);
        if (!strcmp(path, "/api/radar.gif") || !strncmp(path, "/api/radar.gif?", 15))
            return handle_radar_gif(fd);          /* ?t=… = cache-buster */
        if (!strncmp(path, "/api/rrd", 8)) {
            const char * q = strchr(path, '?');
            int rc;
            if (handle_rrd_own(fd, q ? q + 1 : "", &rc)) return rc;   /* #121: own store */
            return handle_rrd_proxy(fd, q ? q + 1 : "");
        }
        if (!strcmp(path, "/api/daytemp"))       return handle_daytemp_get(fd);
        if (!strncmp(path, "/api/tile", 9)) {
            const char * q = strchr(path, '?');
            return handle_tile_proxy(fd, q ? q + 1 : "");
        }
        if (!strcmp(path, "/api/packages"))      return handle_packages_get(fd);
        if (!strncmp(path, "/api/animation", 14)) return handle_animation_get(fd, path);
        if (!strcmp(path, "/api/schedule"))      return handle_schedule_get(fd);
        if (!strcmp(path, "/api/presets"))       return handle_presets_get(fd);     /* client mode */
        if (!strcmp(path, "/api/plugs"))         return handle_plugs_get(fd);       /* client mode */
        if (!strcmp(path, "/api/settings"))      return handle_settings_get(fd);
        if (!strcmp(path, "/api/backup"))        return handle_backup_get(fd, req);
        if (!strcmp(path, "/api/update/status")) return handle_update_status(fd);
        if (!strcmp(path, "/logs") || !strcmp(path, "/logs/") || !strcmp(path, "/api/logs"))
            return handle_logs_index_get(fd);
        if (!strcmp(path, "/log") || !strcmp(path, "/api/log") || !strncmp(path, "/log?", 5) || !strncmp(path, "/api/log?", 9) || !strncmp(path, "/log/", 5) || !strncmp(path, "/api/log/", 9))
            return handle_log_get(fd, path);
        if (!strcmp(path, "/diag") || !strcmp(path, "/diag?view"))
            return handle_diag_get(fd, path[5] == '?');
        if (!strcmp(path, "/ketellog") || !strcmp(path, "/ketellog?view"))
            return handle_ketellog_get(fd, path[9] == '?');
        if (!strcmp(path, "/homey"))       return handle_homey_get(fd, NULL);
        if (!strcmp(path, "/client"))      return handle_client_get(fd, NULL, 0);
        if (!strcmp(path, "/ha"))          return handle_ha_get(fd, NULL, 0);
        if (!strcmp(path, "/agenda"))       return handle_agenda_get(fd, NULL);
        if (!strcmp(path, "/afval"))        return handle_afval_get(fd, NULL);
        if (!strcmp(path, "/afval?saved"))  return handle_afval_get(fd, "Opgeslagen. De Toon haalt de ophaaldagen nu op.");
        if (!strcmp(path, "/foto"))            return handle_foto_get(fd, NULL);
        if (!strcmp(path, "/foto?saved"))      return handle_foto_get(fd, "Gelukt. De foto staat achter het dimscherm.");
        if (!strcmp(path, "/foto?gone"))       return handle_foto_get(fd, "De foto is verwijderd.");
        if (!strcmp(path, "/api/dimphoto") || !strncmp(path, "/api/dimphoto?", 14)) return handle_dimphoto_get(fd);
        if (!strcmp(path, "/telegram"))        return handle_telegram_get(fd, NULL);
        if (!strcmp(path, "/telegram?saved"))  return handle_telegram_get(fd, "Opgeslagen.");
        if (!strcmp(path, "/telegram?done"))   return handle_telegram_get(fd, "Gedaan.");
        if (!strcmp(path, "/telegram?tested")) return handle_telegram_get(fd, "Testmelding gestuurd.");
        if (!strcmp(path, "/telegram?notested")) return handle_telegram_get(fd, "Geen goedgekeurde chat met meldingen aan.");
        if (!strcmp(path, "/agenda?saved")) return handle_agenda_get(fd, "Opgeslagen. De Toon haalt de agenda nu op.");
        if (!strcmp(path, "/postnl"))       return handle_postnl_get(fd, NULL);
        if (!strcmp(path, "/postnl?saved")) return handle_postnl_get(fd, "Opgeslagen. PostNL & DHL worden nu opnieuw opgehaald.");
        if (!strcmp(path, "/homey?saved")) return handle_homey_get(fd, "Opgeslagen.");
        if (!strcmp(path, "/solar"))       return handle_solar_get(fd, req, NULL);
        if (!strncmp(path, "/solar/callback", 15)) return handle_solar_callback(fd, req);
        if (!strcmp(path, "/solar?linked")) return handle_solar_get(fd, req, "Toestemming ontvangen. De app koppelt nu; dit duurt hooguit een halve minuut.");
        if (!strcmp(path, "/maand"))       return handle_report_get(fd, NULL, month_report_html);
        if (!strncmp(path, "/maand?", 7))  return handle_report_get(fd, path + 7, month_report_html);
        if (!strcmp(path, "/jaar"))        return handle_report_get(fd, NULL, year_report_html);
        if (!strncmp(path, "/jaar?", 6))   return handle_report_get(fd, path + 6, year_report_html);
        if (!strcmp(path, "/schema"))      return handle_schema_get(fd, NULL, NULL);
        if (!strncmp(path, "/schema?", 8)) return handle_schema_get(fd, path + 8, NULL);
        if (!strcmp(path, "/solar?saved")) return handle_solar_get(fd, req, "Opgeslagen. De app leest de omvormer binnen enkele seconden opnieuw uit.");
        if (!strcmp(path, "/") || !strcmp(path, "/index.html") || !strncmp(path, "/?", 2))
            return handle_remote_page(fd);
        return send_status(fd, 404, "Not Found", "Not Found");
    }
    if (!strcmp(method, "POST")) {
        /* ---- /api/v1 Actions ---- */
        if (!strcmp(path, "/api/v1/thermostat/setpoint")) return handle_v1_setpoint_post(fd, body);
        if (!strcmp(path, "/api/v1/thermostat/state"))    return handle_v1_preset_post(fd, body);
        if (!strcmp(path, "/api/v1/boiler/mode"))         return handle_v1_boiler_mode_post(fd, body);

        /* ---- Legacy / PWA endpoints ---- */
        if (!strcmp(path, "/api/setpoint")) return handle_setpoint(fd, body);
        if (!strcmp(path, "/api/animation")) return handle_animation_post(fd, body);
        if (!strcmp(path, "/api/program"))  return handle_program(fd, body);
        if (!strcmp(path, "/api/heating"))  return handle_heating(fd, body);
        if (!strcmp(path, "/api/hvac"))     return handle_hvac(fd, body);        /* ReToon */
        if (!strcmp(path, "/api/schedule")) return handle_schedule_post(fd, body);
        if (!strcmp(path, "/api/presets"))  return handle_presets_post(fd, body);      /* client mode */
        if (!strcmp(path, "/api/inbox/delete")) return handle_inbox_delete(fd, body); /* client mode */
        if (!strcmp(path, "/api/curtain"))  return handle_curtain(fd, body);
        if (!strcmp(path, "/api/hw/socket")) return handle_hw_socket(fd, body);
        if (!strcmp(path, "/api/zwave/switch")) return handle_zwave_switch(fd, body);
        if (!strcmp(path, "/api/ha/toggle")) return handle_ha_toggle(fd, body);
        if (!strcmp(path, "/api/dz/toggle")) return handle_dz_toggle(fd, body);
        if (!strcmp(path, "/api/homey/toggle")) return handle_homey_toggle(fd, body);
        if (!strcmp(path, "/api/settings")) return handle_settings_post(fd, body);
        if (!strcmp(path, "/api/update"))   return handle_update_post(fd);
        if (!strcmp(path, "/api/packages")) return handle_packages_post(fd, body);
        if (!strcmp(path, "/api/email"))    return handle_email_post(fd, body);
        if (!strcmp(path, "/api/install"))  return handle_install_post(fd, body, 0);
        if (!strcmp(path, "/api/uninstall")) return handle_install_post(fd, body, 1);
        if (!strcmp(path, "/api/vent"))     return handle_vent_post(fd, body);
        /* Boiler serial capture (#64), from the /logs page. Not public: it
         * restarts happ_thermstat. */
        if (!strcmp(path, "/ketellog/start")) { ketellog_start(60); return send_redirect(fd, "/logs", NULL); }
        if (!strcmp(path, "/ketellog/stop"))  { ketellog_stop();    return send_redirect(fd, "/logs", NULL); }
        if (!strcmp(path, "/homey"))          return handle_homey_post(fd, req, body);
        if (!strcmp(path, "/client"))         return handle_client_post(fd, req, body);
        if (!strcmp(path, "/ha"))             return handle_ha_post(fd, req, body);
        if (!strcmp(path, "/agenda"))         return handle_agenda_post(fd, req, body);
        if (!strcmp(path, "/afval"))          return handle_afval_post(fd, req, body);
        if (!strcmp(path, "/foto"))           return handle_foto_post(fd, req, body);
        if (!strcmp(path, "/telegram"))       return handle_telegram_post(fd, req, body);
        if (!strcmp(path, "/postnl"))         return handle_postnl_post(fd, req, body);
        if (!strcmp(path, "/solar"))          return handle_solar_post(fd, req, body);
        if (!strcmp(path, "/schema"))         return handle_schema_post(fd, req, body);
        if (!strcmp(path, "/api/v1/boiler/remote")) return handle_boiler_remote_post(fd, body);
        if (!strcmp(path, "/api/v1/solar/source")) return handle_solar_source_post(fd, body);
        if (!strcmp(path, "/api/notify")) return handle_notify_post(fd, req, body);
        if (!strcmp(path, "/api/doorbell")) return handle_doorbell_post(fd, req, body);
        if (!strcmp(path, "/api/sonos/say")) return handle_sonos_say_post(fd, req, body);
        /* POST /api/v1/marketplace/apps/<id>/state */
        if (!strncmp(path, "/api/v1/marketplace/apps/", 25)) {
            const char * tail = path + 25;
            const char * slash = strchr(tail, '/');
            if (slash && !strcmp(slash, "/state")) {
                char app_id[48]; size_t L = (size_t)(slash - tail);
                if (L >= sizeof(app_id)) L = sizeof(app_id) - 1;
                memcpy(app_id, tail, L); app_id[L] = 0;
                return handle_v1_app_state_post(fd, req, app_id, body);
            }
        }

        /* POST /api/packages/<id>/receive */
        if (!strncmp(path, "/api/packages/", 14)) {
            const char * tail = path + 14;
            const char * slash = strchr(tail, '/');
            if (slash && !strcmp(slash, "/receive")) {
                char id[32]; size_t L = (size_t)(slash - tail);
                if (L >= sizeof(id)) L = sizeof(id) - 1;
                memcpy(id, tail, L); id[L] = 0;
                return handle_packages_receive(fd, id, body);
            }
        }
        return send_status(fd, 404, "Not Found", "no");
    }
    if (!strcmp(method, "DELETE")) {
        /* DELETE /api/packages/<id> */
        if (!strncmp(path, "/api/packages/", 14))
            return handle_packages_delete(fd, path + 14);
        return send_status(fd, 404, "Not Found", "no");
    }
    if (!strcmp(method, "OPTIONS")) {
        const char * hdr =
            "HTTP/1.1 204 No Content\r\n"
            "Access-Control-Allow-Origin: *\r\n"
            "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
            "Access-Control-Allow-Headers: Content-Type\r\n"
            "Connection: close\r\n\r\n";
        return sock_send_all(fd, hdr, strlen(hdr));
    }
    return send_status(fd, 405, "Method Not Allowed", "no");
}

#define PWA_MAX_CLIENTS 6
static int g_pwa_active_clients = 0;
static pthread_mutex_t g_pwa_clients_mu = PTHREAD_MUTEX_INITIALIZER;

/* Worker thread for a single accepted connection. Owns the fd. */
static void * conn_thread(void * arg) {
    int fd = (int)(intptr_t)arg;
    struct timeval tv = { .tv_sec = 5, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    /* 4 KB holds the headers and most bodies; the buffer grows to the
     * Content-Length (up to PWA_MAX_REQ) because a full settings POST or a
     * week program with many switch points is bigger, and a cut body lost
     * its last keys / schedule entries without an error. */
    #define PWA_MAX_REQ (64 * 1024)
    size_t cap = 4096;
    char * req = malloc(cap);
    size_t r = 0;
    int photo = 0;
    while (req && r < cap - 1) {
        ssize_t k = recv(fd, req + r, cap - 1 - r, 0);
        if (k <= 0) break;
        r += (size_t)k;
        req[r] = 0;
        char * eoh = strstr(req, "\r\n\r\n");
        if (!eoh) continue;
        if (!strncmp(req, DIMPHOTO_POST, sizeof DIMPHOTO_POST - 1)) {    /* a picture, not text: straight to a file */
            photo = 1;
            handle_dimphoto_post(fd, req, eoh + 4, r - (size_t)(eoh + 4 - req));
            break;
        }
        const char * cl = strcasestr(req, "Content-Length:");
        if (!cl || cl > eoh) break;
        size_t need = (size_t)atoi(cl + 15);
        size_t hlen = (size_t)(eoh + 4 - req);
        size_t have = r - hlen;
        if (have >= need) break;
        if (hlen + need + 1 > cap && hlen + need + 1 <= PWA_MAX_REQ) {
            char * nr = realloc(req, hlen + need + 1);
            if (!nr) break;
            req = nr;
            cap = hlen + need + 1;
        }
    }
    if (req && r > 0 && !photo) dispatch(fd, req);
    free(req);
    close(fd);
    pthread_mutex_lock(&g_pwa_clients_mu);
    g_pwa_active_clients--;
    pthread_mutex_unlock(&g_pwa_clients_mu);
    return NULL;
}

#ifdef SIM
/* A connection without the port, for the tests: the caller gets the browser's end. */
int pwa_sim_connect(void) {
    int s[2];
    pthread_t t;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, s) != 0) return -1;
    pthread_mutex_lock(&g_pwa_clients_mu);
    g_pwa_active_clients++;
    pthread_mutex_unlock(&g_pwa_clients_mu);
    if (pthread_create(&t, NULL, conn_thread, (void *)(intptr_t)s[1]) != 0) { close(s[0]); close(s[1]); return -1; }
    pthread_detach(t);
    return s[0];
}
#endif

static void * pwa_thread(void * arg) {
    (void)arg;
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) { perror("[pwa] socket"); return NULL; }
    /* Close-on-exec: every curl / script toonui starts would otherwise keep
     * a copy of this socket, and a long-lived one (a client's state-stream
     * curl) held :10081 after a UI restart, so the new toonui's bind failed
     * and the web page stayed away until the next restart. */
    fcntl(srv, F_SETFD, FD_CLOEXEC);
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a = { .sin_family = AF_INET,
                             .sin_port   = htons(PWA_PORT),
                             .sin_addr   = { htonl(INADDR_ANY) } };
    /* Still taken (a leftover process from before this fix): retry rather
     * than give up, so the page comes back once that process ends. */
    for (int tries = 0; bind(srv, (struct sockaddr *)&a, sizeof(a)) != 0; tries++) {
        if (tries == 0) perror("[pwa] bind (retrying every 5 s)");
        sleep(5);
    }
    listen(srv, 8);
    fprintf(stderr, "[pwa] listening on :%d (max %d clients)\n",
            PWA_PORT, PWA_MAX_CLIENTS);

    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    /* 256 KB stack is plenty for our tiny handlers and keeps fork cost low. */
    pthread_attr_setstacksize(&at, 256 * 1024);

    while (1) {
        int c = accept(srv, NULL, NULL);
        if (c < 0) continue;
        fcntl(c, F_SETFD, FD_CLOEXEC);   /* not into the curl / scripts a handler starts */
        pthread_mutex_lock(&g_pwa_clients_mu);
        if (g_pwa_active_clients >= PWA_MAX_CLIENTS) {
            pthread_mutex_unlock(&g_pwa_clients_mu);
            send_status(c, 503, "Service Unavailable", "Too many connections\n");
            close(c);
            continue;
        }
        g_pwa_active_clients++;
        pthread_mutex_unlock(&g_pwa_clients_mu);

        pthread_t t;
        if (pthread_create(&t, &at, conn_thread, (void *)(intptr_t)c) != 0) {
            pthread_mutex_lock(&g_pwa_clients_mu);
            g_pwa_active_clients--;
            pthread_mutex_unlock(&g_pwa_clients_mu);
            close(c);
        }
    }
    pthread_attr_destroy(&at);
    return NULL;
}

int pwa_start(void) {
    pthread_t t;
    if (pthread_create(&t, NULL, pwa_thread, NULL) != 0) return -1;
    pthread_detach(t);
    return 0;
}
