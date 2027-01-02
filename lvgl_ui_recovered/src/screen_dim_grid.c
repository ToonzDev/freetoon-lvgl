/*
 * Dim/ambient screen — the screen shown while idle: a black background with
 * a large clock, the indoor temperature and setpoint, and the blocks of the
 * "Dim indeling" (weather, forecast, waste, family, vent, energy, agenda,
 * rain, ...) each at its own grid cell (g_dim_blocks, layout.c). Muted
 * colours and small icons; with "Thema ook op dimscherm" each block also gets
 * a tile in the theme's colours. Tap anywhere to wake.
 */
#include "screens.h"
#include "inbox.h"          /* inbox_unread: the envelope */
#include "ui_style.h"
#include "theme.h"          /* "Thema ook op dimscherm" */
#include "wxblock.h"
#include "flame_anim.h"
#include "radar_view.h"
#include "ui_lazy.h"
#include "display.h"
#include "i18n.h"
#include "boxtalk.h"
#include "settings.h"
#include "homewizard.h"
#include "day_avg.h"
#include "day_totals.h"
#include "dim_prices.h"
#include "energy.h"
#include "homeassistant.h"
#include "packages.h"
#include "weather.h"
#include "wastecollection.h"
#include "ventilation.h"
#include "calendar.h"
#include "meteradapter.h"   /* meter_state — for the restored dim energy bar */
#include "layout.h"         /* customizable dim block layout (g_dim_blocks) */
#include "clock_studio.h"    /* Klok Studio dim block (#55) */
#include "icons.h"
#include "wasteicon.h"
#include "buienradar_rain.h"
#include "rain_graph.h"
#include "tile_slots.h"      /* Integratie block: an app's tile value */
#include "tile_ext.h"
#include "tile_climate.h"    /* cl_air_text() */
#include "wallpaper.h"
#include "tile_app.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

LV_FONT_DECLARE(lv_font_montserrat_96_custom);

static lv_obj_t * scr_root = NULL;
static lv_obj_t * lbl_clock_h = NULL;
static lv_obj_t * lbl_clock_m = NULL;
static lv_obj_t * lbl_clock_colon = NULL;   /* pulsing ":" overlay */
static lv_obj_t * bx_clock_box = NULL;      /* the clock's dim block */
static int clock_gap = 8;                   /* px between the colon and the digits */
static lv_obj_t * lbl_date;
static lv_obj_t * lbl_temp;
static lv_obj_t * lbl_setpoint;
static lv_obj_t * lbl_program;
static lv_obj_t * lbl_metrics;     /* TVOC / eCO2 / CH-water-pressure row */
static lv_obj_t * lbl_burner;      /* "90 C" when CH, hidden otherwise */
static lv_obj_t * dim_img_flame;   /* CH flame — paired with lbl_burner */
static lv_obj_t * dim_img_faucet;  /* DHW faucet — visible only on dhw_on */
static lv_obj_t * dim_img_drop;    /* paired water-drop next to the faucet */
static wxn_t * dim_wxn = NULL;           /* the weather block (wxblock.c) */
static lv_obj_t * waste_icon = NULL;
static lv_obj_t * waste_icon_2 = NULL;   /* 2nd bin shown when same day has 2 types */
static lv_obj_t * lbl_waste = NULL;
static int waste_box_w = 0;                 /* width of the waste block, so two icons can shrink to fit */
static lv_obj_t * waste_box_ptr = NULL;
static wxb_t * dim_fc_blk[WEATHER_FORECAST_DAYS];
/* Life360 — two lines stacked top-right in the FAMILY block. */
static lv_obj_t * dim_lbl_life360_a = NULL;
static lv_obj_t * dim_lbl_life360_b   = NULL;
#define MAX_DIM_AGENDA_ROWS 12
static lv_obj_t * dim_lbl_agenda_time[MAX_DIM_AGENDA_ROWS] = {0};
static lv_obj_t * dim_lbl_agenda_title[MAX_DIM_AGENDA_ROWS] = {0};
static int        dim_agenda_row_count = 0;

/* Buienradar rain forecast block (DB_RAINFALL): one reusable rain_graph block */
static rg_t * dim_rain_rg = NULL;
static lv_obj_t * dim_vent_fan  = NULL;   /* spinning fan icon */
static lv_obj_t * dim_vent_lbl  = NULL;   /* the mode word, big ("Laag") */
static lv_obj_t * dim_vent_sub  = NULL;   /* "31%" (+ minutes of a timer), small and dark under it */
static int        dim_vent_bw = 0, dim_vent_bh = 0;   /* the block's size */
static lv_obj_t * dim_img_water = NULL;   /* drop icon, visible while pouring */
static lv_obj_t * dim_lbl_water = NULL;   /* "1.4 L/m" / "+1.4 L" */
static int        dim_vent_period_ms = 0; /* current spin animation period */
static lv_timer_t * refresh_timer = NULL;

/* ---- customizable dim layout ------------------------------------------------
 * Each block (clock, date, weather, waste, family, vent, thermo, forecast, ...)
 * renders its widgets INSIDE a transparent container placed at its grid cell
 * (dim_box()), and its content is laid out relative to that container. So what
 * the "Dim indeling" editor shows (a labelled rectangle per cell) is exactly
 * where the block's content lands — true WYSIWYG. */
/* "Thema ook op dimscherm" (settings.dim_theme): a tile behind each block, in the
 * colour its home tile has (Kleurrijk: each its own; the other dark themes: the
 * card colour), on the theme's background. A separate object behind the block,
 * a few px in from the cell, so neighbouring blocks do not touch and the block's
 * own content keeps its place. Hidden while the option is off (then the screen
 * is black, as always). Applied on every load of the dim screen. */
static lv_obj_t * s_dim_panel[DB_COUNT];
static uint32_t dim_block_accent(int id) {
    switch (id) {
    case DB_THERMO: case DB_BOILER: return 0xff7a3d;   /* the home thermostat tile */
    case DB_DIAL:                   return 0x3b6fb0;
    case DB_WEATHER:                return 0x4488aa;
    case DB_FORECAST:               return 0x2f8fff;
    case DB_RAINFALL:               return 0x2fb5d8;
    case DB_RADAR:                  return 0x3a77aa;
    case DB_WASTE:                  return 0x88dd66;
    case DB_FAMILY:                 return 0xff8866;
    case DB_VENT:                   return 0x66bbdd;
    case DB_ENERGY: case DB_EDAY: case DB_PRICES: return 0xaa77ff;
    case DB_GAS:                    return 0xff9f43;
    case DB_SOLAR: case DB_SDAY:    return 0xffc53d;
    case DB_WATER:                  return 0x44aaff;
    case DB_CLOCK: case DB_DATE: case DB_CLOCKSTUDIO: return 0x5b6cff;
    case DB_AGENDA:                 return 0x4477cc;
    case DB_CLIMATE:                return 0x4fb3a9;
    default:                        return 0x778899;
    }
}
/* The photo behind the blocks (#165). */
static lv_obj_t * dim_wall;
/* The grey of the small captions: lighter over a photo, where the dark grey would fade away. */
static uint32_t dim_grey(void) { return wallpaper_img() ? 0xc6ced6 : 0x8a96a3; }
static void dim_wall_update(void) {
    const lv_img_dsc_t * im = wallpaper_img();
    if (!im) { ui_obj_add_flag(dim_wall, LV_OBJ_FLAG_HIDDEN); return; }
    lv_img_set_src(dim_wall, im);
    ui_obj_clear_flag(dim_wall, LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(dim_wall);
}
static int dim_theme_on(void) {
    return settings.dim_theme && theme_index() != UI_THEME_LIGHT;   /* Licht: the text is light */
}
static void dim_theme_apply(void) {
    if (!scr_root) return;
    int on = dim_theme_on();
    if (dim_vent_sub) ui_obj_set_style_text_color(dim_vent_sub, lv_color_hex(wallpaper_img() ? dim_grey() : 0x787878), 0);
    ui_obj_set_style_bg_color(scr_root, lv_color_hex(on ? THEME_BG : 0x000000), 0);
    for (int id = 0; id < DB_COUNT; id++) {
        lv_obj_t * p = s_dim_panel[id];
        if (!p) continue;
        if (!on || !g_dim_blocks[id].visible) { ui_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN); continue; }
        uint32_t a = dim_block_accent(id);
        ui_obj_set_style_bg_opa(p, wallpaper_img() ? LV_OPA_60 : LV_OPA_COVER, 0);   /* the photo shows through */
        ui_obj_set_style_bg_color(p, lv_color_hex(theme_tile_bg(a)), 0);
        if (theme_is_colorful()) {
            lv_obj_set_style_bg_grad_color(p, lv_color_hex(theme_tile_bg_bottom(a)), 0);
            lv_obj_set_style_bg_grad_dir(p, LV_GRAD_DIR_VER, 0);
        } else {
            lv_obj_set_style_bg_grad_dir(p, LV_GRAD_DIR_NONE, 0);
        }
        ui_obj_clear_flag(p, LV_OBJ_FLAG_HIDDEN);
    }
    if (dim_rain_rg) rg_set_bg(dim_rain_rg, on ? theme_tile_bg(dim_block_accent(DB_RAINFALL)) : 0x000000);
}

static lv_obj_t * dim_box(int id, int * ow, int * oh) {
    int x, y, w, h;
    layout_cell_px(g_dim_blocks[id].col, g_dim_blocks[id].row,
                   g_dim_blocks[id].w, g_dim_blocks[id].h, &x, &y, &w, &h);
    {   /* its tile for "Thema ook op dimscherm", behind it (created first) */
        lv_obj_t * p = lv_obj_create(scr_root);
        lv_obj_remove_style_all(p);
        lv_obj_set_pos(p, x + 3, y + 3);
        lv_obj_set_size(p, w - 6, h - 6);
        ui_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(p, 14, 0);
        ui_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        ui_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
        s_dim_panel[id] = p;
    }
    lv_obj_t * c = lv_obj_create(scr_root);
    lv_obj_remove_style_all(c);
    lv_obj_set_pos(c, x, y);
    lv_obj_set_size(c, w, h);
    ui_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLL_CHAIN);
    if (!g_dim_blocks[id].visible) ui_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
    if (ow) *ow = w;
    if (oh) *oh = h;
    return c;
}

/* ---- THERMO block: the indoor temperature ----------------------------------
 * A 6x3 or 6x4 block gets a larger temperature (116 px on Toon 2, 96 px on
 * Toon 1); its digits keep the same bottom line, the extra size grows up. */
static int thermo_big(void) {
    const dim_block_t * b = &g_dim_blocks[DB_THERMO];
    return b->w == 6 && (b->h == 3 || b->h == 4);
}
static const lv_font_t * dim_thermo_font(void) {
    if (!thermo_big()) return dim_big_font();
    if (DISP_VER < 600)
        return settings.dim_thin_font ? &lv_font_montserrat_96_thin : &lv_font_montserrat_96_custom;
    return settings.dim_thin_font ? &lv_font_montserrat_116_thin : &lv_font_montserrat_116_bold;
}
/* Place lbl_temp: 14 px above the block centre for the normal font. With
 * "Klok en temperatuur in het midden" on, the ink of the digits sits on the
 * block's centre line and the "°" hangs outside it (dim_temp_center_dx); off,
 * from 6 columns wide the decimal point is in the middle, so "19.5" and "20.0"
 * do not shift sideways (a narrower block has no room for that). */
static void thermo_place_temp(void) {
    if (!lbl_temp) return;
    const lv_font_t * f = lv_obj_get_style_text_font(lbl_temp, LV_PART_MAIN);
    const lv_font_t * n = dim_big_font();
    /* same baseline as the normal font: its bottom (minus base_line) stays put */
    lv_coord_t dy = -14 + (lv_font_get_line_height(n) / 2 - n->base_line)
                        - (lv_font_get_line_height(f) / 2 - f->base_line);
    /* 2 and 3 rows high: a little higher, so the setpoint line and the icons
     * under it have room */
    int rows = g_dim_blocks[DB_THERMO].h;
    if (rows <= 2) dy -= SY(4);
    else if (rows == 3) dy -= SY(8);
    lv_coord_t dx = settings.dim_center_width ? dim_temp_center_dx(lbl_temp)
                  : g_dim_blocks[DB_THERMO].w >= 6 ? dim_dot_center_dx(lbl_temp) : 0;
    ui_obj_align(lbl_temp, LV_ALIGN_CENTER, dx, dy);
}

/* ---- gridded ENERGY block: power (W) + gas (m³/h) as value + thin bar ----
 * Replaces the old screen-edge VERTICAL bars, which were not part of the grid
 * and so overlapped whatever blocks landed at the edges (vent on the left, the
 * forecast strip at the bottom). Now it's a normal dim block (DB_ENERGY) with
 * two labelled horizontal mini-bars; gated by the existing show_dim_bars toggle.
 * When settings.dim_bars_vertical is on, renders classic Toon segmented vertical bars. */
#define DIM_GRID_NSEG 12
enum { EN_PWR, EN_GAS, EN_SOL, EN_EDAY, EN_SDAY, EN_WATER, EN_N };
typedef struct {
    lv_obj_t * track, * fill, * mark, * lbl;            /* lying: the bar, its line for a normal day, the text */
    int        w;                                       /* width of the track, px */
    lv_obj_t * segs[DIM_GRID_NSEG], * vmark, * vlbl, * vunit;   /* standing */
    int        vy, vh;                                  /* top and height of the segments */
} en_bar_t;
static en_bar_t en_bars[EN_N];
#define DIM_G_FULL_M3H  2.0f        /* gas (m³/h) at a full bar (fixed scale) */

/* The block: a small fan with the mode word big next to it and the speed small under the word,
 * the group centred in the block (a long word such as "Handmatig" is cut to the room left). */
static void dim_vent_place(void) {
    if (!dim_vent_fan || !dim_vent_lbl || !dim_vent_sub || dim_vent_bw <= 0) return;
    const int fan_px = 32, gap = 8;
    lv_obj_set_width(dim_vent_lbl, LV_SIZE_CONTENT);
    lv_obj_set_width(dim_vent_sub, LV_SIZE_CONTENT);
    lv_obj_update_layout(dim_vent_lbl);
    lv_obj_update_layout(dim_vent_sub);
    int tw = lv_obj_get_width(dim_vent_lbl), sw = lv_obj_get_width(dim_vent_sub);
    int room = dim_vent_bw - 4 - fan_px - gap;
    if (tw > room) { tw = room; lv_obj_set_width(dim_vent_lbl, room); }
    int text_w = tw > sw ? tw : sw;
    int x0 = (dim_vent_bw - (fan_px + gap + text_w)) / 2;
    if (x0 < 2) x0 = 2;
    int cy = dim_vent_bh / 2;
    ui_obj_align(dim_vent_fan, LV_ALIGN_TOP_LEFT, x0 + fan_px / 2 - 40, cy - 40);   /* the 80 px box centred on the fan */
    ui_obj_align(dim_vent_lbl, LV_ALIGN_TOP_LEFT, x0 + fan_px + gap, cy - 26);
    ui_obj_align(dim_vent_sub, LV_ALIGN_TOP_LEFT, x0 + fan_px + gap, cy + 4);
}

