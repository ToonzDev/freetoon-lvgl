/*
 * Dim/ambient screen: shared helpers (fonts, centring, flame, forecast strip) for the
 * dim grid screen in screen_dim_grid.c, and screen_dim_create() which opens it.
 */
#include "screens.h"
#include "ui_style.h"
#include "flame_anim.h"
#include "ui_lazy.h"
#include "display.h"
#include "i18n.h"
#include "boxtalk.h"
#include "settings.h"
#include "homewizard.h"
#include "energy.h"
#include "homeassistant.h"
#include "packages.h"
#include "weather.h"
#include "wastecollection.h"
#include "ventilation.h"
#include "meteradapter.h"   /* meter_state — for the restored dim energy bar */
#include "icons.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

LV_FONT_DECLARE(lv_font_montserrat_96_custom);


/* ---- radiator+flame glyph: tint and fill follow the modulation ------------
 * Tint: 8 steps. Step 8 is the red of the hot-water tap (0xff5544); lower steps
 * fade towards a dark red, so "more red" = "more heat". An OpenTherm boiler
 * reports its modulation: >0..12.5 % is step 1, ..25 % step 2, ... ..100 %
 * step 8; 0 % while burning (minimum fire, or no modulation data) is step 1.
 * Burner off hides the glyph. An on/off boiler has no modulation: firing =
 * full red and a full flame.
 * Fill: the flame left of the radiator also fills from the bottom with
 * the modulation percentage, in the full red. The part of the drop that is not
 * filled is always the step-1 red. */
#define DIM_FLAME_STEPS 8
#define DIM_FLAME_RED   UI_FLAME      /* = the hot-water tap's red */
/* The flame in icon_radiator (32x28): columns 0..10, rows 1..25, + its bottom
 * edge in row 26 (always lit). */
#define DIM_FLAME_W     11
#define DIM_FLAME_Y0    1
#define DIM_FLAME_ROWS  25      /* the flame itself; the edge row below it is always lit */
#define DIM_FLAME_STEM  1

