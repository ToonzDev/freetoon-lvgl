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
#include "home_internal.h"   /* fit_font */
#include "hourbars.h"        /* today per hour, behind the watts */
#include "day_totals.h"      /* today: the house and the panels (#147) */
#include <stdio.h>
#include <string.h>
#include <time.h>

static lv_obj_t * tile;
static lv_obj_t * lbl_energy_w;
static lv_obj_t * lbl_energy_gas;
static lv_obj_t * lbl_energy_today;
static lv_obj_t * lbl_energy_tot;    /* "Vandaag: huis 8,4 kWh, zon 5,1 kWh" (energy_tile_totals) */
static lv_obj_t * lbl_title;
static lv_obj_t * lbl_nilm_event;
static lv_obj_t * chart;            /* today per hour: use up, production down (hourbars.c) */
static int        g_energy_w_y;      /* the watts' y offset from the tile centre */
static int        g_energy_w_h;      /* line height of the watts' font, px */
static const lv_font_t * g_energy_font;   /* the watts' font (a text such as "Initialiseren..." gets a smaller one) */
static int        g_no_bars;         /* today's totals took the hour bars' room */

/* Today's totals (day_totals.h) in the longest form that fits in w px; 0 = nothing known, or no form fits. */
static int totals_text(char * out, size_t n, int w) {
    day_totals_t t;
    day_totals_get(&t);
    char form[2][80];
    int nf = 0;
    if (t.house_kwh >= 0 && t.sun_kwh >= 0) {
        snprintf(form[0], sizeof form[0], tr("Vandaag: huis %.1f kWh, zon %.1f kWh", "Today: home %.1f kWh, sun %.1f kWh"), t.house_kwh, t.sun_kwh);
        snprintf(form[1], sizeof form[1], tr("Huis %.1f | zon %.1f kWh", "Home %.1f | sun %.1f kWh"), t.house_kwh, t.sun_kwh);
        nf = 2;
    } else if (t.sun_kwh >= 0) {
        snprintf(form[0], sizeof form[0], tr("Zon vandaag %.1f kWh", "Sun today %.1f kWh"), t.sun_kwh);
        nf = 1;
    }
    for (int i = 0; i < nf; i++) {
        if (settings.language != LANG_EN) for (char * c = form[i]; (c = strchr(c, '.')); ) *c = ',';
        if (lv_txt_get_width(form[i], (uint32_t)strlen(form[i]), SF(14), 0, LV_TEXT_FLAG_NONE) <= w) {
            snprintf(out, n, "%s", form[i]);
            return 1;
        }
    }
    return 0;
}

/* The watts, the price under them (when there is one) and today's totals under those (when there is room): the watts
 * go up by half of what is under them. The totals are left out when they would touch the gas line or the title. */
