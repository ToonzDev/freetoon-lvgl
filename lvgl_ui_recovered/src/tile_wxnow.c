/* tile_wxnow.c - see tile_wxnow.h. Moved unchanged out of screen_home.c (#104, step 2). */
#include "tile_wxnow.h"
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
/* "Weer nu" tile (LT_WEATHER_NOW): the dim screen's outside-temperature
 * block on the home screen. Big temperature with the weather icon next to
 * it, the Buienradar description under it; tap = weather screen. */
static wxn_t * wxn_blk = NULL;               /* the "Weer nu" block (wxblock.c) */
static lv_obj_t * wxn_title = NULL;         /* the place from the weather settings */
static char wxn_title_txt[48];             /* what it was set to (a "..." changes the label text) */
const char * wxn_tile_title(void) {
    return settings.weather_location[0] ? settings.weather_location : tr("Buiten", "Outside");
}
/* The place as the tile title: the normal title font, smaller (16, 14) for
 * a long name, and only then cut off with "..." on one line. */
static void wxnow_title_set(void) {
    if (!wxn_title || !tile) return;
    const char * t = wxn_tile_title();
    lv_coord_t w = lv_obj_get_content_width(tile);
    static const int sizes[] = { 18, 16, 14 };
    const lv_font_t * f = SF(14);
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        lv_point_t sz;
        lv_txt_get_size(&sz, t, SF(sizes[i]), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        f = SF(sizes[i]);
        if (sz.x <= w) break;
    }
    ui_obj_set_style_text_font(wxn_title, f, 0);
    lv_obj_set_width(wxn_title, w);
    lv_label_set_long_mode(wxn_title, LV_LABEL_LONG_CLIP);
    /* Still too wide: cut it ourselves, "..." on one line (LVGL's own dots
     * break the line first, at a "-": "'s-Hertogenbosch" became "'s..."). */
    char buf[64];
    snprintf(buf, sizeof buf, "%s", t);
    lv_point_t sz;
    lv_txt_get_size(&sz, buf, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    if (sz.x > w) {
        size_t len = strlen(buf);
        while (len > 1) {
            do len--; while (len > 0 && ((unsigned char)buf[len] & 0xC0) == 0x80);   /* whole UTF-8 chars */
            char tryb[sizeof buf];
            if (len > sizeof buf - 4) len = sizeof buf - 4;
            snprintf(tryb, sizeof tryb, "%.*s...", (int)len, buf);
            lv_txt_get_size(&sz, tryb, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            if (sz.x <= w) { memcpy(buf, tryb, sizeof buf); break; }
        }
    }
    ui_label_set_text(wxn_title, buf);
    snprintf(wxn_title_txt, sizeof wxn_title_txt, "%s", t);
}

void wxn_tile_build(lv_obj_t * t, lv_obj_t * title_lbl) {
    tile = t;
    lv_obj_update_layout(tile);
    int cw = lv_obj_get_content_width(tile);
    wxn_title = title_lbl;
    wxnow_title_set();                         /* fits a long place name */
    int ch = lv_obj_get_content_height(tile);
    int top = SY(40);                          /* under the title */
    /* the generic "weather now" block fills the rest of the tile */
    wxn_blk = wxn_create(tile, 0, top, cw, ch - top, WXN_DESC | WXN_LIGHT | WXN_BUBBLE);
    wxn_tile_update();
}

void wxn_tile_update(void) {
    if (!tile || !wxn_blk) return;
    if (wxn_title && strcmp(wxn_title_txt, wxn_tile_title())) wxnow_title_set();   /* place changed in the settings */
    wxn_data_t d;
    memset(&d, 0, sizeof d);
    if (weather_state.connected) {
        d.valid = 1;
        d.temp = weather_display_temp();
        snprintf(d.icon, sizeof d.icon, "%s", weather_state.current_icon);
        if (!d.icon[0] && weather_state.day_count > 0) snprintf(d.icon, sizeof d.icon, "%s", weather_state.days[0].icon);
        weather_other_temp_text(d.other, sizeof d.other);
        snprintf(d.desc, sizeof d.desc, "%s", weather_state.current_desc);
        hy_fold_text(d.desc);              /* the UI fonts have no Latin-1 */
    }
    wxn_set(wxn_blk, &d);
}

/* A preview of the tile for the "Tegel toevoegen" window (tile_preview.c); leaves the home tile's block alone. */
void wxn_tile_preview(lv_obj_t * t, lv_obj_t * title) {
    lv_obj_t * s_tile = tile, * s_title = wxn_title;
    wxn_t * s_blk = wxn_blk;
    char s_txt[sizeof wxn_title_txt];
    memcpy(s_txt, wxn_title_txt, sizeof s_txt);
    wxn_tile_build(t, title);
    tile = s_tile; wxn_blk = s_blk; wxn_title = s_title;
    memcpy(wxn_title_txt, s_txt, sizeof s_txt);
}

void wxn_tile_forget(void) { tile = NULL; wxn_blk = NULL; wxn_title = NULL; }
