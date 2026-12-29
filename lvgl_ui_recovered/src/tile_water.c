/* tile_water.c - see tile_water.h. */
#include "tile_water.h"
#include "ui_lazy.h"
#include "display.h"       /* SF() */
#include "i18n.h"
#include "theme.h"
#include "settings.h"
#include "energy.h"        /* water_available, water_now_lpm, water_meter_m3, energy_water_today_m3 */
#include "hourbars.h"      /* today per hour, behind the number */
#include <stdio.h>

static lv_obj_t * lbl_main;     /* the big number */
static lv_obj_t * lbl_sub;      /* the flow line */
static lv_obj_t * spinner;      /* turns while water runs */
static lv_obj_t * chart;        /* litres per hour today (hourbars.c) */

/* The Water tile's big number: the meter reading (with the user's
 * correction), or today's usage in litres (Instellingen > Integraties).
 * A source without a meter reading (Eneco's water reader may give only the
 * flow and today's use) shows today. */
static void water_main_text(char * b, size_t n) {
    if (settings.water_tile_mode == 1 || (water_meter_m3() < 0 && energy_water_today_m3() >= 0)) {
        float t = energy_water_today_m3();
        if (t < 0) snprintf(b, n, "--");
        else       snprintf(b, n, tr("%.0f L vandaag", "%.0f L today"), (double)t * 1000.0);
    } else {
        double m = water_meter_m3();
        if (m < 0) snprintf(b, n, "-- m³");
        else       snprintf(b, n, "%.3f m³", m);
    }
}

void wt_tile_build(lv_obj_t * tile, lv_obj_t ** main_out, lv_obj_t ** sub_out) {
    /* first: drawn behind the labels. A band along the bottom, a good third of the tile. */
    chart = hb_create(tile, HB_WATER, LV_PCT(36));
    if (chart) ui_obj_align(chart, LV_ALIGN_BOTTOM_MID, 0, 0);
    lbl_main = lv_label_create(tile);
    ui_obj_set_style_text_color(lbl_main, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_main, SF(28), 0);
    ui_label_set_text(lbl_main, "-- m³");
    /* +6 matches the Energy tile so the two big numbers line up vertically. */
    ui_obj_align(lbl_main, LV_ALIGN_CENTER, 0, 6);
    lbl_sub = lv_label_create(tile);
    ui_obj_set_style_text_color(lbl_sub, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_sub, SF(18), 0);
    ui_label_set_text(lbl_sub, "-- L/min");
    ui_obj_align(lbl_sub, LV_ALIGN_BOTTOM_MID, 0, -4);

    /* Spinner overlay: visible only while water is flowing. lv_spinner draws
       a continuously-rotating arc that reads as "something is moving". */
    spinner = lv_spinner_create(tile, 1200, 80);
    lv_obj_set_size(spinner, 48, 48);
    ui_obj_align(spinner, LV_ALIGN_TOP_RIGHT, -4, 4);
    ui_obj_set_style_arc_color(spinner, lv_color_hex(0x223344), LV_PART_MAIN);
    ui_obj_set_style_arc_color(spinner, lv_color_hex(0x44aaff), LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(spinner, 6, LV_PART_MAIN);
    lv_obj_set_style_arc_width(spinner, 6, LV_PART_INDICATOR);
    ui_obj_add_flag(spinner, LV_OBJ_FLAG_HIDDEN);

    if (main_out) *main_out = lbl_main;
    if (sub_out)  *sub_out  = lbl_sub;
}

/* Only show values when a water source is connected (CR10). The flow line: the flow and
 * the litres of this tap session while water runs, then "+x L zojuist getapt" for a while,
 * else 0.0 L/min. (This text existed since June but was never visible: a third copy of the
 * block in screen_home.c's refresh overwrote it with the bare flow; user's choice
 * 2026-12-12 to show it.) */
void wt_tile_update(int slot_active) {
    if (!slot_active) {
        if (!water_available()) {
            if (lbl_main) ui_label_set_text(lbl_main, "--");
            if (lbl_sub)  ui_label_set_text(lbl_sub, "");
        } else {
            if (lbl_main) { char wb[32]; water_main_text(wb, sizeof wb); ui_label_set_text(lbl_main, wb); }
            if (lbl_sub) {
                float lpm = water_now_lpm(), sl = water_session_l();
                if (lpm > 0.05f)
                    ui_label_set_text_fmt(lbl_sub, "%.1f L/min  +%.1f L", lpm, sl);
                else if (sl > 0)
                    ui_label_set_text_fmt(lbl_sub, tr("+%.1f L zojuist getapt", "+%.1f L just poured"), sl);
                else
                    ui_label_set_text(lbl_sub, "0.0 L/min");
            }
        }
    }
    hb_fit_below(chart, lbl_main, NULL, lbl_sub, 36);   /* under the big number, above the flow line */
    hb_refresh(chart);
    /* Show the spinner only while water is actually flowing. */
    if (spinner) {
        if (water_now_lpm() > 0.05f)                    /* 0 without a source */
            ui_obj_clear_flag(spinner, LV_OBJ_FLAG_HIDDEN);
        else
            ui_obj_add_flag(spinner, LV_OBJ_FLAG_HIDDEN);
    }
}

/* A preview of the tile for the "Tegel toevoegen" window (tile_preview.c); leaves the home tile's widgets alone. */
void wt_tile_preview(lv_obj_t * tile) {
    lv_obj_t * s_main = lbl_main, * s_sub = lbl_sub, * s_spin = spinner, * s_chart = chart;
    wt_tile_build(tile, NULL, NULL);
    wt_tile_update(0);
    lbl_main = s_main; lbl_sub = s_sub; spinner = s_spin; chart = s_chart;
}

void wt_tile_forget(void) {
    lbl_main = lbl_sub = spinner = chart = NULL;
}