static void place_lines(void) {
    if (!lbl_energy_w || !tile) return;
    int lh = lv_font_get_line_height(SF(14));
    int price = lbl_energy_today && lv_label_get_text(lbl_energy_today)[0];
    int wy = g_energy_w_y - (price ? lh / 2 + 2 : 0);
    int y = wy + g_energy_w_h / 2 + 2;                                  /* the next line's top, from the tile's centre */
    int py = y + lh / 2;
    if (lbl_energy_tot) {
        char b[80];
        /* not under "Initialiseren..." / "P1 offline"; centred, so it may use 6 px of the padding on each side */
        int show = settings.energy_tile_totals && energy_connected() && totals_text(b, sizeof b, lv_obj_get_content_width(tile) + 12);
        if (show) {
            lv_obj_update_layout(tile);
            int ch = lv_obj_get_content_height(tile);
            int n = price ? 2 : 1;
            int two = g_energy_w_y - n * (lh / 2 + 1) - 1;
            int low = ch / 2;                                           /* the lowest row the lines may use */
            if (lbl_energy_gas && !lv_obj_has_flag(lbl_energy_gas, LV_OBJ_FLAG_HIDDEN) && lv_label_get_text(lbl_energy_gas)[0])
                low -= lv_font_get_line_height(lv_obj_get_style_text_font(lbl_energy_gas, 0)) + 4;
            int most = low - n * lh - 2 - g_energy_w_h / 2;             /* the lowest line just clear of the gas line */
            /* under the title, and under the round buttons at the top right of the screen (up to four, to y 58:
             * screen_home.c); the digits start about a fifth of the line below its top */
            int top = lbl_title ? lv_obj_get_y(lbl_title) + lv_obj_get_height(lbl_title) : 0;
            lv_area_t c;
            lv_obj_get_content_coords(tile, &c);
            if (c.y1 + top < 58 && (c.x1 + c.x2 + lv_obj_get_width(lbl_energy_w)) / 2 > DISP_HOR - 240) top = 58 - c.y1;
            int least = top - ch / 2 + g_energy_w_h / 2 - g_energy_w_h / 5;
            show = least <= most;
            two = two > most ? most : two < least ? least : two;
            if (show) {
                wy = two;
                y = wy + g_energy_w_h / 2 + 2;
                py = y + lh / 2;
                ui_obj_align(lbl_energy_tot, LV_ALIGN_CENTER, 0, y + (n - 1) * lh + lh / 2);
                ui_label_set_text(lbl_energy_tot, b);
            }
        }
        if (show) ui_obj_clear_flag(lbl_energy_tot, LV_OBJ_FLAG_HIDDEN);
        else      ui_obj_add_flag(lbl_energy_tot, LV_OBJ_FLAG_HIDDEN);
    }
    ui_obj_align(lbl_energy_w, LV_ALIGN_CENTER, 0, wy);
    if (price) ui_obj_align(lbl_energy_today, LV_ALIGN_CENTER, 0, py);
}

