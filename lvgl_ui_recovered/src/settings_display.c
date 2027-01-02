/*
 * settings_display.c - Settings windows "Scherm" (screen-off timers, brightness, dim screen
 * options, theme, light mode, VNC), "Weer" (place, forecast), the WiFi QR tile and "Afval".
 * Moved out of screen_settings.c (#104); the shared window helpers are in settings_internal.h.
 */
#include "wallpaper.h"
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
#include "settings_internal.h"
#include "ui_form.h"
#include "ui_style.h"

static lv_obj_t * sw_dim_wx;
static lv_obj_t * sw_forecast_mode, * sw_weather_feel, * sw_dim_place;
static void on_dim_wx_change(lv_event_t * e) {
    settings.show_dim_weather = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
}
static void on_dim_bars_change(lv_event_t * e) {
    settings.show_dim_bars = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
static void on_dim_bars_vertical_change(lv_event_t * e) {
    settings.dim_bars_vertical = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
static void on_dim_avg_mark_change(lv_event_t * e) {
    settings.dim_avg_mark = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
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
/* Taal / Language. Most screens are built once and kept, with their texts in
 * them, so a change restarts the UI (as after a Marketplace update) instead
 * of leaving half the screens in the old language. */
static void on_language_mode(lv_event_t * e) {          /* the mode selector: 0 = English, 1 = Nederlands */
    int lang = ui_form_modes_get(lv_event_get_target(e)) == 0 ? LANG_EN : LANG_NL;
    if (lang == settings.language) return;
    settings.language = lang;
    settings_save();
    ui_request_restart();
}
static void on_dim_theme_change(lv_event_t * e) {
    settings.dim_theme = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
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
static void on_dim_inbox_icon_change(lv_event_t * e) {
    settings.dim_inbox_icon = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();                       /* the dim screen reads it on each refresh */
}
static void on_energy_nilm_change(lv_event_t * e) {
    settings.energy_nilm_label = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
static void on_energy_tile_bars_change(lv_event_t * e) {
    settings.energy_tile_bars = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();                       /* the Energy tile follows at its next refresh */
}
static void on_energy_tile_totals_change(lv_event_t * e) {
    settings.energy_tile_totals = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();                       /* the Energy tile follows at its next refresh */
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
/* Weather modal: city name, Buienradar GeoNames id and Lat/Lon, saved by
 * "Toepassen" (on_weather_apply). The id is what the forecast API uses; a
 * changed city name or changed coordinates look the id up (geocoding); the id
 * field counts when no lookup was done or it found nothing.
 * The lookups (HTTP, up to 15 s each) run on a worker thread: on the LVGL
 * thread they froze the screen. wx_apply_finish then applies the result on the
 * UI thread, also when the window was closed meanwhile (its own lv_timer, not
 * the modal timer); the widgets are only touched while they still exist. */
static int g_wx_picked = 0;              /* the id field holds a place chosen from the list (the place picker, below) */
static int g_wx_picked_id = 0;
static lv_obj_t * ta_wx_city = NULL;
static lv_obj_t * ta_wx_id   = NULL;
static lv_obj_t * ta_wx_lat  = NULL;
static lv_obj_t * ta_wx_lon  = NULL;
static lv_obj_t * lbl_wx_status = NULL;
static void on_wx_status_delete(lv_event_t * e) {
    /* the window is going (async): its fields go with it, unless a newer window owns them */
    if (lv_event_get_target(e) != lbl_wx_status) return;
    ta_wx_city = ta_wx_id = ta_wx_lat = ta_wx_lon = lbl_wx_status = NULL;
}
/* One Apply at a time. busy belongs to the UI thread; the worker fills the
 * results and then sets done. */
static struct {
    int    do_coords, do_city;            /* lookups to do */
    double la, lo;
    char   city[sizeof settings.weather_location];
    int    gid_c, gid_n;                  /* results: by coordinates, by name */
    char   nm[sizeof settings.weather_location];
    int    swapped, coords_bad, coords_far, field_id;   /* for the status line */
} g_wx;
static int g_wx_busy = 0;
static volatile int g_wx_done = 0;
static void * wx_lookup_thread(void * arg) {
    (void)arg;
    g_wx.gid_c = g_wx.gid_n = 0;
    g_wx.nm[0] = 0;
    if (g_wx.do_coords) g_wx.gid_c = weather_geocode_coords(g_wx.la, g_wx.lo, g_wx.nm, sizeof g_wx.nm);
    if (g_wx.gid_c <= 0 && g_wx.do_city) g_wx.gid_n = weather_geocode(g_wx.city);
    __atomic_store_n(&g_wx_done, 1, __ATOMIC_RELEASE);
    return NULL;
}
static void wx_apply_finish(void) {
    int geo_by_coords = g_wx.gid_c > 0;
    if (geo_by_coords) {
        settings.weather_location_id = g_wx.gid_c;
        if (g_wx.nm[0]) snprintf(settings.weather_location, sizeof settings.weather_location, "%s", g_wx.nm);
        if (ta_wx_city) lv_textarea_set_text(ta_wx_city, settings.weather_location);
        if (ta_wx_id) {
            char idbuf[12]; snprintf(idbuf, sizeof idbuf, "%d", g_wx.gid_c);
            lv_textarea_set_text(ta_wx_id, idbuf);
        }
    }

    int geo_failed = 0;
    if (geo_by_coords) {
        /* place + id come from the coordinates */
    } else if (g_wx.do_city) {
        if (g_wx.gid_n > 0) settings.weather_location_id = g_wx.gid_n;
        else {
            geo_failed = 1;
            if (g_wx.field_id > 0) settings.weather_location_id = g_wx.field_id;
        }
        if (ta_wx_id) {
            char idbuf[12]; snprintf(idbuf, sizeof idbuf, "%d", settings.weather_location_id);
            lv_textarea_set_text(ta_wx_id, idbuf);
        }
    } else if (g_wx.field_id > 0) {
        settings.weather_location_id = g_wx.field_id;
    }
    settings_save();
    weather_relocate_async();
    extern void buienradar_rain_refresh_async(void);
    buienradar_rain_refresh_async();
    if (lbl_wx_status) {
        char st[320]; int o = 0;
        if (g_wx.swapped)
            o += snprintf(st + o, sizeof st - (size_t)o, "%s",
                          tr("Lat en Lon waren omgewisseld - gecorrigeerd. ",
                             "Lat and Lon were swapped - corrected. "));
        if (g_wx.coords_bad)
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
        if (g_wx.coords_far)
            snprintf(st + o, sizeof st - (size_t)o, "%s",
                     tr(" Let op: Lat/Lon liggen buiten Nederland/Belgie.",
                        " Note: Lat/Lon are outside the Netherlands/Belgium."));
        lv_label_set_text(lbl_wx_status, st);
    }
    g_wx_busy = 0;
}
static void wx_poll_cb(lv_timer_t * t) {
    if (!__atomic_load_n(&g_wx_done, __ATOMIC_ACQUIRE)) return;
    lv_timer_del(t);
    g_wx_done = 0;
    wx_apply_finish();
}
static void on_weather_apply(lv_event_t * e) {
    (void)e;
    if (g_wx_busy) {   /* the previous Apply is still looking up its place */
        if (lbl_wx_status) lv_label_set_text(lbl_wx_status, tr("Bezig met opzoeken...", "Looking up..."));
        return;
    }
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
    g_wx.swapped    = swapped;
    g_wx.coords_bad = coords_bad;
    g_wx.coords_far = coords_far;
    g_wx.field_id   = ta_wx_id ? atoi(lv_textarea_get_text(ta_wx_id)) : 0;
    g_wx.do_coords  = have_coords && !coords_bad && coords_changed;
    g_wx.la = la; g_wx.lo = lo;
    g_wx.do_city    = city_changed && settings.weather_location[0];
    if (g_wx_picked && g_wx.field_id == g_wx_picked_id) g_wx.do_city = g_wx.do_coords = 0;   /* a place from the list: keep what was chosen */
    snprintf(g_wx.city, sizeof g_wx.city, "%s", settings.weather_location);
    g_wx.gid_c = g_wx.gid_n = 0;
    g_wx_busy = 1;
    if (!g_wx.do_coords && !g_wx.do_city) { wx_apply_finish(); return; }   /* nothing to look up */
    if (lbl_wx_status) lv_label_set_text(lbl_wx_status, tr("Bezig met opzoeken...", "Looking up..."));
    pthread_t t;
    if (pthread_create(&t, NULL, wx_lookup_thread, NULL) == 0) {
        pthread_detach(t);
        lv_timer_create(wx_poll_cb, 200, NULL);
    } else {
        wx_lookup_thread(NULL);   /* no thread could be started: look up inline, as before */
        g_wx_done = 0;
        wx_apply_finish();
    }
}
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
static lv_obj_t * lbl_light_mode_val = NULL;
static lv_obj_t * sw_light_mode = NULL;
static void settings_apply_theme(void);
static void theme_picker_sync(void);
static void settings_apply_theme(void) {
    settings_grid_retheme();   /* sidebar, headings and tiles of the Settings screen */
    if (cur_modal) {
        /* The window is a ui_page overlay (modal_open): body (child 0), header (child 1). */
        lv_obj_t * panel = cur_modal;
        {
            lv_obj_set_style_bg_color(panel, lv_color_hex(THEME_BG), 0);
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
                    /* Header: the X (a button with its label) and the title */
                    lv_obj_set_style_bg_color(ch, lv_color_hex(THEME_BG), 0);
                    uint32_t hc = lv_obj_get_child_cnt(ch);
                    for (uint32_t hi = 0; hi < hc; hi++) {
                        lv_obj_t * h = lv_obj_get_child(ch, hi);
                        if (lv_obj_check_type(h, &lv_btn_class)) {
                            lv_obj_set_style_bg_color(h, lv_color_hex(THEME_BTN_BG), 0);
                            if (lv_obj_get_child_cnt(h) > 0)
                                lv_obj_set_style_text_color(lv_obj_get_child(h, 0), lv_color_hex(THEME_TEXT_HI), 0);
                        } else if (lv_obj_check_type(h, &lv_label_class)) {
                            lv_obj_set_style_text_color(h, lv_color_hex(THEME_TEXT_HI), 0);
                        }
                    }
                }
            }
        }
    }
}
/* Colour theme picker (Weergave): four swatch buttons, one per theme in theme.h.
 * Each button shows the theme's own background and card colour, so the choice can
 * be seen before it is made. */
static const char * theme_name(int t) {
    switch (t) {
    case UI_THEME_LIGHT:    return tr("Licht", "Light");
    case UI_THEME_DARK:     return tr("Donker", "Dark");
    case UI_THEME_COLORFUL: return tr("Kleurrijk", "Colourful");
    default:                return tr("Blauw", "Blue");
    }
}
/* Display order: light → blue → dark → colourful */
static const int THEME_ORDER[UI_THEME_COUNT] = { UI_THEME_LIGHT, UI_THEME_BLUE, UI_THEME_DARK, UI_THEME_COLORFUL };
static void theme_picker_sync(void) {
    if (lbl_light_mode_val) lv_label_set_text(lbl_light_mode_val, theme_name(theme_index()));
    if (!sw_light_mode) return;
    for (int i = 0; i < UI_THEME_COUNT; i++) {
        lv_obj_t * b = lv_obj_get_child(sw_light_mode, i);
        if (!b) continue;
        int t = THEME_ORDER[i];
        int sel = (t == theme_index());
        lv_obj_set_style_border_width(b, sel ? 3 : 1, 0);
        lv_obj_set_style_border_color(b, lv_color_hex(sel ? THEME_ACCENT_BLUE : THEME_BORDER), 0);
    }
}
static ui_tabs_t g_disp_tabs;
static int disp_current_tab(void) { return g_disp_tabs.sel; }
static int g_disp_rebuild_tab_next = 0; /* the tab the rebuilt window opens on */
static int g_disp_rebuild_tab = -1;     /* >= 0: the Display window is rebuilt (new theme colours) on this tab */
static void disp_reopen_async(void * u) {
    (void)u;
    int tab = g_disp_rebuild_tab;
    g_disp_rebuild_tab = -1;
    if (tab < 0) return;
    screen_settings_close_modals();
    g_disp_rebuild_tab_next = tab;
    open_display_modal(NULL);
}
static void on_theme_pick(lv_event_t * e) {
    int t = (int)(intptr_t)lv_event_get_user_data(e);
    if (t == theme_index()) return;
    settings.ui_theme = t;
    settings.home_light_mode = (t == UI_THEME_LIGHT);
    settings_save();
    theme_picker_sync();
    settings_apply_theme();
    ui_refresh_theme();
    scr_light_mode = -1;
    /* the form parts take their colours when they are built: open the window again in the new theme */
    g_disp_rebuild_tab = disp_current_tab();
    lv_async_call(disp_reopen_async, NULL);
}
static void on_theme_picker_deleted(lv_event_t * e) {
    if (lv_event_get_target(e) == sw_light_mode) sw_light_mode = NULL;
}
/* Colour theme picker for a form: four swatch buttons across w design px at (x, y) in parent,
 * each in the colours of its theme, with the name on a card-coloured chip. */
static lv_obj_t * theme_swatches(lv_obj_t * parent, int x, int y, int w) {
    const int gap = 6, bh = 40;
    int bw = (w - 3 * gap) / 4;
    lv_obj_t * box = lv_obj_create(parent);
    lv_obj_add_event_cb(box, on_theme_picker_deleted, LV_EVENT_DELETE, NULL);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, SX(w), SY(bh));
    lv_obj_align(box, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < UI_THEME_COUNT; i++) {
        int t = THEME_ORDER[i];
        const theme_palette_t * P = &THEME_PALETTES[t];
        lv_obj_t * b = lv_obj_create(box);
        lv_obj_set_size(b, SX(bw), SY(bh));
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(i * (bw + gap)), 0);
        lv_obj_set_style_radius(b, RAD_CHIP, 0);
        lv_obj_set_style_pad_all(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(P->bg), 0);
        if (t == UI_THEME_COLORFUL) {   /* show the colours it brings */
            lv_obj_set_style_bg_color(b, lv_color_hex(0x7a45e0), 0);
            lv_obj_set_style_bg_grad_color(b, lv_color_hex(0xff5fb0), 0);
            lv_obj_set_style_bg_grad_dir(b, LV_GRAD_DIR_HOR, 0);
        }
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(b, on_theme_pick, LV_EVENT_CLICKED, (void *)(intptr_t)t);
        /* a card-coloured pill with the name, like a tile on that theme */
        lv_obj_t * chip = lv_obj_create(b);
        lv_obj_remove_style_all(chip);
        lv_obj_set_size(chip, SX(bw - 14), SY(26));
        lv_obj_set_style_bg_opa(chip, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(chip, lv_color_hex(t == UI_THEME_COLORFUL ? 0x2a1f5c : P->card_bg), 0);
        lv_obj_set_style_radius(chip, RAD_CHIP, 0);
        lv_obj_center(chip);
        lv_obj_clear_flag(chip, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t * l = lv_label_create(chip);
        lv_label_set_text(l, theme_name(t));
        lv_obj_set_style_text_font(l, SF(14), 0);
        lv_obj_set_style_text_color(l, lv_color_hex(P->text_hi), 0);
        lv_obj_center(l);
    }
    return box;
}

/* ===================================================================================================
 * Scherm (Display): four tabs of ui_form blocks (STYLEGUIDE section 9, SETTINGS-PLAN step 4).
 *   Uiterlijk  colour theme, language, the home screen style (tiles / old Toon style)
 *   Dimmen     auto-dim and return-to-home wait times (buttons), brightness (slider with fixed stops)
 *   Dimscherm  what the dim screen shows
 *   Verbruik   usage bars and the Energy tile
 * VNC moved to its own window (settings_vnc.c).
 * =================================================================================================== */

static const int  IDLE_S[6]  = { 10, 20, 30, 60, 120, 300 };
static const char * const IDLE_N[6] = { "10 s", "20 s", "30 s", "1 min", "2 min", "5 min" };
static const int  HOME_S[6]  = { 10, 30, 60, 120, 300, 600 };
static const char * const HOME_N[6] = { "10 s", "30 s", "1 min", "2 min", "5 min", "10 min" };
/* electricity connection: the most it can deliver, in W (phases x 230 V x amps); 0 = nothing chosen, counts as 1x35 A */
#define ELEC_N 7
static const int  ELEC_W[ELEC_N] = { 5750, 8050, 17250, 24150, 34500, 43470, 55200 };
static const char * const ELEC_NAMES[ELEC_N] = {
    "1x25 A", "1x35 A", "3x25 A", "3x35 A", "3x50 A", "3x63 A", "3x80 A" };
static const int  SCALE_K[8] = { 5, 10, 15, 20, 30, 40, 50, 100 };
static const char * const SCALE_N[8] = { "5 kWh", "10 kWh", "15 kWh", "20 kWh", "30 kWh", "40 kWh", "50 kWh", "100 kWh" };
static const int  PWR_K[6] = { 0, 2000, 3000, 4000, 5000, 6000 };   /* 0 = the connection */
static const char * const PWR_N_NL[6] = { "Aansluiting", "2 kW", "3 kW", "4 kW", "5 kW", "6 kW" };
static const char * const PWR_N_EN[6] = { "Connection", "2 kW", "3 kW", "4 kW", "5 kW", "6 kW" };
static const int  GAS_K[8] = { 3, 5, 8, 10, 15, 20, 25, 30 };
static const char * const GAS_N[8] = { "3 m³", "5 m³", "8 m³", "10 m³", "15 m³", "20 m³", "25 m³", "30 m³" };
/* brightness: the stored value is 0..1000 (the backlight scale); the screen shows percent. Active: 10..100 %
 * in steps of 10, dimmed: 5..50 % in steps of 5. */
#define ACT_N 10
#define DIM_N 10
static char act_txt[ACT_N][8], dim_txt[DIM_N][8];
static const char * act_p[ACT_N], * dim_p[DIM_N];

static lv_obj_t * d_sw_idle, * d_ch_idle, * d_sw_home, * d_ch_home;
static lv_obj_t * d_st_act, * d_st_dim, * d_sw_auto, * d_sw_bars, * d_sw_vert, * d_sw_avg, * d_ch_scale, * d_ch_gas, * d_ch_pwr, * d_ch_elec, * d_elec_note, * d_sw_tot;

static int idx_of(const int * a, int n, int v) {
    for (int i = 0; i < n; i++) if (a[i] == v) return i;
    return -1;
}
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* what is greyed follows the switches above it */
static void disp_refresh(void) {
    if (d_ch_idle)  ui_form_enable(lv_obj_get_parent(d_ch_idle), settings.auto_dim_enabled);
    if (d_ch_home)  ui_form_enable(lv_obj_get_parent(d_ch_home), settings.auto_home_enabled);
    /* Automatisch (light sensor) does not grey the active brightness: it is the top of the range the sensor picks from */
    if (d_sw_vert)  ui_form_enable(lv_obj_get_parent(d_sw_vert), settings.show_dim_bars);
    if (d_sw_avg)   ui_form_enable(lv_obj_get_parent(d_sw_avg), settings.show_dim_bars);
    if (d_ch_scale) ui_form_enable(lv_obj_get_parent(d_ch_scale), settings.show_dim_bars);
    if (d_ch_gas)   ui_form_enable(lv_obj_get_parent(d_ch_gas), settings.show_dim_bars);
}
static void on_d_auto_dim(lv_event_t * e) {
    settings.auto_dim_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    disp_refresh();
}
static void on_d_auto_home(lv_event_t * e) {
    settings.auto_home_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    disp_refresh();
}
static void on_d_idle(lv_event_t * e) {
    int i = ui_form_modes_get(lv_event_get_target(e));
    if (i >= 0 && i < 6) settings.auto_dim_seconds = IDLE_S[i];
}
static void on_d_home(lv_event_t * e) {
    int i = ui_form_modes_get(lv_event_get_target(e));
    if (i >= 0 && i < 6) settings.auto_home_seconds = HOME_S[i];
}
static void on_d_act(lv_event_t * e) {
    int v = (lv_slider_get_value(lv_event_get_target(e)) + 1) * 100;
    settings.active_brightness = v;
    backlight_set(v);                       /* live preview */
}
static void on_d_dim(lv_event_t * e) {
    settings.dim_brightness = (lv_slider_get_value(lv_event_get_target(e)) + 1) * 50;
}
static void on_d_auto_brightness(lv_event_t * e) {
    on_auto_brightness_change(e);
    disp_refresh();
}
static void on_d_bars(lv_event_t * e) {
    on_dim_bars_change(e);
    disp_refresh();
}
/* the text right of "Elektra aansluiting": what a full bar means now (also while nothing is chosen) */
static void elec_note_text(char * b, size_t bsz) {
    char kw[16];
    int w = (int)(energy_bar_full_w() + 0.5f);          /* "Volle balk stroom nu", else the connection */
    snprintf(kw, sizeof kw, "%d,%02d", w / 1000, (w % 1000) / 10);
    char * c = kw + strlen(kw) - 1;
    while (c > kw && *c == '0') *c-- = 0;                  /* 5,75  8,05  34,5  55,2 */
    if (*c == ',') *c = 0;
    snprintf(b, bsz, tr("Volle balk bij %s kW", "Full bar at %s kW"), kw);
}
static void elec_note_update(void) {
    char b[120];
    if (!d_elec_note) return;
    elec_note_text(b, sizeof b);
    lv_label_set_text(d_elec_note, b);
    lv_obj_align(d_elec_note, LV_ALIGN_TOP_RIGHT, 0, SY(2));
}
static void on_d_elec(lv_event_t * e) {
    int i = ui_form_modes_get(lv_event_get_target(e));
    if (i >= 0 && i < ELEC_N) { settings.elec_max_w = ELEC_W[i]; settings_save(); elec_note_update(); }
}
static void on_d_scale(lv_event_t * e) {
    int i = ui_form_modes_get(lv_event_get_target(e));
    if (i >= 0 && i < 8) { settings.dim_elec_max_kwh = SCALE_K[i]; settings_save(); }
}
static void on_d_pwr(lv_event_t * e) {
    int i = ui_form_modes_get(lv_event_get_target(e));
    if (i >= 0 && i < 6) { settings.dim_power_full_w = PWR_K[i]; settings_save(); elec_note_update(); }
}
static void on_d_gas(lv_event_t * e) {
    int i = ui_form_modes_get(lv_event_get_target(e));
    if (i >= 0 && i < 8) { settings.dim_gas_max_m3 = GAS_K[i]; settings_save(); }
}

void ui_style_apply_settings(int stock);   /* settings_uimode.c: the home screen style moved to the window Stijl en besturingssysteem */

/* ---- Kleur temperatuur: the colour of the thermostat and Weer nu temperatures ----
 * "Standaard" (the theme's colour, as before) or one of Klok Studio's colours. The temperatures pick it up
 * at their next update (theme_pick), on the home screen and the dim screen. */
static const uint32_t TEMP_SWATCH[] = { 0xffffff, 0x4aa3ff, 0xa77bff, 0xff4d4d, 0xff9f43, 0xffc94d, 0x3ccf7a, 0xff7ad9, 0x8899aa };
#define TEMP_NSW ((int)(sizeof TEMP_SWATCH / sizeof TEMP_SWATCH[0]))
typedef struct { int * setting; lv_obj_t * btn[TEMP_NSW + 1]; } temp_row_t;
static temp_row_t s_temp_rows[2];

static void temp_row_sync(temp_row_t * r) {
    for (int i = 0; i <= TEMP_NSW; i++) {
        if (!r->btn[i]) continue;
        int on = i == 0 ? *r->setting == 0 : *r->setting == (int)(0x1000000 | TEMP_SWATCH[i - 1]);
        lv_obj_set_style_border_width(r->btn[i], on ? 3 : 1, 0);
        lv_obj_set_style_border_color(r->btn[i], lv_color_hex(on ? THEME_ACCENT_BLUE : THEME_BORDER), 0);
    }
}

static void on_temp_row_deleted(lv_event_t * e) {
    temp_row_t * r = lv_event_get_user_data(e);
    for (int i = 0; i <= TEMP_NSW; i++) r->btn[i] = NULL;
}

static void on_temp_swatch(lv_event_t * e) {
    lv_obj_t * b = lv_event_get_target(e);
    temp_row_t * r = lv_obj_get_user_data(lv_obj_get_parent(b));
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (!r) return;
    *r->setting = i == 0 ? 0 : (int)(0x1000000 | TEMP_SWATCH[i - 1]);
    settings_save();
    temp_row_sync(r);
}

/* One row: the name, "Standaard", then the colours. */
static void temp_color_row(ui_form_t * g, temp_row_t * r, int * setting, const char * name) {
    int x, w;
    lv_obj_t * par = ui_form_custom(g, 1, 44, &x, &w);
    r->setting = setting;
    lv_obj_t * box = lv_obj_create(par);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, SX(w), SY(44));
    lv_obj_align(box, LV_ALIGN_TOP_LEFT, SX(x), SY(g->y));
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_user_data(box, r);
    lv_obj_add_event_cb(box, on_temp_row_deleted, LV_EVENT_DELETE, r);
    lv_obj_t * l = lv_label_create(box);
    lv_label_set_text(l, name);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    const int name_w = 170, std_w = 130, sw = 44, gap = 8;
    int bx = name_w;
    for (int i = 0; i <= TEMP_NSW; i++) {
        lv_obj_t * b = lv_obj_create(box);
        lv_obj_remove_style_all(b);
        int bw = i == 0 ? std_w : sw;
        lv_obj_set_size(b, SX(bw), SY(40));
        lv_obj_align(b, LV_ALIGN_LEFT_MID, SX(bx), 0);
        lv_obj_set_style_radius(b, i == 0 ? 10 : LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(i == 0 ? THEME_BTN_BG : TEMP_SWATCH[i - 1]), 0);
        lv_obj_set_style_border_opa(b, LV_OPA_COVER, 0);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_ext_click_area(b, SX(gap / 2));
        lv_obj_add_event_cb(b, on_temp_swatch, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        if (i == 0) {
            lv_obj_t * t = lv_label_create(b);
            lv_label_set_text(t, tr("Standaard", "Standard"));
            lv_obj_set_style_text_font(t, SF(16), 0);
            lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
            lv_obj_center(t);
        }
        r->btn[i] = b;
        bx += bw + gap;
    }
    temp_row_sync(r);
}

static void disp_page_look(lv_obj_t * pg, int W) {
    ui_form_t f = ui_form_begin(pg, 0, 0, W);
    ui_form_cols(&f, 2);
    ui_form_t gk = ui_form_group_begin(&f, 1, tr("KLEURTHEMA", "COLOUR THEME"));
    {
        int x, w;
        lv_obj_t * par = ui_form_custom(&gk, 1, 40, &x, &w);
        sw_light_mode = theme_swatches(par, x, gk.y, w);
        theme_picker_sync();
    }
    ui_form_toggle(&gk, 1, tr("Ook op dimscherm (behalve licht)", "Also on dim screen (not Light)"),
                   settings.dim_theme, on_dim_theme_change, NULL, 0);
    ui_form_group_end(&gk);
    ui_form_t gt = ui_form_group_begin(&f, 1, tr("TAAL", "LANGUAGE"));
    static const char * const lang_names[2] = { "English", "Nederlands" };
    ui_form_choice(&gt, 1, "Taal / Language", lang_names, 2, settings.language == LANG_EN ? 0 : 1, on_language_mode, NULL);
    ui_form_group_end(&gt);
    ui_form_cols(&f, 1);
    ui_form_t gc = ui_form_group_begin(&f, 1, tr("KLEUR TEMPERATUUR", "TEMPERATURE COLOUR"));
    temp_color_row(&gc, &s_temp_rows[0], &settings.temp_color, tr("Thermostaat", "Thermostat"));
    temp_color_row(&gc, &s_temp_rows[1], &settings.wx_temp_color, tr("Weer nu", "Weather now"));
    ui_form_group_end(&gc);
    ui_form_end(&f);
}

static void disp_page_dim(lv_obj_t * pg, int W) {
    for (int i = 0; i < ACT_N; i++) { snprintf(act_txt[i], sizeof act_txt[i], "%d %%", (i + 1) * 10); act_p[i] = act_txt[i]; }
    for (int i = 0; i < DIM_N; i++) { snprintf(dim_txt[i], sizeof dim_txt[i], "%d %%", (i + 1) * 5); dim_p[i] = dim_txt[i]; }
    ui_form_t f = ui_form_begin(pg, 0, 0, W);
    ui_form_cols(&f, 2);
    ui_form_t g1 = ui_form_group_begin(&f, 1, tr("DIMMEN", "DIMMING"));
    d_sw_idle = ui_form_toggle(&g1, 1, tr("Automatisch dimmen bij inactiviteit", "Auto-dim when idle"),
                               settings.auto_dim_enabled, on_d_auto_dim, NULL, 0);
    d_ch_idle = ui_form_choice(&g1, 1, tr("Wachttijd inactief", "Idle timeout"), IDLE_N, 6,
                               idx_of(IDLE_S, 6, settings.auto_dim_seconds), on_d_idle, NULL);
    ui_form_group_end(&g1);
    ui_form_t g2 = ui_form_group_begin(&f, 1, tr("TERUG NAAR START", "BACK TO HOME"));
    d_sw_home = ui_form_toggle(&g2, 1, tr("Terug naar start bij inactiviteit", "Return to home when idle"),
                               settings.auto_home_enabled, on_d_auto_home, NULL, 0);
    d_ch_home = ui_form_choice(&g2, 1, tr("Wachttijd terug naar start", "Return-home timeout"), HOME_N, 6,
                               idx_of(HOME_S, 6, settings.auto_home_seconds), on_d_home, NULL);
    ui_form_group_end(&g2);
    ui_form_cols(&f, 1);
    ui_form_t g3 = ui_form_group_begin(&f, 1, tr("HELDERHEID", "BRIGHTNESS"));
    ui_form_cols(&g3, 2);
    d_st_act = ui_form_stops(&g3, 1, tr("Helderheid actief", "Active brightness"), act_p, ACT_N,
                             clampi((settings.active_brightness + 50) / 100 - 1, 0, ACT_N - 1), on_d_act, NULL);
#ifndef TOON1
    d_sw_auto = ui_form_toggle_sub(&g3, 1, tr("Volg omgevingslicht (alleen Toon 2)", "Follow ambient light (Toon 2 only)"),
                                   tr("Het actieve scherm past zich aan het licht aan.", "The active screen adapts to the light."),
                                   settings.auto_brightness, on_d_auto_brightness, NULL);
#else
    d_sw_auto = ui_form_toggle_sub(&g3, 1, tr("Volg omgevingslicht (alleen Toon 2)", "Follow ambient light (Toon 2 only)"),
                                   tr("Het actieve scherm past zich aan het licht aan.", "The active screen adapts to the light."),
                                   0, NULL, NULL);
    ui_form_enable(lv_obj_get_parent(d_sw_auto), 0);          /* no light sensor on a Toon 1 */
#endif
    d_st_dim = ui_form_stops(&g3, 1, tr("Helderheid gedimd", "Dim brightness"), dim_p, DIM_N,
                             clampi((settings.dim_brightness + 25) / 50 - 1, 0, DIM_N - 1), on_d_dim, NULL);
    ui_form_group_end(&g3);
    ui_form_end(&f);
}

/* The photo behind the dim screen: the choice opens a window of its own (settings_wallpaper.c). */
static lv_obj_t * d_wall, * d_wall_light, * d_wall_eve;
static void wall_show(void) {
    if (!d_wall) return;
    ui_form_card_pick_set(d_wall, settings_wallpaper_name(WALL_DAY), "", NULL);
    ui_form_card_pick_set(d_wall_eve, settings_wallpaper_name(WALL_EVE), "", NULL);
    ui_form_enable(lv_obj_get_parent(d_wall_light), wallpaper_any(WALL_DAY) || (settings.dim_wall_eve_on && wallpaper_any(WALL_EVE)));
    ui_form_enable(d_wall_eve, settings.dim_wall_eve_on);
}
static void on_wall_open(lv_event_t * e) { open_wallpaper_modal((int)(intptr_t)lv_event_get_user_data(e), wall_show); }
static void on_wall_eve(lv_event_t * e) {
    settings.dim_wall_eve_on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    wall_show();
}
static void on_wall_light(lv_event_t * e) {
    int i = ui_form_modes_get(lv_event_get_target(e));
    if (i >= 0 && i <= 2) { settings.dim_wall_light = i; settings_save(); }
}
static void on_wall_gone(lv_event_t * e) { if (lv_event_get_target(e) == d_wall) d_wall = d_wall_light = d_wall_eve = NULL; }

static void disp_page_dimscreen(lv_obj_t * pg, int W) {
    ui_form_t f = ui_form_begin(pg, 0, 0, W);
    ui_form_cols(&f, 2);
    ui_form_t g1 = ui_form_group_begin(&f, 1, tr("DIMSCHERM", "DIM SCREEN"));
    ui_form_toggle(&g1, 1, tr("Altijd uit", "Always off"), settings.dim_home_black, on_dim_home_black_change, NULL, 0);
    ui_form_toggle(&g1, 1, tr("Uit bij Slapen en Weg", "Off on Sleep and Away"), settings.dim_sleep_away_black,
                   on_dim_sleep_away_black_change, NULL, 0);
    ui_form_toggle(&g1, 1, tr("Envelop bij nieuwe berichten", "Envelope for new messages"), settings.dim_inbox_icon,
                   on_dim_inbox_icon_change, NULL, 0);
    ui_form_group_end(&g1);
    ui_form_t g2 = ui_form_group_begin(&f, 1, tr("KLOK EN TEMPERATUUR", "CLOCK AND TEMPERATURE"));
    ui_form_toggle(&g2, 1, tr("Dunne letters", "Thin font"), settings.dim_thin_font, on_dim_thin_font_change, NULL, 0);
    ui_form_toggle(&g2, 1, tr("Getallen in het midden", "Numbers centred"), settings.dim_center_width, on_dim_center_change, NULL, 0);
    ui_form_toggle(&g2, 1, tr("Nachttemperatuur in voorspelling", "Night temperature in forecast"), settings.dim_fc_min,
                   on_dim_fc_min_change, NULL, 0);
    ui_form_group_end(&g2);
    ui_form_cols(&f, 1);
    ui_form_t g3 = ui_form_group_begin(&f, 1, tr("ACHTERGROND", "BACKGROUND"));
    ui_form_cols(&g3, 2);
    static const char * ln[3];
    ln[0] = tr("Donker", "Dark"); ln[1] = tr("Normaal", "Normal"); ln[2] = tr("Licht", "Light");
    d_wall = ui_form_card_pick(&g3, 1, tr("Foto achter het dimscherm", "Photo behind the dim screen"), "", "", NULL,
                               tr("Wijzigen", "Change"), on_wall_open, (void *)(intptr_t)WALL_DAY);
    lv_obj_add_event_cb(d_wall, on_wall_gone, LV_EVENT_DELETE, NULL);
    d_wall_light = ui_form_choice(&g3, 1, tr("Helderheid van de foto", "Brightness of the photo"), ln, 3, settings.dim_wall_light, on_wall_light, NULL);
    d_wall_eve = ui_form_card_pick(&g3, 1, tr("Foto na zonsondergang", "Photo after sunset"), "", "", NULL,
                                   tr("Wijzigen", "Change"), on_wall_open, (void *)(intptr_t)WALL_EVE);
    ui_form_toggle(&g3, 1, tr("Andere foto na zonsondergang", "Another photo after sunset"), settings.dim_wall_eve_on, on_wall_eve, NULL, 0);
    wall_show();
    ui_form_group_end(&g3);
    ui_form_end(&f);
}

static void disp_page_usage(lv_obj_t * pg, int W) {
    ui_form_t f = ui_form_begin(pg, 0, 0, W);
    ui_form_cols(&f, 2);
    ui_form_t g1 = ui_form_group_begin(&f, 1, tr("VERBRUIKSBALKEN", "USAGE BARS"));
    d_sw_bars = ui_form_toggle(&g1, 1, tr("Verbruiksbalken op dimscherm", "Usage bars on dim screen"),
                               settings.show_dim_bars, on_d_bars, NULL, 0);
    d_sw_vert = ui_form_toggle(&g1, 1, tr("Balken verticaal (klassieke Toon-stijl)", "Bars vertical (classic Toon style)"),
                               settings.dim_bars_vertical, on_dim_bars_vertical_change, NULL, 0);
    d_sw_avg = ui_form_toggle(&g1, 1, tr("Streepje voor het gemiddelde", "Line for the average"),
                              settings.dim_avg_mark, on_dim_avg_mark_change, NULL, 0);
    ui_form_note(&g1, tr("Een wit streepje op de balken van vandaag: wat je per dag gemiddeld verbruikte in de laatste twee weken.",
                         "A white line on the bars of today: what you used per day on average in the last two weeks."));
    ui_form_group_end(&g1);
    ui_form_t g2 = ui_form_group_begin(&f, 1, tr("ENERGIE-TEGEL", "ENERGY TILE"));
    ui_form_toggle(&g2, 1, tr("Uurbalken in de Energie-tegel", "Hour bars in the Energy tile"),
                   settings.energy_tile_bars, on_energy_tile_bars_change, NULL, 0);
    d_sw_tot = ui_form_toggle(&g2, 1, tr("Totaal vandaag: huis en zon", "Today's total: home and sun"),
                   settings.energy_tile_totals, on_energy_tile_totals_change, NULL, 0);
    ui_form_note(&g2, tr("Met zonnepanelen: wat het huis vandaag verbruikte en wat de zon opleverde. Alleen op een tegel die hoog genoeg is.",
                         "With solar panels: what the house used today and what the sun made. Only on a tile that is high enough."));
    ui_form_toggle(&g2, 1, tr("Aan/uit-sprongen in het verbruik", "On/off jumps in the usage"),
                   settings.energy_nilm_label, on_energy_nilm_change, NULL, 0);
    ui_form_note(&g2, tr("De Energie-tegel laat even zien hoeveel het verbruik springt: ~120 W AAN of UIT.",
                         "The Energy tile briefly shows how much the usage jumps: ~120 W ON or OFF."));
    ui_form_group_end(&g2);
    ui_form_end(&f);
}

/* Schalen: what a full bar means (the connection, stroom nu, the day totals). A tab of its own: four rows of
 * buttons do not fit under the switches of Verbruik. */
static void disp_page_scales(lv_obj_t * pg, int W) {
    ui_form_t f = ui_form_begin(pg, 0, 0, W);
    ui_form_cols(&f, 1);
    ui_form_t g3 = ui_form_group_begin(&f, 1, tr("SCHALEN", "SCALES"));
    /* nothing chosen yet (elec_max_w 0) counts as 1x35 A for the bars, but no button is lit */
    d_ch_elec = ui_form_choice(&g3, 1, tr("Elektra aansluiting", "Electricity connection"),
                               ELEC_NAMES, ELEC_N, idx_of(ELEC_W, ELEC_N, settings.elec_max_w), on_d_elec, NULL);
    {   /* what a full bar means now: grey text at the right end of the label row, inside the choice's box */
        char note0[120]; elec_note_text(note0, sizeof note0);
        d_elec_note = lv_label_create(lv_obj_get_parent(d_ch_elec));
        lv_obj_set_style_text_color(d_elec_note, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(d_elec_note, SF(14), 0);
        lv_label_set_text(d_elec_note, note0);
        lv_obj_align(d_elec_note, LV_ALIGN_TOP_RIGHT, 0, SY(2));
    }
    {   /* the full "stroom nu" bar: Aansluiting (the connection above) or a lower value, so ordinary use shows */
        static const char * names[6];
        for (int i = 0; i < 6; i++) names[i] = tr(PWR_N_NL[i], PWR_N_EN[i]);
        d_ch_pwr = ui_form_choice(&g3, 1, tr("Volle balk stroom nu", "Full bar power now"), names, 6,
                                  idx_of(PWR_K, 6, settings.dim_power_full_w >= 1000 ? settings.dim_power_full_w : 0), on_d_pwr, NULL);
    }
    d_ch_scale = ui_form_choice(&g3, 1, tr("Volle balk stroom dagtotaal", "Full bar electricity day total"), SCALE_N, 8,
                                idx_of(SCALE_K, 8, settings.dim_elec_max_kwh > 0 ? settings.dim_elec_max_kwh : 15), on_d_scale, NULL);
    /* a stored value that is not a button (hand-edited cfg) lights none until one is tapped */
    d_ch_gas = ui_form_choice(&g3, 1, tr("Volle balk gas dagtotaal", "Full bar gas day total"), GAS_N, 8,
                              idx_of(GAS_K, 8, settings.dim_gas_max_m3), on_d_gas, NULL);
    ui_form_group_end(&g3);
    ui_form_end(&f);
}

void open_display_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;                    /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open(tr("Scherm", "Display"), 560);
    const int W = modal_form_w();
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    static const char * names[5];
    names[0] = tr("Uiterlijk", "Appearance"); names[1] = tr("Dimmen", "Dimming");
    names[2] = tr("Dimscherm", "Dim screen");  names[3] = tr("Verbruik", "Usage"); names[4] = tr("Schalen", "Scales");
    d_sw_idle = d_ch_idle = d_sw_home = d_ch_home = d_st_act = d_st_dim = d_sw_auto = NULL;
    d_sw_bars = d_sw_vert = d_sw_avg = d_ch_scale = d_ch_gas = d_ch_pwr = d_ch_elec = d_elec_note = d_sw_tot = NULL;
    ui_tabs_create(&g_disp_tabs, p, 4, 70, W, DESIGN_VER - 70 - UI_TABS_OVER - 16, names, 5);   /* + the window's bottom room: no scrolling */
    disp_page_look(g_disp_tabs.page[0], W);
    disp_page_dim(g_disp_tabs.page[1], W);
    disp_page_dimscreen(g_disp_tabs.page[2], W);
    disp_page_usage(g_disp_tabs.page[3], W);
    disp_page_scales(g_disp_tabs.page[4], W);
    disp_refresh();
    if (g_disp_rebuild_tab_next > 0) { ui_tabs_select(&g_disp_tabs, g_disp_rebuild_tab_next); g_disp_rebuild_tab_next = 0; }
}


/* Radar mode: three buttons; the event's user data is the setting it changes. The radar views read the setting
 * every second, so no rebuild is needed. 0 = still, 1 = animated, 2 = animated when rain is expected. */
static void on_radar_mode(lv_event_t * e) {
    int * mode = lv_event_get_user_data(e);
    *mode = ui_form_modes_get(lv_event_get_target(e));
    settings_save();
}

/* ---- the place picker: type a name, tap the place in the list ----
 * "Zoeken" in the Plaats tab opens it with the typed name. The search (HTTP, up to 15 s) runs on a worker thread; the
 * list is filled on the UI thread when it is done, if the picker is still open. A tap on a place fills the city, the
 * Buienradar id and the coordinates in the Plaats tab and closes the picker; "Toepassen" then stores them without
 * looking the name up again (g_wx_picked), so a place in Belgium or a village with a common name stays what was chosen. */
#define PS_MAX 6
static weather_place_t g_ps_res[PS_MAX];
static int g_ps_n = 0, g_ps_busy = 0;
static volatile int g_ps_done = 0;
static char g_ps_query[64];
static lv_obj_t * ps_ta = NULL, * ps_list = NULL, * ps_msg = NULL;

static void ps_delete(lv_event_t * e) { (void)e; ps_ta = ps_list = ps_msg = NULL; }
static void on_ps_pick(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= g_ps_n) return;
    const weather_place_t * p = &g_ps_res[i];
    char b[24];
    if (ta_wx_city) lv_textarea_set_text(ta_wx_city, p->name);
    snprintf(b, sizeof b, "%d", p->id);
    if (ta_wx_id) lv_textarea_set_text(ta_wx_id, b);
    snprintf(b, sizeof b, "%.4f", p->lat);
    if (ta_wx_lat) lv_textarea_set_text(ta_wx_lat, b);
    snprintf(b, sizeof b, "%.4f", p->lon);
    if (ta_wx_lon) lv_textarea_set_text(ta_wx_lon, b);
    g_wx_picked = 1;
    g_wx_picked_id = p->id;
    modal_close(NULL);                   /* the picker; the weather window stays */
}
static void ps_show(void) {
    if (!ps_list) return;
    lv_obj_clean(ps_list);
    for (int i = 0; i < g_ps_n; i++) {
        lv_obj_t * b = lv_btn_create(ps_list);
        lv_obj_set_size(b, lv_pct(100), SY(44));
        lv_obj_set_style_bg_color(b, lv_color_hex(THEME_ROW_BG), 0);
        lv_obj_set_style_radius(b, 8, 0);
        lv_obj_add_event_cb(b, on_ps_pick, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t * l = lv_label_create(b);
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(l, SF(16), 0);
        lv_label_set_text(l, g_ps_res[i].name);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, SX(4), 0);
        lv_obj_t * c = lv_label_create(b);
        lv_obj_set_style_text_color(c, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(c, SF(14), 0);
        lv_label_set_text(c, g_ps_res[i].cc);
        lv_obj_align(c, LV_ALIGN_RIGHT_MID, SX(-4), 0);
    }
    if (ps_msg) lv_label_set_text(ps_msg, g_ps_n ? tr("Tik op je plaats.", "Tap your place.")
                                                 : tr("Geen plaats gevonden. Controleer de spelling.", "No place found. Check the spelling."));
}
static void * ps_thread(void * arg) {
    (void)arg;
    g_ps_n = weather_search(g_ps_query, g_ps_res, PS_MAX);
    __atomic_store_n(&g_ps_done, 1, __ATOMIC_RELEASE);
    return NULL;
}
static void ps_poll_cb(lv_timer_t * t) {
    if (!__atomic_load_n(&g_ps_done, __ATOMIC_ACQUIRE)) return;
    lv_timer_del(t);
    g_ps_done = 0; g_ps_busy = 0;
    ps_show();
}
static void ps_search(void) {
    if (g_ps_busy || !ps_ta) return;
    snprintf(g_ps_query, sizeof g_ps_query, "%s", lv_textarea_get_text(ps_ta));
    if (!g_ps_query[0]) return;
    g_ps_busy = 1; g_ps_n = 0;
    if (ps_list) lv_obj_clean(ps_list);
    if (ps_msg) lv_label_set_text(ps_msg, tr("Bezig met zoeken...", "Searching..."));
    pthread_t t;
#ifdef SIM
    if (0) {                             /* the sim has no network: the fake answer comes at once */
#else
    if (pthread_create(&t, NULL, ps_thread, NULL) == 0) {
#endif
        pthread_detach(t);
        lv_timer_create(ps_poll_cb, 200, NULL);
    } else {
        ps_thread(NULL);                 /* no thread could be started: search inline */
        g_ps_done = 0; g_ps_busy = 0;
        ps_show();
    }
}
static void on_ps_search(lv_event_t * e) { (void)e; ps_search(); }
static void on_ps_ready(lv_event_t * e) { (void)e; ps_search(); }          /* the keyboard's OK key */

void open_weather_picker(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Plaats zoeken", "Find your place"), 480);
    lv_obj_add_event_cb(p, ps_delete, LV_EVENT_DELETE, NULL);
    ui_form_t f = ui_form_begin(p, 4, 70, modal_form_w());
    lv_obj_t * btn = NULL;
    ps_ta = ui_form_field_btn(&f, 1, tr("Naam van de plaats", "Name of the place"), tr("Zoeken", "Search"), on_ps_search, NULL, &btn);
    lv_textarea_set_one_line(ps_ta, true);
    lv_textarea_set_text(ps_ta, ta_wx_city ? lv_textarea_get_text(ta_wx_city) : "");
    lv_obj_add_event_cb(ps_ta, on_ps_ready, LV_EVENT_READY, NULL);
    ps_msg = ui_form_note(&f, "");
    int x, w;
    lv_obj_t * par = ui_form_custom(&f, 1, 6 * 48, &x, &w);
    ps_list = lv_obj_create(par);
    lv_obj_remove_style_all(ps_list);
    lv_obj_set_size(ps_list, SX(w), SY(6 * 48 - 4));
    lv_obj_align(ps_list, LV_ALIGN_TOP_LEFT, SX(x), SY(f.y));
    lv_obj_set_flex_flow(ps_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(ps_list, SY(4), 0);
    lv_obj_set_scroll_dir(ps_list, LV_DIR_VER);
    ui_form_end(&f);
    g_ps_n = 0;
    if (ps_ta && lv_textarea_get_text(ps_ta)[0]) ps_search();     /* the typed name is searched at once */
}

static ui_tabs_t g_wxw_tabs;

static void on_wx_search_btn(lv_event_t * e) { open_weather_picker(e); }
#ifdef SIM
void settings_weather_sim_tab(int i) { ui_tabs_select(&g_wxw_tabs, i); }
#endif

static void wx_page_show(lv_obj_t * pg, int W) {
    static const char * const radar_names[3] = { "Stil", "Beweegt", "Bij regen" };
    static const char * const radar_names_en[3] = { "Still", "Moving", "In rain" };
    const char * const * rn = settings.language == LANG_EN ? radar_names_en : radar_names;
    ui_form_t f = ui_form_begin(pg, 0, 0, W);
    ui_form_cols(&f, 2);
    ui_form_t g1 = ui_form_group_begin(&f, 1, tr("DIMSCHERM", "DIM SCREEN"));
    sw_dim_wx = ui_form_toggle(&g1, 1, tr("Weer tonen", "Show weather"), settings.show_dim_weather, on_dim_wx_change, NULL, 0);
    sw_dim_place = ui_form_toggle(&g1, 1, tr("Plaats tonen", "Show place"), settings.show_dim_place, on_dim_place_change, NULL, 0);
    sw_forecast_mode = ui_form_toggle(&g1, 1, tr("5-daagse verwachting", "5-day forecast"), settings.forecast_mode == FORECAST_DAILY,
                                      on_forecast_mode_change, NULL, 0);
    sw_weather_feel = ui_form_toggle(&g1, 1, tr("Gevoelstemperatuur", "Feel temperature"), settings.weather_use_feel, on_weather_feel_change, NULL, 0);
    ui_form_group_end(&g1);
    ui_form_t g2 = ui_form_group_begin(&f, 1, tr("RADAR", "RADAR"));
    int mt = settings.radar_tile_mode, md = settings.radar_dim_mode;
    ui_form_choice(&g2, 1, tr("Radar op het hoofdscherm", "Radar on the home screen"), rn, 3, mt >= 0 && mt <= 2 ? mt : 0,
                   on_radar_mode, &settings.radar_tile_mode);
    ui_form_choice(&g2, 1, tr("Radar op het dimscherm", "Radar on the dim screen"), rn, 3, md >= 0 && md <= 2 ? md : 0,
                   on_radar_mode, &settings.radar_dim_mode);
    ui_form_group_end(&g2);
    ui_form_end(&f);
}

static void wx_page_place(lv_obj_t * pg, int W) {
    ui_form_t f = ui_form_begin(pg, 0, 0, W);
    ui_form_t g1 = ui_form_group_begin(&f, 1, tr("ZOEK JE PLAATS", "FIND YOUR PLACE"));
    ta_wx_city = ui_form_field_btn(&g1, 1, tr("Plaats", "Place"), tr("Zoeken", "Search"), on_wx_search_btn, NULL, NULL);
    lv_textarea_set_one_line(ta_wx_city, true);
    lv_textarea_set_text(ta_wx_city, settings.weather_location);
    ui_form_note(&g1, tr("Zoeken vult het Buienradar-id, de breedtegraad en de lengtegraad in.", "Searching fills in the Buienradar id, latitude and longitude."));
    ui_form_group_end(&g1);
    ui_form_t g2 = ui_form_group_begin(&f, 1, tr("GEGEVENS VAN DE PLAATS", "DATA OF THE PLACE"));
    ui_form_cols(&g2, 3);
    ta_wx_id = ui_form_field(&g2, 1, tr("Buienradar-id", "Buienradar id"), 0);
    lv_textarea_set_accepted_chars(ta_wx_id, "0123456789");
    { char b[16]; snprintf(b, sizeof b, "%d", settings.weather_location_id); lv_textarea_set_text(ta_wx_id, b); }
    ta_wx_lat = ui_form_field(&g2, 1, tr("Breedtegraad", "Latitude"), 0);
    lv_textarea_set_accepted_chars(ta_wx_lat, "0123456789.-");
    lv_textarea_set_text(ta_wx_lat, settings.weather_lat);
    ta_wx_lon = ui_form_field(&g2, 1, tr("Lengtegraad", "Longitude"), 0);
    lv_textarea_set_accepted_chars(ta_wx_lon, "0123456789.-");
    lv_textarea_set_text(ta_wx_lon, settings.weather_lon);
    ui_form_group_end(&g2);
    ui_form_cols(&f, 1);
    ui_form_btn_t bt[1] = { { tr("Toepassen", "Apply"), 200, on_weather_apply, NULL, 0 } };
    ui_form_buttons(&f, bt, 1, NULL);
    lbl_wx_status = ui_form_note(&f, "");
    lv_obj_add_event_cb(lbl_wx_status, on_wx_status_delete, LV_EVENT_DELETE, NULL);
    if (g_wx_busy) lv_label_set_text(lbl_wx_status, tr("Bezig met opzoeken...", "Looking up..."));
    ui_form_end(&f);
}

void open_weather_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;                                       /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open(tr("Weer", "Weather"), 480);
    const int W = modal_form_w();
    static const char * names[2];
    names[0] = tr("Tonen", "Show"); names[1] = tr("Plaats", "Place");
    g_wx_picked = 0;
    ui_tabs_create(&g_wxw_tabs, p, 4, 70, W, DESIGN_VER - 70 - UI_TABS_OVER - 16, names, 2);   /* + the window's bottom room: no scrolling (as Scherm) */
    wx_page_show(g_wxw_tabs.page[0], W);
    wx_page_place(g_wxw_tabs.page[1], W);
}

#ifdef SIM
/* The sim test (sim.c, `formstest`) reaches the controls of the Display window. */
lv_obj_t * settings_display_sim_obj(int which) {
    switch (which) {
    case 0: return d_sw_idle;  case 1: return d_ch_idle;  case 2: return d_sw_home;  case 3: return d_ch_home;
    case 4: return d_st_act;   case 5: return d_st_dim;   case 6: return d_sw_auto;  case 7: return d_sw_bars;
    case 8: return d_sw_vert;  case 9: return d_ch_scale;  case 10: return d_ch_elec;  case 11: return d_elec_note;
    case 12: return d_ch_gas;
    case 13: return d_ch_pwr;
    case 14: return d_sw_tot;
    case 15: return d_sw_avg;
    }
    return NULL;
}
lv_obj_t * settings_display_sim_wall(int which) { return which == 2 ? d_wall_eve : which ? d_wall_light : d_wall; }
void settings_wallpaper_sim_shown(void) { wall_show(); }
void settings_display_sim_tab(int i) { ui_tabs_select(&g_disp_tabs, i); }
void settings_display_sim_click(int which) {                 /* a tap on a switch */
    lv_obj_t * o = settings_display_sim_obj(which);
    if (!o || (lv_obj_has_state(o, LV_STATE_DISABLED) || ui_form_is_off(o))) return;
    if (lv_obj_has_state(o, LV_STATE_CHECKED)) lv_obj_clear_state(o, LV_STATE_CHECKED);
    else lv_obj_add_state(o, LV_STATE_CHECKED);
    lv_event_send(o, LV_EVENT_VALUE_CHANGED, NULL);
}
void settings_display_sim_choice(int which, int i) {         /* a tap on button i of a choice */
    lv_obj_t * o = settings_display_sim_obj(which);
    lv_obj_t * b = o ? lv_obj_get_child(o, i) : NULL;
    if (b && !ui_form_is_off(b)) lv_event_send(b, LV_EVENT_CLICKED, NULL);
}
void settings_display_sim_stops(int which, int idx) {        /* drag a stops slider to stop idx */
    lv_obj_t * o = settings_display_sim_obj(which);
    if (!o || (lv_obj_has_state(o, LV_STATE_DISABLED) || ui_form_is_off(o))) return;
    lv_slider_set_value(o, idx, LV_ANIM_OFF);
    lv_event_send(o, LV_EVENT_VALUE_CHANGED, NULL);
}
void settings_display_sim_style(int stock) { ui_style_apply_settings(stock); }
#endif