static void dim_vent_fan_anim_cb(void * obj, int32_t v) {
    /* ~10 fps is plenty for a spinning icon on an idle screen. */
    static uint32_t last;
    ui_img_set_angle_every((lv_obj_t *)obj, v, &last, 100);
}
static void dim_vent_apply_anim(int rpm) {
    if (!dim_vent_fan) return;
    /* Park below 50 rpm. See screen_home.c vent_apply_fan_anim — driving
       off rpm because Itho's ExhFanSpeed is unreliable and its Low/High
       labels are backwards on this unit. */
    if (rpm < 50) {
        if (dim_vent_period_ms == 0) return;
        dim_vent_period_ms = 0;
        lv_anim_del(dim_vent_fan, NULL);
        return;
    }
    /* Same steeper curve as the home tile, mapped onto the CVE's real rpm
       band (~1150 low → ~2700 high) so High visibly spins up. ~1.3 ms/rpm. */
    int period = 2600 - (rpm - 1000) * 13 / 10;
    if (period < 280)  period = 280;
    if (period > 2600) period = 2600;
    /* Hysteresis: every poll the rpm jitters ±1 which would re-spin the
       anim from 0° if we treated each tiny period delta as a change. Only
       restart when the period actually moves > 100 ms. */
    if (abs(period - dim_vent_period_ms) < 100) return;
    dim_vent_period_ms = period;
    lv_anim_del(dim_vent_fan, NULL);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, dim_vent_fan);
    lv_anim_set_exec_cb(&a, dim_vent_fan_anim_cb);
    lv_anim_set_values(&a, 0, 3600);
    lv_anim_set_time(&a, period);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_start(&a);
}

/* One labelled horizontal mini-bar inside the energy block: a dark track with a
 * coloured fill that grows left→right, and a value label beneath it. */