void et_tile_build(lv_obj_t * t, lv_obj_t * title, int ew, int eh, lv_obj_t ** main_out, lv_obj_t ** sub_out) {
    tile = t;
    lbl_title = title;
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
    /* a narrow tile (2 columns) cannot hold the big digits: step down until "9999 W" fits the tile's inside */
    {
        const lv_font_t * steps[3] = { SF(64), SF(48), SF(28) };
        for (int k = 0; k < 2; k++) {
            lv_point_t sz;
            lv_txt_get_size(&sz, "9999 W", font_ew, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            if (sz.x <= ew - 20) break;
            for (int j = 0; j < 2; j++) if (font_ew == steps[j]) { font_ew = steps[j + 1]; break; }
        }
    }

    g_energy_font = font_ew;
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

    lbl_energy_tot = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_energy_tot, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_energy_tot, SF(14), 0);
    ui_label_set_text(lbl_energy_tot, "");
    ui_obj_add_flag(lbl_energy_tot, LV_OBJ_FLAG_HIDDEN);        /* placed at refresh: place_lines() */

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
            if (energy_connected()) {
                ui_obj_set_style_text_font(lbl_energy_w, g_energy_font, 0);
                ui_label_set_text_fmt(lbl_energy_w, "%.0f W", energy_power_w());
            } else {                                /* a text, too wide in the size of the watts */
                const char * t = energy_offline_label();
                fit_font(lbl_energy_w, t, lv_obj_get_content_width(tile), 28 * DISP_VER / DESIGN_VER);
                ui_label_set_text(lbl_energy_w, t);
            }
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
                ui_label_set_text(lbl_energy_gas, "");       /* et_slot_own() shows the label again: empty = no line */
                ui_obj_add_flag(lbl_energy_gas, LV_OBJ_FLAG_HIDDEN);
            }
        }
        place_lines();
    }
    if (chart && !slot_active) {
        /* Scherm > Verbruik > "Uurbalken in de Energie-tegel" (energy_tile_bars): off = no bars, the
         * watts and the price stand alone (on a low tile the band sat right under the watts) */
        if (settings.energy_tile_bars) {
            /* under the watts, the price and the totals, above the gas line; with the totals on a low tile there is
             * no room left: then no bars, they would run through that text */
            int tot = lbl_energy_tot && !lv_obj_has_flag(lbl_energy_tot, LV_OBJ_FLAG_HIDDEN);
            int room = hb_fit_below(chart, lbl_energy_w, tot ? lbl_energy_tot : lbl_energy_today, lbl_energy_gas, 36);
            g_no_bars = tot && room < 12;
            if (g_no_bars) ui_obj_add_flag(chart, LV_OBJ_FLAG_HIDDEN);
            else {
                ui_obj_clear_flag(chart, LV_OBJ_FLAG_HIDDEN);
                hb_refresh(chart);
            }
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
    if (chart && settings.energy_tile_bars && !g_no_bars) ui_obj_clear_flag(chart, LV_OBJ_FLAG_HIDDEN);
    if (lbl_energy_today) ui_obj_clear_flag(lbl_energy_today, LV_OBJ_FLAG_HIDDEN);
    if (lbl_energy_gas) ui_obj_clear_flag(lbl_energy_gas, LV_OBJ_FLAG_HIDDEN);
    if (lbl_energy_gas) ui_obj_align(lbl_energy_gas, LV_ALIGN_BOTTOM_LEFT, 0, -4);
    place_lines();
}

void et_slot_app(void) {
    if (chart) ui_obj_add_flag(chart, LV_OBJ_FLAG_HIDDEN);            /* an app has the tile */
    if (lbl_energy_today) ui_obj_add_flag(lbl_energy_today, LV_OBJ_FLAG_HIDDEN);
    if (lbl_energy_tot) ui_obj_add_flag(lbl_energy_tot, LV_OBJ_FLAG_HIDDEN);
    if (lbl_nilm_event) ui_obj_add_flag(lbl_nilm_event, LV_OBJ_FLAG_HIDDEN);
    if (lbl_energy_w) ui_obj_align(lbl_energy_w, LV_ALIGN_CENTER, 0, -10);
    if (lbl_energy_gas) ui_obj_align(lbl_energy_gas, LV_ALIGN_BOTTOM_MID, 0, -10);
}

/* A preview of the tile for the "Tegel toevoegen" window (tile_preview.c); w x h is the size the tile will have.
 * Leaves the home tile's widgets and numbers alone. */
void et_tile_preview(lv_obj_t * t, lv_obj_t * title, int w, int h) {
    lv_obj_t * s_tile = tile, * s_w = lbl_energy_w, * s_gas = lbl_energy_gas, * s_today = lbl_energy_today,
             * s_tot = lbl_energy_tot, * s_title = lbl_title, * s_nilm = lbl_nilm_event, * s_chart = chart;
    int s_y = g_energy_w_y, s_h = g_energy_w_h, s_nb = g_no_bars;
    const lv_font_t * s_font = g_energy_font;
    et_tile_build(t, title, w, h, NULL, NULL);
    et_tile_update(0);
    tile = s_tile; lbl_energy_w = s_w; lbl_energy_gas = s_gas; lbl_energy_today = s_today;
    lbl_energy_tot = s_tot; lbl_title = s_title; lbl_nilm_event = s_nilm; chart = s_chart;
    g_energy_w_y = s_y; g_energy_w_h = s_h; g_no_bars = s_nb; g_energy_font = s_font;
}

void et_tile_forget(void) {
    tile = lbl_title = lbl_energy_w = lbl_energy_gas = lbl_energy_today = lbl_energy_tot = lbl_nilm_event = chart = NULL;
}

#ifdef SIM
/* home-switch-test: the big line's text and whether it stays inside the tile */
const char * et_sim_big(int * fits) {
    if (!lbl_energy_w || !tile) return "";
    lv_obj_update_layout(tile);
    lv_area_t a, c;
    lv_obj_get_coords(lbl_energy_w, &a);
    lv_obj_get_content_coords(tile, &c);
    *fits = a.x1 >= c.x1 && a.x2 <= c.x2;
    return lv_label_get_text(lbl_energy_w);
}
#endif
