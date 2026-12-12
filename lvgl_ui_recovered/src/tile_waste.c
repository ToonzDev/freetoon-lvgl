/* tile_waste.c - see tile_waste.h. The build and refresh moved unchanged out of
 * screen_home.c (#104, step 2). */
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

static lv_obj_t * tile;
static lv_obj_t * lbl_waste_date;
static lv_obj_t * lbl_waste_type;
static lv_obj_t * lbl_waste_date_2;
static lv_obj_t * lbl_waste_type_2;
static lv_obj_t * lbl_waste_date_3 = NULL;
static lv_obj_t * lbl_waste_type_3 = NULL;
static lv_obj_t * waste_icon_1;
static lv_obj_t * waste_icon_2;
static lv_obj_t * waste_icon_3 = NULL;

void wst_tile_build(lv_obj_t * t) {
    tile = t;
#ifdef TOON1
    waste_icon_1 = NULL;
    lbl_waste_date = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_waste_date, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_waste_date, SF(24), 0);
    ui_label_set_text(lbl_waste_date, "--");
    ui_obj_align(lbl_waste_date, LV_ALIGN_TOP_LEFT, 4, 38);

    lbl_waste_type = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_waste_type, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_waste_type, SF(16), 0);
    ui_label_set_text(lbl_waste_type, "");
    ui_obj_align(lbl_waste_type, LV_ALIGN_TOP_LEFT, 4, 68);

    waste_icon_2 = NULL;
    lbl_waste_date_2 = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_waste_date_2, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_waste_date_2, SF(20), 0);
    ui_label_set_text(lbl_waste_date_2, "");
    ui_obj_align(lbl_waste_date_2, LV_ALIGN_BOTTOM_LEFT, 4, -28);

    lbl_waste_type_2 = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_waste_type_2, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_waste_type_2, SF(14), 0);
    ui_label_set_text(lbl_waste_type_2, "");
    ui_obj_align(lbl_waste_type_2, LV_ALIGN_BOTTOM_LEFT, 4, -8);
#else
    waste_icon_1 = lv_img_create(t);
    ui_img_set_src(waste_icon_1, &icon_trash);
    ui_obj_set_style_img_recolor_opa(waste_icon_1, 255, 0);
    ui_obj_align(waste_icon_1, LV_ALIGN_TOP_LEFT, 6, 42);
    ui_obj_add_flag(waste_icon_1, LV_OBJ_FLAG_EVENT_BUBBLE);

    lbl_waste_date = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_waste_date, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_waste_date, SF(28), 0);
    ui_label_set_text(lbl_waste_date, "--");
    ui_obj_align(lbl_waste_date, LV_ALIGN_TOP_LEFT, 56, 44);

    lbl_waste_type = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_waste_type, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_waste_type, SF(18), 0);
    ui_label_set_text(lbl_waste_type, "");
    ui_obj_align(lbl_waste_type, LV_ALIGN_TOP_LEFT, 56, 78);

    waste_icon_2 = lv_img_create(t);
    ui_img_set_src(waste_icon_2, &icon_trash);
    ui_obj_set_style_img_recolor_opa(waste_icon_2, 255, 0);
    ui_obj_align(waste_icon_2, LV_ALIGN_BOTTOM_LEFT, 6, -36);
    ui_obj_add_flag(waste_icon_2, LV_OBJ_FLAG_EVENT_BUBBLE);
    ui_obj_add_flag(waste_icon_2, LV_OBJ_FLAG_HIDDEN);

    lbl_waste_date_2 = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_waste_date_2, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_waste_date_2, SF(22), 0);
    ui_label_set_text(lbl_waste_date_2, "");
    ui_obj_align(lbl_waste_date_2, LV_ALIGN_BOTTOM_LEFT, 56, -30);

    lbl_waste_type_2 = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_waste_type_2, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_waste_type_2, SF(14), 0);
    ui_label_set_text(lbl_waste_type_2, "");
    ui_obj_align(lbl_waste_type_2, LV_ALIGN_BOTTOM_LEFT, 56, -8);

    waste_icon_3 = lv_img_create(t);
    ui_img_set_src(waste_icon_3, &icon_trash);
    ui_obj_set_style_img_recolor_opa(waste_icon_3, 255, 0);
    ui_obj_align(waste_icon_3, LV_ALIGN_BOTTOM_LEFT, 6, -36);
    ui_obj_add_flag(waste_icon_3, LV_OBJ_FLAG_EVENT_BUBBLE);
    ui_obj_add_flag(waste_icon_3, LV_OBJ_FLAG_HIDDEN);

    lbl_waste_date_3 = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_waste_date_3, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_waste_date_3, SF(22), 0);
    ui_label_set_text(lbl_waste_date_3, "");
    ui_obj_align(lbl_waste_date_3, LV_ALIGN_BOTTOM_LEFT, 56, -30);
    ui_obj_add_flag(lbl_waste_date_3, LV_OBJ_FLAG_HIDDEN);

    lbl_waste_type_3 = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_waste_type_3, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_waste_type_3, SF(14), 0);
    ui_label_set_text(lbl_waste_type_3, "");
    ui_obj_align(lbl_waste_type_3, LV_ALIGN_BOTTOM_LEFT, 56, -8);
    ui_obj_add_flag(lbl_waste_type_3, LV_OBJ_FLAG_HIDDEN);
