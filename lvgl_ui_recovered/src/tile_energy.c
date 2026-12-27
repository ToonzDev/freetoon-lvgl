/* tile_energy.c - see tile_energy.h. */
#include "tile_energy.h"
#include "ui_lazy.h"
#include "display.h"         /* SF(), SX() */
#include "i18n.h"
#include "theme.h"
#include "settings.h"
#include "energy.h"          /* energy_connected, energy_power_w, energy_offline_label, energy_gas_today_m3 */
#include "energy_prices.h"   /* ep_* (#44) */
#include "meteradapter.h"    /* meter_state: NILM events */
#include "hourbars.h"        /* today per hour, behind the watts */
#include <stdio.h>
#include <string.h>
#include <time.h>

static lv_obj_t * tile;
static lv_obj_t * lbl_energy_w;
static lv_obj_t * lbl_energy_gas;
static lv_obj_t * lbl_energy_today;
static lv_obj_t * lbl_nilm_event;
static lv_obj_t * chart;            /* today per hour: use up, production down (hourbars.c) */
static int        g_energy_w_y;      /* the watts' y offset from the tile centre */
static int        g_energy_w_h;      /* line height of the watts' font, px */

void et_tile_build(lv_obj_t * t, int ew, int eh, lv_obj_t ** main_out, lv_obj_t ** sub_out) {
    tile = t;
    /* first: drawn behind the labels. A band along the bottom, a good third of the tile. */
    chart = hb_create(t, HB_ELEC, LV_PCT(36));
    if (chart) ui_obj_align(chart, LV_ALIGN_BOTTOM_MID, 0, 0);
    const lv_font_t * font_ew;
    if (ew >= 360 || eh >= 220) {
        font_ew = SF(64);
    } else if (ew >= 260 || eh >= 170) {
        font_ew = SF(48);
    } else {
        font_ew = SF(28);
    }

    lbl_energy_w = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_energy_w, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_energy_w, font_ew, 0);
    ui_label_set_text(lbl_energy_w, "-- W");
    g_energy_w_y = (eh >= 170 ? 0 : 6);
#ifdef TOON1
    /* the floating gear / devices buttons (54 px, not scaled) reach to y 58: in
     * the default top-right place the watts went under the devices button */
    if (eh < 170) g_energy_w_y = 12;
#endif
    g_energy_w_h = lv_font_get_line_height(font_ew);
    ui_obj_align(lbl_energy_w, LV_ALIGN_CENTER, 0, g_energy_w_y);

    lbl_energy_gas = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_energy_gas, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_energy_gas, SF(18), 0);
    ui_label_set_text(lbl_energy_gas, "");
    ui_obj_add_flag(lbl_energy_gas, LV_OBJ_FLAG_HIDDEN);
    ui_obj_align(lbl_energy_gas, LV_ALIGN_BOTTOM_LEFT, 0, -4);

    lbl_energy_today = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_energy_today, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_energy_today, SF(14), 0);
    ui_label_set_text(lbl_energy_today, "");
    /* the dynamic price (#44), "€ 0,23 per kWh", right under the watts
     * (placed at refresh: the watts move up a little to make room). It used
     * to sit bottom right as a bare "€ 0,23", next to "Gas 1,23 m3", and read
     * like money spent today. Top right sits under the floating status
     * buttons when the tile is in the top-right corner. */
    ui_obj_align(lbl_energy_today, LV_ALIGN_CENTER, 0, g_energy_w_y + g_energy_w_h / 2 + 4);

    /* NILM transient event — device name shown briefly above the watt number. */
    lbl_nilm_event = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_nilm_event, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_text_font(lbl_nilm_event, SF(11), 0);
    ui_label_set_text(lbl_nilm_event, "");
    /* next to the title, clear of the watts + price (top right can sit under
     * the floating status buttons) */
    ui_obj_align(lbl_nilm_event, LV_ALIGN_TOP_MID, 24, 2);
    ui_obj_add_flag(lbl_nilm_event, LV_OBJ_FLAG_HIDDEN);

    if (main_out) *main_out = lbl_energy_w;
    if (sub_out)  *sub_out  = lbl_energy_gas;
}

