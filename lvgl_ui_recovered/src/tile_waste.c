/* tile_waste.c - see tile_waste.h. */
#include "tile_waste.h"
#include "home_internal.h"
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
#include "wasteicon.h"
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

#define WST_ROWS 4

static lv_obj_t * tile;
/* One row per coming pickup: the icon (kliko + type), the day, and the type under it. */
static lv_obj_t * row_icon[WST_ROWS];
static lv_obj_t * row_when[WST_ROWS];
static lv_obj_t * row_type[WST_ROWS];
static lv_obj_t * lbl_none;                  /* "geen" / "..." when there is nothing to show */

void wst_tile_build(lv_obj_t * t, lv_obj_t * title) {
    tile = t;
    /* The bins say what the tile is; the title would only take the space of a row. */
    if (title) ui_obj_add_flag(title, LV_OBJ_FLAG_HIDDEN);
    for (int r = 0; r < WST_ROWS; r++) {
        row_icon[r] = wasteicon_create(t, 40);
        ui_obj_add_flag(row_icon[r], LV_OBJ_FLAG_EVENT_BUBBLE | LV_OBJ_FLAG_HIDDEN);
        row_when[r] = lv_label_create(t);
        ui_obj_add_flag(row_when[r], LV_OBJ_FLAG_HIDDEN);
        row_type[r] = lv_label_create(t);
        ui_obj_add_flag(row_type[r], LV_OBJ_FLAG_HIDDEN);
    }
    lbl_none = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_none, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_none, SF(22), 0);
    ui_obj_align(lbl_none, LV_ALIGN_TOP_LEFT, 6, 14);
    ui_label_set_text(lbl_none, "");
}

/* Pickup rows, as many as fit: [icon] day on the first line, the waste type under it. The day reads
 * "Vandaag" / "Morgen" for today and tomorrow, else "wo 16 dec" like the agenda tiles. */