static lv_obj_t * en_make_mark(lv_obj_t * parent, int w, int h, lv_border_side_t sides) {
    lv_obj_t * o = lv_obj_create(parent);               /* white with a dark edge: shows on the track and on a white bar */
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    ui_obj_set_style_bg_color(o, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(0x000000), 0);
    lv_obj_set_style_border_width(o, 1, 0);
    lv_obj_set_style_border_side(o, sides, 0);
    ui_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    return o;
}
static void en_make_bar(lv_obj_t * parent, int w, int y, uint32_t color, en_bar_t * b) {
    lv_obj_t ** track = &b->track, ** fill = &b->fill, ** lbl = &b->lbl;
    b->w = w;
    *track = lv_obj_create(parent);
    lv_obj_remove_style_all(*track);
    lv_obj_set_size(*track, w, 10);
    ui_obj_set_style_bg_color(*track, lv_color_hex(0x223040), 0);
    ui_obj_set_style_bg_opa(*track, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(*track, 5, 0);
    ui_obj_clear_flag(*track, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_align(*track, LV_ALIGN_TOP_LEFT, 4, y);

    *fill = lv_obj_create(*track);
    lv_obj_remove_style_all(*fill);
    lv_obj_set_size(*fill, 0, 10);
    ui_obj_set_style_bg_color(*fill, lv_color_hex(color), 0);
    ui_obj_set_style_bg_opa(*fill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(*fill, 5, 0);
    ui_obj_clear_flag(*fill, LV_OBJ_FLAG_CLICKABLE);
    ui_obj_align(*fill, LV_ALIGN_LEFT_MID, 0, 0);

    *lbl = lv_label_create(parent);
    ui_obj_set_style_text_color(*lbl, lv_color_hex(color), 0);
    ui_obj_set_style_text_font(*lbl, &lv_font_montserrat_18, 0);
    lv_label_set_recolor(*lbl, true);        /* grey bar name before the value */
    ui_label_set_text(*lbl, "");
    ui_obj_align(*lbl, LV_ALIGN_TOP_LEFT, 4, y + 13);
    b->mark = en_make_mark(parent, 4, 16, LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_RIGHT);
    lv_obj_set_pos(b->mark, 4, y - 3);
}
/* Value with the bar's name in grey in front: "Stroom vandaag  4.5 kWh",
 * or the short name ("vandaag") when the long one does not fit the bar. */
static void en_set_bar(en_bar_t * bar, float ratio, const char * txt, const char * name, const char * short_name) {
    lv_obj_t * fill = bar->fill, * lbl = bar->lbl;
    int tw = bar->w;
    if (ratio < 0) ratio = 0;
    if (ratio > 1) ratio = 1;
    int w = (int)(ratio * tw + 0.5f);
    if (ratio > 0 && w < 3) w = 3;
    lv_obj_set_width(fill, w);
    char b[80];
    const char * names[] = { name, short_name, "" };     /* "" = no room: value only */
    for (int i = 0; i < 3; i++) {
        if (names[i][0]) snprintf(b, sizeof b, "#%06x %s#  %s", (unsigned)dim_grey(), names[i], txt);
        else             snprintf(b, sizeof b, "%s", txt);
        lv_point_t sz;
        lv_txt_get_size(&sz, b, lv_obj_get_style_text_font(lbl, LV_PART_MAIN), 0, 0,
                        LV_COORD_MAX, LV_TEXT_FLAG_RECOLOR);
        if (sz.x <= tw) break;
    }
    ui_label_set_text(lbl, b);
}

/* Vertical segmented bars (classic Toon style, en_make_vbar() below): 12 stacked
 * segment rectangles lighting up bottom->top (the lower 7 in the bar's low
 * colour, the rest in its high colour), with a value label underneath. */
/* Largest font from `fonts` (big → small) whose rendering of `sample` fits
 * max_w wide and max_h tall; the last entry when none fits. */
static const lv_font_t * en_pick_font(const lv_font_t * const * fonts, int n,
                                      const char * sample, int max_w, int max_h) {
    for (int i = 0; i < n; i++) {
        lv_point_t sz;
        lv_txt_get_size(&sz, sample, fonts[i], 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (sz.x <= max_w && lv_font_get_line_height(fonts[i]) <= max_h) return fonts[i];
    }
    return fonts[n - 1];
}

/* Fonts and segment size of a vertical bar in a bw x bh block, with top_pad
 * pixels kept free above it. Shared so the top gap can be derived from the
 * 1x3 block's segment height. */
typedef struct {
    const lv_font_t * vfont, * ufont;
    int lbl_total_h, lbl_gap, unit_gap, val_h;
    int with_name;                 /* a grey name line fits under the value */
    int sh, gp;
} en_vbar_geom_t;

static void en_vbar_geom(int bw, int bh, int top_pad, en_vbar_geom_t * g) {
    int is_1col = (DISP_HOR < 1000) ? (bw < 70) : (bw < 90);

    /* Value / unit fonts grow with the block: the largest that fits the block
     * width and about a sixth of its height. A 1-col block shows the value
     * with the unit on a line below; a wider block shows "value unit". */
    static const lv_font_t * const vfonts[] = {
        &lv_font_montserrat_48, &lv_font_montserrat_36, &lv_font_montserrat_28,
        &lv_font_montserrat_24, &lv_font_montserrat_22, &lv_font_montserrat_20,
        &lv_font_montserrat_18, &lv_font_montserrat_14, &lv_font_montserrat_12,
    };
    static const lv_font_t * const ufonts[] = {
        &lv_font_montserrat_24, &lv_font_montserrat_22, &lv_font_montserrat_20,
        &lv_font_montserrat_18, &lv_font_montserrat_14, &lv_font_montserrat_12,
    };
    const int NV = (int)(sizeof vfonts / sizeof vfonts[0]);
    const int NU = (int)(sizeof ufonts / sizeof ufonts[0]);
    int min_vh = is_1col ? ((DISP_VER < 600) ? 16 : 18) : ((DISP_VER < 600) ? 18 : 22);
    int txt_h_budget = bh / 6 > min_vh ? bh / 6 : min_vh;
    g->vfont = en_pick_font(vfonts, NV, is_1col ? "8888" : "88.8 kWh", bw - 4, txt_h_budget);
    /* sized for the longest name ("vandaag") so the name line is not clipped */
    g->ufont = is_1col ? en_pick_font(ufonts, NU, "vandaag", bw - 4, (txt_h_budget * 3) / 4) : NULL;

    g->val_h = lv_font_get_line_height(g->vfont);
    int unit_h = g->ufont ? lv_font_get_line_height(g->ufont) : 0;
    g->unit_gap = g->ufont ? 1 : 0;
    g->lbl_gap = (DISP_VER < 600) ? 3 : 4;
    g->lbl_total_h = g->val_h + g->unit_gap + unit_h;

    /* + one line for the bar's name ("nu", "vandaag", "gas", "zon"), only
     * when the block is tall enough for it next to the smallest segments */
    int name_h = g->ufont ? unit_h : g->val_h;
    g->with_name = bh >= (DIM_GRID_NSEG * 2 + (DIM_GRID_NSEG - 1)) + g->lbl_gap
                         + g->lbl_total_h + name_h + top_pad + 4;
    if (g->with_name) g->lbl_total_h += name_h;

    int avail_th = bh - g->lbl_total_h - g->lbl_gap - top_pad - 4;

    /* Segments fill the free height: 12 segments + 11 gaps. */
    g->gp = avail_th / 60;
    if (g->gp < 1) g->gp = 1;
    if (g->gp > 4) g->gp = 4;
    g->sh = (avail_th - (DIM_GRID_NSEG - 1) * g->gp) / DIM_GRID_NSEG;
    if (g->sh < 2) g->sh = 2;
    if (g->sh > 24) g->sh = 24;
}

/* Fixed gap above every vertical bar, so all bars start at the same distance
 * from the top whatever their block height. */
#define EN_VBAR_TOP_PAD 8
static int en_vbar_top_pad(void) {
    return EN_VBAR_TOP_PAD;
}

static void en_make_vbar(lv_obj_t * parent, int bw, int bh, en_bar_t * b) {
    if (!parent) return;
    lv_obj_t ** segs = b->segs, ** lbl = &b->vlbl, ** unit_lbl = &b->vunit;
    int is_1col = (DISP_HOR < 1000) ? (bw < 70) : (bw < 90);
    int base_sw = (DISP_HOR < 1000) ? (is_1col ? 22 : 26) : (is_1col ? 28 : 34);

    int top_pad = en_vbar_top_pad();
    en_vbar_geom_t g;
    en_vbar_geom(bw, bh, top_pad, &g);
    const lv_font_t * vfont = g.vfont;
    const lv_font_t * ufont = g.ufont;
    int val_h = g.val_h, unit_gap = g.unit_gap, lbl_gap = g.lbl_gap;
    int sh = g.sh, gp = g.gp;
    int with_name = g.with_name;     /* room for the bar-name line (en_set_vbar_color) */

    /* Bar width follows segment height, never narrower than the classic look. */
    int sw = sh * 5;
    /* keep the slim classic look: at most twice the old width */
    int max_sw = base_sw * 2;
    if (sw > max_sw) sw = max_sw;
    if (sw < base_sw) sw = base_sw;
    if (sw > bw - 8) sw = bw - 8 > 8 ? bw - 8 : 8;

    int th = DIM_GRID_NSEG * sh + (DIM_GRID_NSEG - 1) * gp;
    /* Same top gap for every bar; rounding leftovers go below the label. */
    int y0 = top_pad;
    int x0 = (bw > sw) ? (bw - sw) / 2 : 4;

    for (int i = 0; i < DIM_GRID_NSEG; i++) {
        segs[i] = lv_obj_create(parent);
        lv_obj_remove_style_all(segs[i]);
        lv_obj_set_size(segs[i], sw, sh);
        lv_obj_set_pos(segs[i], x0, y0 + i * (sh + gp));
        lv_obj_set_style_radius(segs[i], 1, 0);
        ui_obj_set_style_border_width(segs[i], 0, 0);
        ui_obj_set_style_bg_color(segs[i], lv_color_hex(0x2A3540), 0);
        ui_obj_set_style_bg_opa(segs[i], LV_OPA_COVER, 0);
        ui_obj_clear_flag(segs[i], LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    }

    b->vy = y0;
    b->vh = th;
    int mx = x0 > 4 ? 4 : x0;                            /* a little wider than the bar */
    b->vmark = en_make_mark(parent, sw + 2 * mx, 4, LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_BOTTOM);
    lv_obj_set_pos(b->vmark, x0 - mx, y0);

    *lbl = lv_label_create(parent);
    ui_obj_set_style_text_color(*lbl, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_text_font(*lbl, vfont, 0);
    lv_obj_set_style_text_align(*lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(*lbl, bw > 0 ? bw : LV_SIZE_CONTENT);
    lv_label_set_recolor(*lbl, true);        /* grey name line (wide bars) */
    lv_obj_set_user_data(*lbl, (void *)(intptr_t)with_name);   /* en_set_vbar_color */
    ui_label_set_text(*lbl, "");
    lv_obj_set_pos(*lbl, 0, y0 + th + lbl_gap);

    {
        if (is_1col) {
            *unit_lbl = lv_label_create(parent);
            ui_obj_set_style_text_color(*unit_lbl, lv_color_hex(0xbbbbbb), 0);
            ui_obj_set_style_text_font(*unit_lbl, ufont, 0);
            lv_obj_set_style_text_align(*unit_lbl, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_set_width(*unit_lbl, bw > 0 ? bw : LV_SIZE_CONTENT);
            ui_label_set_text(*unit_lbl, "");
            lv_obj_set_pos(*unit_lbl, 0, y0 + th + lbl_gap + val_h + unit_gap);
        } else {
            *unit_lbl = NULL;
        }
    }
}

static void en_set_vbar(en_bar_t * bar, float ratio, const char * val, const char * unit, const char * name,
                        uint32_t col_low, uint32_t col_high) {
    lv_obj_t ** segs = bar->segs, * lbl = bar->vlbl, * unit_lbl = bar->vunit;
    if (ratio < 0) ratio = 0;
    if (ratio > 1) ratio = 1;
    int lit = (int)(ratio * DIM_GRID_NSEG + 0.5f);
    if (lit > DIM_GRID_NSEG) lit = DIM_GRID_NSEG;

    for (int i = 0; i < DIM_GRID_NSEG; i++) {
        if (!segs[i]) continue;
        int fb = DIM_GRID_NSEG - 1 - i;   /* 0 = bottom, 11 = top */
        uint32_t c = (fb < lit) ? (fb < 7 ? col_low : col_high) : 0x2A3540;
        ui_obj_set_style_bg_color(segs[i], lv_color_hex(c), 0);
    }
    /* The name under value + unit: the units alone did not say what a bar
     * shows (user suggestion). The narrow layout's unit label is grey already. */
    int with_name = lbl && lv_obj_get_user_data(lbl) != NULL;   /* room for it (en_make_vbar) */
    if (unit_lbl) {
        char u[48];
        if (with_name) snprintf(u, sizeof u, "%s\n%s", unit, name);
        else           snprintf(u, sizeof u, "%s", unit);
        if (lbl) ui_label_set_text(lbl, val);
        ui_label_set_text(unit_lbl, u);
    } else if (lbl) {
        char comb[64];
        if (with_name) snprintf(comb, sizeof comb, "%s %s\n#%06x %s#", val, unit, (unsigned)dim_grey(), name);
        else           snprintf(comb, sizeof comb, "%s %s", val, unit);
        ui_label_set_text(lbl, comb);
    }
}

#define EN_GREEN  0x689F38
#define EN_LIME   0xCCCC33
#define EN_EXPORT 0x3ccf7a                  /* delivering back: the green of Statistieken */

/* The line for a normal day at `ratio` of the bar; < 0 = none. */
static void en_set_mark(en_bar_t * b, float ratio, int show, int vert) {
    if (ratio > 1) ratio = 1;
    if (ratio >= 0) {
        lv_obj_set_x(b->mark, 4 + (int)(ratio * b->w + 0.5f) - 2);
        lv_obj_set_y(b->vmark, b->vy + b->vh - (int)(ratio * b->vh + 0.5f) - 2);
    }
    if (ratio >= 0 && show && !vert) ui_obj_clear_flag(b->mark, LV_OBJ_FLAG_HIDDEN);
    else                             ui_obj_add_flag(b->mark, LV_OBJ_FLAG_HIDDEN);
    if (ratio >= 0 && show && vert)  ui_obj_clear_flag(b->vmark, LV_OBJ_FLAG_HIDDEN);
    else                             ui_obj_add_flag(b->vmark, LV_OBJ_FLAG_HIDDEN);
}
/* A bar for a day total: `full` is the full scale that was chosen, 0 = twice a normal day (as the original Toon; `other`
 * while that is not known). With the line (settings.dim_avg_mark) a normal day above the chosen scale makes the scale
 * longer, or the line would be off the bar; without it the scale is what was chosen. */
static float en_day_ratio(float v, int what, float full, float other, float * mark) {
    float avg = day_avg_get(what);
    if (full <= 0) full = avg > 0 ? avg * 2 : other;
    int line = settings.dim_avg_mark;
    if (line && avg > full * 0.95f) full = avg * 1.25f;
    *mark = line && avg > 0 && v >= 0 ? avg / full : -1;
    return v > 0 ? v / full : 0;
}
/* "3.45" with fewer decimals as the number grows, so it fits the block */
static void en_fmt(char * out, size_t n, float v) {
    float a = v < 0 ? -v : v;
    snprintf(out, n, a < 9.995f ? "%.2f" : a < 99.95f ? "%.1f" : "%.0f", v);
}
static void en_fmt_w(char * val, char * unit, size_t n, int known, float w) {
    if (!known)                        { snprintf(val, n, "--"); snprintf(unit, n, "W"); }
    else if (w >= 1000 || w <= -1000)  { en_fmt(val, n, w / 1000.0f); snprintf(unit, n, "kW"); }
    else                               { snprintf(val, n, "%d", (int)(w < 0 ? w - 0.5f : w + 0.5f)); snprintf(unit, n, "W"); }
}

/* "Stroom nu": green while delivering back; else the colour follows the real power against the connection: white (green when vertical) while
 * calm, orange from 60 % of the full scale, red from 85 %. Zon nu keeps its yellow: yield is no warning. */
static uint32_t en_zone_col(int zone, uint32_t normal) {
    return zone == 0 ? normal : (zone == 1 ? EBAR_ORANGE : EBAR_RED);
}
static void en_power_colors(en_bar_t * b, float w) {
    lv_obj_t * fill = b->fill, ** segs = b->segs;
    if (w < 0) {
        if (fill) ui_obj_set_style_bg_color(fill, lv_color_hex(EN_EXPORT), 0);
        return;                                            /* the segments are green already */
    }
    if (fill) ui_obj_set_style_bg_color(fill, lv_color_hex(en_zone_col(energy_bar_zone(w), 0xffffff)), 0);
    int lit = energy_bar_lit(w, DIM_GRID_NSEG);
    for (int i = 0; i < DIM_GRID_NSEG; i++) {
        if (!segs[i]) continue;
        int fb = DIM_GRID_NSEG - 1 - i;                    /* 0 = bottom */
        float top = (float)(fb + 1) / DIM_GRID_NSEG;       /* the bar is a square root: this segment ends at top^2 of the full power */
        int zone = top * top < 0.60f ? 0 : (top * top < 0.85f ? 1 : 2);
        ui_obj_set_style_bg_color(segs[i], lv_color_hex(fb < lit ? en_zone_col(zone, 0x689F38) : 0x2A3540), 0);
    }
}

#ifdef SIM
/* dim-bars-test: bar i (EN_*): 0 track, 1 fill, 2 line, 3 text; standing: 4 the lowest segment, 5 line, 6 value, 7 unit, 8 the top segment */
lv_obj_t * screen_dim_sim_bar(int i, int what) {
    en_bar_t * b = &en_bars[i];
    lv_obj_t * const o[9] = { b->track, b->fill, b->mark, b->lbl, b->segs[DIM_GRID_NSEG - 1], b->vmark, b->vlbl, b->vunit, b->segs[0] };
    return o[what];
}
#endif

static void on_wake_tap(lv_event_t * e) {
    (void)e;
    ui_wake_now();
}

static int s_date_box_w = 0, s_date_box_h = 0;

static const lv_font_t * pick_date_font(const char * txt, lv_coord_t max_w, lv_coord_t max_h) {
    static const lv_font_t * const fonts[] = {
        &lv_font_montserrat_48,
        &lv_font_montserrat_36,
        &lv_font_montserrat_28,
        &lv_font_montserrat_24,
        &lv_font_montserrat_22,
        &lv_font_montserrat_20,
        &lv_font_montserrat_18,
        &lv_font_montserrat_14,
    };
    if (!txt || !txt[0]) return &lv_font_montserrat_22;
    for (size_t i = 0; i < sizeof(fonts)/sizeof(fonts[0]); i++) {
        const lv_font_t * f = fonts[i];
        if (!f) continue;
        lv_point_t sz;
        lv_txt_get_size(&sz, txt, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (sz.x <= max_w && (max_h <= 0 || sz.y <= max_h)) {
            return f;
        }
    }
    return &lv_font_montserrat_14;
}

/* ---- Agenda block: grouped by day, as the agenda tile on home (#58) ---- */
static int dim_agenda_w = 0, dim_agenda_h = 0, dim_agenda_row_h = 20;

/* "vr 11 dec": the header above the events of one day */
static void dim_agenda_day_title(const char * ymd, char * out, size_t osz) {
    static const char * const wd_nl[] = {"zo","ma","di","wo","do","vr","za"};
    static const char * const wd_en[] = {"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
    static const char * const mo_nl[] = {"jan","feb","mrt","apr","mei","jun","jul","aug","sep","okt","nov","dec"};
    static const char * const mo_en[] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
    int y, m, d;
    if (sscanf(ymd, "%d-%d-%d", &y, &m, &d) != 3 || m < 1 || m > 12) { snprintf(out, osz, "%s", ymd); return; }
    struct tm tm = {0};
    tm.tm_year = y - 1900; tm.tm_mon = m - 1; tm.tm_mday = d; tm.tm_hour = 12;
    mktime(&tm);
    int en = settings.language == LANG_EN;
    snprintf(out, osz, "%s %d %s", (en ? wd_en : wd_nl)[tm.tm_wday % 7], d, (en ? mo_en : mo_nl)[m - 1]);
}

/* move / size a label only when it changes (LVGL redraws on every set) */
static void dim_ag_place(lv_obj_t * o, lv_coord_t x, lv_coord_t y, lv_coord_t w) {
    if (lv_obj_get_x(o) != x || lv_obj_get_y(o) != y) lv_obj_set_pos(o, x, y);
    if (lv_obj_get_width(o) != w) lv_obj_set_width(o, w);
}

/* Per day a header ("vr 11 dec", the day once instead of on every row), under
 * it one row per event: start time (equally wide digits, so the times line up
 * on the colon; empty for an all-day event, which calendar.c sorts first) and
 * the title, cut with "...". A small gap between days. A day header only
 * shows with at least one of its events under it. The calendar bar (2+
 * calendars) sits left of the time, as before. */
static void dim_agenda_fill(void) {
    if (dim_agenda_row_count <= 0) return;
    const lv_font_t * ft = lv_obj_get_style_text_font(dim_lbl_agenda_time[0], LV_PART_MAIN);
    int bars = calendar_colors_on();
    lv_coord_t bar_pad = bars ? SX(8) : 0, bar_w = bars ? SX(4) : 0;
    lv_coord_t tw = lv_txt_get_width("00:00", 5, ft, 0, LV_TEXT_FLAG_NONE) + 1 + bar_pad + bar_w;
    lv_coord_t title_x = 4 + tw + SX(8);
    lv_coord_t title_w = dim_agenda_w - title_x - 4;
    if (title_w < 50) title_w = 50;
    lv_coord_t full_w = dim_agenda_w - 8;
    lv_coord_t row_h = dim_agenda_row_h, gap = SY(6), bottom = dim_agenda_h - 3;
    /* the time font (equally wide digits) has other line metrics than the
     * title font: shift the time so both sit on the same baseline */
    const lv_font_t * fl = lv_obj_get_style_text_font(dim_lbl_agenda_title[0], LV_PART_MAIN);
    lv_coord_t t_dy = (lv_font_get_line_height(fl) - fl->base_line) - (lv_font_get_line_height(ft) - ft->base_line);
    lv_color_t c_head = lv_color_hex(0x6cb4f0), c_text = lv_color_hex(0xffffff);

    int r = 0;
    lv_coord_t y = 3;
    if (calendar_state.count == 0) {
        lv_obj_t * tl = dim_lbl_agenda_time[0], * ls = dim_lbl_agenda_title[0];
        ui_obj_set_style_border_width(tl, 0, 0);
        ui_label_set_text(tl, "");
        ui_obj_set_style_text_color(ls, c_text, 0);
        dim_ag_place(ls, 4, y, full_w);
        ui_label_set_text(ls, tr("Geen afspraken", "No appointments"));
        r = 1;
    } else {
        const char * day = NULL;
        for (int i = 0; i < calendar_state.count && r < dim_agenda_row_count; i++) {
            const calendar_event_t * ev = &calendar_state.ev[i];
            if (!day || strcmp(ev->date, day) != 0) {
                lv_coord_t hy = day ? y + gap : y;
                /* a header needs room for itself and one event under it */
                if (r + 2 > dim_agenda_row_count || hy + 2 * row_h > bottom) break;
                lv_obj_t * tl = dim_lbl_agenda_time[r], * ls = dim_lbl_agenda_title[r];
                ui_obj_set_style_border_width(tl, 0, 0);
                ui_label_set_text(tl, "");
                char head[32];
                dim_agenda_day_title(ev->date, head, sizeof head);
                ui_obj_set_style_text_color(ls, c_head, 0);
                dim_ag_place(ls, 4, hy, full_w);
                ui_label_set_text(ls, head);
                day = ev->date;
                y = hy + row_h;
                r++;
            }
            if (y + row_h > bottom) break;
            lv_obj_t * tl = dim_lbl_agenda_time[r], * ls = dim_lbl_agenda_title[r];
            if (lv_obj_get_style_pad_left(tl, LV_PART_MAIN) != bar_pad) lv_obj_set_style_pad_left(tl, bar_pad, 0);
            ui_obj_set_style_border_width(tl, bar_w, 0);
            if (bars) {
                unsigned int bc = calendar_feed_color(ev->feed);          /* 0 = "Geen": the bar is not drawn */
                lv_opa_t want = bc ? LV_OPA_COVER : LV_OPA_TRANSP;
                if (lv_obj_get_style_border_opa(tl, LV_PART_MAIN) != want) lv_obj_set_style_border_opa(tl, want, 0);
                if (bc) ui_obj_set_style_border_color(tl, lv_color_hex(bc), 0);
            }
            /* LVGL 8 takes the border width off the content on every side, also
             * where no border is drawn: the bar (a left border) pushes the text
             * down by its width. Move the label up and make it taller by that. */
            lv_coord_t lh = lv_font_get_line_height(ft) + 2 * bar_w;
            if (lv_obj_get_height(tl) != lh) lv_obj_set_height(tl, lh);
            dim_ag_place(tl, 4, y + t_dy - bar_w, tw);
            ui_label_set_text(tl, ev->time);                 /* all-day: empty */
            char title[160];
            size_t c = 0;
            for (const char * p = ev->summary; *p && c < sizeof title - 1; p++) title[c++] = (*p == '\r' || *p == '\n') ? ' ' : *p;
            title[c] = 0;
            ui_obj_set_style_text_color(ls, c_text, 0);
            dim_ag_place(ls, title_x, y, title_w);
            ui_label_set_text(ls, title);
            y += row_h;
            r++;
        }
    }
    for (; r < dim_agenda_row_count; r++) {                  /* rows left over from a fuller agenda */
        ui_obj_set_style_border_width(dim_lbl_agenda_time[r], 0, 0);
        ui_label_set_text(dim_lbl_agenda_time[r], "");
        ui_label_set_text(dim_lbl_agenda_title[r], "");
    }
}

/* Binnenklimaat block (DB_CLIMATE, #56) */
static lv_obj_t * dim_cl_hum = NULL, * dim_cl_q = NULL, * dim_cl_air = NULL;
static int dim_cl_wide = 0;

/* air_quality_label() gives a fixed English key (its first letter picks the colour):
 * the word shown for it, in the UI language. "" when there is no reading. */
static const char * aq_word(const char * q) {
    switch (q[0]) {
        case 'E': return tr("Uitstekend", "Excellent");
        case 'G': return tr("Goed", "Good");
        case 'F': return tr("Matig", "Fair");
        case 'P': return tr("Slecht", "Poor");
        case 'B': return tr("Zeer slecht", "Bad");
    }
    return "";
}

static void dim_climate_update(void) {
    if (!dim_cl_hum) return;
    float hum = toon_state.humidity;
    int eco2 = toon_state.eco2, tvoc = toon_state.tvoc;
    if (hum > 0.5f) ui_label_set_text_fmt(dim_cl_hum, "%d%%", (int)(hum + 0.5f));
    else            ui_label_set_text(dim_cl_hum, "--%");
    char air[64];
    cl_air_text(air, sizeof air, dim_cl_wide ? "CO2 %d ppm" : "CO2 %d", dim_cl_wide ? "   " : "  ", dim_cl_wide ? "TVOC %d ppb" : "TVOC %d");
    ui_label_set_text(dim_cl_air, air);
    const char * t = aq_word(air_quality_label(eco2, tvoc));
    if (*t) ui_label_set_text_fmt(dim_cl_q, "%s %s", tr("Lucht:", "Air:"), t);
    else    ui_label_set_text(dim_cl_q, "");
    /* no CO2 / TVOC (ReToon, #149): their two lines go, so the humidity stays in the middle of the block */
    if (air[0]) { ui_obj_clear_flag(dim_cl_air, LV_OBJ_FLAG_HIDDEN); ui_obj_clear_flag(dim_cl_q, LV_OBJ_FLAG_HIDDEN); }
    else        { ui_obj_add_flag(dim_cl_air, LV_OBJ_FLAG_HIDDEN);   ui_obj_add_flag(dim_cl_q, LV_OBJ_FLAG_HIDDEN); }
    ui_obj_set_style_text_color(dim_cl_q, lv_color_hex(air_quality_color(eco2, tvoc)), 0);
}

/* Ketel block (DB_BOILER): flow / return temperature + CH pressure. Flow and
 * return come from happ_thermstat (BoilerInfo / dataset), the OTGW or the
 * master's rrd; an on/off boiler has none, then "--". Pressure colours follow
 * the home-screen banner: < 0.6 bar red, < 0.8 bar amber. */
static lv_obj_t * dim_bo_flow = NULL, * dim_bo_ret = NULL, * dim_bo_pres = NULL, * dim_bo_mod = NULL;
static void dim_boiler_update(void) {
    if (!dim_bo_flow) return;
    float fl = toon_state.boiler_out_temp > 0.5f ? toon_state.boiler_out_temp : toon_state.boiler_temp;
    float rt = toon_state.boiler_in_temp;
    float p  = toon_state.water_pressure;
    if (fl > 0.5f) ui_label_set_text_fmt(dim_bo_flow, "%.1f°", fl);
    else           ui_label_set_text(dim_bo_flow, "--");
    if (rt > 0.5f) ui_label_set_text_fmt(dim_bo_ret, "%.1f°", rt);
    else           ui_label_set_text(dim_bo_ret, "--");
    uint32_t pc = 0xffffff;
    if (p > 0.1f) {
        ui_label_set_text_fmt(dim_bo_pres, "%.1f bar", p);
        if (p < 0.6f)      pc = 0xff3344;
        else if (p < 0.8f) pc = 0xffcc44;
    } else {
        ui_label_set_text(dim_bo_pres, "-- bar");
    }
    ui_obj_set_style_text_color(dim_bo_pres, lv_color_hex(pc), 0);
    /* Modulation: OpenTherm boilers only (an on/off boiler has none); the
     * row is hidden otherwise. 0 % while the burner is off. */
    if (dim_bo_mod) {
        lv_obj_t * row = lv_obj_get_parent(dim_bo_mod);
        if (toon_state.boiler_type == 0) {
            int mod = (int)(toon_state.modulation_level + 0.5f);
            if (!toon_state.burner_on && !toon_state.dhw_on) mod = 0;
            if (mod >= 0 && mod <= 100) ui_label_set_text_fmt(dim_bo_mod, "%d%%", mod);
            else ui_label_set_text(dim_bo_mod, "--");
            ui_obj_clear_flag(row, LV_OBJ_FLAG_HIDDEN);
        } else {
            ui_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

/* The Integratie blocks (DB_INTEG, DB_INTEG2..4): each shows the tile value of the app or device bound to
 * its slot (tile_slot_dim_k, chosen in the dim layout editor), title / value / subtitle. */
typedef struct {
    lv_obj_t * title, * val, * sub, * box;
    int        w;                                   /* the value label's full width */
} dim_integ_t;
static dim_integ_t dim_in[TILE_SLOT_DIM_N];
/* The block is drawn by the app itself (tile_app.h): 1. Only while the dim screen is on: it is made when it comes. */
static int dim_integ_app(int k) {
    dim_integ_t * d = &dim_in[k];
    if (!d->box || lv_scr_act() != scr_root) return 0;
    const char * b = tile_slots_binding(tile_slot_dim_k(k));
    const integration_meta_t * m = b && b[0] && strncmp(b, "local:", 6) ? tile_slots_meta_for(tile_slot_dim_k(k)) : NULL;
    return tile_app_render_dim(d->box, m ? m->id : NULL, m && m->value_field[0], dim_theme_on() ? theme_tile_bg(dim_block_accent(dim_integ_block(k))) : 0x000000);
}
static void dim_in_set_w(dim_integ_t * d, lv_coord_t w) {   /* only on a change: the refresh runs often */
    if (lv_obj_get_style_width(d->val, LV_PART_MAIN) != w) lv_obj_set_width(d->val, w);
}
/* The block's labels shown or hidden together, its coloured edge off when hidden ("alleen bij aan"). */
static void dim_integ_show(dim_integ_t * d, int show) {
    lv_obj_t * o[] = { d->title, d->val, d->sub };
    for (int i = 0; i < 3; i++) if (o[i]) { if (show) ui_obj_clear_flag(o[i], LV_OBJ_FLAG_HIDDEN); else ui_obj_add_flag(o[i], LV_OBJ_FLAG_HIDDEN); }
    if (!show && d->box) ui_obj_set_style_border_width(d->box, 0, 0);
}
static void dim_integ_update_k(int k) {
    dim_integ_t * d = &dim_in[k];
    if (!d->val) return;
    int slot = tile_slot_dim_k(k);
    if (dim_integ_app(k)) { dim_integ_show(d, 0); return; }
    tile_ext_t x;
    if (tile_ext_get(slot, &x)) {                   /* an HA entity / Domoticz / Homey device */
        /* "alleen bij aan": the block stays empty while the device is off (a closed door);
         * a value that is not on / off, or not known yet, is shown as always */
        const int * only_on = tile_ext_dim_only_on(slot);
        if (only_on && *only_on && x.have && !x.error && x.state == 0) { dim_integ_show(d, 0); return; }
        dim_integ_show(d, 1);
        char age[40];
        tile_ext_age(x.have ? x.changed : 0, age, sizeof age);
        ui_label_set_text(d->title, x.name[0] ? x.name : x.id);
        ui_label_set_text(d->val, x.have ? x.value : "--");
        ui_label_set_text(d->sub, age);
        unsigned int scol = 0;                       /* red / green by on / off (tile dialog) */
        int coloured = tile_ext_state_rgb(slot, &x, &scol);
        /* coloured: the value in a pill of that colour (as wide as its text), dark text on it */
        dim_in_set_w(d, coloured ? LV_SIZE_CONTENT : d->w);
        ui_label_pill(d->val, coloured, lv_color_hex(scol), SX(16), SY(5));
        ui_obj_set_style_text_color(d->val, lv_color_hex(coloured ? 0x0e1622 : 0xffffff), 0);
        if (d->box) {                                /* a thin edge in the same colour */
            ui_obj_set_style_border_width(d->box, coloured ? 2 : 0, 0);
            if (coloured) ui_obj_set_style_border_color(d->box, lv_color_hex(scol), 0);
        }
        return;
    }
    dim_integ_show(d, 1);
    if (d->box) ui_obj_set_style_border_width(d->box, 0, 0);
    dim_in_set_w(d, d->w);
    ui_label_pill(d->val, 0, lv_color_black(), 0, 0);
    ui_obj_set_style_text_color(d->val, lv_color_hex(0xffffff), 0);
    const integration_meta_t * m = tile_slots_meta_for(slot);
    if (m && !m->value_field[0] && tile_app_has(m->id)) {       /* only a tile for the home screen */
        ui_label_set_text(d->title, tile_slots_integration_title(m));
        ui_label_set_text(d->val, "--");
        ui_label_set_text(d->sub, tr("alleen voor het hoofdscherm", "for the home screen only"));
        return;
    }
    const char * gone = m ? NULL : tile_slots_binding(slot);
    if (gone && gone[0] && strncmp(gone, "local:", 6)) {        /* removed, or a layout of another Toon */
        ui_label_set_text(d->title, gone);
        ui_label_set_text(d->val, "--");
        ui_label_set_text(d->sub, tr("app ontbreekt", "app is missing"));
        return;
    }
    if (!m) {
        ui_label_set_text(d->title, dim_block_name(dim_integ_block(k)));
        ui_label_set_text(d->val, "--");
        ui_label_set_text(d->sub, tr("kies een app in de dim-indeling", "choose an app in the dim layout"));
        return;
    }
    ui_label_set_text(d->title, tile_slots_integration_title(m));
    ui_label_set_text(d->val, m->latest_value[0] ? (const char *)m->latest_value : "--");
    ui_label_set_text(d->sub, (const char *)m->latest_subtitle);
}
static void dim_integ_update(void) {
    for (int k = 0; k < TILE_SLOT_DIM_N; k++) dim_integ_update_k(k);
}

static lv_obj_t * dim_integ_label(lv_obj_t * bx, int w, const lv_font_t * f, uint32_t col, lv_align_t al, int y) {
    lv_obj_t * l = lv_label_create(bx);
    ui_obj_set_style_text_color(l, lv_color_hex(col), 0);
    ui_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_size(l, w, lv_font_get_line_height(f));
    ui_label_set_text(l, "");
    lv_obj_align(l, al, 0, y);
    return l;
}

/* One "caption  value" row of the Ketel block; returns the value label. */
static lv_obj_t * dim_boiler_row(lv_obj_t * col, int w, const char * caption, const lv_font_t * vf) {
    lv_obj_t * row = lv_obj_create(col);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, w, LV_SIZE_CONTENT);
    ui_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t * cap = lv_label_create(row);
    ui_obj_set_style_text_color(cap, lv_color_hex(0xc4dcee), 0);
    ui_obj_set_style_text_font(cap, SF(16), 0);
    ui_label_set_text(cap, caption);
    lv_obj_align(cap, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t * val = lv_label_create(row);
    ui_obj_set_style_text_color(val, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_text_font(val, vf, 0);
    ui_label_set_text(val, "--");
    lv_obj_align(val, LV_ALIGN_RIGHT_MID, 0, 0);
    return val;
}

/* Thermostaat (rond) block (DB_DIAL): the round home tile's look, read-only
 * (a tap on the dim screen only wakes it). Ring = setpoint over 6-30 C,
 * orange while the boiler heats, a muted blue otherwise; room temperature
 * large in the middle, "naar 21,0" under it, the boiler state over it while
 * heating. Dim colours: nothing bright at night. */
static lv_obj_t * dim_dl_arc = NULL, * dim_dl_room = NULL, * dim_dl_sp = NULL, * dim_dl_state = NULL;
static lv_obj_t * dim_dl_flame = NULL;   /* left of the state text while heating (flickers: flame_anim.c) */
static uint32_t   dim_dl_col = 0xffffffff;
static int        dim_dl_small;   /* too small for the state line: the ring colour says it */
static void dim_dial_update(void) {
    if (!dim_dl_arc) return;
    int sp = (int)(toon_state.setpoint * 10.0f + 0.5f);
    if (sp >= 60 && sp <= 300) lv_arc_set_value(dim_dl_arc, sp);
    char b[40];
    if (toon_state.indoor_temp > 0) {
        snprintf(b, sizeof b, "%.1f°", (double)toon_state.indoor_temp);
        if (settings.language != LANG_EN) { char * d = strchr(b, '.'); if (d) *d = ','; }
        ui_label_set_text(dim_dl_room, b);
    }
    if (toon_state.setpoint > 0) {
        snprintf(b, sizeof b, tr("naar %.1f°", "to %.1f°"), (double)toon_state.setpoint);
        if (settings.language != LANG_EN) { char * d = strchr(b, '.'); if (d) *d = ','; }
        ui_label_set_text(dim_dl_sp, b);
    }
    int heat = toon_state.burner_on || boxtalk_preheat_shown();
    if (heat && !dim_dl_small) {
        int mod = (int)(toon_state.modulation_level + 0.5f);
        if (toon_state.burner_on && toon_state.boiler_type == 0 && mod > 0 && mod <= 100)
            snprintf(b, sizeof b, tr("Verwarmen %d%%", "Heating %d%%"), mod);
        else
            snprintf(b, sizeof b, "%s", toon_state.burner_on ? tr("Verwarmen", "Heating") : tr("Voorverwarmen", "Pre-heating"));
        ui_label_set_text(dim_dl_state, b);
        ui_obj_clear_flag(dim_dl_state, LV_OBJ_FLAG_HIDDEN);
        if (dim_dl_flame) ui_obj_clear_flag(dim_dl_flame, LV_OBJ_FLAG_HIDDEN);
    } else if (toon_state.dhw_on && !dim_dl_small) {
        /* as the home tile (tile_dial.c): hot water is shown too (user report) */
        ui_label_set_text(dim_dl_state, tr("Warm water", "Hot water"));
        ui_obj_clear_flag(dim_dl_state, LV_OBJ_FLAG_HIDDEN);
        if (dim_dl_flame) ui_obj_add_flag(dim_dl_flame, LV_OBJ_FLAG_HIDDEN);
    } else {
        ui_obj_add_flag(dim_dl_state, LV_OBJ_FLAG_HIDDEN);
        if (dim_dl_flame) ui_obj_add_flag(dim_dl_flame, LV_OBJ_FLAG_HIDDEN);
    }
    uint32_t col = heat ? 0xd8642a : 0x2f6fae;
    if (col != dim_dl_col) {
        dim_dl_col = col;
        lv_obj_set_style_arc_color(dim_dl_arc, lv_color_hex(col), LV_PART_INDICATOR);
    }
}


/* The inbox envelope, top right (settings.dim_inbox_icon): only while something is unread,
 * with the count in the red badge as on the home screen, so a new message can be seen
 * without waking the Toon. A tap wakes it and opens the inbox (ui_wake_then). */
static lv_obj_t * dim_env_btn = NULL, * dim_env_badge = NULL, * dim_env_badge_lbl = NULL;
static void dim_env_open(void) { screen_inbox_show(); }
static void on_dim_env_tap(lv_event_t * e) {
    (void)e;
    ui_wake_then(dim_env_open);
}
/* One log line each time the envelope's state changes (shown, or why not), so a report from a
 * Toon can be checked: the unread count, the option, and whether the dim screen is the active one. */
static void dim_inbox_log(int shown, int n) {
    static int last = -1, last_n = -1;
    if (shown == last && n == last_n) return;
    last = shown; last_n = n;
    fprintf(stderr, "[dim] envelope %s (unread %d, option %d, dim screen active %d)\n",
            shown ? "shown" : "hidden", n, settings.dim_inbox_icon, lv_scr_act() == scr_root);
}
static void dim_inbox_update(void) {
    if (!dim_env_btn) return;
    int n = inbox_unread;
    dim_inbox_log(settings.dim_inbox_icon && n > 0, n);
    if (!settings.dim_inbox_icon || n <= 0) {
        ui_obj_add_flag(dim_env_btn, LV_OBJ_FLAG_HIDDEN);
        ui_obj_add_flag(dim_env_badge, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (n > 9) ui_label_set_text(dim_env_badge_lbl, "9+");
    else       ui_label_set_text_fmt(dim_env_badge_lbl, "%d", n);
    ui_obj_clear_flag(dim_env_btn, LV_OBJ_FLAG_HIDDEN);
    ui_obj_clear_flag(dim_env_badge, LV_OBJ_FLAG_HIDDEN);
}
static void dim_inbox_create(void) {
    /* last on the screen: over the block in that corner, as the home screen's buttons over its tiles */
    dim_env_btn = lv_btn_create(scr_root);
    lv_obj_set_size(dim_env_btn, 54, 54);
    ui_obj_align(dim_env_btn, LV_ALIGN_TOP_RIGHT, -6, 6);
    ui_obj_set_style_bg_color(dim_env_btn, lv_color_hex(0x2a3a52), 0);   /* subdued: it is night on this screen */
    lv_obj_set_style_radius(dim_env_btn, 27, 0);
    lv_obj_set_style_shadow_width(dim_env_btn, 0, 0);
    lv_obj_set_ext_click_area(dim_env_btn, 14);
    lv_obj_add_event_cb(dim_env_btn, on_dim_env_tap, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(dim_env_btn);
    ui_label_set_text(l, LV_SYMBOL_ENVELOPE);
    ui_obj_set_style_text_color(l, lv_color_hex(0xdddddd), 0);
    ui_obj_set_style_text_font(l, &lv_font_montserrat_24, 0);
    lv_obj_center(l);

    dim_env_badge = lv_obj_create(scr_root);
    lv_obj_set_size(dim_env_badge, 20, 20);
    ui_obj_align(dim_env_badge, LV_ALIGN_TOP_RIGHT, 0, 4);
    ui_obj_set_style_bg_color(dim_env_badge, lv_color_hex(0xff3344), 0);
    lv_obj_set_style_radius(dim_env_badge, 10, 0);
    ui_obj_set_style_border_width(dim_env_badge, 2, 0);
    ui_obj_set_style_border_color(dim_env_badge, lv_color_hex(0x000000), 0);
    lv_obj_set_style_pad_all(dim_env_badge, 0, 0);
    ui_obj_clear_flag(dim_env_badge, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    dim_env_badge_lbl = lv_label_create(dim_env_badge);
    ui_obj_set_style_text_color(dim_env_badge_lbl, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_text_font(dim_env_badge_lbl, SF(14), 0);
    ui_label_set_text(dim_env_badge_lbl, "0");
    lv_obj_center(dim_env_badge_lbl);
    dim_inbox_update();
}

static void refresh_cb(lv_timer_t * t) {
    (void)t;
    if (lv_scr_act() != scr_root) return;
    dim_climate_update();
    dim_boiler_update();
    dim_prices_update(dim_grey());
    dim_integ_update();
    tile_app_frame();
    dim_dial_update();
    dim_inbox_update();

    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
#ifdef SIM
    {   /* deterministic renders: TOONUI_SIM_TIME="20:08:00" (as clock_studio.c) */
        const char * st = getenv("TOONUI_SIM_TIME");
        int h, m, s;
        if (st && sscanf(st, "%d:%d:%d", &h, &m, &s) == 3) { tm.tm_hour = h; tm.tm_min = m; tm.tm_sec = s; }
    }
#endif
    char clk_h[8], clk_m[8];
    strftime(clk_h, sizeof(clk_h), "%H", &tm);
    strftime(clk_m, sizeof(clk_m), "%M", &tm);
    ui_label_set_text(lbl_clock_h, clk_h);
    ui_label_set_text(lbl_clock_m, clk_m);
    lv_obj_update_layout(lbl_clock_h);
    lv_obj_update_layout(lbl_clock_m);
    /* centred on its width (setting): the colon moves by half the hours /
     * minutes width difference, the digits stay attached to it */
    ui_obj_align(lbl_clock_colon, LV_ALIGN_CENTER, dim_clock_colon_dx(lbl_clock_h, lbl_clock_m), 0);
    lv_obj_update_layout(lbl_clock_colon);
    lv_obj_align_to(lbl_clock_h, lbl_clock_colon, LV_ALIGN_OUT_LEFT_MID, -clock_gap, 0);
    lv_obj_align_to(lbl_clock_m, lbl_clock_colon, LV_ALIGN_OUT_RIGHT_MID, clock_gap, 0);
    char dt[64];
    snprintf(dt, sizeof(dt), "%s\n%d %s",
             i18n_day_long(tm.tm_wday),
             tm.tm_mday,
             i18n_month_long(tm.tm_mon));
    lv_coord_t max_w = s_date_box_w > 0 ? s_date_box_w - 12 : (DISP_HOR * 2 / 5);
    lv_coord_t max_h = s_date_box_h > 0 ? s_date_box_h - 8 : 60;
    const lv_font_t * df = pick_date_font(dt, max_w, max_h);
    ui_obj_set_style_text_font(lbl_date, df, 0);
    ui_label_set_text(lbl_date, dt);

    /* Always paint values: if data not yet present, fall back to a
       "wait..." marker instead of leaving the stale "-- C" default. */
    if (toon_state.indoor_temp > 0)
        ui_label_set_text_fmt(lbl_temp, "%.1f°", toon_state.indoor_temp);
    else
        ui_label_set_text(lbl_temp, "...");
    ui_obj_set_style_text_color(lbl_temp, lv_color_hex(theme_pick(settings.temp_color, 0xffffff)), 0);   /* Kleur temperatuur */
    lv_obj_update_layout(lbl_temp);
    thermo_place_temp();

    /* Setpoint & program state under room temp. "Thuis: 19.5°C", not
     * "Thuis - 19.5°C": the dash read as a minus sign (-19.5 degrees). */
    if (lbl_setpoint) {
        const char * prog = program_label();
        if (toon_state.setpoint > 0) {
            if (boxtalk_preheat_shown()) {
                char eta[32];
                boxtalk_preheat_eta(eta, sizeof eta);
                ui_label_set_text_fmt(lbl_setpoint, "%s: %s %.1f°%s", prog, tr("naar", "to"),
                                      boxtalk_preheat_target(), eta);
            } else if (toon_state.burner_on)
                ui_label_set_text_fmt(lbl_setpoint, "%s: %s %.1f°", prog, tr("naar", "to"), toon_state.setpoint);
            else
                ui_label_set_text_fmt(lbl_setpoint, "%s: %.1f°", prog, toon_state.setpoint);
        } else {
            ui_label_set_text(lbl_setpoint, prog ? prog : "");
        }
        lv_obj_update_layout(lbl_setpoint);
    }
    /* radiator / hot-water / water-flow icons: one centred row under the
     * setpoint (dim_status_row), so they sit side by side, never on top of
     * each other (user photo: the radiator ran through "19.5 L/m"). */

    if (lbl_metrics) {
        if (!settings.show_dim_metrics) {
            ui_obj_add_flag(lbl_metrics, LV_OBJ_FLAG_HIDDEN);
        } else {
            /* TVOC / eCO2 ppm / CH water pressure / air-quality badge on one
               greyed row. TVOC / CO2 are left out where nothing measures them
               (ReToon, #149); no pressure shows "--". AQ label is appended only when we actually have
               air-quality data to classify. */
            char buf[200];
            char bar[24];
            snprintf(bar, sizeof bar, "%s --", tr("CV", "CH"));
            if (toon_state.water_pressure > 0.1f)
                snprintf(bar,  sizeof bar,  "%s %.1f bar", tr("CV", "CH"), toon_state.water_pressure);
#ifndef TOON1
            /* TVOC / eCO2 / air-quality come from the eCO2/TVOC air sensor
               that only Toon 2 has -- on Toon 1 the row is just CH pressure. */
            char air[64];
            cl_air_text(air, sizeof air, "CO2 %d ppm", "  ", "TVOC %d ppb");
            const char * aql = air_quality_label(toon_state.eco2, toon_state.tvoc);
            if (*aql)
                snprintf(buf, sizeof buf, tr("%s  %s  Lucht: %s", "%s  %s  Air: %s"), air, bar, aq_word(aql));
            else
                snprintf(buf, sizeof buf, "%s", bar);
#else
            snprintf(buf, sizeof buf, "%s", bar);
#endif
            ui_label_set_text(lbl_metrics, buf);
            ui_obj_clear_flag(lbl_metrics, LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* Water: ONE tap, red while the boiler makes hot water, blue for cold
     * water only, with the water flow ("8.5 L/m", or "+12.0 L" just after;
     * energy.h: HomeWizard, meter adapter, Eneco) next to it in the same
     * colour. */
    int water_txt = 0;
    if (dim_lbl_water && water_available()) {
        float lpm = water_now_lpm(), sl = water_session_l();
        if (lpm > 0.05f) {
            ui_label_set_text_fmt(dim_lbl_water, "%.1f L/m", lpm);
            water_txt = 1;
        } else if (sl > 0) {
            ui_label_set_text_fmt(dim_lbl_water, "+%.1f L", sl);
            water_txt = 1;
        }
    }
    if (dim_img_water) ui_obj_add_flag(dim_img_water, LV_OBJ_FLAG_HIDDEN);   /* the tap is the water icon */
    if (dim_img_drop)  ui_obj_add_flag(dim_img_drop,  LV_OBJ_FLAG_HIDDEN);   /* the tap has its own drop */
    if (dim_img_faucet && dim_lbl_water) {
        uint32_t col = toon_state.dhw_on ? UI_FLAME : 0x66bbff;
        if (toon_state.dhw_on || water_txt) {
            ui_obj_set_style_img_recolor(dim_img_faucet, lv_color_hex(col), 0);
            ui_obj_clear_flag(dim_img_faucet, LV_OBJ_FLAG_HIDDEN);
        } else {
            ui_obj_add_flag(dim_img_faucet, LV_OBJ_FLAG_HIDDEN);
        }
        if (water_txt) {
            ui_obj_set_style_text_color(dim_lbl_water, lv_color_hex(col), 0);
            ui_obj_clear_flag(dim_lbl_water, LV_OBJ_FLAG_HIDDEN);
        } else {
            ui_obj_add_flag(dim_lbl_water, LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* Show the radiator-with-flame glyph next to the indoor temp when the
     * boiler is firing CH — original-Toon style. No "90 C" target text:
     * the glyph itself is the signal. */
    dim_flame_apply(dim_img_flame);
    if (lbl_burner) ui_obj_add_flag(lbl_burner, LV_OBJ_FLAG_HIDDEN);

    /* Vent — fan icon spin tracks fan_rpm; label shows the ventilation MODE
       (Low/High/Auto/Medium/Timer) + pct + remaining ("Auto 3 %" or
       "Timer 25m 100 %"). The mode word comes from fan_info if the firmware
       still publishes FanInfo, else from last_cmd (the itho/lastcmd MQTT
       topic) — current firmware dropped FanInfo so last_cmd is the source.
       Both are already swap-corrected to the user-intent label. Online/offline
       (itho/lwt) is shown on the HOME tile, not here. */
    if (dim_vent_fan && dim_vent_lbl && dim_vent_sub) {
        if (vent_state.connected && vent_state.itho_online == 0) {
            /* Itho reported itself offline via its MQTT LWT — show that
               (overrides the mode) and park the spinner. Normal case below
               shows what it's doing (mode + %). */
            ui_label_set_text(dim_vent_lbl, tr("offline", "offline"));
            ui_label_set_text(dim_vent_sub, "");
            dim_vent_apply_anim(0);
            dim_vent_place();
            ui_obj_clear_flag(dim_vent_fan, LV_OBJ_FLAG_HIDDEN);
            ui_obj_clear_flag(dim_vent_lbl, LV_OBJ_FLAG_HIDDEN);
            ui_obj_clear_flag(dim_vent_sub, LV_OBJ_FLAG_HIDDEN);
        } else if (vent_state.connected) {
            /* the mode word big, the speed (and the minutes left of a timer) small under it */
            ui_label_set_text(dim_vent_lbl, vent_mode_label());
            if (vent_state.remaining_min > 0)
                ui_label_set_text_fmt(dim_vent_sub, "%d%%  %dm"   /* no middle dot: the fonts lack it */,
                                      vent_state.speed_pct, vent_state.remaining_min);
            else
                ui_label_set_text_fmt(dim_vent_sub, "%d%%", vent_state.speed_pct);
            dim_vent_apply_anim(vent_state.fan_rpm);
            dim_vent_place();
            ui_obj_clear_flag(dim_vent_fan, LV_OBJ_FLAG_HIDDEN);
            ui_obj_clear_flag(dim_vent_lbl, LV_OBJ_FLAG_HIDDEN);
            ui_obj_clear_flag(dim_vent_sub, LV_OBJ_FLAG_HIDDEN);
        } else {
            ui_obj_add_flag(dim_vent_fan, LV_OBJ_FLAG_HIDDEN);
            ui_obj_add_flag(dim_vent_lbl, LV_OBJ_FLAG_HIDDEN);
            ui_obj_add_flag(dim_vent_sub, LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* Life360 — two lines in the FAMILY block. Name prefix + address;
     * colour still identifies who's who. Hidden until data lands. */
    if (dim_lbl_life360_a) {
        if (ha_state.loc_a[0]) {
            ui_label_set_text_fmt(dim_lbl_life360_a, "%s: %s",
                                  settings.life360_a_name[0] ? settings.life360_a_name : "A",
                                  ha_state.loc_a);
            ui_obj_clear_flag(dim_lbl_life360_a, LV_OBJ_FLAG_HIDDEN);
        } else {
            ui_obj_add_flag(dim_lbl_life360_a, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (dim_lbl_life360_b) {
        if (ha_state.loc_b[0]) {
            ui_label_set_text_fmt(dim_lbl_life360_b, "%s: %s",
                                  settings.life360_b_name[0] ? settings.life360_b_name : "B",
                                  ha_state.loc_b);
            ui_obj_clear_flag(dim_lbl_life360_b, LV_OBJ_FLAG_HIDDEN);
        } else {
            ui_obj_add_flag(dim_lbl_life360_b, LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* Forecast strip: 5 days, weekday + max temperature + lighter icon (#49). */
    dim_fc_paint_strip(dim_fc_blk, WEATHER_FORECAST_DAYS);
    if (dim_wxn) {
        wxn_data_t d;
        memset(&d, 0, sizeof d);
        if (settings.show_dim_weather && weather_state.connected) {
            d.valid = 1;
            d.temp = weather_display_temp();
            snprintf(d.icon, sizeof d.icon, "%s", weather_state.current_icon);
            if (!d.icon[0] && weather_state.day_count > 0)
                snprintf(d.icon, sizeof d.icon, "%s", weather_state.days[0].icon);
            weather_other_temp_text(d.other, sizeof d.other);
            if (settings.show_dim_place && settings.weather_location[0])
                snprintf(d.place, sizeof d.place, "%s", settings.weather_location);
            lv_obj_clear_flag(wxn_obj(dim_wxn), LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(wxn_obj(dim_wxn), LV_OBJ_FLAG_HIDDEN);
        }
        wxn_set(dim_wxn, &d);
    }

    /* Waste: next upcoming pickup — simplified and persistent for symmetry. */
    if (waste_icon && lbl_waste) {
        if (settings.show_dim_waste && waste_state.connected) {
            waste_pickup_t wp;
            /* Honour dim_waste_lead_days and dim_waste_hour: alert window starts at
               dim_waste_hour N days before pickup, and ends at dim_waste_hour on collection day. */
            int within = waste_get_dim_pickup(&wp, settings.dim_waste_lead_days, settings.dim_waste_hour);
            if (within) {
                char l_short[48];
                waste_shorten_label(wp.labels, l_short, sizeof l_short);
                const char * l_clean = l_short;
                /* Same day, two types ("Papier+Plastic") → one icon per type.
                   Split on the first '+'. */
                char t1[48], t2[48] = "";
                snprintf(t1, sizeof t1, "%s", l_clean);
                char * plus = strchr(t1, '+');
                if (plus) {
                    *plus = 0;
                    const char * p2 = plus + 1; while (*p2 == ' ') p2++;
                    snprintf(t2, sizeof t2, "%s", p2);
                    size_t n = strlen(t1); while (n && t1[n-1] == ' ') t1[--n] = 0;
                }
                /* the dim screen is always dark (black, or a dark theme's background with
                 * "Thema ook op dimscherm", which is off in Licht): dark-background colours.
                 * The icons are 80 px; two side by side shrink so they fit a narrow (2 wide) block. */
                int isz = 80;
                if (t2[0] && waste_box_w > 0 && waste_box_w - 6 < 2 * 80 + 4) isz = (waste_box_w - 6 - 4) / 2;
                if (isz < 32) isz = 32;
                int sh = isz / 2 + 2;
                wasteicon_set_on(waste_icon, t1, isz, 255, 0);
                ui_obj_align(waste_icon, LV_ALIGN_TOP_MID, t2[0] ? -sh : 0, 8);
                if (waste_icon_2) {
                    if (t2[0]) {
                        wasteicon_set_on(waste_icon_2, t2, isz, 255, 0);
                        ui_obj_align(waste_icon_2, LV_ALIGN_TOP_MID, sh, 8);
                        ui_obj_clear_flag(waste_icon_2, LV_OBJ_FLAG_HIDDEN);
                    } else ui_obj_add_flag(waste_icon_2, LV_OBJ_FLAG_HIDDEN);
                }

                char when[32];
                waste_when_text(wp.date, when, sizeof when);          /* "Morgen" or "wo 16 dec" */
                ui_label_set_text_fmt(lbl_waste, "%s: %s", when, l_clean);
                /* the text right under the icons: smaller icons leave room for a second line */
                ui_obj_align(lbl_waste, LV_ALIGN_TOP_MID, 0, 8 + isz + ((DISP_VER < 600) ? 2 : 4));
                ui_obj_clear_flag(waste_icon, LV_OBJ_FLAG_HIDDEN);
                ui_obj_clear_flag(lbl_waste,  LV_OBJ_FLAG_HIDDEN);
            } else if (settings.dim_waste_lead_days <= 0) {
                /* Filter off and genuinely no upcoming pickup → dimmed placeholder. */
                wasteicon_set_on(waste_icon, "", 80, 100, 0);   /* dimmed */
                ui_label_set_text(lbl_waste, tr("Geen", "None"));
                ui_obj_align(lbl_waste, LV_ALIGN_TOP_MID, 0, (DISP_VER < 600) ? 90 : 92);
                if (waste_icon_2) ui_obj_add_flag(waste_icon_2, LV_OBJ_FLAG_HIDDEN);
                ui_obj_clear_flag(waste_icon, LV_OBJ_FLAG_HIDDEN);
                ui_obj_clear_flag(lbl_waste,  LV_OBJ_FLAG_HIDDEN);
            } else {
                /* Lead filter on but the next pickup is beyond the window → hide. */
                ui_obj_add_flag(waste_icon, LV_OBJ_FLAG_HIDDEN);
                ui_obj_add_flag(lbl_waste,  LV_OBJ_FLAG_HIDDEN);
                if (waste_icon_2) ui_obj_add_flag(waste_icon_2, LV_OBJ_FLAG_HIDDEN);
            }
        } else {
            ui_obj_add_flag(waste_icon, LV_OBJ_FLAG_HIDDEN);
            ui_obj_add_flag(lbl_waste,  LV_OBJ_FLAG_HIDDEN);
            if (waste_icon_2) ui_obj_add_flag(waste_icon_2, LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* Energy block: power now (W) + gas today (m³; the trailing hour in m³/h when
     * there is no day total) + solar (W) + electricity day (kWh), each a value +
     * fixed-full-scale mini-bar. Energy follows settings.energy_source (Toon vs
     * HWE); solar follows energy_solar_w().
     * The whole block can be toggled off via the existing show_dim_bars setting. */
    if (en_bars[0].lbl) {
        float e = energy_power_w();                /* below 0: delivering back */
        int   e_conn = energy_connected();
        if (!e_conn) e = 0;

        float g_today = energy_gas_today_m3();
        float g = g_today >= 0 ? g_today : energy_gas_hour_m3();

        int   s_conn = energy_have_solar();
        float s = energy_solar_w();
        if (s < 0) s = 0;

        float ed = energy_elec_today_kwh();
        day_totals_t dt;
        day_totals_get(&dt);
        float wt = energy_water_today_m3();

        char val[EN_N][16], unit[EN_N][16];
        float ratio[EN_N], mark[EN_N] = { -1, -1, -1, -1, -1, -1 };
        for (int i = 0; i < EN_N; i++) { snprintf(val[i], 16, "--"); snprintf(unit[i], 16, "kWh"); }

        /* Stroom nu / Zon nu: the scale is "Volle balk stroom nu", else the connection (Scherm > Schalen), square-root so
         * 100 W shows. Delivering back: the same scale. */
        en_fmt_w(val[EN_PWR], unit[EN_PWR], 16, e_conn, e);
        ratio[EN_PWR] = energy_bar_ratio(e < 0 ? -e : e);
        en_fmt_w(val[EN_SOL], unit[EN_SOL], 16, s_conn, s);
        ratio[EN_SOL] = energy_bar_ratio(s);

        /* the gas of today, or 2 m³/h per hour when there is no day total */
        snprintf(unit[EN_GAS], 16, g >= 0 && g_today < 0 ? "m³/h" : "m³");
        if (g >= 0) en_fmt(val[EN_GAS], 16, g);
        ratio[EN_GAS] = g_today >= 0 || g < 0
            ? en_day_ratio(g, DAVG_GAS, settings.dim_gas_max_m3 > 0 ? (float)settings.dim_gas_max_m3 : 5.0f, 0, &mark[EN_GAS])
            : g / DIM_G_FULL_M3H;

        if (ed >= 0) en_fmt(val[EN_EDAY], 16, ed);
        ratio[EN_EDAY] = en_day_ratio(ed, DAVG_ELEC, settings.dim_elec_max_kwh > 0 ? (float)settings.dim_elec_max_kwh : 15.0f, 0, &mark[EN_EDAY]);
        if (dt.sun_kwh >= 0) en_fmt(val[EN_SDAY], 16, dt.sun_kwh);
        ratio[EN_SDAY] = en_day_ratio(dt.sun_kwh, DAVG_SUN, 0, 15.0f, &mark[EN_SDAY]);
        snprintf(unit[EN_WATER], 16, "L");
        if (wt >= 0) snprintf(val[EN_WATER], 16, "%d", (int)(wt * 1000.0f + 0.5f));
        ratio[EN_WATER] = en_day_ratio(wt, DAVG_WATER, 0, 0.3f, &mark[EN_WATER]);

        const char * const name[EN_N] = {
            tr("Stroom nu", "Power now"), g_today >= 0 ? tr("Gas vandaag", "Gas today") : tr("Gas per uur", "Gas per hour"),
            tr("Zon nu", "Solar now"), tr("Stroom vandaag", "Power today"), tr("Zon vandaag", "Solar today"),
            tr("Water vandaag", "Water today") };
        const char * const brief[EN_N] = { tr("nu", "now"), "gas", tr("zon", "solar"), tr("vandaag", "today"), tr("zon", "solar"), "water" };
        static const uint32_t col[EN_N][2] = { { EN_GREEN, EN_LIME }, { EN_GREEN, EN_LIME }, { 0xE5A93B, 0xFFD54F },
                                               { EN_GREEN, EN_LIME }, { 0xE5A93B, 0xFFD54F }, { 0x3A8FD9, 0x6FC3FF } };

        /* show_dim_bars off: the blocks are empty. dim_bars_vertical: lying mini-bars or standing bars in segments. */
        int show = settings.show_dim_bars, vert = settings.dim_bars_vertical;
        for (int i = 0; i < EN_N; i++) {
            en_bar_t * b = &en_bars[i];
            char both[34];
            snprintf(both, sizeof both, "%s %s", val[i], unit[i]);
            en_set_bar(b, ratio[i], both, name[i], brief[i]);
            int exp = i == EN_PWR && e < 0;
            en_set_vbar(b, ratio[i], val[i], unit[i], brief[i], exp ? EN_EXPORT : col[i][0], exp ? EN_EXPORT : col[i][1]);
            en_set_mark(b, mark[i], show, vert);
            lv_obj_t * const lying[] = { b->track, b->lbl }, * const standing[] = { b->vlbl, b->vunit };
            for (int k = 0; k < 2; k++) {
                if (show && !vert) ui_obj_clear_flag(lying[k], LV_OBJ_FLAG_HIDDEN);
                else               ui_obj_add_flag(lying[k], LV_OBJ_FLAG_HIDDEN);
                if (!standing[k]) continue;
                if (show && vert) ui_obj_clear_flag(standing[k], LV_OBJ_FLAG_HIDDEN);
                else              ui_obj_add_flag(standing[k], LV_OBJ_FLAG_HIDDEN);
            }
            for (int k = 0; k < DIM_GRID_NSEG; k++) {
                if (show && vert) ui_obj_clear_flag(b->segs[k], LV_OBJ_FLAG_HIDDEN);
                else              ui_obj_add_flag(b->segs[k], LV_OBJ_FLAG_HIDDEN);
            }
        }
        en_power_colors(&en_bars[EN_PWR], e);
    }

    /* Agenda / Calendar block: grouped by day, as the agenda tile on home */
    dim_agenda_fill();

    if (dim_rain_rg) {
        buienradar_rain_snapshot_t rsnap;
        buienradar_rain_get_snapshot(&rsnap);
        rg_set_snapshot(dim_rain_rg, &rsnap, RG_SPAN_3H);
    }
}

/* Built once and kept: apply_big_font() below re-applies the big font
 * (thin/bold setting) on every load; refresh_cb() then re-aligns the clock
 * and the icons. */
/* Widest rendering of two digits whose first one is first_lo..first_hi. */
static int clock_pair_w(const lv_font_t * f, char first_lo, char first_hi) {
    int best = 0;
    for (char a = first_lo; a <= first_hi; a++)
        for (char b = '0'; b <= '9'; b++) {
            char s[3] = { a, b, 0 };
            lv_point_t sz;
            lv_txt_get_size(&sz, s, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            if (sz.x > best) best = sz.x;
        }
    return best;
}

/* The clock font: the big dim font when every time (00:00..23:59) fits the
 * clock's block, else a step smaller (a 3-wide block on the Toon 1 is only
 * 200 px, and the thin digits differ in width: "13:51" fitted, "13:53" did
 * not). Before going down a size the gap around the colon shrinks. Sets
 * clock_gap. */
static const lv_font_t * clock_font(void) {
    const lv_font_t * big = dim_big_font();
    clock_gap = 8;
    if (!bx_clock_box) return big;
    lv_obj_update_layout(bx_clock_box);
    int avail = lv_obj_get_content_width(bx_clock_box) - 4;
    if (avail <= 0) return big;
    const lv_font_t * cand[4]; int n = 0;
    cand[n++] = big;
    if (big != &lv_font_montserrat_76_thin && big != &lv_font_montserrat_76_bold)
        cand[n++] = settings.dim_thin_font ? &lv_font_montserrat_76_thin : &lv_font_montserrat_76_bold;
    cand[n++] = &lv_font_montserrat_64_custom;
    for (int i = 0; i < n; i++) {
        int hw = clock_pair_w(cand[i], '0', '2'), mw = clock_pair_w(cand[i], '0', '5');
        int side = hw > mw ? hw : mw;
        lv_point_t c;
        lv_txt_get_size(&c, ":", cand[i], 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        for (int gap = 8; gap >= 2; gap -= 3)
            if (2 * side + c.x + 2 * gap <= avail) { clock_gap = gap; return cand[i]; }
    }
    clock_gap = 2;
    return cand[n - 1];
}

static void apply_big_font(void) {
    lv_obj_t * big[] = { lbl_clock_colon, lbl_clock_h, lbl_clock_m };
    const lv_font_t * f = clock_font();
    for (unsigned i = 0; i < sizeof big / sizeof big[0]; i++)
        if (big[i] && lv_obj_get_style_text_font(big[i], LV_PART_MAIN) != f)
            ui_obj_set_style_text_font(big[i], f, 0);
    if (lbl_temp && lv_obj_get_style_text_font(lbl_temp, LV_PART_MAIN) != dim_thermo_font())
        ui_obj_set_style_text_font(lbl_temp, dim_thermo_font(), 0);
}

#ifdef SIM
lv_obj_t * screen_dim_sim_wall(void) { return dim_wall; }
void screen_dim_sim_forget(void) { scr_root = NULL; }          /* dim-bars-test: the next create() builds a new one */
#endif
static void dim_wall_changed(void) { dim_wall_update(); dim_theme_apply(); }

static void on_screen_loaded(lv_event_t * e) {
    (void)e;
    apply_big_font();
    dim_theme_apply();          /* the option or the theme may have changed */
    refresh_cb(NULL);
}
static void on_screen_unloaded(lv_event_t * e) { (void)e; tile_app_frame(); }     /* the apps' blocks hear that they are off */

/* The dim screen: blocks placed on a grid by the dim layout (layout.c, edited in
 * "Dim indeling"). screen_dim_create() in screen_dim.c opens this. */
lv_obj_t * screen_dim_grid_create(void) {
    if (scr_root) return scr_root;

    scr_root = lv_obj_create(NULL);
    ui_obj_set_style_bg_color(scr_root, lv_color_hex(0x000000), 0);
    ui_obj_set_style_bg_opa(scr_root, LV_OPA_COVER, 0);
    ui_obj_clear_flag(scr_root, LV_OBJ_FLAG_SCROLLABLE);

    dim_wall = lv_img_create(scr_root);      /* first: behind everything */
    ui_obj_add_flag(dim_wall, LV_OBJ_FLAG_HIDDEN);
    dim_wall_update();
    wallpaper_on_change(dim_wall_changed);

    /* Package banner overlay (hidden when queue empty). Attached BEFORE
     * the wake-tap event handler so its CLICKABLE flag wins over the
     * screen-wide wake — tapping the banner dismisses it without also
     * waking the home screen. */
    packages_banner_attach(scr_root);

    /* Whole screen is a wake target. */
    ui_obj_add_flag(scr_root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(scr_root, on_wake_tap, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(scr_root, on_screen_loaded, LV_EVENT_SCREEN_LOADED, NULL);
    lv_obj_add_event_cb(scr_root, on_screen_unloaded, LV_EVENT_SCREEN_UNLOADED, NULL);

    /* Clock — the big dim font, or a step smaller when it does not fit
     * (clock_font()), inside its customizable dim box (DB_CLOCK) */
    lv_obj_t * bx_clock = dim_box(DB_CLOCK, NULL, NULL);
    bx_clock_box = bx_clock;
    const lv_font_t * clk_f = clock_font();   /* fits the block (sets clock_gap) */
    lbl_clock_colon = lv_label_create(bx_clock);
    ui_obj_set_style_text_color(lbl_clock_colon, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_text_font(lbl_clock_colon, clk_f, 0);
    ui_label_set_text(lbl_clock_colon, ":");
    ui_obj_align(lbl_clock_colon, LV_ALIGN_CENTER, 0, 0);

    lbl_clock_h = lv_label_create(bx_clock);
    ui_obj_set_style_text_color(lbl_clock_h, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_text_font(lbl_clock_h, clk_f, 0);
    ui_label_set_text(lbl_clock_h, "--");

    lbl_clock_m = lv_label_create(bx_clock);
    ui_obj_set_style_text_color(lbl_clock_m, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_text_font(lbl_clock_m, clk_f, 0);
    ui_label_set_text(lbl_clock_m, "--");

    lv_obj_update_layout(lbl_clock_colon);
    lv_obj_update_layout(lbl_clock_h);
    lv_obj_update_layout(lbl_clock_m);
    lv_obj_align_to(lbl_clock_h, lbl_clock_colon, LV_ALIGN_OUT_LEFT_MID, -clock_gap, 0);
    lv_obj_align_to(lbl_clock_m, lbl_clock_colon, LV_ALIGN_OUT_RIGHT_MID, clock_gap, 0);

    /* Date — inside its customizable dim box (DB_DATE) */
    int dw = 0, dh = 0;
    lv_obj_t * bx_date = dim_box(DB_DATE, &dw, &dh);
    s_date_box_w = dw;
    s_date_box_h = dh;
    lbl_date = lv_label_create(bx_date);
    ui_obj_set_style_text_color(lbl_date, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_text_font(lbl_date, SF(28), 0);
    lv_obj_set_style_text_align(lbl_date, LV_TEXT_ALIGN_CENTER, 0);
    ui_label_set_text(lbl_date, "");
    ui_obj_align(lbl_date, LV_ALIGN_CENTER, 0, 0);

    /* ===== peripheral blocks — each rendered INSIDE its grid cell so the
     * "Dim indeling" editor is true WYSIWYG (content lands where the cell is).
     * Within a box, offsets are raw px (the box is already cell-sized). ===== */
    const int t1 = (DISP_VER < 600); (void)t1;

    /* ---- WEATHER ---- */
    int wbw = 0, wbh = 0;
    lv_obj_t * bx_w = dim_box(DB_WEATHER, &wbw, &wbh);

    /* The generic "weather now" block (wxblock.c): temperature, icon under it
     * with the other temperature beside the icon, the place under that when the
     * block has room. It picks the biggest dim font that fits the block. */
    int wy = SY(26);
    /* Line the outside temp up with the clock: both use the same big font, so
     * equal label tops give equal digit tops. Only when the two tops are within
     * a few pixels (same row band in the dim editor): a clock further down, as
     * in the default layout, must not eat the weather block's height. */
    if (g_dim_blocks[DB_CLOCK].visible && lbl_clock_colon) {
        lv_obj_update_layout(scr_root);
        lv_area_t ca, wa;
        lv_obj_get_coords(lbl_clock_colon, &ca);
        lv_obj_get_coords(bx_w, &wa);
        lv_coord_t dy = ca.y1 - wa.y1;
        if (dy >= 0 && dy < SY(30)) wy = dy;
    }
    int wh = wbh > 0 ? wbh - wy : SY(260);
    if (wh < 24) wh = 24;
    dim_wxn = wxn_create(bx_w, 0, wy, wbw > 0 ? wbw : SX(300), wh,
                         WXN_DIM | WXN_ICON_BELOW | WXN_PLACE);

    /* Moon phase icon removed per CR11 */

    /* ---- WASTE: bin icon(s) centred top, label centred below ---- */
    int sbw = 0, sbh = 0; lv_obj_t * bx_s = dim_box(DB_WASTE, &sbw, &sbh); (void)sbh;
    waste_box_w = sbw;
    waste_icon = wasteicon_create(bx_s, 80);
    ui_obj_align(waste_icon, LV_ALIGN_TOP_MID, -6, 8);
    ui_obj_add_flag(waste_icon, LV_OBJ_FLAG_HIDDEN);

    waste_icon_2 = wasteicon_create(bx_s, 80);
    ui_obj_align(waste_icon_2, LV_ALIGN_TOP_MID, 46, 8);
    ui_obj_add_flag(waste_icon_2, LV_OBJ_FLAG_HIDDEN);

    lbl_waste = lv_label_create(bx_s);
    ui_obj_set_style_text_color(lbl_waste, lv_color_hex(0xbbbbbb), 0);
    ui_obj_set_style_text_font(lbl_waste, (DISP_VER < 600) ? &lv_font_montserrat_14 : &lv_font_montserrat_18, 0);
    lv_obj_set_width(lbl_waste, sbw - 8);
    lv_obj_set_style_text_align(lbl_waste, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(lbl_waste, LV_LABEL_LONG_WRAP);
    ui_obj_align(lbl_waste, LV_ALIGN_TOP_MID, 0, (DISP_VER < 600) ? 90 : 92);
    ui_obj_add_flag(lbl_waste, LV_OBJ_FLAG_HIDDEN);

    /* ---- THERMO: indoor temp + setpoint/program state below ---- */
    int tbw = 0, tbh = 0; lv_obj_t * bx_t = dim_box(DB_THERMO, &tbw, &tbh); (void)tbh;
    lbl_temp = lv_label_create(bx_t);
    ui_obj_set_style_text_color(lbl_temp, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_text_font(lbl_temp, dim_thermo_font(), 0);
    ui_label_set_text(lbl_temp, "--.-°");
    lv_obj_update_layout(lbl_temp);
    thermo_place_temp();

    lbl_setpoint = lv_label_create(bx_t);
    ui_obj_set_style_text_color(lbl_setpoint, lv_color_hex(0xdddddd), 0);
    /* Setpoint line and status icons under the temperature. A 2-row block is
     * too low for both at the normal size (the icons were cut off at the
     * bottom): smaller text, both moved up. From 6 columns wide (3+ rows)
     * the text is a little larger, there is room for it. */
    int low = g_dim_blocks[DB_THERMO].h <= 2;
    int rows = g_dim_blocks[DB_THERMO].h;
    int sp_y = (DISP_VER < 600 ? 28 : 34);
    int st_y = sp_y + SY(30);
    if (rows <= 2) {           /* icons may touch the bottom of the block */
        sp_y = DISP_VER < 600 ? 21 : 26;
        st_y = sp_y + SY(28);
    } else if (rows == 3) {    /* more room between text and icons, clear of the bottom */
        sp_y = DISP_VER < 600 ? 23 : 28;
        st_y = sp_y + SY(40);
    } else {                   /* 4+ rows: plenty of room, keep the icons well clear of the text */
        st_y = sp_y + SY(46);
    }
    ui_obj_set_style_text_font(lbl_setpoint,
                               low ? SF(18) : (g_dim_blocks[DB_THERMO].w >= 6 ? SF(24) : SF(20)), 0);
    /* Never into the temperature's box: with these offsets the boxes overlapped
     * 4-5 px, and wide digits ("30.5") then read as touching the setpoint. Move
     * the setpoint (and the icons under it) down by exactly the overlap. */
    {
        lv_obj_update_layout(bx_t);
        lv_coord_t t_bottom = lv_obj_get_y(lbl_temp) + lv_obj_get_height(lbl_temp);
        lv_coord_t sp_top = lv_obj_get_content_height(bx_t) / 2 + sp_y
                          - lv_font_get_line_height(lv_obj_get_style_text_font(lbl_setpoint, LV_PART_MAIN)) / 2;
        if (sp_top < t_bottom) { st_y += t_bottom - sp_top; sp_y += t_bottom - sp_top; }
    }
    lv_obj_set_width(lbl_setpoint, (tbw > 0) ? tbw : LV_PCT(100));
    lv_obj_set_style_text_align(lbl_setpoint, LV_TEXT_ALIGN_CENTER, 0);
    ui_label_set_text(lbl_setpoint, "");
    ui_obj_align(lbl_setpoint, LV_ALIGN_CENTER, 0, sp_y);

    lbl_program  = NULL;
    lbl_metrics  = NULL;
    lbl_burner   = NULL;

    /* Status row under the setpoint line: radiator (CH firing), then one tap
     * (red: hot water, blue: cold water only) with the water flow
     * ("12.4 L/m", energy.h) next to it.
     * A flex row, centred, so whatever is visible sits side by side and the
     * row re-centres when an icon appears or the text changes. (The water
     * flow used to be a separate row in the radiator's spot: user photo of
     * the radiator running through "19.5 L/m".) */
    lv_obj_t * wrow = lv_obj_create(bx_t);
    lv_obj_remove_style_all(wrow);
    lv_obj_set_size(wrow, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(wrow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(wrow, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(wrow, 8, 0);
    ui_obj_clear_flag(wrow, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    ui_obj_align(wrow, LV_ALIGN_CENTER, 0, st_y);

    dim_img_flame = lv_img_create(wrow);
    ui_img_set_src(dim_img_flame, &icon_radiator);
    lv_img_set_zoom(dim_img_flame, 256);
    ui_obj_set_style_img_recolor(dim_img_flame, lv_color_hex(UI_FLAME), 0);
    ui_obj_set_style_img_recolor_opa(dim_img_flame, 255, 0);
    ui_obj_add_flag(dim_img_flame, LV_OBJ_FLAG_HIDDEN);
    flame_anim_attach(dim_img_flame);

    dim_img_faucet = lv_img_create(wrow);
    ui_img_set_src(dim_img_faucet, &icon_faucet);
    lv_img_set_zoom(dim_img_faucet, 256);
    ui_obj_set_style_img_recolor(dim_img_faucet, lv_color_hex(UI_FLAME), 0);
    ui_obj_set_style_img_recolor_opa(dim_img_faucet, 255, 0);
    ui_obj_add_flag(dim_img_faucet, LV_OBJ_FLAG_HIDDEN);

    dim_img_drop = lv_img_create(wrow);
    ui_img_set_src(dim_img_drop, &icon_drop);
    lv_img_set_zoom(dim_img_drop, 256);
    ui_obj_set_style_img_recolor(dim_img_drop, lv_color_hex(UI_FLAME), 0);
    ui_obj_set_style_img_recolor_opa(dim_img_drop, 255, 0);
    ui_obj_add_flag(dim_img_drop, LV_OBJ_FLAG_HIDDEN);

    dim_img_water = lv_img_create(wrow);
    ui_img_set_src(dim_img_water, &icon_drop);
    lv_img_set_zoom(dim_img_water, 256);
    ui_obj_set_style_img_recolor(dim_img_water, lv_color_hex(0x66bbff), 0);
    ui_obj_set_style_img_recolor_opa(dim_img_water, 255, 0);
    ui_obj_add_flag(dim_img_water, LV_OBJ_FLAG_HIDDEN);

    dim_lbl_water = lv_label_create(wrow);
    ui_obj_set_style_text_color(dim_lbl_water, lv_color_hex(0x66bbff), 0);
    ui_obj_set_style_text_font(dim_lbl_water, &lv_font_montserrat_22, 0);
    ui_label_set_text(dim_lbl_water, "");
    ui_obj_add_flag(dim_lbl_water, LV_OBJ_FLAG_HIDDEN);

    /* ---- VENT: small fan, the mode word big next to it, the speed small under the word ---- */
    int vbw = 0, vbh = 0; lv_obj_t * bx_v = dim_box(DB_VENT, &vbw, &vbh);
    dim_vent_bw = vbw; dim_vent_bh = vbh;
    dim_vent_fan = lv_img_create(bx_v);
    ui_img_set_src(dim_vent_fan, &icon_fan);
    lv_img_set_zoom(dim_vent_fan, 102);              /* 80 px icon -> 32 px */
    ui_obj_set_style_img_recolor(dim_vent_fan, lv_color_hex(0xbbbbbb), 0);
    ui_obj_set_style_img_recolor_opa(dim_vent_fan, 255, 0);
    lv_img_set_pivot(dim_vent_fan, 40, 40);
    ui_obj_align(dim_vent_fan, LV_ALIGN_TOP_LEFT, 0, 0);
    ui_obj_add_flag(dim_vent_fan, LV_OBJ_FLAG_HIDDEN);

    dim_vent_lbl = lv_label_create(bx_v);
    ui_obj_set_style_text_color(dim_vent_lbl, lv_color_hex(0xbbbbbb), 0);
    ui_obj_set_style_text_font(dim_vent_lbl, &lv_font_montserrat_24, 0);
    ui_label_set_text(dim_vent_lbl, "--");
    lv_label_set_long_mode(dim_vent_lbl, LV_LABEL_LONG_DOT);
    ui_obj_add_flag(dim_vent_lbl, LV_OBJ_FLAG_HIDDEN);

    dim_vent_sub = lv_label_create(bx_v);
    ui_obj_set_style_text_color(dim_vent_sub, lv_color_hex(0x787878), 0);
    ui_obj_set_style_text_font(dim_vent_sub, &lv_font_montserrat_14, 0);
    ui_label_set_text(dim_vent_sub, "");
    ui_obj_add_flag(dim_vent_sub, LV_OBJ_FLAG_HIDDEN);
    dim_vent_place();

    /* ---- FAMILY: Life360 lines stacked, right-aligned ---- */
    int fbw = 0, fbh = 0; lv_obj_t * bx_f = dim_box(DB_FAMILY, &fbw, &fbh); (void)fbh;
    dim_lbl_life360_a = lv_label_create(bx_f);
    ui_obj_set_style_text_color(dim_lbl_life360_a, lv_color_hex(0x88aaff), 0);
    ui_obj_set_style_text_font(dim_lbl_life360_a, &lv_font_montserrat_18, 0);
    lv_obj_set_width(dim_lbl_life360_a, fbw - 8);
    lv_obj_set_style_text_align(dim_lbl_life360_a, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(dim_lbl_life360_a, LV_LABEL_LONG_DOT);
    ui_label_set_text(dim_lbl_life360_a, "");
    ui_obj_align(dim_lbl_life360_a, LV_ALIGN_TOP_RIGHT, -4, 8);
    ui_obj_add_flag(dim_lbl_life360_a, LV_OBJ_FLAG_HIDDEN);

    dim_lbl_life360_b = lv_label_create(bx_f);
    ui_obj_set_style_text_color(dim_lbl_life360_b, lv_color_hex(0xff88cc), 0);
    ui_obj_set_style_text_font(dim_lbl_life360_b, &lv_font_montserrat_18, 0);
    lv_obj_set_width(dim_lbl_life360_b, fbw - 8);
    lv_obj_set_style_text_align(dim_lbl_life360_b, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(dim_lbl_life360_b, LV_LABEL_LONG_DOT);
    ui_label_set_text(dim_lbl_life360_b, "");
    ui_obj_align(dim_lbl_life360_b, LV_ALIGN_TOP_RIGHT, -4, 34);
    ui_obj_add_flag(dim_lbl_life360_b, LV_OBJ_FLAG_HIDDEN);

    waste_box_ptr = NULL;

    /* ---- FORECAST: 5 day columns across the block (#49): lighter icon with
     * weekday + max temperature next to it, larger print. ---- */
    int fcw = 0, fch = 0; lv_obj_t * bx_c = dim_box(DB_FORECAST, &fcw, &fch);
    int col_w = fcw / WEATHER_FORECAST_DAYS;
    for (int i = 0; i < WEATHER_FORECAST_DAYS; i++)
        dim_fc_blk[i] = dim_fc_build(bx_c, i * col_w, 0, col_w, fch);

    /* ---- STROOM, GAS, ZON, STROOM / ZON / WATER VANDAAG: separate blocks with one value and its bar each, so they can
     * be placed and sized on their own. ---- */
    static const struct { int block; uint32_t col; } EN[EN_N] = {
        [EN_PWR]  = { DB_ENERGY, 0xffffff }, [EN_GAS]  = { DB_GAS,  0xffffff }, [EN_SOL]   = { DB_SOLAR, 0xffcc00 },
        [EN_EDAY] = { DB_EDAY,   0xffffff }, [EN_SDAY] = { DB_SDAY, 0xffcc00 }, [EN_WATER] = { DB_WATER, 0x6fc3ff } };
    for (int i = 0; i < EN_N; i++) {
        int bw = 0, bh = 0;
        lv_obj_t * bx = dim_box(EN[i].block, &bw, &bh);
        en_make_bar(bx, bw - 8, 6, EN[i].col, &en_bars[i]);
        en_make_vbar(bx, bw, bh, &en_bars[i]);
    }

    /* ---- Klok Studio clock face (DB_CLOCKSTUDIO, #55) ---- */
    if (g_dim_blocks[DB_CLOCKSTUDIO].visible) {
        int kbw = 0, kbh = 0;
        lv_obj_t * bx_k = dim_box(DB_CLOCKSTUDIO, &kbw, &kbh);
        cs_create(bx_k, CS_DIM, CS_CTX_DIM, 0, 0, kbw, kbh);
    }

    /* ---- Binnenklimaat (DB_CLIMATE, #56): humidity big, caption, the
     * air-quality word in its colour, CO2 / TVOC. Toon 2 sensor. ---- */
    dim_cl_hum = dim_cl_q = dim_cl_air = NULL;
    if (g_dim_blocks[DB_CLIMATE].visible) {
        int cbw = 0, cbh = 0;
        lv_obj_t * bx = dim_box(DB_CLIMATE, &cbw, &cbh);
        lv_obj_t * col = lv_obj_create(bx);
        lv_obj_remove_style_all(col);
        lv_obj_set_size(col, cbw, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        ui_obj_clear_flag(col, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_center(col);
        int big = cbh >= SY(150);
        dim_cl_hum = lv_label_create(col);
        ui_obj_set_style_text_color(dim_cl_hum, lv_color_hex(0xffffff), 0);
        ui_obj_set_style_text_font(dim_cl_hum, big ? SF(48) : SF(36), 0);
        ui_label_set_text(dim_cl_hum, "--%");
        lv_obj_t * cap = lv_label_create(col);
        ui_obj_set_style_text_color(cap, lv_color_hex(0xc4dcee), 0);
        ui_obj_set_style_text_font(cap, SF(14), 0);
        ui_label_set_text(cap, tr("luchtvochtigheid", "humidity"));
        dim_cl_q = lv_label_create(col);
        ui_obj_set_style_text_font(dim_cl_q, SF(20), 0);
        ui_label_set_text(dim_cl_q, "");
        dim_cl_air = lv_label_create(col);
        ui_obj_set_style_text_color(dim_cl_air, lv_color_hex(0xc4dcee), 0);
        ui_obj_set_style_text_font(dim_cl_air, SF(14), 0);
        lv_obj_set_width(dim_cl_air, cbw);
        lv_obj_set_style_text_align(dim_cl_air, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(dim_cl_air, LV_LABEL_LONG_DOT);
        ui_label_set_text(dim_cl_air, "");
        dim_cl_wide = cbw >= SX(250);
        dim_climate_update();
    }

    /* ---- Ketel (DB_BOILER): flow, return, CH pressure and modulation as
     * "caption  value" rows (modulation only for OpenTherm). Both Toons. ---- */
    dim_bo_flow = dim_bo_ret = dim_bo_pres = dim_bo_mod = NULL;
    if (g_dim_blocks[DB_BOILER].visible) {
        int bbw = 0, bbh = 0;
        lv_obj_t * bx = dim_box(DB_BOILER, &bbw, &bbh);
        int pad = SX(12);
        int rw = bbw - 2 * pad;
        lv_obj_t * col = lv_obj_create(bx);
        lv_obj_remove_style_all(col);
        lv_obj_set_size(col, rw, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(col, bbh >= SY(150) ? SY(10) : SY(2), 0);
        ui_obj_clear_flag(col, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_center(col);
        /* four rows (flow, return, pressure, modulation) must fit a 2-row block */
        const lv_font_t * vf = bbh >= SY(190) ? SF(28) : bbh >= SY(130) ? SF(22) : SF(18);
        dim_bo_flow = dim_boiler_row(col, rw, tr("Aanvoer", "Flow"),     vf);
        dim_bo_ret  = dim_boiler_row(col, rw, tr("Retour", "Return"),    vf);
        dim_bo_pres = dim_boiler_row(col, rw, tr("Druk", "Pressure"),    vf);
        dim_bo_mod  = dim_boiler_row(col, rw, tr("Modulatie", "Modulation"), vf);
        dim_boiler_update();
    }

    /* ---- Stroomprijs (DB_PRICES): now and the coming hours, dynamic contract ---- */
    if (g_dim_blocks[DB_PRICES].visible) {
        int pbw = 0, pbh = 0;
        lv_obj_t * bx = dim_box(DB_PRICES, &pbw, &pbh);
        dim_prices_create(bx, pbw, pbh);
        dim_prices_update(dim_grey());
    }

    /* ---- Thermostaat (rond) (DB_DIAL): read-only dial. Both Toons. ---- */
    dim_dl_arc = dim_dl_room = dim_dl_sp = dim_dl_state = dim_dl_flame = NULL;
    dim_dl_col = 0xffffffff;
    if (g_dim_blocks[DB_DIAL].visible) {
        int bw = 0, bh = 0;
        lv_obj_t * bx = dim_box(DB_DIAL, &bw, &bh);
        int d = (bw < bh ? bw : bh) - SX(6);
        if (d < SX(90)) d = SX(90);
        int aw = d >= SX(240) ? 12 : d >= SX(160) ? 9 : 7;
        dim_dl_small = d < SX(170);
        dim_dl_arc = lv_arc_create(bx);
        lv_obj_set_size(dim_dl_arc, d, d);
        lv_obj_center(dim_dl_arc);
        lv_arc_set_rotation(dim_dl_arc, 135);              /* 270 deg, open at the bottom */
        lv_arc_set_bg_angles(dim_dl_arc, 0, 270);
        lv_arc_set_range(dim_dl_arc, 60, 300);
        lv_arc_set_value(dim_dl_arc, 200);
        lv_obj_set_style_arc_width(dim_dl_arc, aw, LV_PART_MAIN);
        lv_obj_set_style_arc_width(dim_dl_arc, aw, LV_PART_INDICATOR);
        lv_obj_set_style_arc_rounded(dim_dl_arc, true, LV_PART_MAIN);
        lv_obj_set_style_arc_rounded(dim_dl_arc, true, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(dim_dl_arc, lv_color_hex(0x1a2636), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(dim_dl_arc, LV_OPA_TRANSP, LV_PART_KNOB);   /* no knob: nothing to drag */
        lv_obj_set_style_pad_all(dim_dl_arc, 0, LV_PART_KNOB);
        lv_obj_set_style_bg_opa(dim_dl_arc, LV_OPA_TRANSP, 0);
        ui_obj_clear_flag(dim_dl_arc, LV_OBJ_FLAG_CLICKABLE);              /* a tap wakes the Toon */
        const lv_font_t * big = d >= SX(230) ? SF(48) : d >= SX(160) ? SF(36) : SF(28);
        const lv_font_t * sm  = d >= SX(160) ? SF(16) : SF(14);
        int lh = lv_font_get_line_height(big);
        dim_dl_room = lv_label_create(bx);
        ui_obj_set_style_text_color(dim_dl_room, lv_color_hex(0xffffff), 0);
        ui_obj_set_style_text_font(dim_dl_room, big, 0);
        ui_label_set_text(dim_dl_room, "--");
        lv_obj_align(dim_dl_room, LV_ALIGN_CENTER, 0, -SY(4));
        dim_dl_sp = lv_label_create(bx);
        ui_obj_set_style_text_color(dim_dl_sp, lv_color_hex(0xaabbcc), 0);
        ui_obj_set_style_text_font(dim_dl_sp, sm, 0);
        ui_label_set_text(dim_dl_sp, "");
        lv_obj_align(dim_dl_sp, LV_ALIGN_CENTER, 0, lh / 2 + SY(6));
        /* the state line: flame (while heating, as the round home tile) + text */
        lv_obj_t * srow = lv_obj_create(bx);
        lv_obj_remove_style_all(srow);
        lv_obj_set_size(srow, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(srow, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(srow, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(srow, 5, 0);
        lv_obj_clear_flag(srow, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_align(srow, LV_ALIGN_CENTER, 0, -lh / 2 - SY(12));
        dim_dl_flame = lv_img_create(srow);
        lv_img_set_src(dim_dl_flame, &icon_flame);
        lv_obj_set_style_img_recolor(dim_dl_flame, lv_color_hex(0xd8642a), 0);
        lv_obj_set_style_img_recolor_opa(dim_dl_flame, 255, 0);
        {   /* as high as the state text (zoom counted in the layout) */
            int ih = (int)icon_flame.header.h, th = lv_font_get_line_height(sm);
            int z = ih > 0 ? th * 256 / ih : 256;
            lv_img_set_size_mode(dim_dl_flame, LV_IMG_SIZE_MODE_REAL);
            lv_img_set_zoom(dim_dl_flame, (uint16_t)(z < 64 ? 64 : z > 256 ? 256 : z));
        }
        ui_obj_add_flag(dim_dl_flame, LV_OBJ_FLAG_HIDDEN);
        flame_anim_attach(dim_dl_flame);
        dim_dl_state = lv_label_create(srow);
        ui_obj_set_style_text_color(dim_dl_state, lv_color_hex(0xd8642a), 0);
        ui_obj_set_style_text_font(dim_dl_state, sm, 0);
        ui_label_set_text(dim_dl_state, "");
        ui_obj_add_flag(dim_dl_state, LV_OBJ_FLAG_HIDDEN);
        dim_dial_update();
    }

    /* ---- Radar (DB_RADAR): the Buienradar map, still by default
     * (Instellingen > Weer). Subdued, on the black dim background. ---- */
    if (g_dim_blocks[DB_RADAR].visible) {
        int rw = 0, rh = 0;
        lv_obj_t * bx = dim_box(DB_RADAR, &rw, &rh);
        int m = SX(4);
        lv_obj_t * rv = radar_view_create(bx, rw - 2 * m, rh - 2 * m, 10, 0x000000,
                                          &settings.radar_dim_mode, 1);
        if (rv) lv_obj_center(rv);
    }

    /* ---- Integratie (DB_INTEG, DB_INTEG2..4): each an app's or a device's value. Both Toons. ---- */
    memset(dim_in, 0, sizeof dim_in);
    for (int k = 0; k < TILE_SLOT_DIM_N; k++) {
        int id = dim_integ_block(k);
        if (!g_dim_blocks[id].visible) continue;
        dim_integ_t * d = &dim_in[k];
        int iw = 0, ih = 0;
        lv_obj_t * bx = dim_box(id, &iw, &ih);
        d->box = bx;
        /* in by 3 px, as the tiles behind the blocks: the coloured edge keeps clear of its neighbours */
        lv_obj_set_pos(bx, lv_obj_get_style_x(bx, LV_PART_MAIN) + 3, lv_obj_get_style_y(bx, LV_PART_MAIN) + 3);   /* the set position (coords are not laid out yet) */
        lv_obj_set_size(bx, iw - 6, ih - 6);
        iw -= 6; ih -= 6;
        lv_obj_set_style_radius(bx, 14, 0);
        lv_obj_set_style_border_opa(bx, LV_OPA_80, 0);
        int big = ih >= SY(150);
        d->title = dim_integ_label(bx, iw - 8, SF(15), 0xc4dcee, LV_ALIGN_TOP_MID, 2);
        d->val   = dim_integ_label(bx, iw - 8, big ? SF(28) : SF(22), 0xffffff, LV_ALIGN_CENTER, 0);
        d->w = iw - 8;
        lv_obj_set_height(d->val, LV_SIZE_CONTENT);   /* one line, plus the pill's padding when coloured */
        lv_obj_set_style_max_width(d->val, iw - 8, 0);   /* a pill (content width) never grows past the block */
        d->sub   = dim_integ_label(bx, iw - 8, SF(15), 0xc4dcee, LV_ALIGN_BOTTOM_MID, -2);
    }
    dim_integ_update();

    /* ---- AGENDA: grouped by day (the home tile's layout, #58), white text ----
     * A fixed set of rows, each a time label and a title label; a row is a day
     * header ("vr 11 dec": the title label, full width, in the header colour) or
     * an event (start time + title). dim_agenda_fill() lays them out. */
    int abw = 0, abh = 0; lv_obj_t * bx_a = dim_box(DB_AGENDA, &abw, &abh);
    for (int r = 0; r < MAX_DIM_AGENDA_ROWS; r++) {
        dim_lbl_agenda_time[r] = NULL;
        dim_lbl_agenda_title[r] = NULL;
    }
    dim_agenda_row_count = 0;

    if (bx_a && abh > 20) {
        int row_h = (DISP_VER < 600) ? 20 : 22;
        int max_fit = (abh - 6) / row_h;
        if (max_fit < 1) max_fit = 1;
        if (max_fit > MAX_DIM_AGENDA_ROWS) max_fit = MAX_DIM_AGENDA_ROWS;
        dim_agenda_row_count = max_fit;
        dim_agenda_w = abw;
        dim_agenda_h = abh;
        dim_agenda_row_h = row_h;

        for (int r = 0; r < dim_agenda_row_count; r++) {
            lv_obj_t * lt = lv_label_create(bx_a);
            ui_obj_set_style_text_color(lt, lv_color_hex(0xffffff), 0);
            ui_obj_set_style_text_font(lt, disp_font_tnum(SF(15)), 0);   /* "08:30" lines up on the colon */
            lv_obj_set_style_border_side(lt, LV_BORDER_SIDE_LEFT, 0);
            lv_label_set_long_mode(lt, LV_LABEL_LONG_CLIP);
            lv_obj_set_height(lt, lv_font_get_line_height(SF(15)));
            ui_label_set_text(lt, "");
            lv_obj_set_pos(lt, 4, 3 + r * row_h);
            dim_lbl_agenda_time[r] = lt;

            lv_obj_t * ls = lv_label_create(bx_a);
            ui_obj_set_style_text_color(ls, lv_color_hex(0xffffff), 0);
            ui_obj_set_style_text_font(ls, SF(15), 0);
            lv_label_set_long_mode(ls, LV_LABEL_LONG_DOT);
            lv_obj_set_height(ls, lv_font_get_line_height(SF(15)));   /* one line: a long title ends in "..." */
            ui_label_set_text(ls, "");
            lv_obj_set_pos(ls, 4, 3 + r * row_h);
            dim_lbl_agenda_title[r] = ls;
        }
    }

    /* ---- NEERSLAG (Buienradar 3h rain graph) ---- */
    int rbw = 0, rbh = 0;
    lv_obj_t * bx_r = dim_box(DB_RAINFALL, &rbw, &rbh);
    dim_rain_rg = NULL;
    if (bx_r && rbh > 30) {
        dim_rain_rg = rg_create(bx_r, rbw, rbh, RG_HEADER | RG_DARK);   /* dark: black, or a theme tile (dim_theme_apply) */
        lv_obj_set_pos(rg_obj(dim_rain_rg), 0, 0);
        rg_set_bg(dim_rain_rg, 0x000000);
    }

    dim_inbox_create();          /* the envelope, last: on top of the blocks */
    dim_theme_apply();
    if (!refresh_timer) refresh_timer = lv_timer_create(refresh_cb, 1000, NULL);
    return scr_root;
}