#endif
}

void wst_tile_update(void) {
    /* Waste tile (top + next-up rows). Each row gets the icon and accent
       colour for its type label. */
    if (lbl_waste_date && lbl_waste_type) {
        /* Windowed + per-type cutoff, same source as the dim screen: only show
           pickups within the lead window (default 3 days, up to 7), so when
           only Plastic falls inside the window only Plastic shows. */
        /* Home tile shows the actual NEXT pickup(s), not limited to a window —
           the lead-day window is a dim-screen-only concept (show_dim_waste). */
        waste_pickup_t pickups[3] = {0};
        int n = waste_state.connected ? waste_next_n_windowed(365, pickups, 3) : 0;
        if (n == 0 && waste_state.connected) {
            waste_pickup_t p1 = {0}, p2 = {0};
            int n2 = waste_next_2_pickups(&p1, &p2);
            if (n2 >= 1) { pickups[0] = p1; n = 1; }
            if (n2 >= 2) { pickups[1] = p2; n = 2; }
        }
        waste_pickup_t p1 = pickups[0];
        waste_pickup_t p2 = pickups[1];

        lv_coord_t th = tile ? lv_obj_get_height(tile) : 0;
        /* Stacked rows — icon + date + type per row, evenly spaced, small
         * print: three rows on a tall tile, and two rows on a short one (e.g.
         * 3x2 in the custom layout), where the roomy two-row layout below
         * (row 1 from the top, row 2 from the bottom) ran into itself. */
        int show_3 = (n >= 3 && lbl_waste_date_3 && th >= 180);
        int stacked = show_3 ? 3
                    : (n >= 2 && th > 0 && th < 170 && lbl_waste_date_2 && lbl_waste_type_2) ? 2 : 0;

        if (stacked) {
            lv_obj_t * icons[3] = { waste_icon_1, waste_icon_2, waste_icon_3 };
            lv_obj_t * dates[3] = { lbl_waste_date, lbl_waste_date_2, lbl_waste_date_3 };
            lv_obj_t * types[3] = { lbl_waste_type, lbl_waste_type_2, lbl_waste_type_3 };
            int usable = th - 36 - 8;                 /* below the title, above the padding */
            int rh = usable / stacked;
            int tight = rh < 44;                      /* very low tile (Toon 1): tighter rows */
            for (int r = 0; r < stacked; r++) {
                const waste_pickup_t * pk = &pickups[r];
                int ry = 36 + (r * usable) / stacked;
                int tx = icons[r] ? 54 : 4;           /* Toon 1 has no waste icons */
                if (icons[r]) {
                    lv_img_set_zoom(icons[r], tight ? 176 : 256);
                    ui_obj_align(icons[r], LV_ALIGN_TOP_LEFT, 6, ry + (tight ? -4 : 2));
                    ui_img_set_src(icons[r], waste_icon_for_label(pk->labels));
                    ui_obj_set_style_img_recolor(icons[r], lv_color_hex(waste_accent_for_label(pk->labels)), 0);
                    ui_obj_clear_flag(icons[r], LV_OBJ_FLAG_HIDDEN);
                }
                if (dates[r]) {
                    int mo = atoi(pk->date + 5), d = atoi(pk->date + 8);
                    ui_label_set_text_fmt(dates[r], "%d-%d", d, mo);
                    ui_obj_set_style_text_color(dates[r], lv_color_hex(THEME_TEXT_HI), 0);
                    ui_obj_set_style_text_font(dates[r], SF(tight ? 16 : 18), 0);
                    ui_obj_align(dates[r], LV_ALIGN_TOP_LEFT, tx, ry);
                    ui_obj_clear_flag(dates[r], LV_OBJ_FLAG_HIDDEN);
                }
                if (types[r]) {
                    ui_label_set_text(types[r], pk->labels);
                    ui_obj_set_style_text_color(types[r], lv_color_hex(waste_accent_for_label(pk->labels)), 0);
                    fit_font(types[r], pk->labels, lv_obj_get_content_width(tile) - tx - 4, 13);
                    ui_obj_align(types[r], LV_ALIGN_TOP_LEFT, tx, ry + (tight ? 17 : 22));
                    ui_obj_clear_flag(types[r], LV_OBJ_FLAG_HIDDEN);
                }
            }
            if (stacked < 3) {
                if (waste_icon_3) ui_obj_add_flag(waste_icon_3, LV_OBJ_FLAG_HIDDEN);
                if (lbl_waste_date_3) ui_obj_add_flag(lbl_waste_date_3, LV_OBJ_FLAG_HIDDEN);
                if (lbl_waste_type_3) ui_obj_add_flag(lbl_waste_type_3, LV_OBJ_FLAG_HIDDEN);
            }
        } else {
            /* 1 or 2 rows */
            if (n >= 1) {
                int mo = atoi(p1.date + 5), d = atoi(p1.date + 8);
                ui_label_set_text_fmt(lbl_waste_date, "%d-%d", d, mo);
                ui_label_set_text(lbl_waste_type, p1.labels);
                ui_obj_set_style_text_color(lbl_waste_date, lv_color_hex(THEME_TEXT_HI), 0);
                ui_obj_set_style_text_font(lbl_waste_date, (n >= 2) ? SF(24) : SF(28), 0);
#ifdef TOON1
                ui_obj_align(lbl_waste_date, LV_ALIGN_TOP_LEFT, 4, 38);
                ui_obj_align(lbl_waste_type, LV_ALIGN_TOP_LEFT, 4, (n >= 2) ? 68 : 74);
#else
                ui_obj_align(lbl_waste_date, LV_ALIGN_TOP_LEFT, 56, 42);
                ui_obj_align(lbl_waste_type, LV_ALIGN_TOP_LEFT, 56, (n >= 2) ? 70 : 78);
#endif
                fit_font(lbl_waste_type, p1.labels, lv_obj_get_content_width(tile) - 60, (n >= 2) ? 15 : 18);
                if (waste_icon_1) {
                    ui_obj_align(waste_icon_1, LV_ALIGN_TOP_LEFT, 6, 42);
                    ui_img_set_src(waste_icon_1, waste_icon_for_label(p1.labels));
                    ui_obj_set_style_img_recolor(waste_icon_1, lv_color_hex(waste_accent_for_label(p1.labels)), 0);
                    ui_obj_clear_flag(waste_icon_1, LV_OBJ_FLAG_HIDDEN);
                }
#ifdef TOON1
                if (lbl_waste_type)
                    ui_obj_set_style_text_color(lbl_waste_type, lv_color_hex(waste_accent_for_label(p1.labels)), 0);
#endif
            } else {
                ui_label_set_text(lbl_waste_date, waste_state.connected ? "--" : "...");
                ui_label_set_text(lbl_waste_type, waste_state.connected ? tr("geen", "none") : "");
            }

            if (n >= 2 && lbl_waste_date_2 && lbl_waste_type_2) {
                int mo = atoi(p2.date + 5), d = atoi(p2.date + 8);
                ui_label_set_text_fmt(lbl_waste_date_2, "%d-%d", d, mo);
                ui_label_set_text(lbl_waste_type_2, p2.labels);
                ui_obj_set_style_text_color(lbl_waste_date_2, lv_color_hex(THEME_TEXT_DIM), 0);
                ui_obj_set_style_text_font(lbl_waste_date_2, SF(20), 0);
#ifdef TOON1
                ui_obj_align(lbl_waste_date_2, LV_ALIGN_BOTTOM_LEFT, 4, -28);
                ui_obj_align(lbl_waste_type_2, LV_ALIGN_BOTTOM_LEFT, 4, -8);
#else
                ui_obj_align(lbl_waste_date_2, LV_ALIGN_BOTTOM_LEFT, 56, -30);
                ui_obj_align(lbl_waste_type_2, LV_ALIGN_BOTTOM_LEFT, 56, -8);
#endif
                fit_font(lbl_waste_type_2, p2.labels, lv_obj_get_content_width(tile) - 60, 14);
                if (waste_icon_2) {
                    ui_obj_align(waste_icon_2, LV_ALIGN_BOTTOM_LEFT, 6, -36);
                    ui_img_set_src(waste_icon_2, waste_icon_for_label(p2.labels));
                    ui_obj_set_style_img_recolor(waste_icon_2, lv_color_hex(waste_accent_for_label(p2.labels)), 0);
                    ui_obj_clear_flag(waste_icon_2, LV_OBJ_FLAG_HIDDEN);
                }
#ifdef TOON1
                if (lbl_waste_type_2)
                    ui_obj_set_style_text_color(lbl_waste_type_2, lv_color_hex(waste_accent_for_label(p2.labels)), 0);
#endif
                ui_obj_clear_flag(lbl_waste_date_2, LV_OBJ_FLAG_HIDDEN);
                ui_obj_clear_flag(lbl_waste_type_2, LV_OBJ_FLAG_HIDDEN);
            } else {
                if (waste_icon_2) ui_obj_add_flag(waste_icon_2, LV_OBJ_FLAG_HIDDEN);
                if (lbl_waste_date_2) ui_label_set_text(lbl_waste_date_2, "");
                if (lbl_waste_type_2) ui_label_set_text(lbl_waste_type_2, "");
            }

            /* Row 3 hidden */
            if (waste_icon_3) ui_obj_add_flag(waste_icon_3, LV_OBJ_FLAG_HIDDEN);
            if (lbl_waste_date_3) ui_obj_add_flag(lbl_waste_date_3, LV_OBJ_FLAG_HIDDEN);
            if (lbl_waste_type_3) ui_obj_add_flag(lbl_waste_type_3, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void wst_tile_forget(void) {
    tile = NULL;
    lbl_waste_date = lbl_waste_type = lbl_waste_date_2 = lbl_waste_type_2 = NULL;
    lbl_waste_date_3 = lbl_waste_type_3 = NULL;
    waste_icon_1 = waste_icon_2 = waste_icon_3 = NULL;
}
