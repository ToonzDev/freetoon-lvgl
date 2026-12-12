/*
 * Settings screen — a category landing page. Five tiles (Display, Weather,
 * Waste, Heating, About); tapping a tile opens a distinct modal with just
 * that category's controls.
 *
 * Modal infrastructure:
 *   modal_open(title, h)  builds a dimmed backdrop + centred panel and
 *                         returns the panel for the caller to fill.
 *   modal_close()         tears it down (async-deleted) and persists.
 * Only one category modal is open at a time, so the per-control widget
 * pointers below are simply reassigned each time a modal is built.
 *
 * The Heating modal's OpenTherm/On-Off switch does NOT write immediately —
 * it raises a confirm dialog first, because SetBoilerType reconfigures the
 * live boiler (see boxtalk.c).
 */
#include "screens.h"
#include "strutil.h"
#include "shell_util.h"
#include "boiler_remote.h"
#include "platform.h"
#include "ui_lazy.h"
#include "display.h"
#include "settings.h"
#include "energy.h"   /* water_meter_m3 */
#include "notify_ext.h"
#include "theme.h"
#include "i18n.h"
#include "domoticz.h"
#include "homey.h"
#include "otgw.h"
#include "ventilation.h"
#include "ha_mqtt.h"
#include "video.h"
#include "hue.h"
#include "homeassistant.h"
#include "calendar.h"
#include "weather.h"
#include "backlight.h"
#include "boxtalk.h"
#include "thermostat.h"
#include "wifi.h"
#include "icons.h"
#include "wxicon.h"
#include "tile_slots.h"
#include "tile_ext.h"
#include "tile_wifiqr.h"
#include "pin_modal.h"      /* pin_gate */
#include "homey_parse.h"   /* hy_fold_text */
#include "news.h"
#include "wastecollection.h"
#include "update_check.h"
#include "update_modal.h"
#include "app_updates.h"
#include "homewizard.h"
#include "rrd_repair.h"
#include "anim_overlay.h"
#include "clock_studio.h"
#include "telegram.h"
#include "pwa_server.h"
#include "retoon_bridge.h"   /* retoon_hvac */
#include "retoon_hvac_ui.h"
#include "sound.h"           /* Geluid (ReToon) */
#include "blesens.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <unistd.h>
#include <pthread.h>
#include "client_link.h"   /* client_link_check_master */
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <stdlib.h>

static lv_obj_t * scr_root = NULL;
static lv_obj_t * scr_tiles_cont = NULL;
static int        scr_light_mode = -1;

/* ---- modal state ---- */
static lv_obj_t *   cur_modal     = NULL;   /* backdrop of the topmost open modal */
static lv_obj_t *   parent_modal  = NULL;   /* backdrop underneath cur_modal when nested */
static lv_obj_t *   confirm_box   = NULL;   /* boiler-type confirm dialog (child of cur_modal) */
static lv_timer_t * modal_timer   = NULL;   /* live refresh for Heating/About modals */
static void       (*modal_tick_fn)(void) = NULL;

/* ---- per-control widget pointers (valid only while a modal is open) ---- */
static lv_obj_t * sw_enable;
static lv_obj_t * sl_timeout,  * lbl_timeout_val;
static lv_obj_t * sw_home_enable;
static lv_obj_t * sl_home_timeout, * lbl_home_timeout_val;
static lv_obj_t * sl_act,      * lbl_act_val;
static lv_obj_t * sl_dim,      * lbl_dim_val;
static lv_obj_t * sw_dim_wx;
static lv_obj_t * sw_forecast_mode, * sw_weather_feel, * sw_dim_place;
static lv_obj_t * sw_dim_waste;
static lv_obj_t * sw_dim_bars;
static lv_obj_t * lbl_dim_elec_scale_val  = NULL;
static lv_obj_t * sl_waste_lead, * lbl_waste_lead;
static lv_obj_t * sl_waste_hour, * lbl_waste_hour;
static lv_obj_t * sl_offset,   * lbl_offset_val;
static lv_obj_t * sw_preheat_settings = NULL;
static lv_obj_t * lbl_preheat_val = NULL;
static lv_obj_t * sw_boiler;
static lv_obj_t * lbl_boiler_mode;
static lv_obj_t * lbl_boiler_ot;
/* ReToon: its thermostat switch (hvac heat / off), first row of Verwarming */
static lv_obj_t * sw_hvac = NULL;
static lv_obj_t * lbl_hvac_val = NULL;
static int        pending_boiler_type = -1;
static int        s_ot_check_countdown = -1;
static int        s_ot_err_display_countdown = 0;

/* ============================ value callbacks ============================ */

static void on_enable_change(lv_event_t * e) {
    settings.auto_dim_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
}
static void on_dim_wx_change(lv_event_t * e) {
    settings.show_dim_weather = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
}
static void on_dim_bars_change(lv_event_t * e) {
    settings.show_dim_bars = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
static void on_dim_bars_swap_change(lv_event_t * e) {
    settings.dim_bars_swap = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
static void on_dim_elec_scale_change(lv_event_t * e) {
    int v = lv_slider_get_value(lv_event_get_target(e));
    settings.dim_elec_max_kwh = v;
    if (lbl_dim_elec_scale_val) {
        lv_label_set_text_fmt(lbl_dim_elec_scale_val, "%d kWh", v);
    }
    settings_save();
}
static void on_dim_bars_vertical_change(lv_event_t * e) {
    settings.dim_bars_vertical = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
static void on_dim_home_black_change(lv_event_t * e) {
    settings.dim_home_black = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
}
static void on_dim_sleep_away_black_change(lv_event_t * e) {
    settings.dim_sleep_away_black = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
/* Applied by the dim screen itself on its next load (no restart needed). */
static void on_dim_thin_font_change(lv_event_t * e) {
    settings.dim_thin_font = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
static void on_dim_center_change(lv_event_t * e) {
    settings.dim_center_width = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
static void on_dim_fc_min_change(lv_event_t * e) {
    settings.dim_fc_min = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
static void on_energy_nilm_change(lv_event_t * e) {
    settings.energy_nilm_label = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
static void on_forecast_mode_change(lv_event_t * e) {
    int daily = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings.forecast_mode = daily ? FORECAST_DAILY : FORECAST_HOURLY;
    settings_save();
}
static void on_weather_feel_change(lv_event_t * e) {
    settings.weather_use_feel = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
static void on_dim_place_change(lv_event_t * e) {
    settings.show_dim_place = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}

/* Weather modal: free-text city label + GeoNames id, both persisted via
 * the modal_close() save path. The id is what the API actually uses; the
 * label is purely cosmetic for the Weather screen header. */
static lv_obj_t * ta_wx_city = NULL;
static lv_obj_t * ta_wx_id   = NULL;
static lv_obj_t * ta_wx_lat  = NULL;
static lv_obj_t * ta_wx_lon  = NULL;
static lv_obj_t * lbl_wx_status = NULL;
static lv_obj_t * ta_master   = NULL;
static lv_obj_t * ta_master_user = NULL;
static lv_obj_t * ta_master_pass = NULL;
static lv_obj_t * sw_client   = NULL;
/* Auto-rotate modal widgets */
static lv_obj_t * sw_rotate       = NULL;
static lv_obj_t * ta_rotate_secs  = NULL;
static lv_obj_t * rotate_cb[16]   = {0};
static char       rotate_cb_id[16][48];
static int        rotate_cb_count = 0;
static lv_obj_t * sw_news         = NULL;
static lv_obj_t * ta_news_url     = NULL;
static lv_obj_t * lbl_news_status = NULL;
static lv_obj_t * lbl_news_speed  = NULL;
static lv_obj_t * sl_news_speed   = NULL;
static lv_obj_t * news_feeds_list = NULL;   /* multi-feed list */
static void on_weather_apply(lv_event_t * e) {
    (void)e;
    int city_changed = 0;
    fprintf(stderr, "[settings] weather apply: city='%s' id='%s' lat='%s' lon='%s' (saved: '%s' %d '%s' '%s')\n",
            ta_wx_city ? lv_textarea_get_text(ta_wx_city) : "-",
            ta_wx_id   ? lv_textarea_get_text(ta_wx_id)   : "-",
            ta_wx_lat  ? lv_textarea_get_text(ta_wx_lat)  : "-",
            ta_wx_lon  ? lv_textarea_get_text(ta_wx_lon)  : "-",
            settings.weather_location, settings.weather_location_id,
            settings.weather_lat, settings.weather_lon);
    if (ta_wx_city) {
        const char * c = lv_textarea_get_text(ta_wx_city);
        city_changed = strcmp(c, settings.weather_location) != 0;
        snprintf(settings.weather_location,
                 sizeof settings.weather_location, "%s", c);
    }
    /* City is authoritative: a changed name auto-resolves the Buienradar id via
     * Open-Meteo geocoding. The id field is honoured as a manual override when
     * the city is unchanged -- and also when the new name can't be found, which
     * used to silently put the OLD id back into the field (a misspelt name plus
     * a correct id came out as "Saved. De Bilt = 2757783"). */
    /* Lat/Lon: swapped values are put right (a user had lat 4.14 / lon 51.84:
     * empty rain graph, no message), impossible ones are refused, and changed
     * coordinates pick the forecast place too (nearest Buienradar place) —
     * they used to move only the rain tile and leave the forecast on De Bilt. */
    char nlat[sizeof settings.weather_lat] = "", nlon[sizeof settings.weather_lon] = "";
    if (ta_wx_lat) snprintf(nlat, sizeof nlat, "%s", lv_textarea_get_text(ta_wx_lat));
    if (ta_wx_lon) snprintf(nlon, sizeof nlon, "%s", lv_textarea_get_text(ta_wx_lon));
    int swapped = settings_coords_unswap(nlat, sizeof nlat, nlon, sizeof nlon);
    if (swapped) {
        if (ta_wx_lat) lv_textarea_set_text(ta_wx_lat, nlat);
        if (ta_wx_lon) lv_textarea_set_text(ta_wx_lon, nlon);
    }
    double la = weather_coord_atof(nlat), lo = weather_coord_atof(nlon);
    int have_coords = nlat[0] && nlon[0];
    int coords_bad = (nlat[0] || nlon[0]) &&
                     (!have_coords || la < -90 || la > 90 || lo < -180 || lo > 180 ||
                      (la == 0.0 && lo == 0.0));
    int coords_far = have_coords && !coords_bad && (la < 49 || la > 56 || lo < 2 || lo > 8);
    int coords_changed = strcmp(nlat, settings.weather_lat) || strcmp(nlon, settings.weather_lon);
    if (!coords_bad) {
        snprintf(settings.weather_lat, sizeof settings.weather_lat, "%s", nlat);
        snprintf(settings.weather_lon, sizeof settings.weather_lon, "%s", nlon);
    }
    int geo_by_coords = 0;
    if (have_coords && !coords_bad && coords_changed) {
        char nm[sizeof settings.weather_location];
        int gid = weather_geocode_coords(la, lo, nm, sizeof nm);
        if (gid > 0) {
            geo_by_coords = 1;
            settings.weather_location_id = gid;
            if (nm[0]) snprintf(settings.weather_location, sizeof settings.weather_location, "%s", nm);
            if (ta_wx_city) lv_textarea_set_text(ta_wx_city, settings.weather_location);
            if (ta_wx_id) {
                char idbuf[12]; snprintf(idbuf, sizeof idbuf, "%d", gid);
                lv_textarea_set_text(ta_wx_id, idbuf);
            }
        }
    }

    int geo_failed = 0;
    if (geo_by_coords) {
        /* place + id come from the coordinates */
    } else if (city_changed && settings.weather_location[0]) {
        int gid = weather_geocode(settings.weather_location);
        if (gid > 0) settings.weather_location_id = gid;
        else {
            geo_failed = 1;
            int id = ta_wx_id ? atoi(lv_textarea_get_text(ta_wx_id)) : 0;
            if (id > 0) settings.weather_location_id = id;
        }
        if (ta_wx_id) {
            char idbuf[12]; snprintf(idbuf, sizeof idbuf, "%d", settings.weather_location_id);
            lv_textarea_set_text(ta_wx_id, idbuf);
        }
    } else if (ta_wx_id) {
        int id = atoi(lv_textarea_get_text(ta_wx_id));
        if (id > 0) settings.weather_location_id = id;
    }
    settings_save();
    weather_relocate_async();
    extern void buienradar_rain_refresh_async(void);
    buienradar_rain_refresh_async();
    if (lbl_wx_status) {
        char st[320]; int o = 0;
        if (swapped)
            o += snprintf(st + o, sizeof st - (size_t)o, "%s",
                          tr("Lat en Lon waren omgewisseld - gecorrigeerd. ",
                             "Lat and Lon were swapped - corrected. "));
        if (coords_bad)
            o += snprintf(st + o, sizeof st - (size_t)o, "%s",
                          tr("Lat/Lon ongeldig, niet opgeslagen (NL: Lat ~51-53, Lon ~3-7). ",
                             "Lat/Lon invalid, not saved (NL: Lat ~51-53, Lon ~3-7). "));
        if (geo_by_coords)
            o += snprintf(st + o, sizeof st - (size_t)o, tr("Opgeslagen. Lat/Lon: %s = %d", "Saved. Lat/Lon: %s = %d"),
                          settings.weather_location, settings.weather_location_id);
        else if (geo_failed)
            o += snprintf(st + o, sizeof st - (size_t)o,
                          tr("Opgeslagen, maar plaats '%s' niet gevonden: controleer de spelling%s.",
                             "Saved, but '%s' was not found: check the spelling%s."),
                          settings.weather_location,
                          (settings.weather_lat[0] && settings.weather_lon[0])
                              ? tr(" (Lat/Lon worden gebruikt)", " (using Lat/Lon)") : "");
        else
            o += snprintf(st + o, sizeof st - (size_t)o, tr("Opgeslagen. %s = %d", "Saved. %s = %d"),
                          settings.weather_location, settings.weather_location_id);
        if (coords_far)
            snprintf(st + o, sizeof st - (size_t)o, "%s",
                     tr(" Let op: Lat/Lon liggen buiten Nederland/Belgie.",
                        " Note: Lat/Lon are outside the Netherlands/Belgium."));
        lv_label_set_text(lbl_wx_status, st);
    }
}
static void on_dim_waste_change(lv_event_t * e) {
    settings.show_dim_waste = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    waste_ensure_started();
}
static void on_waste_lead_change(lv_event_t * e) {
    int v = lv_slider_get_value(lv_event_get_target(e));
    settings.dim_waste_lead_days = v;
    if (v == 0)      lv_label_set_text(lbl_waste_lead, tr("uit", "off"));
    else if (v == 1) lv_label_set_text(lbl_waste_lead, tr("vanaf 1 dag vooraf", "from 1 day ahead"));
    else             lv_label_set_text_fmt(lbl_waste_lead, tr("vanaf %d dagen vooraf", "from %d days ahead"), v);
}
static void on_waste_hour_change(lv_event_t * e) {
    int v = lv_slider_get_value(lv_event_get_target(e));
    settings.dim_waste_hour = v;
    if (lbl_waste_hour) lv_label_set_text_fmt(lbl_waste_hour, "%02d:00", v);
}
static void on_timeout_change(lv_event_t * e) {
    int v = lv_slider_get_value(lv_event_get_target(e));
    settings.auto_dim_seconds = v;
    lv_label_set_text_fmt(lbl_timeout_val, "%d s", v);
}
static void on_home_enable_change(lv_event_t * e) {
    settings.auto_home_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
}
static void on_home_timeout_change(lv_event_t * e) {
    int v = lv_slider_get_value(lv_event_get_target(e));
    settings.auto_home_seconds = v;
    lv_label_set_text_fmt(lbl_home_timeout_val, "%d s", v);
}
static void on_act_change(lv_event_t * e) {
    int v = lv_slider_get_value(lv_event_get_target(e));
    settings.active_brightness = v;
    lv_label_set_text_fmt(lbl_act_val, "%d", v);
    backlight_set(v);                       /* live preview */
}
static void on_dim_change(lv_event_t * e) {
    int v = lv_slider_get_value(lv_event_get_target(e));
    settings.dim_brightness = v;
    lv_label_set_text_fmt(lbl_dim_val, "%d", v);
}
#ifndef TOON1
static void on_auto_brightness_change(lv_event_t * e) {
    int on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings.auto_brightness = on;
    if (on) {
        int lvl = backlight_auto_level(settings.dim_brightness, settings.active_brightness);
        backlight_set(lvl >= 0 ? lvl : settings.active_brightness);
    } else {
        backlight_set(settings.active_brightness);
    }
}
#endif
/* Heating settings (correction, pre-heating, Verwarmingsinstallatie) can't be
 * changed here: a client whose master doesn't take them (a stock master, or
 * FreeToon before /api/heating). A client with a FreeToon master changes the
 * master's, through boxtalk.c. */
/* The room-temperature offset, pre-heating and the heating installation
 * are not this Toon's to change: on a client the master's, on ReToon
 * ReToon's (not on its MQTT interface; it learns pre-heating itself). */
static int heat_readonly(void) {
    return (settings.client_mode && !boxtalk_heating_remote()) || platform_is_retoon();
}
static const char * heat_readonly_text(void) {
    return platform_is_retoon() ? tr("Geregeld door ReToon", "Managed by ReToon")
                                : tr("Beheerd door Master", "Managed by Master");
}

/* Room-temp correction: happ_thermstat owns it (shared with qt-gui), the
 * slider works in tenths of a degree over qt-gui's ±6.0 range. Dragging only
 * updates the label; the value is written once, on release. */
static void offset_label(int tenths) {
    if (!lbl_offset_val) return;
    if (tenths == 0) { lv_label_set_text(lbl_offset_val, "0.0 C"); return; }
    lv_label_set_text_fmt(lbl_offset_val, "%c%d.%d C", tenths < 0 ? '-' : '+',
                          abs(tenths) / 10, abs(tenths) % 10);
}

static int offset_tenths_now(void) {
    float o = toon_state.temp_offset;
    return (int)(o * 10.0f + (o < 0 ? -0.5f : 0.5f));
}

static void on_offset_change(lv_event_t * e) {
    lv_obj_t * s = lv_event_get_target(e);
    int v = lv_slider_get_value(s);
    offset_label(v);
    if (lv_event_get_code(e) == LV_EVENT_RELEASED && !heat_readonly()
        && toon_state.temp_offset_valid && v != offset_tenths_now())
        thermostat_set_temp_offset(v / 10.0f);
}

/* Keep the slider in step with happ_thermstat (startup read arriving late,
 * or the read-back after a write) unless the user is dragging it. */
static void offset_sync(void) {
    if (!sl_offset || heat_readonly()) return;
    if (lv_obj_has_state(sl_offset, LV_STATE_PRESSED)) return;
    if (!toon_state.temp_offset_valid) {
        lv_obj_add_state(sl_offset, LV_STATE_DISABLED);
        if (lbl_offset_val) lv_label_set_text(lbl_offset_val, tr("Onbekend", "Unknown"));
        return;
    }
    lv_obj_clear_state(sl_offset, LV_STATE_DISABLED);
    int t = offset_tenths_now();
    if (lv_slider_get_value(sl_offset) != t) lv_slider_set_value(sl_offset, t, LV_ANIM_OFF);
    offset_label(t);
}

/* ============================ small builders ============================ */

/* One settings row inside a modal panel: title at left, optional value
   label at right, control area below. Returns the row container. */
static lv_obj_t * panel_row(lv_obj_t * parent, int y, const char * title,
                            lv_obj_t ** out_val_lbl) {
    lv_obj_t * row = lv_obj_create(parent);
    lv_obj_set_size(row, SX(800), SY(74));
    int row_y = SY(y);
    int min_y = SY(64) + (DISP_VER < 600 ? 12 : 6);
    if (row_y < min_y) row_y = min_y;
    lv_obj_align(row, LV_ALIGN_TOP_LEFT, SX(4), row_y);
    lv_obj_set_style_bg_color(row, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_radius(row, 12, 0);
    lv_obj_set_style_pad_all(row, 12, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);   /* swallow taps, don't close modal */

    lv_obj_t * lbl = lv_label_create(row);
    lv_obj_set_style_text_color(lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl, SF(22), 0);
    lv_label_set_text(lbl, title);
    lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, 0, 0);

    if (out_val_lbl) {
        *out_val_lbl = lv_label_create(row);
        lv_obj_set_style_text_color(*out_val_lbl, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(*out_val_lbl, SF(22), 0);
        lv_obj_align(*out_val_lbl, LV_ALIGN_TOP_RIGHT, 0, 0);
    }
    return row;
}

/* A slider that fills the bottom of a row built by panel_row(). */
static lv_obj_t * row_slider(lv_obj_t * row, int lo, int hi, int val,
                             lv_event_cb_t cb) {
    lv_obj_t * s = lv_slider_create(row);
    lv_obj_set_size(s, SX(760), SY(14));
    lv_obj_align(s, LV_ALIGN_BOTTOM_MID, 0, SY(-2));
    lv_slider_set_range(s, lo, hi);
    lv_slider_set_value(s, val, LV_ANIM_OFF);
    lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return s;
}

/* A switch pinned to the right of a panel_row(). */
static lv_obj_t * row_switch(lv_obj_t * row, int checked, lv_event_cb_t cb) {
    lv_obj_t * sw = lv_switch_create(row);
    lv_obj_set_size(sw, SX(64), SY(30));
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, SX(-4), 0);
    if (checked) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, NULL);
    /* If row has a value label (child 1), align it cleanly to the left of the switch */
    if (lv_obj_get_child_cnt(row) >= 3) {
        lv_obj_t * val_lbl = lv_obj_get_child(row, 1);
        lv_obj_align(val_lbl, LV_ALIGN_RIGHT_MID, SX(-80), 0);
    }
    return sw;
}

/* ===================== on-screen keyboard for modals =====================
 * The Toon registers only a touch indev, so no hardware/VNC keyboard ever
 * reaches LVGL. Every textarea in these modals therefore needs a tappable
 * keyboard. We keep one floating keyboard on the top layer that pops up when
 * a textarea is tapped and hides on OK/close/defocus. modal_open() schedules
 * settings_attach_kb_async() so it runs once the modal's textareas exist. */
static lv_obj_t * g_kb = NULL;

/* Numeric keypad with ':' and '.' (host:port / IP entry) — mirrors LVGL's
   default number map but swaps the unused '+/-' for ':'. */
static const char * const kb_num_map[] = {
    "1", "2", "3", LV_SYMBOL_KEYBOARD, "\n",
    "4", "5", "6", LV_SYMBOL_OK, "\n",
    "7", "8", "9", LV_SYMBOL_BACKSPACE, "\n",
    ":", "0", ".", LV_SYMBOL_LEFT, LV_SYMBOL_RIGHT, ""
};
static const lv_btnmatrix_ctrl_t kb_num_ctrl[] = {
    1, 1, 1, LV_KEYBOARD_CTRL_BTN_FLAGS | 2,
    1, 1, 1, LV_KEYBOARD_CTRL_BTN_FLAGS | 2,
    1, 1, 1, 2,
    1, 1, 1, 1, 1
};

static lv_obj_t * s_last_scroll_parent = NULL;

static void kb_hide(void) {
    if (g_kb) lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    if (s_last_scroll_parent && lv_obj_is_valid(s_last_scroll_parent)) {
        lv_obj_set_style_pad_bottom(s_last_scroll_parent, SUNI(40), 0);
        s_last_scroll_parent = NULL;
    }
}

static void kb_event(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_READY || c == LV_EVENT_CANCEL) kb_hide();
}
/* Tag a textarea as numeric/IP so its keyboard opens on the number pad (digits
 * + '.' on one screen — no bouncing to the letters screen for the dots). The
 * keyboard-icon key still switches to letters for the odd hostname. */
#define KB_NUMERIC ((void *)(intptr_t)0x4e554d)   /* 'NUM' */
static void ta_make_numeric(lv_obj_t * ta) { if (ta) lv_obj_set_user_data(ta, KB_NUMERIC); }

static void ta_kb_event(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    lv_obj_t * ta = lv_event_get_target(e);
    if (c == LV_EVENT_FOCUSED || c == LV_EVENT_CLICKED) {
        if (!g_kb) {
            g_kb = lv_keyboard_create(lv_layer_top());
            lv_obj_set_size(g_kb, LV_HOR_RES, SY(240));
            lv_obj_align(g_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
            lv_obj_add_event_cb(g_kb, kb_event, LV_EVENT_ALL, NULL);
            lv_keyboard_set_map(g_kb, LV_KEYBOARD_MODE_NUMBER, (const char **)kb_num_map, kb_num_ctrl);
        }
        lv_keyboard_set_textarea(g_kb, ta);
        lv_keyboard_set_mode(g_kb, lv_obj_get_user_data(ta) == KB_NUMERIC
                             ? LV_KEYBOARD_MODE_NUMBER : LV_KEYBOARD_MODE_TEXT_LOWER);
        lv_obj_clear_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(g_kb);

        /* Scroll the textarea up so it is never obscured by the keyboard */
        lv_obj_t * p = lv_obj_get_parent(ta);
        while (p && !lv_obj_has_flag(p, LV_OBJ_FLAG_SCROLLABLE)) {
            p = lv_obj_get_parent(p);
        }
        if (p) {
            s_last_scroll_parent = p;
            lv_obj_set_style_pad_bottom(p, SY(260), 0);
            lv_obj_update_layout(p);
            lv_area_t ta_area;
            lv_obj_get_coords(ta, &ta_area);
            lv_coord_t kb_top = DISP_VER - SY(240);
            if (ta_area.y2 >= kb_top - SY(10)) {
                lv_coord_t shift = ta_area.y2 - (kb_top - SY(25));
                lv_obj_scroll_by_bounded(p, 0, -shift, LV_ANIM_ON);
            }
        }
    } else if (c == LV_EVENT_DEFOCUSED) {
        kb_hide();
    } else if (c == LV_EVENT_DELETE) {
        /* Textarea (and its modal) going away — drop the dangling binding. */
        if (g_kb && lv_keyboard_get_textarea(g_kb) == ta) {
            lv_keyboard_set_textarea(g_kb, NULL);
            kb_hide();
        }
    }
}
static void settings_attach_kb_tree(lv_obj_t * obj) {
    uint32_t n = lv_obj_get_child_cnt(obj);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t * ch = lv_obj_get_child(obj, i);
        if (lv_obj_check_type(ch, &lv_textarea_class))
            lv_obj_add_event_cb(ch, ta_kb_event, LV_EVENT_ALL, NULL);
        settings_attach_kb_tree(ch);
    }
}
static void settings_attach_kb_async(void * panel) { settings_attach_kb_tree((lv_obj_t *)panel); }

/* ============================ modal infra ============================ */

static void modal_timer_cb(lv_timer_t * t) { (void)t; if (modal_tick_fn) modal_tick_fn(); }

static void modal_close(lv_event_t * e) {
    (void)e;
    kb_hide();
    if (confirm_box) { lv_obj_del_async(confirm_box); confirm_box = NULL; }
    if (modal_timer) { lv_timer_del(modal_timer); modal_timer = NULL; }
    modal_tick_fn = NULL;
    if (cur_modal) {
        lv_obj_t * m = cur_modal;
        cur_modal = parent_modal;     /* restore the modal underneath, if any */
        parent_modal = NULL;
        lv_obj_del_async(m);          /* async: we're inside a descendant's event */
    }
    if (e) lv_event_stop_bubbling(e); /* prevent the click from bubbling to the
                                         backdrop and firing modal_close twice */
    settings_save();                  /* persist whatever the modal changed */
}

static void clean_finish(void);

void screen_settings_close_modals(void) {
    clean_finish();
    while (cur_modal) {
        modal_close(NULL);
    }
}

/* Build a dimmed full-screen backdrop + centred panel. Returns the panel;
   caller positions its content below y≈64 (title + close button live there). */
static int g_modal_wide = 0;   /* next modal_open: near screen width (set just before the call) */
static lv_obj_t * modal_open(const char * title, int panel_h) {
    /* Parent on the TOP LAYER, not lv_scr_act(): the Settings grid scrolls, and
     * a backdrop parented to the scrolled screen sits at content-(0,0) — i.e.
     * above the viewport once you've scrolled down to a low tile (e.g. Agenda),
     * so the centered panel's top runs off-screen ("scroll the whole screen up
     * to see it"). The top layer is a fixed full-screen overlay that's never
     * scrolled, so the panel always centers on the real screen — and it still
     * works when a modal is opened from the home screen too. */
    if (cur_modal) parent_modal = cur_modal;  /* nesting: save the modal underneath */
    cur_modal = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(cur_modal);
    lv_obj_set_size(cur_modal, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(cur_modal, 0, 0);
    lv_obj_set_style_bg_color(cur_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(cur_modal, LV_OPA_70, 0);
    lv_obj_clear_flag(cur_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(cur_modal, LV_OBJ_FLAG_CLICKABLE);          /* tap-outside target */
    lv_obj_add_event_cb(cur_modal, modal_close, LV_EVENT_CLICKED, NULL);

    /* Full screen (2026-12-11, user's choice; was a 860-wide window over a dimmed backdrop):
     * the page covers the screen, the X closes it (no tap-outside any more). The content
     * column keeps its old width (860 design px, or near the screen width with
     * g_modal_wide), centred, so every caller's x / y offsets still fit; only the height
     * grows to the whole screen, so lists get more room to scroll. panel_h is ignored. */
    (void)panel_h;
    int mw = g_modal_wide ? DISP_HOR - SX(24) : SX(860);
    g_modal_wide = 0;
    if (mw > DISP_HOR) mw = DISP_HOR;
    int side = (DISP_HOR - mw) / 2;                             /* empty strip left and right */
    lv_obj_t * panel = lv_obj_create(cur_modal);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(panel, DISP_HOR, DISP_VER);
    lv_obj_set_pos(panel, 0, 0);
    lv_obj_set_style_bg_color(panel, lv_color_hex(settings.home_light_mode ? 0xffffff : 0x16243a), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(panel, 0, 0);
    lv_obj_set_style_radius(panel, 0, 0);
    lv_obj_set_style_pad_all(panel, 0, 0);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);              /* stop taps reaching backdrop */

    /* Scrollable body hosting caller controls: the whole screen, so a swipe anywhere
     * scrolls (also in the side strips, without catching a slider). Content starts at
     * (0,0) inside the column so existing callers' y-offsets (e.g. y=70) place it below
     * the fixed 64px header. */
    lv_obj_t * body = lv_obj_create(panel);
    lv_obj_set_size(body, DISP_HOR, DISP_VER);
    lv_obj_set_pos(body, 0, 0);
    lv_obj_set_style_bg_opa(body, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(body, 0, 0);
    lv_obj_set_style_radius(body, 0, 0);
    lv_obj_set_style_pad_hor(body, side + 20, 0);
    lv_obj_set_style_pad_top(body, 0, 0);
    lv_obj_set_style_pad_bottom(body, SUNI(40), 0);
    lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(body, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(body, LV_SCROLLBAR_MODE_AUTO);

    /* Fixed top header bar on top of the scrolling body so title & "X" never scroll off:
     * the title at the left like the other screens (ui_page), the X 12 px from the edge. */
    lv_obj_t * hdr = lv_obj_create(panel);
    lv_obj_set_size(hdr, DISP_HOR, SY(64));
    lv_obj_set_pos(hdr, 0, 0);
    lv_obj_set_style_bg_color(hdr, lv_color_hex(settings.home_light_mode ? 0xffffff : 0x16243a), 0);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(hdr, 0, 0);
    lv_obj_set_style_radius(hdr, 0, 0);
    lv_obj_set_style_pad_hor(hdr, 0, 0);
    lv_obj_set_style_pad_ver(hdr, 0, 0);
    lv_obj_clear_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(hdr, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * x = lv_btn_create(hdr);
    int x_w = (DISP_HOR < 1000) ? 68 : 74;
    int x_h = (DISP_VER < 600) ? 46 : 50;
    lv_obj_set_size(x, x_w, x_h);
    lv_obj_align(x, LV_ALIGN_RIGHT_MID, -SX(12), 0);

    lv_obj_t * t = lv_label_create(hdr);
    lv_obj_set_style_text_font(t, SF(28), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_width(t, DISP_HOR - SX(24) - x_w - SX(12) - SX(16));   /* stops before the X */
    lv_label_set_text(t, title);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, SX(24), 0);
    lv_obj_set_style_bg_color(x, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(x, 12, 0);
    lv_obj_set_ext_click_area(x, (DISP_VER < 600) ? 6 : 10);
    lv_obj_add_event_cb(x, modal_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t * xl = lv_label_create(x);
    lv_label_set_text(xl, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_font(xl, SF(22), 0);
    lv_obj_set_style_text_color(xl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(xl);

    /* After the caller fills this panel, wire a pop-up keyboard to every
     * textarea it created (runs on the next LVGL tick). */
    lv_async_call(settings_attach_kb_async, panel);
    return body;
}

/* ====================== boiler-type confirm dialog ====================== */

static void confirm_dismiss(void) {
    if (confirm_box) { lv_obj_del_async(confirm_box); confirm_box = NULL; }
}

static void on_boiler_confirm_yes(lv_event_t * e) {
    (void)e;
    if (pending_boiler_type == 0 || pending_boiler_type == 1) {
        thermostat_set_boiler_type(pending_boiler_type);
        if (pending_boiler_type == 0) {
            /* User requested OpenTherm: start a 35-second countdown to verify OT boiler comms.
             * happ_thermstat takes up to ~30s to exhaust retries if no boiler is connected. */
            s_ot_check_countdown = 35;
            s_ot_err_display_countdown = 0;
            toon_state.ot_comm_error = 0;
        } else {
            s_ot_check_countdown = -1;
            s_ot_err_display_countdown = 0;
        }
    }
    confirm_dismiss();
}

static void on_boiler_confirm_no(lv_event_t * e) {
    (void)e;
    /* revert the switch to whatever the boiler currently reports */
    if (sw_boiler) {
        if (toon_state.boiler_type == 0) lv_obj_clear_state(sw_boiler, LV_STATE_CHECKED);
        else                             lv_obj_add_state(sw_boiler, LV_STATE_CHECKED);
    }
    confirm_dismiss();
}

static void on_boiler_switch(lv_event_t * e) {
    int want_onoff = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    pending_boiler_type = want_onoff;     /* 1 = On/Off, 0 = OpenTherm */

    /* Confirm dialog, layered on top of the Heating modal. */
    confirm_box = lv_obj_create(cur_modal);
    lv_obj_remove_style_all(confirm_box);
    lv_obj_set_size(confirm_box, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(confirm_box, 0, 0);
    lv_obj_set_style_bg_color(confirm_box, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(confirm_box, LV_OPA_60, 0);
    lv_obj_clear_flag(confirm_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(confirm_box, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * dlg = lv_obj_create(confirm_box);
    lv_obj_set_size(dlg, SX(720), SY(360));
    lv_obj_center(dlg);
    lv_obj_set_style_bg_color(dlg, lv_color_hex(0x2a1c1c), 0);
    lv_obj_set_style_border_color(dlg, lv_color_hex(0xcc5544), 0);
    lv_obj_set_style_border_width(dlg, 2, 0);
    lv_obj_set_style_radius(dlg, 16, 0);
    lv_obj_set_style_pad_all(dlg, 24, 0);
    lv_obj_clear_flag(dlg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(dlg, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * dt = lv_label_create(dlg);
    lv_obj_set_style_text_font(dt, SF(28), 0);
    lv_obj_set_style_text_color(dt, lv_color_hex(0xffcc66), 0);
    lv_label_set_text(dt, tr("Ketelregeling wijzigen?", "Change boiler control?"));
    lv_obj_align(dt, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t * body = lv_label_create(dlg);
    lv_obj_set_style_text_font(body, SF(18), 0);
    lv_obj_set_style_text_color(body, lv_color_hex(0xddddee), 0);
    lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(body, SX(672));
    lv_label_set_text_fmt(body,
        tr("Ketelregeling omzetten naar %s?\n\n"
           "Dit verandert hoe Toon je ketel aanstuurt en wordt direct naar "
           "het apparaat geschreven. Wijzig dit alleen als je je ketel-"
           "bedrading kent - de verkeerde instelling kan je verwarming uitschakelen.",
           "Switch boiler control to %s?\n\n"
           "This reconfigures how Toon drives your boiler and is written to "
           "the device immediately. Only change it if you know your boiler "
           "wiring - the wrong setting can stop your heating from working."),
        want_onoff ? "On/Off" : "OpenTherm");
    lv_obj_align(body, LV_ALIGN_TOP_LEFT, 0, SY(48));

    lv_obj_t * b_no = lv_btn_create(dlg);
    lv_obj_set_size(b_no, SX(200), SY(64));
    lv_obj_align(b_no, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_color(b_no, lv_color_hex(0x44556a), 0);
    lv_obj_set_style_radius(b_no, 12, 0);
    lv_obj_add_event_cb(b_no, on_boiler_confirm_no, LV_EVENT_CLICKED, NULL);
    lv_obj_t * b_no_l = lv_label_create(b_no);
    lv_label_set_text(b_no_l, tr("Annuleren", "Cancel"));
    lv_obj_set_style_text_font(b_no_l, SF(22), 0);
    lv_obj_center(b_no_l);

    lv_obj_t * b_yes = lv_btn_create(dlg);
    lv_obj_set_size(b_yes, SX(260), SY(64));
    lv_obj_align(b_yes, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(b_yes, lv_color_hex(0xcc5544), 0);
    lv_obj_set_style_radius(b_yes, 12, 0);
    lv_obj_add_event_cb(b_yes, on_boiler_confirm_yes, LV_EVENT_CLICKED, NULL);
    lv_obj_t * b_yes_l = lv_label_create(b_yes);
    lv_label_set_text_fmt(b_yes_l, tr("Zet %s", "Set %s"), want_onoff ? "On/Off" : "OpenTherm");
    lv_obj_set_style_text_font(b_yes_l, SF(22), 0);
    lv_obj_center(b_yes_l);
}

/* Pre-heating row: shows happ_thermstat's own setting (maxPreheatTime > 0),
 * nothing is stored locally. Widgets are only touched when the shown state
 * changes (0 = off, 1 = on, 2 = active). */
static int s_preheat_shown = -1;

static void preheat_row_sync(void) {
    if (!lbl_preheat_val || !sw_preheat_settings || heat_readonly()) return;
    int en = toon_state.preheating_enabled ? 1 : 0;
    int st = (en && boxtalk_preheat_shown()) ? 2 : en;
    if (st == s_preheat_shown) return;
    s_preheat_shown = st;
    if (en) lv_obj_add_state(sw_preheat_settings, LV_STATE_CHECKED);
    else    lv_obj_clear_state(sw_preheat_settings, LV_STATE_CHECKED);
    lv_label_set_text(lbl_preheat_val, st == 2 ? tr("Actief", "Active")
                                     : st == 1 ? tr("Aan", "On") : tr("Uit", "Off"));
    lv_obj_set_style_text_color(lbl_preheat_val,
        lv_color_hex(st == 2 ? THEME_WARN_ORANGE : THEME_TEXT_DIM), 0);
}

static void on_preheat_settings_toggle(lv_event_t * e) {
    (void)e;
    if (!sw_preheat_settings) return;
    thermostat_set_preheating(lv_obj_has_state(sw_preheat_settings, LV_STATE_CHECKED));
    /* If the send failed, toon_state is unchanged and this flips it back. */
    s_preheat_shown = -1;
    preheat_row_sync();
}

/* ---- Verwarmingsinstallatie (qt-gui Instellingen > Verwarming) ----------
 * Standaard (90°, max. 3°/uur) or Handmatig: Aanvoertemperatuur 6..90° and
 * Max. opwarmsnelheid 1..8° per uur. happ_thermstat owns the values (shared
 * with qt-gui): read with GetChSettings, written with SetChSettings. */
static lv_obj_t * lbl_chinst_val = NULL;
static lv_obj_t * chinst_dlg = NULL, * chinst_lbl_temp = NULL, * chinst_lbl_rate = NULL;
static lv_obj_t * chinst_btn_std = NULL, * chinst_btn_man = NULL, * chinst_manual_box = NULL;
static int chinst_type = CH_INST_STANDARD, chinst_temp = 90, chinst_rate = 3;
static int chinst_shown = -2;   /* last painted (type*10000 + temp*100 + rate), -1 = unknown */

static void chinst_row_sync(void) {
    if (!lbl_chinst_val || heat_readonly()) return;
    int key = toon_state.ch_inst_valid
            ? toon_state.ch_heating_type * 10000 + (int)(toon_state.ch_max_temp + 0.5f) * 100
              + (int)(toon_state.ch_max_rate + 0.5f)
            : -1;
    if (key == chinst_shown) return;
    chinst_shown = key;
    if (!toon_state.ch_inst_valid)
        lv_label_set_text(lbl_chinst_val, tr("Onbekend", "Unknown"));
    else
        lv_label_set_text_fmt(lbl_chinst_val, tr("%s (%d\xC2\xB0, max. %d\xC2\xB0 /uur)", "%s (%d\xC2\xB0, max. %d\xC2\xB0 /hour)"),
                              toon_state.ch_heating_type == CH_INST_MANUAL ? tr("Handmatig", "Manual")
                                                                           : tr("Standaard", "Default"),
                              (int)(toon_state.ch_max_temp + 0.5f), (int)(toon_state.ch_max_rate + 0.5f));
}

static void chinst_paint(void) {
    if (!chinst_dlg) return;
    int man = chinst_type == CH_INST_MANUAL;
    lv_obj_set_style_bg_color(chinst_btn_std, lv_color_hex(man ? THEME_BTN_BG : THEME_BTN_ACCENT), 0);
    lv_obj_set_style_bg_color(chinst_btn_man, lv_color_hex(man ? THEME_BTN_ACCENT : THEME_BTN_BG), 0);
    if (man) lv_obj_clear_flag(chinst_manual_box, LV_OBJ_FLAG_HIDDEN);
    else     lv_obj_add_flag(chinst_manual_box, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text_fmt(chinst_lbl_temp, "%d\xC2\xB0", chinst_temp);
    lv_label_set_text_fmt(chinst_lbl_rate, tr("%d\xC2\xB0 per uur", "%d\xC2\xB0 per hour"), chinst_rate);
}
static void chinst_close(void) {
    if (chinst_dlg) { lv_obj_del_async(chinst_dlg); chinst_dlg = NULL; }
}
/* Also when the Verwarming window closes with the dialog still open. */
static void on_chinst_deleted(lv_event_t * e) {
    if (lv_event_get_target(e) == chinst_dlg) chinst_dlg = NULL;
}
static void on_chinst_type(lv_event_t * e) {
    chinst_type = (int)(intptr_t)lv_event_get_user_data(e);
    if (chinst_type == CH_INST_MANUAL && toon_state.ch_heating_type != CH_INST_MANUAL
        && chinst_temp == 90 && chinst_rate == 3) {
        chinst_temp = 80;   /* qt-gui's starting point for Handmatig */
    }
    chinst_paint();
}
static void on_chinst_step(lv_event_t * e) {
    int code = (int)(intptr_t)lv_event_get_user_data(e);   /* 1/-1 temp, 2/-2 rate */
    if (code == 1  && chinst_temp < 90) chinst_temp++;
    if (code == -1 && chinst_temp > 6)  chinst_temp--;
    if (code == 2  && chinst_rate < 8)  chinst_rate++;
    if (code == -2 && chinst_rate > 1)  chinst_rate--;
    chinst_paint();
}
static void on_chinst_cancel(lv_event_t * e) { (void)e; chinst_close(); }
static void on_chinst_save(lv_event_t * e) {
    (void)e;
    thermostat_set_ch_settings(chinst_type, chinst_temp, chinst_rate);
    chinst_shown = -2;              /* repaint the row from the read-back */
    chinst_close();
}

static lv_obj_t * chinst_btn(lv_obj_t * par, const char * txt, lv_coord_t w, lv_coord_t h,
                             lv_event_cb_t cb, intptr_t ud) {
    lv_obj_t * b = lv_btn_create(par);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)ud);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, SF(20), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(l);
    return b;
}

/* "-  value  +" with a caption above, inside the manual box. */
static lv_obj_t * chinst_stepper(lv_obj_t * par, lv_coord_t x, const char * caption, int code) {
    lv_obj_t * c = lv_label_create(par);
    lv_label_set_text(c, caption);
    lv_obj_set_style_text_font(c, SF(18), 0);
    lv_obj_set_style_text_color(c, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_align(c, LV_ALIGN_TOP_LEFT, x, 0);
    lv_obj_t * b = chinst_btn(par, "-", SX(64), SY(56), on_chinst_step, -code);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, x, SY(32));
    b = chinst_btn(par, "+", SX(64), SY(56), on_chinst_step, code);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, x + SX(228), SY(32));
    lv_obj_t * v = lv_label_create(par);
    lv_obj_set_style_text_font(v, SF(24), 0);
    lv_obj_set_style_text_color(v, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_width(v, SX(156));
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(v, LV_ALIGN_TOP_LEFT, x + SX(68), SY(46));
    return v;
}

static void open_chinst_dialog(lv_event_t * e) {
    (void)e;
    if (chinst_dlg || !cur_modal || heat_readonly()) return;
    if (!toon_state.ch_inst_valid) { thermostat_get_ch_settings(); return; }
    chinst_type = toon_state.ch_heating_type == CH_INST_MANUAL ? CH_INST_MANUAL : CH_INST_STANDARD;
    chinst_temp = (int)(toon_state.ch_max_temp + 0.5f);
    chinst_rate = (int)(toon_state.ch_max_rate + 0.5f);

    /* over the Verwarming window, gone with it */
    chinst_dlg = lv_obj_create(cur_modal);
    lv_obj_remove_style_all(chinst_dlg);
    lv_obj_set_size(chinst_dlg, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(chinst_dlg, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(chinst_dlg, LV_OPA_60, 0);
    lv_obj_add_flag(chinst_dlg, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(chinst_dlg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(chinst_dlg, on_chinst_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(chinst_dlg, on_chinst_deleted, LV_EVENT_DELETE, NULL);

    lv_obj_t * p = lv_obj_create(chinst_dlg);
    lv_obj_set_size(p, SX(680), SY(430));
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(p, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, 16, 0);
    lv_obj_set_style_pad_all(p, SX(24), 0);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * t = lv_label_create(p);
    lv_label_set_text(t, tr("Verwarmingsinstallatie", "Heating installation"));
    lv_obj_set_style_text_font(t, SF(28), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_coord_t bw = SX(305);
    chinst_btn_std = chinst_btn(p, tr("Standaard (90\xC2\xB0, max. 3\xC2\xB0 /uur)", "Default (90\xC2\xB0, max. 3\xC2\xB0 /hour)"),
                                bw, SY(56), on_chinst_type, CH_INST_STANDARD);
    lv_obj_align(chinst_btn_std, LV_ALIGN_TOP_LEFT, 0, SY(50));
    chinst_btn_man = chinst_btn(p, tr("Handmatig", "Manual"), bw, SY(56), on_chinst_type, CH_INST_MANUAL);
    lv_obj_align(chinst_btn_man, LV_ALIGN_TOP_RIGHT, 0, SY(50));

    chinst_manual_box = lv_obj_create(p);
    lv_obj_remove_style_all(chinst_manual_box);
    lv_obj_set_size(chinst_manual_box, LV_PCT(100), SY(100));
    lv_obj_align(chinst_manual_box, LV_ALIGN_TOP_LEFT, 0, SY(130));
    lv_obj_clear_flag(chinst_manual_box, LV_OBJ_FLAG_SCROLLABLE);
    chinst_lbl_temp = chinst_stepper(chinst_manual_box, 0, tr("Aanvoertemperatuur", "Flow temperature"), 1);
    chinst_lbl_rate = chinst_stepper(chinst_manual_box, SX(334), tr("Max. opwarmsnelheid", "Max. heating rate"), 2);

    lv_obj_t * note = lv_label_create(p);
    lv_obj_set_width(note, LV_PCT(100));
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
    lv_label_set_text(note, tr("Gedeeld met de Eneco-weergave; het wordt direct in de thermostaat opgeslagen.",
                               "Shared with the Eneco UI; stored in the thermostat straight away."));
    lv_obj_set_style_text_font(note, SF(16), 0);
    lv_obj_set_style_text_color(note, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_align(note, LV_ALIGN_TOP_LEFT, 0, SY(244));

    lv_obj_t * b = chinst_btn(p, tr("Annuleren", "Cancel"), bw, SY(56), on_chinst_cancel, 0);
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    b = chinst_btn(p, tr("Opslaan", "Save"), bw, SY(56), on_chinst_save, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_ACCENT), 0);
    lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    chinst_paint();
}

/* ============================ live ticks ============================ */

/* The switch shows what ReToon reports; a tap only asks (confirm dialog). */
static void hvac_row_sync(void) {
    if (!sw_hvac || !lv_obj_is_valid(sw_hvac)) return;
    int hv = retoon_hvac();
    int known = retoon_bridge_connected() && hv >= 0;
    char raw[16];
    retoon_hvac_raw(raw, sizeof raw);
    const char * txt = !retoon_bridge_connected() ? tr("Onbekend", "Unknown")
                     : hv == 1 ? tr("Aan", "On") : hv == 0 ? tr("Uit", "Off")
                     : raw[0] ? raw : tr("Onbekend", "Unknown");
    if (lbl_hvac_val) {
        ui_label_set_text(lbl_hvac_val, txt);
        ui_obj_set_style_text_color(lbl_hvac_val, lv_color_hex(hv == 0 && known ? 0xff6655 : THEME_TEXT_DIM), 0);
    }
    if ((hv != 0) != lv_obj_has_state(sw_hvac, LV_STATE_CHECKED)) {
        if (hv != 0) lv_obj_add_state(sw_hvac, LV_STATE_CHECKED);
        else         lv_obj_clear_state(sw_hvac, LV_STATE_CHECKED);
    }
    if (retoon_bridge_connected() != !lv_obj_has_state(sw_hvac, LV_STATE_DISABLED)) {
        if (retoon_bridge_connected()) lv_obj_clear_state(sw_hvac, LV_STATE_DISABLED);
        else                           lv_obj_add_state(sw_hvac, LV_STATE_DISABLED);
    }
}

static void on_hvac_switch(lv_event_t * e) {
    int want = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    hvac_row_sync();                          /* back to the real state until confirmed */
    rt_hvac_confirm_open(want, hvac_row_sync);
}

static void heating_tick(void) {
    hvac_row_sync();
    chinst_row_sync();
    offset_sync();
    preheat_row_sync();
    if (s_ot_err_display_countdown > 0) {
        s_ot_err_display_countdown--;
        if (lbl_boiler_mode) {
            lv_label_set_text(lbl_boiler_mode, tr("Huidige modus: On/Off (OT-fout)", "Current mode: On/Off (OT error)"));
        }
        if (lbl_boiler_ot) {
            lv_label_set_text(lbl_boiler_ot, tr("Geen ketelreactie: teruggezet naar On/Off", "No boiler response: reverted to On/Off"));
        }
        return;
    }

    /* The automatic revert to On/Off (CR6) only happens at the end of the
     * check that follows the user's own switch to OpenTherm (below). It used
     * to fire whenever this modal was open and happ_thermstat reported an OT
     * error, even a transient one, and wrote On/Off to the device: an
     * OpenTherm boiler then never fired again (field report). Any other OT
     * error is only shown ("OT-link FOUT"), the setting is left alone. */
    if (s_ot_check_countdown > 0) {
        s_ot_check_countdown--;
        if (lbl_boiler_mode) {
            /* Keep concise so it never collides with the switch label on the right */
            lv_label_set_text(lbl_boiler_mode, tr("Huidige modus: controleren...", "Current mode: checking..."));
        }
        if (lbl_boiler_ot) {
            /* Full-width line at SY(70) displays the remaining seconds */
            lv_label_set_text_fmt(lbl_boiler_ot,
                tr("OpenTherm ketel zoeken... (%d s)", "Searching for OpenTherm boiler... (%d s)"),
                s_ot_check_countdown + 1);
        }
        return;
    } else if (s_ot_check_countdown == 0) {
        s_ot_check_countdown = -1;
        /* Timeout reached: check if OpenTherm communications are active */
        if (toon_state.ot_comm_error != 0) {
            /* No OpenTherm comms found: move back to On/Off (CR6) */
            s_ot_err_display_countdown = 6;
            thermostat_set_boiler_type(1);
            toon_state.boiler_type = 1;
            if (sw_boiler) {
                lv_obj_add_state(sw_boiler, LV_STATE_CHECKED);
            }
            if (lbl_boiler_mode) {
                lv_label_set_text(lbl_boiler_mode, tr("Huidige modus: On/Off (OT-fout)", "Current mode: On/Off (OT error)"));
            }
            if (lbl_boiler_ot) {
                lv_label_set_text(lbl_boiler_ot, tr("Geen ketelreactie: teruggezet naar On/Off", "No boiler response: reverted to On/Off"));
            }
            return;
        }
    }

    if (lbl_boiler_mode) {
        const char * m = (toon_state.boiler_type == 0) ? "OpenTherm" : "On/Off";
        lv_label_set_text_fmt(lbl_boiler_mode, tr("Huidige modus: %s", "Current mode: %s"), m);
    }
    if (lbl_boiler_ot) {
        if (toon_state.boiler_type == 0) {
            lv_label_set_text_fmt(lbl_boiler_ot, tr("Modulatie %d%%   -   OT-link %s", "Modulation %d%%   -   OT link %s"),
                                  (int)toon_state.modulation_level,
                                  toon_state.ot_comm_error ? tr("FOUT", "ERROR") : "OK");
        } else {
            lv_label_set_text(lbl_boiler_ot, "");
        }
    }
}

static lv_obj_t * lbl_theme_val = NULL;
static lv_obj_t * lbl_light_mode_val = NULL;
static lv_obj_t * sw_light_mode = NULL;
static void settings_apply_theme(void);

static void on_home_theme_change(lv_event_t * e) {
    int on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    settings.home_theme = on ? 1 : 0;
    if (lbl_theme_val)
        lv_label_set_text(lbl_theme_val, on ? tr("Stock", "Stock")
                                            : tr("freetoon", "freetoon"));
    if (on) {
        settings.home_light_mode = 1;
        if (lbl_light_mode_val)
            lv_label_set_text(lbl_light_mode_val, tr("Aan", "On"));
        if (sw_light_mode)
            lv_obj_add_state(sw_light_mode, LV_STATE_CHECKED);
        settings_apply_theme();
        ui_refresh_theme();
        scr_light_mode = -1;
    }
    settings_save();
    ui_apply_home_theme();   /* live swap — visible next time home is shown */
}

static void settings_apply_theme(void) {
    if (scr_root) {
        lv_obj_set_style_bg_color(scr_root, lv_color_hex(THEME_BG), 0);
        uint32_t cnt = lv_obj_get_child_cnt(scr_root);
        for (uint32_t i = 0; i < cnt; i++) {
            lv_obj_t * ch = lv_obj_get_child(scr_root, i);
            if (lv_obj_check_type(ch, &lv_btn_class)) {
                lv_obj_set_style_bg_color(ch, lv_color_hex(THEME_BTN_BG), 0);
                if (lv_obj_get_child_cnt(ch) > 0)
                    lv_obj_set_style_text_color(lv_obj_get_child(ch, 0), lv_color_hex(THEME_TEXT_HI), 0);
            } else if (lv_obj_check_type(ch, &lv_label_class)) {
                lv_obj_set_style_text_color(ch, lv_color_hex(THEME_TEXT_HI), 0);
            }
        }
    }
    if (scr_tiles_cont) {
        uint32_t n = lv_obj_get_child_cnt(scr_tiles_cont);
        for (uint32_t i = 0; i < n; i++) {
            lv_obj_t * t = lv_obj_get_child(scr_tiles_cont, i);
            if (!t) continue;
            lv_obj_set_style_bg_color(t, lv_color_hex(THEME_CARD_BG), 0);
            lv_obj_set_style_bg_color(t, lv_color_hex(THEME_BTN_BG), LV_STATE_PRESSED);
            uint32_t tc = lv_obj_get_child_cnt(t);
            for (uint32_t j = 0; j < tc; j++) {
                lv_obj_t * c = lv_obj_get_child(t, j);
                if (lv_obj_check_type(c, &lv_img_class)) {
                    lv_obj_set_style_img_recolor(c, lv_color_hex(settings.home_light_mode ? 0x2563eb : 0x9fc4e6), 0);
                } else if (lv_obj_check_type(c, &lv_label_class)) {
                    const lv_font_t * f = lv_obj_get_style_text_font(c, 0);
                    if (f == SF(14)) {
                        lv_obj_set_style_text_color(c, lv_color_hex(THEME_TEXT_DIM), 0);
                    } else if (f == SF(28) || f == SF(22)) {
                        if (lv_obj_get_y(c) < 20 && lv_obj_get_child_cnt(t) == 3 && j == 0) {
                            lv_obj_set_style_text_color(c, lv_color_hex(settings.home_light_mode ? 0x2563eb : 0x9fc4e6), 0);
                        } else {
                            lv_obj_set_style_text_color(c, lv_color_hex(THEME_TEXT_HI), 0);
                        }
                    }
                }
            }
        }
    }
    if (cur_modal) {
        lv_obj_t * panel = lv_obj_get_child(cur_modal, 0);
        if (panel) {
            lv_obj_set_style_bg_color(panel, lv_color_hex(settings.home_light_mode ? 0xffffff : 0x16243a), 0);
            uint32_t pc = lv_obj_get_child_cnt(panel);
            for (uint32_t pci = 0; pci < pc; pci++) {
                lv_obj_t * ch = lv_obj_get_child(panel, pci);
                if (pci == 0) {
                    /* Scrollable body */
                    uint32_t bc = lv_obj_get_child_cnt(ch);
                    for (uint32_t bi = 0; bi < bc; bi++) {
                        lv_obj_t * row = lv_obj_get_child(ch, bi);
                        if (row && lv_obj_get_width(row) > 400) {
                            lv_obj_set_style_bg_color(row, lv_color_hex(THEME_ROW_BG), 0);
                            uint32_t rc = lv_obj_get_child_cnt(row);
                            if (rc > 0) lv_obj_set_style_text_color(lv_obj_get_child(row, 0), lv_color_hex(THEME_TEXT_HI), 0);
                            if (rc > 1) {
                                lv_obj_t * r1 = lv_obj_get_child(row, 1);
                                if (lv_obj_check_type(r1, &lv_label_class))
                                    lv_obj_set_style_text_color(r1, lv_color_hex(THEME_TEXT_DIM), 0);
                            }
                        }
                    }
                } else if (pci == 1) {
                    /* Header bar */
                    lv_obj_set_style_bg_color(ch, lv_color_hex(settings.home_light_mode ? 0xffffff : 0x16243a), 0);
                    uint32_t hc = lv_obj_get_child_cnt(ch);
                    if (hc > 0) lv_obj_set_style_text_color(lv_obj_get_child(ch, 0), lv_color_hex(THEME_TEXT_HI), 0);
                    if (hc > 1) {
                        lv_obj_t * xbtn = lv_obj_get_child(ch, 1);
                        lv_obj_set_style_bg_color(xbtn, lv_color_hex(THEME_BTN_BG), 0);
                        if (lv_obj_get_child_cnt(xbtn) > 0)
                            lv_obj_set_style_text_color(lv_obj_get_child(xbtn, 0), lv_color_hex(THEME_TEXT_HI), 0);
                    }
                }
            }
        }
    }
}

static void on_home_light_mode_change(lv_event_t * e) {
    int on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    settings.home_light_mode = on ? 1 : 0;
    if (lbl_light_mode_val)
        lv_label_set_text(lbl_light_mode_val, on ? tr("Aan", "On")
                                                 : tr("Uit", "Off"));
    settings_save();
    settings_apply_theme();
    ui_refresh_theme();
    scr_light_mode = -1;
}

static lv_obj_t * lbl_vnc_val = NULL;
static void on_vnc_change(lv_event_t * e) {
    settings.vnc_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    if (lbl_vnc_val)
        lv_label_set_text(lbl_vnc_val, settings.vnc_enabled ? tr("Aan", "On") : tr("Uit", "Off"));
    settings_save();
    vnc_apply_state(settings.vnc_enabled);
}

/* ============================ category modals ============================ */

static void on_clockstudio_open(lv_event_t * e) { (void)e; cs_open_settings(CS_HOME); }

static void open_display_modal(lv_event_t * e) {
    (void)e;
    /* wide, with a free strip right of the rows: a long list of sliders */
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Scherm", "Display"), 560);
    /* Six rows don't fit a fixed panel on a 600px screen — let it scroll. */
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;
    lv_obj_t * r;

    r = panel_row(p, y, tr("Automatisch dimmen bij inactiviteit", "Auto-dim when idle"), NULL);
    sw_enable = row_switch(r, settings.auto_dim_enabled, on_enable_change);
    y += 82;

    r = panel_row(p, y, tr("Wachttijd inactief", "Idle timeout"), &lbl_timeout_val);
    lv_label_set_text_fmt(lbl_timeout_val, "%d s", settings.auto_dim_seconds);
    sl_timeout = row_slider(r, 5, 300, settings.auto_dim_seconds, on_timeout_change);
    y += 82;

    r = panel_row(p, y, tr("Terug naar start bij inactiviteit", "Return to home when idle"), NULL);
    sw_home_enable = row_switch(r, settings.auto_home_enabled, on_home_enable_change);
    y += 82;

    r = panel_row(p, y, tr("Wachttijd terug naar start", "Return-home timeout"), &lbl_home_timeout_val);
    lv_label_set_text_fmt(lbl_home_timeout_val, "%d s", settings.auto_home_seconds);
    sl_home_timeout = row_slider(r, 5, 600, settings.auto_home_seconds, on_home_timeout_change);
    y += 82;

    r = panel_row(p, y, tr("Helderheid actief", "Active brightness"), &lbl_act_val);
    lv_label_set_text_fmt(lbl_act_val, "%d", settings.active_brightness);
    sl_act = row_slider(r, 100, 1000, settings.active_brightness, on_act_change);
    y += 82;

    r = panel_row(p, y, tr("Helderheid gedimd", "Dim brightness"), &lbl_dim_val);
    lv_label_set_text_fmt(lbl_dim_val, "%d", settings.dim_brightness);
    sl_dim = row_slider(r, 0, 400, settings.dim_brightness, on_dim_change);
    y += 82;

    /* Screen off on sleep / away presets (pure black + backlight 0) */
    r = panel_row(p, y, tr("Dim scherm uit bij Slapen en Weg", "Dim screen off on Sleep and Away"), NULL);
    row_switch(r, settings.dim_sleep_away_black, on_dim_sleep_away_black_change);
    y += 82;
    /* never the dim screen: dimming always switches the screen off */
    r = panel_row(p, y, tr("Dim scherm altijd uit", "Dim screen always off"), NULL);
    row_switch(r, settings.dim_home_black, on_dim_home_black_change);
    y += 82;

    /* Clock + indoor/outdoor temperature on the dim screen: thin (original
     * Montserrat Regular) instead of Bold, same size. */
    r = panel_row(p, y, tr("Dunne letters op dimscherm (klok en temperatuur)",
                           "Thin font on dim screen (clock and temperature)"), NULL);
    row_switch(r, settings.dim_thin_font, on_dim_thin_font_change);
    y += 82;

    /* Off: the colon and the decimal point stay in the middle (nothing
     * shifts when a digit changes); on: the digits are centred. */
    r = panel_row(p, y, tr("Klok en temperatuur op dimscherm in het midden",
                           "Dim screen clock and temperature centred"), NULL);
    row_switch(r, settings.dim_center_width, on_dim_center_change);
    y += 82;

    /* Forecast on the dim screen: also the night (minimum) temperature. */
    r = panel_row(p, y, tr("Ook nachttemperatuur in voorspelling op dimscherm",
                           "Also night temperature in dim screen forecast"), NULL);
    row_switch(r, settings.dim_fc_min, on_dim_fc_min_change);
    y += 82;

    /* Energie tile: the NILM step label ("~120 W AAN") after a power jump. */
    r = panel_row(p, y, tr("Energie-tegel: sprong in verbruik tonen (~120 W AAN)",
                           "Energy tile: show power jumps (~120 W ON)"), NULL);
    row_switch(r, settings.energy_nilm_label, on_energy_nilm_change);
    y += 82;

    /* Klok Studio (#55): clock faces for the home tile and the dim screen */
    r = panel_row(p, y, tr("Klok Studio (wijzerplaten)", "Clock Studio (clock faces)"), NULL);
    {
        lv_obj_t * b = lv_btn_create(r);
        lv_obj_set_size(b, SX(150), SY(44));
        lv_obj_align(b, LV_ALIGN_RIGHT_MID, SX(-4), 0);
        lv_obj_add_event_cb(b, on_clockstudio_open, LV_EVENT_CLICKED, NULL);
        lv_obj_t * bl = lv_label_create(b);
        lv_label_set_text(bl, tr("Instellen", "Configure"));
        lv_obj_center(bl);
    }
    y += 82;

#ifndef TOON1
    /* Auto-brightness — follow the LTR-303 ambient sensor (Toon 2). When on, the
       active backlight tracks the room between the dim and active values above. */
    r = panel_row(p, y, tr("Auto-helderheid (lichtsensor)", "Auto-brightness (light sensor)"), NULL);
    row_switch(r, settings.auto_brightness, on_auto_brightness_change);
    y += 82;
#endif

    /* Usage bars flanking the dim clock: energy now (W) + gas day (m³) + energy day (kWh) */
    r = panel_row(p, y, tr("Verbruiksbalken op dimscherm (3 balken)", "Usage bars on dim screen (3 bars)"), NULL);
    sw_dim_bars = row_switch(r, settings.show_dim_bars, on_dim_bars_change);
    y += 82;

    r = panel_row(p, y, tr("Balken omwisselen (stroom links / gas rechts)", "Bars: swap (power left / gas right)"), NULL);
    row_switch(r, settings.dim_bars_swap, on_dim_bars_swap_change);
    y += 82;

    /* Electricity day total full-scale slider (default 15 kWh) */
    r = panel_row(p, y, tr("Schaal stroom dagtotaal", "Electricity day total scale"), &lbl_dim_elec_scale_val);
    lv_label_set_text_fmt(lbl_dim_elec_scale_val, "%d kWh",
                          settings.dim_elec_max_kwh > 0 ? settings.dim_elec_max_kwh : 15);
    row_slider(r, 5, 50, settings.dim_elec_max_kwh > 0 ? settings.dim_elec_max_kwh : 15, on_dim_elec_scale_change);
    y += 82;

    /* Bars orientation: horizontal vs vertical segmented (classic Toon style) */
    r = panel_row(p, y, tr("Balken: verticaal (klassieke Toon-stijl)", "Bars: vertical (classic Toon style)"), NULL);
    row_switch(r, settings.dim_bars_vertical, on_dim_bars_vertical_change);
    y += 82;

    /* Home theme — classic Toon (stock) light tile-carousel vs freetoon dark
       dashboard. Takes effect on the next return-to-home / restart. */
    r = panel_row(p, y, tr("Thema startscherm (klassieke Toon-look)",
                           "Home screen theme (classic Toon look)"), &lbl_theme_val);
    lv_label_set_text(lbl_theme_val, settings.home_theme == 1
                      ? tr("Stock", "Stock") : tr("freetoon", "freetoon"));
    row_switch(r, settings.home_theme == 1, on_home_theme_change);
    y += 82;

    /* Light theme — applies to all screens */
    r = panel_row(p, y, tr("Licht thema (alle schermen)",
                           "Light theme (all screens)"), &lbl_light_mode_val);
    lv_label_set_text(lbl_light_mode_val, settings.home_light_mode == 1
                      ? tr("Aan", "On") : tr("Uit", "Off"));
    sw_light_mode = row_switch(r, settings.home_light_mode == 1, on_home_light_mode_change);
    y += 82;

    /* VNC remote control (x11vnc server on port 5900) */
    r = panel_row(p, y, tr("VNC schermovername (poort 5900)",
                           "VNC remote control (port 5900)"), &lbl_vnc_val);
    lv_label_set_text(lbl_vnc_val, settings.vnc_enabled ? tr("Aan", "On") : tr("Uit", "Off"));
    row_switch(r, settings.vnc_enabled, on_vnc_change);
    y += 82;
}

/* Radar mode dropdown: the event's user data is the setting it changes. The
 * radar views read the setting every second, so no rebuild is needed. */
static void on_radar_mode(lv_event_t * e) {
    int * mode = lv_event_get_user_data(e);
    *mode = (int)lv_dropdown_get_selected(lv_event_get_target(e));
    settings_save();
}
static void radar_mode_dd(lv_obj_t * row, int * mode) {
    lv_obj_t * dd = lv_dropdown_create(row);
    lv_dropdown_set_options(dd, tr("Stilstaand\nBewegend\nBewegend bij regen",
                                   "Still\nAnimated\nAnimated when rain is expected"));
    lv_dropdown_set_selected(dd, (uint16_t)(*mode >= 0 && *mode <= 2 ? *mode : 0));
    lv_obj_set_width(dd, SX(300));
    lv_obj_align(dd, LV_ALIGN_RIGHT_MID, SX(-12), 0);
    lv_obj_add_event_cb(dd, on_radar_mode, LV_EVENT_VALUE_CHANGED, mode);
}

static void open_weather_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Weer", "Weather"), 580);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;

    lv_obj_t * r = panel_row(p, y, tr("Weer tonen op dimscherm", "Show weather on dim screen"), NULL);
    sw_dim_wx = row_switch(r, settings.show_dim_weather, on_dim_wx_change);
    y += 82;

    r = panel_row(p, y, tr("5-daagse verwachting (i.p.v. per 3 uur)", "5-day forecast (instead of 3-hourly)"), NULL);
    sw_forecast_mode = row_switch(r, settings.forecast_mode == FORECAST_DAILY, on_forecast_mode_change);
    y += 82;

    r = panel_row(p, y, tr("Gevoelstemperatuur tonen", "Show feel temperature"), NULL);
    sw_weather_feel = row_switch(r, settings.weather_use_feel, on_weather_feel_change);
    y += 82;

    r = panel_row(p, y, tr("Plaats op dimscherm", "Place on dim screen"), NULL);
    sw_dim_place = row_switch(r, settings.show_dim_place, on_dim_place_change);
    y += 82;

    /* Radar tile / dim block (radar_view.c): still, animated, or animated
     * only when rain is expected. The tile and the block are placed with
     * Indeling / Dim indeling ("Radar"). */
    r = panel_row(p, y, tr("Radar-tegel", "Radar tile"), NULL);
    radar_mode_dd(r, &settings.radar_tile_mode);
    y += 82;
    r = panel_row(p, y, tr("Radar op dimscherm", "Radar on dim screen"), NULL);
    radar_mode_dd(r, &settings.radar_dim_mode);
    y += 82;

    /* City name (cosmetic) + Buienradar GeoNames id (used by the API). */
    lv_obj_t * lbl_city = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_city, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_city, SF(22), 0);
    lv_label_set_text(lbl_city, tr("Plaats:", "City:"));
    lv_obj_align(lbl_city, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    ta_wx_city = lv_textarea_create(p);
    lv_obj_set_size(ta_wx_city, SX(380), SY(44));
    lv_obj_align(ta_wx_city, LV_ALIGN_TOP_LEFT, SX(240), SY(y - 4));
    lv_textarea_set_one_line(ta_wx_city, true);
    lv_textarea_set_text(ta_wx_city, settings.weather_location);
    y += 60;

    lv_obj_t * lbl_id = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_id, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_id, SF(22), 0);
    lv_label_set_text(lbl_id, tr("Buienradar-id:", "Buienradar id:"));
    lv_obj_align(lbl_id, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    ta_wx_id = lv_textarea_create(p);
    lv_obj_set_size(ta_wx_id, SX(380), SY(44));
    lv_obj_align(ta_wx_id, LV_ALIGN_TOP_LEFT, SX(240), SY(y - 4));
    lv_textarea_set_one_line(ta_wx_id, true);
    lv_textarea_set_accepted_chars(ta_wx_id, "0123456789");
    char id_str[16]; snprintf(id_str, sizeof id_str, "%d",
                              settings.weather_location_id);
    lv_textarea_set_text(ta_wx_id, id_str);
    y += 50;

    lv_obj_t * lbl_lat = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_lat, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_lat, SF(22), 0);
    lv_label_set_text(lbl_lat, tr("Breedtegraad (Lat):", "Latitude:"));
    lv_obj_align(lbl_lat, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    ta_wx_lat = lv_textarea_create(p);
    lv_obj_set_size(ta_wx_lat, SX(380), SY(44));
    lv_obj_align(ta_wx_lat, LV_ALIGN_TOP_LEFT, SX(240), SY(y - 4));
    lv_textarea_set_one_line(ta_wx_lat, true);
    lv_textarea_set_accepted_chars(ta_wx_lat, "0123456789.-");
    lv_textarea_set_text(ta_wx_lat, settings.weather_lat);
    y += 50;

    lv_obj_t * lbl_lon = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_lon, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_lon, SF(22), 0);
    lv_label_set_text(lbl_lon, tr("Lengtegraad (Lon):", "Longitude:"));
    lv_obj_align(lbl_lon, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    ta_wx_lon = lv_textarea_create(p);
    lv_obj_set_size(ta_wx_lon, SX(380), SY(44));
    lv_obj_align(ta_wx_lon, LV_ALIGN_TOP_LEFT, SX(240), SY(y - 4));
    lv_textarea_set_one_line(ta_wx_lon, true);
    lv_textarea_set_accepted_chars(ta_wx_lon, "0123456789.-");
    lv_textarea_set_text(ta_wx_lon, settings.weather_lon);
    y += 50;

    /* Hint — where to find the id. */
    lv_obj_t * hint = lv_label_create(p);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x88aabb), 0);
    lv_obj_set_style_text_font(hint, SF(14), 0);
    lv_label_set_text(hint,
        tr("Vind de id van je plaats in de URL op buienradar.nl/weer/<plaats>/nl/<ID>\n"
           "(bijv. Medemblik = 2751073, De Bilt = 2757783). Gewone KNMI-codes\n"
           "werken niet - dit zijn GeoNames-id's.",
           "Find your city's id in the URL on buienradar.nl/weer/<city>/nl/<ID>\n"
           "(e.g. Medemblik = 2751073, De Bilt = 2757783). Plain KNMI codes\n"
           "won't work - these are GeoNames ids."));
    lv_obj_align(hint, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    y += 70;

    lv_obj_t * btn = lv_btn_create(p);
    lv_obj_set_size(btn, SX(200), SY(50));
    lv_obj_align(btn, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x3a6090), 0);
    lv_obj_add_event_cb(btn, on_weather_apply, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bl = lv_label_create(btn);
    lv_label_set_text(bl, tr("Toepassen", "Apply"));
    lv_obj_set_style_text_color(bl, lv_color_hex(0xffffff), 0);
    lv_obj_center(bl);

    lbl_wx_status = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_wx_status, lv_color_hex(0x9fc4e6), 0);
    lv_obj_set_style_text_font(lbl_wx_status, SF(18), 0);
    lv_label_set_text(lbl_wx_status, "");
    lv_obj_set_width(lbl_wx_status, SX(580));
    lv_label_set_long_mode(lbl_wx_status, LV_LABEL_LONG_WRAP);
    lv_obj_align(lbl_wx_status, LV_ALIGN_TOP_LEFT, SX(220), SY(y + 12));
}

static lv_obj_t * lbl_waste_status = NULL;
static lv_obj_t * ta_waste_ics = NULL, * dd_waste_prov = NULL;
static lv_obj_t * ta_waste_pc = NULL, * ta_waste_nr = NULL, * ta_waste_icsid = NULL,
                * ta_waste_street = NULL, * ta_waste_city = NULL;

/* Provider list from the ToonSoftwareCollective plugin_index.json (the same
   dropdown the stock app shows). Fetched on modal open. */
#define WASTE_MAX_PROV 80
static char g_prov_ids[WASTE_MAX_PROV][8];
static int  g_prov_count = 0;
static char g_prov_opts[6144];

static void waste_load_providers(void) {
    extern int http_fetch(const char *, char *, size_t);
    g_prov_count = 0; g_prov_opts[0] = 0;
    static char body[24576];
    if (http_fetch("https://raw.githubusercontent.com/ToonSoftwareCollective/"
                   "wastecollection_plugins/main/plugin_index.json", body, sizeof body) != 0)
        return;
    const char * p = body;
    while (g_prov_count < WASTE_MAX_PROV) {
        const char * fn = strstr(p, "\"friendlyName\"");
        if (!fn) break;
        const char * colon = strchr(fn, ':');
        const char * q1 = colon ? strchr(colon, '"') : NULL;   /* opening quote of value */
        const char * q2 = q1 ? strchr(q1 + 1, '"') : NULL;     /* closing quote of value */
        if (!q1 || !q2) break;
        char name[64]; int nl = (int)(q2 - q1 - 1); if (nl > 63) nl = 63;
        memcpy(name, q1 + 1, nl); name[nl] = 0;
        const char * pr = strstr(q2, "\"provider\"");
        const char * v1 = pr ? strchr(pr + 10, '"') : NULL;
        const char * v2 = v1 ? strchr(v1 + 1, '"') : NULL;
        if (!v1 || !v2) break;
        int il = (int)(v2 - v1 - 1); if (il > 7) il = 7;
        memcpy(g_prov_ids[g_prov_count], v1 + 1, il); g_prov_ids[g_prov_count][il] = 0;
        if (g_prov_count) strncat(g_prov_opts, "\n", sizeof g_prov_opts - strlen(g_prov_opts) - 1);
        strncat(g_prov_opts, name, sizeof g_prov_opts - strlen(g_prov_opts) - 1);
        g_prov_count++;
        p = v2 + 1;
    }
}

static void waste_set_field_upper(char * dst, size_t dsz, const char * src) {
    size_t o = 0;
    for (const char * q = src; *q && o + 1 < dsz; q++) {
        unsigned char c = (unsigned char)*q;
        if (c == ' ') continue;
        if (c >= 'a' && c <= 'z') c -= 32;
        dst[o++] = (char)c;
    }
    dst[o] = 0;
}

static void on_waste_apply(lv_event_t * e) {
    (void)e;
    if (dd_waste_prov && g_prov_count) {
        int idx = lv_dropdown_get_selected(dd_waste_prov);
        if (idx >= 0 && idx < g_prov_count)
            snprintf(settings.waste_plugin, sizeof settings.waste_plugin, "%s", g_prov_ids[idx]);
    }
    if (ta_waste_pc)    waste_set_field_upper(settings.waste_postcode, sizeof settings.waste_postcode,
                                              lv_textarea_get_text(ta_waste_pc));
    if (ta_waste_nr)    snprintf(settings.waste_housenr, sizeof settings.waste_housenr, "%s", lv_textarea_get_text(ta_waste_nr));
    if (ta_waste_icsid) snprintf(settings.waste_icsid,   sizeof settings.waste_icsid,   "%s", lv_textarea_get_text(ta_waste_icsid));
    if (ta_waste_street)snprintf(settings.waste_street,  sizeof settings.waste_street,  "%s", lv_textarea_get_text(ta_waste_street));
    if (ta_waste_city)  snprintf(settings.waste_city,    sizeof settings.waste_city,    "%s", lv_textarea_get_text(ta_waste_city));
    if (ta_waste_ics)   snprintf(settings.waste_ics_url, sizeof settings.waste_ics_url, "%s", lv_textarea_get_text(ta_waste_ics));
    settings_save();
    waste_ensure_started();       /* start or wake the background fetcher so
                                     the "refreshes within a few seconds" status
                                     below is actually true (else up to 4h, or
                                     never when it wasn't running at boot). */
    if (lbl_waste_status)
        lv_label_set_text(lbl_waste_status,
            tr("Opgeslagen - de kalender ververst binnen enkele seconden.",
               "Saved - the calendar refreshes within a few seconds."));
}

/* small labelled one-line text field; returns the textarea */
static lv_obj_t * waste_field(lv_obj_t * p, int x, int y, int w, const char * lbl, const char * val) {
    lv_obj_t * l = lv_label_create(p);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_label_set_text(l, lbl);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    lv_obj_t * ta = lv_textarea_create(p);
    lv_obj_set_size(ta, SX(w), SY(44));
    lv_obj_align(ta, LV_ALIGN_TOP_LEFT, SX(x), SY(y + 26));
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_text(ta, val ? val : "");
    return ta;
}

/* ---- WiFi QR tile (tile_wifiqr.c): which network the QR code holds ---- */
static lv_obj_t * wq_ta_ssid, * wq_ta_pass, * wq_lbl_cur, * wq_dd_sec;
/* "Kies netwerk": a scan through wifi.h (today hcb_netcon, as the WiFi
 * screen does), the networks in range as buttons; a pick fills in the name
 * and the security. The Toon's radio is 2.4 GHz only. */
#define WQ_NET_MAX 32
static struct { char ssid[48]; int quality; int sec; } wq_net[WQ_NET_MAX];
static int wq_net_n, wq_scan_secs;
static lv_obj_t * wq_scan_list, * wq_scan_lbl;
static void on_wq_pick(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= wq_net_n) return;
    if (wq_ta_ssid) lv_textarea_set_text(wq_ta_ssid, wq_net[i].ssid);
    settings.wifiqr_sec = wq_net[i].sec;
    if (wq_dd_sec) lv_dropdown_set_selected(wq_dd_sec, (uint16_t)wq_net[i].sec);
    wq_scan_list = wq_scan_lbl = NULL;
    modal_close(e);                                   /* back to the WiFi QR dialog */
}
static void wq_scan_tick(void) {
    if (!wq_scan_list) return;
    static wifi_ap_t aps[WIFI_MAX_AP];
    int nap = 0;
    if (wifi_poll(NULL, aps, WIFI_MAX_AP, &nap) == WIFI_EV_SCAN) {
        wq_net_n = 0;
        for (int k = 0; k < nap && wq_net_n < WQ_NET_MAX; k++) {
            const wifi_ap_t * ap = &aps[k];
            int dup = -1;
            for (int m = 0; m < wq_net_n; m++) if (!strcmp(wq_net[m].ssid, ap->ssid)) dup = m;
            if (dup >= 0) { if (ap->quality > wq_net[dup].quality) wq_net[dup].quality = ap->quality; }
            else {
                snprintf(wq_net[wq_net_n].ssid, sizeof wq_net[0].ssid, "%s", ap->ssid);
                wq_net[wq_net_n].quality = ap->quality;
                wq_net[wq_net_n].sec = !strcmp(ap->auth, "OPEN") ? 2 : strstr(ap->auth, "WEP") ? 1 : 0;
                wq_net_n++;
            }
        }
        for (int i = 0; i < wq_net_n; i++)                 /* strongest first */
            for (int j = i + 1; j < wq_net_n; j++)
                if (wq_net[j].quality > wq_net[i].quality) {
                    __typeof__(wq_net[0]) t = wq_net[i]; wq_net[i] = wq_net[j]; wq_net[j] = t;
                }
        lv_obj_clean(wq_scan_list);
        lv_label_set_text_fmt(wq_scan_lbl, tr("%d netwerk(en) in de buurt - kies je gastnetwerk:", "%d network(s) nearby - pick your guest network:"), wq_net_n);
        for (int i = 0; i < wq_net_n; i++) {
            char nm[64];
            snprintf(nm, sizeof nm, "%.47s", wq_net[i].ssid);
            hy_fold_text(nm);
            lv_obj_t * b = lv_btn_create(wq_scan_list);
            lv_obj_set_size(b, LV_PCT(100), SY(52));
            lv_obj_set_style_bg_color(b, lv_color_hex(THEME_ROW_BG), 0);
            lv_obj_add_event_cb(b, on_wq_pick, LV_EVENT_CLICKED, (void *)(intptr_t)i);
            lv_obj_t * l = lv_label_create(b);
            lv_label_set_text_fmt(l, "%s   %s%d%%", nm, wq_net[i].sec == 2 ? "" : LV_SYMBOL_KEYBOARD " ", wq_net[i].quality);
            lv_obj_set_style_text_font(l, SF(20), 0);
            lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
        }
        return;
    }
    if (++wq_scan_secs > 25 && wq_scan_lbl)
        lv_label_set_text(wq_scan_lbl, tr("Geen antwoord van de netwerkbeheerder van de Toon. Typ de naam in.",
                                          "No answer from the Toon's network manager. Type the name."));
}
static void on_wq_scan(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Kies je gastnetwerk", "Pick your guest network"), 560);
    wq_scan_lbl = lv_label_create(p);
    lv_obj_set_style_text_font(wq_scan_lbl, SF(18), 0);
    lv_obj_set_style_text_color(wq_scan_lbl, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_width(wq_scan_lbl, SX(800));
    lv_label_set_long_mode(wq_scan_lbl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(wq_scan_lbl, tr("Zoeken naar netwerken... (WiFi van de Toon hapert even)", "Searching for networks... (the Toon's WiFi pauses briefly)"));
    lv_obj_align(wq_scan_lbl, LV_ALIGN_TOP_LEFT, SX(8), SY(70));
    wq_scan_list = lv_obj_create(p);
    lv_obj_set_size(wq_scan_list, SX(800), SY(380));
    lv_obj_align(wq_scan_list, LV_ALIGN_TOP_LEFT, SX(4), SY(110));
    lv_obj_set_style_bg_opa(wq_scan_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(wq_scan_list, 0, 0);
    lv_obj_set_style_pad_all(wq_scan_list, 4, 0);
    lv_obj_set_style_pad_row(wq_scan_list, 6, 0);
    lv_obj_set_flex_flow(wq_scan_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(wq_scan_list, LV_DIR_VER);
    wq_scan_secs = 0;
    wifi_poll(NULL, NULL, 0, NULL);   /* drop an answer still waiting */
    wifi_request_scan();
    modal_tick_fn = wq_scan_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 1000, NULL);
}
static void wq_show_current(void) {
    if (!wq_lbl_cur) return;
    char qr[300], ssid[96];
    if (wifiqr_payload(qr, sizeof qr, ssid, sizeof ssid, NULL, 0)) {
        hy_fold_text(ssid);
        lv_label_set_text_fmt(wq_lbl_cur, "%s %s", tr("De QR-code geeft nu toegang tot:", "The QR code now joins:"), ssid);
    } else
        lv_label_set_text(wq_lbl_cur, tr("Nog geen netwerk: vul hieronder je gastnetwerk in.", "No network yet: enter your guest network below."));
}
/* The guest-network controls: greyed out and inert while the QR code holds
 * the Toon's own network (their values are kept for when it is switched off). */
#define WQ_GUEST_MAX 10
static lv_obj_t * wq_guest[WQ_GUEST_MAX];
static unsigned char wq_guest_dim[WQ_GUEST_MAX];   /* 0: inside a dimmed row (opacity reaches children) */
static int wq_nguest;
static void wq_guest_add2(lv_obj_t * o, int dim) {
    if (o && wq_nguest < WQ_GUEST_MAX) { wq_guest_dim[wq_nguest] = (unsigned char)dim; wq_guest[wq_nguest++] = o; }
}
static void wq_guest_add(lv_obj_t * o) { wq_guest_add2(o, 1); }
static void wq_apply_mode(void) {
    int off = settings.wifiqr_mode == 0;
    for (int i = 0; i < wq_nguest; i++) {
        if (lv_obj_check_type(wq_guest[i], &lv_textarea_class)) {
            /* not "disabled": that style hides the text and the stored guest
             * network looked erased; just untappable, dimmed */
            if (off) lv_obj_clear_flag(wq_guest[i], LV_OBJ_FLAG_CLICKABLE);
            else lv_obj_add_flag(wq_guest[i], LV_OBJ_FLAG_CLICKABLE);
        } else if (off) lv_obj_add_state(wq_guest[i], LV_STATE_DISABLED);
        else lv_obj_clear_state(wq_guest[i], LV_STATE_DISABLED);
        if (wq_guest_dim[i]) lv_obj_set_style_opa(wq_guest[i], off ? LV_OPA_40 : LV_OPA_COVER, 0);
    }
}
static void on_wq_mode(lv_event_t * e) {
    settings.wifiqr_mode = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 0 : 1;
    settings_save();
    wq_show_current();
    wq_apply_mode();
}
static void on_wq_sec(lv_event_t * e) {
    settings.wifiqr_sec = (int)lv_dropdown_get_selected(lv_event_get_target(e));
    settings_save();
}
static void on_wq_hidden(lv_event_t * e) {
    settings.wifiqr_hidden = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
static void on_wq_save(lv_event_t * e) {
    snprintf(settings.wifiqr_ssid, sizeof settings.wifiqr_ssid, "%.63s", lv_textarea_get_text(wq_ta_ssid));
    snprintf(settings.wifiqr_pass, sizeof settings.wifiqr_pass, "%.63s", lv_textarea_get_text(wq_ta_pass));
    settings_save();                    /* the switch alone decides which network the QR code holds */
    wq_ta_ssid = wq_ta_pass = wq_lbl_cur = wq_dd_sec = NULL;
    wq_nguest = 0;
    modal_close(e);
}
void screen_settings_open_wifiqr_modal(void) {
    lv_obj_t * p = modal_open(tr("WiFi QR-code", "WiFi QR code"), 640);
    wq_nguest = 0;
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    int y = 70;
    lv_obj_t * r = panel_row(p, y, tr("Netwerk van de Toon zelf", "The Toon's own network"), NULL);
    row_switch(r, settings.wifiqr_mode == 0, on_wq_mode);
    y += 82;
    wq_lbl_cur = lv_label_create(p);
    lv_obj_set_style_text_font(wq_lbl_cur, SF(16), 0);
    lv_obj_set_style_text_color(wq_lbl_cur, lv_color_hex(0xffcc44), 0);
    lv_obj_set_width(wq_lbl_cur, SX(800));
    lv_label_set_long_mode(wq_lbl_cur, LV_LABEL_LONG_DOT);
    lv_obj_align(wq_lbl_cur, LV_ALIGN_TOP_LEFT, SX(8), SY(y));
    wq_show_current();
    y += 34;
    wq_ta_ssid = waste_field(p, 8, y, 390, tr("Gastnetwerk: naam (SSID)", "Guest network: name (SSID)"), settings.wifiqr_ssid);
    wq_ta_pass = waste_field(p, 418, y, 390, tr("Wachtwoord", "Password"), settings.wifiqr_pass);
    lv_textarea_set_password_bullet(wq_ta_pass, "*");      /* shown as ***** (the fonts have no bullet) */
    lv_textarea_set_password_mode(wq_ta_pass, true);
    lv_obj_set_width(wq_ta_ssid, SX(250));
    lv_obj_t * pick = lv_btn_create(p);
    lv_obj_set_size(pick, SX(132), SY(44));
    lv_obj_align(pick, LV_ALIGN_TOP_LEFT, SX(266), SY(y + 26));
    lv_obj_set_style_bg_color(pick, lv_color_hex(0x2e4e6e), 0);
    lv_obj_add_event_cb(pick, on_wq_scan, LV_EVENT_CLICKED, NULL);
    lv_obj_t * pl = lv_label_create(pick);
    lv_label_set_text_fmt(pl, LV_SYMBOL_WIFI " %s", tr("Kies", "Pick"));
    lv_obj_center(pl);
    /* the field labels are created just before their textareas */
    wq_guest_add(lv_obj_get_child(p, (int32_t)lv_obj_get_index(wq_ta_ssid) - 1));
    wq_guest_add(lv_obj_get_child(p, (int32_t)lv_obj_get_index(wq_ta_pass) - 1));
    wq_guest_add(wq_ta_ssid);
    wq_guest_add(wq_ta_pass);
    wq_guest_add(pick);
    y += 86;
    r = panel_row(p, y, tr("Beveiliging", "Security"), NULL);
    wq_guest_add(r);
    lv_obj_t * dd = lv_dropdown_create(r);
    wq_dd_sec = dd;
    lv_dropdown_set_options(dd, tr("WPA / WPA2 / WPA3\nWEP\nGeen (open)", "WPA / WPA2 / WPA3\nWEP\nNone (open)"));
    lv_dropdown_set_selected(dd, (uint16_t)(settings.wifiqr_sec >= 0 && settings.wifiqr_sec <= 2 ? settings.wifiqr_sec : 0));
    lv_obj_set_width(dd, SX(330));
    lv_obj_align(dd, LV_ALIGN_RIGHT_MID, SX(-12), 0);
    lv_obj_add_event_cb(dd, on_wq_sec, LV_EVENT_VALUE_CHANGED, NULL);
    y += 82;
    r = panel_row(p, y, tr("Verborgen netwerk", "Hidden network"), NULL);
    lv_obj_t * hsw = row_switch(r, settings.wifiqr_hidden, on_wq_hidden);
    wq_guest_add(r);
    wq_guest_add2(hsw, 0);
    wq_guest_add2(dd, 0);
    y += 82;
    lv_obj_t * hint = lv_label_create(p);
    lv_obj_set_style_text_font(hint, SF(16), 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_width(hint, SX(560));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_label_set_text(hint, tr("Voor een gastnetwerk: zet 'Netwerk van de Toon zelf' uit, kies of typ het netwerk en sla op. Tonen: 'WiFi QR-code' op een Integratie-tegel, of de tegel 'WiFi QR'.",
                               "For a guest network: switch 'The Toon's own network' off, pick or type the network and save. Show it with 'WiFi QR code' on an Integration tile, or the 'WiFi QR' tile."));
    lv_obj_align(hint, LV_ALIGN_TOP_LEFT, SX(8), SY(y));
    lv_obj_t * sv = lv_btn_create(p);
    lv_obj_set_size(sv, SX(200), SY(52));
    lv_obj_align(sv, LV_ALIGN_TOP_RIGHT, SX(-8), SY(y));
    lv_obj_set_style_bg_color(sv, lv_color_hex(0x2e6e3a), 0);
    lv_obj_add_event_cb(sv, on_wq_save, LV_EVENT_CLICKED, NULL);
    lv_obj_t * sl = lv_label_create(sv);
    lv_label_set_text(sl, tr("Opslaan", "Save"));
    wq_apply_mode();
    lv_obj_center(sl);
}

static void open_waste_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Afval", "Waste"), 720);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;
    lv_obj_t * r;

    r = panel_row(p, y, tr("Afval tonen op dimscherm", "Show waste on dim screen"), NULL);
    sw_dim_waste = row_switch(r, settings.show_dim_waste, on_dim_waste_change);
    y += 82;

    r = panel_row(p, y, tr("Afval-waarschuwingsvenster", "Waste alert window"), &lbl_waste_lead);
    if      (settings.dim_waste_lead_days == 0) lv_label_set_text(lbl_waste_lead, tr("uit", "off"));
    else if (settings.dim_waste_lead_days == 1) lv_label_set_text(lbl_waste_lead, tr("vanaf 1 dag vooraf", "from 1 day ahead"));
    else lv_label_set_text_fmt(lbl_waste_lead, tr("vanaf %d dagen vooraf", "from %d days ahead"), settings.dim_waste_lead_days);
    sl_waste_lead = row_slider(r, 0, 7, settings.dim_waste_lead_days, on_waste_lead_change);
    y += 90;

    r = panel_row(p, y, tr("Afval-waarschuwingstijd", "Waste alert time"), &lbl_waste_hour);
    lv_label_set_text_fmt(lbl_waste_hour, "%02d:00", settings.dim_waste_hour);
    sl_waste_hour = row_slider(r, 0, 23, settings.dim_waste_hour, on_waste_hour_change);
    y += 90;

    /* Provider dropdown — the ToonSoftwareCollective plugin list (same as the
       stock Afvalkalender app). Fetched live; the wastefetch helper then runs
       the chosen provider's script. */
    lv_obj_t * lp = lv_label_create(p);
    lv_obj_set_style_text_color(lp, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lp, SF(22), 0);
    lv_label_set_text(lp, tr("Afvalverwerker (provider):", "Waste collector (provider):"));
    lv_obj_align(lp, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    waste_load_providers();
    dd_waste_prov = lv_dropdown_create(p);
    lv_obj_set_width(dd_waste_prov, SX(720));
    lv_obj_align(dd_waste_prov, LV_ALIGN_TOP_LEFT, SX(4), SY(y + 30));
    if (g_prov_count) {
        lv_dropdown_set_options(dd_waste_prov, g_prov_opts);
        if (!settings.waste_plugin[0] || strcmp(settings.waste_plugin, "0") == 0) {
            snprintf(settings.waste_plugin, sizeof settings.waste_plugin, "33");
            settings_save();
        }
        int sel = -1;
        for (int i = 0; i < g_prov_count; i++) {
            if (strcmp(g_prov_ids[i], settings.waste_plugin) == 0) { sel = i; break; }
        }
        if (sel < 0) {
            for (int i = 0; i < g_prov_count; i++) {
                if (strcmp(g_prov_ids[i], "33") == 0) {
                    sel = i;
                    snprintf(settings.waste_plugin, sizeof settings.waste_plugin, "33");
                    settings_save();
                    break;
                }
            }
        }
        if (sel >= 0) lv_dropdown_set_selected(dd_waste_prov, sel);
    } else {
        lv_dropdown_set_options(dd_waste_prov, tr("(providerlijst niet beschikbaar - controleer internet)", "(provider list unavailable - check internet)"));
    }
    y += 96;

    /* Per-provider fields — fill the ones your provider needs (postcode+nr, or a
       calendar number/ICS-id, or street+city). Hint shown per provider's info. */
    ta_waste_pc    = waste_field(p, 4,   y, 220, tr("Postcode", "Postcode"),        settings.waste_postcode);
    ta_waste_nr    = waste_field(p, 240, y, 120, tr("Huisnr", "House no."),          settings.waste_housenr);
    ta_waste_icsid = waste_field(p, 380, y, 360, tr("Kalender-/ICS-id", "Calendar/ICS id"), settings.waste_icsid);
    ta_make_numeric(ta_waste_nr); ta_make_numeric(ta_waste_icsid);
    y += 84;
    ta_waste_street = waste_field(p, 4,   y, 360, tr("Straat (opt)", "Street (opt)"),   settings.waste_street);
    ta_waste_city   = waste_field(p, 380, y, 360, tr("Plaats (opt)", "City (opt)"),   settings.waste_city);
    y += 84;
    ta_waste_ics = waste_field(p, 4, y, 736, tr("of: eigen iCal / ICS URL", "or: own iCal / ICS URL"), settings.waste_ics_url);
    y += 92;

    lv_obj_t * apply = lv_btn_create(p);
    lv_obj_set_size(apply, SX(200), SY(50));
    lv_obj_align(apply, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(apply, lv_color_hex(0x2e6e3a), 0);
    lv_obj_add_event_cb(apply, on_waste_apply, LV_EVENT_CLICKED, NULL);
    lv_obj_t * al = lv_label_create(apply); lv_label_set_text(al, tr("Opslaan", "Save")); lv_obj_center(al);

    lbl_waste_status = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_waste_status, lv_color_hex(0x88aabb), 0);
    lv_obj_set_style_text_font(lbl_waste_status, SF(14), 0);
    lv_obj_set_width(lbl_waste_status, SX(736));
    lv_label_set_long_mode(lbl_waste_status, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_waste_status, tr("Kies een provider en vul de velden die deze nodig heeft.", "Pick a provider and fill in the fields it needs."));
    lv_obj_align(lbl_waste_status, LV_ALIGN_TOP_LEFT, SX(220), SY(y + 8));
}

static void open_heating_modal(lv_event_t * e) {
    (void)e;
    int rt_hvac_row = rt_hvac_ui_active();     /* ReToon: its thermostat switch first */
    lv_obj_t * p = modal_open(tr("Verwarming", "Heating"), rt_hvac_row ? 675 : 600);
    int y = 70;
    sw_hvac = lbl_hvac_val = NULL;
    if (rt_hvac_row) {
        lv_obj_t * rh = panel_row(p, y, tr("Verwarming (ReToon)", "Heating (ReToon)"), &lbl_hvac_val);
        sw_hvac = row_switch(rh, retoon_hvac() != 0, on_hvac_switch);
        hvac_row_sync();
        y += 75;
    }

    /* indoor temp calibration */
    lv_obj_t * r = panel_row(p, y, tr("Correctie binnentemperatuur", "Indoor temp offset"), &lbl_offset_val);
    if (heat_readonly()) {
        lv_label_set_text(lbl_offset_val, heat_readonly_text());
        sl_offset = row_slider(r, -60, 60, 0, on_offset_change);
        lv_obj_add_state(sl_offset, LV_STATE_DISABLED);
    } else {
        /* Shared with the stock GUI: read from / written to happ_thermstat. */
        sl_offset = row_slider(r, -60, 60, 0, on_offset_change);
        lv_obj_add_event_cb(sl_offset, on_offset_change, LV_EVENT_RELEASED, NULL);
        offset_sync();
        boxtalk_get_temp_offset();
    }
    y += 85;

    /* pre-heating (aanwarmvervroeging) */
    lv_obj_t * r_ph = panel_row(p, y, tr("Voorverwarmen (aanwarmen)", "Pre-heating (optimal start)"), &lbl_preheat_val);
    /* row_switch also moves the value label left of the switch. */
    sw_preheat_settings = row_switch(r_ph, toon_state.preheating_enabled, on_preheat_settings_toggle);
    s_preheat_shown = -1;
    if (heat_readonly()) {
        /* The slave's own happ_thermstat doesn't drive the boiler. */
        lv_obj_add_state(sw_preheat_settings, LV_STATE_DISABLED);
        lv_label_set_text(lbl_preheat_val, heat_readonly_text());
    } else {
        preheat_row_sync();
    }
    y += 75;

    /* Verwarmingsinstallatie: Standaard / Handmatig (max flow temperature,
     * max heating rate); tap the row for the dialog. */
    lv_obj_t * r_ci = panel_row(p, y, tr("Verwarmingsinstallatie", "Heating installation"), &lbl_chinst_val);
    lv_obj_set_style_text_font(lbl_chinst_val, SF(20), 0);
    lv_obj_align(lbl_chinst_val, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    chinst_shown = -2;
    if (heat_readonly()) {
        lv_label_set_text(lbl_chinst_val, heat_readonly_text());
    } else {
        lv_obj_t * ed = lv_label_create(r_ci);
        lv_label_set_text(ed, tr("Wijzigen " LV_SYMBOL_RIGHT, "Change " LV_SYMBOL_RIGHT));
        lv_obj_set_style_text_font(ed, SF(20), 0);
        lv_obj_set_style_text_color(ed, lv_color_hex(THEME_ACCENT_BLUE), 0);
        lv_obj_align(ed, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_add_event_cb(r_ci, open_chinst_dialog, LV_EVENT_CLICKED, NULL);
        chinst_row_sync();
        thermostat_get_ch_settings();
    }
    y += 85;

    /* boiler control type */
    lv_obj_t * box = lv_obj_create(p);
    lv_obj_set_size(box, SX(800), SY(200));
    lv_obj_align(box, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(box, lv_color_hex(0x1f3050), 0);
    lv_obj_set_style_border_width(box, 0, 0);
    lv_obj_set_style_radius(box, 12, 0);
    lv_obj_set_style_pad_all(box, 14, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * hdr = lv_label_create(box);
    lv_obj_set_style_text_color(hdr, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(hdr, SF(22), 0);
    lv_label_set_text(hdr, tr("Ketelregeling", "Boiler control"));
    lv_obj_align(hdr, LV_ALIGN_TOP_LEFT, 0, 0);

    s_ot_check_countdown = -1;
    s_ot_err_display_countdown = 0;
    sw_boiler = lv_switch_create(box);
    lv_obj_set_size(sw_boiler, SX(64), SY(30));
    lv_obj_align(sw_boiler, LV_ALIGN_TOP_RIGHT, SX(-4), SY(2));
    if (toon_state.boiler_type == 0) lv_obj_clear_state(sw_boiler, LV_STATE_CHECKED);
    else                             lv_obj_add_state(sw_boiler, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw_boiler, on_boiler_switch, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t * swlbl = lv_label_create(box);
    lv_obj_set_style_text_color(swlbl, lv_color_hex(0x88aabb), 0);
    lv_obj_set_style_text_font(swlbl, SF(18), 0);
    lv_label_set_text(swlbl, tr("Uit = OpenTherm    Aan = On/Off", "Off = OpenTherm    On = On/Off"));
    lv_obj_align(swlbl, LV_ALIGN_TOP_RIGHT, SX(-4), SY(38));

    lbl_boiler_mode = lv_label_create(box);
    lv_obj_set_style_text_color(lbl_boiler_mode, lv_color_hex(0xffcc44), 0);
    lv_obj_set_style_text_font(lbl_boiler_mode, SF(22), 0);
    lv_obj_align(lbl_boiler_mode, LV_ALIGN_TOP_LEFT, 0, SY(36));

    lbl_boiler_ot = lv_label_create(box);
    lv_obj_set_style_text_color(lbl_boiler_ot, lv_color_hex(0x88aabb), 0);
    lv_obj_set_style_text_font(lbl_boiler_ot, SF(18), 0);
    lv_obj_align(lbl_boiler_ot, LV_ALIGN_TOP_LEFT, 0, SY(70));

    lv_obj_t * warn = lv_label_create(box);
    lv_obj_set_style_text_color(warn, lv_color_hex(0xcc7766), 0);
    lv_obj_set_style_text_font(warn, SF(18), 0);
    lv_label_set_long_mode(warn, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(warn, SX(772));
    lv_label_set_text(warn,
        tr("Wijzigen schrijft direct naar de ketel. Je wordt om bevestiging gevraagd.",
           "Changing this writes to the live boiler. You'll be asked to confirm."));
    lv_obj_align(warn, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    /* refresh the boiler labels live + re-query the type */
    heating_tick();
    boxtalk_get_boiler_type();
    modal_tick_fn = heating_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 1000, NULL);
}

/* ---------- Preset temperatures ---------- */
/* Each scheme state (0=Comfort..3=Away) has a stored room-setpoint inside
 * happ_thermstat — that's the temperature the schedule daemon snaps to
 * when it transitions between presets, AND what the one-tap preset
 * buttons on the home/heater screens apply. Without an editor those
 * values can only be set via the stock Toon UI (which we replaced) or
 * by hand-poking the HTTP API. */
static lv_obj_t * lbl_preset_val[4];
static int        last_preset_centi[4] = {-1,-1,-1,-1};

static void on_preset_change(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    int v = lv_slider_get_value(lv_event_get_target(e));
    /* Quantise to 0.5 °C steps so the displayed value matches the schedule
     * editor's resolution and we don't write a fresh HTTP for each pixel. */
    int snapped = ((v + 25) / 50) * 50;
    if (snapped < 500)  snapped = 500;
    if (snapped > 3000) snapped = 3000;
    if (lbl_preset_val[idx])
        lv_label_set_text_fmt(lbl_preset_val[idx], "%.1f C", snapped / 100.0f);
    if (snapped != last_preset_centi[idx]) {
        last_preset_centi[idx] = snapped;
        thermostat_set_state_value(idx, snapped);
    }
}

static void open_presets_modal(lv_event_t * e) {
    (void)e;
    /* on ReToon thermostat_set_state_value writes toon-boilerd's thermostat.json */
    lv_obj_t * p = modal_open(tr("Voorkeurstemperaturen", "Preset temperatures"), 430);
    static const char * names[4];
    names[0] = tr("Comfort", "Comfort");
    names[1] = tr("Thuis",   "Home");
    names[2] = tr("Slapen",  "Sleep");
    names[3] = tr("Weg",     "Away");
    int y = 70;
    for (int i = 0; i < 4; i++) {
        int v = boxtalk_get_state_value(i);
        if (v < 500) v = 2000;   /* fallback if happ_thermstat unreachable */
        last_preset_centi[i] = v;
        lv_obj_t * r = panel_row(p, y, names[i], &lbl_preset_val[i]);
        lv_label_set_text_fmt(lbl_preset_val[i], "%.1f C", v / 100.0f);
        lv_obj_t * s = lv_slider_create(r);
        lv_obj_set_size(s, SX(760), SY(14));
        lv_obj_align(s, LV_ALIGN_BOTTOM_MID, 0, SY(-2));
        lv_slider_set_range(s, 500, 3000);
        lv_slider_set_value(s, v, LV_ANIM_OFF);
        lv_obj_add_event_cb(s, on_preset_change, LV_EVENT_VALUE_CHANGED,
                            (void *)(intptr_t)i);
        y += 84;
    }
}

/* ====================== UI mode modal =======================
 * Lets the user flip between freetoon-lvgl and the stock Eneco qt-gui,
 * and toggle the 10-second boot picker. Switching to qt-gui requires a
 * confirmation tap because it triggers an exit-and-respawn — the user
 * sees their UI vanish immediately.
 *
 * The mode is persisted in /mnt/data/ui_choice (consumed by
 * ui_launcher.sh on the next boot); the picker toggle lives in
 * toonui.cfg via settings.boot_picker_enabled.
 *
 * ReToon (platform.h): there is no qt-gui and no boot picker; the one
 * button is "Terug naar ReToon", which hands the screen back to ReToon's
 * own UI. Stock software with the ReToon app installed: a second button
 * "Naar ReToon" starts ReToon through that app (first checking that the
 * history can go along, hist_ready_for_retoon) and shows its progress. */
#define UI_CHOICE_PATH "/mnt/data/ui_choice"

static lv_obj_t * lbl_uimode_current;
static lv_obj_t * sw_uimode_picker;
static lv_obj_t * confirm_uimode = NULL;
static lv_obj_t * b_uimode_no = NULL;
static lv_obj_t * b_uimode_yes = NULL;
static lv_obj_t * lbl_uimode_body = NULL;
static lv_obj_t * sw_uimode_dbg = NULL;
static lv_obj_t * lbl_uimode_dbg = NULL;
static lv_obj_t * lbl_uimode_no = NULL;
static lv_obj_t * lbl_uimode_title = NULL;
/* What the confirm dialog does */
enum { UIM_QTGUI, UIM_TO_RETOON, UIM_BACK_TO_RETOON };
static int g_uimode_kind = UIM_QTGUI;
static lv_timer_t * g_retoon_timer = NULL;
static int g_retoon_wait = 0;            /* status polls without an answer */

static int read_ui_choice(void) {
    FILE * f = fopen(UI_CHOICE_PATH, "r");
    if (!f) return 0;   /* default: freetoon */
    char buf[32] = {0};
    if (fgets(buf, sizeof(buf), f)) {
        char * nl = strchr(buf, '\n'); if (nl) *nl = 0;
    }
    fclose(f);
    if (strcmp(buf, "qt-gui") == 0 || strcmp(buf, "qtgui") == 0 || strcmp(buf, "stock") == 0)
        return 1;
    return 0;
}

static void write_ui_choice(int qtgui) {
    FILE * f = fopen(UI_CHOICE_PATH, "w");
    if (!f) return;
    fprintf(f, "%s\n", qtgui ? "qt-gui" : "freetoon");
    fclose(f);
}

static void on_uimode_picker(lv_event_t * e) {
    settings.boot_picker_enabled =
        lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
}

static lv_timer_t * g_retoon_ready_timer;   /* "Naar ReToon" waiting for the statistics */
static int g_retoon_ready_tries;
static void uimode_confirm_dismiss(void) {
    if (g_retoon_timer) { lv_timer_del(g_retoon_timer); g_retoon_timer = NULL; }
    if (g_retoon_ready_timer) { lv_timer_del(g_retoon_ready_timer); g_retoon_ready_timer = NULL; }
    g_retoon_ready_tries = 0;
    if (confirm_uimode) { lv_obj_del_async(confirm_uimode); confirm_uimode = NULL; }
    b_uimode_no = NULL;
    b_uimode_yes = NULL;
    lbl_uimode_body = NULL;
    sw_uimode_dbg = NULL;
    lbl_uimode_dbg = NULL;
    lbl_uimode_no = NULL;
    lbl_uimode_title = NULL;
}

/* qt-gui debug logging: a marker file on the data partition (so it survives
 * freetoon updates) whose contents are the log path ui_launcher.sh redirects
 * stock-UI output to. Present = on, absent = off. Set from the switch in the
 * "Switch to qt-gui" dialog and applied when the user confirms. */
#define QTLOG_PATH   "/mnt/data/qtlog"
#define QTLOG_TARGET "/var/log/qt"
static int  g_qtgui_debug = 0;   /* dialog switch state */
static int qtlog_enabled(void) { FILE * f = fopen(QTLOG_PATH, "r"); if (f) { fclose(f); return 1; } return 0; }
static void qtlog_apply(int on) {
    if (on) { FILE * f = fopen(QTLOG_PATH, "w"); if (f) { fprintf(f, "%s\n", QTLOG_TARGET); fclose(f); } }
    else    { remove(QTLOG_PATH); }
}
static void on_qtgui_debug_toggle(lv_event_t * e) {
    g_qtgui_debug = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
}

/* Yes-tap: flip /mnt/data/ui_choice to qt-gui, save settings, then kill
 * ourselves. ui_launcher.sh respawns toonui --bootpick, the picker shows
 * qt-gui as the new default, 10 s later (or immediately if picker is
 * off) the launcher exec's /qmf/sbin/qt-gui. */
/* The dialog's body as a message in colour; with show_close the left
 * button comes back as "Sluiten" (after an error the dialog stays). */
static void uimode_body(const char * text, uint32_t color, int show_close) {
    if (!lbl_uimode_body || !lv_obj_is_valid(lbl_uimode_body)) return;
    lv_label_set_text(lbl_uimode_body, text);
    lv_obj_set_style_text_color(lbl_uimode_body, lv_color_hex(color), 0);
    if (show_close && b_uimode_no) {
        lv_obj_clear_flag(b_uimode_no, LV_OBJ_FLAG_HIDDEN);
        if (lbl_uimode_no) lv_label_set_text(lbl_uimode_no, tr("Sluiten", "Close"));
    }
}

/* Stock -> ReToon: the ReToon app's progress (/tmp/retoon.status) until its
 * retoon.sh restarts the Toon. An error, or no word at all for a minute,
 * brings the Close button back. */
#define RETOON_POLL_MS    2000
#define RETOON_SILENT_MAX 30             /* polls: 60 s */
static void retoon_status_cb(lv_timer_t * t) {
    (void)t;
    if (!lbl_uimode_body || !lv_obj_is_valid(lbl_uimode_body)) {   /* the dialog went away */
        if (g_retoon_timer) { lv_timer_del(g_retoon_timer); g_retoon_timer = NULL; }
        return;
    }
    char state[32], text[200], line[300];
    int step, steps;
    if (!platform_retoon_status(state, sizeof state, &step, &steps, text, sizeof text)) {
        if (++g_retoon_wait == RETOON_SILENT_MAX) {
            uimode_body(tr("Geen antwoord van de ReToon-app. Probeer het later opnieuw, "
                           "of start ReToon vanuit de ReToon-app in de originele software.",
                           "No answer from the ReToon app. Try again later, or start "
                           "ReToon from the ReToon app in the original software."), 0xff8866, 1);
            lv_timer_del(g_retoon_timer);
            g_retoon_timer = NULL;
        }
        return;
    }
    g_retoon_wait = 0;
    if (steps > 0) snprintf(line, sizeof line, tr("Stap %d van %d: %s", "Step %d of %d: %s"), step, steps, text);
    else snprintf(line, sizeof line, "%s", text[0] ? text : state);
    if (!strcmp(state, "error")) {
        uimode_body(line, 0xff8866, 1);
        lv_timer_del(g_retoon_timer);
        g_retoon_timer = NULL;
    } else {
        uimode_body(line, 0xffcc66, 0);
    }
}

/* "Naar ReToon" while the statistics are still being prepared: the dialog
 * shows the progress and tries again by itself (user report 2026-12-10: a
 * "probeer het opnieuw" meant closing the dialog and tapping again). */
#define RETOON_READY_RETRY_MS 5000
#define RETOON_READY_MAX      180            /* retries: 15 minutes */
static lv_timer_t * g_retoon_ready_timer = NULL;
static int g_retoon_ready_tries = 0;
static void uimode_yes_to_retoon(void);
static void retoon_ready_retry_cb(lv_timer_t * t) {
    (void)t;
    if (!lbl_uimode_body || !lv_obj_is_valid(lbl_uimode_body)) {   /* the dialog went away */
        if (g_retoon_ready_timer) { lv_timer_del(g_retoon_ready_timer); g_retoon_ready_timer = NULL; }
        return;
    }
    uimode_yes_to_retoon();
}

static void uimode_yes_to_retoon(void) {
    /* The history has to be in FreeToon's own store before the Eneco
     * programs (hcb_rrd) are left behind; the history stream says why not. */
    const char * why = hist_ready_for_retoon();
    if (why) {
        char msg[480];
        if (b_uimode_yes) lv_obj_add_flag(b_uimode_yes, LV_OBJ_FLAG_HIDDEN);
        if (hist_ready_transient() && g_retoon_ready_tries < RETOON_READY_MAX) {
            /* waiting helps: show it, keep "Annuleren", try again by itself */
            snprintf(msg, sizeof msg, "%s\n%s", why,
                     tr("FreeToon gaat vanzelf verder zodra dat klaar is.",
                        "FreeToon carries on by itself as soon as that is done."));
            uimode_body(msg, 0xffcc66, 0);
            if (g_retoon_ready_tries++ == 0)
                fprintf(stderr, "[uimode] ReToon waits for the statistics: %s\n", why);
            if (!g_retoon_ready_timer)
                g_retoon_ready_timer = lv_timer_create(retoon_ready_retry_cb, RETOON_READY_RETRY_MS, NULL);
            return;
        }
        if (g_retoon_ready_timer) { lv_timer_del(g_retoon_ready_timer); g_retoon_ready_timer = NULL; }
        g_retoon_ready_tries = 0;
        snprintf(msg, sizeof msg, "%s\n%s", tr("ReToon kan nog niet gestart worden:", "ReToon cannot be started yet:"), why);
        uimode_body(msg, 0xff8866, 1);
        fprintf(stderr, "[uimode] ReToon not started: %s\n", why);
        return;
    }
    if (g_retoon_ready_timer) { lv_timer_del(g_retoon_ready_timer); g_retoon_ready_timer = NULL; }
    if (g_retoon_ready_tries) fprintf(stderr, "[uimode] statistics ready after %d check(s): ReToon starts\n", g_retoon_ready_tries);
    g_retoon_ready_tries = 0;
    if (b_uimode_yes) lv_obj_add_flag(b_uimode_yes, LV_OBJ_FLAG_HIDDEN);
    if (b_uimode_no)  lv_obj_add_flag(b_uimode_no, LV_OBJ_FLAG_HIDDEN);
    settings_save();
    int src = platform_start_retoon();
    if (src == -3 || src == -4) {
        /* FreeToon's boot script for ReToon (or its Z-Wave driver) is not in
         * place: ReToon would come up with its own screen instead of FreeToon */
        uimode_body(src == -4
            ? tr("ReToon is niet gestart: de Z-Wave-driver van FreeToon ontbreekt.\n"
                 "Werk FreeToon eerst bij (Instellingen > Update) en probeer het opnieuw.",
                 "ReToon was not started: FreeToon's Z-Wave driver is missing.\n"
                 "Update FreeToon first (Settings > Update) and try again.")
            : tr("ReToon is niet gestart: het opstartscript van FreeToon voor ReToon kon niet "
                 "worden geplaatst.\nWerk FreeToon eerst bij (Instellingen > Update) en probeer het opnieuw.",
                 "ReToon was not started: FreeToon's start-up script for ReToon could not be "
                 "put in place.\nUpdate FreeToon first (Settings > Update) and try again."),
            0xff8866, 1);
        return;
    }
    if (src != 0) {
        uimode_body(tr("De ReToon-app kon niet gestart worden.", "Could not start the ReToon app."), 0xff8866, 1);
        return;
    }
    if (lbl_uimode_title) lv_label_set_text(lbl_uimode_title, tr("ReToon starten", "Starting ReToon"));
    uimode_body(tr("ReToon wordt gestart...\nDe Toon herstart vanzelf.",
                   "Starting ReToon...\nThe Toon restarts by itself."), 0xffcc66, 0);
    g_retoon_wait = 0;
    if (!g_retoon_timer) g_retoon_timer = lv_timer_create(retoon_status_cb, RETOON_POLL_MS, NULL);
}

static void on_uimode_confirm_yes(lv_event_t * e) {
    (void)e;
    if (g_uimode_kind == UIM_TO_RETOON) { uimode_yes_to_retoon(); return; }
    if (g_uimode_kind == UIM_BACK_TO_RETOON) {
        /* No inittab, quby_bridge or qt-gui on ReToon: the boot script sees
         * the marker when toonui exits and starts ReToon's own UI. */
        if (b_uimode_no)  lv_obj_add_flag(b_uimode_no, LV_OBJ_FLAG_HIDDEN);
        if (b_uimode_yes) lv_obj_add_flag(b_uimode_yes, LV_OBJ_FLAG_HIDDEN);
        uimode_body(tr("Bezig met teruggaan naar ReToon...\nEven geduld.",
                       "Going back to ReToon...\nPlease wait."), 0xffcc66, 0);
        lv_refr_now(NULL);
        settings_save();
        uimode_confirm_dismiss();
#ifdef SIM
        fprintf(stderr, "[uimode] sim: would hand the screen back to ReToon now\n");
#else
        platform_exit_to_retoon();
#endif
        return;
    }
    if (b_uimode_no)    lv_obj_add_flag(b_uimode_no, LV_OBJ_FLAG_HIDDEN);
    if (b_uimode_yes)   lv_obj_add_flag(b_uimode_yes, LV_OBJ_FLAG_HIDDEN);
    if (sw_uimode_dbg)  lv_obj_add_flag(sw_uimode_dbg, LV_OBJ_FLAG_HIDDEN);
    if (lbl_uimode_dbg) lv_obj_add_flag(lbl_uimode_dbg, LV_OBJ_FLAG_HIDDEN);
    if (lbl_uimode_body) {
        lv_label_set_text(lbl_uimode_body, tr("Bezig met overschakelen naar qt-gui...\nEven geduld.",
                                              "Switching to qt-gui...\nPlease wait."));
        lv_obj_set_style_text_color(lbl_uimode_body, lv_color_hex(0xffcc66), 0);
    }
    lv_refr_now(NULL);

    qtlog_apply(g_qtgui_debug);          /* enable/disable stock-UI logging for this boot */
    write_ui_choice(1);

    /* Disable quby_bridge in /etc/inittab and kill/unmount so stock qt-gui
     * has exclusive ownership of the hardware keteladapter and UART /dev/ttymxc0 */
    if (access("/mnt/data/ot_mode_switch.sh", X_OK) == 0) {
        system("/mnt/data/ot_mode_switch.sh off >> /tmp/ot_mode_switch.log 2>&1");
    } else if (access("/mnt/data/inittab_edit.sh", X_OK) == 0) {
        system("/mnt/data/inittab_edit.sh drop qbri 2>/dev/null");
        /* killall, not pkill (missing on Toon 1). After dropping the PTY
         * mount, restart happ_thermstat so it reopens the real UART
         * instead of staying on the dead PTY (no heating until reboot). */
        system("killall -9 quby_bridge 2>/dev/null; "
               "if grep -q ' /dev/ttymxc0 ' /proc/mounts 2>/dev/null; then "
               "sleep 1; umount -l /dev/ttymxc0 2>/dev/null; sleep 1; "
               "killall -9 happ_thermstat 2>/dev/null; fi; true");
    } else {
        system("cp -p /etc/inittab /etc/inittab.bak 2>/dev/null; "
               "grep -v '^qbri:' /etc/inittab > /etc/inittab.new 2>/dev/null || true; "
               "if [ -s /etc/inittab.new ] && [ $(wc -l < /etc/inittab.new 2>/dev/null || echo 0) -ge 15 ]; then "
               "  sync; mv -f /etc/inittab.new /etc/inittab && sync && (kill -HUP 1 2>/dev/null || telinit q 2>/dev/null || true); "
               "else rm -f /etc/inittab.new 2>/dev/null; fi");
        /* killall, not pkill (missing on Toon 1). After dropping the PTY
         * mount, restart happ_thermstat so it reopens the real UART
         * instead of staying on the dead PTY (no heating until reboot). */
        system("killall -9 quby_bridge 2>/dev/null; "
               "if grep -q ' /dev/ttymxc0 ' /proc/mounts 2>/dev/null; then "
               "sleep 1; umount -l /dev/ttymxc0 2>/dev/null; sleep 1; "
               "killall -9 happ_thermstat 2>/dev/null; fi; true");
    }
    snprintf(settings.ot_bridge_mode, sizeof(settings.ot_bridge_mode), "off");

    settings_save();
    uimode_confirm_dismiss();
    /* Give the LVGL frame a beat to flush the dismissal animation, then
     * bail. Init respawns us via the launcher within ~1 s. */
    fprintf(stderr, "[uimode] switching to qt-gui (quby_bridge disabled in inittab) — exiting\n");
    fflush(NULL);
    _exit(0);
}

static void on_uimode_confirm_no(lv_event_t * e) {
    (void)e;
    uimode_confirm_dismiss();
}

static void uimode_dialog_open(int kind) {
    g_uimode_kind = kind;
    int qt = kind == UIM_QTGUI;      /* only qt-gui has the logging switch */
    /* Layered modal — same shape as the boiler-type confirm dialog so the
     * UX matches. Red border + warning tone since flipping out of
     * freetoon mid-session is disruptive. */
    confirm_uimode = lv_obj_create(cur_modal);
    lv_obj_remove_style_all(confirm_uimode);
    lv_obj_set_size(confirm_uimode, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(confirm_uimode, 0, 0);
    lv_obj_set_style_bg_color(confirm_uimode, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(confirm_uimode, LV_OPA_70, 0);
    lv_obj_clear_flag(confirm_uimode, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(confirm_uimode, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * dlg = lv_obj_create(confirm_uimode);
    lv_obj_set_size(dlg, SX(760), SY(380));
    lv_obj_center(dlg);
    lv_obj_set_style_bg_color(dlg, lv_color_hex(0x2a1c1c), 0);
    lv_obj_set_style_border_color(dlg, lv_color_hex(0xcc5544), 0);
    lv_obj_set_style_border_width(dlg, 2, 0);
    lv_obj_set_style_radius(dlg, 16, 0);
    lv_obj_set_style_pad_all(dlg, 24, 0);
    lv_obj_clear_flag(dlg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(dlg, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * dt = lbl_uimode_title = lv_label_create(dlg);
    lv_obj_set_style_text_font(dt, SF(28), 0);
    lv_obj_set_style_text_color(dt, lv_color_hex(0xffcc66), 0);
    lv_label_set_text(dt, kind == UIM_BACK_TO_RETOON ? tr("Terug naar ReToon?", "Back to ReToon?")
                        : kind == UIM_TO_RETOON ? tr("Overschakelen naar ReToon?", "Switch to ReToon?")
                        : tr("Overschakelen naar standaard qt-gui?", "Switch to stock qt-gui?"));
    lv_obj_align(dt, LV_ALIGN_TOP_LEFT, 0, 0);

    lbl_uimode_body = lv_label_create(dlg);
    lv_obj_set_style_text_font(lbl_uimode_body, SF(18), 0);
    lv_obj_set_style_text_color(lbl_uimode_body, lv_color_hex(0xddddee), 0);
    lv_label_set_long_mode(lbl_uimode_body, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lbl_uimode_body, SX(712));
    if (kind == UIM_BACK_TO_RETOON) lv_label_set_text(lbl_uimode_body,
        tr("FreeToon sluit af en het scherm van ReToon neemt het over. ReToon "
           "blijft de ketel regelen. Terug naar FreeToon: herstart de Toon.",
           "FreeToon exits and ReToon's own screen takes over. ReToon keeps "
           "driving the boiler. Back to FreeToon: restart the Toon."));
    else if (kind == UIM_TO_RETOON) lv_label_set_text(lbl_uimode_body,
        tr("FreeToon vraagt de ReToon-app om ReToon te starten. De app controleert "
           "ReToon of installeert de nieuwste versie (de eerste keer duurt dat enkele "
           "minuten) en herstart daarna de Toon. Terug naar de originele software: "
           "herstart de Toon, tenzij 'Altijd ReToon starten' aan staat in ReToon.",
           "FreeToon asks the ReToon app to start ReToon. The app checks ReToon or "
           "installs the newest version (the first time this takes a few minutes) and "
           "then restarts the Toon. Back to the original software: restart the Toon, "
           "unless 'Always start ReToon' is switched on in ReToon."));
    else lv_label_set_text(lbl_uimode_body,
        tr("De freetoon-UI sluit af en de originele Eneco-UI neemt het "
           "daarna over. Onze hulpbruggen (p1bridge, "
           "quby_bridge) gaan inactief zodat de standaard meteradapter / "
           "keteladapter de leiding houden. Om terug te komen, tik op de "
           "freetoon-knop in de bootkiezer (of houd rechtsboven 10 s "
           "ingedrukt tijdens het opstarten van qt-gui).",
           "The freetoon UI will exit and the original Eneco UI takes "
           "over afterwards. Our companion bridges (p1bridge, "
           "quby_bridge) go idle so stock meteradapter / keteladapter "
           "remain in charge. To come back, tap the freetoon button in "
           "the boot picker (or hold the touch top-right for 10 s during "
           "the qt-gui boot)."));
    lv_obj_align(lbl_uimode_body, LV_ALIGN_TOP_LEFT, 0, SY(56));

    /* Developer aid: capture stock qt-gui output to /var/log/qt for this boot.
     * Persists via /mnt/data/qtlog (read by ui_launcher.sh), so it isn't wiped
     * by a freetoon update. Off by default. */
    g_qtgui_debug = qtlog_enabled();
    lbl_uimode_dbg = lv_label_create(dlg);
    lv_obj_set_style_text_font(lbl_uimode_dbg, SF(18), 0);
    lv_obj_set_style_text_color(lbl_uimode_dbg, lv_color_hex(0xffcc66), 0);
    lv_label_set_text(lbl_uimode_dbg, tr("qt-gui debug-logging (/var/log/qt)",
                                         "qt-gui debug logging (/var/log/qt)"));
    lv_obj_align(lbl_uimode_dbg, LV_ALIGN_BOTTOM_LEFT, 0, SY(-84));
    sw_uimode_dbg = lv_switch_create(dlg);
    lv_obj_set_size(sw_uimode_dbg, SX(84), SY(42));
    lv_obj_align(sw_uimode_dbg, LV_ALIGN_BOTTOM_RIGHT, 0, SY(-80));
    if (g_qtgui_debug) lv_obj_add_state(sw_uimode_dbg, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw_uimode_dbg, on_qtgui_debug_toggle, LV_EVENT_VALUE_CHANGED, NULL);
    if (!qt) {                      /* qt-gui logging means nothing for ReToon */
        lv_obj_add_flag(lbl_uimode_dbg, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(sw_uimode_dbg, LV_OBJ_FLAG_HIDDEN);
    }

    b_uimode_no = lv_btn_create(dlg);
    lv_obj_set_size(b_uimode_no, SX(220), SY(64));
    lv_obj_align(b_uimode_no, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_color(b_uimode_no, lv_color_hex(0x44556a), 0);
    lv_obj_set_style_radius(b_uimode_no, 12, 0);
    lv_obj_add_event_cb(b_uimode_no, on_uimode_confirm_no, LV_EVENT_CLICKED, NULL);
    lbl_uimode_no = lv_label_create(b_uimode_no);
    lv_label_set_text(lbl_uimode_no, tr("Annuleren", "Cancel"));
    lv_obj_set_style_text_font(lbl_uimode_no, SF(22), 0);
    lv_obj_center(lbl_uimode_no);

    b_uimode_yes = lv_btn_create(dlg);
    lv_obj_set_size(b_uimode_yes, SX(300), SY(64));
    lv_obj_align(b_uimode_yes, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(b_uimode_yes, lv_color_hex(qt ? 0xcc5544 : 0x2a6a9a), 0);
    lv_obj_set_style_radius(b_uimode_yes, 12, 0);
    lv_obj_add_event_cb(b_uimode_yes, on_uimode_confirm_yes, LV_EVENT_CLICKED, NULL);
    lv_obj_t * b_yes_l = lv_label_create(b_uimode_yes);
    lv_label_set_text(b_yes_l, qt ? tr("Naar qt-gui", "Switch to qt-gui") : tr("Naar ReToon", "To ReToon"));
    lv_obj_set_style_text_font(b_yes_l, SF(22), 0);
    lv_obj_center(b_yes_l);
}

static void on_uimode_to_qtgui(lv_event_t * e)     { (void)e; uimode_dialog_open(UIM_QTGUI); }
static void on_uimode_to_retoon(lv_event_t * e)    { (void)e; uimode_dialog_open(UIM_TO_RETOON); }
static void on_uimode_back_retoon(lv_event_t * e)  { (void)e; uimode_dialog_open(UIM_BACK_TO_RETOON); }

/* Marketplace tile-tap: push the marketplace browser screen onto the
 * navigation stack. The browser does its own HTTP fetch in a background
 * thread, so this returns immediately. */
static void open_marketplace(lv_event_t * e) {
    (void)e;
    ui_push(screen_marketplace_create());
}

/* Crypto tile-tap: live-search picker for the crypto integration's coins. */
static void open_crypto_picker(lv_event_t * e) {
    (void)e;
    ui_push_owned(screen_crypto_picker_create());
}

static void open_templogger(lv_event_t * e) {
    (void)e;
    ui_push_owned(screen_chart_24h_create(tile_slots_integration_by_id("temperaturelogger")));
}

/* Programma tile-tap: push the weekly thermostat schedule screen directly. */
static void open_program_screen(lv_event_t * e) {
    (void)e;
    ui_push(screen_schedule_create());
}

/* Z-Wave tile-tap: push the built-in Z-Wave controller management screen. */
static void open_zwave(lv_event_t * e) {
    (void)e;
    ui_push(screen_zwave_create());
}

/* Adapters tile-tap: push the meter/boiler adapter status + diagnostics screen. */
/* Restart the freetoon UI from within the UI, or fully reboot the Toon device.
 * UI restart: _exit(0) → ui_launcher.sh respawns toonui (re-reading toonui.cfg).
 * Toon reboot: sync + /sbin/reboot. Confirm-gated to avoid an accidental tap. */
static lv_obj_t * g_restart_modal = NULL;
static lv_obj_t * g_restart_lbl = NULL;
static lv_obj_t * g_restart_btn_cancel = NULL;
static lv_obj_t * g_restart_btn_ui = NULL;
static lv_obj_t * g_restart_btn_reboot = NULL;

static void restart_dismiss(void) {
    if (g_restart_modal) {
        lv_obj_del(g_restart_modal);
        g_restart_modal = NULL;
        g_restart_lbl = NULL;
        g_restart_btn_cancel = NULL;
        g_restart_btn_ui = NULL;
        g_restart_btn_reboot = NULL;
    }
}
static void on_restart_no(lv_event_t * e)  { (void)e; restart_dismiss(); }

static void on_restart_ui(lv_event_t * e) {
    (void)e;
    if (g_restart_btn_cancel) lv_obj_add_flag(g_restart_btn_cancel, LV_OBJ_FLAG_HIDDEN);
    if (g_restart_btn_ui)     lv_obj_add_flag(g_restart_btn_ui, LV_OBJ_FLAG_HIDDEN);
    if (g_restart_btn_reboot) lv_obj_add_flag(g_restart_btn_reboot, LV_OBJ_FLAG_HIDDEN);
    if (g_restart_lbl) {
        lv_label_set_text(g_restart_lbl, tr("freetoon-UI wordt herstart...\n\nEven geduld.",
                                            "Restarting freetoon UI...\nPlease wait."));
        lv_obj_set_style_text_color(g_restart_lbl, lv_color_hex(0xffcc66), 0);
    }
    lv_refr_now(NULL);
    settings_save();
    fprintf(stderr, "[settings] user requested UI restart — exiting\n");
    ui_request_restart();
}

static void on_restart_reboot(lv_event_t * e) {
    (void)e;
    if (g_restart_btn_cancel) lv_obj_add_flag(g_restart_btn_cancel, LV_OBJ_FLAG_HIDDEN);
    if (g_restart_btn_ui)     lv_obj_add_flag(g_restart_btn_ui, LV_OBJ_FLAG_HIDDEN);
    if (g_restart_btn_reboot) lv_obj_add_flag(g_restart_btn_reboot, LV_OBJ_FLAG_HIDDEN);
    if (g_restart_lbl) {
        lv_label_set_text(g_restart_lbl, tr("Toon wordt herstart...\n\nHet apparaat start opnieuw op.",
                                            "Rebooting Toon...\nThe device is restarting."));
        lv_obj_set_style_text_color(g_restart_lbl, lv_color_hex(0xffcc66), 0);
    }
    lv_refr_now(NULL);
    settings_save();
    fprintf(stderr, "[settings] user requested device reboot — rebooting\n");
    ui_request_reboot();
}

static void open_restart_confirm(lv_event_t * e) {
    (void)e;
    /* Parent to the TOP LAYER, not scr_root: scr_root is vertically
     * scrollable, so a modal placed there at (0,0) renders at the top of the
     * scrolled content — off-screen when the user has scrolled down to (e.g.)
     * the news section, which looked like "Apply did nothing". The top layer
     * is viewport-fixed and always covers the screen. */
    g_restart_modal = lv_obj_create(lv_layer_top());
    lv_obj_set_size(g_restart_modal, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(g_restart_modal, 0, 0);
    lv_obj_set_style_bg_color(g_restart_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_restart_modal, LV_OPA_70, 0);
    lv_obj_set_style_border_width(g_restart_modal, 0, 0);
    lv_obj_clear_flag(g_restart_modal, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * card = lv_obj_create(g_restart_modal);
    lv_obj_set_size(card, SX(640), SY(320));
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x16243a), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    g_restart_lbl = lv_label_create(card);
    lv_obj_set_style_text_color(g_restart_lbl, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(g_restart_lbl, SF(20), 0);
    lv_obj_set_width(g_restart_lbl, SX(600));
    lv_label_set_long_mode(g_restart_lbl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(g_restart_lbl, tr(
        "Herstarten\n\n"
        "• freetoon-UI herstarten: herlaadt instellingen uit toonui.cfg en start de interface opnieuw.\n"
        "• Toon herstarten: herstart het Toon-apparaat volledig (reboot).",
        "Restart\n\n"
        "• Restart freetoon UI: reloads settings from toonui.cfg and restarts the interface.\n"
        "• Reboot Toon: fully reboots the Toon device."
    ));
    lv_obj_align(g_restart_lbl, LV_ALIGN_TOP_LEFT, SX(16), SY(16));

    /* Button 1: Cancel (left) */
    g_restart_btn_cancel = lv_btn_create(card);
    lv_obj_set_size(g_restart_btn_cancel, SX(180), SY(52));
    lv_obj_align(g_restart_btn_cancel, LV_ALIGN_BOTTOM_LEFT, SX(16), SY(-16));
    lv_obj_set_style_bg_color(g_restart_btn_cancel, lv_color_hex(0x3a4658), 0);
    lv_obj_add_event_cb(g_restart_btn_cancel, on_restart_no, LV_EVENT_CLICKED, NULL);
    lv_obj_t * nl = lv_label_create(g_restart_btn_cancel);
    lv_label_set_text(nl, tr("Annuleren", "Cancel"));
    lv_obj_set_style_text_font(nl, SF(18), 0);
    lv_obj_center(nl);

    /* Button 2: Restart UI (middle) */
    g_restart_btn_ui = lv_btn_create(card);
    lv_obj_set_size(g_restart_btn_ui, SX(185), SY(52));
    lv_obj_align(g_restart_btn_ui, LV_ALIGN_BOTTOM_MID, 0, SY(-16));
    lv_obj_set_style_bg_color(g_restart_btn_ui, lv_color_hex(0x2e6e3a), 0);
    lv_obj_add_event_cb(g_restart_btn_ui, on_restart_ui, LV_EVENT_CLICKED, NULL);
    lv_obj_t * yl = lv_label_create(g_restart_btn_ui);
    lv_label_set_text(yl, tr("UI herstarten", "Restart UI"));
    lv_obj_set_style_text_font(yl, SF(18), 0);
    lv_obj_center(yl);

    /* Button 3: Reboot Toon device (right) */
    g_restart_btn_reboot = lv_btn_create(card);
    lv_obj_set_size(g_restart_btn_reboot, SX(185), SY(52));
    lv_obj_align(g_restart_btn_reboot, LV_ALIGN_BOTTOM_RIGHT, SX(-16), SY(-16));
    lv_obj_set_style_bg_color(g_restart_btn_reboot, lv_color_hex(0x9e382b), 0);
    lv_obj_add_event_cb(g_restart_btn_reboot, on_restart_reboot, LV_EVENT_CLICKED, NULL);
    lv_obj_t * rl = lv_label_create(g_restart_btn_reboot);
    lv_label_set_text(rl, tr("Toon herstarten", "Reboot Toon"));
    lv_obj_set_style_text_font(rl, SF(18), 0);
    lv_obj_center(rl);

    lv_obj_set_ext_click_area(g_restart_btn_cancel, (DISP_VER < 600) ? 8 : 4);
    lv_obj_set_ext_click_area(g_restart_btn_ui, (DISP_VER < 600) ? 8 : 4);
    lv_obj_set_ext_click_area(g_restart_btn_reboot, (DISP_VER < 600) ? 8 : 4);
}

static void open_adapters(lv_event_t * e) {
    (void)e;
    ui_push(screen_adapters_create());
}

/* On-device Domoticz config — host/user/enable can now be set on the Toon
 * itself (previously PWA-only). "View lights/blinds" opens the device list. */
static lv_obj_t * ta_domoticz_host = NULL;
static lv_obj_t * ta_domoticz_user = NULL;
static lv_obj_t * ta_domoticz_pass = NULL;
static lv_obj_t * lbl_domoticz_result = NULL;

static void on_domoticz_enabled_change(lv_event_t * e) {
    settings.enable_domoticz =
        lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    if (settings.enable_domoticz) domoticz_start();   /* once; it reads flag + host live */
}
/* Hidden devices off: they also leave the Verlichting tile ("not shown" means
 * not pinned either; a pinned one would else stay as "Dev #<idx>"). Their
 * places become empty; the older T1/T2 picks go back to none. */
static int dz_idx_hidden(int idx) {
    for (int i = 0; i < domoticz_state.count && i < DOMOTICZ_MAX_DEV; i++)
        if (domoticz_state.dev[i].idx == idx) return domoticz_state.dev[i].hidden;
    return 0;
}
static void dz_unpin_hidden(void) {
    char * refs[8] = { settings.tile_light1, settings.tile_light2, settings.tile_light3,
                       settings.tile_light4, settings.tile_light5, settings.tile_light6,
                       settings.tile_light7, settings.tile_light8 };
    for (int i = 0; i < 8; i++)
        if (!strncmp(refs[i], "dz:", 3) && dz_idx_hidden(atoi(refs[i] + 3))) {
            fprintf(stderr, "[domoticz] hidden device %s unpinned from the Verlichting tile\n", refs[i]);
            refs[i][0] = 0;
        }
    if (settings.domoticz_tile_idx1 > 0 && dz_idx_hidden(settings.domoticz_tile_idx1)) settings.domoticz_tile_idx1 = -1;
    if (settings.domoticz_tile_idx2 > 0 && dz_idx_hidden(settings.domoticz_tile_idx2)) settings.domoticz_tile_idx2 = -1;
}

static void on_domoticz_hidden_change(lv_event_t * e) {
    settings.domoticz_show_hidden =
        lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    if (!settings.domoticz_show_hidden) dz_unpin_hidden();   /* while the list still has them */
    settings_save();
    domoticz_refresh_soon();                          /* the list follows within ~5 s */
}
static void on_domoticz_view_click(lv_event_t * e) {
    (void)e;
    ui_push(screen_domoticz_create());
}
static void on_domoticz_apply_click(lv_event_t * e) {
    (void)e;
    const char * h = lv_textarea_get_text(ta_domoticz_host);
    const char * u = lv_textarea_get_text(ta_domoticz_user);
    snprintf(settings.domoticz_host, sizeof(settings.domoticz_host), "%s", h ? h : "");
    snprintf(settings.domoticz_user, sizeof(settings.domoticz_user), "%s", u ? u : "");
    /* password: empty field = keep the stored one; no user = no password */
    const char * pw = ta_domoticz_pass ? lv_textarea_get_text(ta_domoticz_pass) : NULL;
    if (!settings.domoticz_user[0]) settings.domoticz_pass[0] = 0;
    else if (pw && pw[0]) snprintf(settings.domoticz_pass, sizeof(settings.domoticz_pass), "%s", pw);
    if (ta_domoticz_pass) {
        lv_textarea_set_text(ta_domoticz_pass, "");
        lv_textarea_set_placeholder_text(ta_domoticz_pass, settings.domoticz_pass[0]
            ? tr("ingesteld - leeg laten om te houden", "set - leave empty to keep") : "");
    }
    if (settings.domoticz_host[0]) settings.enable_domoticz = 1;
    settings_save();
    extern void domoticz_reset_session(void);
    domoticz_reset_session();      /* log in again, as this user */
    extern int domoticz_start(void);
    domoticz_start();    /* (re)connect with the new host */
    if (!lbl_domoticz_result) return;
    if (!settings.domoticz_host[0]) { lv_label_set_text(lbl_domoticz_result, tr("Vul eerst de host in (ip:poort).", "Enter the host first (ip:port).")); return; }

    /* Real connection test via domoticz_probe(): it runs the exact auth ladder
     * the live client uses — DMZSID session login (modern / "Login Page" mode)
     * with an HTTP Basic fallback ("Basic Authentication" mode) — so the result
     * reflects what the tile will actually do, instead of a Basic-only GET that
     * falsely fails against a session-mode Domoticz. */
    lv_label_set_text(lbl_domoticz_result, tr("Bezig met testen...", "Testing..."));
    lv_refr_now(NULL);
    extern int domoticz_probe(void);
    int rc = domoticz_probe();
    if (rc >= 1) {
        lv_label_set_text_fmt(lbl_domoticz_result, tr("Verbonden - %d apparaten", "Connected - %d devices"), rc);
    } else if (rc == 0) {
        lv_label_set_text(lbl_domoticz_result, tr("Verbonden - geen licht/blind-apparaten gevonden.", "Connected - no light/blind devices found."));
    } else if (rc == DZ_PROBE_AUTH) {
        lv_label_set_text(lbl_domoticz_result, tr("Fout: inloggen vereist (gebruiker/wachtwoord).", "Error: login required (user/password)."));
    } else {
        lv_label_set_text(lbl_domoticz_result, tr("Fout: geen verbinding - controleer host/poort.", "Error: no connection - check host/port."));
    }
    lv_obj_scroll_to_view(lbl_domoticz_result, LV_ANIM_ON);
}

static void open_domoticz(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open("Domoticz", 540);
    int is_t1 = (DISP_VER < 600);
    int y = is_t1 ? 60 : 70;

    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);          /* one row more than fits on a Toon 1 */
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);

    lv_obj_t * r_en = panel_row(p, y, tr("Domoticz inschakelen", "Domoticz enabled"), NULL);
    row_switch(r_en, settings.enable_domoticz, on_domoticz_enabled_change);
    y += is_t1 ? 72 : 88;

    /* Hidden devices ('$' name, used on a room plan only) */
    lv_obj_t * r_hid = panel_row(p, y, tr("Verborgen apparaten tonen ($)", "Show hidden devices ($)"), NULL);
    row_switch(r_hid, settings.domoticz_show_hidden, on_domoticz_hidden_change);
    y += is_t1 ? 72 : 88;

    lv_obj_t * lh = lv_label_create(p);
    lv_obj_set_style_text_color(lh, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lh, SF(22), 0);
    lv_label_set_text(lh, tr("Host (ip:poort):", "Host (ip:port):"));
    lv_obj_align(lh, LV_ALIGN_TOP_LEFT, SX(4), y + (is_t1 ? 2 : 4));
    ta_domoticz_host = lv_textarea_create(p); ta_make_numeric(ta_domoticz_host);
    lv_obj_set_size(ta_domoticz_host, SX(420), SY(44));
    lv_obj_align(ta_domoticz_host, LV_ALIGN_TOP_LEFT, SX(260), y);
    lv_textarea_set_one_line(ta_domoticz_host, true);
    lv_textarea_set_text(ta_domoticz_host, settings.domoticz_host);
    y += is_t1 ? 48 : 58;

    lv_obj_t * lu = lv_label_create(p);
    lv_obj_set_style_text_color(lu, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lu, SF(22), 0);
    lv_label_set_text(lu, tr("Gebruiker (opt):", "User (opt):"));
    lv_obj_align(lu, LV_ALIGN_TOP_LEFT, SX(4), y + (is_t1 ? 2 : 4));
    ta_domoticz_user = lv_textarea_create(p);
    lv_obj_set_size(ta_domoticz_user, SX(420), SY(44));
    lv_obj_align(ta_domoticz_user, LV_ALIGN_TOP_LEFT, SX(260), y);
    lv_textarea_set_one_line(ta_domoticz_user, true);
    lv_textarea_set_text(ta_domoticz_user, settings.domoticz_user);
    y += is_t1 ? 48 : 58;

    lv_obj_t * lpw = lv_label_create(p);
    lv_obj_set_style_text_color(lpw, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lpw, SF(22), 0);
    lv_label_set_text(lpw, tr("Wachtwoord (opt):", "Password (opt):"));
    lv_obj_align(lpw, LV_ALIGN_TOP_LEFT, SX(4), y + (is_t1 ? 2 : 4));
    ta_domoticz_pass = lv_textarea_create(p);
    lv_obj_set_size(ta_domoticz_pass, SX(420), SY(44));
    lv_obj_align(ta_domoticz_pass, LV_ALIGN_TOP_LEFT, SX(260), y);
    lv_textarea_set_one_line(ta_domoticz_pass, true);
    lv_textarea_set_password_mode(ta_domoticz_pass, true);
    lv_textarea_set_text(ta_domoticz_pass, "");
    lv_textarea_set_placeholder_text(ta_domoticz_pass, settings.domoticz_pass[0]
        ? tr("ingesteld - leeg laten om te houden", "set - leave empty to keep") : "");
    y += is_t1 ? 52 : 62;

    lv_obj_t * b_apply = lv_btn_create(p);
    lv_obj_set_size(b_apply, SX(220), SY(48));
    lv_obj_align(b_apply, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_set_style_bg_color(b_apply, lv_color_hex(0xc06030), 0);
    lv_obj_add_event_cb(b_apply, on_domoticz_apply_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * la = lv_label_create(b_apply); lv_label_set_text(la, tr("Opslaan + verbinden", "Save + connect")); lv_obj_center(la);

    lv_obj_t * b_view = lv_btn_create(p);
    lv_obj_set_size(b_view, SX(240), SY(48));
    lv_obj_align(b_view, LV_ALIGN_TOP_LEFT, SX(244), y);
    lv_obj_set_style_bg_color(b_view, lv_color_hex(0x2a4060), 0);
    lv_obj_add_event_cb(b_view, on_domoticz_view_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lv = lv_label_create(b_view); lv_label_set_text(lv, tr("Licht/zonwering", "View lights/blinds")); lv_obj_center(lv);
    y += is_t1 ? 52 : 60;

    lbl_domoticz_result = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_domoticz_result, lv_color_hex(0xa8c4dc), 0);
    lv_obj_set_style_text_font(lbl_domoticz_result, SF(18), 0);
    lv_obj_set_width(lbl_domoticz_result, SX(770));
    lv_label_set_long_mode(lbl_domoticz_result, LV_LABEL_LONG_WRAP);
    lv_obj_align(lbl_domoticz_result, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_label_set_text(lbl_domoticz_result, tr(
        "Stel de Domoticz-host in en kies Opslaan + verbinden.\n"
        "Tip: maak in Domoticz een gebruiker die alleen de apparaten deelt die je op de Toon wilt "
        "(Setup > Users > Set Devices) en vul die hier in. Ziet de Toon toch alle apparaten? "
        "Haal dan zijn adres weg bij Setup > Settings > Local Networks.",
        "Set the Domoticz host, then Save + connect.\n"
        "Tip: create a Domoticz user that only shares the devices you want on the Toon "
        "(Setup > Users > Set Devices) and enter it here. Does the Toon still see every device? "
        "Then remove its address under Setup > Settings > Local Networks."));
}

/* Athom Homey Pro config (BACKLOG #28): host + API key + connection test.
 * The test (a full device fetch, up to ~20 s) runs on a worker thread; the
 * modal timer picks up the result and otherwise shows the live poller
 * status. */
static void ft_lan_ip(char * out, size_t n);
static lv_obj_t * ta_homey_host = NULL;
static lv_obj_t * ta_homey_key  = NULL;
static lv_obj_t * lbl_homey_result = NULL;
static lv_obj_t * lbl_homey_status = NULL;
static lv_obj_t * sw_homey = NULL;
/* What the fields showed when the modal opened. Save writes only fields
 * edited here, so a change made meanwhile via http://<toon>:10081/homey is
 * not overwritten by the values this modal still shows. */
static char homey_shown_host[sizeof settings.homey_host];
static char homey_shown_key[160];
static volatile int g_homey_test_busy = 0;
static volatile int g_homey_test_done = 0;
static volatile int g_homey_test_rc   = 0;
/* An error from the last test stays only while it is still true: it is
 * replaced once the poller connects, or when the address or key is changed
 * via the web page. */
static int g_homey_result_err = 0;
static const char * homey_hint(void) {
    return tr("Vul adres en API-sleutel in en kies Opslaan + testen.",
              "Enter the address and API key, then Save + test.");
}

static void * homey_test_thread(void * arg) {
    (void)arg;
    g_homey_test_rc = homey_probe();
    g_homey_test_done = 1;
    g_homey_test_busy = 0;
    return NULL;
}

static void homey_show_result(int rc) {
    if (!lbl_homey_result) return;
    g_homey_result_err = rc < 0;
    if (rc >= 0)
        lv_label_set_text_fmt(lbl_homey_result, tr("Verbonden - %d apparaten.", "Connected - %d devices."), rc);
    else if (rc == -HOMEY_ST_AUTH)
        lv_label_set_text(lbl_homey_result, tr("Fout: API-sleutel geweigerd (verkeerde sleutel of te weinig rechten).",
                                               "Error: API key rejected (wrong key or missing permissions)."));
    else if (rc == -HOMEY_ST_BADDATA)
        lv_label_set_text(lbl_homey_result, tr("Fout: onverwacht antwoord - is dit het adres van een Homey Pro?",
                                               "Error: unexpected answer - is this the address of a Homey Pro?"));
    else
        lv_label_set_text(lbl_homey_result, tr("Fout: geen verbinding - controleer het adres.",
                                               "Error: no connection - check the address."));
}

static void homey_tick(void) {
    /* Follow a change made via the web page, unless that field was edited here. */
    if (ta_homey_host && strcmp(settings.homey_host, homey_shown_host) != 0 &&
        !strcmp(lv_textarea_get_text(ta_homey_host), homey_shown_host)) {
        snprintf(homey_shown_host, sizeof homey_shown_host, "%s", settings.homey_host);
        lv_textarea_set_text(ta_homey_host, homey_shown_host);
        if (lbl_homey_result && !g_homey_test_busy) { lv_label_set_text(lbl_homey_result, homey_hint()); g_homey_result_err = 0; }
    }
    if (ta_homey_key) {
        char cur[160];
        homey_get_key(cur, sizeof cur);
        if (strcmp(cur, homey_shown_key) != 0 &&
            !strcmp(lv_textarea_get_text(ta_homey_key), homey_shown_key)) {
            snprintf(homey_shown_key, sizeof homey_shown_key, "%s", cur);
            lv_textarea_set_text(ta_homey_key, cur);
            if (lbl_homey_result && !g_homey_test_busy) { lv_label_set_text(lbl_homey_result, homey_hint()); g_homey_result_err = 0; }
        }
    }
    if (g_homey_test_done) {
        g_homey_test_done = 0;
        homey_show_result(g_homey_test_rc);
    }
    if (!lbl_homey_status) return;
    if (!settings.enable_homey || !settings.homey_host[0]) {
        lv_label_set_text(lbl_homey_status, tr("Status: uit", "Status: off"));
        return;
    }
    int st = homey_state.status;
    long ago = homey_state.last_ok ? (long)time(NULL) - homey_state.last_ok : -1;
    if (st == HOMEY_ST_OK && g_homey_result_err && !g_homey_test_busy && lbl_homey_result) {
        lv_label_set_text(lbl_homey_result, tr("Verbonden.", "Connected."));
        g_homey_result_err = 0;
    }
    homey_lock();
    int nd = homey_state.ndev, nf = homey_state.nflow;
    homey_unlock();
    if (st == HOMEY_ST_OK)
        lv_label_set_text_fmt(lbl_homey_status, tr("Status: verbonden - %d apparaten, %d flows (%lds geleden bijgewerkt)",
                                                  "Status: connected - %d devices, %d flows (updated %lds ago)"),
                              nd, nf, ago < 0 ? 0 : ago);
    else if (st == HOMEY_ST_AUTH)
        lv_label_set_text(lbl_homey_status, tr("Status: API-sleutel geweigerd", "Status: API key rejected"));
    else if (st == HOMEY_ST_NOCONN)
        lv_label_set_text(lbl_homey_status, tr("Status: geen verbinding", "Status: no connection"));
    else if (st == HOMEY_ST_BADDATA)
        lv_label_set_text(lbl_homey_status, tr("Status: onverwacht antwoord", "Status: unexpected answer"));
    else
        lv_label_set_text(lbl_homey_status, tr("Status: verbinden...", "Status: connecting..."));
}

static void on_homey_enabled_change(lv_event_t * e) {
    settings.enable_homey = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    if (settings.enable_homey && settings.homey_host[0]) homey_start();   /* once; reads the flag live */
    homey_tick();
}

static void on_homey_apply_click(lv_event_t * e) {
    (void)e;
    if (!lbl_homey_result) return;
    const char * h = lv_textarea_get_text(ta_homey_host);
    if (h && strcmp(h, homey_shown_host) != 0) {
        snprintf(settings.homey_host, sizeof settings.homey_host, "%s", h);
        snprintf(homey_shown_host, sizeof homey_shown_host, "%s", h);
    }
    const char * k = lv_textarea_get_text(ta_homey_key);
    if (k && k[0] && strcmp(k, homey_shown_key) != 0) {
        snprintf(homey_shown_key, sizeof homey_shown_key, "%s", k);
        if (homey_set_key(k) != 0) {
            lv_label_set_text(lbl_homey_result, tr("Fout: dit is geen geldige API-sleutel (alleen letters, cijfers en : . _ -).",
                                                   "Error: not a valid API key (letters, digits and : . _ - only)."));
            return;
        }
    }
    if (settings.homey_host[0]) {
        settings.enable_homey = 1;
        if (sw_homey) lv_obj_add_state(sw_homey, LV_STATE_CHECKED);
    }
    settings_save();
    if (!settings.homey_host[0]) {
        lv_label_set_text(lbl_homey_result, tr("Vul eerst het adres van de Homey in (ip of ip:poort).",
                                               "Enter the Homey address first (ip or ip:port)."));
        return;
    }
    { char cur[160]; homey_get_key(cur, sizeof cur);
      if (!cur[0]) {
          lv_label_set_text(lbl_homey_result, tr("Vul eerst de API-sleutel in.", "Enter the API key first."));
          return;
      } }
    homey_start();   /* starts the poller, or wakes it to use the new host/key */
    lv_label_set_text(lbl_homey_result, tr("Bezig met testen...", "Testing..."));
    g_homey_result_err = 0;
    if (g_homey_test_busy) return;   /* the running test re-tests if host/key changed */
    g_homey_test_busy = 1;
    pthread_t t;
    if (pthread_create(&t, NULL, homey_test_thread, NULL) == 0) pthread_detach(t);
    else { g_homey_test_busy = 0; lv_label_set_text(lbl_homey_result, tr("Test kon niet starten.", "Could not start the test.")); }
}

static lv_obj_t * homey_label(lv_obj_t * p, int y, const char * txt, int font, uint32_t color) {
    lv_obj_t * l = lv_label_create(p);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_set_style_text_font(l, SF(font), 0);
    lv_obj_set_width(l, SX(770));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_label_set_text(l, txt);
    return l;
}

static void open_homey(lv_event_t * e) {
    (void)e;
    g_homey_test_done = 0;   /* a test still running from a closed modal: drop its result */
    lv_obj_t * p = modal_open("Homey", 600);
    int is_t1 = (DISP_VER < 600);
    int y = is_t1 ? 60 : 70;

    lv_obj_t * r_en = panel_row(p, y, tr("Homey inschakelen", "Homey enabled"), NULL);
    sw_homey = row_switch(r_en, settings.enable_homey, on_homey_enabled_change);
    y += is_t1 ? 72 : 88;

    lv_obj_t * lh = lv_label_create(p);
    lv_obj_set_style_text_color(lh, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lh, SF(22), 0);
    lv_label_set_text(lh, tr("Adres (ip):", "Address (ip):"));
    lv_obj_align(lh, LV_ALIGN_TOP_LEFT, SX(4), y + (is_t1 ? 2 : 4));
    ta_homey_host = lv_textarea_create(p); ta_make_numeric(ta_homey_host);
    lv_obj_set_size(ta_homey_host, SX(420), SY(44));
    lv_obj_align(ta_homey_host, LV_ALIGN_TOP_LEFT, SX(260), y);
    lv_textarea_set_one_line(ta_homey_host, true);
    lv_textarea_set_placeholder_text(ta_homey_host, "192.168.1.50");
    lv_textarea_set_text(ta_homey_host, settings.homey_host);
    snprintf(homey_shown_host, sizeof homey_shown_host, "%s", settings.homey_host);
    y += is_t1 ? 48 : 58;

    lv_obj_t * lk = lv_label_create(p);
    lv_obj_set_style_text_color(lk, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lk, SF(22), 0);
    lv_label_set_text(lk, tr("API-sleutel:", "API key:"));
    lv_obj_align(lk, LV_ALIGN_TOP_LEFT, SX(4), y + (is_t1 ? 2 : 4));
    ta_homey_key = lv_textarea_create(p);
    lv_obj_set_size(ta_homey_key, SX(420), SY(44));
    lv_obj_align(ta_homey_key, LV_ALIGN_TOP_LEFT, SX(260), y);
    lv_textarea_set_one_line(ta_homey_key, true);
    lv_textarea_set_password_mode(ta_homey_key, true);
    lv_textarea_set_max_length(ta_homey_key, 159);
    lv_obj_set_scrollbar_mode(ta_homey_key, LV_SCROLLBAR_MODE_OFF);   /* ~110 masked chars overflow */
    lv_textarea_set_placeholder_text(ta_homey_key, "API key");
    homey_get_key(homey_shown_key, sizeof homey_shown_key);
    if (homey_shown_key[0]) lv_textarea_set_text(ta_homey_key, homey_shown_key);
    y += is_t1 ? 52 : 62;

    lv_obj_t * b_apply = lv_btn_create(p);
    lv_obj_set_size(b_apply, SX(220), SY(48));
    lv_obj_align(b_apply, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_set_style_bg_color(b_apply, lv_color_hex(0xc06030), 0);
    lv_obj_add_event_cb(b_apply, on_homey_apply_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * la = lv_label_create(b_apply); lv_label_set_text(la, tr("Opslaan + testen", "Save + test")); lv_obj_center(la);
    y += is_t1 ? 56 : 64;

    g_homey_result_err = 0;
    lbl_homey_result = homey_label(p, y, homey_hint(), 18, 0xa8c4dc);
    y += is_t1 ? 44 : 50;
    lbl_homey_status = homey_label(p, y, "", 18, 0xa8c4dc);
    y += is_t1 ? 44 : 50;
    {
        char ip[40], help[480];
        ft_lan_ip(ip, sizeof ip);
        snprintf(help, sizeof help,
                 tr("API-sleutel maken: Homey web-app (my.homey.app) > Instellingen > API-sleutels. "
                    "Rechten: apparaten bekijken + bedienen, zones bekijken, flows bekijken + starten. "
                    "Plakken gaat makkelijker in een browser: http://%s:10081/homey",
                    "Create an API key in the Homey web app (my.homey.app) > Settings > API keys. "
                    "Permissions: view + control devices, view zones, view + start flows. "
                    "Easier to paste in a browser: http://%s:10081/homey"),
                 ip[0] ? ip : "<toon-ip>");
        homey_label(p, y, help, 16, 0x8090a0);
    }

    homey_tick();
    modal_tick_fn = homey_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 1000, NULL);
}

/* Philips Hue config & pairing modal */
static lv_obj_t * ta_hue_host = NULL;
static lv_obj_t * lbl_hue_token = NULL;
static lv_obj_t * lbl_hue_result = NULL;

static void on_hue_enabled_change(lv_event_t * e) {
    settings.hue_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    if (settings.hue_enabled) {
        extern int hue_start(void);
        hue_start();
    } else {
        extern void hue_stop(void);
        hue_stop();
    }
}

static void on_hue_view_click(lv_event_t * e) {
    (void)e;
    ui_push_owned(screen_hue_create());
}

static void on_hue_test_click(lv_event_t * e) {
    (void)e;
    const char * h = ta_hue_host ? lv_textarea_get_text(ta_hue_host) : settings.hue_host;
    snprintf(settings.hue_host, sizeof(settings.hue_host), "%s", h ? h : "");
    settings_save();

    if (!lbl_hue_result) return;
    if (!settings.hue_host[0]) {
        lv_label_set_text(lbl_hue_result, tr("Vul eerst het IP-adres in.", "Enter IP address first."));
        return;
    }
    if (!settings.hue_user[0]) {
        lv_label_set_text(lbl_hue_result, tr("Nog niet gekoppeld. Druk op Koppelen.", "Not paired yet. Press Pair."));
        return;
    }

    lv_label_set_text(lbl_hue_result, tr("Bezig met testen...", "Testing..."));
    lv_refr_now(NULL);
    extern int hue_probe(const char * host, const char * user);
    int rc = hue_probe(settings.hue_host, settings.hue_user);
    if (rc >= 0) {
        lv_label_set_text_fmt(lbl_hue_result, tr("Verbonden - %d lampen gevonden", "Connected - %d lights found"), rc);
        extern int hue_start(void);
        hue_start();
    } else if (rc == -1) {
        lv_label_set_text(lbl_hue_result, tr("Fout: ongeldige token. Koppel opnieuw.", "Error: invalid token. Pair again."));
    } else {
        lv_label_set_text(lbl_hue_result, tr("Fout: bridge niet bereikbaar op dit IP.", "Error: bridge unreachable at this IP."));
    }
    lv_obj_scroll_to_view(lbl_hue_result, LV_ANIM_ON);
}

static void on_hue_pair_click(lv_event_t * e) {
    (void)e;
    const char * h = ta_hue_host ? lv_textarea_get_text(ta_hue_host) : settings.hue_host;
    snprintf(settings.hue_host, sizeof(settings.hue_host), "%s", h ? h : "");

    if (!settings.hue_host[0]) {
        if (lbl_hue_result) lv_label_set_text(lbl_hue_result, tr("Vul eerst het IP-adres in.", "Enter IP address first."));
        return;
    }

    if (lbl_hue_result) {
        lv_label_set_text(lbl_hue_result, tr("Bezig met koppelen...", "Pairing..."));
        lv_refr_now(NULL);
    }

    char token[64] = "";
    char err[128] = "";
    extern int hue_pair(const char * host, char * out_user, size_t out_sz, char * err_msg, size_t err_sz);
    int rc = hue_pair(settings.hue_host, token, sizeof(token), err, sizeof(err));
    if (rc == 0 && token[0]) {
        snprintf(settings.hue_user, sizeof(settings.hue_user), "%s", token);
        settings.hue_enabled = 1;
        settings_save();
        if (lbl_hue_token) {
            char trunc_u[20];
            snprintf(trunc_u, sizeof(trunc_u), "%.12s...", token);
            lv_label_set_text_fmt(lbl_hue_token, tr("Gekoppelde token: %s", "Paired token: %s"), trunc_u);
        }
        if (lbl_hue_result) lv_label_set_text(lbl_hue_result, tr("Succesvol gekoppeld met Hue Bridge!", "Successfully paired with Hue Bridge!"));
        extern int hue_start(void);
        hue_start();
    } else if (rc == 1) {
        if (lbl_hue_result) lv_label_set_text(lbl_hue_result, tr("Druk binnen 30 sec op de Hue bridge-knop en klik nogmaals!", "Press Hue bridge button within 30s and click again!"));
    } else {
        if (lbl_hue_result) lv_label_set_text_fmt(lbl_hue_result, tr("Koppelen mislukt: %s", "Pairing failed: %s"), err[0] ? err : "geen verbinding");
    }
    if (lbl_hue_result) lv_obj_scroll_to_view(lbl_hue_result, LV_ANIM_ON);
}

static void open_hue(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open("Philips Hue", 560);
    int is_t1 = (DISP_VER < 600);
    int y = is_t1 ? 60 : 70;

    lv_obj_t * r_en = panel_row(p, y, tr("Philips Hue inschakelen", "Philips Hue enabled"), NULL);
    row_switch(r_en, settings.hue_enabled, on_hue_enabled_change);
    y += is_t1 ? 72 : 88;

    lv_obj_t * lh = lv_label_create(p);
    lv_obj_set_style_text_color(lh, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lh, SF(22), 0);
    lv_label_set_text(lh, tr("Bridge IP-adres:", "Bridge IP address:"));
    lv_obj_align(lh, LV_ALIGN_TOP_LEFT, SX(4), y + (is_t1 ? 2 : 4));
    ta_hue_host = lv_textarea_create(p); ta_make_numeric(ta_hue_host);
    lv_obj_set_size(ta_hue_host, SX(420), SY(44));
    lv_obj_align(ta_hue_host, LV_ALIGN_TOP_LEFT, SX(260), y);
    lv_textarea_set_one_line(ta_hue_host, true);
    lv_textarea_set_placeholder_text(ta_hue_host, "192.168.1.50");
    lv_textarea_set_text(ta_hue_host, settings.hue_host);
    y += is_t1 ? 50 : 60;

    lbl_hue_token = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_hue_token, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(lbl_hue_token, SF(16), 0);
    if (settings.hue_user[0]) {
        char trunc_u[20];
        snprintf(trunc_u, sizeof(trunc_u), "%.12s...", settings.hue_user);
        lv_label_set_text_fmt(lbl_hue_token, tr("Gekoppelde token: %s", "Paired token: %s"), trunc_u);
    } else {
        lv_label_set_text(lbl_hue_token, tr("Nog niet gekoppeld (geen API-token).", "Not paired yet (no API token)."));
    }
    lv_obj_align(lbl_hue_token, LV_ALIGN_TOP_LEFT, SX(4), y);
    y += is_t1 ? 40 : 50;

    /* Buttons: Koppelen, Testen, Bekijk lampen */
    lv_obj_t * b_pair = lv_btn_create(p);
    lv_obj_set_size(b_pair, SX(210), SY(48));
    lv_obj_align(b_pair, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_set_style_bg_color(b_pair, lv_color_hex(0xc06030), 0);
    lv_obj_add_event_cb(b_pair, on_hue_pair_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lp = lv_label_create(b_pair); lv_label_set_text(lp, tr("Koppelen met Bridge", "Pair with Bridge")); lv_obj_center(lp);

    lv_obj_t * b_test = lv_btn_create(p);
    lv_obj_set_size(b_test, SX(180), SY(48));
    lv_obj_align(b_test, LV_ALIGN_TOP_LEFT, SX(222), y);
    lv_obj_set_style_bg_color(b_test, lv_color_hex(0x2e6e3a), 0);
    lv_obj_add_event_cb(b_test, on_hue_test_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lt = lv_label_create(b_test); lv_label_set_text(lt, tr("Test verbinding", "Test connection")); lv_obj_center(lt);

    lv_obj_t * b_view = lv_btn_create(p);
    lv_obj_set_size(b_view, SX(180), SY(48));
    lv_obj_align(b_view, LV_ALIGN_TOP_LEFT, SX(410), y);
    lv_obj_set_style_bg_color(b_view, lv_color_hex(0x2a4060), 0);
    lv_obj_add_event_cb(b_view, on_hue_view_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lv = lv_label_create(b_view); lv_label_set_text(lv, tr("Bekijk lampen", "View lights")); lv_obj_center(lv);
    y += is_t1 ? 58 : 68;

    lbl_hue_result = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_hue_result, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_hue_result, SF(16), 0);
    lv_label_set_text(lbl_hue_result, "");
    lv_obj_align(lbl_hue_result, LV_ALIGN_TOP_LEFT, SX(4), y);
}

/* ============================ Telegram bot ============================
 * Settings → Telegram: token, on/off, the chat allow-list (approve chats that
 * messaged the bot), push-alert switches and the last commands. The bot runs
 * in telegram.c; this screen only talks to it through telegram_*(). */
static lv_obj_t * tg_lbl_status = NULL;
static lv_obj_t * tg_lbl_token  = NULL;
static lv_obj_t * tg_ta_token   = NULL;
static lv_obj_t * tg_chats_cont = NULL;
static lv_obj_t * tg_lbl_log    = NULL;
static lv_obj_t * tg_lbl_result = NULL;
static unsigned   tg_ui_ver     = 0;
static tg_chat_t  tg_ui_chats[TG_MAX_CHATS];
static int        tg_ui_nchats  = 0;

enum { TG_ACT_ALLOW, TG_ACT_DENY, TG_ACT_ALERTS, TG_ACT_REMOVE };

static void tg_show_token(void) {
    if (!tg_lbl_token) return;
    const char * t = settings.telegram_token;
    if (!t[0]) {
        lv_label_set_text(tg_lbl_token, tr("Nog geen token ingesteld. Maak een bot via @BotFather in Telegram.",
                                           "No token set yet. Create a bot with @BotFather in Telegram."));
        return;
    }
    /* Show only the bot id and the last 4 characters. */
    const char * colon = strchr(t, ':');
    size_t len = strlen(t);
    lv_label_set_text_fmt(tg_lbl_token, tr("Ingestelde token: %.*s:****%s", "Token set: %.*s:****%s"),
                          colon ? (int)(colon - t) : 0, t, len > 4 ? t + len - 4 : "");
}

static void tg_on_enabled(lv_event_t * e) {
    telegram_set_enabled(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}

static void tg_on_save_token(lv_event_t * e) {
    (void)e;
    const char * t = tg_ta_token ? lv_textarea_get_text(tg_ta_token) : "";
    if (!t || !*t || !strchr(t, ':')) {
        if (tg_lbl_result) lv_label_set_text(tg_lbl_result,
            tr("Vul de volledige token in, bv. 123456789:AAH...", "Enter the full token, e.g. 123456789:AAH..."));
        return;
    }
    telegram_set_token(t);
    if (!settings.telegram_enabled) telegram_set_enabled(1);
    lv_textarea_set_text(tg_ta_token, "");
    tg_show_token();
    if (tg_lbl_result) lv_label_set_text(tg_lbl_result,
        tr("Token opgeslagen. Stuur nu /start naar je bot en keur de chat hieronder goed.",
           "Token saved. Now send /start to your bot and approve the chat below."));
}

static void tg_on_alert_sw(lv_event_t * e) {
    int bit = (int)(intptr_t)lv_event_get_user_data(e);
    if (lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED)) settings.telegram_alerts |= bit;
    else                                                          settings.telegram_alerts &= ~bit;
    settings_save();
}

static void tg_on_test(lv_event_t * e) {
    (void)e;
    int n = telegram_send_test();
    if (!tg_lbl_result) return;
    if (n > 0) lv_label_set_text_fmt(tg_lbl_result, tr("Testmelding verstuurd naar %d chat(s).", "Test alert sent to %d chat(s)."), n);
    else       lv_label_set_text(tg_lbl_result, tr("Geen goedgekeurde chat met meldingen aan.", "No approved chat with alerts on."));
}

static void tg_on_chat_btn(lv_event_t * e) {
    int v = (int)(intptr_t)lv_event_get_user_data(e);
    int idx = v / 4, act = v % 4;
    if (idx < 0 || idx >= tg_ui_nchats) return;
    const tg_chat_t * c = &tg_ui_chats[idx];
    switch (act) {
        case TG_ACT_ALLOW:  telegram_chat_set_state(c->id, TG_CHAT_ALLOWED); break;
        case TG_ACT_DENY:   telegram_chat_set_state(c->id, TG_CHAT_DENIED); break;
        case TG_ACT_ALERTS: telegram_chat_set_alerts(c->id, !c->alerts); break;
        case TG_ACT_REMOVE: telegram_chat_remove(c->id); break;
    }
    /* The list is rebuilt by tg_tick() (not here: we're inside one of its buttons). */
}

static lv_obj_t * tg_small_btn(lv_obj_t * parent, const char * txt, uint32_t color, int idx, int act) {
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_size(b, SX(150), SY(46));
    lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
    lv_obj_set_style_radius(b, 10, 0);
    lv_obj_add_event_cb(b, tg_on_chat_btn, LV_EVENT_CLICKED, (void *)(intptr_t)(idx * 4 + act));
    lv_obj_t * l = lv_label_create(b);
    lv_obj_set_style_text_font(l, SF(16), 0);
    lv_label_set_text(l, txt);
    lv_obj_center(l);
    return b;
}

static void tg_build_chats(void) {
    if (!tg_chats_cont) return;
    lv_obj_clean(tg_chats_cont);
    tg_chat_t all[TG_MAX_CHATS];
    int n = telegram_get_chats(all, TG_MAX_CHATS);
    /* Pending first: those are what the user came here for. */
    tg_ui_nchats = 0;
    for (int pass = 0; pass < 3; pass++)
        for (int i = 0; i < n; i++) {
            int want = pass == 0 ? TG_CHAT_PENDING : pass == 1 ? TG_CHAT_ALLOWED : TG_CHAT_DENIED;
            if (all[i].state == want) tg_ui_chats[tg_ui_nchats++] = all[i];
        }

    if (tg_ui_nchats == 0) {
        lv_obj_t * l = lv_label_create(tg_chats_cont);
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(l, SF(16), 0);
        lv_obj_set_width(l, SX(780));
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_label_set_text(l, tr("Nog geen chats. Stuur /start naar je bot in Telegram; de chat verschijnt hier om goed te keuren.",
                                "No chats yet. Send /start to your bot in Telegram; the chat shows up here for approval."));
        return;
    }
    for (int i = 0; i < tg_ui_nchats; i++) {
        const tg_chat_t * c = &tg_ui_chats[i];
        lv_obj_t * row = lv_obj_create(tg_chats_cont);
        lv_obj_set_size(row, SX(800), SY(68));
        lv_obj_set_style_bg_color(row, lv_color_hex(c->state == TG_CHAT_PENDING ? (settings.home_light_mode ? 0xfdecc8 : 0x5a4410) : THEME_ROW_BG), 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_radius(row, 12, 0);
        lv_obj_set_style_pad_all(row, 8, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t * nm = lv_label_create(row);
        lv_obj_set_style_text_color(nm, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(nm, SF(20), 0);
        lv_obj_set_width(nm, SX(410));
        lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
        lv_label_set_text(nm, c->name);
        lv_obj_align(nm, LV_ALIGN_TOP_LEFT, 0, 0);

        const char * st = c->state == TG_CHAT_PENDING ? tr("wacht op goedkeuring", "awaiting approval")
                        : c->state == TG_CHAT_ALLOWED ? (c->alerts ? tr("toegestaan, meldingen aan", "allowed, alerts on")
                                                                   : tr("toegestaan, meldingen uit", "allowed, alerts off"))
                        : tr("geweigerd", "denied");
        lv_obj_t * sub = lv_label_create(row);
        lv_obj_set_style_text_color(sub, lv_color_hex(c->state == TG_CHAT_PENDING ? THEME_WARN_ORANGE : THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(sub, SF(15), 0);
        lv_label_set_text_fmt(sub, "%lld  -  %s", c->id, st);
        lv_obj_align(sub, LV_ALIGN_BOTTOM_LEFT, 0, 0);

        lv_obj_t * b1, * b2;
        if (c->state == TG_CHAT_PENDING) {
            b1 = tg_small_btn(row, tr("Toestaan", "Allow"), 0x2e6e3a, i, TG_ACT_ALLOW);
            b2 = tg_small_btn(row, tr("Weigeren", "Deny"), 0x8a2a2a, i, TG_ACT_DENY);
        } else if (c->state == TG_CHAT_ALLOWED) {
            b1 = tg_small_btn(row, c->alerts ? tr("Meldingen uit", "Alerts off") : tr("Meldingen aan", "Alerts on"),
                              0x2a4060, i, TG_ACT_ALERTS);
            b2 = tg_small_btn(row, tr("Verwijderen", "Remove"), 0x8a2a2a, i, TG_ACT_REMOVE);
        } else {
            b1 = tg_small_btn(row, tr("Toestaan", "Allow"), 0x2e6e3a, i, TG_ACT_ALLOW);
            b2 = tg_small_btn(row, tr("Verwijderen", "Remove"), 0x8a2a2a, i, TG_ACT_REMOVE);
        }
        lv_obj_align(b2, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_align_to(b1, b2, LV_ALIGN_OUT_LEFT_MID, -SX(8), 0);
    }
}

static void tg_build_log(void) {
    if (!tg_lbl_log) return;
    tg_log_t log[TG_LOG_MAX];
    int n = telegram_get_log(log, TG_LOG_MAX);
    if (n == 0) {
        lv_label_set_text(tg_lbl_log, tr("Nog geen berichten ontvangen.", "No messages received yet."));
        return;
    }
    char buf[TG_LOG_MAX * 160];
    size_t o = 0;
    for (int i = 0; i < n && o < sizeof buf; i++) {
        struct tm tm;
        localtime_r(&log[i].t, &tm);
        o += (size_t)snprintf(buf + o, sizeof buf - o, "%s%02d:%02d  %s: %s  (%s)",
                              i ? "\n" : "", tm.tm_hour, tm.tm_min, log[i].who, log[i].text, log[i].result);
    }
    lv_label_set_text(tg_lbl_log, buf);
}

static void tg_tick(void) {
    if (tg_lbl_status) {
        char s[160];
        telegram_status(s, sizeof s);
        if (strcmp(lv_label_get_text(tg_lbl_status), s) != 0) lv_label_set_text(tg_lbl_status, s);
    }
    unsigned v = telegram_version();
    if (v != tg_ui_ver) {
        tg_ui_ver = v;
        tg_build_chats();
        tg_build_log();
    }
}

static void tg_on_modal_delete(lv_event_t * e) {
    (void)e;
    tg_lbl_status = tg_lbl_token = tg_ta_token = tg_chats_cont = tg_lbl_log = tg_lbl_result = NULL;
}

static lv_obj_t * tg_section_label(lv_obj_t * parent, const char * txt) {
    lv_obj_t * l = lv_label_create(parent);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(22), 0);
    lv_obj_set_style_pad_top(l, SY(10), 0);
    lv_label_set_text(l, txt);
    return l;
}

static void tg_alert_row(lv_obj_t * parent, const char * txt, int bit) {
    lv_obj_t * row = lv_obj_create(parent);
    lv_obj_set_size(row, SX(800), SY(56));
    lv_obj_set_style_bg_color(row, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_radius(row, 12, 0);
    lv_obj_set_style_pad_hor(row, 12, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * l = lv_label_create(row);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(20), 0);
    lv_label_set_text(l, txt);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t * sw = lv_switch_create(row);
    lv_obj_set_size(sw, SX(64), SY(30));
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, 0, 0);
    if (settings.telegram_alerts & bit) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, tg_on_alert_sw, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)bit);
}

static void open_telegram_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open("Telegram", 900);
    lv_obj_add_event_cb(p, tg_on_modal_delete, LV_EVENT_DELETE, NULL);
    int is_t1 = (DISP_VER < 600);
    int y = is_t1 ? 60 : 70;

    lv_obj_t * r_en = panel_row(p, y, tr("Telegram-bot inschakelen", "Telegram bot enabled"), NULL);
    row_switch(r_en, settings.telegram_enabled, tg_on_enabled);
    y += is_t1 ? 72 : 88;

    tg_lbl_status = lv_label_create(p);
    lv_obj_set_style_text_color(tg_lbl_status, lv_color_hex(THEME_ACCENT_BLUE), 0);
    lv_obj_set_style_text_font(tg_lbl_status, SF(18), 0);
    lv_obj_set_width(tg_lbl_status, SX(780));
    lv_label_set_long_mode(tg_lbl_status, LV_LABEL_LONG_WRAP);
    lv_label_set_text(tg_lbl_status, "");
    lv_obj_align(tg_lbl_status, LV_ALIGN_TOP_LEFT, SX(4), y);
    y += is_t1 ? 32 : 40;

    lv_obj_t * lh = lv_label_create(p);
    lv_obj_set_style_text_color(lh, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lh, SF(22), 0);
    lv_label_set_text(lh, tr("Bot-token:", "Bot token:"));
    lv_obj_align(lh, LV_ALIGN_TOP_LEFT, SX(4), y + (is_t1 ? 2 : 4));
    tg_ta_token = lv_textarea_create(p);
    lv_obj_set_size(tg_ta_token, SX(440), SY(44));
    lv_obj_align(tg_ta_token, LV_ALIGN_TOP_LEFT, SX(170), y);
    lv_textarea_set_one_line(tg_ta_token, true);
    lv_textarea_set_max_length(tg_ta_token, 63);
    lv_textarea_set_placeholder_text(tg_ta_token, "123456789:AAH...");
    lv_obj_t * b_save = lv_btn_create(p);
    lv_obj_set_size(b_save, SX(180), SY(44));
    lv_obj_align(b_save, LV_ALIGN_TOP_LEFT, SX(620), y);
    lv_obj_set_style_bg_color(b_save, lv_color_hex(0x2e6e3a), 0);
    lv_obj_add_event_cb(b_save, tg_on_save_token, LV_EVENT_CLICKED, NULL);
    lv_obj_t * ls = lv_label_create(b_save); lv_obj_set_style_text_font(ls, SF(20), 0);
    lv_label_set_text(ls, tr("Opslaan", "Save")); lv_obj_center(ls);
    y += is_t1 ? 50 : 58;

    tg_lbl_token = lv_label_create(p);
    lv_obj_set_style_text_color(tg_lbl_token, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(tg_lbl_token, SF(16), 0);
    lv_obj_set_width(tg_lbl_token, SX(780));
    lv_label_set_long_mode(tg_lbl_token, LV_LABEL_LONG_WRAP);
    lv_obj_align(tg_lbl_token, LV_ALIGN_TOP_LEFT, SX(4), y);
    tg_show_token();
    y += is_t1 ? 28 : 34;

    tg_lbl_result = lv_label_create(p);
    lv_obj_set_style_text_color(tg_lbl_result, lv_color_hex(THEME_WARN_ORANGE), 0);
    lv_obj_set_style_text_font(tg_lbl_result, SF(16), 0);
    lv_obj_set_width(tg_lbl_result, SX(780));
    lv_label_set_long_mode(tg_lbl_result, LV_LABEL_LONG_WRAP);
    lv_label_set_text(tg_lbl_result, "");
    lv_obj_align(tg_lbl_result, LV_ALIGN_TOP_LEFT, SX(4), y);
    y += is_t1 ? 26 : 32;

    /* Everything below grows with the chat list, so it lives in one
     * flex column instead of fixed y offsets. */
    lv_obj_t * flow = lv_obj_create(p);
    lv_obj_remove_style_all(flow);
    lv_obj_set_width(flow, SX(810));
    lv_obj_set_height(flow, LV_SIZE_CONTENT);
    lv_obj_align(flow, LV_ALIGN_TOP_LEFT, 0, y);
    lv_obj_set_flex_flow(flow, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(flow, SY(8), 0);
    lv_obj_set_style_pad_left(flow, SX(4), 0);
    lv_obj_clear_flag(flow, LV_OBJ_FLAG_SCROLLABLE);

    tg_section_label(flow, tr("Chats", "Chats"));
    tg_chats_cont = lv_obj_create(flow);
    lv_obj_remove_style_all(tg_chats_cont);
    lv_obj_set_width(tg_chats_cont, SX(805));
    lv_obj_set_height(tg_chats_cont, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(tg_chats_cont, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(tg_chats_cont, SY(6), 0);
    lv_obj_clear_flag(tg_chats_cont, LV_OBJ_FLAG_SCROLLABLE);

    tg_section_label(flow, tr("Meldingen", "Alerts"));
    tg_alert_row(flow, tr("Ketelstoring (OpenTherm)", "Boiler fault (OpenTherm)"), TG_ALERT_BOILER);
    tg_alert_row(flow, tr("Lage waterdruk (< 0,8 bar)", "Low water pressure (< 0.8 bar)"), TG_ALERT_PRESSURE);
    tg_alert_row(flow, tr("Thermostaat niet bereikbaar", "Thermostat unreachable"), TG_ALERT_OFFLINE);
    lv_obj_t * b_test = lv_btn_create(flow);
    lv_obj_set_size(b_test, SX(260), SY(46));
    lv_obj_set_style_bg_color(b_test, lv_color_hex(0x2a4060), 0);
    lv_obj_add_event_cb(b_test, tg_on_test, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lt = lv_label_create(b_test); lv_label_set_text(lt, tr("Testmelding sturen", "Send test alert")); lv_obj_center(lt);

    tg_section_label(flow, tr("Laatste berichten", "Recent messages"));
    tg_lbl_log = lv_label_create(flow);
    lv_obj_set_style_text_color(tg_lbl_log, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(tg_lbl_log, SF(16), 0);
    lv_obj_set_width(tg_lbl_log, SX(790));
    lv_label_set_long_mode(tg_lbl_log, LV_LABEL_LONG_WRAP);

    lv_obj_t * hint = lv_label_create(flow);
    lv_obj_set_style_text_color(hint, lv_color_hex(THEME_TEXT_MUTED), 0);
    lv_obj_set_style_text_font(hint, SF(15), 0);
    lv_obj_set_width(hint, SX(790));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_label_set_text(hint, tr("Commando's zijn gelijk aan ToonBot: /info, /energie, /prog_c|t|s|w, /auto_a|u, /therm_xx. "
                               "Gebruik ToonBot en deze bot niet tegelijk met dezelfde token.",
                               "Commands match ToonBot: /info, /energie, /prog_c|t|s|w, /auto_a|u, /therm_xx. "
                               "Don't run ToonBot and this bot on the same token."));

    tg_ui_ver = telegram_version() - 1;   /* force the first build */
    tg_tick();
    modal_tick_fn = tg_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 1000, NULL);
}

/* Open Settings → Telegram directly (sim renders; future inbox deep link).
 * Returns the modal's scrollable body. */
lv_obj_t * screen_settings_open_telegram(void) {
    open_telegram_modal(NULL);
    return cur_modal;
}

/* Boiler on another Toon (boiler_remote.h): this Toon decides when to heat,
 * the Toon wired to the boiler is set to the "on" / "off" setpoint. */
static lv_obj_t * ta_br_host, * ta_br_on, * ta_br_off, * ta_br_sender, * lbl_br_status, * lbl_br_msg;
static void br_tick(void) {
    if (!lbl_br_status) return;
    boiler_remote_status_t st;
    boiler_remote_status(&st);
    char b[420];
    int o = 0;
    if (st.configured) {
        o += snprintf(b + o, sizeof b - o, "%s %s\n", tr("Eigen warmtevraag:", "Own heat demand:"),
                      st.demand < 0 ? "?" : st.demand ? tr("ja", "yes") : tr("nee", "no"));
        if (st.last_sent)
            o += snprintf(b + o, sizeof b - o, "%s %.1f°C (%lds %s)%s\n", tr("Ketel-Toon gezet op", "Boiler Toon set to"),
                          st.sent_setpoint / 100.0, (long)(time(NULL) - st.last_sent), tr("geleden", "ago"),
                          st.reachable ? "" : tr(" - niet bereikbaar", " - not reachable"));
        if (st.reachable && st.remote_temp > -90)
            o += snprintf(b + o, sizeof b - o, "%s %.1f°C, %s %s\n", tr("Ketel-Toon: kamer", "Boiler Toon: room"),
                          st.remote_temp, tr("brander", "burner"),
                          st.remote_burner == 1 || st.remote_burner == 3 ? tr("aan", "on") : tr("uit", "off"));
        if (st.reachable)
            o += snprintf(b + o, sizeof b - o, "%s\n", st.remote_freetoon
                          ? tr("Vangnet actief (FreeToon op de ketel-Toon).", "Safety net on (FreeToon on the boiler Toon).")
                          : tr("Geen vangnet: op de ketel-Toon draait geen FreeToon.", "No safety net: the boiler Toon does not run FreeToon."));
        if (st.error[0]) o += snprintf(b + o, sizeof b - o, "%s\n", st.error);
    }
    if (st.hb_last)
        o += snprintf(b + o, sizeof b - o, "%s %s (%lds %s)%s",
                      tr("Deze Toon wordt aangestuurd door", "This Toon is driven by"), st.hb_from,
                      (long)(time(NULL) - st.hb_last), tr("geleden", "ago"),
                      st.hb_tripped ? tr(" - stil: veilig setpoint gezet", " - silent: safe setpoint set") : "");
    if (!o) snprintf(b, sizeof b, "%s", tr("Uit.", "Off."));
    ui_label_set_text(lbl_br_status, b);
}
static int br_parse_c(lv_obj_t * ta, int dflt) {
    const char * t = lv_textarea_get_text(ta);
    if (!t || !t[0]) return dflt;
    char buf[16];
    snprintf(buf, sizeof buf, "%s", t);
    for (char * p = buf; *p; p++) if (*p == ',') *p = '.';
    double v = atof(buf);
    int c = (int)(v * 100 + (v >= 0 ? 0.5 : -0.5));
    return (c >= 600 && c <= 3000) ? c : -1;
}
static void on_br_save(lv_event_t * e) {
    (void)e;
    const char * h = lv_textarea_get_text(ta_br_host);
    char host[64];
    snprintf(host, sizeof host, "%s", h ? h : "");
    if (host[0] && !boiler_remote_host_ok(host)) {
        lv_label_set_text(lbl_br_msg, tr("Ongeldig adres.", "Invalid address."));
        return;
    }
    const char * sd = lv_textarea_get_text(ta_br_sender);
    char sender[64];
    snprintf(sender, sizeof sender, "%s", sd ? sd : "");
    struct in_addr sa;
    if (sender[0] && inet_pton(AF_INET, sender, &sa) != 1) {
        lv_label_set_text(lbl_br_msg, tr("Kamer-Toon: vul een IP-adres in (bijv. 192.168.1.20).",
                                         "Room Toon: enter an IP address (e.g. 192.168.1.20)."));
        return;
    }
    int on = br_parse_c(ta_br_on, 3000), off = br_parse_c(ta_br_off, 600);
    if (on < 0 || off < 0 || off >= on) {
        lv_label_set_text(lbl_br_msg, tr("Setpoints tussen 6 en 30°C, aan hoger dan uit.",
                                         "Setpoints between 6 and 30°C, on above off."));
        return;
    }
    snprintf(settings.boiler_remote_host, sizeof settings.boiler_remote_host, "%s", host);
    settings.boiler_remote_on = on;
    settings.boiler_remote_off = off;
    snprintf(settings.boiler_remote_sender, sizeof settings.boiler_remote_sender, "%s", sender);
    settings_save();
    lv_label_set_text(lbl_br_msg, host[0] ? tr("Opgeslagen. De ketel-Toon wordt binnen enkele seconden aangestuurd.",
                                               "Saved. The boiler Toon is driven within seconds.")
                                          : tr("Opgeslagen: uit.", "Saved: off."));
}
static lv_obj_t * br_ta(lv_obj_t * p, const char * label, const char * val, int y, int w) {
    lv_obj_t * l = lv_label_create(p);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(22), 0);
    lv_label_set_text(l, label);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_t * ta = lv_textarea_create(p); ta_make_numeric(ta);
    lv_obj_set_size(ta, w, SY(44));
    lv_obj_align(ta, LV_ALIGN_TOP_LEFT, SX(290), y - 4);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_text(ta, val);
    return ta;
}
static void open_boiler_remote_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Ketel via andere Toon", "Boiler via another Toon"), 540);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;
    lv_obj_t * hint = lv_label_create(p);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x88aabb), 0);
    lv_obj_set_style_text_font(hint, SF(16), 0);
    lv_obj_set_width(hint, SX(790));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_label_set_text(hint, tr("Hangt de ketel aan een andere Toon (bijvoorbeeld in een koude ruimte)? Vul op de kamer-Toon het "
                               "IP van de ketel-Toon in: de kamer-Toon bepaalt dan wanneer er gestookt wordt en zet de ketel-Toon "
                               "op het aan- of uit-setpoint, met zijn programma uit. Draait er FreeToon op de ketel-Toon, dan valt "
                               "die na 15 minuten zonder bericht terug op het uit-setpoint. Op de ketel-Toon het IP van de "
                               "kamer-Toon invullen: nodig als de ketel-Toon ReToon draait. Leeg = uit.",
                               "Is the boiler wired to another Toon (e.g. in a cold room)? On the room Toon, enter the boiler "
                               "Toon's IP: the room Toon then decides when to heat and sets the boiler Toon to the on or off "
                               "setpoint, its programme off. With FreeToon on the boiler Toon, it falls back to the off setpoint "
                               "after 15 minutes without word. On the boiler Toon, enter the room Toon's IP: needed when the "
                               "boiler Toon runs ReToon. Empty = off."));
    lv_obj_align(hint, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_update_layout(hint);
    y += lv_obj_get_height(hint) + 24;
    char on[16], off[16];
    snprintf(on, sizeof on, "%.1f", settings.boiler_remote_on / 100.0);
    snprintf(off, sizeof off, "%.1f", settings.boiler_remote_off / 100.0);
    ta_br_host = br_ta(p, tr("IP van de ketel-Toon:", "Boiler Toon IP:"), settings.boiler_remote_host, y, SX(300)); y += 62;
    ta_br_on   = br_ta(p, tr("Aan-setpoint (°C):", "On setpoint (°C):"), on, y, SX(140)); y += 62;
    ta_br_off  = br_ta(p, tr("Uit-setpoint (°C):", "Off setpoint (°C):"), off, y, SX(140)); y += 62;
    ta_br_sender = br_ta(p, tr("IP van de kamer-Toon:", "Room Toon IP:"), settings.boiler_remote_sender, y, SX(300)); y += 66;

    lv_obj_t * btn = lv_btn_create(p);
    lv_obj_set_size(btn, (DISP_VER < 600 ? 160 : SX(180)), SY(50));
    lv_obj_align(btn, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x3a6090), 0);
    lv_obj_add_event_cb(btn, on_br_save, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bl = lv_label_create(btn);
    lv_label_set_text(bl, tr("Opslaan", "Save"));
    lv_obj_set_style_text_color(bl, lv_color_hex(0xffffff), 0);
    lv_obj_center(bl);
    lbl_br_msg = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_br_msg, lv_color_hex(0xfbbf24), 0);
    lv_obj_set_style_text_font(lbl_br_msg, SF(16), 0);
    lv_obj_set_width(lbl_br_msg, SX(560));
    lv_label_set_long_mode(lbl_br_msg, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_br_msg, "");
    lv_obj_align(lbl_br_msg, LV_ALIGN_TOP_LEFT, SX(210), y + 4);
    y += 70;

    lbl_br_status = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_br_status, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_br_status, SF(18), 0);
    lv_obj_set_width(lbl_br_status, SX(790));
    lv_label_set_long_mode(lbl_br_status, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_br_status, "");
    lv_obj_align(lbl_br_status, LV_ALIGN_TOP_LEFT, SX(4), y);
    br_tick();
    modal_tick_fn = br_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 1000, NULL);
}

/* Client mode: this Toon mirrors a master Toon over its PWA API.
 * "Toepassen" with client mode on first checks the master (address, and its
 * web login with the user / password typed here) in a thread; only when it
 * answers is the setting saved and the UI restarted, else the reason shows. */
static lv_obj_t * lbl_client_status = NULL, * btn_client_apply = NULL;
static volatile int client_check_state = 0;   /* 0 idle, 1 running, 2 done */
static int  client_check_rc = 0;
static char client_check_msg[200];
static char client_check_host[64], client_check_user[64], client_check_pass[64];

static void client_apply_save(void);

static void * client_check_thread(void * a) {
    (void)a;
    char msg[200];
    int rc = client_link_check_master(client_check_host, client_check_user, client_check_pass,
                                      msg, sizeof msg);
    snprintf(client_check_msg, sizeof client_check_msg, "%s", msg);
    client_check_rc = rc;
    client_check_state = 2;
    return NULL;
}

static void client_check_tick(void) {
    if (client_check_state != 2 || !lbl_client_status) return;
    client_check_state = 0;
    int ok = client_check_rc == CL_CHECK_OK || client_check_rc == CL_CHECK_STOCK;
    lv_obj_set_style_text_color(lbl_client_status, lv_color_hex(ok ? 0x66cc88 : 0xff6655), 0);
    lv_label_set_text(lbl_client_status, client_check_msg);
    lv_obj_scroll_to_view(lbl_client_status, LV_ANIM_ON);
    if (btn_client_apply) lv_obj_clear_state(btn_client_apply, LV_STATE_DISABLED);
    fprintf(stderr, "[settings] client mode check: %s\n", client_check_msg);
    if (ok) client_apply_save();
}

static void on_client_apply(lv_event_t * e) {
    (void)e;
    int on = sw_client ? lv_obj_has_state(sw_client, LV_STATE_CHECKED) : settings.client_mode;
    if (!on || !ta_master || !lbl_client_status) { client_apply_save(); return; }
    if (client_check_state == 1) return;                /* already checking */
    const char * h = lv_textarea_get_text(ta_master);
    const char * u = ta_master_user ? lv_textarea_get_text(ta_master_user) : "";
    const char * pw = ta_master_pass ? lv_textarea_get_text(ta_master_pass) : "";
    snprintf(client_check_host, sizeof client_check_host, "%s", h ? h : "");
    snprintf(client_check_user, sizeof client_check_user, "%s", (u && *u) ? u : "admin");
    snprintf(client_check_pass, sizeof client_check_pass, "%s", pw ? pw : "");
    lv_obj_set_style_text_color(lbl_client_status, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_text(lbl_client_status, tr("Master controleren...", "Checking the master..."));
    lv_obj_scroll_to_view(lbl_client_status, LV_ANIM_ON);
    if (btn_client_apply) lv_obj_add_state(btn_client_apply, LV_STATE_DISABLED);
    client_check_state = 1;
    pthread_t t;
    if (pthread_create(&t, NULL, client_check_thread, NULL) == 0) {
        pthread_detach(t);
    } else {                                            /* no thread: save as before */
        client_check_state = 0;
        if (btn_client_apply) lv_obj_clear_state(btn_client_apply, LV_STATE_DISABLED);
        client_apply_save();
    }
}

static void client_apply_save(void) {
    if (sw_client) settings.client_mode = lv_obj_has_state(sw_client, LV_STATE_CHECKED) ? 1 : 0;
    if (ta_master) {
        const char * h = lv_textarea_get_text(ta_master);
        snprintf(settings.master_host, sizeof settings.master_host, "%s", h ? h : "");
    }
    if (ta_master_user) {
        const char * u = lv_textarea_get_text(ta_master_user);
        snprintf(settings.master_web_user, sizeof settings.master_web_user, "%s", (u && *u) ? u : "admin");
    }
    if (ta_master_pass) {
        const char * pw = lv_textarea_get_text(ta_master_pass);
        snprintf(settings.master_web_pass, sizeof settings.master_web_pass, "%s", pw ? pw : "");
    }
    settings_save();
    open_restart_confirm(NULL);   /* takes effect after a UI restart */
}
static void open_client_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Clientmodus", "Client mode"), 470);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;

    lv_obj_t * r = panel_row(p, y, tr("Clientmodus (een master-Toon spiegelen)", "Client mode (mirror a master Toon)"), NULL);
    sw_client = row_switch(r, settings.client_mode, NULL);
    y += 90;

    lv_obj_t * lbl = lv_label_create(p);
    lv_obj_set_style_text_color(lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl, SF(22), 0);
    lv_label_set_text(lbl, tr("Master-IP:", "Master IP:"));
    lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_master = lv_textarea_create(p); ta_make_numeric(ta_master);
    lv_obj_set_size(ta_master, SX(400), SY(44));
    lv_obj_align(ta_master, LV_ALIGN_TOP_LEFT, SX(200), y - 4);
    lv_textarea_set_one_line(ta_master, true);
    lv_textarea_set_text(ta_master, settings.master_host);
    y += 64;

    /* The master's web login (its Settings > Webtoegang), if it has one. */
    lv_obj_t * lu = lv_label_create(p);
    lv_obj_set_style_text_color(lu, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lu, SF(22), 0);
    lv_label_set_text(lu, tr("Web-gebruiker:", "Web user:"));
    lv_obj_align(lu, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_master_user = lv_textarea_create(p);
    lv_obj_set_size(ta_master_user, SX(400), SY(44));
    lv_obj_align(ta_master_user, LV_ALIGN_TOP_LEFT, SX(200), y - 4);
    lv_textarea_set_one_line(ta_master_user, true);
    lv_textarea_set_text(ta_master_user, settings.master_web_user);
    y += 60;

    lv_obj_t * lpw = lv_label_create(p);
    lv_obj_set_style_text_color(lpw, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lpw, SF(22), 0);
    lv_label_set_text(lpw, tr("Web-wachtw.:", "Web password:"));
    lv_obj_align(lpw, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_master_pass = lv_textarea_create(p);
    lv_obj_set_size(ta_master_pass, SX(400), SY(44));
    lv_obj_align(ta_master_pass, LV_ALIGN_TOP_LEFT, SX(200), y - 4);
    lv_textarea_set_one_line(ta_master_pass, true);
    lv_textarea_set_password_mode(ta_master_pass, true);
    lv_textarea_set_text(ta_master_pass, settings.master_web_pass);
    y += 64;

    lv_obj_t * lnote = lv_label_create(p);
    lv_obj_set_style_text_color(lnote, lv_color_hex(0x88aabb), 0);
    lv_obj_set_style_text_font(lnote, SF(16), 0);
    lv_label_set_text(lnote, tr("Gebruiker en wachtwoord van Webtoegang op de master (leeg als die geen login heeft).",
                                "User and password of Web Access on the master (empty if it has no login)."));
    lv_obj_align(lnote, LV_ALIGN_TOP_LEFT, SX(4), y);
    y += 40;

    lv_obj_t * hint = lv_label_create(p);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x88aabb), 0);
    lv_obj_set_style_text_font(hint, SF(18), 0);
    lv_label_set_text(hint,
        tr("Deze Toon wordt een alleen-weergave-slave: hij toont de thermostaat/\n"
           "ketel/lucht/gordijnen van de master en stuurt bediening terug, zonder\n"
           "lokale sensoren of integraties. Voer het IP van de master-Toon in\n"
           "(een Android-tablet kan in plaats daarvan http://<master>:10081 openen).",
           "This Toon becomes a display-only slave: it shows the master's\n"
           "thermostat/boiler/air/curtains and sends control back to it, with\n"
           "no local sensors or integrations. Enter the master Toon's IP\n"
           "(an Android tablet can instead just open http://<master>:10081 )."));
    lv_obj_align(hint, LV_ALIGN_TOP_LEFT, SX(4), y);
    y += 110;

    lv_obj_t * btn = lv_btn_create(p);
    lv_obj_set_size(btn, (DISP_VER < 600 ? 230 : SX(240)), SY(50));
    lv_obj_align(btn, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x3a6090), 0);
    lv_obj_add_event_cb(btn, on_client_apply, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bl = lv_label_create(btn);
    lv_label_set_text(bl, tr("Toepassen & herstarten", "Apply & restart"));
    lv_obj_set_style_text_color(bl, lv_color_hex(0xffffff), 0);
    lv_obj_center(bl);
    btn_client_apply = btn;

    /* the master check's result, next to the button */
    lbl_client_status = lv_label_create(p);
    lv_obj_set_style_text_font(lbl_client_status, SF(18), 0);
    lv_obj_set_width(lbl_client_status, SX(780));
    lv_label_set_long_mode(lbl_client_status, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_client_status, "");
    lv_obj_align(lbl_client_status, LV_ALIGN_TOP_LEFT, SX(4), y + SY(60));
    client_check_state = 0;
    modal_tick_fn = client_check_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 300, NULL);
}

/* Auto-rotate: page-2 slot 1 cycles through the checked integrations. */
static int rotate_member_is_checked(const char * id) {
    char wrap[300];
    snprintf(wrap, sizeof wrap, ",%s,", settings.tile_rotate_members);
    char needle[52];
    snprintf(needle, sizeof needle, ",%s,", id);
    return strstr(wrap, needle) != NULL;
}
static void on_rotate_apply(lv_event_t * e) {
    (void)e;
    if (sw_rotate) settings.tile_rotate_enabled = lv_obj_has_state(sw_rotate, LV_STATE_CHECKED) ? 1 : 0;
    if (ta_rotate_secs) {
        int v = atoi(lv_textarea_get_text(ta_rotate_secs));
        settings.tile_rotate_seconds = v < 3 ? 3 : (v > 120 ? 120 : v);
    }
    char buf[256] = ""; int first = 1;
    for (int i = 0; i < rotate_cb_count; i++) {
        if (rotate_cb[i] && lv_obj_has_state(rotate_cb[i], LV_STATE_CHECKED)) {
            if (!first) strncat(buf, ",", sizeof buf - strlen(buf) - 1);
            strncat(buf, rotate_cb_id[i], sizeof buf - strlen(buf) - 1);
            first = 0;
        }
    }
    snprintf(settings.tile_rotate_members, sizeof settings.tile_rotate_members, "%s", buf);
    settings_save();
}
static lv_obj_t * marketplace_button(lv_obj_t * parent);   /* defined below */

/* Add one rotate-member checkbox (id + label) to the scroll container. */
static void rotate_add_cb(lv_obj_t * sc, const char * id, const char * label, int * cy) {
    if (rotate_cb_count >= 16) return;
    lv_obj_t * cb = lv_checkbox_create(sc);
    lv_checkbox_set_text(cb, label);
    lv_obj_set_style_text_font(cb, SF(22), 0);
    lv_obj_set_style_text_color(cb, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(cb, LV_ALIGN_TOP_LEFT, SX(6), *cy);
    if (rotate_member_is_checked(id)) lv_obj_add_state(cb, LV_STATE_CHECKED);
    rotate_cb[rotate_cb_count] = cb;
    snprintf(rotate_cb_id[rotate_cb_count], 48, "%s", id);
    rotate_cb_count++;
    *cy += (DISP_VER < 600) ? 44 : 50;
}

static void open_rotate_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Tegel automatisch wisselen", "Auto-rotate tile"), 540);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_bottom(p, 0, 0);

    int is_t1 = (DISP_VER < 600);
    int y = is_t1 ? 60 : 70;

    lv_obj_t * r = panel_row(p, y, tr("Inhoud pagina-2 slot 1 wisselen", "Rotate page-2 slot 1 content"), NULL);
    sw_rotate = row_switch(r, settings.tile_rotate_enabled, NULL);
    y += is_t1 ? 70 : 86;

    lv_obj_t * lbl = lv_label_create(p);
    lv_obj_set_style_text_color(lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl, SF(22), 0);
    lv_label_set_text(lbl, tr("Interval (s):", "Interval (s):"));
    lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_rotate_secs = lv_textarea_create(p);
    ta_make_numeric(ta_rotate_secs);
    lv_obj_set_size(ta_rotate_secs, SX(160), SY(44));
    lv_obj_align(ta_rotate_secs, LV_ALIGN_TOP_LEFT, SX(200), y - 4);
    lv_textarea_set_one_line(ta_rotate_secs, true);
    lv_textarea_set_accepted_chars(ta_rotate_secs, "0123456789");
    char sbuf[8]; snprintf(sbuf, sizeof sbuf, "%d", settings.tile_rotate_seconds);
    lv_textarea_set_text(ta_rotate_secs, sbuf);
    y += is_t1 ? 48 : 58;

    rotate_cb_count = 0;

    lv_obj_t * pick = lv_label_create(p);
    lv_obj_set_style_text_color(pick, lv_color_hex(0x88aabb), 0);
    lv_obj_set_style_text_font(pick, SF(18), 0);
    lv_label_set_text(pick, tr("Wissel tussen:", "Cycle through:"));
    lv_obj_align(pick, LV_ALIGN_TOP_LEFT, SX(4), y);
    y += is_t1 ? 28 : 34;

    int h = SY(540);
    int sc_bottom = h - (is_t1 ? 78 : 98);
    int sc_h = sc_bottom - y;
    if (sc_h < 60) sc_h = 60;

    lv_obj_t * sc = lv_obj_create(p);
    lv_obj_set_size(sc, SX(820), sc_h);
    lv_obj_align(sc, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_set_style_bg_opa(sc, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(sc, 0, 0);
    lv_obj_set_style_clip_corner(sc, true, 0);
    lv_obj_set_style_pad_all(sc, 0, 0);
    lv_obj_set_style_pad_left(sc, SX(4), 0);
    lv_obj_set_style_pad_top(sc, 4, 0);
    lv_obj_set_style_pad_bottom(sc, 4, 0);
    lv_obj_set_scroll_dir(sc, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(sc, LV_SCROLLBAR_MODE_AUTO);
    int cy = 0;

    /* Built-in local integrations that are switched on and the installed marketplace apps (by
     * their own name), in one alphabetical list. */
    struct { const char * id, * label; } rl[32 + MAX_INSTALLED_INTEGRATIONS];
    int nr = 0;
    int nl = tile_slots_local_count();
    for (int i = 0; i < nl && nr < 32; i++)
        if (tile_slots_local_enabled(i)) { rl[nr].id = tile_slots_local_id(i); rl[nr].label = tile_slots_local_label(i); nr++; }
    int ni = tile_slots_integration_count();
    for (int i = 0; i < ni; i++) {
        const integration_meta_t * im = tile_slots_integration_at(i);
        if (im) { rl[nr].id = im->id; rl[nr].label = tile_slots_integration_name(im); nr++; }
    }
    for (int i = 1; i < nr; i++)
        for (int k = i; k > 0 && strcasecmp(rl[k - 1].label, rl[k].label) > 0; k--) {
            const char * t = rl[k].id; rl[k].id = rl[k - 1].id; rl[k - 1].id = t;
            t = rl[k].label; rl[k].label = rl[k - 1].label; rl[k - 1].label = t;
        }
    for (int i = 0; i < nr; i++) rotate_add_cb(sc, rl[i].id, rl[i].label, &cy);

    if (rotate_cb_count == 0) {
        lv_obj_t * m = lv_label_create(sc);
        lv_obj_set_style_text_color(m, lv_color_hex(0x88aabb), 0);
        lv_obj_set_style_text_font(m, SF(18), 0);
        lv_obj_set_width(m, SX(780));
        lv_label_set_long_mode(m, LV_LABEL_LONG_WRAP);
        lv_label_set_text(m, tr("Geen integraties aan. Zet ze aan bij Integraties, of installeer er een uit de Marketplace.", "No integrations on. Enable them under Integrations, or install one from the Marketplace."));
    }

    /* Remark pointing at the marketplace for more, placed above bottom buttons */
    lv_obj_t * note = lv_label_create(p);
    lv_obj_set_style_text_color(note, lv_color_hex(0x88aabb), 0);
    lv_obj_set_style_text_font(note, SF(18), 0);
    lv_obj_set_width(note, SX(800));
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
    lv_label_set_text(note, tr("Meer integraties vind je in de Marketplace.", "Find more integrations in the Marketplace."));
    lv_obj_align(note, LV_ALIGN_BOTTOM_LEFT, SX(16), SY(-66));

    lv_obj_t * btn = lv_btn_create(p);
    lv_obj_set_size(btn, SX(160), SY(50));
    lv_obj_align(btn, LV_ALIGN_BOTTOM_LEFT, SX(16), SY(-8));
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x3a6090), 0);
    lv_obj_add_event_cb(btn, on_rotate_apply, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bl = lv_label_create(btn); lv_label_set_text(bl, tr("Toepassen", "Apply"));
    lv_obj_set_style_text_color(bl, lv_color_hex(0xffffff), 0); lv_obj_center(bl);

    marketplace_button(p);   /* bottom-right → opens the Marketplace screen */
}

/* Bluetooth-sensoren (ReToon, Toon 2): built per open. */
static void open_ble(lv_event_t * e) {
    (void)e;
    ui_push_owned(screen_ble_create());
}

/* WiFi tile-tap: push the WiFi scan/connect/status screen. */
static void open_wifi(lv_event_t * e) {
    (void)e;
    ui_push(screen_wifi_create());
}

/* Newsreader: enable + RSS feed URL. */
static void news_feeds_rebuild(void);   /* defined below */
static void on_news_apply(lv_event_t * e) {
    (void)e;
    if (sw_news) settings.news_enabled = lv_obj_has_state(sw_news, LV_STATE_CHECKED) ? 1 : 0;
    if (ta_news_url) {
        const char * raw = lv_textarea_get_text(ta_news_url);
        if (raw && raw[0]) {
            while (*raw == ' ' || *raw == '\t' || *raw == '\r' || *raw == '\n') raw++;
            char u[300];
            size_t len = strlen(raw);
            while (len > 0 && (raw[len - 1] == ' ' || raw[len - 1] == '\t' || raw[len - 1] == '\r' || raw[len - 1] == '\n'))
                len--;
            if (len >= sizeof(u)) len = sizeof(u) - 1;
            memcpy(u, raw, len);
            u[len] = 0;
            if (u[0]) {
                if (settings.news_rss_url[0])
                    strncat(settings.news_rss_url, "\n",
                            sizeof settings.news_rss_url - strlen(settings.news_rss_url) - 1);
                strncat(settings.news_rss_url, u,
                        sizeof settings.news_rss_url - strlen(settings.news_rss_url) - 1);
                lv_textarea_set_text(ta_news_url, "");
                news_feeds_rebuild();
            }
        }
    }
    settings_save();
    news_wake_fetch();
    if (lbl_news_status)
        lv_label_set_text(lbl_news_status, tr("Instellingen opgeslagen - feeds worden ververst", "Settings saved - refreshing feeds"));
}
static void on_news_test(lv_event_t * e) {
    (void)e;
    if (!lbl_news_status) return;
    const char * raw = ta_news_url ? lv_textarea_get_text(ta_news_url) : NULL;
    char target_url[300] = "";
    if (raw && raw[0]) {
        while (*raw == ' ' || *raw == '\t' || *raw == '\r' || *raw == '\n') raw++;
        size_t len = strlen(raw);
        while (len > 0 && (raw[len - 1] == ' ' || raw[len - 1] == '\t' || raw[len - 1] == '\r' || raw[len - 1] == '\n'))
            len--;
        if (len >= sizeof(target_url)) len = sizeof(target_url) - 1;
        memcpy(target_url, raw, len);
        target_url[len] = 0;
    } else if (settings.news_rss_url[0]) {
        /* If input box is empty, test the first active feed from configured list */
        char tmp[sizeof settings.news_rss_url];
        snprintf(tmp, sizeof tmp, "%s", settings.news_rss_url);
        char * sv = NULL;
        for (char * l = strtok_r(tmp, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
            while (*l == ' ' || *l == '\t' || *l == '\r') l++;
            if (!*l || *l == '#') continue;
            snprintf(target_url, sizeof target_url, "%s", l);
            break;
        }
    }
    if (!target_url[0]) {
        lv_label_set_text(lbl_news_status, tr("Voer eerst een RSS-feed URL in", "Enter an RSS feed URL first"));
        return;
    }
    lv_label_set_text(lbl_news_status, tr("Testen...", "Testing..."));
    char msg[160];
    news_test_feed(target_url, msg, sizeof msg);
    lv_label_set_text(lbl_news_status, msg);
}
static void on_news_open_click(lv_event_t * e) {
    modal_close(e);
    screen_home_open_news();
}
static void on_news_enabled_change(lv_event_t * e) {
    settings.news_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    if (settings.news_enabled) news_wake_fetch();
}
static void on_news_feed_remove(lv_event_t * e);   /* fwd */
static void on_news_feed_toggle(lv_event_t * e);   /* fwd */
/* Rebuild the feed list from settings.news_rss_url (one URL per line). Each row:
   an eye icon (open = shown, closed = hidden) — tapping the row toggles the feed
   on/off (a '#'-prefixed line is hidden by the fetcher); plus a trash button on
   the right to delete the feed entirely. */
static void news_feeds_rebuild(void) {
    if (!news_feeds_list) return;
    lv_obj_clean(news_feeds_list);
    char tmp[sizeof settings.news_rss_url];
    snprintf(tmp, sizeof tmp, "%s", settings.news_rss_url);
    int i = 0; char * save = NULL;
    for (char * u = strtok_r(tmp, "\n", &save); u && i < 12; u = strtok_r(NULL, "\n", &save)) {
        while (*u == ' ' || *u == '\r') u++;
        if (!*u) continue;
        int disabled = (*u == '#');
        const char * shown = u + (disabled ? 1 : 0);
        while (*shown == ' ') shown++;
        lv_obj_t * b = lv_list_add_btn(news_feeds_list,
            disabled ? LV_SYMBOL_EYE_CLOSE : LV_SYMBOL_EYE_OPEN, shown);
        lv_obj_set_style_text_font(b, SF(14), 0);
        if (disabled) lv_obj_set_style_text_color(b, lv_color_hex(0x66788a), 0);
        lv_obj_set_style_pad_right(b, SX(56), 0);          /* room for trash */
        lv_obj_add_event_cb(b, on_news_feed_toggle, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        /* trash button overlaid on the right edge (own click → remove) */
        lv_obj_t * tr = lv_btn_create(b);
        lv_obj_add_flag(tr, LV_OBJ_FLAG_IGNORE_LAYOUT);
        lv_obj_set_size(tr, SX(46), SY(34));
        lv_obj_align(tr, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_set_style_bg_color(tr, lv_color_hex(0x5a2a2a), 0);
        lv_obj_set_style_radius(tr, 8, 0);
        lv_obj_add_event_cb(tr, on_news_feed_remove, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t * tl = lv_label_create(tr);
        lv_label_set_text(tl, LV_SYMBOL_TRASH);
        lv_obj_center(tl);
        i++;
    }
    if (i == 0) lv_list_add_text(news_feeds_list, tr("(nog geen feeds - voeg er een toe)", "(no feeds yet - add one)"));
}
/* Toggle the idx-th feed's '#'-disabled prefix. */
static void on_news_feed_toggle(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    char tmp[sizeof settings.news_rss_url], out[sizeof settings.news_rss_url] = "";
    snprintf(tmp, sizeof tmp, "%s", settings.news_rss_url);
    int i = 0; char * save = NULL;
    for (char * u = strtok_r(tmp, "\n", &save); u; u = strtok_r(NULL, "\n", &save)) {
        char line[300];
        if (i++ == idx) {
            char * s = u; while (*s == ' ') s++;
            if (*s == '#') { s++; while (*s == ' ') s++;
                             snprintf(line, sizeof line, "%s", s); }   /* enable */
            else             snprintf(line, sizeof line, "#%s", u);    /* disable */
        } else snprintf(line, sizeof line, "%s", u);
        if (out[0]) strncat(out, "\n", sizeof out - strlen(out) - 1);
        strncat(out, line, sizeof out - strlen(out) - 1);
    }
    snprintf(settings.news_rss_url, sizeof settings.news_rss_url, "%s", out);
    settings_save();
    news_wake_fetch();
    news_feeds_rebuild();
}
static void on_news_feed_remove(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    char tmp[sizeof settings.news_rss_url], out[sizeof settings.news_rss_url] = "";
    snprintf(tmp, sizeof tmp, "%s", settings.news_rss_url);
    int i = 0; char * save = NULL;
    for (char * u = strtok_r(tmp, "\n", &save); u; u = strtok_r(NULL, "\n", &save)) {
        if (i++ == idx) continue;
        if (out[0]) strncat(out, "\n", sizeof out - strlen(out) - 1);
        strncat(out, u, sizeof out - strlen(out) - 1);
    }
    snprintf(settings.news_rss_url, sizeof settings.news_rss_url, "%s", out);
    settings_save();
    news_wake_fetch();
    news_feeds_rebuild();
}
static void on_news_add_click(lv_event_t * e) {
    (void)e;
    const char * raw = ta_news_url ? lv_textarea_get_text(ta_news_url) : NULL;
    if (!raw || !raw[0]) return;
    while (*raw == ' ' || *raw == '\t' || *raw == '\r' || *raw == '\n') raw++;
    char u[300];
    size_t len = strlen(raw);
    while (len > 0 && (raw[len - 1] == ' ' || raw[len - 1] == '\t' || raw[len - 1] == '\r' || raw[len - 1] == '\n'))
        len--;
    if (len >= sizeof(u)) len = sizeof(u) - 1;
    memcpy(u, raw, len);
    u[len] = 0;
    if (!u[0]) return;
    if (strncmp(u, "http://", 7) != 0 && strncmp(u, "https://", 8) != 0) {
        if (lbl_news_status)
            lv_label_set_text(lbl_news_status, tr("Ongeldige URL (moet beginnen met http:// of https://)", "Invalid URL (must start with http:// or https://)"));
        return;
    }
    if (settings.news_rss_url[0])
        strncat(settings.news_rss_url, "\n", sizeof settings.news_rss_url - strlen(settings.news_rss_url) - 1);
    strncat(settings.news_rss_url, u, sizeof settings.news_rss_url - strlen(settings.news_rss_url) - 1);
    settings_save();
    news_wake_fetch();
    if (ta_news_url) lv_textarea_set_text(ta_news_url, "");
    news_feeds_rebuild();
    if (lbl_news_status)
        lv_label_set_text(lbl_news_status, tr("Feed toegevoegd! Bezig met ophalen...", "Feed added! Fetching..."));
}
static void on_news_speed_change(lv_event_t * e) {
    int v = lv_slider_get_value(lv_event_get_target(e));
    settings.news_scroll_speed = v;
    if (lbl_news_speed) lv_label_set_text_fmt(lbl_news_speed, "%d", v);
    screen_home_set_ticker_speed(v);   /* live */
}

/* ---- Calendar (agenda): enable + HA entity + multi-iCal URLs + open-agenda. ---- */
static lv_obj_t * sw_cal = NULL;
static lv_obj_t * ta_cal_ha = NULL;
static lv_obj_t * ta_cal_ics = NULL;
static lv_obj_t * cal_feeds_list = NULL;
static lv_obj_t * lbl_cal_status = NULL;
static lv_obj_t * sw_cal_notify = NULL;
static lv_obj_t * ta_cal_lead = NULL;

static void cal_feeds_rebuild(void);

static void on_cal_enabled_change(lv_event_t * e) {
    settings.calendar_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    /* starts the calendar thread when switched on after boot, or re-fetches */
    if (settings.calendar_enabled) calendar_refresh_async();
}
static void on_cal_colors_change(lv_event_t * e) {
    settings.calendar_colors = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    cal_feeds_rebuild();                  /* the colours next to the links come and go */
}
static void on_cal_notify_change(lv_event_t * e) {
    settings.calendar_notify_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
}
static void on_cal_open_click(lv_event_t * e) { (void)e; screen_calendar_show(); }
static void open_layout_editor(lv_event_t * e) { (void)e; screen_layout_editor_show(); }
static void open_dim_layout_editor(lv_event_t * e) { (void)e; screen_dim_layout_editor_show(); }

static void on_cal_save_click(lv_event_t * e) {
    (void)e;
    if (ta_cal_ha) { const char * v = lv_textarea_get_text(ta_cal_ha);
        snprintf(settings.calendar_ha_entity, sizeof settings.calendar_ha_entity, "%s", v ? v : ""); }
    if (ta_cal_lead) { const char * v = lv_textarea_get_text(ta_cal_lead);
        int m = v ? atoi(v) : 15; if (m < 1) m = 1; if (m > 1440) m = 1440;
        settings.calendar_notify_lead_min = m; }
    settings_save();
    calendar_refresh_async();          /* off-thread fetch so the UI stays responsive */
}

static void on_cal_feed_remove(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    char tmp[sizeof settings.calendar_ics_url], out[sizeof settings.calendar_ics_url] = "";
    snprintf(tmp, sizeof tmp, "%s", settings.calendar_ics_url);
    int i = 0; char * save = NULL;
    for (char * u = strtok_r(tmp, "\n\t\r", &save); u; u = strtok_r(NULL, "\n\t\r", &save)) {
        while (*u == ' ' || *u == '\t') u++;
        if (!*u) continue;
        if (i++ == idx) continue;
        if (out[0]) strncat(out, "\n", sizeof out - strlen(out) - 1);
        strncat(out, u, sizeof out - strlen(out) - 1);
    }
    snprintf(settings.calendar_ics_url, sizeof settings.calendar_ics_url, "%s", out);
    settings_save();
    calendar_refresh_async();
    cal_feeds_rebuild();
}

/* ---- colour per calendar, picked on the Toon ------------------------------
 * A tap on a link's row (or on the HA calendar's swatch) opens this dialog:
 * Automatisch or one of the palette colours; saved at once (as /agenda). */
static lv_obj_t * calcol_dlg = NULL;
static lv_obj_t * calcol_ha_sw = NULL;      /* the HA calendar's swatch in the window */
static int        calcol_feed = 0;

static void calcol_close(void) {
    if (calcol_dlg) { lv_obj_del_async(calcol_dlg); calcol_dlg = NULL; }
}
static void on_calcol_deleted(lv_event_t * e) {
    if (lv_event_get_target(e) == calcol_dlg) calcol_dlg = NULL;
}
static void on_calcol_cancel(lv_event_t * e) { (void)e; calcol_close(); }
static void on_calcol_pick(lv_event_t * e) {
    int pal = (int)(intptr_t)lv_event_get_user_data(e);   /* -1 = Automatisch */
    calendar_set_feed_color(calcol_feed, pal);
    settings_save();
    calcol_close();
    cal_feeds_rebuild();
    if (calcol_ha_sw) lv_obj_set_style_bg_color(calcol_ha_sw, lv_color_hex(calendar_feed_color(0)), 0);
}

static void calcol_open(int feed) {
    if (calcol_dlg || !cur_modal) return;
    calcol_feed = feed;
    int cur = -1;                              /* the current choice: a palette colour of its own? */
    {
        char key[8];
        snprintf(key, sizeof key, "%d=", feed);
        const char * s = strstr(settings.calendar_feed_style, key);
        if (s && (s == settings.calendar_feed_style || s[-1] == ';') && isxdigit((unsigned char)s[strlen(key)]))
            cur = calendar_feed_color_index(feed);
    }
    calcol_dlg = lv_obj_create(cur_modal);
    lv_obj_remove_style_all(calcol_dlg);
    lv_obj_set_size(calcol_dlg, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(calcol_dlg, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(calcol_dlg, LV_OPA_60, 0);
    lv_obj_add_flag(calcol_dlg, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(calcol_dlg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(calcol_dlg, on_calcol_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(calcol_dlg, on_calcol_deleted, LV_EVENT_DELETE, NULL);

    lv_obj_t * p = lv_obj_create(calcol_dlg);
    lv_obj_set_size(p, SX(620), SY(320));
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(p, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, 16, 0);
    lv_obj_set_style_pad_all(p, SX(22), 0);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);

    char nm[32];
    calendar_feed_name(feed, nm, sizeof nm);
    lv_obj_t * t = lv_label_create(p);
    lv_obj_set_width(t, LV_PCT(100));
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    if (nm[0]) lv_label_set_text_fmt(t, tr("Kleur voor %s", "Colour for %s"), nm);
    else       lv_label_set_text(t, tr("Kleur voor deze agenda", "Colour for this calendar"));
    lv_obj_set_style_text_font(t, SF(24), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    /* the colours in rows of 8 (calm, then bright), Automatisch and
     * Annuleren below */
    lv_coord_t inner = SX(620) - 2 * SX(22), gap = SX(10);
    lv_coord_t sw = (inner - 7 * gap) / 8, sh = SY(56);
    for (int c = 0; c < CAL_PALETTE_N; c++) {
        lv_obj_t * b = lv_btn_create(p);
        lv_obj_set_size(b, sw, sh);
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, (c % 8) * (sw + gap), SY(52) + (c / 8) * (sh + gap));
        lv_obj_set_style_radius(b, 10, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(cal_palette[c]), 0);
        /* the current one outlined (white; black around the white swatch) */
        lv_obj_set_style_border_color(b, lv_color_hex(cal_palette[c] == 0xffffff ? 0x000000 : 0xffffff), 0);
        lv_obj_set_style_border_width(b, c == cur ? 3 : 0, 0);
        lv_obj_set_ext_click_area(b, 4);
        lv_obj_add_event_cb(b, on_calcol_pick, LV_EVENT_CLICKED, (void *)(intptr_t)c);
    }
    lv_coord_t bw = (inner - gap) / 2, bh = SY(54);
    lv_obj_t * a = lv_btn_create(p);
    lv_obj_set_size(a, bw, bh);
    lv_obj_align(a, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_color(a, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_border_color(a, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_border_width(a, cur < 0 ? 2 : 0, 0);
    lv_obj_add_event_cb(a, on_calcol_pick, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
    lv_obj_t * al = lv_label_create(a);
    lv_label_set_text(al, tr("Automatisch", "Automatic"));
    lv_obj_set_style_text_font(al, SF(20), 0);
    lv_obj_set_style_text_color(al, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(al);
    lv_obj_t * cn = lv_btn_create(p);
    lv_obj_set_size(cn, bw, bh);
    lv_obj_align(cn, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(cn, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_add_event_cb(cn, on_calcol_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_t * cl = lv_label_create(cn);
    lv_label_set_text(cl, tr("Annuleren", "Cancel"));
    lv_obj_set_style_text_font(cl, SF(20), 0);
    lv_obj_set_style_text_color(cl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(cl);
}
static void on_cal_feed_color(lv_event_t * e) {
    if (!settings.calendar_colors) return;
    calcol_open((int)(intptr_t)lv_event_get_user_data(e));
}

static void cal_feeds_rebuild(void) {
    if (!cal_feeds_list) return;
    lv_obj_clean(cal_feeds_list);
    char tmp[sizeof settings.calendar_ics_url];
    snprintf(tmp, sizeof tmp, "%s", settings.calendar_ics_url);
    int i = 0; char * save = NULL;
    for (char * u = strtok_r(tmp, "\n\t\r", &save); u; u = strtok_r(NULL, "\n\t\r", &save)) {
        while (*u == ' ' || *u == '\t') u++;
        if (!*u) continue;

        lv_obj_t * btn = lv_list_add_btn(cal_feeds_list, NULL, u);
        lv_obj_set_style_text_font(btn, SF(15), 0);
        lv_obj_set_style_text_color(btn, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(THEME_CARD_BG), 0);
        lv_obj_set_style_pad_left(btn, SX(12), 0);
        lv_obj_set_style_pad_right(btn, SX(56), 0);
        if (settings.calendar_colors) {
            /* this calendar's colour, as its bar in the agenda (feed i+1) */
            lv_obj_set_style_border_side(btn, LV_BORDER_SIDE_LEFT, 0);
            lv_obj_set_style_border_width(btn, SX(6), 0);
            lv_obj_set_style_border_color(btn, lv_color_hex(calendar_feed_color(i + 1)), 0);
            /* a tap on the row: choose its colour */
            lv_obj_add_event_cb(btn, on_cal_feed_color, LV_EVENT_CLICKED, (void *)(intptr_t)(i + 1));
        }

        /* Delete button on the right */
        lv_obj_t * tr_btn = lv_btn_create(btn);
        lv_obj_add_flag(tr_btn, LV_OBJ_FLAG_IGNORE_LAYOUT);
        lv_obj_set_size(tr_btn, SX(46), SY(34));
        lv_obj_align(tr_btn, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_set_style_bg_color(tr_btn, lv_color_hex(0x882222), 0);
        lv_obj_set_style_radius(tr_btn, 8, 0);
        lv_obj_add_event_cb(tr_btn, on_cal_feed_remove, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t * tl = lv_label_create(tr_btn);
        lv_obj_set_style_text_color(tl, lv_color_hex(0xffffff), 0);
        lv_label_set_text(tl, LV_SYMBOL_TRASH);
        lv_obj_center(tl);

        /* Ensure child label text color */
        uint32_t cnt = lv_obj_get_child_cnt(btn);
        for (uint32_t c = 0; c < cnt; c++) {
            lv_obj_t * ch = lv_obj_get_child(btn, c);
            if (ch != tr_btn) {
                lv_obj_set_style_text_color(ch, lv_color_hex(THEME_TEXT_HI), 0);
                lv_obj_set_style_text_font(ch, SF(15), 0);
            }
        }
        i++;
    }
    if (i == 0) {
        lv_obj_t * txt = lv_list_add_text(cal_feeds_list, tr("(geen kalenders - voeg er een toe)", "(no calendars - add one)"));
        lv_obj_set_style_text_color(txt, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(txt, SF(15), 0);
        lv_obj_set_style_bg_opa(txt, LV_OPA_TRANSP, 0);
    }
}

static void on_cal_add_click(lv_event_t * e) {
    (void)e;
    const char * raw = ta_cal_ics ? lv_textarea_get_text(ta_cal_ics) : NULL;
    if (!raw || !raw[0]) {
        if (lbl_cal_status)
            lv_label_set_text(lbl_cal_status, tr("Voer eerst een .ics URL in", "Enter an .ics URL first"));
        return;
    }
    while (*raw == ' ' || *raw == '\t' || *raw == '\r' || *raw == '\n') raw++;
    char u[300];
    size_t len = strlen(raw);
    while (len > 0 && (raw[len - 1] == ' ' || raw[len - 1] == '\t' || raw[len - 1] == '\r' || raw[len - 1] == '\n'))
        len--;
    if (len >= sizeof(u)) len = sizeof(u) - 1;
    memcpy(u, raw, len);
    u[len] = 0;
    if (!u[0]) {
        if (lbl_cal_status)
            lv_label_set_text(lbl_cal_status, tr("Voer eerst een .ics URL in", "Enter an .ics URL first"));
        return;
    }
    if (strncmp(u, "webcal://", 9) == 0) {
        char conv[320];
        snprintf(conv, sizeof(conv), "https://%s", u + 9);
        str_copy(u, sizeof u, conv);
    } else if (strncmp(u, "http://", 7) != 0 && strncmp(u, "https://", 8) != 0) {
        if (strchr(u, '.') && !strchr(u, ' ')) {
            char conv[320];
            snprintf(conv, sizeof(conv), "https://%s", u);
            str_copy(u, sizeof u, conv);
        } else {
            if (lbl_cal_status)
                lv_label_set_text(lbl_cal_status, tr("Ongeldige URL (moet http://, https:// of webcal:// zijn)", "Invalid URL (must start with http://, https:// or webcal://)"));
            return;
        }
    }
    if (strstr(settings.calendar_ics_url, u)) {
        if (lbl_cal_status)
            lv_label_set_text(lbl_cal_status, tr("Kalender staat al in de lijst", "Calendar already in list"));
        return;
    }
    if (settings.calendar_ics_url[0])
        strncat(settings.calendar_ics_url, "\n", sizeof settings.calendar_ics_url - strlen(settings.calendar_ics_url) - 1);
    strncat(settings.calendar_ics_url, u, sizeof settings.calendar_ics_url - strlen(settings.calendar_ics_url) - 1);
    settings.calendar_enabled = 1;
    if (sw_cal && !lv_obj_has_state(sw_cal, LV_STATE_CHECKED))
        lv_obj_add_state(sw_cal, LV_STATE_CHECKED);
    settings_save();
    calendar_refresh_async();
    if (ta_cal_ics) lv_textarea_set_text(ta_cal_ics, "");
    cal_feeds_rebuild();
    if (lbl_cal_status)
        lv_label_set_text(lbl_cal_status, tr("Kalender toegevoegd! Bezig met laden...", "Calendar added! Fetching..."));
}

static void on_cal_ta_ready(lv_event_t * e) {
    (void)e;
    kb_hide();
    on_cal_add_click(NULL);
}

static void on_cal_import_click(lv_event_t * e) {
    (void)e;
    FILE * cf = fopen("/mnt/data/tsc/calendar.userSettings.json", "r");
    if (!cf) {
        if (lbl_cal_status) lv_label_set_text(lbl_cal_status, tr("Geen Toon-instellingen gevonden", "No Toon settings found"));
        return;
    }
    char cbuf[8192];
    size_t n = fread(cbuf, 1, sizeof(cbuf) - 1, cf);
    fclose(cf);
    cbuf[n] = 0;
    int added = 0;
    const char * cu = strstr(cbuf, "\"Calendar_URL\"");
    if (cu) {
        const char * p = strchr(cu, '[');
        if (p) {
            p++;
            while (*p && *p != ']') {
                while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') p++;
                if (*p == '"') {
                    p++;
                    const char * q = strchr(p, '"');
                    if (!q) break;
                    size_t ulen = (size_t)(q - p);
                    char u[300];
                    if (ulen >= sizeof(u)) ulen = sizeof(u) - 1;
                    memcpy(u, p, ulen);
                    u[ulen] = 0;
                    if (strncmp(u, "webcal://", 9) == 0) {
                        char conv[300];
                        snprintf(conv, sizeof conv, "https://%s", u + 9);
                        memcpy(u, conv, sizeof u);
                    }
                    if (strncmp(u, "http://", 7) == 0 || strncmp(u, "https://", 8) == 0) {
                        if (!strstr(settings.calendar_ics_url, u)) {
                            if (settings.calendar_ics_url[0])
                                strncat(settings.calendar_ics_url, "\n", sizeof(settings.calendar_ics_url) - strlen(settings.calendar_ics_url) - 1);
                            strncat(settings.calendar_ics_url, u, sizeof(settings.calendar_ics_url) - strlen(settings.calendar_ics_url) - 1);
                            added++;
                        }
                    }
                    p = q + 1;
                } else {
                    p++;
                }
            }
        }
    }
    if (added > 0) {
        settings_save();
        calendar_refresh_async();
        cal_feeds_rebuild();
        if (lbl_cal_status) lv_label_set_text_fmt(lbl_cal_status, tr("%d kalenders geïmporteerd!", "%d calendars imported!"), added);
    } else {
        if (lbl_cal_status) lv_label_set_text(lbl_cal_status, tr("Alle kalenders al aanwezig", "All calendars already present"));
    }
}

static void open_calendar_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Agenda", "Calendar"), 640);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;

    lv_obj_t * r = panel_row(p, y, tr("Agenda inschakelen", "Enable calendar"), NULL);
    sw_cal = row_switch(r, settings.calendar_enabled, on_cal_enabled_change);
    y += 86;

    /* a coloured bar per calendar (with two or more calendars); the names
     * and colours are set on the web page :10081/agenda */
    r = panel_row(p, y, tr("Gekleurd balkje per agenda", "Coloured bar per calendar"), NULL);
    row_switch(r, settings.calendar_colors, on_cal_colors_change);
    y += 86;

    lv_obj_t * l1 = lv_label_create(p);
    lv_obj_set_style_text_color(l1, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l1, SF(18), 0);
    lv_label_set_text(l1, tr("Home Assistant agenda-entiteit (optioneel):", "Home Assistant calendar entity (optional):"));
    lv_obj_align(l1, LV_ALIGN_TOP_LEFT, SX(4), SY(y)); y += 26;
    ta_cal_ha = lv_textarea_create(p);
    lv_obj_set_size(ta_cal_ha, SX(470), SY(44));
    lv_obj_align(ta_cal_ha, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_textarea_set_one_line(ta_cal_ha, true);
    lv_textarea_set_placeholder_text(ta_cal_ha, "calendar.gezin");
    lv_textarea_set_text(ta_cal_ha, settings.calendar_ha_entity);
    calcol_ha_sw = NULL;
    calcol_dlg = NULL;
    if (settings.calendar_colors && settings.calendar_ha_entity[0]) {
        /* the HA calendar's colour, as its bar in the agenda (feed 0); a tap
         * chooses it */
        lv_obj_t * sw = lv_obj_create(p);
        lv_obj_remove_style_all(sw);
        lv_obj_set_size(sw, SX(14), SY(44));
        lv_obj_align(sw, LV_ALIGN_TOP_LEFT, SX(482), SY(y));
        lv_obj_set_style_radius(sw, 4, 0);
        lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(sw, lv_color_hex(calendar_feed_color(0)), 0);
        lv_obj_clear_flag(sw, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(sw, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(sw, SX(14));
        lv_obj_add_event_cb(sw, on_cal_feed_color, LV_EVENT_CLICKED, (void *)(intptr_t)0);
        calcol_ha_sw = sw;
    }
    y += 56;

    /* Multi-calendar ICS feeds list */
    lv_obj_t * l2 = lv_label_create(p);
    lv_obj_set_style_text_color(l2, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l2, SF(18), 0);
    lv_label_set_text(l2, tr("iCal (.ics) kalenders:", "iCal (.ics) calendars:"));
    lv_obj_align(l2, LV_ALIGN_TOP_LEFT, SX(4), SY(y)); y += 26;

    cal_feeds_list = lv_list_create(p);
    lv_obj_set_size(cal_feeds_list, SX(740), SY(130));
    lv_obj_align(cal_feeds_list, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(cal_feeds_list, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_border_color(cal_feeds_list, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(cal_feeds_list, 1, 0);
    lv_obj_set_style_radius(cal_feeds_list, 10, 0);
    cal_feeds_rebuild();
    y += 140;

    ta_cal_ics = lv_textarea_create(p);
    lv_obj_set_size(ta_cal_ics, SX(450), SY(44));
    lv_obj_align(ta_cal_ics, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_textarea_set_one_line(ta_cal_ics, true);
    lv_textarea_set_placeholder_text(ta_cal_ics, "https://... .ics");
    lv_obj_add_event_cb(ta_cal_ics, on_cal_ta_ready, LV_EVENT_READY, NULL);

    lv_obj_t * addb = lv_btn_create(p);
    lv_obj_set_size(addb, SX(120), SY(44));
    lv_obj_align(addb, LV_ALIGN_TOP_LEFT, SX(464), SY(y));
    lv_obj_set_style_bg_color(addb, lv_color_hex(0x2e6e3a), 0);
    lv_obj_set_ext_click_area(addb, (DISP_VER < 600) ? 10 : 4);
    lv_obj_add_event_cb(addb, on_cal_add_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * al = lv_label_create(addb); lv_label_set_text(al, tr("Toevoegen", "Add")); lv_obj_center(al);

    lv_obj_t * impb = lv_btn_create(p);
    lv_obj_set_size(impb, SX(150), SY(44));
    lv_obj_align(impb, LV_ALIGN_TOP_LEFT, SX(594), SY(y));
    lv_obj_set_style_bg_color(impb, lv_color_hex(0x224466), 0);
    lv_obj_set_ext_click_area(impb, (DISP_VER < 600) ? 10 : 4);
    lv_obj_add_event_cb(impb, on_cal_import_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * il = lv_label_create(impb); lv_label_set_text(il, tr("Toon import", "Toon import")); lv_obj_center(il);
    y += 52;

    lbl_cal_status = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_cal_status, lv_color_hex(0x9fc4e6), 0);
    lv_obj_set_style_text_font(lbl_cal_status, SF(16), 0);
    lv_obj_set_width(lbl_cal_status, SX(740));
    lv_label_set_long_mode(lbl_cal_status, LV_LABEL_LONG_WRAP);
    {   /* until a link is added here: where pasting is easier */
        char ip[40];
        ft_lan_ip(ip, sizeof ip);
        lv_label_set_text_fmt(lbl_cal_status, tr("Lange link? Plakken gaat makkelijker in een browser: http://%s:10081/agenda",
                                                 "Long link? Easier to paste in a browser: http://%s:10081/agenda"),
                              ip[0] ? ip : "<toon-ip>");
    }
    lv_obj_align(lbl_cal_status, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    y += 52;   /* room for two lines (the address tip wraps) */

    /* Notifications */
    lv_obj_t * rn = panel_row(p, y, tr("Meldingen", "Notifications"), NULL);
    sw_cal_notify = row_switch(rn, settings.calendar_notify_enabled, on_cal_notify_change);
    y += 86;

    lv_obj_t * l3 = lv_label_create(p);
    lv_obj_set_style_text_color(l3, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l3, SF(18), 0);
    lv_label_set_text(l3, tr("Minuten van tevoren:", "Minutes before:"));
    lv_obj_align(l3, LV_ALIGN_TOP_LEFT, SX(4), SY(y + 8));
    ta_cal_lead = lv_textarea_create(p);
    lv_obj_set_size(ta_cal_lead, SX(120), SY(44));
    lv_obj_align(ta_cal_lead, LV_ALIGN_TOP_LEFT, SX(300), SY(y));
    lv_textarea_set_one_line(ta_cal_lead, true);
    lv_textarea_set_accepted_chars(ta_cal_lead, "0123456789");
    lv_textarea_set_max_length(ta_cal_lead, 4);
    char leadbuf[8]; snprintf(leadbuf, sizeof leadbuf, "%d", settings.calendar_notify_lead_min);
    lv_textarea_set_text(ta_cal_lead, leadbuf);
    y += 60;

    lv_obj_t * saveb = lv_btn_create(p);
    lv_obj_set_size(saveb, SX(150), SY(46));
    lv_obj_align(saveb, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(saveb, lv_color_hex(0x2e6e3a), 0);
    lv_obj_add_event_cb(saveb, on_cal_save_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * sl = lv_label_create(saveb); lv_label_set_text(sl, tr("Opslaan", "Save")); lv_obj_center(sl);

    lv_obj_t * openb = lv_btn_create(p);
    lv_obj_set_size(openb, SX(180), SY(46));
    lv_obj_align(openb, LV_ALIGN_TOP_LEFT, SX(170), SY(y));
    lv_obj_set_style_bg_color(openb, lv_color_hex(0x2a4060), 0);
    lv_obj_add_event_cb(openb, on_cal_open_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * ol = lv_label_create(openb); lv_label_set_text(ol, tr("Agenda openen", "Open calendar")); lv_obj_center(ol);
}

/* ===================== Animation Overlay Settings ===================== */
static lv_obj_t * sw_anim_en = NULL;
static lv_obj_t * sw_anim_bday = NULL;
static lv_obj_t * sw_anim_seas = NULL;
static lv_obj_t * sw_anim_dim = NULL;
static lv_obj_t * lbl_anim_status = NULL;

static void on_anim_enabled_change(lv_event_t * e) {
    lv_obj_t * sw = lv_event_get_target(e);
    settings.anim_enabled = lv_obj_has_state(sw, LV_STATE_CHECKED);
    if (!settings.anim_enabled) anim_overlay_stop();
    settings_save();
}

static void on_anim_bday_change(lv_event_t * e) {
    lv_obj_t * sw = lv_event_get_target(e);
    settings.anim_birthday_enabled = lv_obj_has_state(sw, LV_STATE_CHECKED);
    settings_save();
}

static void on_anim_seas_change(lv_event_t * e) {
    lv_obj_t * sw = lv_event_get_target(e);
    settings.anim_seasonal_enabled = lv_obj_has_state(sw, LV_STATE_CHECKED);
    settings_save();
}

static void on_anim_dim_change(lv_event_t * e) {
    lv_obj_t * sw = lv_event_get_target(e);
    settings.anim_dim_enabled = lv_obj_has_state(sw, LV_STATE_CHECKED);
    settings_save();
}

static void on_anim_test_click(lv_event_t * e) {
    anim_effect_t eff = (anim_effect_t)(intptr_t)lv_event_get_user_data(e);
    if (eff == ANIM_EFFECT_NONE) {
        anim_overlay_stop();
        if (lbl_anim_status) lv_label_set_text(lbl_anim_status, tr("Animatie gestopt", "Animation stopped"));
    } else {
        anim_overlay_trigger(eff, 0); /* 0 = continuous until end of the day */
        if (lbl_anim_status) {
            lv_label_set_text_fmt(lbl_anim_status, "%s: %s (%s)",
                                  tr("Actief", "Active"), anim_effect_title(eff),
                                  tr("tot einde van de dag", "until end of day"));
        }
    }
}

static void open_anim_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Animaties & Effecten", "Animations & Effects"), 560);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;

    lv_obj_t * r = panel_row(p, y, tr("Animaties inschakelen", "Enable animations"), NULL);
    sw_anim_en = row_switch(r, settings.anim_enabled, on_anim_enabled_change);
    y += 86;

    r = panel_row(p, y, tr("Verjaardagen vieren (Agenda)", "Celebrate birthdays (Calendar)"), NULL);
    sw_anim_bday = row_switch(r, settings.anim_birthday_enabled, on_anim_bday_change);
    y += 86;

    r = panel_row(p, y, tr("Seizoenseffecten (Sint, Vuurwerk, Sneeuw)", "Seasonal effects (Sint, Fireworks, Snow)"), NULL);
    sw_anim_seas = row_switch(r, settings.anim_seasonal_enabled, on_anim_seas_change);
    y += 86;

    r = panel_row(p, y, tr("Zichtbaar in dimstand", "Visible on dim screen"), NULL);
    sw_anim_dim = row_switch(r, settings.anim_dim_enabled, on_anim_dim_change);
    y += 86;

    /* Effect test row */
    lv_obj_t * l_test = lv_label_create(p);
    lv_obj_set_style_text_color(l_test, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l_test, SF(18), 0);
    lv_label_set_text(l_test, tr("Handmatig starten (loopt tot einde van de dag):", "Start manually (runs until end of day):"));
    lv_obj_align(l_test, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    y += 26;

    /* Grid of test buttons */
    struct { anim_effect_t eff; const char * label; uint32_t bg; } btns[] = {
        { ANIM_EFFECT_BALLOONS,  tr("Ballonnen", "Balloons"),  0xd32f2f },
        { ANIM_EFFECT_CONFETTI,  tr("Confetti", "Confetti"),   0x7b1fa2 },
        { ANIM_EFFECT_SNOW,      tr("Sneeuw", "Snow"),         0x1976d2 },
        { ANIM_EFFECT_FIREWORKS, tr("Vuurwerk", "Fireworks"),  0xf57c00 },
        { ANIM_EFFECT_LEAVES,    tr("Herfst", "Autumn"),       0x5d4037 },
        { ANIM_EFFECT_HEARTS,    tr("Hartjes", "Hearts"),      0xc2185b },
        { ANIM_EFFECT_SINT,      tr("Sint", "Sint"),           0xb71c1c },
        { ANIM_EFFECT_CHRISTMAS, tr("Kerst", "Christmas"),     0x1b5e20 },
        { ANIM_EFFECT_NONE,      tr("Stop", "Stop"),           0x455a64 }
    };
    int n_btns = (int)(sizeof(btns) / sizeof(btns[0]));

    int btn_w = SX(112), btn_h = SY(42), gap = SX(8);
    for (int i = 0; i < n_btns; i++) {
        lv_obj_t * b = lv_btn_create(p);
        lv_obj_set_size(b, btn_w, btn_h);
        int bx = SX(4) + (i % 4) * (btn_w + gap);
        int by = SY(y) + (i / 4) * (btn_h + SY(8));
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, bx, by);
        lv_obj_set_style_bg_color(b, lv_color_hex(btns[i].bg), 0);
        lv_obj_set_style_radius(b, 8, 0);
        lv_obj_add_event_cb(b, on_anim_test_click, LV_EVENT_CLICKED, (void *)(intptr_t)btns[i].eff);
        lv_obj_t * bl = lv_label_create(b);
        lv_obj_set_style_text_font(bl, SF(15), 0);
        lv_obj_set_style_text_color(bl, lv_color_hex(0xffffff), 0);
        lv_label_set_text(bl, btns[i].label);
        lv_obj_center(bl);
    }
    int rows = (n_btns + 3) / 4;
    y += rows * (btn_h + SY(8)) + SY(10);

    lbl_anim_status = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_anim_status, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(lbl_anim_status, SF(15), 0);
    lv_label_set_text(lbl_anim_status, "");
    lv_obj_align(lbl_anim_status, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
}

static void open_news_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Nieuwslezer", "Newsreader"), 760);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;

    lv_obj_t * r = panel_row(p, y, tr("Nieuwsticker op startscherm", "News ticker on home screen"), NULL);
    sw_news = row_switch(r, settings.news_enabled, on_news_enabled_change);
    y += 90;

    /* Open the reader directly — so the news is reachable even with the ticker
       turned off (the ticker tap is otherwise the only entry point). */
    lv_obj_t * onb = lv_btn_create(p);
    lv_obj_set_size(onb, SX(220), SY(46));
    lv_obj_align(onb, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(onb, lv_color_hex(0x2a4060), 0);
    lv_obj_add_event_cb(onb, on_news_open_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * onl = lv_label_create(onb); lv_label_set_text(onl, tr("Nieuws openen", "Open news")); lv_obj_center(onl);
    y += 64;

    /* RSS feeds — a list (tap a row to remove) + an Add box below it. */
    lv_obj_t * lbl = lv_label_create(p);
    lv_obj_set_style_text_color(lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl, SF(22), 0);
    lv_label_set_text(lbl, tr("RSS-feeds (tik om te verwijderen):", "RSS feeds (tap to remove):"));
    lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    y += 36;
    news_feeds_list = lv_list_create(p);
    lv_obj_set_size(news_feeds_list, SX(740), SY(150));
    lv_obj_align(news_feeds_list, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(news_feeds_list, lv_color_hex(0x0e1a2a), 0);
    news_feeds_rebuild();
    y += 158;

    ta_news_url = lv_textarea_create(p);
    lv_obj_set_size(ta_news_url, SX(470), SY(44));
    lv_obj_align(ta_news_url, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_textarea_set_one_line(ta_news_url, true);
    lv_textarea_set_placeholder_text(ta_news_url, tr("https://... RSS-feed", "https://... RSS feed"));
    lv_obj_t * addb = lv_btn_create(p);
    lv_obj_set_size(addb, SX(120), SY(44));
    lv_obj_align(addb, LV_ALIGN_TOP_LEFT, SX(484), SY(y));
    lv_obj_set_style_bg_color(addb, lv_color_hex(0x2e6e3a), 0);
    lv_obj_add_event_cb(addb, on_news_add_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * al = lv_label_create(addb); lv_label_set_text(al, tr("Toevoegen", "Add")); lv_obj_center(al);
    lv_obj_t * tbtn = lv_btn_create(p);
    lv_obj_set_size(tbtn, SX(120), SY(44));
    lv_obj_align(tbtn, LV_ALIGN_TOP_LEFT, SX(614), SY(y));
    lv_obj_set_style_bg_color(tbtn, lv_color_hex(0x33445a), 0);
    lv_obj_add_event_cb(tbtn, on_news_test, LV_EVENT_CLICKED, NULL);
    lv_obj_t * tl = lv_label_create(tbtn); lv_label_set_text(tl, tr("Test", "Test")); lv_obj_center(tl);
    lv_obj_set_style_text_color(tl, lv_color_hex(0xffffff), 0);
    y += 64;

    int spd = settings.news_scroll_speed >= 30 ? settings.news_scroll_speed : 30;
    lv_obj_t * rs = panel_row(p, y, tr("Tickersnelheid (px/s)", "Ticker speed (px/s)"), &lbl_news_speed);
    lv_label_set_text_fmt(lbl_news_speed, "%d", spd);
    sl_news_speed = row_slider(rs, 30, 150, spd, on_news_speed_change);
    y += 86;

    lbl_news_status = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_news_status, lv_color_hex(0x9fc4e6), 0);
    lv_obj_set_style_text_font(lbl_news_status, SF(18), 0);
    lv_obj_set_width(lbl_news_status, SX(800));
    lv_label_set_long_mode(lbl_news_status, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_news_status, "");
    lv_obj_align(lbl_news_status, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    y += 30;

    lv_obj_t * hint = lv_label_create(p);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x88aabb), 0);
    lv_obj_set_style_text_font(hint, SF(18), 0);
    lv_obj_set_width(hint, SX(800));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_label_set_text(hint,
        tr("Koppen scrollen boven de verwachting; tik erop voor een QR-code die "
           "het artikel op je telefoon opent. Elke RSS/Atom-feed werkt "
           "(standaard: NOS Nieuws).",
           "Headlines scroll above the forecast; tap them to get a QR code that "
           "opens the article on your phone. Any RSS/Atom feed works "
           "(default: NOS Nieuws)."));
    lv_obj_align(hint, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    y += 70;

    lv_obj_t * btn = lv_btn_create(p);
    lv_obj_set_size(btn, SX(240), SY(50));
    lv_obj_align(btn, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x3a6090), 0);
    lv_obj_add_event_cb(btn, on_news_apply, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bl = lv_label_create(btn);
    lv_label_set_text(bl, tr("Toepassen & herstarten", "Apply & restart"));
    lv_obj_set_style_text_color(bl, lv_color_hex(0xffffff), 0);
    lv_obj_center(bl);
    y += 60;
}

/* A full-width action button in the UI-mode panel, at design y. */
static void uimode_button(lv_obj_t * p, int y, const char * text, uint32_t bg, lv_event_cb_t cb) {
    lv_obj_t * b = lv_btn_create(p);
    lv_obj_set_size(b, SX(800), SY(64));
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, SF(22), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_center(l);
}

static void open_uimode_modal(lv_event_t * e) {
    (void)e;
    int rt  = platform_is_retoon();
    int app = !rt && platform_retoon_app_available();   /* stock + the ReToon app */
    lv_obj_t * p = modal_open(tr("UI-modus", "UI mode"), rt ? 356 : app ? 524 : 440);
    int y = 70;

    lv_obj_t * r;

    r = panel_row(p, y, tr("Huidige UI", "Current UI"), &lbl_uimode_current);
    lv_label_set_text(lbl_uimode_current,
        rt ? tr("FreeToon op ReToon", "FreeToon on ReToon")
           : read_ui_choice() ? tr("standaard qt-gui", "stock qt-gui") : "freetoon-lvgl");
    y += 84;

    if (!rt) {          /* the boot picker is part of the stock ui_launcher.sh */
        r = panel_row(p, y, tr("Bootkiezer (10 s bij opstarten)", "Boot picker (10 s at boot)"), NULL);
        sw_uimode_picker = row_switch(r, settings.boot_picker_enabled, on_uimode_picker);
        y += 84;
    }

    /* The switch buttons. They live below the rows because tapping one
     * fires a disruptive action (each asks first) — keep them visually
     * distinct from the benign panel rows. */
    if (rt) {
        uimode_button(p, y, tr("Terug naar ReToon...", "Back to ReToon..."), 0x2a4a6a, on_uimode_back_retoon);
    } else {
        uimode_button(p, y, tr("Naar standaard qt-gui...", "Switch to stock qt-gui..."), 0x6a3a2a, on_uimode_to_qtgui);
        y += 84;
        if (app) uimode_button(p, y, tr("Naar ReToon...", "Switch to ReToon..."), 0x2a4a6a, on_uimode_to_retoon);
    }
}

/* ==================== Integrations modal ====================
 * Runtime on/off switches for the optional integrations. Toggles persist
 * to /mnt/data/toonui.cfg via modal_close → settings_save, but the
 * pollers only re-check the flags on (re)start, so the modal warns the
 * user that flipping a switch needs a toonui restart to fully take
 * effect (killing the proc → inittab respawns it cleanly). */
static lv_obj_t * lbl_integ_hint;
static lv_obj_t * sw_int_p1_elec;
static lv_obj_t * sw_int_p1_water;
static lv_obj_t * sw_int_vent;
static lv_obj_t * sw_int_ha;
static lv_obj_t * sw_int_hide_offline;

static void integ_dirty_hint(void) {
    if (!lbl_integ_hint) return;
    lv_label_set_text(lbl_integ_hint,
        tr("Opgeslagen. Herstart toonui om toe te passen (Instellingen -> UI herstarten, "
           "of trek de stekker er even uit).",
           "Saved. Restart toonui to apply (Settings -> Restart UI, "
           "or just unplug+plug the screen)."));
    lv_obj_set_style_text_color(lbl_integ_hint, lv_color_hex(0xffcc66), 0);
}

/* HomeWizard switches apply live: the poller re-reads the flags and hosts
 * every round and is started on demand. */
static void on_int_p1_elec(lv_event_t * e) {
    settings.enable_p1_elec  = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    homewizard_ensure_started();
}
static void on_int_p1_water(lv_event_t * e) {
    settings.enable_p1_water = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    homewizard_ensure_started();
}

/* HomeWizard IP / name fields — the commit-on-defocus/delete pattern of
 * on_int_p1esp_host. user_data = the hw_field_t below. IP fields keep only
 * digits and dots: the local API is reached by IPv4 address (homewizard.c). */
typedef struct { char * dst; size_t sz; int ip; int * enable; } hw_field_t;
static hw_field_t s_hw_fields[4 + 2 * HW_SOCKET_MAX];   /* last one: 2nd kWh meter */
static lv_obj_t * s_hw_enable_sw[2];   /* P1 / water switch, flipped on by an IP */

/* A HomeWizard P1 is a full replacement for the Toon's meter adapter: when
 * a P1 IP is entered while the energy source is something else, offer to
 * switch Energiebron to "HomeWizard P1". Live — the HomeWizard poller and
 * energy.c follow the setting without a restart. */
static lv_obj_t * s_p1src_dlg = NULL;
static lv_obj_t * dd_energy_src;   /* defined with the energy-source row below */

static void p1src_close(void) {
    if (s_p1src_dlg) { lv_obj_del_async(s_p1src_dlg); s_p1src_dlg = NULL; }
}
static void on_p1src_yes(lv_event_t * e) {
    (void)e;
    settings.energy_source = 1;
    settings_save();
    homewizard_ensure_started();
    /* the Integraties modal may have been closed meanwhile */
    if (dd_energy_src && lv_obj_is_valid(dd_energy_src)) lv_dropdown_set_selected(dd_energy_src, 1);
    p1src_close();
}
static void on_p1src_no(lv_event_t * e) { (void)e; p1src_close(); }

static lv_obj_t * p1src_btn(lv_obj_t * card, const char * txt, uint32_t col, lv_align_t a,
                            lv_event_cb_t cb) {
    lv_obj_t * b = lv_btn_create(card);
    lv_obj_set_size(b, SX(200), SY(54));
    lv_obj_align(b, a, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(col), 0);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(l, SF(20), 0);
    lv_obj_center(l);
    return b;
}

static void offer_p1_energy_source(void) {
    if (s_p1src_dlg || settings.energy_source == 1) return;
    s_p1src_dlg = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_p1src_dlg, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(s_p1src_dlg, 0, 0);
    lv_obj_set_style_bg_color(s_p1src_dlg, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_p1src_dlg, LV_OPA_60, 0);
    lv_obj_set_style_border_width(s_p1src_dlg, 0, 0);
    lv_obj_clear_flag(s_p1src_dlg, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * card = lv_obj_create(s_p1src_dlg);
    lv_obj_set_size(card, SX(620), SY(290));
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_pad_all(card, SX(20), 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * t = lv_label_create(card);
    lv_obj_set_width(t, SX(570));
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(20), 0);
    lv_label_set_text(t, tr("HomeWizard P1 als energiebron gebruiken?\n\n"
                            "Dan komen stroom, gas, de grafieken en de meterstanden van de "
                            "P1-meter in plaats van de Toon-meteradapter.",
                            "Use the HomeWizard P1 as energy source?\n\n"
                            "Electricity, gas, the charts and the meter readings then come from "
                            "the P1 meter instead of the Toon's meter adapter."));
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    p1src_btn(card, tr("Nee", "No"), 0x4a5a6a, LV_ALIGN_BOTTOM_LEFT, on_p1src_no);
    p1src_btn(card, tr("Ja, gebruiken", "Yes, use it"), 0x2e6e3a, LV_ALIGN_BOTTOM_RIGHT, on_p1src_yes);
}

/* ---- "Energiegeschiedenis herstellen" (rrd_repair.c) ----
 * Check first (dry run), show what was found, repair only on confirmation.
 * The work runs on a thread; a timer copies its status into the dialog. */
static lv_obj_t * s_fix_dlg = NULL, * s_fix_lbl = NULL, * s_fix_go = NULL, * s_fix_close = NULL;
static lv_timer_t * s_fix_tmr = NULL;

static void fix_close(void) {
    if (s_fix_tmr) { lv_timer_del(s_fix_tmr); s_fix_tmr = NULL; }
    if (s_fix_dlg) { lv_obj_del_async(s_fix_dlg); s_fix_dlg = NULL; }
    s_fix_lbl = s_fix_go = s_fix_close = NULL;
}
static void on_fix_close(lv_event_t * e) {
    (void)e;
    int st = rrd_repair_status(NULL, 0, NULL);
    if (st == RRD_REPAIR_APPLYING) return;    /* let it finish */
    fix_close();
}
static void on_fix_go(lv_event_t * e) {
    (void)e;
    rrd_repair_apply_start();
}
static void fix_tick(lv_timer_t * t) {
    (void)t;
    if (!s_fix_lbl) return;
    static char txt[1024];
    int have = 0;
    int st = rrd_repair_status(txt, sizeof txt, &have);
    lv_label_set_text(s_fix_lbl, txt);
    int busy = st == RRD_REPAIR_SCANNING || st == RRD_REPAIR_APPLYING;
    if (st == RRD_REPAIR_SCANNED && have) lv_obj_clear_flag(s_fix_go, LV_OBJ_FLAG_HIDDEN);
    else                                  lv_obj_add_flag(s_fix_go, LV_OBJ_FLAG_HIDDEN);
    if (busy) lv_obj_add_flag(s_fix_close, LV_OBJ_FLAG_HIDDEN);
    else      lv_obj_clear_flag(s_fix_close, LV_OBJ_FLAG_HIDDEN);
}
static void open_history_fix(lv_event_t * e) {
    (void)e;
    if (s_fix_dlg) return;
    s_fix_dlg = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_fix_dlg, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(s_fix_dlg, 0, 0);
    lv_obj_set_style_bg_color(s_fix_dlg, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_fix_dlg, LV_OPA_60, 0);
    lv_obj_set_style_border_width(s_fix_dlg, 0, 0);
    lv_obj_clear_flag(s_fix_dlg, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * card = lv_obj_create(s_fix_dlg);
    lv_obj_set_size(card, SX(680), SY(400));
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_pad_all(card, SX(20), 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * h = lv_label_create(card);
    lv_obj_set_style_text_color(h, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(h, SF(22), 0);
    lv_label_set_text(h, tr("Energiegeschiedenis herstellen", "Repair energy history"));
    lv_obj_align(h, LV_ALIGN_TOP_LEFT, 0, 0);

    s_fix_lbl = lv_label_create(card);
    lv_obj_set_width(s_fix_lbl, SX(630));
    lv_label_set_long_mode(s_fix_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(s_fix_lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(s_fix_lbl, SF(18), 0);
    lv_label_set_text(s_fix_lbl, "");
    lv_obj_align(s_fix_lbl, LV_ALIGN_TOP_LEFT, 0, SY(40));

    s_fix_close = p1src_btn(card, tr("Sluiten", "Close"), 0x4a5a6a, LV_ALIGN_BOTTOM_LEFT, on_fix_close);
    s_fix_go    = p1src_btn(card, tr("Herstellen", "Repair"), 0x2e6e3a, LV_ALIGN_BOTTOM_RIGHT, on_fix_go);
    lv_obj_add_flag(s_fix_go, LV_OBJ_FLAG_HIDDEN);

    rrd_repair_scan_start();              /* no-op while a run is busy: shows its status */
    s_fix_tmr = lv_timer_create(fix_tick, 400, NULL);
    fix_tick(NULL);
}

static void on_int_hw_field(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c != LV_EVENT_DEFOCUSED && c != LV_EVENT_DELETE) return;
    hw_field_t * F = (hw_field_t *)lv_event_get_user_data(e);
    const char * v = lv_textarea_get_text(lv_event_get_target(e));
    if (!F || !v) return;
    char h[64]; size_t o = 0;
    for (; *v && o + 1 < sizeof h && o + 1 < F->sz; v++) {
        if (F->ip ? (isdigit((unsigned char)*v) || *v == '.') : ((unsigned char)*v >= 0x20))
            h[o++] = *v;
    }
    h[o] = 0;
    if (strcmp(h, F->dst) == 0) return;
    snprintf(F->dst, F->sz, "%s", h);
    if (h[0] && F->enable) *F->enable = 1;   /* an IP for P1/water switches it on */
    settings_save();
    homewizard_ensure_started();
    if (c == LV_EVENT_DEFOCUSED && h[0] && F->enable) {
        lv_obj_t * sw = (F->enable == &settings.enable_p1_elec) ? s_hw_enable_sw[0] : s_hw_enable_sw[1];
        if (sw) lv_obj_add_state(sw, LV_STATE_CHECKED);
        /* not on DELETE: the modal is being torn down then */
        if (F->enable == &settings.enable_p1_elec) offer_p1_energy_source();
    }
}

static lv_obj_t * hw_textarea(lv_obj_t * row, int w, int x, hw_field_t * F,
                              const char * placeholder) {
    lv_obj_t * ta = lv_textarea_create(row);
    lv_obj_set_size(ta, SX(w), SY(44));
    lv_obj_align(ta, LV_ALIGN_RIGHT_MID, SX(x), 0);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_max_length(ta, (uint32_t)(F->sz - 1));
    if (F->ip) lv_textarea_set_accepted_chars(ta, "0123456789.");
    lv_textarea_set_placeholder_text(ta, placeholder);
    lv_textarea_set_text(ta, F->dst);
    lv_obj_add_event_cb(ta, on_int_hw_field, LV_EVENT_ALL, F);
    return ta;
}
static void on_int_vent(lv_event_t * e) {
    settings.enable_vent     = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    integ_dirty_hint();
}
static void on_int_ha(lv_event_t * e) {
    settings.enable_ha       = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    integ_dirty_hint();
    settings_save();
}
/* Hide-offline-tiles toggle. Takes effect on the next refresh tick — no
 * restart needed because apply_offline_tile_visibility() reads the flag
 * fresh every time. Doesn't dirty the integ_hint (no restart required). */
static void on_int_hide_offline(lv_event_t * e) {
    settings.hide_offline_tiles =
        lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
}
/* Energy source. Every poller runs regardless; the tiles just read the chosen
 * one through energy.c, so switching is live — but persist it. Changing to/from
 * the ESPHome reader needs a restart to start its poller (it only spawns when a
 * host is configured), hence the dirty hint. */
static lv_obj_t * dd_energy_src = NULL;
static void on_int_energy_src(lv_event_t * e) {
    settings.energy_source = (int)lv_dropdown_get_selected(lv_event_get_target(e));
    settings_save();
    if (settings.energy_source == 1) homewizard_ensure_started();   /* live */
    if (settings.energy_source == 2) integ_dirty_hint();             /* ESPHome poller: restart */
}
/* Unlike the HA modal, Integrations has no Save button to collect textareas on
 * the way out — it's otherwise all switches, which persist as they're flipped.
 * So commit on DEFOCUSED *and* on DELETE: closing the modal with the keyboard
 * still up tears the textarea down without ever defocusing it, and the value
 * would be lost. DELETE fires before the object's text is freed, and
 * modal_close()'s own settings_save() has already run by then (the delete is
 * async), so save again here. */
static void on_int_p1esp_host(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c != LV_EVENT_DEFOCUSED && c != LV_EVENT_DELETE) return;
    const char * v = lv_textarea_get_text(lv_event_get_target(e));
    if (!v) return;
    if (strcmp(v, settings.p1esp_host) == 0) return;   /* unchanged — don't churn the flash */
    snprintf(settings.p1esp_host, sizeof settings.p1esp_host, "%s", v);
    settings_save();
    /* NOT on DELETE: the hint label is a sibling in the modal being torn down and
     * may already be freed. Only touch UI while the modal is still alive. */
    if (c == LV_EVENT_DEFOCUSED) integ_dirty_hint();
}

/* ToonWater sensor host — same commit-on-defocus/delete pattern. Only host
 * characters are kept (it ends up in a URL). Filling it in also switches the
 * water meter on. */
static void on_int_toonwater_host(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c != LV_EVENT_DEFOCUSED && c != LV_EVENT_DELETE) return;
    const char * v = lv_textarea_get_text(lv_event_get_target(e));
    if (!v) return;
    char h[sizeof settings.toonwater_host]; size_t o = 0;
    while (*v == ' ') v++;
    if (!strncasecmp(v, "http://", 7)) v += 7;          /* "http://192.168.1.50/water.html" */
    else if (!strncasecmp(v, "https://", 8)) v += 8;
    for (; *v && *v != '/' && o + 1 < sizeof h; v++)
        if (isalnum((unsigned char)*v) || *v == '.' || *v == '-' || *v == ':') h[o++] = *v;
    h[o] = 0;
    if (c == LV_EVENT_DEFOCUSED && strcmp(h, lv_textarea_get_text(lv_event_get_target(e))) != 0)
        lv_textarea_set_text(lv_event_get_target(e), h);  /* show what is kept */
    if (strcmp(h, settings.toonwater_host) == 0) return;
    snprintf(settings.toonwater_host, sizeof settings.toonwater_host, "%s", h);
    if (h[0]) settings.enable_p1_water = 1;
    settings_save();
    homewizard_ensure_started();   /* the poller reads the host live */
    if (c == LV_EVENT_DEFOCUSED && h[0] && sw_int_p1_water)
        lv_obj_add_state(sw_int_p1_water, LV_STATE_CHECKED);
}

/* Water tile: meter reading or today's usage. */
static void on_water_tile_mode(lv_event_t * e) {
    settings.water_tile_mode = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
/* "Meterstand water": the user types what the physical meter shows; the
 * difference with the meter's own total becomes the correction. Empty =
 * no correction. Commit on defocus / delete, like the host fields. */
static void water_reading_text(char * b, size_t n) {
    double m = water_meter_m3();
    if (m < 0) b[0] = 0;
    else       snprintf(b, n, "%.3f", m);
}
static void on_water_reading(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c != LV_EVENT_DEFOCUSED && c != LV_EVENT_DELETE && c != LV_EVENT_READY) return;
    lv_obj_t * ta = lv_event_get_target(e);
    const char * v = lv_textarea_get_text(ta);
    if (!v) return;
    char cur[32];
    water_reading_text(cur, sizeof cur);
    if (strcmp(v, cur) == 0) return;                      /* unchanged */
    char t[32]; size_t o = 0;
    for (; *v && o + 1 < sizeof t; v++) {                  /* "1.234,567" or "1234,567" -> 1234.567 */
        if (isdigit((unsigned char)*v)) t[o++] = *v;
        else if (*v == ',' || *v == '.') t[o++] = '.';
    }
    t[o] = 0;
    /* thousands dots: keep only the last separator */
    char * last = strrchr(t, '.');
    if (last) { char u[32]; size_t k = 0; for (char * p = t; *p; p++) if (*p != '.' || p == last) u[k++] = *p; u[k] = 0; snprintf(t, sizeof t, "%s", u); }
    if (!t[0]) {
        settings.water_offset_m3 = 0;
    } else if (water_raw_m3() > 0) {                       /* energy.h: whichever water source */
        double want = strtod(t, NULL);
        settings.water_offset_m3 = want - water_raw_m3();
    } else {
        return;                                            /* no meter reading to compare with */
    }
    settings_save();
    fprintf(stderr, "[settings] water meter correction %.4f m3\n", settings.water_offset_m3);
    if (c != LV_EVENT_DELETE) {
        water_reading_text(cur, sizeof cur);
        lv_textarea_set_text(ta, cur);
    }
}

/* ============== Ventilation via Homey (vent_homey.c) ============== */
/* A plain fan (off / low / high) on two relays Homey knows, e.g. a Shelly
 * Plus 2PM in switch mode. Pick the two relay devices and which relays make
 * "Laag" and "Hoog"; the ventilation tile then drives them. */
#define VH_MAX 256
typedef struct { char id[HY_ID_LEN]; char cap[24]; char label[HY_NAME_LEN + 24]; } vh_opt_t;
static vh_opt_t vh_opt[VH_MAX];
static int  vh_n;
static int vh_cmp(const void * a, const void * b) {
    return strncasecmp(((const vh_opt_t *)a)->label, ((const vh_opt_t *)b)->label, sizeof ((const vh_opt_t *)a)->label);
}
static void vh_save(void) { settings_save(); }
static void on_vh_enable(lv_event_t * e) {
    settings.vent_homey = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    vh_save();
}
static void on_vh_relay(lv_event_t * e) {
    int which = (int)(intptr_t)lv_event_get_user_data(e);
    int sel = (int)lv_dropdown_get_selected(lv_event_get_target(e));
    char * dst = which ? settings.vent_hy_r2 : settings.vent_hy_r1;
    size_t n = which ? sizeof settings.vent_hy_r2 : sizeof settings.vent_hy_r1;
    char * cdst = which ? settings.vent_hy_c2 : settings.vent_hy_c1;
    size_t cn = which ? sizeof settings.vent_hy_c2 : sizeof settings.vent_hy_c1;
    int ok = sel > 0 && sel <= vh_n;
    snprintf(dst, n, "%s", ok ? vh_opt[sel - 1].id : "");
    snprintf(cdst, cn, "%s", ok && strcmp(vh_opt[sel - 1].cap, "onoff") ? vh_opt[sel - 1].cap : "");
    vh_save();
}
static void on_vh_map(lv_event_t * e) {
    int which = (int)(intptr_t)lv_event_get_user_data(e);
    int mask = (int)lv_dropdown_get_selected(lv_event_get_target(e)) + 1;   /* 1, 2, 3 */
    if (which) settings.vent_hy_high = mask; else settings.vent_hy_low = mask;
    vh_save();
}
static lv_obj_t * vh_dropdown(lv_obj_t * row, const char * opts, int sel, lv_event_cb_t cb, int which) {
    lv_obj_t * dd = lv_dropdown_create(row);
    lv_dropdown_set_options(dd, opts);
    lv_dropdown_set_selected(dd, (uint16_t)sel);
    lv_obj_set_width(dd, SX(380));
    lv_obj_align(dd, LV_ALIGN_RIGHT_MID, SX(-12), 0);
    lv_obj_add_event_cb(dd, cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)which);
    return dd;
}
static void open_vent_homey_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Ventilatie via Homey", "Ventilation via Homey"), 620);
    int y = 70;
    lv_obj_t * r = panel_row(p, y, tr("Ventilatie-tegel via Homey", "Ventilation tile via Homey"), NULL);
    row_switch(r, settings.vent_homey, on_vh_enable);
    y += 82;

    /* Every switchable on/off capability of every Homey device, sorted by
     * name, "(geen)" first. A multi-channel device (a Shelly 2PM in some
     * Homey apps: onoff.1 / onoff.2 instead of onoff) gives one entry per
     * channel. Was the first 40 devices with a plain "onoff" only, so a
     * relay could be missing from the list. */
    static char opts[VH_MAX * (HY_NAME_LEN + 28) + 16];
    int sel1 = 0, sel2 = 0;
    size_t o = (size_t)snprintf(opts, sizeof opts, "%s", tr("(geen)", "(none)"));
    vh_n = 0;
    homey_lock();
    for (int i = 0; i < homey_state.ndev && vh_n < VH_MAX; i++) {
        const hy_dev_t * d = &homey_state.dev[i];
        if (homey_read_only(d) || d->kind == HY_K_COVER) continue;
        int chans = 0;
        for (int c = 0; c < d->ncap; c++)
            if (!strncmp(d->cap[c].id, "onoff", 5) && (!d->cap[c].id[5] || d->cap[c].id[5] == '.') && d->cap[c].setable) chans++;
        for (int c = 0; c < d->ncap && vh_n < VH_MAX; c++) {
            const hy_cap_t * k = &d->cap[c];
            if (strncmp(k->id, "onoff", 5) || (k->id[5] && k->id[5] != '.') || !k->setable) continue;
            vh_opt_t * v = &vh_opt[vh_n++];
            char nm[HY_NAME_LEN];
            snprintf(nm, sizeof nm, "%s", d->name);
            hy_fold_text(nm);
            for (char * ch = nm; *ch; ch++) if (*ch == '\n') *ch = ' ';
            snprintf(v->id, sizeof v->id, "%s", d->id);
            snprintf(v->cap, sizeof v->cap, "%s", k->id);
            if (chans > 1) snprintf(v->label, sizeof v->label, "%s (%s)", nm, k->id);
            else snprintf(v->label, sizeof v->label, "%s", nm);
        }
    }
    homey_unlock();
    if (vh_n > 1) qsort(vh_opt, (size_t)vh_n, sizeof vh_opt[0], vh_cmp);
    const char * c1 = settings.vent_hy_c1[0] ? settings.vent_hy_c1 : "onoff";
    const char * c2 = settings.vent_hy_c2[0] ? settings.vent_hy_c2 : "onoff";
    for (int i = 0; i < vh_n; i++) {
        if (!strcmp(vh_opt[i].id, settings.vent_hy_r1) && !strcmp(vh_opt[i].cap, c1)) sel1 = i + 1;
        if (!strcmp(vh_opt[i].id, settings.vent_hy_r2) && !strcmp(vh_opt[i].cap, c2)) sel2 = i + 1;
        if (o < sizeof opts) o += (size_t)snprintf(opts + o, sizeof opts - o, "\n%s", vh_opt[i].label);
    }

    r = panel_row(p, y, tr("Relais 1", "Relay 1"), NULL);
    vh_dropdown(r, opts, sel1, on_vh_relay, 0);
    y += 82;
    r = panel_row(p, y, tr("Relais 2", "Relay 2"), NULL);
    vh_dropdown(r, opts, sel2, on_vh_relay, 1);
    y += 82;
    const char * mopts = tr("Relais 1 aan\nRelais 2 aan\nBeide aan", "Relay 1 on\nRelay 2 on\nBoth on");
    r = panel_row(p, y, tr("Stand Laag", "Position Low"), NULL);
    vh_dropdown(r, mopts, ((settings.vent_hy_low & 3) ? (settings.vent_hy_low & 3) : 1) - 1, on_vh_map, 0);
    y += 82;
    r = panel_row(p, y, tr("Stand Hoog", "Position High"), NULL);
    vh_dropdown(r, mopts, ((settings.vent_hy_high & 3) ? (settings.vent_hy_high & 3) : 2) - 1, on_vh_map, 1);
    y += 82;

    lv_obj_t * hint = lv_label_create(p);
    lv_obj_set_style_text_font(hint, SF(16), 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x88aabb), 0);
    lv_obj_set_width(hint, SX(800));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    if (!settings.enable_homey || vh_n == 0)
        lv_label_set_text(hint, tr("Zet eerst Homey aan (Instellingen > Homey): hier verschijnen de schakelaars die Homey kent.",
                                   "Switch Homey on first (Settings > Homey): its switches appear here."));
    else
        lv_label_set_text(hint, tr("Uit = beide relais uit. De tegel toont Laag / Hoog / Uit / Timer (10-30 min hoog, daarna "
                                   "terug). FreeToon zet altijd eerst het ene relais uit en dan het andere aan.",
                                   "Off = both relays off. The tile shows Low / High / Off / Timer (10-30 min high, then back). "
                                   "FreeToon always switches one relay off before the other on."));
    lv_obj_align(hint, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
}

static void on_int_video(lv_event_t * e) {
    settings.video_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    video_set_enabled(settings.video_enabled);   /* Toon 1: warm pipeline on/off now */
}

static void open_ha_entities_modal(lv_event_t * e);

static void open_energy_stats(lv_event_t * e) {
    (void)e;
    modal_close(NULL);
    ui_push(screen_stats_create());
}

static void open_integrations_modal(lv_event_t * e) {
    (void)e;
    /* wide, with a free strip right of the rows to scroll (as Scherm): a
     * long list of switches */
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Integraties", "Integrations"), 710);
    /* more rows than a 600 px screen holds (Ventilatie via Homey): scroll */
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;

    lv_obj_t * r;
    r = panel_row(p, y, tr("Energiebron", "Energy source"), NULL);
    dd_energy_src = lv_dropdown_create(r);
    lv_dropdown_set_options(dd_energy_src,
        tr("Toon meteradapter\nHomeWizard P1\nZuidwijk / ESPHome P1\nHome Assistant",
           "Toon meteradapter\nHomeWizard P1\nZuidwijk / ESPHome P1\nHome Assistant"));
    lv_dropdown_set_selected(dd_energy_src, settings.energy_source);
    lv_obj_set_width(dd_energy_src, SX(300));
    lv_obj_align(dd_energy_src, LV_ALIGN_RIGHT_MID, SX(-12), 0);
    lv_obj_add_event_cb(dd_energy_src, on_int_energy_src, LV_EVENT_VALUE_CHANGED, NULL);
    y += 84;

    /* After a switch from the meter adapter to a P1: repair the jump in the
     * gas/electricity history (rrd_repair.c). Master only — hcb_rrd is local. */
    if (!settings.client_mode) {
        r = panel_row(p, y, tr("Energiegeschiedenis", "Energy history"), NULL);
        lv_obj_t * b = lv_btn_create(r);
        lv_obj_set_size(b, SX(300), SY(44));
        lv_obj_align(b, LV_ALIGN_RIGHT_MID, SX(-12), 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x2a4a6a), 0);
        lv_obj_set_style_radius(b, 10, 0);
        lv_obj_add_event_cb(b, open_history_fix, LV_EVENT_CLICKED, NULL);
        lv_obj_t * bl = lv_label_create(b);
        lv_label_set_text(bl, tr("Controleren / herstellen", "Check / repair"));
        lv_obj_set_style_text_color(bl, lv_color_hex(0xffffff), 0);
        lv_obj_set_style_text_font(bl, SF(18), 0);
        lv_obj_center(bl);
        y += 84;
    }

    /* Zuidwijk SlimmeLezer (or any ESPHome `dsmr` reader) — needs ESPHome's
     * web_server enabled on port 80, which Zuidwijk's stock config ships with. */
    r = panel_row(p, y, tr("Zuidwijk/ESPHome P1 host", "Zuidwijk/ESPHome P1 host"), NULL);
    {
        lv_obj_t * ta = lv_textarea_create(r);
        lv_obj_set_size(ta, SX(300), SY(44));
        lv_obj_align(ta, LV_ALIGN_RIGHT_MID, SX(-12), 0);
        lv_textarea_set_one_line(ta, true);
        lv_textarea_set_placeholder_text(ta, "192.168.1.20 / slimmelezer.local");
        lv_textarea_set_text(ta, settings.p1esp_host);
        lv_obj_add_event_cb(ta, on_int_p1esp_host, LV_EVENT_ALL, NULL);
    }
    y += 84;

    /* HomeWizard devices: local API v1 must be switched on per device in the
     * HomeWizard Energy app (Settings > Meters > <meter> > Local API). */
    s_hw_fields[0] = (hw_field_t){ settings.p1_elec_host,  sizeof settings.p1_elec_host,  1, &settings.enable_p1_elec };
    s_hw_fields[1] = (hw_field_t){ settings.p1_water_host, sizeof settings.p1_water_host, 1, &settings.enable_p1_water };
    s_hw_fields[2] = (hw_field_t){ settings.hw_kwh_host,   sizeof settings.hw_kwh_host,   1, NULL };

    r = panel_row(p, y, tr("HomeWizard P1 (elektriciteit + gas)", "HomeWizard P1 (electricity + gas)"), NULL);
    sw_int_p1_elec = row_switch(r, settings.enable_p1_elec, on_int_p1_elec);
    s_hw_enable_sw[0] = sw_int_p1_elec;
    hw_textarea(r, 220, -84, &s_hw_fields[0], tr("IP P1-meter", "P1 meter IP"));
    y += 84;

    r = panel_row(p, y, tr("Watermeter (HomeWizard)", "Water meter (HomeWizard)"), NULL);
    sw_int_p1_water = row_switch(r, settings.enable_p1_water, on_int_p1_water);
    s_hw_enable_sw[1] = sw_int_p1_water;
    hw_textarea(r, 220, -84, &s_hw_fields[1], tr("IP HomeWizard", "HomeWizard IP"));
    y += 84;

    /* oepi-loepi's ToonWater ESP sensor: filled in = the water meter reads it
     * instead of the HomeWizard HWE-WTR. */
    r = panel_row(p, y, tr("ToonWater-sensor (oepi-loepi)", "ToonWater sensor (oepi-loepi)"), NULL);
    {
        lv_obj_t * ta = lv_textarea_create(r);
        lv_obj_set_size(ta, SX(300), SY(44));
        lv_obj_align(ta, LV_ALIGN_RIGHT_MID, SX(-12), 0);
        lv_textarea_set_one_line(ta, true);
        lv_textarea_set_placeholder_text(ta, tr("IP, leeg = HomeWizard", "IP, empty = HomeWizard"));
        lv_textarea_set_text(ta, settings.toonwater_host);
        lv_obj_add_event_cb(ta, on_int_toonwater_host, LV_EVENT_ALL, NULL);
    }
    y += 84;

    r = panel_row(p, y, tr("Watertegel: verbruik vandaag", "Water tile: usage today"), NULL);
    row_switch(r, settings.water_tile_mode, on_water_tile_mode);
    y += 84;

    /* the physical meter's reading: sets the correction */
    r = panel_row(p, y, tr("Meterstand water (m³)", "Water meter reading (m³)"), NULL);
    {
        lv_obj_t * ta = lv_textarea_create(r);
        lv_obj_set_size(ta, SX(300), SY(44));
        lv_obj_align(ta, LV_ALIGN_RIGHT_MID, SX(-12), 0);
        lv_textarea_set_one_line(ta, true);
        lv_textarea_set_accepted_chars(ta, "0123456789.,");
        lv_textarea_set_placeholder_text(ta, tr("zoals op de meter", "as on the meter"));
        char cur[32];
        water_reading_text(cur, sizeof cur);
        lv_textarea_set_text(ta, cur);
        lv_obj_add_event_cb(ta, on_water_reading, LV_EVENT_ALL, NULL);
    }
    y += 84;

    r = panel_row(p, y, tr("HomeWizard kWh-meter (zon)", "HomeWizard kWh meter (solar)"), NULL);
    hw_textarea(r, 300, -12, &s_hw_fields[2], tr("IP, leeg = HA-sensor", "IP, empty = HA sensor"));
    y += 84;

    /* Second PV system (e.g. east + west on two inverters): added to the first. */
    s_hw_fields[3 + 2 * HW_SOCKET_MAX] =
        (hw_field_t){ settings.hw_kwh2_host, sizeof settings.hw_kwh2_host, 1, NULL };
    r = panel_row(p, y, tr("HomeWizard kWh-meter 2 (zon)", "HomeWizard kWh meter 2 (solar)"), NULL);
    hw_textarea(r, 300, -12, &s_hw_fields[3 + 2 * HW_SOCKET_MAX],
                tr("IP, leeg = niet in gebruik", "IP, empty = not used"));
    y += 84;

    for (int i = 0; i < HW_SOCKET_MAX; i++) {
        s_hw_fields[3 + 2 * i]     = (hw_field_t){ settings.hw_socket_name[i], sizeof settings.hw_socket_name[i], 0, NULL };
        s_hw_fields[3 + 2 * i + 1] = (hw_field_t){ settings.hw_socket_host[i], sizeof settings.hw_socket_host[i], 1, NULL };
        char t[48];
        snprintf(t, sizeof t, tr("HomeWizard stekker %d", "HomeWizard socket %d"), i + 1);
        r = panel_row(p, y, t, NULL);
        hw_textarea(r, 190, -12,  &s_hw_fields[3 + 2 * i + 1], "IP");
        hw_textarea(r, 190, -212, &s_hw_fields[3 + 2 * i],     tr("Naam", "Name"));
        y += 84;
    }

    {
        lv_obj_t * hint = lv_label_create(p);
        lv_obj_set_style_text_font(hint, SF(16), 0);
        lv_obj_set_style_text_color(hint, lv_color_hex(0x88aabb), 0);
        lv_obj_set_width(hint, SX(800));
        lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
        lv_label_set_text(hint,
            tr("HomeWizard: zet per meter/stekker 'Lokale API' aan in de HomeWizard Energy-app "
               "en geef het apparaat een vast IP-adres in je router. Stekkers staan op het "
               "Apparaten-scherm. Werkt direct, zonder herstart.",
               "HomeWizard: switch on 'Local API' per meter/socket in the HomeWizard Energy app "
               "and give the device a fixed IP address in your router. Sockets appear on the "
               "Devices screen. Applies at once, no restart."));
        lv_obj_align(hint, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
        y += 64;
    }

    r = panel_row(p, y, tr("Itho-ventilatie", "Itho ventilation"), NULL);
    sw_int_vent = row_switch(r, settings.enable_vent, on_int_vent);
    y += 84;

    /* a plain fan on two relays via Homey (e.g. a Shelly Plus 2PM) */
    r = panel_row(p, y, tr("Ventilatie via Homey (Shelly)", "Ventilation via Homey (Shelly)"), NULL);
    {
        lv_obj_t * b = lv_btn_create(r);
        lv_obj_set_size(b, SX(150), SY(44));
        lv_obj_align(b, LV_ALIGN_RIGHT_MID, SX(-4), 0);
        lv_obj_add_event_cb(b, open_vent_homey_modal, LV_EVENT_CLICKED, NULL);
        lv_obj_t * bl = lv_label_create(b);
        lv_label_set_text(bl, tr("Instellen", "Configure"));
        lv_obj_center(bl);
    }
    y += 84;

    r = panel_row(p, y, tr("Home Assistant (gordijnen, Life360)", "Home Assistant (curtains, Life360)"), NULL);
    sw_int_ha = row_switch(r, settings.enable_ha, on_int_ha);
    y += 84;

    r = panel_row(p, y, tr("Videostream / Camera knop", "Video stream / Camera button"), NULL);
    row_switch(r, settings.video_enabled, on_int_video);
    y += 84;

    r = panel_row(p, y, tr("Offline tegels volledig verbergen", "Hide offline tiles entirely"), NULL);
    sw_int_hide_offline = row_switch(r, settings.hide_offline_tiles, on_int_hide_offline);
    y += 92;

    lbl_integ_hint = lv_label_create(p);
    lv_obj_set_style_text_font(lbl_integ_hint, SF(18), 0);
    lv_obj_set_style_text_color(lbl_integ_hint, lv_color_hex(0x88aabb), 0);
    lv_obj_set_width(lbl_integ_hint, SX(800));
    lv_label_set_long_mode(lbl_integ_hint, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_integ_hint,
        tr("Itho-ventilatie, Home Assistant aan/uit en de ESPHome-P1 "
           "werken pas na een herstart van toonui.",
           "Itho ventilation, Home Assistant on/off and the ESPHome P1 "
           "take effect after a toonui restart."));
    lv_obj_align(lbl_integ_hint, LV_ALIGN_TOP_LEFT, SX(4), SY(y));

    /* Button to open the HA entity configuration modal. */
    lv_obj_t * b_ha = lv_btn_create(p);
    lv_obj_set_size(b_ha, SX(420), SY(50));
    lv_obj_align(b_ha, LV_ALIGN_TOP_LEFT, SX(4), SY(y) + 60);
    lv_obj_set_style_bg_color(b_ha, lv_color_hex(0x335577), 0);
    lv_obj_add_event_cb(b_ha, open_ha_entities_modal, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bhl = lv_label_create(b_ha);
    lv_obj_set_style_text_color(bhl, lv_color_hex(0xffffff), 0);
    lv_label_set_text(bhl, tr("HA-entiteiten instellen...", "Configure HA entities..."));
    lv_obj_center(bhl);
}

/* ============== HA entity configuration modal ============== */
static lv_obj_t * ta_ha_host            = NULL;
static lv_obj_t * ta_ha_token           = NULL;
static lv_obj_t * ta_curtain_entity     = NULL;
static lv_obj_t * ta_curtain_bat_a      = NULL;
static lv_obj_t * ta_curtain_bat_b      = NULL;
static lv_obj_t * ta_blinds_entity      = NULL;
static lv_obj_t * ta_blinds_bat_a       = NULL;
static lv_obj_t * ta_blinds_bat_b       = NULL;
static lv_obj_t * ta_doorbell_entity    = NULL;
static lv_obj_t * ta_doorbell_camera    = NULL;
static lv_obj_t * ta_doorbell_seconds   = NULL;
static lv_obj_t * ta_doorbell_stream    = NULL;
static lv_obj_t * ta_doorbell_start     = NULL;   /* Camera tile: HA entity to start the stream */
static lv_obj_t * ta_life360_a_entity   = NULL;
static lv_obj_t * ta_life360_a_name     = NULL;
static lv_obj_t * ta_life360_b_entity   = NULL;
static lv_obj_t * ta_life360_b_name     = NULL;
static lv_obj_t * ta_life360_c_entity   = NULL;
static lv_obj_t * ta_life360_c_name     = NULL;
static lv_obj_t * ta_calendar_ha_entity = NULL;
static lv_obj_t * ta_ha_power_entity    = NULL;
static lv_obj_t * ta_ha_gas_entity      = NULL;
static lv_obj_t * ta_ha_solar_entity    = NULL;
static lv_obj_t * ta_ha_solar_total     = NULL;

/* Browse-button context — heap-allocated, freed when the button is deleted. */
struct ha_browse_ctx {
    lv_obj_t * ta;
    char       domain[32];
};

static void on_browse_delete(lv_event_t * e) {
    void * ctx = lv_event_get_user_data(e);
    if (ctx) free(ctx);
}

static void on_ha_browse(lv_event_t * e) {
    struct ha_browse_ctx * ctx = lv_event_get_user_data(e);
    if (!ctx) return;
    kb_hide();
    screen_ha_picker_open(ctx->domain, ctx->ta);
    /* Note: do NOT free(ctx) here — the browse button can be clicked
     * multiple times while the modal is open. ctx is freed when the button
     * is deleted via on_browse_delete. */
}

/* Helper: add a labelled textarea row to the modal panel. Returns the
 * y position for the next row. If `domain` is non-NULL a small browse
 * button is placed next to the textarea — tapping it opens the
 * HA entity picker filtered to that domain. */
static int ha_field_row(lv_obj_t * p, int y, const char * label,
                        const char * value, const char * placeholder,
                        int width, lv_obj_t ** ta_out,
                        const char * domain) {
    lv_obj_t * lb = lv_label_create(p);
    lv_obj_set_style_text_color(lb, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lb, SF(18), 0);
    lv_label_set_text(lb, label);
    lv_obj_align(lb, LV_ALIGN_TOP_LEFT, SX(4), y + 4);

    lv_obj_t * ta = lv_textarea_create(p);
    lv_obj_set_size(ta, width, SY(36));
    lv_obj_align(ta, LV_ALIGN_TOP_LEFT, SX(260), y);
    lv_textarea_set_one_line(ta, true);
    if (placeholder) lv_textarea_set_placeholder_text(ta, placeholder);
    if (value && value[0]) lv_textarea_set_text(ta, value);
    *ta_out = ta;

    /* Browse button for entity fields */
    if (domain) {
        struct ha_browse_ctx * ctx = malloc(sizeof(*ctx));
        if (ctx) {
            ctx->ta = ta;
            snprintf(ctx->domain, sizeof(ctx->domain), "%s", domain);
            lv_obj_t * b = lv_btn_create(p);
            lv_obj_set_size(b, SX(46), SY(36));
            lv_obj_align(b, LV_ALIGN_TOP_LEFT,
                         SX(260) + width + SX(6), y);
            lv_obj_set_style_radius(b, 6, 0);
            lv_obj_t * bl = lv_label_create(b);
            lv_label_set_text(bl, LV_SYMBOL_LIST);
            lv_obj_set_style_text_font(bl, SF(18), 0);
            lv_obj_center(bl);
            lv_obj_add_event_cb(b, on_ha_browse, LV_EVENT_CLICKED, ctx);
            lv_obj_add_event_cb(b, on_browse_delete, LV_EVENT_DELETE, ctx);
        }
    }
    return y + 44;
}

static void on_ha_entities_save(lv_event_t * e) {
    (void)e;
    if (ta_ha_host) {
        const char * v = lv_textarea_get_text(ta_ha_host);
        snprintf(settings.ha_host, sizeof settings.ha_host, "%s", v ? v : "");
    }
    if (ta_ha_token) {
        const char * tk = lv_textarea_get_text(ta_ha_token);
        if (tk && tk[0]) ha_set_token(tk);   /* write /mnt/data/ha.cfg */
    }
    #define SAVE_TA(ta, field) do { \
        if (ta) { const char * v = lv_textarea_get_text(ta); \
                  snprintf(field, sizeof field, "%s", v ? v : ""); } \
    } while(0)
    SAVE_TA(ta_curtain_entity,     settings.curtain_entity);
    SAVE_TA(ta_curtain_bat_a,      settings.curtain_bat_a);
    SAVE_TA(ta_curtain_bat_b,      settings.curtain_bat_b);
    SAVE_TA(ta_blinds_entity,      settings.blinds_entity);
    SAVE_TA(ta_blinds_bat_a,       settings.blinds_bat_a);
    SAVE_TA(ta_blinds_bat_b,       settings.blinds_bat_b);
    SAVE_TA(ta_doorbell_entity,    settings.doorbell_entity);
    SAVE_TA(ta_doorbell_camera,    settings.doorbell_camera);
    SAVE_TA(ta_doorbell_stream,    settings.doorbell_stream_url);
    SAVE_TA(ta_doorbell_start,     settings.doorbell_start);
    SAVE_TA(ta_life360_a_entity,   settings.life360_a_entity);
    SAVE_TA(ta_life360_a_name,     settings.life360_a_name);
    SAVE_TA(ta_life360_b_entity,   settings.life360_b_entity);
    SAVE_TA(ta_life360_b_name,     settings.life360_b_name);
    SAVE_TA(ta_life360_c_entity,   settings.life360_c_entity);
    SAVE_TA(ta_life360_c_name,     settings.life360_c_name);
    SAVE_TA(ta_calendar_ha_entity, settings.calendar_ha_entity);
    SAVE_TA(ta_ha_power_entity,    settings.ha_power_entity);
    SAVE_TA(ta_ha_gas_entity,      settings.ha_gas_entity);
    SAVE_TA(ta_ha_solar_entity,    settings.ha_solar_entity);
    SAVE_TA(ta_ha_solar_total,     settings.ha_solar_total_entity);
    if (ta_doorbell_seconds) {
        const char * v = lv_textarea_get_text(ta_doorbell_seconds);
        int iv = v ? atoi(v) : 30;
        if (iv < 3) iv = 3;
        if (iv > 300) iv = 300;
        settings.doorbell_seconds = iv;
    }
    #undef SAVE_TA
    /* After the fields above: ha_start() decides on the doorbell worker from
     * the entity/camera just saved. It reconnects a running client instead
     * of starting a second one. */
    ha_start();
    if (settings.enable_ha && settings.ha_host[0] && !settings.client_mode)
        ha_mqtt_start();                  /* once; as main.c does at boot */
    modal_close(e);                       /* persists settings, closes sub-modal, restores parent */
}

/* Push the dynamic device manager (add/remove/pin lights, covers, switches,
 * scripts, scenes). The HA-entities modal stays open underneath, so the user
 * returns to it when they pop back. */
static void on_manage_devices(lv_event_t * e) {
    (void)e;
    ui_push(screen_ha_devices_create());
}

static void open_ha_entities_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open("Home Assistant", 980);
    int y = (DISP_VER < 600) ? 86 : 70;
    const int tw = SX(480);

    /* Enable toggle — makes this a self-contained HA config (like the
       Domoticz tile), so the dedicated Settings tile is all you need. */
    lv_obj_t * r_en = panel_row(p, y, tr("Home Assistant inschakelen", "Home Assistant enabled"), NULL);
    row_switch(r_en, settings.enable_ha, on_int_ha);
    y += 82;

    /* HA host */
    lv_obj_t * lh = lv_label_create(p);
    lv_obj_set_style_text_color(lh, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lh, SF(22), 0);
    lv_label_set_text(lh, tr("HA-host:", "HA host:"));
    lv_obj_align(lh, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_ha_host = lv_textarea_create(p);
    lv_obj_set_size(ta_ha_host, tw, SY(44));
    lv_obj_align(ta_ha_host, LV_ALIGN_TOP_LEFT, SX(260), y - 4);
    lv_textarea_set_one_line(ta_ha_host, true);
    /* ip:port, or a full URL — https:// is accepted (see homeassistant.c). */
    lv_textarea_set_placeholder_text(ta_ha_host, "192.168.1.10:8123 of https://ha.thuis.nl");
    lv_textarea_set_text(ta_ha_host, settings.ha_host);
    y += 56;

    /* HA Long-Lived Access Token -> /mnt/data/ha.cfg. HA auth is a token (no
     * user/pass); create one in HA at Profile -> Long-Lived Access Tokens.
     * Long to type on the panel — easier to paste via the web UI on :10081 —
     * but settable here so the on-device config is complete. */
    lv_obj_t * ltk = lv_label_create(p);
    lv_obj_set_style_text_color(ltk, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(ltk, SF(22), 0);
    lv_label_set_text(ltk, tr("HA-token:", "HA token:"));
    lv_obj_align(ltk, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_ha_token = lv_textarea_create(p);
    lv_obj_set_size(ta_ha_token, tw, SY(44));
    lv_obj_align(ta_ha_token, LV_ALIGN_TOP_LEFT, SX(260), y - 4);
    lv_textarea_set_one_line(ta_ha_token, true);
    lv_textarea_set_password_mode(ta_ha_token, true);
    lv_textarea_set_placeholder_text(ta_ha_token, "Long-Lived Access Token");
    { char tok[256]; ha_get_token(tok, sizeof tok); if (tok[0]) lv_textarea_set_text(ta_ha_token, tok); }
    y += 56;

    /* ── Devices ── (dynamic list: lights, covers, switches, scripts, scenes) */
    lv_obj_t * lsec = lv_label_create(p);
    lv_obj_set_style_text_color(lsec, lv_color_hex(0x44aaff), 0);
    lv_obj_set_style_text_font(lsec, SF(22), 0);
    lv_label_set_text(lsec, tr("Apparaten", "Devices"));
    lv_obj_align(lsec, LV_ALIGN_TOP_LEFT, SX(4), y);
    y += 36;
    {
        lv_obj_t * hint = lv_label_create(p);
        lv_obj_set_style_text_color(hint, lv_color_hex(0x88aabb), 0);
        lv_obj_set_style_text_font(hint, SF(18), 0);
        lv_label_set_text(hint, tr("Lampen, zonwering, schakelaars, scripts en scenes -\n"
                                    "te zien achter de Apparaten-knop op start.",
                                    "Lights, covers, switches, scripts and scenes -\n"
                                    "shown behind the home Devices button."));
        lv_obj_align(hint, LV_ALIGN_TOP_LEFT, SX(4), y);
        y += 52;
        lv_obj_t * bm = lv_btn_create(p);
        lv_obj_set_size(bm, SX(300), SY(48));
        lv_obj_align(bm, LV_ALIGN_TOP_LEFT, SX(4), y);
        lv_obj_set_style_bg_color(bm, lv_color_hex(0x2e5e8a), 0);
        lv_obj_set_style_radius(bm, 8, 0);
        lv_obj_add_event_cb(bm, on_manage_devices, LV_EVENT_CLICKED, NULL);
        lv_obj_t * bml = lv_label_create(bm);
        lv_obj_set_style_text_color(bml, lv_color_hex(0xffffff), 0);
        lv_obj_set_style_text_font(bml, SF(20), 0);
        lv_label_set_text(bml, tr("Apparaten beheren...", "Manage devices..."));
        lv_obj_center(bml);
        y += 60;
    }

    /* ── Energy ── */
    lsec = lv_label_create(p);
    lv_obj_set_style_text_color(lsec, lv_color_hex(0x44aaff), 0);
    lv_obj_set_style_text_font(lsec, SF(22), 0);
    lv_label_set_text(lsec, tr("Energie", "Energy"));
    lv_obj_align(lsec, LV_ALIGN_TOP_LEFT, SX(4), y);
    y += 36;
    {
        lv_obj_t * hint = lv_label_create(p);
        lv_obj_set_style_text_color(hint, lv_color_hex(0x88aabb), 0);
        lv_obj_set_style_text_font(hint, SF(18), 0);
        lv_label_set_text(hint, tr(
            "Stroom/gas worden alleen gebruikt als de energiebron op\n"
            "'Home Assistant' staat (Integraties). Zon werkt altijd.",
            "Power/gas are only used when the energy source is set to\n"
            "'Home Assistant' (Integrations). Solar always applies."));
        lv_obj_align(hint, LV_ALIGN_TOP_LEFT, SX(4), y);
        y += 52;
    }
    y = ha_field_row(p, y, tr("Stroom nu (W):", "Power now (W):"),
                     settings.ha_power_entity, "sensor.power_consumption", tw,
                     &ta_ha_power_entity, "sensor");
    y = ha_field_row(p, y, tr("Gasmeter (m³):", "Gas meter (m³):"),
                     settings.ha_gas_entity, "sensor.gas_consumption", tw,
                     &ta_ha_gas_entity, "sensor");
    y = ha_field_row(p, y, tr("Zonnepanelen (W):", "Solar production (W):"),
                     settings.ha_solar_entity, "sensor.solar_power", tw,
                     &ta_ha_solar_entity, "sensor");
    y = ha_field_row(p, y, tr("Zon totaal (kWh):", "Solar total (kWh):"),
                     settings.ha_solar_total_entity, "sensor.solar_energy_total", tw,
                     &ta_ha_solar_total, "sensor");

    /* ── Doorbell ── */
    lsec = lv_label_create(p);
    lv_obj_set_style_text_color(lsec, lv_color_hex(0x44aaff), 0);
    lv_obj_set_style_text_font(lsec, SF(22), 0);
    lv_label_set_text(lsec, tr("Deurbel", "Doorbell"));
    lv_obj_align(lsec, LV_ALIGN_TOP_LEFT, SX(4), y);
    y += 36;
    y = ha_field_row(p, y, tr("Trigger-entiteit:", "Trigger entity:"), settings.doorbell_entity, "binary_sensor.deurbel", tw, &ta_doorbell_entity, "binary_sensor");
    y = ha_field_row(p, y, tr("Camera-entiteit:", "Camera entity:"), settings.doorbell_camera, "camera.voordeur", tw, &ta_doorbell_camera, "camera");
    y = ha_field_row(p, y, tr("Seconden tonen (3-300):", "Show seconds (3-300):"), NULL, "30", SX(120), &ta_doorbell_seconds, NULL);
    if (ta_doorbell_seconds) {
        char sec_str[8];
        snprintf(sec_str, sizeof(sec_str), "%d", settings.doorbell_seconds);
        lv_textarea_set_text(ta_doorbell_seconds, sec_str);
    }
    y = ha_field_row(p, y, tr("Camera-URL (MJPEG of JPEG):", "Camera URL (MJPEG or JPEG):"), settings.doorbell_stream_url, "http://.../stream.mjpeg of .../current.cgi", tw, &ta_doorbell_stream, NULL);
    /* Camera tile: the HA automation / script / button that starts the
     * stream before the overlay opens (a Eufy camera streams on request) */
    y = ha_field_row(p, y, tr("Start bij openen:", "Start on open:"), settings.doorbell_start, "automation.doorbell_start_p2p_stream", tw, &ta_doorbell_start, "automation");
    y += 8;

    /* ── Family / Trackers ── */
    lsec = lv_label_create(p);
    lv_obj_set_style_text_color(lsec, lv_color_hex(0x44aaff), 0);
    lv_obj_set_style_text_font(lsec, SF(22), 0);
    lv_label_set_text(lsec, tr("Trackers", "Trackers"));
    lv_obj_align(lsec, LV_ALIGN_TOP_LEFT, SX(4), y);
    y += 36;
    y = ha_field_row(p, y, tr("Tracker A entiteit:", "Tracker A entity:"), settings.life360_a_entity, "device_tracker.auto", tw, &ta_life360_a_entity, "device_tracker,person");
    y = ha_field_row(p, y, tr("Tracker A naam:", "Tracker A name:"), settings.life360_a_name, "Auto", tw, &ta_life360_a_name, NULL);
    y = ha_field_row(p, y, tr("Tracker B entiteit:", "Tracker B entity:"), settings.life360_b_entity, "device_tracker.google_pixel_6a", tw, &ta_life360_b_entity, "device_tracker,person");
    y = ha_field_row(p, y, tr("Tracker B naam:", "Tracker B name:"), settings.life360_b_name, "Telefoon", tw, &ta_life360_b_name, NULL);
    y = ha_field_row(p, y, tr("Tracker C entiteit:", "Tracker C entity:"), settings.life360_c_entity, "device_tracker.life360_member", tw, &ta_life360_c_entity, "device_tracker,person");
    y = ha_field_row(p, y, tr("Tracker C naam:", "Tracker C name:"), settings.life360_c_name, "Persoon", tw, &ta_life360_c_name, NULL);
    y += 8;

    /* ── Calendar ── */
    lsec = lv_label_create(p);
    lv_obj_set_style_text_color(lsec, lv_color_hex(0x44aaff), 0);
    lv_obj_set_style_text_font(lsec, SF(22), 0);
    lv_label_set_text(lsec, tr("Agenda", "Calendar"));
    lv_obj_align(lsec, LV_ALIGN_TOP_LEFT, SX(4), y);
    y += 36;
    y = ha_field_row(p, y, tr("HA-agenda-entiteit:", "HA calendar entity:"), settings.calendar_ha_entity, "calendar.gezin", tw, &ta_calendar_ha_entity, "calendar");
    y += 16;

    /* Save button */
    lv_obj_t * b_save = lv_btn_create(p);
    lv_obj_set_size(b_save, SX(240), SY(50));
    lv_obj_align(b_save, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_set_style_bg_color(b_save, lv_color_hex(0x2e6e3a), 0);
    lv_obj_set_style_radius(b_save, 8, 0);
    lv_obj_add_event_cb(b_save, on_ha_entities_save, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bsl = lv_label_create(b_save);
    lv_obj_set_style_text_color(bsl, lv_color_hex(0xffffff), 0);
    lv_label_set_text(bsl, tr("Opslaan & sluiten", "Save & close"));
    lv_obj_center(bsl);
}

/* ==================== Tile slots modal ====================
 * Phase 2 of marketplace work. Four dropdowns — one per right-column
 * home tile (Energy / Family / Vent / Water) — let the user replace the
 * built-in content with any installed marketplace integration. Empty
 * dropdown = "Built-in" (existing behaviour). The screen also doubles as
 * the picker triggered by long-press on a home tile (see tile_slot_open_picker).
 */
static lv_obj_t * dd_tile_slot[TILE_SLOT_COUNT];

/* One tile dropdown's choices: index 0 is "Geen" / "Ingebouwd (...)" (id ""), the rest -
 * built-in tile types, marketplace apps by their own name and picked Bluetooth sensors - in one
 * alphabetical list (case-insensitive). The option text, a picked index and the current binding
 * all go through slot_entries(), so they always agree. UI thread only (static buffer). */
typedef struct { char id[INTEG_ID_MAX + 8]; char label[INTEG_NAME_MAX + 8]; } slot_entry_t;
#define SLOT_ENTRIES_MAX (12 + MAX_INSTALLED_INTEGRATIONS + BLESENS_PICK_MAX)
static slot_entry_t g_slot_entries[SLOT_ENTRIES_MAX];

static void slot_entry_add(int * n, const char * id, const char * label) {
    if (*n >= SLOT_ENTRIES_MAX) return;
    snprintf(g_slot_entries[*n].id, sizeof g_slot_entries[*n].id, "%s", id);
    snprintf(g_slot_entries[*n].label, sizeof g_slot_entries[*n].label, "%s", label);
    (*n)++;
}

static int slot_entries(int slot) {
    int n = 0;
    if (slot == TILE_SLOT_DIM) {
        slot_entry_add(&n, "", tr("Geen", "None"));
    } else if (slot < 4) {
        slot_entry_add(&n, "", slot == 0 ? tr("Ingebouwd (Energie)", "Built-in (Energy)")
                             : slot == 1 ? tr("Ingebouwd (Familie)", "Built-in (Family)")
                             : slot == 2 ? tr("Ingebouwd (Ventilatie)", "Built-in (Ventilation)")
                             :             tr("Ingebouwd (Water)", "Built-in (Water)"));
        slot_entry_add(&n, "local:agenda", tr("Agenda", "Calendar"));
        slot_entry_add(&n, "local:waste",  tr("Afval", "Waste"));
        slot_entry_add(&n, "local:hue",    "Philips Hue");
    } else {
        slot_entry_add(&n, "", tr("Geen", "None"));
        slot_entry_add(&n, "local:energy", tr("Energie", "Energy"));
        slot_entry_add(&n, "local:family", tr("Familie", "Family"));
        slot_entry_add(&n, "local:vent",   tr("Ventilatie", "Ventilation"));
        slot_entry_add(&n, "local:water",  tr("Water", "Water"));
        slot_entry_add(&n, "local:agenda", tr("Agenda", "Calendar"));
        slot_entry_add(&n, "local:waste",  tr("Afval", "Waste"));
        slot_entry_add(&n, "local:wifiqr", tr("WiFi QR-code", "WiFi QR code"));
    }
    int total = tile_slots_integration_count();
    for (int i = 0; i < total; i++) {
        const integration_meta_t * m = tile_slots_integration_at(i);
        if (m) slot_entry_add(&n, m->id, tile_slots_integration_name(m));
    }
    if (slot >= 4 && slot != TILE_SLOT_DIM)
        for (int k = 0; k < BLESENS_PICK_MAX; k++)
            if (blesens_tile_enabled(k)) {
                char l[BLESENS_NAME_MAX + 8];
                snprintf(l, sizeof l, "BLE: %s", blesens_tile_label(k));
                slot_entry_add(&n, blesens_tile_id(k), l);
            }
    /* entry 0 stays first; the rest alphabetically (insertion sort, a few dozen entries) */
    for (int i = 2; i < n; i++) {
        slot_entry_t e = g_slot_entries[i];
        int k = i;
        while (k > 1 && strcasecmp(g_slot_entries[k - 1].label, e.label) > 0) {
            g_slot_entries[k] = g_slot_entries[k - 1];
            k--;
        }
        g_slot_entries[k] = e;
    }
    return n;
}

/* The option string for the dropdown: one label per line, in slot_entries() order. */
static void build_slot_options(int slot, char * out, size_t cap) {
    int n = slot_entries(slot);
    size_t o = 0;
    out[0] = 0;
    for (int i = 0; i < n && o + sizeof g_slot_entries[0].label + 2 < cap; i++)
        o += snprintf(out + o, cap - o, "%s%s", i ? "\n" : "", g_slot_entries[i].label);
}

/* Resolve dropdown index → binding id for the given slot. */
static const char * slot_dropdown_to_id(int slot, int idx) {
    int n = slot_entries(slot);
    return (idx > 0 && idx < n) ? g_slot_entries[idx].id : "";
}

static int slot_dropdown_from_id(int slot, const char * id) {
    if (!id || !id[0]) return 0;
    int n = slot_entries(slot);
    for (int i = 1; i < n; i++)
        if (!strcmp(g_slot_entries[i].id, id)
            || (!strcmp(id, "local:sonos") && !strcmp(g_slot_entries[i].id, "sonos"))) return i;
    return 0;
}

static void on_tile_slot_change(lv_event_t * e) {
    lv_obj_t * dd = lv_event_get_target(e);
    lv_dropdown_set_text(dd, NULL);            /* drop the "Home Assistant / Domoticz" caption */
    int slot = (int)(intptr_t)lv_event_get_user_data(e);
    int idx  = lv_dropdown_get_selected(dd);
    tile_slots_bind(slot, slot_dropdown_to_id(slot, idx));
}

static void on_modal_to_marketplace(lv_event_t * e) {
    modal_close(e);                       /* tears down this modal (async) */
    ui_push(screen_marketplace_create()); /* then open the marketplace */
}
static lv_obj_t * marketplace_button(lv_obj_t * parent) {
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_size(b, SX(250), SY(50));
    lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, SX(-4), SY(-8));
    lv_obj_set_style_bg_color(b, lv_color_hex(0x2e6e3a), 0);
    lv_obj_add_event_cb(b, on_modal_to_marketplace, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text_fmt(l, LV_SYMBOL_DOWNLOAD "  %s", tr("Marketplace openen", "Open Marketplace"));
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_center(l);
    return b;
}

static void open_tile_slots_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Tegelslots", "Tile slots"), 500);

    /* 8 real physical slots hosted in a vertical scroller */
    lv_obj_t * sc = lv_obj_create(p);
    lv_obj_set_size(sc, SX(820), (DISP_VER < 600) ? 250 : SY(320));
    lv_obj_align(sc, LV_ALIGN_TOP_LEFT, 0, SY(64));
    lv_obj_set_style_bg_opa(sc, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(sc, 0, 0);
    lv_obj_set_style_pad_all(sc, 0, 0);
    lv_obj_set_scroll_dir(sc, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(sc, LV_SCROLLBAR_MODE_AUTO);

    int y = 0;

    /* Section 1: Startscherm (4 vaste tegels) */
    lv_obj_t * sec1 = lv_label_create(sc);
    lv_obj_set_style_text_font(sec1, SF(20), 0);
    lv_obj_set_style_text_color(sec1, lv_color_hex(0xffcc44), 0);
    lv_label_set_text(sec1, tr("Startscherm (4 vaste tegels)", "Home screen (4 fixed tiles)"));
    lv_obj_align(sec1, LV_ALIGN_TOP_LEFT, SX(8), y + 6);
    y += 34;

    for (int s = 0; s < 4; s++) {
        lv_obj_t * row = lv_obj_create(sc);
        lv_obj_set_size(row, SX(790), SY(72));
        lv_obj_align(row, LV_ALIGN_TOP_LEFT, SX(4), y);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x152033), 0);
        lv_obj_set_style_radius(row, 10, 0);
        lv_obj_set_style_pad_all(row, 8, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t * lbl = lv_label_create(row);
        lv_obj_set_style_text_font(lbl, SF(22), 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xffffff), 0);
        lv_label_set_text(lbl, tile_slot_label(s));
        lv_obj_align(lbl, LV_ALIGN_LEFT_MID, SX(8), 0);

        char slot_opts[1024];
        build_slot_options(s, slot_opts, sizeof slot_opts);

        lv_obj_t * dd = lv_dropdown_create(row);
        lv_obj_set_size(dd, SX(480), SY(56));
        lv_obj_align(dd, LV_ALIGN_RIGHT_MID, SX(-8), 0);
        lv_dropdown_set_options(dd, slot_opts);
        lv_dropdown_set_selected(dd, slot_dropdown_from_id(s, tile_slots_binding(s)));
        lv_obj_set_style_text_font(dd, SF(22), 0);
        lv_obj_add_event_cb(dd, on_tile_slot_change, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)s);
        dd_tile_slot[s] = dd;

        y += 82;
    }

    y += 10;
    /* Section 2: Pagina 2 (Veegscherm - 4 tegels) */
    lv_obj_t * sec2 = lv_label_create(sc);
    lv_obj_set_style_text_font(sec2, SF(20), 0);
    lv_obj_set_style_text_color(sec2, lv_color_hex(0xffcc44), 0);
    lv_label_set_text(sec2, tr("Pagina 2 (Veegscherm - 4 tegels)", "Page 2 (Swipe screen - 4 tiles)"));
    lv_obj_align(sec2, LV_ALIGN_TOP_LEFT, SX(8), y + 6);
    y += 34;

    for (int s = 4; s < 8; s++) {
        lv_obj_t * row = lv_obj_create(sc);
        lv_obj_set_size(row, SX(790), SY(72));
        lv_obj_align(row, LV_ALIGN_TOP_LEFT, SX(4), y);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x152033), 0);
        lv_obj_set_style_radius(row, 10, 0);
        lv_obj_set_style_pad_all(row, 8, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t * lbl = lv_label_create(row);
        lv_obj_set_style_text_font(lbl, SF(22), 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xffffff), 0);
        lv_label_set_text(lbl, tile_slot_label(s));
        lv_obj_align(lbl, LV_ALIGN_LEFT_MID, SX(8), 0);

        char slot_opts[1024];
        build_slot_options(s, slot_opts, sizeof slot_opts);

        lv_obj_t * dd = lv_dropdown_create(row);
        lv_obj_set_size(dd, SX(480), SY(56));
        lv_obj_align(dd, LV_ALIGN_RIGHT_MID, SX(-8), 0);
        lv_dropdown_set_options(dd, slot_opts);
        lv_dropdown_set_selected(dd, slot_dropdown_from_id(s, tile_slots_binding(s)));
        lv_obj_set_style_text_font(dd, SF(22), 0);
        lv_obj_add_event_cb(dd, on_tile_slot_change, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)s);
        dd_tile_slot[s] = dd;

        y += 82;
    }

    lv_obj_t * hint = lv_label_create(p);
    lv_obj_set_style_text_font(hint, SF(18), 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x88aabb), 0);
    lv_obj_set_width(hint, SX(540));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_label_set_text(hint,
        tr("Startscherm: 4 tegels rechts. Pagina 2: 4 tegels op het veegscherm. "
           "\"Ingebouwd\" of \"Geen\" herstelt de standaardinhoud.",
           "Home screen: 4 tiles right. Page 2: 4 tiles on the swipe screen. "
           "\"Built-in\" or \"None\" keeps default content."));
    lv_obj_align(hint, LV_ALIGN_BOTTOM_LEFT, SX(4), SY(-8));
    marketplace_button(p);
}

/* Public entry point called by screen_home.c long-press handler. Just
 * opens the same modal — keeps the picker UI consistent. */
void screen_settings_open_tile_slots_modal(void) {
    open_tile_slots_modal(NULL);
}

/* "Home Assistant..." / "Domoticz..." in the tile dialog: pick an entity /
 * device for the tile (user data: slot * 2 + dz). */
static void on_modal_ext_pick(lv_event_t * e) {
    int v = (int)(intptr_t)lv_event_get_user_data(e);
    modal_close(e);
    screen_ext_picker_open_tile(v / 2, v % 2);
}
static void wq_open_action(void * ctx) { (void)ctx; screen_settings_open_wifiqr_modal(); }
static void on_modal_wifiqr(lv_event_t * e) {
    modal_close(e);
    pin_gate(wq_open_action, NULL);       /* the dialog shows the network: PIN when set */
}
static void on_modal_ext_unbind(lv_event_t * e) {
    int slot = (int)(intptr_t)lv_event_get_user_data(e);
    tile_ext_bind(slot, TEXT_NONE, NULL, NULL);
    modal_close(e);
}
static lv_obj_t * modal_small_btn(lv_obj_t * parent, int w, const char * txt, uint32_t col,
                                  lv_event_cb_t cb, int ud) {
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_size(b, w, SY(50));
    lv_obj_set_style_bg_color(b, lv_color_hex(col), 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)ud);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_center(l);
    return b;
}

/* Open single-slot assignment modal for a specific tile slot (0..7). */
void screen_settings_open_tile_slot_single_modal(int slot) {
    if (slot < 0 || slot >= TILE_SLOT_COUNT) return;
    char title[64];
    snprintf(title, sizeof title, "%s: %s", tr("Tegel toewijzen", "Assign tile"), tile_slot_label(slot));
    /* taller from slot 4 on: room for "Nu: ..." + the HA / Domoticz buttons */
    lv_obj_t * p = modal_open(title, slot >= 4 ? 340 : 260);

    lv_obj_t * info = lv_label_create(p);
    lv_obj_set_style_text_font(info, SF(18), 0);
    lv_obj_set_style_text_color(info, lv_color_hex(0x88aabb), 0);
    lv_label_set_text(info, tr("Kies welke integratie of inhoud op deze tegel getoond wordt:",
                               "Choose which integration or content is displayed on this tile:"));
    lv_obj_align(info, LV_ALIGN_TOP_LEFT, SX(20), SY(70));

    char slot_opts[1024];
    build_slot_options(slot, slot_opts, sizeof slot_opts);

    lv_obj_t * dd = lv_dropdown_create(p);
    lv_obj_set_size(dd, SX(540), SY(56));
    lv_obj_align(dd, LV_ALIGN_TOP_LEFT, SX(20), SY(104));
    lv_dropdown_set_options(dd, slot_opts);
    lv_dropdown_set_selected(dd, slot_dropdown_from_id(slot, tile_slots_binding(slot)));
    lv_obj_set_style_text_font(dd, SF(22), 0);
    lv_obj_add_event_cb(dd, on_tile_slot_change, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)slot);
    dd_tile_slot[slot] = dd;
    if (tile_ext_kind(slot)) lv_dropdown_set_text(dd, tr("Home Assistant / Domoticz", "Home Assistant / Domoticz"));

    /* An HA entity or Domoticz device on the tile (not on the four fixed
     * home tiles, which have their own content). */
    if (slot >= 4) {
        const char * bnd = tile_slots_binding(slot);
        if (bnd && !strcmp(bnd, "local:wifiqr")) {      /* which network the QR code holds */
            lv_obj_t * w = modal_small_btn(p, SX(250), tr("WiFi-netwerk...", "WiFi network..."), 0x2f8f6f, on_modal_wifiqr, 0);
            lv_obj_align(w, LV_ALIGN_TOP_RIGHT, SX(-4), SY(160));
        }
        char cur[140];
        tile_ext_describe(slot, cur, sizeof cur);
        if (cur[0]) {
            lv_obj_t * l = lv_label_create(p);
            lv_obj_set_style_text_font(l, SF(16), 0);
            lv_obj_set_style_text_color(l, lv_color_hex(0xffcc44), 0);
            lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
            lv_obj_set_width(l, SX(560));
            lv_label_set_text_fmt(l, "%s %s", tr("Nu:", "Now:"), cur);
            lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(20), SY(172));
            lv_obj_t * u = modal_small_btn(p, SX(160), tr("Ontkoppel", "Unlink"), 0x6e2e2e, on_modal_ext_unbind, slot);
            lv_obj_align(u, LV_ALIGN_TOP_RIGHT, SX(-4), SY(160));
        }
        int x = SX(4);
        if (settings.enable_ha) {
            lv_obj_t * b = modal_small_btn(p, SX(250), "Home Assistant...", 0x2e4e6e, on_modal_ext_pick, slot * 2);
            lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, x, SY(-8));
            x += SX(260);
        }
        if (settings.enable_domoticz && settings.domoticz_host[0]) {
            lv_obj_t * b = modal_small_btn(p, SX(250), "Domoticz...", 0x2e4e6e, on_modal_ext_pick, slot * 2 + 1);
            lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, x, SY(-8));
        }
    }

    marketplace_button(p);
}

static void open_about_modal(lv_event_t * e) {
    (void)e;
    update_modal_open(NULL);
}

/* ============================ OT Bridge modal ============================ *
 *
 * Lets the user toggle between the two heating-control topologies:
 *
 *   Keteladapter (wired)   — happ_thermstat speaks Quby directly to the
 *                            keteladapter on /dev/ttymxc0; keteladapter is
 *                            wired into OTGW T-side; OTGW relays in GW=1.
 *                            Currently the ONLY proven-working topology.
 *
 *   OTGW (wireless)        — quby_bridge bind-mounts a PTY over /dev/ttymxc0,
 *                            intercepts happ_thermstat's Quby frames, and
 *                            forwards OT writes to OTGW via HTTP. Removes
 *                            the need for OT wires keteladapter↔OTGW.
 *                            Boot-handshake mismatch on Subscribe/Enable
 *                            opcodes — not yet usable.
 *
 * Apply rewrites /etc/inittab + kicks quby_bridge / happ_thermstat.
 * Reads/writes settings via the existing settings.[ch] machinery.
 *
 * Test + Check buttons call OTGW HTTP from a detached thread so LVGL
 * stays responsive while curl runs. */

#include <sys/wait.h>

/* Modal widget pointers (re-used per modal open). */
static lv_obj_t * ta_otgw_host;
static lv_obj_t * ta_otgw_user;
static lv_obj_t * ta_otgw_pass;
static lv_obj_t * lbl_otmode;
static lv_obj_t * lbl_test_result;
static lv_obj_t * lbl_check_result;
static lv_obj_t * lbl_ket_result;
static lv_obj_t * lbl_apply_warning;

/* Latest async-test results (set by background thread, read by ui timer). */
static char       g_test_result_buf[200]  = "";
static char       g_check_result_buf[200] = "";
static char       g_ket_result_buf[512]   = "";  /* fits the longest FAIL msg + detail */
static volatile int g_test_pending  = 0;
static volatile int g_check_pending = 0;
static volatile int g_ket_pending   = 0;

/* Spawn an HTTP request via popen+curl. Returns 0 on HTTP 2xx with body in
 * `out`, -1 otherwise. Mirrors homeassistant.c's helper to avoid a libcurl
 * link dep. */
static int otgw_http_call(const char * method, const char * path,
                          const char * body, char * out, size_t outsz) {
    char host[80], cmd[1400], auth[320] = "";
    snprintf(host, sizeof(host), "%s", settings.otgw_host);
    if (!host[0]) return -1;   /* no OTGW host configured */
    /* host, user and password come from settings (on-device or PWA) and are
     * spliced into a shell command: validate the host, quote the rest. */
    if (!sh_is_hostport(host)) return -1;
    if (strchr(path, '\'') || strchr(method, '\'')) return -1;
    if (settings.otgw_user[0]) {
        char up[200], qup[300];
        snprintf(up, sizeof(up), "%s:%s", settings.otgw_user, settings.otgw_pass);
        if (!sh_quote(qup, sizeof qup, up)) return -1;
        snprintf(auth, sizeof(auth), "-u %s ", qup);
    }
    if (body) {
        char qbody[700];
        if (!sh_quote(qbody, sizeof qbody, body)) return -1;
        snprintf(cmd, sizeof(cmd),
            "/usr/bin/curl -s --max-time 5 --connect-timeout 3 %s"
            "-X %s -H 'Content-Type: application/json' "
            "--data %s 'http://%s%s' 2>&1",
            auth, method, qbody, host, path);
    } else {
        snprintf(cmd, sizeof(cmd),
            "/usr/bin/curl -s --max-time 5 --connect-timeout 3 %s"
            "-X %s 'http://%s%s' 2>&1",
            auth, method, host, path);
    }
    FILE * f = popen(cmd, "r");
    if (!f) { snprintf(out, outsz, "popen failed"); return -1; }
    size_t n = fread(out, 1, outsz - 1, f);
    out[n] = 0;
    int rc = pclose(f);
    return (rc == 0 && n > 0) ? 0 : -1;
}

static void * test_thread(void * arg) {
    (void)arg;
    char buf[256];
    int rc = otgw_http_call("POST", "/api/v0/otgw/command",
                            "{\"command\":\"PR=A\"}", buf, sizeof(buf));
    /* Trim to first 120 chars + strip newlines */
    for (char * p = buf; *p; p++) if (*p == '\n' || *p == '\r') *p = ' ';
    if (rc == 0)
        snprintf(g_test_result_buf, sizeof(g_test_result_buf),
                 "OK: %.140s", buf);
    else
        snprintf(g_test_result_buf, sizeof(g_test_result_buf),
                 "FAIL: %.140s", buf);
    g_test_pending = 1;
    return NULL;
}

static void * check_thread(void * arg) {
    (void)arg;
    char buf[2048];
    int rc = otgw_http_call("GET", "/api/v0/settings", NULL, buf, sizeof(buf));
    if (rc != 0) {
        snprintf(g_check_result_buf, sizeof(g_check_result_buf),
                 "FAIL: settings endpoint unreachable");
        g_check_pending = 1; return NULL;
    }
    /* Look for `"otgwcommands","value":"..."` substring */
    const char * needle = "\"otgwcommands\",\"value\":\"";
    const char * p = strstr(buf, needle);
    char gw_value[64] = "";
    if (p) {
        p += strlen(needle);
        const char * e = strchr(p, '"');
        if (e && e - p < (int)sizeof(gw_value) - 1) {
            size_t L = e - p;
            memcpy(gw_value, p, L); gw_value[L] = 0;
        }
    }
    if (!gw_value[0]) {
        snprintf(g_check_result_buf, sizeof(g_check_result_buf),
                 "WARN: otgwcommands setting not found in response");
    } else if (strstr(gw_value, "GW=1")) {
        snprintf(g_check_result_buf, sizeof(g_check_result_buf),
                 "OK: %s (gateway/relay - correct for wired mode)", gw_value);
    } else if (strstr(gw_value, "GW=2")) {
        snprintf(g_check_result_buf, sizeof(g_check_result_buf),
                 "INFO: %s (no-thermostat mode - needed for wireless mode)", gw_value);
    } else if (strstr(gw_value, "GW=0")) {
        snprintf(g_check_result_buf, sizeof(g_check_result_buf),
                 "WARN: %s (monitor-only - won't drive boiler)", gw_value);
    } else {
        snprintf(g_check_result_buf, sizeof(g_check_result_buf),
                 "INFO: otgwcommands=\"%s\"", gw_value);
    }
    g_check_pending = 1;
    return NULL;
}

static void on_test_click(lv_event_t * e) {
    (void)e;
    lv_label_set_text(lbl_test_result, tr("Testen...", "Testing..."));
    pthread_t t;
    if (pthread_create(&t, NULL, test_thread, NULL) == 0) pthread_detach(t);
}

/* Keteladapter (wired path) test. Verifies the
 * happ_thermstat ↔ /dev/ttymxc0 ↔ keteladapter chain by:
 *   - GET localhost:10080/happ_thermstat?action=getThermostatInfo
 *   - Checking the freshness/sanity of values that only populate when the
 *     adapter is actively talking OT:
 *       * currentTemp in (5..40)°C        → ambient sensor read OK
 *       * currentInternalBoilerSetpoint   → derived from stooklijn + OT slave-info;
 *                                           0 or absurd = no OT data flowing
 *       * burnerInfo != -1                → -1 means "no slave-status ever received"
 *       * otCommError                     → patched to 0; if non-zero anyway → real problem
 *
 * If the read fails, happ_thermstat is dead or /dev/ttymxc0 is locked
 * elsewhere (e.g. quby_bridge bind-mount in wireless mode while it's
 * mid-handshake).
 *
 * This is the wired-mode counterpart of the OTGW Test button; together
 * they cover both topologies. */
static void * ket_thread(void * arg) {
    (void)arg;
    char buf[2048];
    FILE * f = popen(
        "/usr/bin/curl -s --max-time 4 --connect-timeout 2 "
        "'http://localhost:10080/happ_thermstat?action=getThermostatInfo' 2>&1",
        "r");
    if (!f) {
        snprintf(g_ket_result_buf, sizeof(g_ket_result_buf),
                 "FAIL: cannot exec curl");
        g_ket_pending = 1; return NULL;
    }
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = 0;
    int rc = pclose(f);
    if (rc != 0 || n == 0) {
        snprintf(g_ket_result_buf, sizeof(g_ket_result_buf),
                 "FAIL: happ_thermstat HTTP unreachable (rc=%d)", rc);
        g_ket_pending = 1; return NULL;
    }
    /* Pull the key fields out of the flat JSON. */
    int    burner_info = -99;
    int    ot_err      = -99;
    int    boil_sp     = -99;
    double room_c      = -99.0;
    const char * p;
    if ((p = strstr(buf, "\"currentTemp\":\""))) room_c = atoi(p + 15) / 100.0;
    if ((p = strstr(buf, "\"burnerInfo\":\""))) burner_info = atoi(p + 14);
    if ((p = strstr(buf, "\"otCommError\":\""))) ot_err = atoi(p + 15);
    if ((p = strstr(buf, "\"currentInternalBoilerSetpoint\":\"")))
        boil_sp = atoi(p + 33);

    /* Mode-aware analysis: in Direct mode (keteladapter is real OT
     * master) expect REAL OT data; in wireless mode the keteladapter
     * isn't in the loop so don't fail on absent burnerInfo. */
    int wired = strcmp(settings.ot_bridge_mode, "wireless") != 0;
    int ok = 1;
    char detail[200];
    snprintf(detail, sizeof(detail),
             "room=%.2fC burner=%d boilerSP=%d otErr=%d",
             room_c, burner_info, boil_sp, ot_err);
    if (room_c < 5.0 || room_c > 40.0) {
        ok = 0;
        snprintf(g_ket_result_buf, sizeof(g_ket_result_buf),
                 "FAIL: ambient sensor reads %.2fC (out of 5-40 range). %s",
                 room_c, detail);
    } else if (wired && burner_info == -1) {
        ok = 0;
        snprintf(g_ket_result_buf, sizeof(g_ket_result_buf),
                 "FAIL: burnerInfo=-1 (no OT slave-status received). "
                 "Check OT wires keteladapter<->OTGW polarity. %s", detail);
    } else if (ot_err > 0) {
        ok = 0;
        snprintf(g_ket_result_buf, sizeof(g_ket_result_buf),
                 "FAIL: otCommError=%d (active OT fault). %s",
                 ot_err, detail);
    }
    if (ok) {
        snprintf(g_ket_result_buf, sizeof(g_ket_result_buf),
                 "OK: keteladapter responding. %s", detail);
    }
    g_ket_pending = 1;
    return NULL;
}

static void on_ket_click(lv_event_t * e) {
    (void)e;
    lv_label_set_text(lbl_ket_result, tr("Keteladapter testen...", "Testing keteladapter..."));
    pthread_t t;
    if (pthread_create(&t, NULL, ket_thread, NULL) == 0) pthread_detach(t);
}

static void on_check_click(lv_event_t * e) {
    (void)e;
    lv_label_set_text(lbl_check_result, tr("OTGW opvragen...", "Querying OTGW..."));
    pthread_t t;
    if (pthread_create(&t, NULL, check_thread, NULL) == 0) pthread_detach(t);
}

/* Two mode-pick buttons (Direct / Via OTGW); pointers cached so the click
 * handler can update their "checked" highlight state. The actual destructive
 * mode-swap runs on Apply, not on tap — taps just record the *intended* mode +
 * repaint. We also cache each button's label child because lv_btn doesn't
 * propagate style changes to its label (the label needs its own style update).
 * The former Proxy mode was removed: it broke OpenTherm for some boiler
 * modules and the boiler flow/return temps come from the patched
 * happ_thermstat. */
static lv_obj_t * btn_off  = NULL;
static lv_obj_t * btn_wireless = NULL;
static lv_obj_t * lbl_off  = NULL;
static lv_obj_t * lbl_wireless = NULL;
static int s_old_proxy_running = 0;   /* inittab still has the removed proxy row */

static const char * mode_label(const char * m) {
    /* Hyphens (not em-dashes): Montserrat at this size lacks the em-dash
     * glyph and would render it as a missing-glyph square. */
    if (strcmp(m, "wireless") == 0) return tr("Via OTGW (experimenteel) - alleen met een OpenTherm Gateway, niet voor een draadloze ketelmodule",
                                              "Via OTGW (experimental) - only with an OpenTherm Gateway, not for a wireless boiler module");
    return                             tr("Direct - keteladapter is de OT-master (origineel qt-gui-gedrag, geen bridge-script)", "Direct - keteladapter is the OT master (original qt-gui behaviour, no bridge script)");
}

static void paint_mode_buttons(void) {
    const struct { lv_obj_t * b; lv_obj_t * lbl; const char * mode; } items[] = {
        { btn_off,      lbl_off,      "off" },
        { btn_wireless, lbl_wireless, "wireless" },
    };
    for (unsigned i = 0; i < sizeof items / sizeof items[0]; i++) {
        if (!items[i].b) continue;
        int active = strcmp(settings.ot_bridge_mode, items[i].mode) == 0;
        /* Force opacity so theme defaults don't fight us. */
        lv_obj_set_style_bg_opa(items[i].b, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(items[i].b,
            lv_color_hex(active ? 0x3a6090 : 0x1a2a44), 0);
        /* Label text color lives on the LABEL, not the button — lv_btn
         * doesn't propagate text styles to its children. */
        if (items[i].lbl) {
            lv_obj_set_style_text_color(items[i].lbl,
                lv_color_hex(active ? 0xffffff : 0x88aabb), 0);
        }
        /* Belt-and-braces: mark dirty so LVGL repaints at next refresh. */
        lv_obj_invalidate(items[i].b);
    }
}

static void set_mode_and_repaint(const char * m) {
    snprintf(settings.ot_bridge_mode, sizeof(settings.ot_bridge_mode), "%s", m);
    lv_label_set_text(lbl_otmode, mode_label(m));
    paint_mode_buttons();
    lv_label_set_text(lbl_apply_warning,
        tr("Tik op Toepassen om inittab te schrijven + bridge/thermstat te herstarten.\n"
           "Verwarming is ~10-15s uit tijdens het omschakelen.",
           "Tap Apply to write inittab + restart bridge/thermstat.\n"
           "Heat will be off for ~10-15s during the switch."));
    /* OTGW host/user/pass only meaningful for wireless (talks to the OTGW).
     * Direct doesn't need them. */
    int needs_otgw = strcmp(m, "off") != 0;
    if (needs_otgw) {
        lv_obj_clear_state(ta_otgw_host, LV_STATE_DISABLED);
        lv_obj_clear_state(ta_otgw_user, LV_STATE_DISABLED);
        lv_obj_clear_state(ta_otgw_pass, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(ta_otgw_host, LV_STATE_DISABLED);
        lv_obj_add_state(ta_otgw_user, LV_STATE_DISABLED);
        lv_obj_add_state(ta_otgw_pass, LV_STATE_DISABLED);
    }
}

static void on_mode_off_click(lv_event_t * e)      { (void)e; set_mode_and_repaint("off"); }
static void on_mode_wireless_click(lv_event_t * e) { (void)e; set_mode_and_repaint("wireless"); }

static void on_apply_click(lv_event_t * e) {
    (void)e;
    /* ReToon: the boiler port belongs to its toon-boilerd; quby_bridge /
     * ot_mode_switch.sh would take /dev/ttymxc0 away from it. (The tile is
     * hidden there; this guards any other way in.) */
    if (platform_is_retoon()) {
        lv_label_set_text(lbl_apply_warning,
            tr("Op ReToon regelt ReToon de ketel. Deze instelling geldt alleen op de "
               "originele Toon-software.",
               "On ReToon, ReToon drives the boiler. This setting only applies to the "
               "original Toon software."));
        return;
    }
    /* Persist text-area edits into settings before applying. */
    const char * h = lv_textarea_get_text(ta_otgw_host);
    const char * u = lv_textarea_get_text(ta_otgw_user);
    const char * p = lv_textarea_get_text(ta_otgw_pass);
    snprintf(settings.otgw_host, sizeof(settings.otgw_host), "%s", h ? h : "");
    snprintf(settings.otgw_user, sizeof(settings.otgw_user), "%s", u ? u : "");
    snprintf(settings.otgw_pass, sizeof(settings.otgw_pass), "%s", p ? p : "");

    /* ot_bridge_mode can also be set from the PWA: only the two modes the
     * script knows are ever passed to the shell. */
    const char * mode = settings.ot_bridge_mode;
    if (strcmp(mode, "wireless")) mode = "off";
    /* Via OTGW without an OTGW: the bridge would answer for the keteladapter
     * and the boiler would never get a heat demand. Refuse before saving;
     * nothing is written or switched. */
    if (!strcmp(mode, "wireless") && !settings.otgw_host[0]) {
        lv_label_set_text(lbl_apply_warning,
            tr("Vul eerst het OTGW-adres in. Zonder OpenTherm Gateway krijgt de ketel "
               "in deze modus geen warmtevraag - kies dan Direct.",
               "Enter the OTGW address first. Without an OpenTherm Gateway the boiler "
               "gets no heat demand in this mode - choose Direct instead."));
        return;
    }
    settings_save();
    if (!settings.client_mode) otgw_start();   /* boiler telemetry without a restart */

    /* Apply mode switch via shell. We shell out because rewriting inittab
     * + pkill + umount is messy to do via syscalls. The script lives at
     * /mnt/data/ot_mode_switch.sh, accepts off|wireless and reads the OTGW
     * host from toonui.cfg (saved just above). */
    s_old_proxy_running = 0;
    char cmd[256];
    snprintf(cmd, sizeof(cmd),
        "/mnt/data/ot_mode_switch.sh %s >> /tmp/ot_mode_switch.log 2>&1 &", mode);
    system(cmd);
    lv_label_set_text(lbl_apply_warning,
        tr("Toegepast - bridge/thermstat herstart. "
           "Heropen dit venster over ~15s om te controleren.",
           "Applied - bridge/thermstat restarting. "
           "Re-open this modal in ~15s to verify."));
}

/* Per-tick: pick up async test/check results and update the modal labels. */
static void otbridge_tick(void) {
    if (g_test_pending) {
        lv_label_set_text(lbl_test_result, g_test_result_buf);
        g_test_pending = 0;
    }
    if (g_check_pending) {
        lv_label_set_text(lbl_check_result, g_check_result_buf);
        g_check_pending = 0;
    }
    if (g_ket_pending) {
        lv_label_set_text(lbl_ket_result, g_ket_result_buf);
        g_ket_pending = 0;
    }
}

static void open_otbridge_modal(lv_event_t * e) {
    (void)e;
    /* Sync settings.ot_bridge_mode to whatever is *actually* running before
     * we paint, so the highlighted button reflects reality (not whatever
     * was last saved to cfg). Reads /etc/inittab for the qbri line; if
     * absent we're in `off`, otherwise the `-m <mode>` arg wins. The removed
     * proxy mode shows as Direct, with a note that Apply turns it off. */
    {
        FILE * f = fopen("/etc/inittab", "r");
        const char * detected = "off";
        char line[256];
        s_old_proxy_running = 0;
        if (f) {
            while (fgets(line, sizeof(line), f)) {
                if (strncmp(line, "qbri:", 5) != 0) continue;
                if (strstr(line, "-m active"))      detected = "wireless";
                else if (strstr(line, "-m proxy"))  s_old_proxy_running = 1;
                break;
            }
            fclose(f);
        }
        snprintf(settings.ot_bridge_mode, sizeof(settings.ot_bridge_mode),
                 "%s", detected);
    }

    lv_obj_t * p = modal_open("OT Bridge", 600);
    int y = 70;

    /* Mode picker — Direct / Via OTGW. */
    lv_obj_t * mode_lbl = lv_label_create(p);
    lv_obj_set_style_text_color(mode_lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(mode_lbl, SF(22), 0);
    lv_label_set_text(mode_lbl, tr("Modus:", "Mode:"));
    lv_obj_align(mode_lbl, LV_ALIGN_TOP_LEFT, SX(4), y + 12);

    const struct { lv_obj_t ** btn_slot; lv_obj_t ** lbl_slot;
                   const char * caption;
                   lv_event_cb_t cb; int x; } picks[] = {
        { &btn_off,      &lbl_off,      tr("Direct", "Direct"),     on_mode_off_click,      120 },
        { &btn_wireless, &lbl_wireless, tr("Via OTGW", "Via OTGW"), on_mode_wireless_click, 270 },
    };
    for (unsigned i = 0; i < sizeof picks / sizeof picks[0]; i++) {
        lv_obj_t * b = lv_btn_create(p);
        lv_obj_set_size(b, SX(140), SY(50));
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(picks[i].x), SY(y));
        lv_obj_set_style_radius(b, 12, 0);
        lv_obj_add_event_cb(b, picks[i].cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t * l = lv_label_create(b);
        lv_label_set_text(l, picks[i].caption);
        lv_obj_set_style_text_font(l, SF(22), 0);
        lv_obj_center(l);
        *picks[i].btn_slot = b;
        *picks[i].lbl_slot = l;
    }
    y += 60;

    /* Mode description (one-liner that flips with the selection). */
    lbl_otmode = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_otmode, lv_color_hex(0xa8c4dc), 0);
    lv_obj_set_style_text_font(lbl_otmode, SF(18), 0);
    lv_obj_set_width(lbl_otmode, SX(560));
    lv_label_set_long_mode(lbl_otmode, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_otmode, mode_label(settings.ot_bridge_mode));
    lv_obj_align(lbl_otmode, LV_ALIGN_TOP_LEFT, SX(4), y);
    paint_mode_buttons();
    y += 64;   /* room for a two-line description (50 left it touching the host row) */

    /* OTGW host */
    lv_obj_t * lbl_host = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_host, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_host, SF(22), 0);
    lv_label_set_text(lbl_host, tr("OTGW-host:", "OTGW host:"));
    lv_obj_align(lbl_host, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_otgw_host = lv_textarea_create(p); ta_make_numeric(ta_otgw_host);
    lv_obj_set_size(ta_otgw_host, SX(380), SY(44));
    lv_obj_align(ta_otgw_host, LV_ALIGN_TOP_LEFT, SX(260), y - 4);
    lv_textarea_set_one_line(ta_otgw_host, true);
    lv_textarea_set_text(ta_otgw_host, settings.otgw_host);
    y += 60;

    /* OTGW user/pass */
    lv_obj_t * lbl_user = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_user, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_user, SF(22), 0);
    lv_label_set_text(lbl_user, tr("Gebruiker (opt):", "User (opt):"));
    lv_obj_align(lbl_user, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_otgw_user = lv_textarea_create(p);
    lv_obj_set_size(ta_otgw_user, SX(380), SY(44));
    lv_obj_align(ta_otgw_user, LV_ALIGN_TOP_LEFT, SX(260), y - 4);
    lv_textarea_set_one_line(ta_otgw_user, true);
    lv_textarea_set_text(ta_otgw_user, settings.otgw_user);
    y += 60;

    lv_obj_t * lbl_pass = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_pass, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_pass, SF(22), 0);
    lv_label_set_text(lbl_pass, tr("Wachtwoord (opt):", "Password (opt):"));
    lv_obj_align(lbl_pass, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_otgw_pass = lv_textarea_create(p);
    lv_obj_set_size(ta_otgw_pass, SX(380), SY(44));
    lv_obj_align(ta_otgw_pass, LV_ALIGN_TOP_LEFT, SX(260), y - 4);
    lv_textarea_set_one_line(ta_otgw_pass, true);
    lv_textarea_set_password_mode(ta_otgw_pass, true);
    lv_textarea_set_text(ta_otgw_pass, settings.otgw_pass);
    y += 60;

    /* Enable/disable host/user/pass per current mode */
    int wireless = strcmp(settings.ot_bridge_mode, "wireless") == 0;   /* was "otgw": never matched */
    if (!wireless) {
        lv_obj_add_state(ta_otgw_host, LV_STATE_DISABLED);
        lv_obj_add_state(ta_otgw_user, LV_STATE_DISABLED);
        lv_obj_add_state(ta_otgw_pass, LV_STATE_DISABLED);
    }

    /* Buttons row — three OTGW-side buttons */
    lv_obj_t * b_test = lv_btn_create(p);
    lv_obj_set_size(b_test, SX(200), SY(50));
    lv_obj_align(b_test, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_set_style_bg_color(b_test, lv_color_hex(0x2a4060), 0);
    lv_obj_add_event_cb(b_test, on_test_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * b_test_lbl = lv_label_create(b_test);
    lv_label_set_text(b_test_lbl, tr("Test OTGW", "Test OTGW"));
    lv_obj_center(b_test_lbl);

    lv_obj_t * b_check = lv_btn_create(p);
    lv_obj_set_size(b_check, SX(220), SY(50));
    lv_obj_align(b_check, LV_ALIGN_TOP_LEFT, SX(218), y);
    lv_obj_set_style_bg_color(b_check, lv_color_hex(0x2a4060), 0);
    lv_obj_add_event_cb(b_check, on_check_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * b_check_lbl = lv_label_create(b_check);
    lv_label_set_text(b_check_lbl, tr("GW-modus checken", "Check GW mode"));
    lv_obj_center(b_check_lbl);

    lv_obj_t * b_ket = lv_btn_create(p);
    lv_obj_set_size(b_ket, SX(220), SY(50));
    lv_obj_align(b_ket, LV_ALIGN_TOP_LEFT, SX(452), y);
    lv_obj_set_style_bg_color(b_ket, lv_color_hex(0x2a4060), 0);
    lv_obj_add_event_cb(b_ket, on_ket_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * b_ket_lbl = lv_label_create(b_ket);
    lv_label_set_text(b_ket_lbl, tr("Test keteladapter", "Test keteladapter"));
    lv_obj_center(b_ket_lbl);
    y += 65;

    /* Second button row — just Apply */
    lv_obj_t * b_apply = lv_btn_create(p);
    lv_obj_set_size(b_apply, SX(200), SY(50));
    lv_obj_align(b_apply, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_set_style_bg_color(b_apply, lv_color_hex(0x884422), 0);
    lv_obj_add_event_cb(b_apply, on_apply_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * b_apply_lbl = lv_label_create(b_apply);
    lv_label_set_text(b_apply_lbl, tr("Modus toepassen", "Apply mode"));
    lv_obj_center(b_apply_lbl);
    y += 60;

    /* Result labels stacked below the button rows */
    lbl_test_result = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_test_result, lv_color_hex(0xa8c4dc), 0);
    lv_obj_set_style_text_font(lbl_test_result, SF(18), 0);
    lv_label_set_long_mode(lbl_test_result, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lbl_test_result, SX(770));
    lv_obj_align(lbl_test_result, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_label_set_text(lbl_test_result, tr("OTGW-test: (niet uitgevoerd)", "OTGW test: (not run)"));
    y += 35;

    lbl_check_result = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_check_result, lv_color_hex(0xa8c4dc), 0);
    lv_obj_set_style_text_font(lbl_check_result, SF(18), 0);
    lv_obj_set_width(lbl_check_result, SX(770));
    lv_label_set_long_mode(lbl_check_result, LV_LABEL_LONG_WRAP);
    lv_obj_align(lbl_check_result, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_label_set_text(lbl_check_result, tr("GW-moduscheck: (niet uitgevoerd)", "GW mode check: (not run)"));
    y += 35;

    lbl_ket_result = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_ket_result, lv_color_hex(0xa8c4dc), 0);
    lv_obj_set_style_text_font(lbl_ket_result, SF(18), 0);
    lv_obj_set_width(lbl_ket_result, SX(770));
    lv_label_set_long_mode(lbl_ket_result, LV_LABEL_LONG_WRAP);
    lv_obj_align(lbl_ket_result, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_label_set_text(lbl_ket_result, tr("Keteladapter-test: (niet uitgevoerd)", "Keteladapter test: (not run)"));
    y += 45;

    lbl_apply_warning = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_apply_warning, lv_color_hex(0xcc8866), 0);
    lv_obj_set_style_text_font(lbl_apply_warning, SF(18), 0);
    lv_label_set_long_mode(lbl_apply_warning, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lbl_apply_warning, SX(770));
    lv_obj_align(lbl_apply_warning, LV_ALIGN_TOP_LEFT, SX(4), y);
    if (s_old_proxy_running)
        lv_label_set_text(lbl_apply_warning,
            tr("De oude Proxy-bridge (vervallen) draait nog. Tik op Toepassen om naar "
               "Direct te gaan. Verwarming pauzeert ~10s.",
               "The old Proxy bridge (removed) is still running. Tap Apply to switch to "
               "Direct. Heat will pause for ~10s."));
    else
        lv_label_set_text(lbl_apply_warning,
            tr("Toepassen herschrijft /etc/inittab en herstart quby_bridge + happ_thermstat. "
               "Verwarming pauzeert ~10s tijdens het omschakelen.",
               "Apply rewrites /etc/inittab and restarts quby_bridge + happ_thermstat. "
               "Heat will pause for ~10s during the switch."));

    /* Reset async-result flags so this modal-open starts clean. */
    g_test_pending = 0;
    g_check_pending = 0;
    g_ket_pending = 0;

    modal_tick_fn = otbridge_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 500, NULL);
}

/* ============================ landing page ============================ */

static void on_back(lv_event_t * e) { (void)e; ui_pop(); }

/* --------- Clean-screen overlay: 30 s timer that ignores all touch -------
 * Places an opaque full-black overlay on lv_layer_sys() with a centered countdown
 * so the user can wipe the glass without triggering buttons.
 * Because it sits on lv_layer_sys(), it cleanly covers the entire display without
 * modifying the screen stack (ui_stack), preventing race conditions with auto-dim
 * or auto-home. Touches are absorbed by the clickable overlay.
 * On expiry, the overlay is deleted, input devices are reset to clear any lingering
 * touch release from wiping, and activity is marked so settings stays visible. */
static lv_obj_t *  g_clean_overlay   = NULL;
static lv_obj_t *  g_clean_lbl       = NULL;
static lv_timer_t * g_clean_tmr      = NULL;
static int         g_clean_remaining = 0;

static void clean_finish(void) {
    if (!g_clean_overlay && !g_clean_tmr) return;
    if (g_clean_tmr) {
        lv_timer_del(g_clean_tmr);
        g_clean_tmr = NULL;
    }
    if (g_clean_overlay) {
        lv_obj_del(g_clean_overlay);
        g_clean_overlay = NULL;
        g_clean_lbl = NULL;
    }
    /* Invalidate/wait-release on indev so any trailing wipe touch does not click settings */
    lv_indev_t * indev = lv_indev_get_next(NULL);
    while (indev) {
        lv_indev_wait_release(indev);
        indev = lv_indev_get_next(indev);
    }
    ui_mark_activity();
}

static void clean_tick(lv_timer_t * t) {
    (void)t;
    ui_mark_activity(); /* prevent auto-dim / auto-home from triggering during clean */
    g_clean_remaining--;
    if (g_clean_remaining <= 0) {
        clean_finish();
        return;
    }
    if (g_clean_lbl) lv_label_set_text_fmt(g_clean_lbl, "%d", g_clean_remaining);
}

static void open_clean_modal(lv_event_t * e) {
    (void)e;
    clean_finish(); /* safety cleanup */

    g_clean_remaining = 30;
    ui_mark_activity();

    g_clean_overlay = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(g_clean_overlay);
    lv_obj_set_size(g_clean_overlay, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(g_clean_overlay, 0, 0);
    lv_obj_set_style_bg_color(g_clean_overlay, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_clean_overlay, LV_OPA_COVER, 0);
    lv_obj_clear_flag(g_clean_overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_clean_overlay, LV_OBJ_FLAG_CLICKABLE);

    g_clean_lbl = lv_label_create(g_clean_overlay);
    lv_obj_set_style_text_color(g_clean_lbl, lv_color_hex(0xffffff), 0);
    LV_FONT_DECLARE(lv_font_montserrat_96_custom);
    lv_obj_set_style_text_font(g_clean_lbl, SF(96), 0);
    lv_label_set_text_fmt(g_clean_lbl, "%d", g_clean_remaining);
    lv_obj_center(g_clean_lbl);

    g_clean_tmr = lv_timer_create(clean_tick, 1000, NULL);
}

/* One category tile: icon (optional), big title, caption. */
/* Compact category tile — 4 fit per row. Was 308x188 with 28pt fonts
 * (only 3-wide and overflowed the screen badly); now 232x104 with 20pt
 * title so the whole grid fits in ~4 rows with minimal scrolling. */
static const lv_img_dsc_t * get_scaled_icon(const lv_img_dsc_t * src) {
    if (!src || src->header.cf != LV_IMG_CF_ALPHA_8BIT) return src;
    int target_h = (DISP_VER < 600) ? 18 : 22;
    if (src->header.h <= target_h + 2) return src;

    static struct {
        const lv_img_dsc_t * orig;
        lv_img_dsc_t dsc;
        uint8_t buf[32 * 32];
    } cache[8];
    static int cache_cnt = 0;

    for (int i = 0; i < cache_cnt; i++) {
        if (cache[i].orig == src && cache[i].dsc.header.h == target_h) return &cache[i].dsc;
    }
    if (cache_cnt >= 8) return src;

    int idx = cache_cnt++;
    cache[idx].orig = src;
    int dst_h = target_h;
    int dst_w = (src->header.w * dst_h) / src->header.h;
    if (dst_w > 32) dst_w = 32;
    cache[idx].dsc.header.cf = LV_IMG_CF_ALPHA_8BIT;
    cache[idx].dsc.header.w = dst_w;
    cache[idx].dsc.header.h = dst_h;
    cache[idx].dsc.header.always_zero = 0;
    cache[idx].dsc.header.reserved = 0;
    cache[idx].dsc.data_size = dst_w * dst_h;
    cache[idx].dsc.data = cache[idx].buf;

    uint8_t * dst = cache[idx].buf;
    int sw = src->header.w;
    int sh = src->header.h;
    for (int dy = 0; dy < dst_h; dy++) {
        int sy16 = (dy * sh * 256) / dst_h;
        int y0 = sy16 >> 8;
        int y1 = (y0 + 1 < sh) ? y0 + 1 : y0;
        int fy = sy16 & 0xff;
        for (int dx = 0; dx < dst_w; dx++) {
            int sx16 = (dx * sw * 256) / dst_w;
            int x0 = sx16 >> 8;
            int x1 = (x0 + 1 < sw) ? x0 + 1 : x0;
            int fx = sx16 & 0xff;

            int p00 = src->data[y0 * sw + x0];
            int p10 = src->data[y0 * sw + x1];
            int p01 = src->data[y1 * sw + x0];
            int p11 = src->data[y1 * sw + x1];

            int top = p00 + (((p10 - p00) * fx) >> 8);
            int bot = p01 + (((p11 - p01) * fx) >> 8);
            int val = top + (((bot - top) * fy) >> 8);
            dst[dy * dst_w + dx] = (uint8_t)(val < 0 ? 0 : (val > 255 ? 255 : val));
        }
    }
    return &cache[idx].dsc;
}

#define SETT_TILE_W 232
#define SETT_TILE_H 104
#ifdef SIM
/* Sim: the settings tiles by title, so "stile:<title>" can click one
 * (manual screenshots). Reset when the settings screen is built again. */
static struct { char title[40]; lv_obj_t * obj; } g_sim_tiles[64];
static int g_sim_ntiles = 0;
#endif

static void make_tile(int x, int y, const lv_img_dsc_t * icon, const char * sym,
                      const char * title, const char * caption, lv_event_cb_t cb) {
    lv_obj_t * parent = scr_tiles_cont ? scr_tiles_cont : scr_root;
    lv_obj_t * tile = lv_btn_create(parent);
#ifdef SIM
    if (g_sim_ntiles < 64) {
        snprintf(g_sim_tiles[g_sim_ntiles].title, sizeof g_sim_tiles[0].title, "%s", title);
        g_sim_tiles[g_sim_ntiles++].obj = tile;
    }
#endif
    lv_obj_set_size(tile, SX(SETT_TILE_W), SY(SETT_TILE_H));
    lv_obj_set_pos(tile, x, y);
    lv_obj_set_style_bg_color(tile, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_bg_color(tile, lv_color_hex(THEME_BTN_BG), LV_STATE_PRESSED);
    lv_obj_set_style_radius(tile, 12, 0);
    lv_obj_set_style_pad_all(tile, 6, 0);
    lv_obj_add_event_cb(tile, cb, LV_EVENT_CLICKED, NULL);

    if (icon) {
        icon = get_scaled_icon(icon);
        lv_obj_t * im = lv_img_create(tile);
        lv_img_set_src(im, icon);
        lv_obj_set_style_img_recolor(im, lv_color_hex(settings.home_light_mode ? 0x2563eb : 0x9fc4e6), 0);
        lv_obj_set_style_img_recolor_opa(im, 255, 0);
#ifdef TOON1
        /* Scaled 24px icon pinned near top with clear gap above title */
        lv_obj_align(im, LV_ALIGN_TOP_MID, 0, 4);
#else
        lv_obj_align(im, LV_ALIGN_TOP_MID, 0, SY(6));
#endif
    } else if (sym) {
        lv_obj_t * s = lv_label_create(tile);
        lv_obj_set_style_text_font(s, SF(22), 0);
        lv_obj_set_style_text_color(s, lv_color_hex(settings.home_light_mode ? 0x2563eb : 0x9fc4e6), 0);
        lv_label_set_text(s, sym);
        lv_obj_align(s, LV_ALIGN_TOP_MID, 0, SY(8));
    }

    lv_obj_t * t = lv_label_create(tile);
    lv_obj_set_style_text_font(t, SF(22), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_text(t, title);
#ifdef TOON1
    lv_obj_align(t, LV_ALIGN_CENTER, 0, 3);   /* proper gap to caption on 480px panel */
#else
    lv_obj_align(t, LV_ALIGN_CENTER, 0, SY(8));
#endif

    lv_obj_t * c = lv_label_create(tile);
#ifdef TOON1
    lv_obj_set_style_text_font(c, SF(12), 0);   /* caption size: a 14 px caption is cut off in a 169 px tile */
#else
    lv_obj_set_style_text_font(c, SF(14), 0);
#endif
    lv_obj_set_style_text_color(c, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_width(c, SX(SETT_TILE_W - 16));
    lv_obj_set_height(c, SY(18));
    lv_label_set_long_mode(c, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(c, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(c, caption);
    lv_obj_align(c, LV_ALIGN_BOTTOM_MID, 0, SY(-6));
}

/* ===================================================================== */
/* ===================================================================== */
/* Web access modal: PWA login toggle + username + password + Apply       */
/* PIN modal: on-device PIN toggle + 4-6 digit code + Apply               */
/*                                                                        */
/* Both follow the MQTT/Domoticz pattern — toggle commits immediately on  */
/* state change; textarea values commit only on the Apply button (modal-  */
/* close-without-apply discards them). Apply also calls settings_save()   */
/* explicitly so partial commits stick even if the modal is reopened.    */
/* ===================================================================== */
static lv_obj_t * ta_pwa_user = NULL;
static lv_obj_t * ta_pwa_pass = NULL;
static lv_obj_t * ta_pin_code = NULL;

static void on_pwa_enabled_change(lv_event_t * e) {
    settings.pwa_login_enabled =
        lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
}
static void on_pwa_apply_click(lv_event_t * e) {
    (void)e;
    const char * u = lv_textarea_get_text(ta_pwa_user);
    const char * p = lv_textarea_get_text(ta_pwa_pass);
    /* Empty user → fall back to "admin" rather than locking the user out
     * (a blank username field would otherwise make login impossible). */
    snprintf(settings.pwa_login_user, sizeof settings.pwa_login_user,
             "%s", (u && *u) ? u : "admin");
    /* Password may legitimately be empty — that flips the PWA into the
     * /set-password forced-onboarding state, which is the right behaviour
     * after the user clears the field. */
    int changed = strcmp(settings.pwa_login_pass, p ? p : "") != 0;
    snprintf(settings.pwa_login_pass, sizeof settings.pwa_login_pass,
             "%s", p ? p : "");
    settings_save();
    if (changed) pwa_sessions_clear();   /* browsers sign in with the new one */
}
/* One-tap "I forgot the web password" recovery — clear pwa_login_pass and
 * persist, so the next browser visit hits /set-password and the user can
 * mint a new one. Also clears the textarea so they don't see stale dots
 * from the password-mode field. Username is left alone (you reset the
 * password you forgot, not the username).
 *
 * In WASM build the user is sitting in a logged-in browser session — the
 * cleared password only matters at the auth gate on the next visit, so
 * nothing visibly changes without further action. Kick the session by
 * navigating to /logout so the user immediately sees the set-password
 * form: visible confirmation that the reset took effect. */
static void on_pwa_reset_click(lv_event_t * e) {
    (void)e;
    settings.pwa_login_pass[0] = 0;
    if (ta_pwa_pass) lv_textarea_set_text(ta_pwa_pass, "");
    settings_save();
    pwa_sessions_clear();
#ifdef WASM_BUILD
    /* Defer the navigation a tick so the POST in settings_save() has time
     * to actually flush over the wire before the page reloads and tears
     * down the fetch. 250 ms is well above the round-trip on a LAN. */
    extern void wasm_redirect_after(const char * url, int ms);
    wasm_redirect_after("/logout", 250);
#endif
}
/* Primary LAN IPv4 of this Toon — so the Web Access modal can spell out the
 * real browser URL instead of letting users guess.
 *
 * Deliberately avoids getifaddrs()/freeifaddrs()/inet_ntop(): those are
 * versioned GLIBC_2.4 symbols (getifaddrs is even a WEAK one) that the Toon 1's
 * ancient firmware glibc does NOT export — referencing them aborts the whole
 * binary at load time with a "version GLIBC_2.4 not defined" relocation error
 * (this regressed Toon 1 in v0.9.47, see commit baf9837). Instead use the
 * UDP-connect + getsockname() trick: connecting a datagram socket sends no
 * packets but makes the kernel pick the default-route source address (the
 * wlan0/eth0 IP we want), which we read back and format with inet_ntoa()
 * (GLIBC_2.0 — present everywhere). */
static void ft_lan_ip(char * out, size_t n) {
    out[0] = 0;
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return;
    struct sockaddr_in dst;
    memset(&dst, 0, sizeof dst);
    dst.sin_family = AF_INET;
    dst.sin_port   = htons(53);
    /* Any off-link address works; no traffic is generated by a UDP connect.
     * 8.8.8.8 just forces selection of the default-route interface. */
    dst.sin_addr.s_addr = inet_addr("8.8.8.8");
    struct sockaddr_in src;
    socklen_t slen = sizeof src;
    if (connect(s, (struct sockaddr *)&dst, sizeof dst) == 0 &&
        getsockname(s, (struct sockaddr *)&src, &slen) == 0 &&
        src.sin_addr.s_addr != 0) {
        snprintf(out, n, "%s", inet_ntoa(src.sin_addr));
    }
    close(s);
}

static void open_web_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Webtoegang", "Web Access"), 540);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;

    /* Headline: the web UI is on :10081 — NOT :10080 (that's the stock Toon API
     * and shows a blank page). Spell out this Toon's address so nobody guesses. */
    char _ip[40]; ft_lan_ip(_ip, sizeof _ip);
    char _url[72];
    if (_ip[0]) snprintf(_url, sizeof _url, "http://%s:10081", _ip);
    else        snprintf(_url, sizeof _url, "http://<toon-ip>:10081");
    lv_obj_t * lcap = lv_label_create(p);
    lv_obj_set_style_text_color(lcap, lv_color_hex(0x99aabb), 0);
    lv_obj_set_style_text_font(lcap, SF(14), 0);
    lv_label_set_text(lcap, tr("Openen in een browser op (telefoon/tablet/pc):",
                               "Open in a browser at (phone/tablet/PC):"));
    lv_obj_align(lcap, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_t * lurl = lv_label_create(p);
    lv_obj_set_style_text_color(lurl, lv_color_hex(0x66ccff), 0);
    lv_obj_set_style_text_font(lurl, SF(22), 0);
    lv_label_set_text(lurl, _url);
    lv_obj_align(lurl, LV_ALIGN_TOP_LEFT, SX(4), SY(y + 26));
    y += 90;

    lv_obj_t * r_en = panel_row(p, y, tr("Login vereist (browser)", "Login required (browser)"), NULL);
    row_switch(r_en, settings.pwa_login_enabled, on_pwa_enabled_change);
    y += 82;

    lv_obj_t * lu = lv_label_create(p);
    lv_obj_set_style_text_color(lu, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lu, SF(22), 0);
    lv_label_set_text(lu, tr("Gebruikersnaam:", "Username:"));
    lv_obj_align(lu, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    ta_pwa_user = lv_textarea_create(p);
    lv_obj_set_size(ta_pwa_user, SX(420), SY(44));
    lv_obj_align(ta_pwa_user, LV_ALIGN_TOP_LEFT, SX(260), SY(y - 4));
    lv_textarea_set_one_line(ta_pwa_user, true);
    lv_textarea_set_text(ta_pwa_user, settings.pwa_login_user);
    y += 60;

    lv_obj_t * lp = lv_label_create(p);
    lv_obj_set_style_text_color(lp, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lp, SF(22), 0);
    lv_label_set_text(lp, tr("Wachtwoord:", "Password:"));
    lv_obj_align(lp, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    ta_pwa_pass = lv_textarea_create(p);
    lv_obj_set_size(ta_pwa_pass, SX(420), SY(44));
    lv_obj_align(ta_pwa_pass, LV_ALIGN_TOP_LEFT, SX(260), SY(y - 4));
    lv_textarea_set_one_line(ta_pwa_pass, true);
    lv_textarea_set_password_mode(ta_pwa_pass, true);
    lv_textarea_set_text(ta_pwa_pass, settings.pwa_login_pass);
    y += 64;

    lv_obj_t * b_apply = lv_btn_create(p);
    lv_obj_set_size(b_apply, SX(220), SY(50));
    lv_obj_align(b_apply, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(b_apply, lv_color_hex(0xc06030), 0);
    lv_obj_add_event_cb(b_apply, on_pwa_apply_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * la = lv_label_create(b_apply);
    lv_label_set_text(la, tr("Opslaan", "Save")); lv_obj_center(la);

    /* "Forgot password" / reset button — alongside Save. Clearing
     * the field + Save does the same thing, but a dedicated button is
     * faster to find when the password is genuinely lost. */
    lv_obj_t * b_reset = lv_btn_create(p);
    lv_obj_set_size(b_reset, SX(200), SY(50));
    lv_obj_align(b_reset, LV_ALIGN_TOP_LEFT, SX(244), SY(y));
    lv_obj_set_style_bg_color(b_reset, lv_color_hex(0x444444), 0);
    lv_obj_add_event_cb(b_reset, on_pwa_reset_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lr = lv_label_create(b_reset);
    lv_label_set_text(lr, tr("Wachtwoord resetten", "Reset password")); lv_obj_center(lr);

    /* Note label — explains the empty-password fallback so users aren't
     * surprised when clearing the field doesn't fully disable login. */
    lv_obj_t * note = lv_label_create(p);
    lv_obj_set_style_text_color(note, lv_color_hex(0x99aabb), 0);
    lv_obj_set_style_text_font(note, SF(14), 0);
    lv_label_set_text(note,
        tr("Leeg wachtwoord = volgende browserbezoek vraagt er een in te stellen.\n"
           "Wachtwoord resetten = hetzelfde, in 1 tik (als je het vergeten bent).\n"
           "Zet de schakelaar uit om login volledig uit te schakelen.",
           "Empty password = next browser visit prompts to set one.\n"
           "Reset password = same, in one tap (when you forgot it).\n"
           "Turn the toggle off to disable login entirely."));
    lv_obj_align(note, LV_ALIGN_TOP_LEFT, SX(4), SY(y + 60));
    y += 130;
}

static void on_pin_enabled_change(lv_event_t * e) {
    settings.pin_enabled =
        lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
}
static void on_pin_apply_click(lv_event_t * e) {
    (void)e;
    const char * v = lv_textarea_get_text(ta_pin_code);
    /* Empty code = effectively off (matches pin_is_armed()'s check) — no
     * point treating that as an error. Otherwise enforce digits-only +
     * 4-6 chars to keep the modal numpad consistent. */
    if (v && *v) {
        size_t L = strlen(v);
        int bad = 0;
        for (size_t i = 0; i < L; i++) if (v[i] < '0' || v[i] > '9') { bad = 1; break; }
        if (bad || L < 4 || L > 6) {
            /* Just ignore — UI shouldn't allow this anyway via ta_make_numeric */
            return;
        }
    }
    snprintf(settings.pin_code, sizeof settings.pin_code, "%s", v ? v : "");
    settings_save();
}
static void open_pin_settings_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Pincode", "PIN code"), 480);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;

    lv_obj_t * r_en = panel_row(p, y, tr("Pincode vereist voor wijzigingen", "PIN required for changes"), NULL);
    row_switch(r_en, settings.pin_enabled, on_pin_enabled_change);
    y += 82;

    lv_obj_t * lp = lv_label_create(p);
    lv_obj_set_style_text_color(lp, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lp, SF(22), 0);
    lv_label_set_text(lp, tr("Pincode (4-6 cijfers):", "PIN (4-6 digits):"));
    lv_obj_align(lp, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    ta_pin_code = lv_textarea_create(p); ta_make_numeric(ta_pin_code);
    lv_obj_set_size(ta_pin_code, SX(260), SY(44));
    lv_obj_align(ta_pin_code, LV_ALIGN_TOP_LEFT, SX(260), SY(y - 4));
    lv_textarea_set_one_line(ta_pin_code, true);
    lv_textarea_set_password_mode(ta_pin_code, true);
    lv_textarea_set_max_length(ta_pin_code, sizeof settings.pin_code - 1);
    lv_textarea_set_text(ta_pin_code, settings.pin_code);
    y += 64;

    lv_obj_t * b_apply = lv_btn_create(p);
    lv_obj_set_size(b_apply, SX(220), SY(50));
    lv_obj_align(b_apply, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(b_apply, lv_color_hex(0xc06030), 0);
    lv_obj_add_event_cb(b_apply, on_pin_apply_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * la = lv_label_create(b_apply);
    lv_label_set_text(la, tr("Opslaan", "Save")); lv_obj_center(la);

    lv_obj_t * note = lv_label_create(p);
    lv_obj_set_style_text_color(note, lv_color_hex(0x99aabb), 0);
    lv_obj_set_style_text_font(note, SF(14), 0);
    lv_label_set_text(note,
        tr("Indien aan, beschermt de pincode: Instellingen openen,\n"
           "thermostaatvoorkeuren (Comfort/Thuis/Slapen/Weg),\n"
           "+/- streefwaarde-aanpassingen en schema/handmatig-schakelaar.\n"
           "Lege pincode = beveiliging blijft open, ook al staat hij aan.",
           "When enabled, the PIN gates: opening Settings,\n"
           "thermostat presets (Comfort/Home/Sleep/Away),\n"
           "+/- setpoint nudges, and schedule/manual toggle.\n"
           "Empty PIN = gate stays open even if toggle is on."));
    lv_obj_align(note, LV_ALIGN_TOP_LEFT, SX(4), SY(y + 60));
}

/* ===================================================================== */
/* MQTT modal: broker creds + Test + Discover + topic-checklist + Apply  */
/* ===================================================================== */
#include "mqtt_client.h"

static lv_obj_t * ta_mqtt_host;
static lv_obj_t * ta_mqtt_port;
static lv_obj_t * ta_mqtt_user;
static lv_obj_t * ta_mqtt_pass;
static lv_obj_t * lbl_mqtt_result;

/* Up to 32 discovered topics; first 16 rendered as checkboxes in the modal.
 * Worker thread fills these; LVGL tick pulls them out and (re-)builds the
 * checkbox column on change. */
#define MQTT_DISC_CAP 32
static char     g_disc_topics[MQTT_DISC_CAP][96];
static int      g_disc_count = 0;
static volatile int g_disc_dirty = 0;
static volatile int g_disc_running = 0;
static volatile int g_test_done = 0;
static char     g_test_result[160] = "";
static pthread_mutex_t g_disc_mtx = PTHREAD_MUTEX_INITIALIZER;

/* Checkboxes for the discovered topics — rebuilt by the tick when dirty. */
static lv_obj_t * cb_topics[16] = {NULL};
static lv_obj_t * lbl_topics[16] = {NULL};
static int        cb_count = 0;
static lv_obj_t * topics_container = NULL;

static int topic_is_subscribed(const char * t) {
    for (int i = 0; i < settings.mqtt_topic_count; i++)
        if (!strcmp(settings.mqtt_topics[i], t)) return 1;
    return 0;
}

typedef struct {
    char host[64];
    char user[32];
    char pass[64];
    int port;
} mqtt_thread_params_t;

static void * mqtt_test_thread(void * arg) {
    mqtt_thread_params_t * p = (mqtt_thread_params_t *)arg;
    char err[128] = "";
    int rc = mqtt_test_connection(p->host, p->port, p->user, p->pass, err, sizeof(err));
    free(p);
    pthread_mutex_lock(&g_disc_mtx);
    snprintf(g_test_result, sizeof(g_test_result), "%s: %s",
             rc == 0 ? "OK" : "FAIL", err);
    g_test_done = 1;
    pthread_mutex_unlock(&g_disc_mtx);
    return NULL;
}

static void on_mqtt_test_click(lv_event_t * e) {
    (void)e;
    lv_label_set_text(lbl_mqtt_result, tr("Verbinding testen...", "Testing connection..."));
    mqtt_thread_params_t * p = malloc(sizeof(*p));
    if (!p) return;
    snprintf(p->host, sizeof(p->host), "%s", lv_textarea_get_text(ta_mqtt_host));
    snprintf(p->user, sizeof(p->user), "%s", lv_textarea_get_text(ta_mqtt_user));
    snprintf(p->pass, sizeof(p->pass), "%s", lv_textarea_get_text(ta_mqtt_pass));
    p->port = atoi(lv_textarea_get_text(ta_mqtt_port));
    pthread_t t;
    if (pthread_create(&t, NULL, mqtt_test_thread, p) == 0) {
        pthread_detach(t);
    } else {
        free(p);
    }
}

static void on_disc_topic(const char * topic, void * arg) {
    (void)arg;
    pthread_mutex_lock(&g_disc_mtx);
    for (int i = 0; i < g_disc_count; i++)
        if (!strcmp(g_disc_topics[i], topic)) { pthread_mutex_unlock(&g_disc_mtx); return; }
    if (g_disc_count < MQTT_DISC_CAP) {
        snprintf(g_disc_topics[g_disc_count], sizeof(g_disc_topics[0]), "%s", topic);
        g_disc_count++;
        g_disc_dirty = 1;
    }
    pthread_mutex_unlock(&g_disc_mtx);
}

static void * mqtt_discover_thread(void * arg) {
    mqtt_thread_params_t * p = (mqtt_thread_params_t *)arg;
    pthread_mutex_lock(&g_disc_mtx);
    g_disc_count = 0; g_disc_dirty = 1;
    pthread_mutex_unlock(&g_disc_mtx);
    /* 5 second scan of "#" is enough to catch retained + a couple of
     * ticks of live traffic on a normal home broker. */
    int n = mqtt_discover_topics(p->host, p->port, p->user, p->pass, "#", 5000,
                                 on_disc_topic, NULL);
    free(p);
    pthread_mutex_lock(&g_disc_mtx);
    snprintf(g_test_result, sizeof(g_test_result),
             n < 0 ? tr("Ontdekken mislukt (controleer inlog/host)", "Discovery failed (check creds/host)")
                   : tr("Ontdekken klaar: %d topic%s gezien", "Discovery done: %d topic%s seen"),
             n, n == 1 ? "" : "s");
    g_test_done = 1;
    g_disc_running = 0;
    pthread_mutex_unlock(&g_disc_mtx);
    return NULL;
}

static void on_mqtt_discover_click(lv_event_t * e) {
    (void)e;
    pthread_mutex_lock(&g_disc_mtx);
    if (g_disc_running) { pthread_mutex_unlock(&g_disc_mtx); return; }
    g_disc_running = 1;
    pthread_mutex_unlock(&g_disc_mtx);
    lv_label_set_text(lbl_mqtt_result, tr("5s op # abonneren...", "Subscribing to # for 5s..."));
    mqtt_thread_params_t * p = malloc(sizeof(*p));
    if (!p) {
        pthread_mutex_lock(&g_disc_mtx);
        g_disc_running = 0;
        pthread_mutex_unlock(&g_disc_mtx);
        return;
    }
    snprintf(p->host, sizeof(p->host), "%s", lv_textarea_get_text(ta_mqtt_host));
    snprintf(p->user, sizeof(p->user), "%s", lv_textarea_get_text(ta_mqtt_user));
    snprintf(p->pass, sizeof(p->pass), "%s", lv_textarea_get_text(ta_mqtt_pass));
    p->port = atoi(lv_textarea_get_text(ta_mqtt_port));
    pthread_t t;
    if (pthread_create(&t, NULL, mqtt_discover_thread, p) == 0) {
        pthread_detach(t);
    } else {
        free(p);
        pthread_mutex_lock(&g_disc_mtx);
        g_disc_running = 0;
        pthread_mutex_unlock(&g_disc_mtx);
    }
}

static void rebuild_topic_checkboxes(void) {
    if (!topics_container) return;
    /* Wipe existing children. */
    lv_obj_clean(topics_container);
    cb_count = 0;
    int n;
    pthread_mutex_lock(&g_disc_mtx);
    n = g_disc_count;
    if (n > 16) n = 16;
    /* Snapshot to a local array so we hold the mutex briefly. */
    char snap[16][96];
    for (int i = 0; i < n; i++)
        snprintf(snap[i], sizeof(snap[0]), "%.*s", (int)sizeof(snap[0]) - 1, g_disc_topics[i]);
    pthread_mutex_unlock(&g_disc_mtx);

    int y = 0;
    for (int i = 0; i < n; i++) {
        lv_obj_t * row = lv_obj_create(topics_container);
        lv_obj_set_size(row, SX(760), SY(36));
        lv_obj_align(row, LV_ALIGN_TOP_LEFT, 0, y);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        cb_topics[i] = lv_checkbox_create(row);
        lv_checkbox_set_text(cb_topics[i], "");
        lv_obj_align(cb_topics[i], LV_ALIGN_LEFT_MID, 0, 0);
        if (topic_is_subscribed(snap[i]))
            lv_obj_add_state(cb_topics[i], LV_STATE_CHECKED);

        lbl_topics[i] = lv_label_create(row);
        lv_obj_set_style_text_color(lbl_topics[i], lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(lbl_topics[i], SF(18), 0);
        lv_label_set_text(lbl_topics[i], snap[i]);
        lv_obj_align(lbl_topics[i], LV_ALIGN_LEFT_MID, SX(36), 0);

        y += 38;
    }
    cb_count = n;
}

static void mqtt_tick(void) {
    if (g_disc_dirty) {
        g_disc_dirty = 0;
        rebuild_topic_checkboxes();
    }
    if (g_test_done) {
        g_test_done = 0;
        char buf[200];
        pthread_mutex_lock(&g_disc_mtx);
        snprintf(buf, sizeof(buf), "%s", g_test_result);
        pthread_mutex_unlock(&g_disc_mtx);
        if (lbl_mqtt_result) lv_label_set_text(lbl_mqtt_result, buf);
    }
}

static void on_mqtt_apply_click(lv_event_t * e) {
    (void)e;
    snprintf(settings.mqtt_host, sizeof(settings.mqtt_host),
             "%s", lv_textarea_get_text(ta_mqtt_host));
    settings.mqtt_port = atoi(lv_textarea_get_text(ta_mqtt_port));
    if (settings.mqtt_port == 0) settings.mqtt_port = 1883;
    snprintf(settings.mqtt_user, sizeof(settings.mqtt_user),
             "%s", lv_textarea_get_text(ta_mqtt_user));
    snprintf(settings.mqtt_pass, sizeof(settings.mqtt_pass),
             "%s", lv_textarea_get_text(ta_mqtt_pass));
    /* Topic list = the currently-checked checkboxes from the discovered
     * list. If discovery wasn't run, preserve the existing topics so the
     * user doesn't accidentally wipe their config by clicking Apply. */
    if (cb_count > 0) {
        settings.mqtt_topic_count = 0;
        for (int i = 0; i < cb_count && settings.mqtt_topic_count < 8; i++) {
            if (lv_obj_has_state(cb_topics[i], LV_STATE_CHECKED)) {
                snprintf(settings.mqtt_topics[settings.mqtt_topic_count],
                         sizeof(settings.mqtt_topics[0]),
                         "%s", lv_label_get_text(lbl_topics[i]));
                settings.mqtt_topic_count++;
            }
        }
    }
    settings_save();
    /* Also mirror to /mnt/data/mqtt.cfg: the Itho status subscriber
     * (ventilation.c) and the HA discovery push (ha_mqtt.c) read that file. */
    FILE * f = fopen("/mnt/data/mqtt.cfg", "w");
    if (f) {
        fprintf(f, "%s:%s:%s\n", settings.mqtt_host, settings.mqtt_user,
                settings.mqtt_pass);
        fclose(f); chmod("/mnt/data/mqtt.cfg", 0600);
    }
    mqtt_client_restart();
    vent_mqtt_reload();        /* reconnect both with the new broker */
    ha_mqtt_reload();
    lv_label_set_text(lbl_mqtt_result,
        tr("Toegepast - abonnee verbindt opnieuw met de nieuwe instellingen.",
           "Applied - subscriber reconnecting with new settings."));
}

static void on_mqtt_enabled_change(lv_event_t * e) {
    settings.mqtt_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    mqtt_client_restart();     /* switching off drops the live session at once */
}

/* ============== Meldingen: notifications from outside (#102) ============== */
static lv_obj_t * nx_lbl_help = NULL;
static lv_obj_t * nx_lbl_test = NULL;

static void nx_help_text(void) {
    if (!nx_lbl_help) return;
    char ip[40];
    ft_lan_ip(ip, sizeof ip);
    if (!settings.notify_enabled) {
        lv_label_set_text(nx_lbl_help, tr("Uit: de Toon neemt geen meldingen aan.",
                                          "Off: the Toon accepts no notifications."));
        return;
    }
    lv_label_set_text_fmt(nx_lbl_help,
        tr("Sleutel: %s\n\n"
           "HTTP:  POST http://%s:10081/api/notify\n"
           "       header  X-FreeToon-Token: <sleutel>\n"
           "MQTT:  freetoon/toon/notify  (broker uit mqtt.cfg)\n\n"
           "JSON:  {\"title\":\"Voordeur\", \"text\":\"Er wordt aangebeld\",\n"
           "        \"priority\":\"info|normal|urgent\", \"icon\":\"bell\", \"timeout\":60}",
           "Token: %s\n\n"
           "HTTP:  POST http://%s:10081/api/notify\n"
           "       header  X-FreeToon-Token: <token>\n"
           "MQTT:  freetoon/toon/notify  (broker from mqtt.cfg)\n\n"
           "JSON:  {\"title\":\"Front door\", \"text\":\"Someone rang\",\n"
           "        \"priority\":\"info|normal|urgent\", \"icon\":\"bell\", \"timeout\":60}"),
        settings.notify_token, ip);
}

static void on_nx_enable(lv_event_t * e) {
    settings.notify_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    if (settings.notify_enabled && !settings.notify_token[0]) notify_ext_new_token();
    settings_save();
    nx_help_text();
}
static void on_nx_new_token(lv_event_t * e) {
    (void)e;
    notify_ext_new_token();
    settings_save();
    nx_help_text();
}
static void on_nx_quiet(lv_event_t * e) {
    lv_obj_t * dd = lv_event_get_target(e);
    int which = (int)(intptr_t)lv_event_get_user_data(e);
    int v = (int)lv_dropdown_get_selected(dd);
    if (which == 0) settings.notify_quiet_from = v; else settings.notify_quiet_to = v;
    settings_save();
}
static void on_nx_test(lv_event_t * e) {
    (void)e;
    static const char * js =
        "{\"title\":\"Testmelding\",\"text\":\"Zo ziet een melding van buiten eruit.\\nTik op OK om te sluiten.\","
        "\"priority\":\"normal\",\"icon\":\"bell\",\"timeout\":20,\"sender\":\"FreeToon\",\"id\":\"test\"}";
    int rc = notify_ext_post_json(js, strlen(js), "Test");
    if (nx_lbl_test)
        lv_label_set_text(nx_lbl_test, rc == NOTIFY_OK ? "" :
                          tr("Zet eerst 'Meldingen van buiten' aan.", "Switch on 'Notifications from outside' first."));
}
static void on_nx_modal_delete(lv_event_t * e) { (void)e; nx_lbl_help = nx_lbl_test = NULL; }

static void open_notify_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Meldingen", "Notifications"), 600);
    lv_obj_add_event_cb(p, on_nx_modal_delete, LV_EVENT_DELETE, NULL);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    int y = 70;

    lv_obj_t * r = panel_row(p, y, tr("Meldingen van buiten toestaan", "Notifications from outside"), NULL);
    row_switch(r, settings.notify_enabled, on_nx_enable);
    y += 86;

    /* quiet hours: only "urgent" wakes a dark screen */
    r = panel_row(p, y, tr("Stille uren", "Quiet hours"), NULL);
    {
        static char hours[24 * 6 + 1];
        if (!hours[0]) {
            size_t o = 0;
            for (int h = 0; h < 24; h++) o += (size_t)snprintf(hours + o, sizeof hours - o, h ? "\n%02d:00" : "%02d:00", h);
        }
        for (int k = 0; k < 2; k++) {
            lv_obj_t * dd = lv_dropdown_create(r);
            lv_dropdown_set_options(dd, hours);
            lv_dropdown_set_selected(dd, (uint16_t)(k == 0 ? settings.notify_quiet_from : settings.notify_quiet_to));
            lv_obj_set_width(dd, SX(120));
            lv_obj_align(dd, LV_ALIGN_RIGHT_MID, k == 0 ? SX(-176) : SX(-12), 0);
            lv_obj_add_event_cb(dd, on_nx_quiet, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)k);
        }
        lv_obj_t * tl = lv_label_create(r);
        lv_label_set_text(tl, tr("tot", "to"));
        lv_obj_set_style_text_color(tl, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_align(tl, LV_ALIGN_RIGHT_MID, SX(-142), 0);
    }
    y += 86;

    lv_obj_t * q = lv_label_create(p);
    lv_obj_set_style_text_color(q, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(q, SF(14), 0);
    lv_obj_set_width(q, SX(740));
    lv_label_set_long_mode(q, LV_LABEL_LONG_WRAP);
    lv_label_set_text(q, tr("info: alleen als het scherm aan is.  normal: maakt het scherm wakker, behalve in de stille uren.  "
                            "urgent: altijd, blijft staan tot OK. Alles komt ook in de inbox. Zelfde tijd = geen stille uren.",
                            "info: only while the screen is on.  normal: wakes the screen, except in the quiet hours.  "
                            "urgent: always, stays until OK. Everything also goes to the inbox. Same time = no quiet hours."));
    lv_obj_align(q, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    y += 60;

    lv_obj_t * b1 = modal_small_btn(p, SX(200), tr("Testmelding", "Test"), 0x2e6e3a, on_nx_test, 0);
    lv_obj_align(b1, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_t * b2 = modal_small_btn(p, SX(200), tr("Nieuwe sleutel", "New token"), 0x224466, on_nx_new_token, 0);
    lv_obj_align(b2, LV_ALIGN_TOP_LEFT, SX(220), SY(y));
    nx_lbl_test = lv_label_create(p);
    lv_obj_set_style_text_color(nx_lbl_test, lv_color_hex(0xf0a040), 0);
    lv_obj_set_style_text_font(nx_lbl_test, SF(14), 0);
    lv_label_set_text(nx_lbl_test, "");
    lv_obj_align(nx_lbl_test, LV_ALIGN_TOP_LEFT, SX(440), SY(y + 14));
    y += 60;

    nx_lbl_help = lv_label_create(p);
    lv_obj_set_style_text_color(nx_lbl_help, lv_color_hex(0x9fc4e6), 0);
    lv_obj_set_style_text_font(nx_lbl_help, SF(16), 0);
    lv_obj_set_width(nx_lbl_help, SX(740));
    lv_label_set_long_mode(nx_lbl_help, LV_LABEL_LONG_WRAP);
    lv_obj_align(nx_lbl_help, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    nx_help_text();
}

/* ============== Geluid: notification sounds, ReToon only (sound.h) ==============
 * The tile shows only when sound_available(): on the stock software there is
 * no sound at all. */
static lv_obj_t * snd_lbl_vol = NULL;

static void on_snd_switch(lv_event_t * e) {
    int * field = (int *)lv_event_get_user_data(e);
    *field = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
static void on_snd_vol(lv_event_t * e) {
    lv_obj_t * s = lv_event_get_target(e);
    settings.sound_volume = (int)lv_slider_get_value(s);
    if (snd_lbl_vol) lv_label_set_text_fmt(snd_lbl_vol, "%d%%", settings.sound_volume);
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) settings_save();   /* once, not per step */
}
static void on_snd_quiet(lv_event_t * e) {
    lv_obj_t * dd = lv_event_get_target(e);
    int which = (int)(intptr_t)lv_event_get_user_data(e);
    int v = (int)lv_dropdown_get_selected(dd);
    if (which == 0) settings.sound_quiet_from = v; else settings.sound_quiet_to = v;
    settings_save();
}
static void on_snd_test(lv_event_t * e) { (void)e; sound_test(); }
static void on_snd_modal_delete(lv_event_t * e) { (void)e; snd_lbl_vol = NULL; }

/* A switch row bound to an int field of settings. */
static void snd_switch_row(lv_obj_t * p, int y, const char * title, int * field) {
    lv_obj_t * r = panel_row(p, y, title, NULL);
    lv_obj_t * sw = lv_switch_create(r);
    lv_obj_set_size(sw, SX(64), SY(30));
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, SX(-4), 0);
    if (*field) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, on_snd_switch, LV_EVENT_VALUE_CHANGED, field);
}

static void open_sound_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;            /* an empty strip on the right to swipe the list (user, 2026-12-10) */
    lv_obj_t * p = modal_open(tr("Geluid", "Sound"), 900);
    lv_obj_add_event_cb(p, on_snd_modal_delete, LV_EVENT_DELETE, NULL);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    int y = 70;

    snd_switch_row(p, y, tr("Geluid", "Sound"), &settings.sound_enabled);
    y += 86;
    snd_switch_row(p, y, tr("Nieuwe berichten", "New messages"), &settings.sound_messages);
    y += 86;
    snd_switch_row(p, y, tr("Meldingen van buiten", "Notifications from outside"), &settings.sound_notify);
    y += 86;
    snd_switch_row(p, y, tr("Deurbel", "Doorbell"), &settings.sound_doorbell);
    y += 86;

    lv_obj_t * r = panel_row(p, y, tr("Volume", "Volume"), &snd_lbl_vol);
    lv_label_set_text_fmt(snd_lbl_vol, "%d%%", settings.sound_volume);
    lv_obj_t * s = row_slider(r, 0, 100, settings.sound_volume, on_snd_vol);
    lv_obj_add_event_cb(s, on_snd_vol, LV_EVENT_RELEASED, NULL);
    y += 86;

    snd_switch_row(p, y, tr("Stille uren", "Quiet hours"), &settings.sound_quiet);
    y += 86;
    r = panel_row(p, y, tr("Stil van", "Quiet from"), NULL);
    {
        static char hours[24 * 6 + 1];
        if (!hours[0]) {
            size_t o = 0;
            for (int h = 0; h < 24; h++) o += (size_t)snprintf(hours + o, sizeof hours - o, h ? "\n%02d:00" : "%02d:00", h);
        }
        for (int k = 0; k < 2; k++) {
            lv_obj_t * dd = lv_dropdown_create(r);
            lv_dropdown_set_options(dd, hours);
            lv_dropdown_set_selected(dd, (uint16_t)(k == 0 ? settings.sound_quiet_from : settings.sound_quiet_to));
            lv_obj_set_width(dd, SX(120));
            lv_obj_align(dd, LV_ALIGN_RIGHT_MID, k == 0 ? SX(-176) : SX(-12), 0);
            lv_obj_add_event_cb(dd, on_snd_quiet, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)k);
        }
        lv_obj_t * tl = lv_label_create(r);
        lv_label_set_text(tl, tr("tot", "to"));
        lv_obj_set_style_text_color(tl, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_align(tl, LV_ALIGN_RIGHT_MID, SX(-142), 0);
    }
    y += 86;
    snd_switch_row(p, y, tr("Urgent en deurbel ook in stille uren", "Urgent and doorbell in quiet hours too"),
                   &settings.sound_quiet_urgent);
    y += 86;

    lv_obj_t * b = modal_small_btn(p, SX(200), tr("Test", "Test"), 0x2e6e3a, on_snd_test, 0);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_t * bl = lv_label_create(p);
    lv_obj_set_style_text_color(bl, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(bl, SF(14), 0);
    lv_obj_set_width(bl, SX(540));
    lv_label_set_long_mode(bl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(bl, tr("Speelt alle geluiden na elkaar: bericht, melding, urgente melding, deurbel.",
                             "Plays every sound in a row: message, notification, urgent notification, doorbell."));
    lv_obj_align(bl, LV_ALIGN_TOP_LEFT, SX(220), SY(y + 6));
    y += 66;

    lv_obj_t * q = lv_label_create(p);
    lv_obj_set_style_text_color(q, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(q, SF(14), 0);
    lv_obj_set_width(q, SX(740));
    lv_label_set_long_mode(q, LV_LABEL_LONG_WRAP);
    lv_label_set_text(q, tr("Een bericht of melding klinkt een keer; hetzelfde soort geluid hooguit "
                            "eens per 10 seconden. Zelfde tijd bij van en tot = geen stille uren.",
                            "A message or notification sounds once; the same kind at most once per 10 seconds. "
                            "The same from and to time = no quiet hours."));
    lv_obj_align(q, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
}

static void open_mqtt_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open("MQTT", 760);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;

    /* Enabled toggle — lets MQTT be turned off entirely (the broker subscriber
     * otherwise always runs whenever a host is configured). */
    lv_obj_t * r_en = panel_row(p, y, tr("MQTT inschakelen", "MQTT enabled"), NULL);
    row_switch(r_en, settings.mqtt_enabled, on_mqtt_enabled_change);
    y += 82;

    /* Host */
    lv_obj_t * lbl_h = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_h, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_h, SF(22), 0);
    lv_label_set_text(lbl_h, tr("Broker-host:", "Broker host:"));
    lv_obj_align(lbl_h, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_mqtt_host = lv_textarea_create(p); ta_make_numeric(ta_mqtt_host);
    lv_obj_set_size(ta_mqtt_host, SX(380), SY(44));
    lv_obj_align(ta_mqtt_host, LV_ALIGN_TOP_LEFT, SX(240), y - 4);
    lv_textarea_set_one_line(ta_mqtt_host, true);
    lv_textarea_set_text(ta_mqtt_host, settings.mqtt_host);
    /* Port — separate text area on the right */
    lv_obj_t * lbl_p = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_p, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_p, SF(22), 0);
    lv_label_set_text(lbl_p, tr("Poort:", "Port:"));
    lv_obj_align(lbl_p, LV_ALIGN_TOP_LEFT, SX(640), y);
    ta_mqtt_port = lv_textarea_create(p); ta_make_numeric(ta_mqtt_port);
    lv_obj_set_size(ta_mqtt_port, SX(100), SY(44));
    lv_obj_align(ta_mqtt_port, LV_ALIGN_TOP_LEFT, SX(720), y - 4);
    lv_textarea_set_one_line(ta_mqtt_port, true);
    char portbuf[8]; snprintf(portbuf, sizeof(portbuf), "%d",
                              settings.mqtt_port ? settings.mqtt_port : 1883);
    lv_textarea_set_text(ta_mqtt_port, portbuf);
    y += 60;

    /* User */
    lv_obj_t * lbl_u = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_u, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_u, SF(22), 0);
    lv_label_set_text(lbl_u, tr("Gebruiker (opt):", "User (opt):"));
    lv_obj_align(lbl_u, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_mqtt_user = lv_textarea_create(p);
    lv_obj_set_size(ta_mqtt_user, SX(380), SY(44));
    lv_obj_align(ta_mqtt_user, LV_ALIGN_TOP_LEFT, SX(240), y - 4);
    lv_textarea_set_one_line(ta_mqtt_user, true);
    lv_textarea_set_text(ta_mqtt_user, settings.mqtt_user);
    y += 60;

    /* Pass */
    lv_obj_t * lbl_pw = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_pw, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_pw, SF(22), 0);
    lv_label_set_text(lbl_pw, tr("Wachtwoord (opt):", "Pass (opt):"));
    lv_obj_align(lbl_pw, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_mqtt_pass = lv_textarea_create(p);
    lv_obj_set_size(ta_mqtt_pass, SX(380), SY(44));
    lv_obj_align(ta_mqtt_pass, LV_ALIGN_TOP_LEFT, SX(240), y - 4);
    lv_textarea_set_one_line(ta_mqtt_pass, true);
    lv_textarea_set_password_mode(ta_mqtt_pass, true);
    lv_textarea_set_text(ta_mqtt_pass, settings.mqtt_pass);
    y += 60;

    /* Test / Discover / Apply buttons */
    lv_obj_t * b_test = lv_btn_create(p);
    lv_obj_set_size(b_test, SX(220), SY(50));
    lv_obj_align(b_test, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_set_style_bg_color(b_test, lv_color_hex(0x2a4060), 0);
    lv_obj_add_event_cb(b_test, on_mqtt_test_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bl1 = lv_label_create(b_test);
    lv_label_set_text(bl1, tr("Verbinding testen", "Test connection")); lv_obj_center(bl1);

    lv_obj_t * b_disc = lv_btn_create(p);
    lv_obj_set_size(b_disc, SX(250), SY(50));
    lv_obj_align(b_disc, LV_ALIGN_TOP_LEFT, SX(240), y);
    lv_obj_set_style_bg_color(b_disc, lv_color_hex(0x2a4060), 0);
    lv_obj_add_event_cb(b_disc, on_mqtt_discover_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bl2 = lv_label_create(b_disc);
    lv_label_set_text(bl2, tr("Topics ontdekken (5s)", "Discover topics (5s)")); lv_obj_center(bl2);

    lv_obj_t * b_apply = lv_btn_create(p);
    lv_obj_set_size(b_apply, SX(200), SY(50));
    lv_obj_align(b_apply, LV_ALIGN_TOP_LEFT, SX(500), y);
    lv_obj_set_style_bg_color(b_apply, lv_color_hex(0xc06030), 0);
    lv_obj_add_event_cb(b_apply, on_mqtt_apply_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bl3 = lv_label_create(b_apply);
    lv_label_set_text(bl3, tr("Toepassen + herstart", "Apply + restart")); lv_obj_center(bl3);
    y += 60;

    /* Result line */
    lbl_mqtt_result = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_mqtt_result, lv_color_hex(0xa8c4dc), 0);
    lv_obj_set_style_text_font(lbl_mqtt_result, SF(18), 0);
    lv_obj_set_width(lbl_mqtt_result, SX(770));
    lv_label_set_long_mode(lbl_mqtt_result, LV_LABEL_LONG_WRAP);
    lv_obj_align(lbl_mqtt_result, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_label_set_text(lbl_mqtt_result, tr("Klaar. Test de broker of kies Ontdekken.", "Ready. Test the broker or hit Discover."));
    y += 40;

    /* Discovered-topic checklist container — scrollable column */
    topics_container = lv_obj_create(p);
    lv_obj_set_size(topics_container, SX(770), SY(280));
    lv_obj_align(topics_container, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_set_style_bg_opa(topics_container, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(topics_container, 0, 0);
    lv_obj_set_style_pad_all(topics_container, 0, 0);
    cb_count = 0;
    /* Pre-populate the checklist with the currently-subscribed topics so
     * the user sees them before clicking Discover. */
    pthread_mutex_lock(&g_disc_mtx);
    g_disc_count = 0;
    for (int i = 0; i < settings.mqtt_topic_count && i < MQTT_DISC_CAP; i++) {
        if (!settings.mqtt_topics[i][0]) continue;
        snprintf(g_disc_topics[g_disc_count++],
                 sizeof(g_disc_topics[0]), "%s", settings.mqtt_topics[i]);
    }
    g_disc_dirty = 1;
    pthread_mutex_unlock(&g_disc_mtx);

    /* Hook the 1s modal timer so we can pick up async worker results. */
    modal_tick_fn = mqtt_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 500, NULL);
}

lv_obj_t * screen_settings_create(void) {
    if (scr_root && scr_light_mode == settings.home_light_mode) return scr_root;
#ifdef SIM
    g_sim_ntiles = 0;               /* tiles of the screen built below */
#endif
    if (scr_root) {
        lv_obj_del(scr_root);
        scr_root = NULL;
    }
    scr_light_mode = settings.home_light_mode;

    scr_root = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_root, lv_color_hex(THEME_BG), 0);
    lv_obj_clear_flag(scr_root, LV_OBJ_FLAG_SCROLLABLE);

    /* Header — permanently fixed at top so close button never scrolls away */
    int x_w = (DISP_VER < 600) ? 60 : 70;
    int x_h = (DISP_VER < 600) ? 46 : 50;
    lv_obj_t * btn_close = lv_btn_create(scr_root);
    lv_obj_set_size(btn_close, x_w, x_h);
    lv_obj_align(btn_close, LV_ALIGN_TOP_RIGHT, SX(-12), SY(12));
    lv_obj_set_style_bg_color(btn_close, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(btn_close, 12, 0);
    lv_obj_set_ext_click_area(btn_close, 25);
    lv_obj_add_event_cb(btn_close, on_back, LV_EVENT_CLICKED, NULL);
    lv_obj_t * xl = lv_label_create(btn_close);
    lv_label_set_text(xl, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_color(xl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(xl, SF(22), 0);
    lv_obj_center(xl);

    lv_obj_t * title = lv_label_create(scr_root);
    lv_obj_set_style_text_color(title, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(title, SF(28), 0);
    lv_label_set_text(title, tr("Instellingen", "Settings"));
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, SX(24), SY(24));

    /* Scrollable container for category tiles below the header */
    scr_tiles_cont = lv_obj_create(scr_root);
    lv_obj_set_pos(scr_tiles_cont, 0, SY(104));
    lv_obj_set_size(scr_tiles_cont, LV_HOR_RES, LV_VER_RES - SY(104));
    lv_obj_set_style_bg_opa(scr_tiles_cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(scr_tiles_cont, 0, 0);
    lv_obj_set_style_pad_all(scr_tiles_cont, 0, 0);
    lv_obj_set_style_pad_bottom(scr_tiles_cont, SY(24), 0);
    lv_obj_add_flag(scr_tiles_cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(scr_tiles_cont, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(scr_tiles_cont, LV_SCROLLBAR_MODE_AUTO);

    /* Category tiles in a compact 4-column grid, sorted alphabetically (CR9) */
    const int COLS = 4, MX = 20, TOP = 8, GAPX = 14, GAPY = 12;
    #define GX(i) (SX(MX + ((i) % COLS) * (SETT_TILE_W + GAPX)))
    #define GY(i) (SY(TOP + ((i) / COLS) * (SETT_TILE_H + GAPY)))
    int n = 0;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_CHARGE, tr("Adapters", "Adapters"),
              tr("meter & ketel", "meter & boiler"), open_adapters); n++;
    make_tile(GX(n), GY(n), &icon_trash, NULL, tr("Afval", "Waste"),
              tr("ophaalmeldingen", "pickup alerts"), open_waste_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_LIST, tr("Agenda", "Calendar"),
              tr("HA + iCal-afspraken", "HA + iCal events"), open_calendar_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_IMAGE, tr("Animaties", "Animations"),
              tr("effecten & feest", "effects & party"), open_anim_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_LOOP, tr("Auto-wisselen", "Auto-rotate"),
              tr("tegel wisselen", "cycle tile"), open_rotate_modal); n++;
    if (blesens_available()) {   /* ReToon on a Toon 2: the combo chip's Bluetooth */
        make_tile(GX(n), GY(n), NULL, LV_SYMBOL_BLUETOOTH, tr("Bluetooth-sensoren", "Bluetooth sensors"),
                  tr("temperatuur & knoppen", "temperature & buttons"), open_ble); n++;
    }
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_COPY, tr("Clientmodus", "Client mode"),
              tr("een master-Toon spiegelen", "mirror a master Toon"), open_client_modal); n++;
    if (tile_slots_integration_by_id("crypto") != NULL) {
        make_tile(GX(n), GY(n), NULL, LV_SYMBOL_LIST, "Crypto",
                  tr("kies munten", "pick coins"), open_crypto_picker); n++;
    }
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_EDIT, tr("Dim indeling", "Dim layout"),
              tr("dim-blokken (opt-in)", "dim blocks (opt-in)"), open_dim_layout_editor); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_HOME, "Domoticz",
              tr("licht & zonwering", "lights & blinds"), open_domoticz); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_CHARGE, tr("Energie", "Energy"),
              tr("grafieken & verbruik", "charts & usage"), open_energy_stats); n++;
    if (sound_available()) {           /* ReToon only: stock has no sound */
        make_tile(GX(n), GY(n), NULL, LV_SYMBOL_VOLUME_MAX, tr("Geluid", "Sound"),
                  tr("berichten, deurbel", "messages, doorbell"), open_sound_modal); n++;
    }
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_HOME, "Home Assistant",
              tr("host, token, entiteiten", "host, token, entities"), open_ha_entities_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_HOME, "Homey",
              tr("adres & API-sleutel", "address & API key"), open_homey); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_EDIT, tr("Indeling", "Layout"),
              tr("tegelindeling bewerken", "tile layout editor"), open_layout_editor); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_PLUS, tr("Integraties", "Integrations"),
              tr("P1 / water / vent / HA", "P1 / water / vent / HA"), open_integrations_modal); n++;
    make_tile(GX(n), GY(n), &icon_flame, NULL, tr("Ketel via Toon", "Boiler via Toon"),
              tr("ketel aan andere Toon", "boiler on another Toon"), open_boiler_remote_modal); n++;
    {
        static char mp_sub[48];
        int mp_upd = app_updates_get(NULL, 0);
        if (mp_upd > 0)
            snprintf(mp_sub, sizeof mp_sub, tr("%d app-update(s) beschikbaar", "%d app update(s) available"), mp_upd);
        else
            snprintf(mp_sub, sizeof mp_sub, "%s", tr("integraties installeren", "install integrations"));
        make_tile(GX(n), GY(n), NULL, LV_SYMBOL_DOWNLOAD, "Marketplace", mp_sub, open_marketplace); n++;
    }
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_BELL, tr("Meldingen", "Notifications"),
              tr("grote meldingen van buiten", "notifications from outside"), open_notify_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_WIFI, "MQTT",
              tr("broker + topics", "broker + topics"), open_mqtt_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_LIST, tr("Nieuwslezer", "Newsreader"),
              tr("RSS-koppenticker", "RSS headlines ticker"), open_news_modal); n++;
    if (!platform_is_retoon()) {   /* ReToon: toon-boilerd owns the boiler port */
        make_tile(GX(n), GY(n), NULL, LV_SYMBOL_GPS, "OT Bridge",
                  tr("direct / via OTGW", "direct / via OTGW"), open_otbridge_modal); n++;
    }
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_CHARGE, "Philips Hue",
              tr("bridge koppelen & lampen", "bridge pairing & lights"), open_hue); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_OK, tr("Pincode", "PIN code"),
              tr("wijzigingen vergrendelen", "lock changes"), open_pin_settings_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_LIST, tr("Programma", "Schedule"),
              tr("weekschema thermostaat", "weekly thermostat schedule"), open_program_screen); n++;
    make_tile(GX(n), GY(n), wxicon_flat_sun(), NULL, tr("Scherm", "Display"),
              tr("scherminstellingen", "display settings"), open_display_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_EYE_CLOSE, tr("Schoonmaken", "Clean"),
              tr("30 s schermvergrendeling", "30 s screen lock"), open_clean_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_HOME, tr("Tegels", "Tiles"),
              tr("starttegels toewijzen", "assign home tiles"), open_tile_slots_modal); n++;
#ifndef WASM_BUILD   /* the bot runs on the Toon; the browser view can't manage it */
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_ENVELOPE, "Telegram",
              tr("bot & meldingen", "bot & alerts"), open_telegram_modal); n++;
#endif
    make_tile(GX(n), GY(n), &icon_chart, NULL, tr("Temperatuurlog", "Temperature log"),
              tr("24-uurs grafiek", "24-hour chart"), open_templogger); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_REFRESH, tr("UI herstarten", "Restart UI"),
              tr("UI of Toon herstarten", "restart UI or Toon"), open_restart_confirm); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_POWER, tr("UI-modus", "UI mode"),
              platform_is_retoon() ? tr("freetoon vs ReToon", "freetoon vs ReToon")
                                   : tr("freetoon vs qt-gui", "freetoon vs qt-gui"), open_uimode_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_DOWNLOAD, tr("Update", "Update"),
              tr("versie & bijwerken", "version & update"), open_about_modal); n++;
    make_tile(GX(n), GY(n), &icon_flame, NULL, tr("Verwarming", "Heating"),
              tr("voorverwarmen, keteltype", "pre-heating, boiler type"), open_heating_modal); n++;
    make_tile(GX(n), GY(n), &icon_radiator, NULL, tr("Voorkeuren", "Presets"),
              tr("schema-streefwaarden", "scheme setpoints"), open_presets_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_WIFI, tr("Webtoegang", "Web Access"),
              tr("bediening via browser", "remote via browser"), open_web_modal); n++;
    make_tile(GX(n), GY(n), wxicon_flat_cloud(), NULL, tr("Weer", "Weather"),
              tr("weer op dimscherm", "weather on dim"), open_weather_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_WIFI, "WiFi",
              tr("zoeken & verbinden", "scan & connect"), open_wifi); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_SETTINGS, "Z-Wave",
              tr("ingebouwde apparaten", "built-in devices"), open_zwave); n++;
    #undef GX
    #undef GY

    return scr_root;
}

#ifdef SIM
/* Sim: open a settings modal directly ("smodal:<name>" argument). */
void screen_settings_sim_modal(const char * which) {
    if (!strcmp(which, "venthomey"))    open_vent_homey_modal(NULL);
    else if (!strcmp(which, "wifiqr"))  screen_settings_open_wifiqr_modal();
    else if (!strcmp(which, "calendar")) open_calendar_modal(NULL);
    else if (!strcmp(which, "integrations")) open_integrations_modal(NULL);
    else if (!strcmp(which, "notify"))  open_notify_modal(NULL);
    else if (!strcmp(which, "sound"))   open_sound_modal(NULL);
    else if (!strcmp(which, "soundtest")) { open_sound_modal(NULL); on_snd_test(NULL); }
    else if (!strcmp(which, "heating")) open_heating_modal(NULL);
    else if (!strcmp(which, "chinst"))  { open_heating_modal(NULL); open_chinst_dialog(NULL); }
    else if (!strcmp(which, "chinstman")) {
        open_heating_modal(NULL); open_chinst_dialog(NULL);
        chinst_type = CH_INST_MANUAL; chinst_temp = 60; chinst_rate = 2; chinst_paint();
    }
    else if (!strcmp(which, "client"))      open_client_modal(NULL);
    else if (!strcmp(which, "clientapply")) on_client_apply(NULL);   /* "Toepassen" in that window */
    else if (!strcmp(which, "calcol"))  { open_calendar_modal(NULL); calcol_open(2); }
    else if (!strcmp(which, "presets"))    open_presets_modal(NULL);
    else if (!strcmp(which, "uimode"))     open_uimode_modal(NULL);
    else if (!strcmp(which, "uimodeqt"))   { open_uimode_modal(NULL); uimode_dialog_open(UIM_QTGUI); }
    else if (!strcmp(which, "uimodertn"))  { open_uimode_modal(NULL); uimode_dialog_open(UIM_TO_RETOON); }
    else if (!strcmp(which, "uimodertnyes")) {        /* and "Ja": SIM_RETOON_NOBOOT=3|4 for the refusals */
        open_uimode_modal(NULL); uimode_dialog_open(UIM_TO_RETOON); on_uimode_confirm_yes(NULL);
    }
    else if (!strcmp(which, "uimodeback")) { open_uimode_modal(NULL); uimode_dialog_open(UIM_BACK_TO_RETOON); }
}
/* Sim: click the settings tile with this title ("stile:<title>"). The
 * latest tile with that title wins (the screen may have been rebuilt). */
int screen_settings_sim_tile(const char * title) {
    for (int i = g_sim_ntiles - 1; i >= 0; i--)
        if (!strcasecmp(g_sim_tiles[i].title, title) && g_sim_tiles[i].obj && lv_obj_is_valid(g_sim_tiles[i].obj)) {
            lv_event_send(g_sim_tiles[i].obj, LV_EVENT_CLICKED, NULL);
            return 0;
        }
    return -1;
}
#endif