static uint32_t dim_flame_color(int step) {
    /* step 0: a warm dark red that still shows on the dimmed backlight
     * (user request: was 0x6a2018, dull at low modulation; step 1, minimum
     * fire, is now about 0xc0402f) */
    const int r0 = 0xb7, g0 = 0x3d, b0 = 0x2c;
    const int r1 = 0xff, g1 = 0x55, b1 = 0x44;      /* step 8: DIM_FLAME_RED, the tap's red */
    int r = r0 + (r1 - r0) * step / DIM_FLAME_STEPS;
    int g = g0 + (g1 - g0) * step / DIM_FLAME_STEPS;
    int b = b0 + (b1 - b0) * step / DIM_FLAME_STEPS;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

/* Two clipped copies of the glyph, children of it (so they move and hide with
 * it), created on first use:
 *   child 0: the whole drop in the step-1 red - the "not filled" part of the
 *            drop is always this colour, whatever the tint of the radiator;
 *   child 1: the filled part, in the full red, growing from the bottom. */
static lv_obj_t * dim_flame_copy(lv_obj_t * img, int idx, uint32_t color) {
    lv_obj_t * clip = lv_obj_get_child(img, idx);
    if (clip) return clip;
    clip = lv_obj_create(img);
    lv_obj_remove_style_all(clip);
    lv_obj_clear_flag(clip, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_width(clip, DIM_FLAME_W);
    lv_obj_t * in = lv_img_create(clip);
    lv_img_set_src(in, &icon_radiator);
    lv_img_set_zoom(in, 256);
    lv_obj_set_style_img_recolor(in, lv_color_hex(color), 0);
    lv_obj_set_style_img_recolor_opa(in, 255, 0);
    lv_obj_clear_flag(in, LV_OBJ_FLAG_CLICKABLE);
    return clip;
}

void dim_flame_apply(lv_obj_t * img) {
    if (!img) return;
    int step = 0;
    int fill_rows = 0;
    if (toon_state.burner_on) {
        if (toon_state.boiler_type == 0) {              /* OpenTherm: follow the modulation */
            /* 0 % relative modulation while burning = minimum fire (and
             * boilers/adapters without modulation data always report 0):
             * still show the glyph at step 1 with a minimal fill. */
            float mod = toon_state.modulation_level;
            if (mod < 0.0f) mod = 0.0f;
            if (mod > 100.0f) mod = 100.0f;
            step = (int)((mod * DIM_FLAME_STEPS + 99.999f) / 100.0f);   /* ceil(mod / 12.5) */
            if (step < 1) step = 1;
            fill_rows = (int)(mod * DIM_FLAME_ROWS / 100.0f + 0.5f);
            if (fill_rows < 1) fill_rows = 1;           /* burning always shows something */
        } else {
            step = DIM_FLAME_STEPS;                     /* on/off boiler: firing = full red */
            fill_rows = DIM_FLAME_ROWS;
        }
    }
    if (step <= 0) {
        ui_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    ui_obj_set_style_img_recolor(img, lv_color_hex(dim_flame_color(step)), 0);

    /* the whole drop in the step-1 red (the unfilled part) ... */
    lv_obj_t * base = dim_flame_copy(img, 0, dim_flame_color(1));
    lv_obj_set_pos(base, 0, DIM_FLAME_Y0);
    lv_obj_set_height(base, DIM_FLAME_ROWS + DIM_FLAME_STEM);
    lv_obj_t * bin = lv_obj_get_child(base, 0);
    if (bin) lv_obj_set_pos(bin, 0, -DIM_FLAME_Y0);
    /* ... and the filled part in the full red on top of it, from the bottom */
    lv_obj_t * clip = dim_flame_copy(img, 1, DIM_FLAME_RED);
    int top = DIM_FLAME_Y0 + DIM_FLAME_ROWS - fill_rows;
    lv_obj_set_pos(clip, 0, top);
    lv_obj_set_height(clip, fill_rows + DIM_FLAME_STEM);
    lv_obj_t * in = lv_obj_get_child(clip, 0);
    if (in) lv_obj_set_pos(in, 0, -top);                   /* keep the copy aligned with the glyph */
    ui_obj_clear_flag(img, LV_OBJ_FLAG_HIDDEN);
}

/* "8.4°" when it fits max_w in the label's font, else "8°" (also when that
 * does not fit either). */
void dim_set_outside_temp(lv_obj_t * lbl, float t, lv_coord_t max_w) {
    static const char * const fmts[] = { "%.1f°", "%.0f°" };
    const lv_font_t * f = lv_obj_get_style_text_font(lbl, LV_PART_MAIN);
    char b[24] = "";
    for (size_t i = 0; i < sizeof fmts / sizeof fmts[0]; i++) {
        snprintf(b, sizeof b, fmts[i], t);
        lv_point_t sz;
        lv_txt_get_size(&sz, b, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (sz.x <= max_w) break;
    }
    ui_label_set_text(lbl, b);
}

/* The forecast strip: one generic weather block per day (wxblock.c), the side
 * layout without wind: native 40 px icon in a lighter tint, weekday and the
 * day temperature next to it. */
wxb_t * dim_fc_build(lv_obj_t * parent, int x, int y, int col_w, int h) {
    return wxb_create(parent, x, y, col_w, h, WXB_SIDE,
                      WXB_NO_WIND | WXB_ICON_DIM | WXB_SMALL_ICON | WXB_DIM);
}

void dim_fc_paint_strip(wxb_t ** blk, int n) {
    /* With "Ook nachttemperatuur" one choice for all days: "max/min" in the big
     * font when every day fits next to the icon, else in a smaller font, else
     * the day temperature only (#76). The same fonts for every column. */
    const lv_font_t * big = SF(28), * small = SF(22), * f = big;
    int both = 0;
    if (settings.dim_fc_min && settings.show_dim_weather) {
        int fit_big = 1, fit_small = 1, any = 0;
        for (int i = 0; i < n && i < weather_state.day_count; i++) {
            if (!blk[i]) continue;
            const weather_day_t * d = &weather_state.days[i];
            char plain[24];
            snprintf(plain, sizeof plain, "%.0f\xc2\xb0/%.0f\xc2\xb0", d->max_temp, d->min_temp);
            int room = blk[i]->w - 40 - SX(10) - SX(6);
            lv_point_t sz;
            lv_txt_get_size(&sz, plain, big, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            if (sz.x > room) fit_big = 0;
            lv_txt_get_size(&sz, plain, small, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            if (sz.x > room) fit_small = 0;
            any = 1;
        }
        if (any && fit_big)        { both = 1; f = big; }
        else if (any && fit_small) { both = 1; f = small; }
    }
    for (int i = 0; i < n; i++) {
        if (!blk[i]) continue;
        blk[i]->force_ft = f;                 /* the day label is always SF(24) */
        blk[i]->force_fl = SF(24);
        wxb_data_t d;
        memset(&d, 0, sizeof d);
        d.temp = d.temp2 = WXB_NO_TEMP;
        d.wind_bft = -1;
        if (settings.show_dim_weather && i < weather_state.day_count) {
            const weather_day_t * dd = &weather_state.days[i];
            snprintf(d.label, sizeof d.label, "%.*s", (int)strcspn(dd->day, " "), dd->day);   /* "Zo 15-11" -> "Zo" */
            d.temp = dd->max_temp;
            if (both) d.temp2 = dd->min_temp;
            snprintf(d.icon, sizeof d.icon, "%s", dd->icon);
        }
        wxb_set(blk[i], &d);
    }
}

/* Big dim readouts (clock, indoor + outdoor temperature): Montserrat Bold by
 * default, or the original thin Montserrat Regular at the same size when
 * Instellingen -> Scherm -> "Dunne letters op dimscherm" is on. Shared with
 * screen_dim_grid.c. */
const lv_font_t * dim_big_font(void) {
    const lv_font_t * f = SF(96);
    if (!settings.dim_thin_font) return f;
    if (f == &lv_font_montserrat_96_custom) return &lv_font_montserrat_96_thin;
    if (f == &lv_font_montserrat_76_bold)   return &lv_font_montserrat_76_thin;
    return f;
}

const lv_font_t * dim_unit_font(void) {
    /* Toon 1 (96 px digits) 56 px, Toon 2 (116 px digits) 72 px: the same
     * share of the digit height on both (the thermostat screen's "°C"). */
    return DISP_VER < 600 ? &lv_font_montserrat_56_unit : &lv_font_montserrat_72_unit;
}

lv_coord_t dim_unit_dy(const lv_font_t * big, const lv_font_t * unit) {
    lv_font_glyph_dsc_t gb, gu;
    if (!lv_font_get_glyph_dsc(big, &gb, '0', 0) || !lv_font_get_glyph_dsc(unit, &gu, 'C', 0)) return 0;
    int top_big  = big->line_height  - big->base_line  - (gb.ofs_y + gb.box_h);
    int top_unit = unit->line_height - unit->base_line - (gu.ofs_y + gu.box_h);
    return (lv_coord_t)(top_big - top_unit);
}

lv_coord_t dim_txt_ink(const char * t, const lv_font_t * f, lv_coord_t * l, lv_coord_t * r) {
    lv_coord_t x = 0, lo = LV_COORD_MAX, hi = -LV_COORD_MAX;
    uint32_t i = 0;
    uint32_t c = t ? _lv_txt_encoded_next(t, &i) : 0;
    while (c) {
        uint32_t next = _lv_txt_encoded_next(t, &i);
        lv_font_glyph_dsc_t g;
        if (lv_font_get_glyph_dsc(f, &g, c, next)) {   /* adv_w includes kerning with `next` */
            if (g.box_w > 0) {
                if (x + g.ofs_x < lo) lo = x + g.ofs_x;
                if (x + g.ofs_x + g.box_w > hi) hi = x + g.ofs_x + g.box_w;
            }
            x += g.adv_w;
        }
        c = next;
    }
    if (lo > hi) { lo = 0; hi = x; }   /* no ink (spaces only): the whole width */
    if (l) *l = lo;
    if (r) *r = hi;
    return x;
}

lv_coord_t dim_ink_center_dx(const char * t, const lv_font_t * f) {
    lv_coord_t l, r;
    lv_coord_t w = dim_txt_ink(t, f, &l, &r);
    return w / 2 - (l + r) / 2;
}

lv_coord_t dim_clock_colon_dx(lv_obj_t * h, lv_obj_t * m) {
    if (!settings.dim_center_width) return 0;      /* the colon stays on the centre line */
    lv_coord_t hl, mr, dummy;
    lv_coord_t wh = dim_txt_ink(lv_label_get_text(h), lv_obj_get_style_text_font(h, LV_PART_MAIN), &hl, &dummy);
    dim_txt_ink(lv_label_get_text(m), lv_obj_get_style_text_font(m, LV_PART_MAIN), &dummy, &mr);
    /* the ink runs from (colon centre - colon/2 - gap - wh + hl) to
     * (colon centre + colon/2 + gap + mr): its middle is colon centre +
     * (mr - wh + hl) / 2, so the colon moves by the opposite */
    return (wh - hl - mr) / 2;
}

/* x shift that puts the '.' of a centre-aligned label on the centre line, so
 * the label does not move sideways when a digit changes; 0 without a '.'. */
lv_coord_t dim_dot_center_dx(lv_obj_t * lbl) {
    const char * t = lv_label_get_text(lbl);
    const char * dot = t ? strchr(t, '.') : NULL;
    if (!dot) return 0;
    const lv_font_t * f = lv_obj_get_style_text_font(lbl, LV_PART_MAIN);
    char pre[16];
    size_t k = (size_t)(dot - t);
    if (k >= sizeof pre) return 0;
    memcpy(pre, t, k); pre[k] = 0;
    lv_point_t s_all, s_pre, s_dot;
    lv_txt_get_size(&s_all, t, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_txt_get_size(&s_pre, pre, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_txt_get_size(&s_dot, ".", f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return s_all.x / 2 - (s_pre.x + s_dot.x / 2);
}

/* x shift that puts the ink of the digits of a centre-aligned label on the
 * centre line. A trailing "°" is left out of the ink: it hangs outside, as
 * the eye centres the number, not the degree sign. */
lv_coord_t dim_temp_center_dx(lv_obj_t * lbl) {
    const char * t = lv_label_get_text(lbl);
    const lv_font_t * f = lv_obj_get_style_text_font(lbl, LV_PART_MAIN);
    char num[16];
    snprintf(num, sizeof num, "%s", t ? t : "");
    char * deg = strstr(num, "°");
    if (deg) *deg = 0;
    lv_coord_t l, r;
    dim_txt_ink(num, f, &l, &r);
    lv_point_t all;
    lv_txt_get_size(&all, t ? t : "", f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return all.x / 2 - (l + r) / 2;
}

/* The dim screen is the grid dim (screen_dim_grid.c): its blocks are placed by the
 * dim layout, whose defaults match the former fixed dim screen. */
lv_obj_t * screen_dim_create(void) {
    return screen_dim_grid_create();
}
