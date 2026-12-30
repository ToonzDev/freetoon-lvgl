/* tile_climate.c - see tile_climate.h. Moved unchanged out of screen_home.c (#104, step 2). */
#include "tile_climate.h"
#include "home_internal.h"   /* fit_font */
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
static lv_obj_t * lbl_cl_hum = NULL;       /* big "45%" */
static lv_obj_t * lbl_cl_quality = NULL;   /* air-quality word, coloured */
static lv_obj_t * lbl_cl_air = NULL;       /* "CO2 650  TVOC 120" */
static int        cl_wide = 0;             /* tile wide enough for "Lucht: Goed" */
static int        cl_low = 0;              /* no room for the caption: it stands in the CO2 line's place when there is no CO2 / TVOC */

void cl_air_text(char * out, size_t n, const char * co2_fmt, const char * sep, const char * voc_fmt) {
    int eco2 = toon_state.eco2, tvoc = toon_state.tvoc;
    size_t l = 0;
    out[0] = 0;
    if (eco2 > 0) l = (size_t)snprintf(out, n, co2_fmt, eco2);
    if (tvoc > 0 && l < n) {
        if (l) l += (size_t)snprintf(out + l, n - l, "%s", sep);
        if (l < n) snprintf(out + l, n - l, voc_fmt, tvoc);
    }
}

static const char * cl_caption(int w) {
    return w < SX(150) ? tr("vochtigheid", "humidity") : tr("luchtvochtigheid", "humidity");   /* a 2 column tile is ~105 px wide */
}

void cl_tile_build(lv_obj_t * t) {
    tile = t;
    lbl_cl_hum = lv_label_create(tile);
    ui_obj_set_style_text_color(lbl_cl_hum, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_cl_hum, SF(28), 0);
    ui_obj_align(lbl_cl_hum, LV_ALIGN_TOP_LEFT, 0, SY(44));   /* clear of the title's line */
    ui_label_set_text(lbl_cl_hum, "--%");

    lv_obj_t * cap = lv_label_create(tile);
    ui_obj_set_style_text_color(cap, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(cap, SF(14), 0);
    ui_label_set_text(cap, cl_caption(lv_obj_get_content_width(tile)));
    ui_obj_align(cap, LV_ALIGN_TOP_LEFT, 0, SY(74));

    /* Quality word right-aligned on the humidity row: the 2x2 minimum is
     * too low for a separate line. "Lucht:" prefix only on wider tiles. */
    lv_obj_update_layout(tile);
    /* A low tile (2x2) has no room for the caption above the CO2 line: the % and that line say enough */
    int lh = lv_font_get_line_height(SF(14));
    cl_low = SY(74) + lh > lv_obj_get_content_height(tile) - lh;
    if (cl_low) ui_obj_add_flag(cap, LV_OBJ_FLAG_HIDDEN);
    cl_wide = lv_obj_get_content_width(tile) >= SX(200);
    lbl_cl_quality = lv_label_create(tile);
    ui_obj_set_style_text_font(lbl_cl_quality, SF(16), 0);
    ui_obj_align(lbl_cl_quality, LV_ALIGN_TOP_RIGHT, 0, SY(52));
    ui_label_set_text(lbl_cl_quality, "");

    lbl_cl_air = lv_label_create(tile);
    ui_obj_set_style_text_color(lbl_cl_air, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_cl_air, SF(14), 0);
    lv_obj_set_width(lbl_cl_air, LV_PCT(100));
    lv_label_set_long_mode(lbl_cl_air, LV_LABEL_LONG_DOT);
    lv_obj_set_height(lbl_cl_air, lh);                 /* one line (a long text is cut, not wrapped over the caption) */
    ui_obj_align(lbl_cl_air, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    ui_label_set_text(lbl_cl_air, "");
    lv_obj_update_layout(tile);                /* the width is known before the text is fitted */
    cl_tile_update();
}

void cl_tile_update(void) {
    if (!tile) return;
    float hum = toon_state.humidity;
    int eco2 = toon_state.eco2, tvoc = toon_state.tvoc;
    if (lbl_cl_hum) {
        if (hum > 0.5f) ui_label_set_text_fmt(lbl_cl_hum, "%d%%", (int)(hum + 0.5f));
        else            ui_label_set_text(lbl_cl_hum, "--%");
    }
    if (lbl_cl_air) {
        /* One line, no units, so it fits the 2x2 minimum (ppm / ppb). A 2 column tile is only ~105 px wide: "VOC"
         * and one space keep both numbers in view. ReToon has no CO2 / TVOC (#149): nothing then. */
        char air[48];
        int w = lv_obj_get_width(lbl_cl_air);
        cl_air_text(air, sizeof air, "CO2 %d", w < SX(150) ? " " : "  ", w < SX(150) ? "VOC %d" : "TVOC %d");
        if (!air[0] && cl_low) snprintf(air, sizeof air, "%s", cl_caption(w));
        fit_font_sf(lbl_cl_air, air, w, 14);
        ui_label_set_text(lbl_cl_air, air);
    }
    if (lbl_cl_quality) {
        const char * q = air_quality_label(eco2, tvoc);   /* English word or "" */
        const char * t = "";
        /* the first letter is unique (Excellent / Good / Fair / Poor / Bad),
         * as in air_quality_color() */
        switch (q[0]) {
            case 'E': t = tr("Uitstekend", "Excellent"); break;
            case 'G': t = tr("Goed", "Good");            break;
            case 'F': t = tr("Matig", "Fair");           break;
            case 'P': t = tr("Slecht", "Poor");          break;
            case 'B': t = tr("Zeer slecht", "Bad");      break;
        }
        if (*t && cl_wide) ui_label_set_text_fmt(lbl_cl_quality, "%s %s", tr("Lucht:", "Air:"), t);
        else               ui_label_set_text(lbl_cl_quality, t);
        ui_obj_set_style_text_color(lbl_cl_quality, lv_color_hex(air_quality_color(eco2, tvoc)), 0);
    }
}

/* A preview of the tile for the "Tegel toevoegen" window (tile_preview.c); leaves the home tile's labels alone. */
void cl_tile_preview(lv_obj_t * t) {
    lv_obj_t * s_tile = tile, * s_hum = lbl_cl_hum, * s_q = lbl_cl_quality, * s_air = lbl_cl_air;
    int s_wide = cl_wide, s_low = cl_low;
    cl_tile_build(t);
    tile = s_tile; lbl_cl_hum = s_hum; lbl_cl_quality = s_q; lbl_cl_air = s_air; cl_wide = s_wide; cl_low = s_low;
}

void cl_tile_forget(void) { tile = lbl_cl_hum = lbl_cl_quality = lbl_cl_air = NULL; }
