/* tile_smartplug.c - see tile_smartplug.h. Moved unchanged out of screen_home.c (#104, step 2). */
#include "tile_smartplug.h"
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
#include "tile_family.h"
#include "tile_vent.h"
#include "tile_waste.h"
#include "tile_climate.h"
#include "tile_wxnow.h"
#include "home_internal.h"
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

static lv_obj_t * tile;
static lv_obj_t * lbl_lt_sp_name = NULL;
static lv_obj_t * btn_lt_sp_toggle = NULL;
static lv_obj_t * lbl_lt_sp_toggle = NULL;
static lv_obj_t * lbl_lt_sp_power = NULL;

void sp_tile_update(void);

void sp_tile_tap(lv_event_t * e) {
    (void)e;
    ui_push_owned(screen_devices_create());   /* hub (#53); Z-Wave management via its chip */
}

static void on_lt_sp_toggle(lv_event_t * e) {
    if (e) lv_event_stop_bubbling(e);
    zwave_toggle_switch(0);
    sp_tile_update();
}

/* The plug's name in the largest font in which it fits the tile (a 2 column tile is ~105 px). */
static void sp_name_set(const char * txt) {
    /* a 2 row tile has no room above the button for the large font */
    fit_font_sf(lbl_lt_sp_name, txt, lv_obj_get_content_width(tile) * 9 / 10, lv_obj_get_content_height(tile) < 110 ? 14 : 18);
    lv_obj_set_height(lbl_lt_sp_name, lv_font_get_line_height(lv_obj_get_style_text_font(lbl_lt_sp_name, LV_PART_MAIN)));
    ui_label_set_text(lbl_lt_sp_name, txt);
}

void sp_tile_update(void) {
    if (!tile) return;
    zwave_dev_t d;
    /* the tile shows one plug: the first Z-Wave switch in the list */
    if (zwave_get_switch(0, &d)) {
        char lb[64];
        if (lbl_lt_sp_name) sp_name_set(zwave_label(&d, lb, sizeof lb));
        int on = (d.state == 1);
        if (lbl_lt_sp_toggle) ui_label_set_text(lbl_lt_sp_toggle, on ? tr("AAN", "ON") : tr("UIT", "OFF"));
        if (btn_lt_sp_toggle) {
            ui_obj_set_style_bg_color(btn_lt_sp_toggle, lv_color_hex(on ? 0x2e6e3a : (settings.home_light_mode ? 0xd0d8e2 : 0x283848)), 0);
        }
        if (lbl_lt_sp_power) {
            if (d.power_w >= 0.05f) {
                if (d.power_w < 100.0f)
                    ui_label_set_text_fmt(lbl_lt_sp_power, "%.1f W", d.power_w);
                else
                    ui_label_set_text_fmt(lbl_lt_sp_power, "%.0f W", d.power_w);
            } else if (on) {
                ui_label_set_text(lbl_lt_sp_power, "0.0 W");
            } else {
                ui_label_set_text(lbl_lt_sp_power, "--- W");
            }
        }
    } else {
        if (lbl_lt_sp_name) sp_name_set(tr("Geen stekker", "No plug"));
        if (lbl_lt_sp_toggle) ui_label_set_text(lbl_lt_sp_toggle, "--");
        if (lbl_lt_sp_power) ui_label_set_text(lbl_lt_sp_power, "");
    }
}

void sp_tile_build(lv_obj_t * t, lv_obj_t * title) {
    tile = t;
    /* Move tile title up and shrink font slightly to give room to the plug name */
    if (title) {
        ui_obj_set_style_text_font(title, SF(14), 0);
        ui_obj_align(title, LV_ALIGN_TOP_LEFT, 0, SY(4));
    }

    lbl_lt_sp_name = lv_label_create(tile);
    ui_obj_set_style_text_color(lbl_lt_sp_name, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_lt_sp_name, SF(18), 0);
    lv_label_set_long_mode(lbl_lt_sp_name, LV_LABEL_LONG_DOT);
    lv_obj_set_width(lbl_lt_sp_name, LV_PCT(90));
    lv_obj_set_height(lbl_lt_sp_name, lv_font_get_line_height(SF(18)));   /* one line: a long name is cut with "...", not wrapped over the button */
    ui_obj_align(lbl_lt_sp_name, LV_ALIGN_TOP_LEFT, 0, SY(26));
    ui_label_set_text(lbl_lt_sp_name, tr("Stekker", "Plug"));

    btn_lt_sp_toggle = lv_btn_create(tile);
    lv_obj_set_size(btn_lt_sp_toggle, LV_PCT(90), (DISP_VER < 600) ? 36 : SY(42));
    ui_obj_align(btn_lt_sp_toggle, LV_ALIGN_CENTER, 0, SY(12));
    ui_obj_set_style_bg_color(btn_lt_sp_toggle, lv_color_hex(settings.home_light_mode ? 0xd0d8e2 : 0x283848), 0);
    lv_obj_set_style_radius(btn_lt_sp_toggle, 8, 0);
    lv_obj_add_event_cb(btn_lt_sp_toggle, on_lt_sp_toggle, LV_EVENT_CLICKED, NULL);

    lbl_lt_sp_toggle = lv_label_create(btn_lt_sp_toggle);
    ui_obj_set_style_text_font(lbl_lt_sp_toggle, SF(18), 0);
    ui_obj_set_style_text_color(lbl_lt_sp_toggle, lv_color_hex(0xffffff), 0);
    lv_obj_center(lbl_lt_sp_toggle);
    ui_label_set_text(lbl_lt_sp_toggle, tr("UIT", "OFF"));

    lbl_lt_sp_power = lv_label_create(tile);
    ui_obj_set_style_text_color(lbl_lt_sp_power, lv_color_hex(0x3fbf7f), 0);
    ui_obj_set_style_text_font(lbl_lt_sp_power, SF(19), 0);
    ui_obj_align(lbl_lt_sp_power, LV_ALIGN_BOTTOM_MID, 0, -SY(4));
    ui_label_set_text(lbl_lt_sp_power, "--- W");
}

/* A preview of the tile for the "Tegel toevoegen" window (tile_preview.c); leaves the home tile's widgets alone. */
void sp_tile_preview(lv_obj_t * t, lv_obj_t * title) {
    lv_obj_t * s_tile = tile, * s_name = lbl_lt_sp_name, * s_btn = btn_lt_sp_toggle, * s_tog = lbl_lt_sp_toggle, * s_pow = lbl_lt_sp_power;
    sp_tile_build(t, title);
    sp_tile_update();
    tile = s_tile; lbl_lt_sp_name = s_name; btn_lt_sp_toggle = s_btn; lbl_lt_sp_toggle = s_tog; lbl_lt_sp_power = s_pow;
}

void sp_tile_forget(void) { tile = lbl_lt_sp_name = btn_lt_sp_toggle = lbl_lt_sp_toggle = lbl_lt_sp_power = NULL; }
