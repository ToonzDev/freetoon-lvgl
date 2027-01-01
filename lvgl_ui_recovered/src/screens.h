#ifndef TOON_SCREENS_H
#define TOON_SCREENS_H

#include "lvgl/lvgl.h"
#include "wxblock.h"

/* Each screen builds its widgets onto its own root lv_obj
   (created via lv_obj_create(NULL)). Use ui_push to navigate
   forward and ui_pop to go back. */

void ui_push(lv_obj_t * scr);
void ui_pop(void);
void ui_go_home(void);               /* pop every screen above the home screen */
int  ui_stack_has(lv_obj_t * scr);   /* scr is on the navigation stack (on show or covered) */
/* Push a screen that is built fresh on every open. The stack deletes it
 * (async) once it leaves the stack — back button, auto-home, anything — so
 * the screen must free its timers/data in an LV_EVENT_DELETE handler and
 * must not cache its root in a static it reuses later. */
void ui_push_owned(lv_obj_t * scr);
int  ui_is_dimmed(void);
/* Apply settings.home_theme live (swap dark<->stock home, no restart). */
void ui_apply_home_theme(void);
void ui_refresh_home(void);
void ui_refresh_theme(void);
void ui_request_restart(void);   /* clean _exit(0) restart; drops the launcher crash-guard marker */
void ui_request_reboot(void);    /* full device reboot (sync + /sbin/reboot) */


/* Per-screen builders. Each returns a freshly created screen object. */
lv_obj_t * screen_home_create(void);
void screen_home_destroy(void);
lv_obj_t * screen_home_stock_create(void);   /* light tile-carousel "stock theme" home */
void       screen_home_stock_destroy(void);  /* free it again (ui_apply_home_theme) */
/* Auto-home: drop the home screen's swipe page back to page 1 (the main page)
 * when idle. No-op if already there. */
void screen_home_reset_to_main(void);
void screen_home_force_page(int n);   /* sim/testing: jump to a home page (page 2 is gesture-only) */
int  screen_home_page(void);          /* sim/testing: the home page on show (0 = the start page) */
void screen_home_set_ticker_speed(int spd);
void screen_home_open_news(void);
lv_obj_t * screen_thermostat_create(void);
lv_obj_t * screen_dim_create(void);
lv_obj_t * screen_dim_grid_create(void);   /* the dim screen proper; screen_dim_create() opens it */
/* Radiator+flame glyph on the dim screens: hidden when the burner is off, else
 * red in 8 steps with the OpenTherm modulation (on/off boilers: full red). */
void dim_flame_apply(lv_obj_t * img);
/* Dim screens: font for the big clock + indoor/outdoor temperature — Bold, or
 * thin Regular (same size) when settings.dim_thin_font is set. */
const lv_font_t * dim_big_font(void);
/* The small unit font that goes with dim_big_font (thermostat screen "°C"),
 * and the y offset that puts the top of a small unit font level with the top
 * of the big digits (home thermostat tile). */
const lv_font_t * dim_unit_font(void);
lv_coord_t dim_unit_dy(const lv_font_t * big, const lv_font_t * unit);
/* The dim screens centre what is drawn, not the glyph cells: a digit's cell
 * has empty space beside the ink, more on one side than the other.
 * dim_txt_ink gives the text's width and the left and right edges of its ink;
 * dim_ink_center_dx the x shift that puts the ink of a centre-aligned label on
 * the centre line; dim_temp_center_dx the same for a room temperature label
 * ("21.4°": the "°" hangs outside the centring); dim_clock_colon_dx the shift
 * of the clock's colon that centres the ink of "HH:MM" (0 with the setting
 * settings.dim_center_width off: the colon stays on the centre line). */
lv_coord_t dim_txt_ink(const char * t, const lv_font_t * f, lv_coord_t * l, lv_coord_t * r);
lv_coord_t dim_ink_center_dx(const char * t, const lv_font_t * f);
lv_coord_t dim_temp_center_dx(lv_obj_t * lbl);
/* x shift that puts the '.' of a centre-aligned label on the centre line
 * ("Klok en temperatuur in het midden" off: no sideways shift when a digit
 * changes); 0 when there is no '.'. */