void wst_tile_update(void) {
    if (!tile || !lbl_none) return;
    waste_pickup_t pickups[WST_ROWS] = {0};
    int n = waste_state.connected ? waste_next_n_windowed(365, pickups, WST_ROWS) : 0;
    /* Nothing left after the cutoff hours (e.g. only today's pickup, already collected, is
     * known): show the plain soonest dates rather than an empty tile. */
    if (n == 0 && waste_state.connected) {
        waste_pickup_t p1 = {0}, p2 = {0};
        int n2 = waste_next_2_pickups(&p1, &p2);
        if (n2 >= 1) { pickups[0] = p1; n = 1; }
        if (n2 >= 2) { pickups[1] = p2; n = 2; }
    }

    lv_coord_t th = lv_obj_get_content_height(tile), tw = lv_obj_get_content_width(tile);
    /* Tight like the agenda tile: rows start at the top and sit close together. A row is the icon with
     * two lines of text next to it (the day, the type), about 38 px; a roomy tile spreads them a bit, up to 56. */
    int rows = n < th / 38 ? n : th / 38;
    if (rows < 1 && n > 0) rows = 1;
    if (rows > WST_ROWS) rows = WST_ROWS;

    if (rows == 0) {
        ui_label_set_text(lbl_none, waste_state.connected ? tr("geen afval gepland", "no pickups") : "...");
        ui_obj_clear_flag(lbl_none, LV_OBJ_FLAG_HIDDEN);
    } else {
        ui_obj_add_flag(lbl_none, LV_OBJ_FLAG_HIDDEN);
    }

    int rh = rows ? th / rows : 0;
    if (rh > 56) rh = 56;
    int icon = rh - 2; if (icon > 52) icon = 52;
    if (icon < 30) icon = 0;                          /* too low for an icon: text only */
    /* a narrow tile: when the longest word does not fit beside the icon even in the smallest font, no icon */
    if (icon) {
        int worst = 0;
        for (int r = 0; r < rows; r++) {
            char wh[32], ty[48];
            waste_when_text(pickups[r].date, wh, sizeof wh);
            waste_shorten_label(pickups[r].labels, ty, sizeof ty);
            lv_point_t sz;
            lv_txt_get_size(&sz, wh, &lv_font_montserrat_12, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            if (sz.x > worst) worst = sz.x;
            lv_txt_get_size(&sz, ty, &lv_font_montserrat_12, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            if (sz.x > worst) worst = sz.x;
        }
        if (worst > tw - (icon + 6) - 2 && worst <= tw - 2) icon = 0;
    }
    const int pad = 0;
    for (int r = 0; r < WST_ROWS; r++) {
        if (r >= rows) {
            ui_obj_add_flag(row_icon[r], LV_OBJ_FLAG_HIDDEN);
            ui_obj_add_flag(row_when[r], LV_OBJ_FLAG_HIDDEN);
            ui_obj_add_flag(row_type[r], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const waste_pickup_t * pk = &pickups[r];
        int ry = pad + r * rh;
        int tx = icon ? pad + icon + 6 : pad;
        int big = rh >= 50;

        if (icon) {
            wasteicon_set(row_icon[r], pk->labels, icon, 255);
            ui_obj_align(row_icon[r], LV_ALIGN_TOP_LEFT, pad, ry + (rh - icon) / 2);
            ui_obj_clear_flag(row_icon[r], LV_OBJ_FLAG_HIDDEN);
        } else {
            ui_obj_add_flag(row_icon[r], LV_OBJ_FLAG_HIDDEN);
        }

        /* Like the agenda tile: the day in the header blue, the type in normal text. */
        char when[32];
        waste_when_text(pk->date, when, sizeof when);
        int ht = big ? 16 : 14;
        ui_label_set_text(row_when[r], when);
        ui_obj_set_style_text_color(row_when[r], lv_color_hex(settings.home_light_mode ? 0x1d4ed8 : theme_is_colorful() ? 0xfff3b0 : 0x6cb4f0), 0);
        /* fit_font() alone sets the font. Setting SF() first and then fit_font()'s pick
         * swapped the font twice on every refresh, so the idle home redrew this tile. */
        fit_font(row_when[r], when, tw - tx - 2, big ? 20 : 18);       /* a narrow tile: a smaller font, never cut */
        /* the short name ("GFT", "PMD", "Papier + PMD"): a provider's own words ("Groente, fruit en
         * tuinafval") do not fit a tile row */
        char type[48];
        waste_shorten_label(pk->labels, type, sizeof type);
        ui_label_set_text(row_type[r], type);
        ui_obj_set_style_text_color(row_type[r], lv_color_hex(THEME_TEXT_HI), 0);
        fit_font(row_type[r], type, tw - tx - 2, ht - 1);
        /* the line heights of the fonts the labels really got (fit_font may have made them smaller), so
         * the type under the day never touches it */
        int hw = lv_font_get_line_height(lv_obj_get_style_text_font(row_when[r], LV_PART_MAIN));
        int htype = lv_font_get_line_height(lv_obj_get_style_text_font(row_type[r], LV_PART_MAIN));
        int top = ry + (rh - (hw + htype)) / 2;
        ui_obj_align(row_when[r], LV_ALIGN_TOP_LEFT, tx, top);
        ui_obj_clear_flag(row_when[r], LV_OBJ_FLAG_HIDDEN);
        ui_obj_align(row_type[r], LV_ALIGN_TOP_LEFT, tx, top + hw);
        ui_obj_clear_flag(row_type[r], LV_OBJ_FLAG_HIDDEN);
    }
}

/* A preview of the tile for the "Tegel toevoegen" window (tile_preview.c): builds the tile on `t` and fills it with
 * the real pickups, then puts the home tile's own widget pointers back. Same drawing as the home screen, no copy. */
void wst_tile_preview(lv_obj_t * t, lv_obj_t * title) {
    lv_obj_t * s_tile = tile, * s_none = lbl_none;
    lv_obj_t * s_icon[WST_ROWS], * s_when[WST_ROWS], * s_type[WST_ROWS];
    for (int r = 0; r < WST_ROWS; r++) { s_icon[r] = row_icon[r]; s_when[r] = row_when[r]; s_type[r] = row_type[r]; }
    wst_tile_build(t, title);
    wst_tile_update();
    tile = s_tile; lbl_none = s_none;
    for (int r = 0; r < WST_ROWS; r++) { row_icon[r] = s_icon[r]; row_when[r] = s_when[r]; row_type[r] = s_type[r]; }
}

void wst_tile_forget(void) {
    tile = NULL;
    lbl_none = NULL;
    for (int r = 0; r < WST_ROWS; r++) row_icon[r] = row_when[r] = row_type[r] = NULL;
}