void et_tile_update(int slot_active) {
    /* Energy tile — live power, the dynamic price and today's gas. Skip when a
       marketplace integration has taken over this slot. */
    if (!slot_active) {
        if (lbl_energy_w) {
            if (energy_connected())
                ui_label_set_text_fmt(lbl_energy_w, "%.0f W", energy_power_w());
            else
                ui_label_set_text(lbl_energy_w, energy_offline_label());
        }
        /* Dynamic contract (#44): the current all-in price, under the watts,
         * coloured cheap / normal / expensive against today's quartiles,
         * plus the start of the cheapest 2-hour block (wide tiles only, and
         * not when that block is the current hour). */
        if (lbl_energy_today) {
            double mk, q1, q3;
            if (ep_dynamic(EP_ELEC) && ep_market_at(EP_ELEC, (long)time(NULL), &mk)) {
                double p = ep_allin(EP_ELEC, mk);
                char pb[64];
                long cs; double ca;
                if (tile && lv_obj_get_width(tile) >= SX(300) &&
                    ep_cheapest(2, &cs, &ca) && cs / 3600 != (long)time(NULL) / 3600) {
                    time_t ct = (time_t)cs; struct tm ctm; localtime_r(&ct, &ctm);
                    snprintf(pb, sizeof pb, tr("€ %.2f per kWh | laagst %02du", "€ %.2f per kWh | lowest %02dh"), p, ctm.tm_hour);
                } else {
                    snprintf(pb, sizeof pb, tr("€ %.2f per kWh", "€ %.2f per kWh"), p);
                }
                /* the watts up by half the price line, the price under them */
                int ph = lv_font_get_line_height(SF(14));
                int wy = g_energy_w_y - ph / 2 - 2;
                if (lbl_energy_w) ui_obj_align(lbl_energy_w, LV_ALIGN_CENTER, 0, wy);
                ui_obj_align(lbl_energy_today, LV_ALIGN_CENTER, 0, wy + g_energy_w_h / 2 + ph / 2 + 2);
                if (settings.language != LANG_EN) { char * d = strchr(pb, '.'); if (d) *d = ','; }
                uint32_t c = THEME_TEXT_DIM;
                if (ep_today_quartiles(&q1, &q3)) {
                    if (p <= q1) c = 0x3ccf7a;
                    else if (p >= q3) c = 0xff9a3c;
                }
                ui_obj_set_style_text_color(lbl_energy_today, lv_color_hex(c), 0);
                ui_label_set_text(lbl_energy_today, pb);
            } else {
                ui_label_set_text(lbl_energy_today, "");
                if (lbl_energy_w) ui_obj_align(lbl_energy_w, LV_ALIGN_CENTER, 0, g_energy_w_y);
            }
        }
        /* Gas used today, under the watts. Was removed (CR10) when it showed
         * the meter total; users missed seeing their gas use here. */
        if (lbl_energy_gas) {
            float g = energy_gas_today_m3();
            if (g >= 0) {
                char gb[40];
                snprintf(gb, sizeof gb, tr("Gas vandaag %.2f m³", "Gas today %.2f m³"), g);
                if (settings.language != LANG_EN) { char * d = strchr(gb, '.'); if (d) *d = ','; }
                ui_label_set_text(lbl_energy_gas, gb);
                ui_obj_clear_flag(lbl_energy_gas, LV_OBJ_FLAG_HIDDEN);
            } else {
                ui_obj_add_flag(lbl_energy_gas, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }
    if (chart && !slot_active) {
        /* Scherm > Verbruik > "Uurbalken in de Energie-tegel" (energy_tile_bars): off = no bars, the
         * watts and the price stand alone (on a low tile the band sat right under the watts) */
        if (settings.energy_tile_bars) {
            if (lv_obj_has_flag(chart, LV_OBJ_FLAG_HIDDEN)) ui_obj_clear_flag(chart, LV_OBJ_FLAG_HIDDEN);
            hb_fit_below(chart, lbl_energy_w, lbl_energy_today, lbl_energy_gas, 36);   /* under the watts and the price, above the gas line */
            hb_refresh(chart);
        } else if (!lv_obj_has_flag(chart, LV_OBJ_FLAG_HIDDEN)) {
            ui_obj_add_flag(chart, LV_OBJ_FLAG_HIDDEN);
        }
    }
    /* NILM transient device label — visible for 10 s after a step-change event */
    if (lbl_nilm_event) {
        if (settings.energy_nilm_label && meter_state.nilm_event_ts &&
            time(NULL) - (time_t)meter_state.nilm_event_ts < 10) {
            ui_label_set_text(lbl_nilm_event, meter_state.nilm_device);
            ui_obj_clear_flag(lbl_nilm_event, LV_OBJ_FLAG_HIDDEN);
        } else {
            ui_obj_add_flag(lbl_nilm_event, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void et_slot_own(void) {
    if (chart && settings.energy_tile_bars) ui_obj_clear_flag(chart, LV_OBJ_FLAG_HIDDEN);
    if (lbl_energy_today) ui_obj_clear_flag(lbl_energy_today, LV_OBJ_FLAG_HIDDEN);
    if (lbl_energy_gas) ui_obj_clear_flag(lbl_energy_gas, LV_OBJ_FLAG_HIDDEN);
    if (lbl_energy_w) ui_obj_align(lbl_energy_w, LV_ALIGN_CENTER, 0, g_energy_w_y);
    if (lbl_energy_gas) ui_obj_align(lbl_energy_gas, LV_ALIGN_BOTTOM_LEFT, 0, -4);
}

void et_slot_app(void) {
    if (chart) ui_obj_add_flag(chart, LV_OBJ_FLAG_HIDDEN);            /* an app has the tile */
    if (lbl_energy_today) ui_obj_add_flag(lbl_energy_today, LV_OBJ_FLAG_HIDDEN);
    if (lbl_nilm_event) ui_obj_add_flag(lbl_nilm_event, LV_OBJ_FLAG_HIDDEN);
    if (lbl_energy_w) ui_obj_align(lbl_energy_w, LV_ALIGN_CENTER, 0, -10);
    if (lbl_energy_gas) ui_obj_align(lbl_energy_gas, LV_ALIGN_BOTTOM_MID, 0, -10);
}

void et_tile_forget(void) {
    tile = lbl_energy_w = lbl_energy_gas = lbl_energy_today = lbl_nilm_event = chart = NULL;
}