lv_coord_t dim_dot_center_dx(lv_obj_t * lbl);
lv_coord_t dim_clock_colon_dx(lv_obj_t * h, lv_obj_t * m);
/* Dim screens: outside temperature in the big room-temp font. Picks the
 * longer of "8.4°" / "8°" that fits max_w with the label's font ("8°" when
 * neither fits). */
void dim_set_outside_temp(lv_obj_t * lbl, float t, lv_coord_t max_w);
/* Dim screens, forecast strip (#49): one column per day = weather icon (in a
 * lighter tint) with the weekday and the day's maximum temperature next to
 * it, in a larger font. build: column i of width col_w and height h at x,y in
 * parent. paint: fill column i from weather_state.days[i] (hidden if none). */
wxb_t * dim_fc_build(lv_obj_t * parent, int x, int y, int col_w, int h);
/* Paint the whole strip (columns 0..n-1). With "Ook nachttemperatuur" one
 * choice for all days: "max°/min°" when every day fits, else the day
 * temperature only (#76). */
void dim_fc_paint_strip(wxb_t ** blk, int n);
lv_obj_t * screen_black_create(void);      /* pure black standby screen when Slapen or Weg */
lv_obj_t * screen_settings_create(void);
lv_obj_t * screen_schedule_create(void);
lv_obj_t * screen_stats_create(void);
void screen_stats_open_night(void);      /* Statistieken > Elektriciteit > Sluipverbruik (a tap on its message) */
lv_obj_t * screen_prices_create(void);   /* dynamic contract: hourly energy prices (#44) */
lv_obj_t * screen_forecast_create(void);
void screen_weather_hourly_show(int day_idx);
/* 14-day forecast chart (screen_weather14.c), "14 dagen" on the weather screen */
lv_obj_t * screen_weather14_create(void);
void screen_weather14_show(void);

/* Inbox modal popup — opened from the envelope button on home. */
void screen_inbox_show(void);
/* Agenda modal — upcoming calendar events (HA + iCal). */
void screen_calendar_show(void);
void screen_calendar_close(void);
/* Waste calendar modal (CR3). */
void screen_waste_show(void);
void screen_waste_close(void);
void screen_home_dismiss_modals(void);
void screen_settings_close_modals(void);
/* Home-tile layout editor ("Indeling"). */
void screen_layout_editor_show(void);
void screen_layout_editor_close(void);           /* close without saving (as Annuleren) */
void screen_layout_editor_show_page(int page);   /* 0..2: open on that home page */
lv_obj_t * screen_layout_editor_create(void);
/* Dim-screen block layout editor ("Dim indeling"). */
/* The home and the dim layout editor are one editing session: switching between them (the tabs at
 * the bottom) keeps the edits of both; only the X (or Opslaan) ends the session. */
void screen_layout_editor_switch(int page);       /* from the dim editor: open on home page `page`, keep edits */
int  screen_layout_editor_changed(void);          /* the working copy differs from the saved layout */
void screen_layout_editor_commit(void);           /* write the working copy (no restart) */
void screen_layout_editor_discard(void);          /* drop the working copy */
void screen_dim_layout_editor_switch(void);       /* from the home editor: open the dim editor, keep edits */
int  screen_dim_layout_editor_changed(void);
void screen_dim_layout_editor_commit(void);
void screen_dim_layout_editor_discard(void);
void screen_dim_layout_editor_show(void);
void screen_dim_layout_editor_show_slot(int slot);      /* in Inhoud, with the Integratie block of this slot selected */
int  screen_layout_editor_restarts(void);               /* saving needs a restart of the app: more than the content of tiles changed */
int  screen_dim_layout_editor_restarts(void);
int  screen_layout_editor_can_save(void);               /* Opslaan has something to do */
/* Opslaan of either editor: saves both, closes, and restarts the app only when that is needed. */
void screen_layout_editor_save_all(lv_obj_t * modal);
void screen_layout_editor_close_unchanged(void);        /* the screen dims or goes back to home: an editor without changes closes */
#ifdef SIM
/* test hooks of the two layout editors (sim.c, `layouttest`) */
int  screen_layout_editor_sim_geo(int * x0, int * y0, int * cw, int * ch);
lv_obj_t * screen_layout_editor_sim_obj(int which);
void screen_layout_editor_sim_copy(void);
void screen_layout_editor_sim_preset(int what, const char * name);   /* "Opgeslagen indelingen": 0 Bewerk, 1 Verwijderen, 2 Opslaan als nieuwe, 3 Standaard terugzetten, 4 only open the window for the name, 5 Gebruik */
lv_obj_t * screen_layout_editor_sim_popup_btn(int i);
void screen_layout_editor_sim_add(void);           /* sim: open the "+ Tegel" list */
void screen_layout_editor_sim_pick(int type);      /* sim: pick a type in it */
void screen_layout_editor_sim_change_type(void);   /* sim: "Type wijzigen" for the selected tile */
int  screen_layout_editor_sim_type(int i);         /* sim: the type of tile i (-1: none) */
const char * screen_layout_editor_sim_subtitle(void);
int  screen_layout_editor_sim_tile(int i, int * col, int * row, int * w, int * h);
int  screen_layout_editor_sim_count(void);
int  screen_layout_editor_sim_page(void);
int  screen_dim_layout_editor_sim_geo(int * x0, int * y0, int * cw, int * ch);
lv_obj_t * screen_dim_layout_editor_sim_obj(int which);
lv_obj_t * screen_dim_layout_editor_sim_popup_btn(int i);
void screen_dim_layout_editor_sim_add(void);       /* sim: open the "+ Tegel" list */
const char * screen_dim_layout_editor_sim_subtitle(void);
int  screen_dim_layout_editor_sim_block(int i, int * col, int * row, int * w, int * h);
#endif
void screen_dim_layout_editor_close(void);       /* close without saving (as Annuleren) */
lv_obj_t * screen_dim_layout_editor_create(void);
/* Boot picker layout (headless-sim render only; device path is bootpick_run). */
lv_obj_t * screen_bootpick_create(void);
lv_obj_t * screen_bootpick_chosen_create(void);
lv_obj_t * screen_crypto_picker_create(void);   /* Settings -> Crypto coin live-search */
lv_obj_t * screen_ha_picker_create(void);       /* Settings -> HA entity picker (domain-filtered list) */
void screen_ha_picker_open(const char * domain, lv_obj_t * target_ta);  /* sets domain+target, then ui_push */
void screen_ha_picker_open_add(const char * domain, int dev_type);      /* add-mode: pick -> ha_device_add */
void screen_ext_picker_open(int src, void (*cb)(int kind, const char * id, const char * name));   /* the same list, the pick goes to cb (kind TEXT_*) */
void screen_ext_picker_open_tile(int slot, int src);  /* Integratie tile: pick an HA entity (0) / Domoticz device (1) / Homey device (2) */
void screen_settings_open_wifiqr_modal(void);   /* WiFi QR tile settings (guest network) */
void open_cameras_tab(int k);   /* the window Camera's (settings_camera.c) on the tab of camera k */
lv_obj_t * screen_ha_devices_create(void);      /* Settings -> Devices manager (add/remove/pin) */
lv_obj_t * screen_crypto_create(void);           /* crypto tile-tap -> price-history graphs */
lv_obj_t * screen_forecast_create(void);
lv_obj_t * screen_stats_create(void);
lv_obj_t * screen_schedule_create(void);
lv_obj_t * screen_heater_advanced_create(void);
lv_obj_t * screen_boiler_create(void);          /* thermostat screen > Ketel...: the boiler's values */
lv_obj_t * screen_vacation_create(void);        /* thermostat screen > Vakantie...: away until a day and hour */
lv_obj_t * screen_vent_remote_create(void);
lv_obj_t * screen_vent_advanced_create(void);
lv_obj_t * screen_lights_create(void);
lv_obj_t * screen_devices_create(void);   /* Devices hub: all backends, by room (#53) */
int        devices_hub_available(void);   /* any device backend configured (home button) */
lv_obj_t * screen_marketplace_create(void);
void       settings_updates_refresh(void);   /* the updates that Settings shows may have changed (screen_settings.c) */
lv_obj_t * screen_zwave_create(void);
lv_obj_t * screen_wifi_create(void);
/* The Settings tile "WiFi" shows the link in one word (screen_wifi.c): ask for it every few seconds, then read it. The state is
 * UI_STATE_ON / WARN / BAD (ui_state.h) with a word and a caption; -1 = not known yet. */
void wifi_tile_refresh(void);
int  wifi_tile_summary(char * caption, size_t cn, char * word, size_t wn);
/* The network the WiFi status last named ("" = none) and its quality (0..100, -1 unknown); 0 while no status has come in.
 * It reads what wifi_tile_refresh() took in: call that, not wifi_poll(), so the WiFi tile and its reader share one answer. */
int  wifi_current_link(char * ssid, size_t sn, int * quality);
lv_obj_t * screen_ble_create(void);    /* Bluetooth-sensoren (blesens.h); ui_push_owned */
lv_obj_t * screen_meteradapters_create(void);   /* add / configure / remove meter adapters */
enum { MA_FLOW_ADD, MA_FLOW_METERS, MA_FLOW_REMOVE, MA_FLOW_RESET, MA_FLOW_LIST };   /* LIST: the page with all adapters, until its X */
/* That screen for one flow; when it ends (or its X) it goes back and calls done (may be NULL). Opened from a
 * Settings window (top layer), the caller hides the window first and shows it again in done. */
void screen_meteradapters_flow(int kind, const char * uuid, void (*done)(void));
lv_obj_t * screen_domoticz_create(void);
lv_obj_t * screen_hue_create(void);
lv_obj_t * screen_homey_create(void);     /* Homey devices: dim, sensors, setpoint (#28) */
/* The place button in a list of devices (Apparaten, Philips Hue): "+", or the number of the device's place on the
 * Apparaten tile. tl_btn_tap: a tap on it (on the tile / off it; a full tile or no tile: a message on `page`).
 * tl_btn_set: its look, `at` = the place or -1. tl_tile_shown: an Apparaten tile is in the layout (any page). */
int        tl_tile_shown(void);
void       tl_btn_tap(lv_obj_t * page, const char * ref);
void       tl_btn_set(lv_obj_t * btn, lv_obj_t * lbl, int at);
lv_obj_t * screen_tile_lights_create(void); /* Verlichting tile: choose its two switches */
lv_obj_t * screen_switch_schedule_create(void); /* Schakelschema: plugs / lights on and off at set times */
lv_obj_t * screen_efanlamp_create(void);  /* BLE ceiling fan+light control */
struct integration_meta_s;
lv_obj_t * screen_chart_24h_create(const struct integration_meta_s * meta);
static inline lv_obj_t * screen_templogger_create(void) {
    return screen_chart_24h_create(NULL);
}

/* The layout editor in Inhoud, with the tile (or the dim screen's block) of this slot selected: what a long press on
 * a tile and a tap on an empty one open. */
void screen_layout_editor_show_slot(int slot);

/* Open detail screen or app for an integration ID (or local: ID). Returns 1 if handled. */
int open_integration_by_id(const char * b);

/* Called once at boot. Loads home as root. */
void ui_init(void);

/* Idle/wake controller — call ui_mark_activity() on every touch
   (already wired in main via indev read_cb wrapper). The idle ticker
   pushes the dim screen and lowers the backlight when timeout elapses. */
void ui_mark_activity(void);
void ui_idle_tick(void);   /* call from main loop, cheap */
void ui_wake_now(void);    /* explicit wake from dim screen tap */
void ui_wake_then(void (*fn)(void));   /* wake, then fn() on the home screen (e.g. open the inbox) */
void ui_dim_now(void);     /* explicit transition to dim screen (e.g. gear long-press) */
void ui_theme_install(void); /* theme tweaks (Toon 1: no button shadows); ui_init calls it */
int  ui_is_dimmed(void);    /* returns 1 if dim screen is currently active */
void ui_dim_timers_update(void);   /* an animation started/ended: dim timer rates (ui_stack.c) */

#endif
