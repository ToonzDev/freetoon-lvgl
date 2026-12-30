/*
 * Home screen — the tile grid (layout.h: the user's layout on a 12 x 8 grid,
 * over up to three swipe pages), with the thermostat tile, the forecast band,
 * the status buttons top right and the modals they open. Many tiles are built
 * and refreshed by their own tile_*.c (home_internal.h); this file places
 * them, builds the rest and runs the refresh timer.
 *
 * Tap a tile to navigate to its detail screen.
 */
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
#include "tile_eflow.h"
#include "tile_camera.h"
#include "camera.h"
#include "tile_smartplug.h"
#include "tile_sonos.h"
#include "tile_clock.h"
#include "tile_news.h"
#include "tile_pinned.h"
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
#include "ui_state.h"   /* ui_count_badge */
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


static lv_obj_t * scr_root = NULL;

/* Thermostat tile widgets — updated by refresh timer */
static lv_obj_t * lbl_t_temp;
static lv_obj_t * lbl_t_temp_unit;   /* small "°C" at the top right of lbl_t_temp */
static int th_is_compact = 0;
static int th_tile_h = 0;      /* thermostat tile height (px) */
static int th_icons_below = 0; /* status icons under the digits, not level with their top */
/* Status icon size: full size only in a wide tile; a little smaller in a
 * 4-5 column one, so the room temperature can be larger between them. */
static int th_icon_zoom(int th_w) {
    if (th_is_compact) return 180;
    if (DISP_VER < 600) return 200;
    return th_w >= 420 ? 256 : 200;
}
static int th_temp_dy = 0;     /* room temperature moved up when its font grew (digit top stays) */
static lv_obj_t * lbl_t_setpoint;
static int th_sp_room;               /* px between the - and + buttons of the thermostat tile */
static int th_sp_dx;                 /* 2x2: the setpoint sits right of the +/- column */
static int th_tiny_area;             /* 2x2: height above the - / + row */
static int th_tiny_tile;             /* 2x2: the setpoint is a plain number */

/* A "+" or "-" drawn as bars, exactly centred in its button (a font's hyphen sits off the middle). */
static void th_sign_make(lv_obj_t * btn, int plus, int len, uint32_t col) {
    int t = len / 4 < 2 ? 2 : len / 4;
    for (int i = 0; i < (plus ? 2 : 1); i++) {
        lv_obj_t * bar = lv_obj_create(btn);
        lv_obj_set_size(bar, i ? t : len, i ? len : t);
        ui_obj_set_style_bg_color(bar, lv_color_hex(col), 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(bar, 0, 0);
        lv_obj_set_style_radius(bar, 1, 0);
        lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(bar, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_center(bar);
    }
}
static lv_obj_t * lbl_t_burner;
static lv_obj_t * lbl_t_pressure;
static lv_obj_t * lbl_t_humidity;
static lv_obj_t * lbl_t_ppm;
static lv_obj_t * lbl_t_tvoc;
static lv_obj_t * lbl_t_aq;
/* Pressure-warning banner — covers the top of the Heater tile when the
 * boiler's CH water pressure falls into the "low" / "very low" zones.
 * Hidden when pressure is OK or unknown. */
static lv_obj_t * pressure_banner = NULL;
static lv_obj_t * pressure_banner_lbl = NULL;
/* "Verwarming staat uit in ReToon" (retoon_hvac_ui.h), over the top of the
 * Heater tile like the pressure banner; ReToon only. */
static lv_obj_t * rt_hvac_banner = NULL;
static lv_obj_t * lbl_t_program;     /* small "Home (temp)" hint under buttons (no longer built: NULL) */
/* Mode toggle on the heater tile — two side-by-side buttons. Manual taps
 * to permanent hold; Program taps to resume schedule. Active mode gets a
 * white border so the user can read state at a glance. No longer built:
 * both stay NULL, the refresh code only styles them when present. */
static lv_obj_t * tile_btn_mode_manual  = NULL;
static lv_obj_t * tile_btn_mode_program = NULL;
/* Four small one-tap preset buttons along the bottom of the tile —
 * Comfort / Home / Sleep / Away. In program mode each fires
 * thermostat_set_program(N) so the Toon jumps straight to that preset (and
 * the schedule keeps progressing from there); in manual mode it sets the
 * preset's temperature and stays manual (preset_apply). Active preset gets
 * a white border. */
static lv_obj_t * tile_btn_preset[4] = {0};
static lv_obj_t * tile_img_flame;
static lv_obj_t * tile_img_faucet;
static lv_obj_t * tile_img_drop;
/* Live water-flow indicator — small drop + "X L/min" on the home tile,
 * visible whenever any tap is open (HomeWizard reports flow > 0.05). */
static lv_obj_t * tile_img_water = NULL;
static lv_obj_t * tile_lbl_water = NULL;
/* Verlichting tile (LT_LIGHTS): one row per filled place (tile_lights.h),
 * as many places as the tile's size allows (tl_set_capacity). */
typedef struct {
    lv_obj_t * btn, * name, * sw, * st, * slider;
    int        slot;        /* place shown in this row, -1 = unused */
    uint32_t   hold_ms;     /* lv_tick of the last slider move (0 = never): don't overwrite it for a while */
    char       name_txt[80]; /* name set last (LONG_DOT: see ui_label_set_text_cached) */
} tl_row_t;
static lv_obj_t * tile_lights_lbl_default = NULL;
static tl_row_t   tl_rows[TL_SLOTS];
static int        tl_rows_fit = 2;      /* rows that fit under the title */
static int        tl_max_cols = 1;      /* 2 when the tile is wide enough for two columns */
static int        tl_cw = 0, tl_ch = 0; /* the tile's content size */
static unsigned   tl_geo_sig = 0;       /* geometry last applied (see update_tile_lights) */

/* Smart plug tile (LT_SMARTPLUG) */
static lv_obj_t * tile_smartplug = NULL;
static lv_obj_t * tile_pinned = NULL;      /* Vastgepind (LT_PINNED, tile_pinned.c) */

/* Binnenklimaat tile (LT_CLIMATE, #56): the Toon 2's own humidity + CO2/TVOC
 * sensor (toon_state.humidity / eco2 / tvoc). */
static lv_obj_t * tile_climate = NULL;
static lv_obj_t * tile_eflow = NULL;          /* "Energiestroom" (LT_ENERGYFLOW, tile_eflow.c) */
static lv_obj_t * tile_wxnow = NULL;          /* "Weer nu" (LT_WEATHER_NOW, tile_wxnow.c) */
static lv_obj_t * tile_clockstudio = NULL;
static lv_obj_t * tile_hflows = NULL;
static lv_obj_t * tile_wifiqr = NULL;        /* WiFi QR (LT_WIFIQR, tile_wifiqr.c) */
static lv_obj_t * tile_radar = NULL;         /* Radar (LT_RADAR, radar_view.c) */
static lv_obj_t * tile_camera[CAM_MAX];      /* Camera, Camera 2..4 (tile_camera.c) */
static lv_obj_t * tile_tdial = NULL;         /* round thermostat (LT_THERMO_DIAL, tile_dial.c) */
static void on_clockstudio_click(lv_event_t * e) { (void)e; cs_open_fullscreen(); }

/* Bottom-row labels (Energy/Weather/Waste) — updated by refresh_cb */
static lv_obj_t * lbl_inbox_main;
static lv_obj_t * lbl_inbox_sub;
static lv_obj_t * forecast_box;
static wxb_t * hb_blk[WEATHER_FORECAST_DAYS];   /* the forecast band: one weather block per column */
static lv_obj_t * envelope_btn;
static lv_obj_t * envelope_badge;
static lv_obj_t * lbl_forecast_city = NULL;
static lv_obj_t * lbl_life360_a = NULL;
static lv_obj_t * lbl_life360_b = NULL;

/* Nearest enabled Montserrat font for a target pixel height (enabled sizes:
 * 12,14,18,20,22,…). Scales the forecast text when the tile is resized smaller
 * than the native full-width strip. Clamped to [12,22]. */
static const lv_font_t * font_for(int px) {
    if (px >= 22) return &lv_font_montserrat_22;
    if (px >= 20) return &lv_font_montserrat_20;
    if (px >= 18) return &lv_font_montserrat_18;
    if (px >= 14) return &lv_font_montserrat_14;
    return &lv_font_montserrat_12;
}

/* Whole-tile pointers so refresh_cb can flip their offline labels and
 * apply the layout's visibility. NULL until the screen is built. */
static lv_obj_t * tile_water    = NULL;
static lv_obj_t * tile_family   = NULL;
static lv_obj_t * tile_vent     = NULL;
static lv_obj_t * tile_energy   = NULL;
static lv_obj_t * tile_waste    = NULL;
/* Custom-layout-only info tiles (content labels; NULL unless created). */
static lv_obj_t * tile_cal_dates    = NULL;
static lv_obj_t * tile_cal_times    = NULL;
static lv_obj_t * tile_cal_titles   = NULL;
static lv_obj_t * tile_cal_title    = NULL;   /* the "Agenda" title of the tile */
/* Buienradar rain forecast tile (LT_RAINFALL): one rain_graph block (rain_graph.c), the same as the
 * dim screen and the weather screen, with 3u / 24u buttons floating in its top right corner. */
static lv_obj_t * tile_rain         = NULL;
static rg_t     * rain_rg           = NULL;
static lv_obj_t * rain_btn          = NULL;   /* the 3u / 24u switch on the Neerslag tile */
static int rain_mode_24h            = 0;
static lv_obj_t * devices_btn       = NULL;   /* top-right, opens the Devices hub */

/* Swipeable tile pages. The five built-in tiles (Waste/Energy/Vent/Family/
 * Water) are "page 0". Swiping left in the tile zone reveals page 1 — an
 * overlay with extra configurable slots — and swiping right returns. We keep
 * page 0 absolutely positioned and just toggle visibility (no reparenting). */
static lv_obj_t * home_page1      = NULL;   /* page-1 overlay container */
static lv_obj_t * home_page2      = NULL;   /* page-2 overlay ("Pagina 3"), custom layout only */
static lv_obj_t * home_dot[LAYOUT_PAGES] = {0};   /* pagination dots */
/* Bottom right, around the dots: a tap goes to the next page (after the last: the first), for those who
 * hit a tile when they mean to swipe. No box, only "2 >" next to the dots; the touch area is bigger. */
static lv_obj_t * home_pg_btn = NULL, * home_pg_lbl = NULL;
static int        home_tile_page  = 0;
static int        home_npages     = 2;      /* 3 when the custom layout puts tiles on page 3 */
static lv_obj_t * page_edit_btn[LAYOUT_PAGES] = {0};   /* pencil on pages 2 and 3 */
/* Page-1 tiles render whatever marketplace integration is bound to slots
 * TILE_SLOT_P1_0..3 (or a "tap to assign" placeholder when empty). */
static lv_obj_t * p1_title[TILE_SLOT_P1_N] = {0};
static lv_obj_t * p1_main[TILE_SLOT_P1_N]  = {0};
static lv_obj_t * p1_sub[TILE_SLOT_P1_N]   = {0};
static int        g_p1_count = 4;   /* active page-2 slots (4 fixed, or N from a custom layout) */
/* Page-3 tiles: the k-th visible LT_SLOT on layout page 3 shows TILE_SLOT_P3_0 + k. */
static lv_obj_t * p3_title[TILE_SLOT_P3_N] = {0};
static lv_obj_t * p3_main[TILE_SLOT_P3_N]  = {0};
static lv_obj_t * p3_sub[TILE_SLOT_P3_N]   = {0};
static int        g_p3_count = 0;
/* Integratie tiles on the home page of a custom layout (LT_SLOT on page 0):
 * the k-th in layout order shows slot TILE_SLOT_HOME_0 + k. */
static lv_obj_t * hs_tile[TILE_SLOT_HOME_N], * hs_title[TILE_SLOT_HOME_N];
static lv_obj_t * hs_main[TILE_SLOT_HOME_N], * hs_sub[TILE_SLOT_HOME_N];
static int        g_hs_count;

/* Small banner at the top of the home screen — shown when the update
 * checker finds a newer freetoon-lvgl release. Tapping it opens a modal
 * with the release notes + the one-line install command. */
static lv_obj_t * update_banner     = NULL;
static lv_obj_t * update_banner_lbl = NULL;
static lv_obj_t * update_env_btn   = NULL; /* the small icon the bar folds into (top-right) */
static lv_obj_t * gear_badge       = NULL; /* settings.update_banner = 0: the number of updates on the gear */

/* Smaller tile widgets */
static lv_obj_t * lbl_humid_val;       /* removed widget — kept as NULL for old refs */
static lv_obj_t * lbl_energy_w;
static lv_obj_t * lbl_energy_gas;
static lv_obj_t * lbl_boiler_state;
static lv_obj_t * lbl_boiler_pressure;

static lv_timer_t * refresh_timer = NULL;

/* Energy readings come from energy.c, which resolves settings.energy_source
 * (Toon meteradapter / HomeWizard P1 / ESPHome P1 / Home Assistant). */

/* ---------- tile builder helpers ---------- */
typedef struct {
    lv_obj_t * tile;
    lv_obj_t * title;
    lv_obj_t * value;  /* main big-ish value */
    lv_obj_t * sub;    /* sub-line under value */
} tile_t;

static void tile_click_wrapper(lv_event_t * e) {
    lv_indev_t * indev = lv_indev_get_act();
    if (indev) {
        if (lv_indev_get_gesture_dir(indev) != LV_DIR_NONE ||
            indev->proc.wait_until_release ||
            indev->proc.types.pointer.gesture_sent ||
            abs(indev->proc.types.pointer.gesture_sum.x) > 15 ||
            abs(indev->proc.types.pointer.gesture_sum.y) > 15 ||
            abs(indev->proc.types.pointer.scroll_sum.x) > 15 ||
            abs(indev->proc.types.pointer.scroll_sum.y) > 15) {
            return;
        }
    }
    lv_event_cb_t orig_cb = (lv_event_cb_t)lv_event_get_user_data(e);
    if (orig_cb) orig_cb(e);
}

/* Idle (not selected) button on a home tile: the old dark blue-grey in Blauw, the
 * theme's button colour in Donker, a darker shade of the tile itself in Kleurrijk. */
static uint32_t idle_btn_bg(uint32_t tile_accent) {
    if (settings.home_light_mode) return 0xccddee;
    switch (theme_index()) {
    case UI_THEME_DARK:     return THEME_BTN_BG;
    case UI_THEME_COLORFUL: return theme_mix(theme_tile_bg(tile_accent), 0x000000, 90);
    default:                return 0x243242;
    }
}
#define TH_ACCENT 0xff7a3d   /* the thermostat tile's colour in Kleurrijk */
uint32_t home_idle_btn_bg(void) { return idle_btn_bg(TH_ACCENT); }

/* Fill a home card for the current theme: the plain card colour, or in Kleurrijk
 * the card's own colour with a soft top-to-bottom gradient (theme.h). */
static void tile_paint(lv_obj_t * t, uint32_t accent) {
    ui_obj_set_style_bg_color(t, lv_color_hex(theme_tile_bg(accent)), 0);
    if (theme_is_colorful()) {
        lv_obj_set_style_bg_grad_color(t, lv_color_hex(theme_tile_bg_bottom(accent)), 0);
        lv_obj_set_style_bg_grad_dir(t, LV_GRAD_DIR_VER, 0);
    }
}
/* An inner panel that fills a whole tile: see-through in Kleurrijk so the tile's
 * colour shows. */
static void tile_inner_clear(lv_obj_t * o) {
    if (theme_is_colorful()) ui_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
}

/* The card of a home tile: size, colour, corners, padding, the hidden accent bar (child 0) and the title
 * label (child 1). make_tile() puts a tile on the home screen with it; the "Tegel toevoegen" preview
 * (tile_preview.c) builds the same card, so a preview looks like the tile. Placing, hiding and the tap
 * are the caller's. */
lv_obj_t * home_tile_card(lv_obj_t * parent, int w, int h, uint32_t accent_color, const char * title,
                          lv_obj_t ** title_out) {
    lv_obj_t * t = lv_obj_create(parent);
    lv_obj_set_size(t, w, h);
    tile_paint(t, accent_color);
    ui_obj_set_style_border_width(t, 0, 0);
    lv_obj_set_style_radius(t, 14, 0);
    lv_obj_set_style_pad_all(t, 10, 0);
    ui_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE);

    /* Thin accent bar on top: no longer shown (user: no function, and the
     * round thermostat's dial ran into it). Kept as a hidden first child so
     * code that walks a tile's children keeps the same order. */
    lv_obj_t * bar = lv_obj_create(t);
    lv_obj_set_size(bar, w - 20, 4);
    lv_obj_set_pos(bar, 0, 0);
    ui_obj_set_style_bg_color(bar, lv_color_hex(accent_color), 0);
    ui_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_radius(bar, 2, 0);
    ui_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t * lbl_title = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_title, lv_color_hex(theme_tile_title(accent_color)), 0);
    ui_obj_set_style_text_font(lbl_title, SF(18), 0);
    ui_label_set_text(lbl_title, title);
    ui_obj_align(lbl_title, LV_ALIGN_TOP_LEFT, 0, 14);
    /* a long name on a narrow tile ("Binnenklimaat", "Lampen en scenes" on 2 columns): a smaller font, never wider than the tile */
    if (title && title[0] && w > 40) {
        fit_font_sf(lbl_title, title, w - 20, 18);
    }
    if (title_out) *title_out = lbl_title;
    return t;
}

/* Generic tile: w x h pixels, given title, optional click handler.
 * `ltype` is the layout_tile_type_t for this tile: the position/size/visibility
 * come from the grid layout instead of the passed x/y/w/h (a tile absent from
 * the layout is created hidden). LT_NONE tiles use x/y/w/h verbatim. */
static void make_tile(lv_obj_t * parent, int x, int y, int w, int h, int ltype,
                      const char * title, uint32_t accent_color,
                      lv_event_cb_t click_cb, tile_t * out) {
    int start_hidden = 0;
    if (ltype != LT_NONE) {
        const layout_tile_t * L = layout_find(ltype);
        if (L) {
            layout_cell_px(L->col, L->row, L->w, L->h, &x, &y, &w, &h);
            x += 4; y += 4; w -= 8; h -= 8;     /* inter-tile margin */
            if (!L->visible) start_hidden = 1;
        } else {
            start_hidden = 1;   /* not in the user's layout → don't show */
        }
    }
    lv_obj_t * lbl_title;
    lv_obj_t * t = home_tile_card(parent, w, h, accent_color, title, &lbl_title);
    lv_obj_set_pos(t, x, y);
    if (start_hidden) ui_obj_add_flag(t, LV_OBJ_FLAG_HIDDEN);
    if (click_cb) {
        ui_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(t, tile_click_wrapper, LV_EVENT_CLICKED, (void *)click_cb);
    }

    out->tile = t;
    out->title = lbl_title;
    out->value = NULL;
    out->sub = NULL;
}

/* ---------- navigation handlers ---------- */
/* Decimal point in the middle: the x shift that puts the '.' of a label's text
 * (e.g. "20.5°C") on the label's own centre line, so the temperature does not
 * move sideways when a digit changes width. 0 when the text has no '.'. */
static lv_coord_t th_dot_center_dx(const char * t, const lv_font_t * f) {
    const char * dot = t ? strchr(t, '.') : NULL;
    if (!dot || !f) return 0;
    char pre[24];
    size_t k = (size_t)(dot - t);
    if (k >= sizeof pre) return 0;
    memcpy(pre, t, k); pre[k] = 0;
    lv_point_t s_all, s_pre, s_dot;
    lv_txt_get_size(&s_all, t, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_txt_get_size(&s_pre, pre, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_txt_get_size(&s_dot, ".", f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return s_all.x / 2 - (s_pre.x + s_dot.x / 2);
}

/* Width a label needs when its '.' sits in the middle: twice the wider half. */
static lv_coord_t th_dot_center_w(const char * t, const lv_font_t * f) {
    lv_point_t s;
    lv_txt_get_size(&s, t, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_coord_t dx = th_dot_center_dx(t, f);
    return s.x + 2 * (dx < 0 ? -dx : dx);
}

/* The small "°C" next to the room temperature: the font whose C is about 0.68
 * of the height of the digits of `f`. */
static const lv_font_t * th_unit_font(const lv_font_t * f);
static int th_digit_h(const lv_font_t * f);
static const lv_font_t * th_unit_font(const lv_font_t * f) {
    static const lv_font_t * const cand[] = {
        &lv_font_montserrat_72_unit, &lv_font_montserrat_56_unit, &lv_font_montserrat_48, &lv_font_montserrat_36,
        &lv_font_montserrat_28, &lv_font_montserrat_24, &lv_font_montserrat_22, &lv_font_montserrat_20,
        &lv_font_montserrat_18, &lv_font_montserrat_14, &lv_font_montserrat_12,
    };
    const int target = th_digit_h(f) * 68 / 100;
    const lv_font_t * best = cand[0];
    int best_d = 1 << 20;
    for (unsigned i = 0; i < sizeof cand / sizeof cand[0]; i++) {
        lv_font_glyph_dsc_t g;
        if (!lv_font_get_glyph_dsc(cand[i], &g, 'C', 0)) continue;
        int d = g.box_h > target ? g.box_h - target : target - g.box_h;
        if (d < best_d) { best_d = d; best = cand[i]; }
    }
    return best;
}

/* Width the room temperature needs: "28.8" with its '.' in the middle and the
 * small unit hanging at the right, so twice the wider half. */
static lv_coord_t th_temp_fit_w(const lv_font_t * f) {
    const char * t = "28.8";
    lv_point_t s_all, s_pre, s_dot, s_unit;
    lv_txt_get_size(&s_all, t, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_txt_get_size(&s_pre, "28", f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_txt_get_size(&s_dot, ".", f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_txt_get_size(&s_unit, "°", th_unit_font(f), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_coord_t left = s_pre.x + s_dot.x / 2;
    lv_coord_t right = s_all.x - left + 4 + s_unit.x;
    return 2 * (left > right ? left : right);
}

/* Room temperature font of the thermostat tile: the largest Montserrat
 * Regular readout size whose "28.8°C" (dot in the middle) fits the width and
 * whose digits fit the height `avail_h`. Never smaller than `min_f`.
 * Heights are of the digits themselves, not the font's line box (the fonts'
 * line boxes differ a lot: the 64 px subset font has hardly any). */
static int th_digit_top(const lv_font_t * f) {     /* empty rows above the digits in the line box */
    lv_font_glyph_dsc_t g;
    if (!lv_font_get_glyph_dsc(f, &g, '0', 0)) return 0;
    return lv_font_get_line_height(f) - f->base_line - (g.box_h + g.ofs_y);
}
static int th_digit_h(const lv_font_t * f) {
    lv_font_glyph_dsc_t g;
    return lv_font_get_glyph_dsc(f, &g, '0', 0) ? g.box_h : lv_font_get_line_height(f);
}
/* The sizes the room temperature of a tile may use, largest first: the same
 * family as the dim screen's temperature (Bold; Regular when "thin letters on
 * the dim screen" is on). */
static const lv_font_t * const * th_temp_ladder(unsigned * n) {
    static const lv_font_t * const bold[] = {
        &lv_font_montserrat_116_bold, &lv_font_montserrat_96_custom, &lv_font_montserrat_76_bold,
        &lv_font_montserrat_64_bold, &lv_font_montserrat_56_bold, &lv_font_montserrat_48_bold,
        &lv_font_montserrat_40_bold, &lv_font_montserrat_32_bold, &lv_font_montserrat_28_bold,
        &lv_font_montserrat_24_bold,
    };
    static const lv_font_t * const thin[] = {
        &lv_font_montserrat_116_thin, &lv_font_montserrat_96_thin, &lv_font_montserrat_76_thin,
        &lv_font_montserrat_64_custom, &lv_font_montserrat_48, &lv_font_montserrat_36,
        &lv_font_montserrat_28, &lv_font_montserrat_24, &lv_font_montserrat_22,
        &lv_font_montserrat_20, &lv_font_montserrat_18,
    };
    if (settings.dim_thin_font) { *n = sizeof thin / sizeof thin[0]; return thin; }
    *n = sizeof bold / sizeof bold[0];
    return bold;
}
/* the temperature font of the ladder that is about as large as the regular font `f` */
static const lv_font_t * th_temp_family(const lv_font_t * f) {
    if (settings.dim_thin_font) return f;
    /* the bold size whose digits are at least as tall as those of `f` (SF() hands
     * out 28, 36, 48 ... on Toon 1, not the design sizes) */
    unsigned n;
    const lv_font_t * const * lad = th_temp_ladder(&n);
    for (int i = (int)n - 1; i >= 0; i--)
        if (th_digit_h(lad[i]) >= th_digit_h(f)) return lad[i];
    return f;
}
static const lv_font_t * th_fit_temp_font(int avail_w, int avail_h, const lv_font_t * min_f) {
    unsigned ncand;
    const lv_font_t * const * cand = th_temp_ladder(&ncand);
    for (unsigned i = 0; i < ncand; i++) {
        const lv_font_t * f = cand[i];
        if (th_digit_h(f) <= th_digit_h(min_f)) break;
        if (th_digit_h(f) <= avail_h && th_temp_fit_w(f) <= avail_w) return f;
    }
    return min_f;
}

/* Put `obj` (a child of the thermostat tile) with its top-left at screen
 * coordinates (ax, ay). Compare-before-set (ui_obj_align): this runs on every
 * refresh, and lv_obj_set_align always restyles and redraws the object. */
static void th_place_abs(lv_obj_t * obj, lv_coord_t ax, lv_coord_t ay) {
    lv_area_t pc;
    lv_obj_get_content_coords(lv_obj_get_parent(obj), &pc);
    ui_obj_align(obj, LV_ALIGN_TOP_LEFT, ax - pc.x1, ay - pc.y1);
}

/* Status icons of the thermostat tile, level with the top of the digits of
 * the room temperature (or in a row under them, when that lets the
 * temperature be larger: th_icons_below): the tap on the left, its left edge on the left edge
 * of the Comfort button (red: the boiler makes hot water, blue: cold water
 * only, from the HomeWizard flow); the radiator on the right, its right edge
 * on the right edge of the Weg button (boiler heating). The flow ("8.5 L/m",
 * "+12.0 L" just after) goes under the tap, also from the Comfort button's
 * left edge, when there is room for it there; else only the tap shows. */
static void th_status_update(void) {
    if (!lbl_t_temp || !tile_btn_preset[0] || !tile_btn_preset[3]) return;
    if (th_tiny_tile) {
        /* 2x2: no room for the icons, so none are shown */
        if (tile_img_flame)  ui_obj_add_flag(tile_img_flame,  LV_OBJ_FLAG_HIDDEN);
        if (tile_img_faucet) ui_obj_add_flag(tile_img_faucet, LV_OBJ_FLAG_HIDDEN);
        if (tile_img_drop)   ui_obj_add_flag(tile_img_drop,   LV_OBJ_FLAG_HIDDEN);
        if (tile_img_water)  ui_obj_add_flag(tile_img_water,  LV_OBJ_FLAG_HIDDEN);
        if (tile_lbl_water)  ui_obj_add_flag(tile_lbl_water,  LV_OBJ_FLAG_HIDDEN);
        return;
    }
    int flow = 0;
    if (tile_lbl_water && water_available()) {      /* energy.h: HomeWizard, adapter, Eneco */
        float lpm = water_now_lpm(), sl = water_session_l();
        if (lpm > 0.05f) {
            ui_label_set_text_fmt(tile_lbl_water, "%.1f L/m", lpm);
            flow = 1;
        } else if (sl > 0) {
            ui_label_set_text_fmt(tile_lbl_water, "+%.1f L", sl);
            flow = 1;
        }
    }
    if (tile_img_water) ui_obj_add_flag(tile_img_water, LV_OBJ_FLAG_HIDDEN);   /* the tap is the water icon */
    if (tile_img_drop)  ui_obj_add_flag(tile_img_drop,  LV_OBJ_FLAG_HIDDEN);   /* the tap has its own drop */
    lv_obj_t * th = lv_obj_get_parent(lbl_t_temp);
    lv_obj_update_layout(th);
    lv_area_t tc, p0, p3;
    lv_obj_get_coords(lbl_t_temp, &tc);
    lv_obj_get_coords(tile_btn_preset[0], &p0);
    lv_obj_get_coords(tile_btn_preset[3], &p3);
    const lv_font_t * tf = lv_obj_get_style_text_font(lbl_t_temp, LV_PART_MAIN);
    lv_coord_t top = tc.y1 + th_digit_top(tf);
    if (th_icons_below) top += th_digit_h(tf) + (th_is_compact ? 4 : 8);   /* a row under the digits */

    /* the zoomed pictures are drawn from the top-left (pivot 0,0), so the
     * layout box's top-left is the picture's */
    if (tile_img_flame) {
        if (toon_state.burner_on) {
            lv_coord_t vw = icon_radiator.header.w * lv_img_get_zoom(tile_img_flame) / 256;
            /* beside the digits: right edge on Weg's right edge; in the row
             * under them: in the middle, under the temperature (the tap stays
             * on the left) */
            lv_coord_t x = th_icons_below ? (p0.x1 + p3.x2 + 1 - vw) / 2 : p3.x2 + 1 - vw;
            th_place_abs(tile_img_flame, x, top);
            ui_obj_clear_flag(tile_img_flame, LV_OBJ_FLAG_HIDDEN);
        } else {
            ui_obj_add_flag(tile_img_flame, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (!tile_img_faucet) return;
    if (!(toon_state.dhw_on || flow)) {
        ui_obj_add_flag(tile_img_faucet, LV_OBJ_FLAG_HIDDEN);
        if (tile_lbl_water) ui_obj_add_flag(tile_lbl_water, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    uint32_t col = toon_state.dhw_on ? UI_FLAME : (settings.home_light_mode ? 0x0284c7 : 0x66bbff);
    ui_obj_set_style_img_recolor(tile_img_faucet, lv_color_hex(col), 0);
    th_place_abs(tile_img_faucet, p0.x1, top);
    ui_obj_clear_flag(tile_img_faucet, LV_OBJ_FLAG_HIDDEN);
    if (!tile_lbl_water) return;
    if (!flow) { ui_obj_add_flag(tile_lbl_water, LV_OBJ_FLAG_HIDDEN); return; }
    ui_obj_set_style_text_color(tile_lbl_water, lv_color_hex(col), 0);
    lv_coord_t ih = icon_faucet.header.h * lv_img_get_zoom(tile_img_faucet) / 256;
    lv_coord_t iw = icon_faucet.header.w * lv_img_get_zoom(tile_img_faucet) / 256;
    if (th_icons_below) {                       /* icon row: the flow right of the tap */
        lv_obj_update_layout(tile_lbl_water);
        th_place_abs(tile_lbl_water, p0.x1 + iw + 4, top + (ih - lv_obj_get_height(tile_lbl_water)) / 2);
    } else {
        th_place_abs(tile_lbl_water, p0.x1, top + ih + 2);
    }
    lv_obj_update_layout(tile_lbl_water);      /* a hidden label is laid out too */
    /* room for it? not in a 2-row-high tile, clear of the temperature and of
     * the preset buttons. Decided before showing it, so a label without room
     * is not shown and hidden again (= redrawn) on every refresh. */
    lv_area_t la;
    lv_obj_get_coords(tile_lbl_water, &la);
    if (th_tile_h < SY(200) || (!th_icons_below && la.x2 > tc.x1 - 2) || la.y2 > p0.y1 - 6)
        ui_obj_add_flag(tile_lbl_water, LV_OBJ_FLAG_HIDDEN);
    else
        ui_obj_clear_flag(tile_lbl_water, LV_OBJ_FLAG_HIDDEN);
}

static void open_thermostat(lv_event_t * e) {
    (void)e;
    ui_push(screen_thermostat_create());
}
/* +/- on the tile: child clicks don't bubble to parent, so these
   don't navigate. They just adjust setpoint in place. */
/* Wrapped via pin_gate so the +/- nudges prompt for the PIN when set.
 * The inner *_apply callbacks do the actual BoxTalk call; pin_gate runs
 * them directly when PIN is off and via the modal when it's on. */
static void sp_up_apply(void * ctx)   { (void)ctx; thermostat_setpoint_increase(); }
static void sp_down_apply(void * ctx) { (void)ctx; thermostat_setpoint_decrease(); }
static void on_tile_sp_up(lv_event_t * e)   { (void)e; pin_gate(sp_up_apply,   NULL); }
static void on_tile_sp_down(lv_event_t * e) { (void)e; pin_gate(sp_down_apply, NULL); }

/* Direct preset tap on one of the four preset buttons. */
static void preset_apply(void * ctx) {
    int s = (int)(intptr_t)ctx;
    int ps = toon_state.program_state;
    int on_program = (ps == 1 || ps == 2 || ps == 3 || ps == 8) || (boxtalk_temp_override_origin() >= 0);
    if (!on_program || ps == 0) {
        /* When in manual mode, activate preset temperature and stay in manual mode */
        thermostat_set_manual_preset(s);
    } else {
        thermostat_set_program(s);
    }
}
static void on_tile_preset(lv_event_t * e) {
    int s = (int)(intptr_t)lv_event_get_user_data(e);
    pin_gate(preset_apply, (void *)(intptr_t)s);
}

/* Long-press on any of the four right-column tiles. We don't yet know
 * which tile triggered this — the modal lets the user pick the slot
 * anyway — so the handler just opens the shared picker. Cheaper UI and
 * no fragile tile-→-slot mapping. */
static void on_tile_longpress(lv_event_t * e) {
    screen_settings_open_tile_map_for((int)(intptr_t)lv_event_get_user_data(e));   /* Tegelinhoud, this tile selected */
}

static void open_family_map(lv_event_t * e);
static void selector_open(int slot);   /* Domoticz selector switch levels (below) */

int open_integration_by_id(const char * b) {
    if (!b || !b[0]) return 0;
    const integration_meta_t * meta = tile_slots_integration_by_id(b);
    if (!strcmp(b, "local:agenda") || !strcmp(b, "agenda") ||
        (meta && (!strcmp(meta->detail_type, "agenda_view") || !strcmp(meta->tile_type, "agenda_list")))) {
        screen_calendar_show();
        return 1;
    }
    if (!strcmp(b, "local:thermostat")) { ui_push(screen_thermostat_create()); return 1; }
    if (!strcmp(b, "local:weathernow")) { ui_push(screen_forecast_create()); return 1; }
    if (!strcmp(b, "local:clock"))      { cs_open_fullscreen(); return 1; }
    if (!strcmp(b, "local:energy")) {
        ui_push(screen_stats_create());
        return 1;
    }
    if (!strcmp(b, "local:water")) {
        ui_push(screen_stats_create());
        return 1;
    }
    if (!strcmp(b, "local:vent") || !strcmp(b, "ventilation") || (meta && !strcmp(meta->id, "ventilation"))) {
        ui_push(screen_vent_remote_create());
        return 1;
    }
    if (!strcmp(b, "domoticz") || (meta && !strcmp(meta->id, "domoticz"))) {
        extern lv_obj_t * screen_domoticz_create(void);
        ui_push(screen_domoticz_create());
        return 1;
    }
    if (!strcmp(b, "homeassistant") || (meta && !strcmp(meta->id, "homeassistant"))) {
        extern lv_obj_t * screen_ha_devices_create(void);
        ui_push(screen_ha_devices_create());
        return 1;
    }
    if (!strcmp(b, "local:family")) {
        life360_map_open();
        return 1;
    }
    if (!strncmp(b, "local:ble", 9)) {               /* a Bluetooth sensor: the sensor list */
        ui_push_owned(screen_ble_create());
        return 1;
    }
    if (!strcmp(b, "local:waste")) {
        screen_waste_show();
        return 1;
    }
    if (!strcmp(b, "local:templogger") || !strcmp(b, "temperaturelogger")) {
        const integration_meta_t * tm = tile_slots_integration_by_id("temperaturelogger");
        ui_push_owned(screen_chart_24h_create(tm));
        return 1;
    }
    if (meta) {
        if (!strcmp(meta->detail_type, "chart_24h")) {
            ui_push_owned(screen_chart_24h_create(meta));
            return 1;
        }
        if (!strcmp(meta->id, "crypto")) {
            ui_push(screen_crypto_create());
            return 1;
        }
        if (plugin_screen_open(meta)) {
            return 1;
        }
    }
    return 0;
}

static int check_slot_integration_open(int slot) {
    const char * b = tile_slots_binding(slot);
    if (b && !strcmp(b, "local:ext")) {             /* toggle, nothing for a sensor, or the selector levels */
        int r = tile_ext_tap(slot);
        if (r == 2) selector_open(slot);
        return r ? 1 : 0;
    }
    if (b && !strcmp(b, "local:wifiqr")) { wq_show_big(); return 1; }   /* the QR code full screen */
    return open_integration_by_id(b);
}

static void open_waste_screen(lv_event_t * e) {
    (void)e;
    screen_waste_show();
}

static void open_placeholder(lv_event_t * e) {
    (void)e;  /* TODO: per-tile detail screens */
    if (check_slot_integration_open(3)) return;
}

static void on_update_modal_open_cb(lv_event_t * e) {
    (void)e;
    update_modal_open(scr_root);
}
static int s_banner_is_apps = 0;   /* banner currently shows app updates */

static void on_update_banner_click(lv_event_t * e) {
    (void)e;
    if (s_banner_is_apps) {
        app_updates_dismiss_banner();
        ui_push(screen_marketplace_create());
        return;
    }
    update_modal_open(scr_root);
}

static void open_vent(lv_event_t * e) {
    (void)e;
    if (check_slot_integration_open(2)) return;
    if (vent_homey_active()) return;          /* the Itho remote screen has nothing to do */
    ui_push(screen_vent_remote_create());
}

/* Shrink a label's font (never grow) so `txt` fits within max_w px WITHOUT
 * truncation — proper scaling for narrow custom tiles. Tries the enabled
 * Montserrat ladder downward starting at the label's design size `base_px`;
 * picks the largest that fits, falling back to the smallest. */
void fit_font(lv_obj_t * lbl, const char * txt, lv_coord_t max_w, int base_px) {
    static const struct { int px; const lv_font_t * f; } L[] = {
        { 28, &lv_font_montserrat_28 }, { 22, &lv_font_montserrat_22 },
        { 20, &lv_font_montserrat_20 }, { 18, &lv_font_montserrat_18 },
        { 14, &lv_font_montserrat_14 }, { 12, &lv_font_montserrat_12 },
    };
    if (!lbl || !txt || max_w < 1) return;
    for (unsigned i = 0; i < sizeof L / sizeof L[0]; i++) {
        if (L[i].px > base_px) continue;            /* never larger than the design size */
        lv_point_t sz;
        lv_txt_get_size(&sz, txt, L[i].f, 0, 0, LV_COORD_MAX, 0);
        if (sz.x <= max_w) { ui_obj_set_style_text_font(lbl, L[i].f, 0); return; }
    }
    ui_obj_set_style_text_font(lbl, &lv_font_montserrat_12, 0);
}
/* Like fit_font(), but in the screen's own font steps: SF(design_px) first (what the tile used before), then smaller design sizes, until the
 * text fits max_w. fit_font() counts in real pixels, so on a Toon 1 it would make a SF(18) title bigger (18 px against the 16 SF(18) gives). */
void fit_font_sf(lv_obj_t * lbl, const char * txt, lv_coord_t max_w, int design_px) {
    static const int STEPS[] = { 24, 22, 20, 18, 16, 14, 12, 11 };
    if (!lbl || !txt || max_w < 1) return;
    const lv_font_t * f = SF(design_px);
    for (int i = -1; i < (int)(sizeof STEPS / sizeof STEPS[0]); i++) {
        int d = i < 0 ? design_px : STEPS[i];
        if (i >= 0 && d >= design_px) continue;
        f = SF(d);
        lv_point_t sz;
        lv_txt_get_size(&sz, txt, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (sz.x <= max_w) break;                       /* the smallest step is used when none fits */
    }
    ui_obj_set_style_text_font(lbl, f, 0);
}
static void open_settings_action(void * ctx) {
    (void)ctx;
    ui_push(screen_settings_create());
}
static void open_settings(lv_event_t * e) {
    (void)e;
    pin_gate(open_settings_action, NULL);
}
static void on_gear_longpress(lv_event_t * e) {
    (void)e;
    fprintf(stderr, "[home] gear long press -> dim now\n");
    ui_dim_now();
}
static void open_stats(lv_event_t * e) {
    (void)e;
    if (check_slot_integration_open(0)) return;
    ui_push(screen_stats_create());
}
static void camera_setup(void * ctx) { open_cameras_tab((int)(intptr_t)ctx); }
static void open_camera(lv_event_t * e) {        /* full screen; without a camera its settings */
    lv_obj_t * t = lv_event_get_current_target(e);
    for (int k = 0; k < CAM_MAX; k++) {
        if (tile_camera[k] != t) continue;
        if (!cam_configured(k)) { pin_gate(camera_setup, (void *)(intptr_t)k); return; }
        camera_open(k);
    }
}
static void open_eflow(lv_event_t * e) { (void)e; eflow_open_page(); }

static void open_forecast(lv_event_t * e) {
    (void)e;
    fprintf(stderr, "[ui] forecast tap\n");
    ui_push(screen_forecast_create());
}
static void open_inbox(lv_event_t * e) {
    (void)e;
    screen_inbox_show();
}

static void rain_btn_style(lv_obj_t * b, int active) {
    if (!b) return;
    int light = settings.home_light_mode;
    ui_obj_set_style_border_width(b, active ? 2 : 0, 0);
    ui_obj_set_style_border_color(b, lv_color_hex(light ? 0x224488 : 0xffffff), 0);
    ui_obj_set_style_bg_color(b, lv_color_hex(active ? (light ? 0x90c0f0 : 0x3a6090) : (light ? 0xccddee : 0x243242)), 0);
    lv_obj_t * bl = lv_obj_get_child(b, 0);
    if (bl) ui_obj_set_style_text_color(bl, lv_color_hex(active ? (light ? 0x112233 : 0xffffff) : (light ? 0x445566 : 0x88aabb)), 0);
}

/* Called every tick: rain_graph only redraws when the data, the minute or the settings changed. */
static void update_rain_tile_ui(void) {
    if (!tile_rain || !rain_rg) return;
    if (rain_btn) {                     /* the one button names the other view: a tap switches to it */
        rain_btn_style(rain_btn, 0);
        lv_obj_t * bl = lv_obj_get_child(rain_btn, 0);
        if (bl) ui_label_set_text(bl, rain_mode_24h ? tr("3u", "3h") : tr("24u", "24h"));
    }
    buienradar_rain_snapshot_t snap;
    buienradar_rain_get_snapshot(&snap);
    rg_set_snapshot(rain_rg, &snap, rain_mode_24h ? RG_SPAN_24H : RG_SPAN_3H);
}

static void on_rain_toggle(lv_event_t * e) {
    (void)e;
    rain_mode_24h = !rain_mode_24h;
    update_rain_tile_ui();
}

/* ---------- refresh timer ---------- */
/* Per-tile visibility. The layout decides: a tile the user removed/hid (or that
 * isn't in the layout) stays hidden. An offline integration keeps its tile and
 * paints an "offline" placeholder in the per-tile refresh (keeps the layout
 * stable, matches Energy's existing "P1 offline" treatment). Called once per
 * refresh tick from refresh_cb. */
static void apply_offline_tile_visibility(void) {
    struct { lv_obj_t * tile; int ltype; } v[] = {
        { tile_energy, LT_ENERGY },
        { tile_water,  LT_WATER  },
        { tile_vent,   LT_VENT   },
        { tile_family, LT_FAMILY },
    };
    for (size_t i = 0; i < sizeof(v)/sizeof(v[0]); i++) {
        if (!v[i].tile) continue;
        const layout_tile_t * L = layout_find(v[i].ltype);
        if (!L || !L->visible) ui_obj_add_flag(v[i].tile, LV_OBJ_FLAG_HIDDEN);
        else                   ui_obj_clear_flag(v[i].tile, LV_OBJ_FLAG_HIDDEN);
    }
}

static int render_tile_slot(int slot, lv_obj_t * lbl_main, lv_obj_t * lbl_sub);  /* fwd */
static void render_local_into(const char * id, lv_obj_t * title, lv_obj_t * main, lv_obj_t * sub);  /* fwd */

/* Agenda overlay for the 4 swappable right-column tiles (ENERGY/FAMILY/VENT/
 * WATER). Shows a 3-column view (date, start time, title) when that slot is
 * bound to "local:agenda" — shown/hidden in refresh_cb. */
typedef struct {
    lv_obj_t * root;
    lv_obj_t * lbl_hdr;
    lv_obj_t * lbl_dates;
    lv_obj_t * lbl_times;
    lv_obj_t * lbl_titles;
} slot_agenda_view_t;

static slot_agenda_view_t * slot_agenda[4] = {0};
static lv_obj_t *           slot_waste[4] = {0};

typedef struct {
    lv_obj_t * root;
    lv_obj_t * lbl_title;
    lv_obj_t * lbl_val;
    lv_obj_t * chart;
    lv_chart_series_t * ser_room;
    lv_chart_series_t * ser_sp;
    lv_chart_series_t * ser_out;
} slot_templogger_view_t;

static slot_templogger_view_t * slot_templogger[4] = {0};
static lv_obj_t * lbl_title_slot[TILE_SLOT_COUNT] = {0};

/* Dots at the bottom of a tile that rotates: one per member (5 at most), the one in turn is
 * bright, amber while a touch has paused the rotation. Drawn again only when something changed. */
#define ROT_DOTS_MAX 8
static lv_obj_t * rot_dot[TILE_SLOT_COUNT][ROT_DOTS_MAX];
static lv_obj_t * rot_tile[TILE_SLOT_COUNT];          /* the tile the dots are on (hit test) */
static int        rot_dot_state[TILE_SLOT_COUNT];
/* Remember the tile of a slot; its dots are only made once it starts rotating
 * (rot_dots_make, from rot_dots_update): most tiles never rotate, and 8 hidden objects on
 * every assignable tile add up on a Toon 1. */
static void rot_dots_attach(lv_obj_t * tile, int slot) {
    if (!tile || slot < 0 || slot >= TILE_SLOT_COUNT) return;
    rot_tile[slot] = tile;
    memset(rot_dot[slot], 0, sizeof rot_dot[slot]);   /* a new tile: dots of an old one are gone */
    rot_dot_state[slot] = -1;
}
static void rot_dots_make(int slot) {
    lv_obj_t * tile = rot_tile[slot];
    if (!tile || rot_dot[slot][0]) return;
    for (int k = 0; k < ROT_DOTS_MAX; k++) {
        lv_obj_t * d = lv_obj_create(tile);
        lv_obj_set_size(d, 6, 6);
        lv_obj_clear_flag(d, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(d, LV_OBJ_FLAG_IGNORE_LAYOUT | LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(d, 0, 0);
        lv_obj_set_style_pad_all(d, 0, 0);
        rot_dot[slot][k] = d;
    }
    rot_dot_state[slot] = -1;
}

/* A press on a tile that rotates, on the home screen (tile_slots_rot_touch_at). */
static int rot_hit(int x, int y) {
    if (!scr_root || lv_scr_act() != scr_root) return 0;
    for (int slot = 0; slot < TILE_SLOT_COUNT; slot++) {
        lv_obj_t * t = rot_tile[slot];
        if (!t || !tile_slots_rotating(slot) || lv_obj_has_flag(t, LV_OBJ_FLAG_HIDDEN)) continue;
        lv_obj_t * p = lv_obj_get_parent(t);
        if (p && lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN)) continue;      /* a page that is not shown */
        lv_area_t a;
        lv_obj_get_coords(t, &a);
        if (x >= a.x1 && x <= a.x2 && y >= a.y1 && y <= a.y2) return 1;
    }
    return 0;
}

/* The four fixed right-hand tiles showing another built-in content (Klok, Water, ...): their own
 * labels have their own fonts, colours and places, so that content goes on a plain overlay with
 * title / value / line, as on a page tile. A tap opens that content's screen. */
typedef struct { lv_obj_t * root, * title, * main, * sub; } slot_text_view_t;
static slot_text_view_t slot_text[4];
static void on_slot_text_tap(lv_event_t * e) {
    int ai = (int)(intptr_t)lv_event_get_user_data(e);
    open_integration_by_id(tile_slots_binding(ai));
}
static void make_slot_text(lv_obj_t * tile, int ai) {
    if (!tile || ai < 0 || ai > 3) return;
    slot_text_view_t * v = &slot_text[ai];
    v->root = lv_obj_create(tile);
    lv_obj_set_size(v->root, LV_PCT(100), LV_PCT(100));
    ui_obj_align(v->root, LV_ALIGN_TOP_LEFT, 0, 0);
    ui_obj_set_style_bg_color(v->root, lv_color_hex(THEME_CARD_BG), 0);
    ui_obj_set_style_bg_opa(v->root, LV_OPA_COVER, 0);
    tile_inner_clear(v->root);
    lv_obj_set_style_radius(v->root, 10, 0);
    lv_obj_set_style_pad_all(v->root, SX(8), 0);
    ui_obj_set_style_border_width(v->root, 0, 0);
    ui_obj_clear_flag(v->root, LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_add_flag(v->root, LV_OBJ_FLAG_HIDDEN | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(v->root, on_slot_text_tap, LV_EVENT_CLICKED, (void *)(intptr_t)ai);
    v->title = lv_label_create(v->root);
    ui_obj_set_style_text_color(v->title, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(v->title, SF(18), 0);
    ui_obj_align(v->title, LV_ALIGN_TOP_LEFT, 0, 0);
    v->main = lv_label_create(v->root);
    ui_obj_set_style_text_color(v->main, lv_color_hex(THEME_TEXT_HI), 0);
    v->sub = lv_label_create(v->root);
    ui_obj_set_style_text_color(v->sub, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(v->sub, SF(16), 0);
    lv_label_set_long_mode(v->sub, LV_LABEL_LONG_DOT);
    lv_obj_set_width(v->sub, LV_PCT(100));
    lv_obj_set_style_text_align(v->sub, LV_TEXT_ALIGN_CENTER, 0);
    ui_obj_align(v->sub, LV_ALIGN_BOTTOM_MID, 0, -SY(8));
    ui_label_set_text(v->title, ""); ui_label_set_text(v->main, ""); ui_label_set_text(v->sub, "");
}

static void rot_dots_update(void) {
    int paused = tile_slots_rot_paused();
    for (int slot = 0; slot < TILE_SLOT_COUNT; slot++) {
        if (!rot_tile[slot]) continue;
        int n = 0, pos = tile_slots_rot_pos(slot, &n);
        int show = tile_slots_rotating(slot) ? (n > ROT_DOTS_MAX ? ROT_DOTS_MAX : n) : 0;
        if (!rot_dot[slot][0]) {
            if (!show) continue;                     /* not rotating: no dots made */
            rot_dots_make(slot);
            if (!rot_dot[slot][0]) continue;
        }
        if (pos >= ROT_DOTS_MAX) pos = ROT_DOTS_MAX - 1;
        int st = show * 100 + (pos < 0 ? 9 : pos) * 10 + (paused ? 1 : 0);
        if (st == rot_dot_state[slot]) continue;
        rot_dot_state[slot] = st;
        for (int k = 0; k < ROT_DOTS_MAX; k++) {
            lv_obj_t * d = rot_dot[slot][k];
            if (k >= show) { lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN); continue; }
            lv_obj_clear_flag(d, LV_OBJ_FLAG_HIDDEN);
            lv_obj_align(d, LV_ALIGN_BOTTOM_MID, (2 * k - (show - 1)) * 6, -3);
            lv_obj_set_style_bg_color(d, lv_color_hex(k == pos ? (paused ? 0xffcc44 : THEME_TEXT_HI) : THEME_TEXT_DIM), 0);
            lv_obj_set_style_bg_opa(d, k == pos ? LV_OPA_COVER : LV_OPA_60, 0);
        }
    }
    /* Keep the dots on top: an overlay (agenda, waste, text) is brought to the front when it is
     * filled, which put it over the dots. Moved only when something got above them. */
    for (int slot = 0; slot < TILE_SLOT_COUNT; slot++) {
        lv_obj_t * d0 = rot_dot[slot][0];
        if (!d0 || lv_obj_has_flag(d0, LV_OBJ_FLAG_HIDDEN)) continue;
        lv_obj_t * t = lv_obj_get_parent(d0);
        if ((int)lv_obj_get_index(d0) >= (int)lv_obj_get_child_cnt(t) - ROT_DOTS_MAX) continue;
        for (int k = 0; k < ROT_DOTS_MAX; k++) lv_obj_move_foreground(rot_dot[slot][k]);
    }
}

static void on_slot_agenda_tap(lv_event_t * e) {
    (void)e;
    screen_calendar_show();
}

/* The radar tile: the Buienradar map on the whole tile, no title (it says what it is). */
static void radar_tile_fill(lv_obj_t * tile, lv_obj_t * title) {
    /* no title: the map says what it is, and gets the whole tile
     * (as the dim block) */
    if (title) ui_obj_add_flag(title, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(tile);
    int cw = lv_obj_get_content_width(tile);
    int ch = lv_obj_get_content_height(tile);
    lv_obj_t * rv = radar_view_create(tile, cw, ch, 8, THEME_CARD_BG,
                                      &settings.radar_tile_mode, 0);
    if (rv) lv_obj_align(rv, LV_ALIGN_TOP_LEFT, 0, 0);
}

/* A stand-in for a tile whose picture comes later: an icon and a word, in a column on a tall tile and in a row on a low one. */
static void icon_word_fill(lv_obj_t * tile, lv_obj_t * title, const char * icon, uint32_t color, const char * word) {
    if (title) ui_obj_add_flag(title, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(tile);
    int ch = lv_obj_get_content_height(tile);
    lv_obj_t * col = lv_obj_create(tile);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, ch >= SY(150) ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(col, SX(10), 0);
    lv_obj_clear_flag(col, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_center(col);
    lv_obj_t * ic = lv_label_create(col);
    ui_obj_set_style_text_font(ic, ch >= SY(150) ? &lv_font_montserrat_48 : &lv_font_montserrat_28, 0);
    ui_obj_set_style_text_color(ic, lv_color_hex(color), 0);
    ui_label_set_text(ic, icon);
    lv_obj_t * tl = lv_label_create(col);
    ui_obj_set_style_text_font(tl, SF(20), 0);
    ui_obj_set_style_text_color(tl, lv_color_hex(THEME_TEXT_HI), 0);
    ui_label_set_text(tl, word);
}

/* Previews of the camera and the radar tile for the "Tegel toevoegen" window (tile_preview.c). Not the real picture: a camera
 * has to be fetched, and the radar map is built in steps by a timer, so at the moment of the photo both are still empty. */
void home_camera_preview(lv_obj_t * tile, lv_obj_t * title) { icon_word_fill(tile, title, LV_SYMBOL_VIDEO, 0xb39ddb, "Camera"); }
void home_radar_preview(lv_obj_t * tile, lv_obj_t * title)  { icon_word_fill(tile, title, LV_SYMBOL_GPS, 0x3a77aa, "Radar"); }

static void fill_agenda_view(lv_obj_t * parent, lv_obj_t * lbl_dates, lv_obj_t * lbl_times, lv_obj_t * lbl_titles, lv_coord_t avail_h);

/* The agenda tile's three columns (dates, times, titles) on a tile made by make_tile(); `title` is the tile's title. */
static void agenda_tile_build(lv_obj_t * tile, lv_obj_t * title) {
    tile_cal_title = title;
    tile_cal_dates = lv_label_create(tile);
    ui_obj_set_style_text_color(tile_cal_dates, lv_color_hex(settings.home_light_mode ? 0x1d4ed8 : 0xaad4f5), 0);
    ui_obj_set_style_text_font(tile_cal_dates, SF(14), 0);
    lv_label_set_long_mode(tile_cal_dates, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(tile_cal_dates, SX(38));
    ui_obj_align(tile_cal_dates, LV_ALIGN_TOP_LEFT, 0, SY(38));
    ui_obj_add_flag(tile_cal_dates, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(tile_cal_dates, on_slot_agenda_tap, LV_EVENT_CLICKED, NULL);
    ui_label_set_text(tile_cal_dates, "");

    tile_cal_times = lv_label_create(tile);
    ui_obj_set_style_text_color(tile_cal_times, lv_color_hex(settings.home_light_mode ? 0x2563eb : 0x88ccff), 0);
    ui_obj_set_style_text_font(tile_cal_times, SF(14), 0);
    lv_label_set_long_mode(tile_cal_times, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(tile_cal_times, SX(38));
    ui_obj_align(tile_cal_times, LV_ALIGN_TOP_LEFT, SX(42), SY(38));
    ui_obj_add_flag(tile_cal_times, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(tile_cal_times, on_slot_agenda_tap, LV_EVENT_CLICKED, NULL);
    ui_label_set_text(tile_cal_times, "");

    tile_cal_titles = lv_label_create(tile);
    ui_obj_set_style_text_color(tile_cal_titles, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(tile_cal_titles, SF(14), 0);
    lv_label_set_long_mode(tile_cal_titles, LV_LABEL_LONG_CLIP);
    ui_obj_align(tile_cal_titles, LV_ALIGN_TOP_LEFT, SX(86), SY(38));
    ui_obj_add_flag(tile_cal_titles, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(tile_cal_titles, on_slot_agenda_tap, LV_EVENT_CLICKED, NULL);
    ui_label_set_text(tile_cal_titles, "...");
}

/* Fill the agenda tile from the calendar state (no I/O). */
static void agenda_tile_refresh(void) {
    if (!(tile_cal_dates && tile_cal_times && tile_cal_titles)) return;
    lv_obj_t * p = lv_obj_get_parent(tile_cal_dates);
    lv_coord_t th = lv_obj_get_height(p);
    if (th <= 0) th = SY(150);
    lv_coord_t avail_h = th - SY(46);
    /* with events the day headers head the list; without, the title says what the tile is */
    int listing = calendar_configured() && calendar_state.count > 0;
    if (tile_cal_title) {
        if (listing) ui_obj_add_flag(tile_cal_title, LV_OBJ_FLAG_HIDDEN);
        else         ui_obj_clear_flag(tile_cal_title, LV_OBJ_FLAG_HIDDEN);
    }
    if (listing) avail_h = th - SY(16);
    fill_agenda_view(p, tile_cal_dates, tile_cal_times, tile_cal_titles, avail_h);
}

/* A preview of the tile for the "Tegel toevoegen" window (tile_preview.c); leaves the home tile alone. */
void home_agenda_preview(lv_obj_t * tile, lv_obj_t * title) {
    lv_obj_t * d = tile_cal_dates, * t = tile_cal_times, * ti = tile_cal_titles, * tt = tile_cal_title;
    agenda_tile_build(tile, title);
    lv_obj_update_layout(tile);                 /* the refresh reads the places of the labels */
    agenda_tile_refresh();
    tile_cal_dates = d; tile_cal_times = t; tile_cal_titles = ti; tile_cal_title = tt;
}


static slot_agenda_view_t * make_slot_agenda(lv_obj_t * tile, uint32_t bg) {
    if (!tile) return NULL;
    slot_agenda_view_t * a = calloc(1, sizeof(*a));
    if (!a) return NULL;

    a->root = lv_obj_create(tile);
    lv_obj_set_size(a->root, LV_PCT(100), LV_PCT(100));
    ui_obj_align(a->root, LV_ALIGN_TOP_LEFT, 0, 0);
    ui_obj_set_style_bg_color(a->root, lv_color_hex(THEME_CARD_BG), 0);
    ui_obj_set_style_bg_opa(a->root, LV_OPA_COVER, 0);
    tile_inner_clear(a->root);
    lv_obj_set_style_radius(a->root, 10, 0);
    lv_obj_set_style_pad_all(a->root, SX(8), 0);
    ui_obj_set_style_border_width(a->root, 0, 0);
    ui_obj_clear_flag(a->root, LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_add_flag(a->root, LV_OBJ_FLAG_HIDDEN);
    ui_obj_add_flag(a->root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(a->root, on_slot_agenda_tap, LV_EVENT_CLICKED, NULL);

    a->lbl_hdr = lv_label_create(a->root);
    ui_obj_set_style_text_color(a->lbl_hdr, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(a->lbl_hdr, SF(18), 0);
    ui_label_set_text(a->lbl_hdr, tr("Agenda", "Calendar"));
    ui_obj_align(a->lbl_hdr, LV_ALIGN_TOP_LEFT, 0, 0);

    /* Column 1: Date (e.g. "wo", "15-10") */
    a->lbl_dates = lv_label_create(a->root);
    ui_obj_set_style_text_color(a->lbl_dates, lv_color_hex(settings.home_light_mode ? 0x1d4ed8 : 0xaad4f5), 0);
    ui_obj_set_style_text_font(a->lbl_dates, SF(14), 0);
    lv_label_set_long_mode(a->lbl_dates, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(a->lbl_dates, SX(38));
    ui_obj_align(a->lbl_dates, LV_ALIGN_TOP_LEFT, 0, SY(24));

    /* Column 2: Start time (e.g. "13:00") */
    a->lbl_times = lv_label_create(a->root);
    ui_obj_set_style_text_color(a->lbl_times, lv_color_hex(settings.home_light_mode ? 0x2563eb : 0x88ccff), 0);
    ui_obj_set_style_text_font(a->lbl_times, SF(14), 0);
    lv_label_set_long_mode(a->lbl_times, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(a->lbl_times, SX(38));
    ui_obj_align(a->lbl_times, LV_ALIGN_TOP_LEFT, SX(42), SY(24));

    /* Column 3: Title (width set dynamically at refresh) */
    a->lbl_titles = lv_label_create(a->root);
    ui_obj_set_style_text_color(a->lbl_titles, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(a->lbl_titles, SF(14), 0);
    lv_label_set_long_mode(a->lbl_titles, LV_LABEL_LONG_CLIP);
    ui_obj_align(a->lbl_titles, LV_ALIGN_TOP_LEFT, SX(86), SY(24));

    lv_obj_move_foreground(a->root);
    return a;
}

/* Which calendar (user request): a small bar in the calendar's colour left of
 * each agenda line. The bars are children of the labels' parent, marked with
 * LV_OBJ_FLAG_USER_1 and found again on every fill (no pointers to go stale
 * when the home screen is rebuilt); only changed values are written. */
#define AG_BAR_MAX 20
static const int * s_bar_map = NULL;   /* line -> event index (-1: a day header, no bar); NULL: line i = event i */
static const lv_coord_t * s_bar_y = NULL;   /* top of each bar's line; NULL: lines of lbl_dates */
static lv_coord_t s_bar_h = 0;              /* line pitch with s_bar_y */
static void agenda_bars(lv_obj_t * lbl_dates, int n, int on) {
    lv_obj_t * par = lbl_dates ? lv_obj_get_parent(lbl_dates) : NULL;
    if (!par) return;
    lv_obj_t * bars[AG_BAR_MAX];
    int nb = 0;
    uint32_t cnt = lv_obj_get_child_cnt(par);
    for (uint32_t i = 0; i < cnt && nb < AG_BAR_MAX; i++) {
        lv_obj_t * c = lv_obj_get_child(par, i);
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_USER_1)) bars[nb++] = c;
    }
    int want = on ? (n < AG_BAR_MAX ? n : AG_BAR_MAX) : 0;
    const lv_font_t * f = lv_obj_get_style_text_font(lbl_dates, LV_PART_MAIN);
    lv_coord_t lh = lv_font_get_line_height(f) + lv_obj_get_style_text_line_space(lbl_dates, LV_PART_MAIN);
    lv_coord_t y0 = lv_obj_get_y(lbl_dates);
    for (int i = 0; i < want; i++) {
        if (i >= nb) {
            lv_obj_t * b = lv_obj_create(par);
            lv_obj_remove_style_all(b);
            lv_obj_add_flag(b, LV_OBJ_FLAG_USER_1);
            lv_obj_clear_flag(b, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(b, 2, 0);
            bars[nb++] = b;
        }
        lv_obj_t * b = bars[i];
        int evi = s_bar_map ? s_bar_map[i] : i;
        if (evi < 0) { ui_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN); continue; }
        lv_coord_t x = 0, y = y0 + i * lh + 3, w = SX(4), h = lh - 6;
        if (s_bar_y) { y = s_bar_y[i] + 3; h = s_bar_h - 6; }
        if (h < 4) h = 4;
        if (lv_obj_get_x(b) != x || lv_obj_get_y(b) != y) lv_obj_set_pos(b, x, y);
        if (lv_obj_get_width(b) != w || lv_obj_get_height(b) != h) lv_obj_set_size(b, w, h);
        unsigned int bc = calendar_feed_color(calendar_state.ev[evi].feed);
        if (!bc) { ui_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN); continue; }       /* "Geen": no bar for this calendar */
        ui_obj_set_style_bg_color(b, lv_color_hex(bc), 0);
        ui_obj_clear_flag(b, LV_OBJ_FLAG_HIDDEN);
    }
    for (int i = want; i < nb; i++) ui_obj_add_flag(bars[i], LV_OBJ_FLAG_HIDDEN);
}

/* "wo 2 dec": the header above the events of one day. */
static void agenda_day_title(const char * ymd, char * out, size_t osz) {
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

/* Cut `s` with "..." so it is at most `w` px wide in font `f` (whole UTF-8 characters). */
static void agenda_fit(char * s, size_t sz, const lv_font_t * f, lv_coord_t w) {
    if (lv_txt_get_width(s, (uint32_t)strlen(s), f, 0, LV_TEXT_FLAG_NONE) <= w) return;
    size_t L = strlen(s);
    while (L > 0) {
        L--;
        while (L > 0 && ((unsigned char)s[L] & 0xC0) == 0x80) L--;
        char t[96];
        snprintf(t, sizeof t, "%.*s...", (int)L, s);
        if (lv_txt_get_width(t, (uint32_t)strlen(t), f, 0, LV_TEXT_FLAG_NONE) <= w) {
            snprintf(s, sz, "%s", t);
            return;
        }
    }
}

/* Agenda grouped by day: per day a header ("wo 2 dec", the day once, not on every
 * row) and under it one line per event: start time and title. Each day is its own
 * group of three labels (header, times, titles), so a small gap can sit between
 * the days. Inside a group the times and titles labels share one line pitch, so a
 * row's time, title and calendar bar stay level. Events use the small font (12 px),
 * headers the normal one; line_space makes the event pitch equal to the header's.
 * The groups are children of the view marked LV_OBJ_FLAG_USER_2 and found again on
 * every fill (as the bars), so nothing is created or deleted while data is steady.
 * The view's own three labels are left empty here (they carry the "no events" and
 * "calendar off" texts). Real data comes sorted from calendar.c: all-day events
 * (empty time) first in their day. */
#define AG_GROUP_MAX 10
static lv_obj_t * agenda_group_labels(lv_obj_t * par, lv_obj_t * out[], int want) {
    int n = 0;
    uint32_t cnt = lv_obj_get_child_cnt(par);
    for (uint32_t k = 0; k < cnt && n < 3 * AG_GROUP_MAX; k++) {
        lv_obj_t * c = lv_obj_get_child(par, k);
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_USER_2)) out[n++] = c;
    }
    while (n < 3 * want) {
        lv_obj_t * l = lv_label_create(par);
        lv_obj_add_flag(l, LV_OBJ_FLAG_USER_2);
        lv_obj_clear_flag(l, LV_OBJ_FLAG_CLICKABLE);         /* taps go to the tile */
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
        out[n++] = l;
    }
    return n ? out[0] : NULL;
}

static void agenda_groups_hide(lv_obj_t * par) {
    if (!par) return;
    uint32_t cnt = lv_obj_get_child_cnt(par);
    for (uint32_t k = 0; k < cnt; k++) {
        lv_obj_t * c = lv_obj_get_child(par, k);
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_USER_2)) ui_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
    }
}

static void ag_place(lv_obj_t * o, lv_coord_t x, lv_coord_t y, lv_coord_t w) {
    if (lv_obj_get_x(o) != x || lv_obj_get_y(o) != y) lv_obj_set_pos(o, x, y);
    if (lv_obj_get_width(o) != w) lv_obj_set_width(o, w);
}

static void agenda_fill_days(lv_obj_t * parent, lv_obj_t * lbl_dates, lv_obj_t * lbl_times, lv_obj_t * lbl_titles,
                             lv_coord_t avail_h, lv_coord_t cw, int bars_on) {
    lv_obj_t * par = lv_obj_get_parent(lbl_dates);
    if (!par) return;
    (void)parent;
    const lv_font_t * fh = SF(14);                            /* day header */
    const lv_font_t * fe = SF(12);                            /* title */
    /* Times use Montserrat with tabular digits (all digits equally wide), so
     * "08:30", "12:00" and "17:15" are the same width and line up on the colon. */
    const lv_font_t * ft = &lv_font_montserrat_12_tnum;      /* fe is 12 px on both Toons */
    lv_coord_t pitch = lv_font_get_line_height(fh);
    lv_coord_t pad_e = pitch - lv_font_get_line_height(fe);   /* extra line space for the small font */
    if (pad_e < 0) pad_e = 0;
    lv_coord_t gap = SY(5);                                   /* between two days (4 px on Toon 1) */
    lv_coord_t hdr_after = 0;                                 /* between a day header and its first event */
    /* A tile of 3 grid rows or more gets more air: a bigger gap between days and a
     * little space under each header. It costs no events there; in a 2-row tile
     * it would push the second day out, so those keep the tight spacing. */
    if (avail_h > DISP_VER * 5 / 16) { gap = SY(10); hdr_after = SY(3); }
    lv_coord_t rowx = 0;                                      /* extra space between event rows (none) */
    lv_coord_t pe = pitch + rowx;                             /* event line pitch */

    lv_coord_t bar = bars_on ? SX(9) : 0;
    lv_coord_t tw = lv_txt_get_width("00:00", 5, ft, 0, LV_TEXT_FLAG_NONE) + 1;
    lv_coord_t tx = bar + tw + SX(6);
    lv_coord_t title_w = cw - tx - 2;

    /* lay the days out first: which events, which group, where */
    static int ev_line[AG_BAR_MAX];                           /* event index per bar */
    static lv_coord_t bar_y[AG_BAR_MAX];
    int g_first[AG_GROUP_MAX], g_n[AG_GROUP_MAX];
    lv_coord_t g_y[AG_GROUP_MAX];
    int ng = 0, nb = 0;
    lv_coord_t y0 = SY(2), y = y0, bottom = y0 + avail_h;
    for (int i = 0; i < calendar_state.count && nb < AG_BAR_MAX; i++) {
        const calendar_event_t * ev = &calendar_state.ev[i];
        int new_day = ng == 0 || strcmp(ev->date, calendar_state.ev[g_first[ng - 1]].date) != 0;
        if (new_day) {
            if (ng == AG_GROUP_MAX) break;
            lv_coord_t gy = ng ? y + gap : y;
            if (gy + pitch + hdr_after + pe > bottom) break;  /* a header with no event under it is useless */
            g_first[ng] = i; g_n[ng] = 0; g_y[ng] = gy;
            y = gy + pitch + hdr_after;
            ng++;
        }
        if (y + pe > bottom) break;
        ev_line[nb] = i;
        bar_y[nb] = y;
        nb++;
        g_n[ng - 1]++;
        y += pe;
    }

    lv_obj_t * L[3 * AG_GROUP_MAX];
    agenda_group_labels(par, L, ng);
    lv_color_t c_time = lv_obj_get_style_text_color(lbl_times, LV_PART_MAIN);
    lv_color_t c_title = lv_obj_get_style_text_color(lbl_titles, LV_PART_MAIN);
    lv_color_t c_head = lv_color_hex(settings.home_light_mode ? 0x1d4ed8 : 0x6cb4f0);
    for (int g = 0; g < ng; g++) {
        lv_obj_t * lh = L[3 * g], * lt = L[3 * g + 1], * ll = L[3 * g + 2];
        char head[32], bt[256] = "", bl[1536] = "";
        agenda_day_title(calendar_state.ev[g_first[g]].date, head, sizeof head);
        for (int k = 0; k < g_n[g]; k++) {
            const calendar_event_t * ev = &calendar_state.ev[g_first[g] + k];
            const char * nl = k ? "\n" : "";
            strncat(bt, nl, sizeof bt - strlen(bt) - 1);
            strncat(bt, ev->time, sizeof bt - strlen(bt) - 1);    /* all-day: empty */
            char title[96]; size_t c = 0;
            for (const char * p = ev->summary; *p && c < sizeof title - 8; p++) title[c++] = (*p == '\r' || *p == '\n') ? ' ' : *p;
            title[c] = 0;
            agenda_fit(title, sizeof title, fe, title_w);
            strncat(bl, nl, sizeof bl - strlen(bl) - 1);
            strncat(bl, title, sizeof bl - strlen(bl) - 1);
        }
        ui_obj_set_style_text_font(lh, fh, 0);
        ui_obj_set_style_text_color(lh, c_head, 0);
        ag_place(lh, 0, g_y[g], cw);
        ui_label_set_text(lh, head);

        lv_coord_t ey = g_y[g] + pitch + hdr_after + (pad_e + rowx) / 2;   /* the small font sits centred on its line */
        ui_obj_set_style_text_font(lt, ft, 0);
        ui_obj_set_style_text_color(lt, c_time, 0);
        lv_obj_set_style_text_line_space(lt, pad_e + rowx, 0);
        ag_place(lt, bar, ey, tw);
        ui_label_set_text(lt, bt);

        ui_obj_set_style_text_font(ll, fe, 0);
        ui_obj_set_style_text_color(ll, c_title, 0);
        lv_obj_set_style_text_line_space(ll, pad_e + rowx, 0);
        ag_place(ll, tx, ey, title_w);
        ui_label_set_text(ll, bl);
        for (int k = 0; k < 3; k++) ui_obj_clear_flag(L[3 * g + k], LV_OBJ_FLAG_HIDDEN);
    }
    /* groups left over from a fuller agenda */
    uint32_t cnt = lv_obj_get_child_cnt(par);
    for (uint32_t k = 0, seen = 0; k < cnt; k++) {
        lv_obj_t * c = lv_obj_get_child(par, k);
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_USER_2) && seen++ >= (uint32_t)(3 * ng)) ui_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
    }

    ui_label_set_text(lbl_dates, "");
    ui_label_set_text(lbl_times, "");
    ui_label_set_text(lbl_titles, "");
    s_bar_map = ev_line;
    s_bar_y = bar_y;
    s_bar_h = pe;
    agenda_bars(lbl_dates, nb, bars_on);
    s_bar_map = NULL;
    s_bar_y = NULL;
}

/* Fill an agenda view (dates column + times column + titles column) row for row. */
static void fill_agenda_view(lv_obj_t * parent, lv_obj_t * lbl_dates, lv_obj_t * lbl_times, lv_obj_t * lbl_titles, lv_coord_t avail_h) {
    if (!lbl_dates || !lbl_times || !lbl_titles) return;

    lv_coord_t cw = 0;
    if (parent) {
        cw = lv_obj_get_content_width(parent);
        if (cw <= 0) cw = lv_obj_get_width(parent);
    }
    if (cw <= 0) cw = SX(198);

    int bars_on = calendar_colors_on() && calendar_configured() && calendar_state.count > 0;
    if (!calendar_configured()) {
        agenda_bars(lbl_dates, 0, 0);
        agenda_groups_hide(lv_obj_get_parent(lbl_dates));
        ui_label_set_text(lbl_dates, "");
        ui_label_set_text(lbl_times, "");
        lv_obj_set_pos(lbl_titles, 0, lv_obj_get_y(lbl_dates));
        lv_obj_set_width(lbl_titles, cw);
        ui_label_set_text(lbl_titles, tr("Agenda uit", "Calendar off"));
        return;
    }

    if (calendar_state.count <= 0) {
        agenda_bars(lbl_dates, 0, 0);
        agenda_groups_hide(lv_obj_get_parent(lbl_dates));
        ui_label_set_text(lbl_dates, "");
        ui_label_set_text(lbl_times, "");
        lv_obj_set_pos(lbl_titles, 0, lv_obj_get_y(lbl_dates));
        lv_obj_set_width(lbl_titles, cw);
        ui_label_set_text(lbl_titles, tr("Geen afspraken", "No events"));
        return;
    }

    agenda_fill_days(parent, lbl_dates, lbl_times, lbl_titles, avail_h, cw, bars_on);
    return;
}

/* Fill an agenda slot overlay with upcoming events. */
static void fill_agenda_overlay(slot_agenda_view_t * a) {
    if (!a || !a->root) return;
    lv_coord_t th = lv_obj_get_height(lv_obj_get_parent(a->root));
    if (th <= 0) th = lv_obj_get_height(a->root);
    if (th <= 0) th = SY(130);
    lv_coord_t avail_h = th - SY(34);
    /* With events the day headers head the list, so no "Agenda" title; without
     * them ("Geen afspraken", "Agenda uit") the title says what the tile is. */
    int listing = calendar_configured() && calendar_state.count > 0;
    if (a->lbl_hdr) {
        if (listing) ui_obj_add_flag(a->lbl_hdr, LV_OBJ_FLAG_HIDDEN);
        else         ui_obj_clear_flag(a->lbl_hdr, LV_OBJ_FLAG_HIDDEN);
    }
    if (listing) avail_h = th - SY(14);
    fill_agenda_view(a->root, a->lbl_dates, a->lbl_times, a->lbl_titles, avail_h);
}

static void on_slot_waste_tap(lv_event_t * e) {
    (void)e;
}

/* ---- Philips Hue tile ("local:hue") ------------------------------------
 * Assigned to a free tile slot in Settings -> Tegels, so it never covers
 * another app's control. Shows the room/zone picked in Tegelinhoud
 * (settings.hue_tile_group; none = all lamps) with an on/off button; tapping
 * the rest of the tile opens the Hue screen, a long press Tegelinhoud. */
typedef struct {
    lv_obj_t * root;
    lv_obj_t * lbl_name;
    lv_obj_t * lbl_state;
    lv_obj_t * btn;
    lv_obj_t * btn_lbl;
} slot_hue_view_t;
static slot_hue_view_t * slot_hue[4] = {0};

static void on_slot_hue_open(lv_event_t * e) {
    (void)e;
    ui_push_owned(screen_hue_create());
}

/* The overlay covers the tile, so the tile's own long press does not reach it. */
static void on_slot_hue_longpress(lv_event_t * e) {
    lv_indev_t * in = lv_indev_get_act();
    if (in) lv_indev_wait_release(in);          /* no tap on release: that would open the Hue screen / switch the lamps */
    on_tile_longpress(e);
}

/* Locked copy of hue_state (hue_snapshot): the Hue poll thread rewrites the
 * shared lists while these UI-thread readers run. Static: ~10 KB. */
static hue_state_t s_hue_snap;

static void on_slot_hue_toggle(lv_event_t * e) {
    (void)e;
    hue_group_t G;
    if (hue_tile_group_get(&G)) {
        hue_group_set_on_async(G.id, !G.any_on);
    } else {
        int any = 0;
        hue_snapshot(&s_hue_snap);
        for (int i = 0; i < s_hue_snap.count && i < HUE_MAX_LIGHTS; i++)
            if (s_hue_snap.lights[i].on) { any = 1; break; }
        if (any) hue_all_off_async(); else hue_all_on_async();
    }
}

static slot_hue_view_t * make_slot_hue(lv_obj_t * tile, lv_obj_t * title, int slot) {
    if (!tile) return NULL;
    slot_hue_view_t * v = calloc(1, sizeof *v);
    if (!v) return NULL;
    /* Cover the tile from just below its colour bar + title (the tile's own
     * title label shows "Philips Hue"), so it looks like every other tile.
     * Measured from the real title, since it sits lower on a Toon 1. */
    lv_obj_update_layout(tile);
    lv_coord_t th = lv_obj_get_content_height(tile);
    lv_coord_t top = SY(34);
    if (title) {
        lv_coord_t content_y1 = tile->coords.y1 + lv_obj_get_style_pad_top(tile, LV_PART_MAIN);
        lv_coord_t t = title->coords.y2 - content_y1 + 3;
        if (t > 0 && t < th - SY(40)) top = t;
    }
    v->root = lv_obj_create(tile);
    lv_obj_set_size(v->root, LV_PCT(100), th - top);
    lv_obj_set_pos(v->root, 0, top);
    ui_obj_set_style_bg_color(v->root, lv_color_hex(THEME_CARD_BG), 0);
    ui_obj_set_style_bg_opa(v->root, LV_OPA_COVER, 0);
    tile_inner_clear(v->root);
    ui_obj_set_style_border_width(v->root, 0, 0);
    lv_obj_set_style_radius(v->root, 0, 0);
    lv_obj_set_style_pad_all(v->root, 0, 0);
    ui_obj_clear_flag(v->root, LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_add_flag(v->root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(v->root, on_slot_hue_open, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(v->root, on_slot_hue_longpress, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)slot);

    v->lbl_name = lv_label_create(v->root);
    ui_obj_set_style_text_color(v->lbl_name, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(v->lbl_name, SF(18), 0);
    lv_label_set_long_mode(v->lbl_name, LV_LABEL_LONG_DOT);
    lv_obj_set_width(v->lbl_name, LV_PCT(100));
    ui_obj_align(v->lbl_name, LV_ALIGN_TOP_LEFT, 0, 0);

    v->lbl_state = lv_label_create(v->root);
    ui_obj_set_style_text_font(v->lbl_state, SF(14), 0);
    ui_obj_align(v->lbl_state, LV_ALIGN_BOTTOM_LEFT, 0, SY(-6));

    v->btn = lv_btn_create(v->root);
    lv_obj_set_size(v->btn, SX(72), SY(38));
    ui_obj_align(v->btn, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_radius(v->btn, 8, 0);
    lv_obj_set_ext_click_area(v->btn, 10);
    lv_obj_add_event_cb(v->btn, on_slot_hue_toggle, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(v->btn, on_slot_hue_longpress, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)slot);
    v->btn_lbl = lv_label_create(v->btn);
    ui_obj_set_style_text_color(v->btn_lbl, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_text_font(v->btn_lbl, SF(14), 0);
    lv_obj_center(v->btn_lbl);

    ui_obj_add_flag(v->root, LV_OBJ_FLAG_HIDDEN);
    return v;
}

static void fill_hue_overlay(slot_hue_view_t * v) {
    if (!v) return;
    if (!settings.hue_enabled || !hue_state.connected) {
        ui_label_set_text(v->lbl_name, tr("Niet verbonden", "Not connected"));
        ui_label_set_text(v->lbl_state, "");
        ui_obj_add_flag(v->btn, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    ui_obj_clear_flag(v->btn, LV_OBJ_FLAG_HIDDEN);
    hue_group_t G;
    int on = 0, n_on = 0, n = 0;
    if (hue_tile_group_get(&G)) {
        ui_label_set_text(v->lbl_name, G.name);
        on = G.any_on;
        n = G.n_lights;
        if (on) ui_label_set_text_fmt(v->lbl_state, "%s  %d%%", G.all_on ? tr("aan", "on") : tr("deels aan", "partly on"), G.bri_pct);
        else    ui_label_set_text(v->lbl_state, tr("uit", "off"));
    } else {
        ui_label_set_text(v->lbl_name, tr("Alle lampen", "All lights"));
        hue_snapshot(&s_hue_snap);
        for (int i = 0; i < s_hue_snap.count && i < HUE_MAX_LIGHTS; i++) if (s_hue_snap.lights[i].on) n_on++;
        n = s_hue_snap.count;
        on = n_on > 0;
        if (on) ui_label_set_text_fmt(v->lbl_state, tr("%d van %d aan", "%d of %d on"), n_on, n);
        else    ui_label_set_text(v->lbl_state, tr("uit", "off"));
    }
    (void)n;
    ui_obj_set_style_text_color(v->lbl_state, lv_color_hex(on ? THEME_ACCENT_BLUE : THEME_TEXT_DIM), 0);
    ui_obj_set_style_bg_color(v->btn, lv_color_hex(on ? THEME_ACCENT_BLUE : THEME_OFF), 0);
    ui_label_set_text(v->btn_lbl, on ? tr("Aan", "On") : tr("Uit", "Off"));
}

static lv_obj_t * make_slot_waste(lv_obj_t * tile, uint32_t bg) {
    if (!tile) return NULL;
    lv_obj_t * l = lv_label_create(tile);
    ui_obj_set_style_bg_color(l, lv_color_hex(THEME_CARD_BG), 0);
    ui_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    tile_inner_clear(l);
    lv_obj_set_style_radius(l, 10, 0);
    lv_obj_set_style_pad_all(l, SX(6), 0);
    ui_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(l, SF(14), 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_size(l, LV_PCT(100), LV_PCT(100));
    ui_obj_align(l, LV_ALIGN_TOP_LEFT, 0, 0);
    ui_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
    ui_obj_add_flag(l, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(l, on_slot_waste_tap, LV_EVENT_CLICKED, NULL);
    lv_obj_move_foreground(l);                 /* cover the tile's own widgets */
    return l;
}

static void fill_waste_overlay(lv_obj_t * l) {
    if (!l) return;
    lv_coord_t th = lv_obj_get_height(lv_obj_get_parent(l));
    if (th <= 0) th = lv_obj_get_height(l);
    if (th <= 0) th = SY(120);

    /* Determine how many pickup lines fit based on available tile height.
     * Header "Afval" + padding takes ~28px; each pickup line takes ~17px. */
    int max_lines = (th - SY(28)) / SY(17);
    if (max_lines < 1) max_lines = 1;
    if (max_lines > 4) max_lines = 4;

    waste_pickup_t pickups[4] = {0};
    int n = waste_state.connected ? waste_next_n_windowed(365, pickups, 4) : 0;
    if (n == 0 && waste_state.connected) {
        waste_pickup_t p1 = {0}, p2 = {0};
        int n2 = waste_next_2_pickups(&p1, &p2);
        if (n2 >= 1) { pickups[0] = p1; n = 1; }
        if (n2 >= 2) { pickups[1] = p2; n = 2; }
    }

    char out[512] = "";
    if (n >= 1) {
        snprintf(out, sizeof out, "%s", tr("Afval", "Waste"));
        int lines = (n < max_lines) ? n : max_lines;
        for (int i = 0; i < lines; i++) {
            char when[32], line[96];
            waste_when_text(pickups[i].date, when, sizeof when);
            snprintf(line, sizeof line, "\n%s  %s", when, pickups[i].labels);
            strncat(out, line, sizeof out - strlen(out) - 1);
        }
    } else {
        snprintf(out, sizeof out, "%s\n%s",
                 tr("Afval", "Waste"),
                 waste_state.connected ? tr("Geen ophaaldata", "No pickups") : "...");
    }
    ui_label_set_text(l, out);
}

static void on_slot_templogger_tap(lv_event_t * e) {
    (void)e;
    ui_push_owned(screen_chart_24h_create(tile_slots_integration_by_id("temperaturelogger")));
}

static slot_templogger_view_t * make_slot_templogger(lv_obj_t * tile) {
    if (!tile) return NULL;
    slot_templogger_view_t * v = calloc(1, sizeof(*v));
    if (!v) return NULL;

    lv_obj_t * root = lv_obj_create(tile);
    v->root = root;
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_pos(root, 0, 0);
    ui_obj_set_style_bg_color(root, lv_color_hex(THEME_CARD_BG), 0);
    ui_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    tile_inner_clear(root);
    lv_obj_set_style_radius(root, 10, 0);
    lv_obj_set_style_pad_all(root, SX(6), 0);
    ui_obj_set_style_border_width(root, 0, 0);
    ui_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(root, on_slot_templogger_tap, LV_EVENT_CLICKED, NULL);

    /* Blue accent bar at top */
    lv_obj_t * bar = lv_obj_create(root);
    lv_obj_set_size(bar, LV_PCT(100), 3);
    ui_obj_align(bar, LV_ALIGN_TOP_MID, 0, 0);
    ui_obj_set_style_bg_color(bar, lv_color_hex(0x3388ff), 0);
    ui_obj_set_style_border_width(bar, 0, 0);
    ui_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);   /* accent bars are no longer shown */

    /* Title label */
    lv_obj_t * lt = lv_label_create(root);
    v->lbl_title = lt;
    ui_obj_set_style_text_color(lt, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lt, SF(16), 0);
    ui_label_set_text(lt, tr("Temperatuur", "Temperature"));
    ui_obj_align(lt, LV_ALIGN_TOP_LEFT, SX(2), SY(8));

    /* Value label */
    lv_obj_t * lv = lv_label_create(root);
    v->lbl_val = lv;
    ui_obj_set_style_text_color(lv, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lv, SF(18), 0);
    ui_label_set_text(lv, "--.- °C");
    ui_obj_align(lv, LV_ALIGN_TOP_RIGHT, SX(-2), SY(6));

    /* 24-hour mini sparkline chart */
    lv_obj_t * ch = lv_chart_create(root);
    v->chart = ch;
    lv_obj_set_size(ch, LV_PCT(100), SY(78));
    ui_obj_align(ch, LV_ALIGN_BOTTOM_MID, 0, SY(-2));
    ui_obj_set_style_bg_color(ch, lv_color_hex(0x101722), 0);
    ui_obj_set_style_border_color(ch, lv_color_hex(0x1e2c3e), 0);
    ui_obj_set_style_border_width(ch, 1, 0);
    lv_obj_set_style_radius(ch, 6, 0);
    lv_obj_set_style_pad_all(ch, 2, 0);
    ui_obj_clear_flag(ch, LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_clear_flag(ch, LV_OBJ_FLAG_CLICKABLE);

    lv_chart_set_type(ch, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(ch, TEMPLOGGER_POINTS);
    lv_obj_set_style_size(ch, 0, LV_PART_INDICATOR);
    lv_obj_set_style_line_width(ch, 2, LV_PART_ITEMS);

    /* 3 subtle horizontal raster lines, 0 vertical */
    lv_chart_set_div_line_count(ch, 3, 0);
    ui_obj_set_style_line_color(ch, lv_color_hex(0x1e2c3e), LV_PART_MAIN);
    lv_obj_set_style_line_opa(ch, LV_OPA_60, LV_PART_MAIN);
    lv_obj_set_style_line_width(ch, 1, LV_PART_MAIN);

    /* Series: Room (blue), Setpoint (red), Outside (yellow) */
    v->ser_room = lv_chart_add_series(ch, lv_color_hex(0x3388ff), LV_CHART_AXIS_PRIMARY_Y);
    v->ser_sp   = lv_chart_add_series(ch, lv_color_hex(0xff4444), LV_CHART_AXIS_PRIMARY_Y);
    v->ser_out  = lv_chart_add_series(ch, lv_color_hex(0xffbb00), LV_CHART_AXIS_PRIMARY_Y);

    ui_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
    return v;
}

static void update_templogger_view(slot_templogger_view_t * v) {
    if (!v) return;
    templogger_snapshot_t snap;
    templogger_get_snapshot(&snap);

    if (v->lbl_val) {
        if (snap.latest_room > 0.0f)
            ui_label_set_text_fmt(v->lbl_val, "%.1f °C", snap.latest_room);
        else
            ui_label_set_text(v->lbl_val, "--.- °C");
    }

    if (!v->chart || !v->ser_room || !v->ser_sp || !v->ser_out) return;

    /* Calculate dynamic Y range with margin */
    float mn = 1e9f, mx = -1e9f;
    int has_pts = 0;
    for (int i = 0; i < TEMPLOGGER_POINTS; i++) {
        float r = snap.room[i];
        if (r > 0.0f && r < 50.0f) { if (r < mn) mn = r; if (r > mx) mx = r; has_pts = 1; }
        float sp = snap.setpoint[i];
        if (sp > 0.0f && sp < 40.0f) { if (sp < mn) mn = sp; if (sp > mx) mx = sp; has_pts = 1; }
        float out = snap.outside[i];
        if (out > -50.0f && out < 60.0f) { if (out < mn) mn = out; if (out > mx) mx = out; has_pts = 1; }
    }
    if (!has_pts) { mn = 15.0f; mx = 25.0f; }
    else {
        mn -= 1.0f;
        mx += 1.0f;
        if (mx - mn < 4.0f) mx = mn + 4.0f;
    }

    lv_chart_set_range(v->chart, LV_CHART_AXIS_PRIMARY_Y,
                       (lv_coord_t)(mn * 10.0f), (lv_coord_t)(mx * 10.0f));

    for (int i = 0; i < TEMPLOGGER_POINTS; i++) {
        float r = snap.room[i];
        v->ser_room->y_points[i] = (r > 0.0f && r < 50.0f) ? (lv_coord_t)(r * 10.0f) : LV_CHART_POINT_NONE;

        float sp = snap.setpoint[i];
        v->ser_sp->y_points[i] = (sp > 0.0f && sp < 40.0f) ? (lv_coord_t)(sp * 10.0f) : LV_CHART_POINT_NONE;

        float out = snap.outside[i];
        v->ser_out->y_points[i] = (out > -50.0f && out < 60.0f) ? (lv_coord_t)(out * 10.0f) : LV_CHART_POINT_NONE;
    }
    lv_chart_refresh(v->chart);
}

/* Either render the agenda overlay (when the slot is bound to "local:agenda")
 * or the Sonos overlay (when bound to "local:sonos") or the Waste overlay
 * (when bound to "local:waste") or the 24h temperature logger mini-graph
 * or fall back to the normal integration/built-in render. */
static int slot_render_or_agenda(int slot, int ai, lv_obj_t * lbl_main, lv_obj_t * lbl_sub) {
    const char * b = tile_slots_binding(slot);
    const integration_meta_t * m = tile_slots_meta_for(slot);

    /* Update title dynamically based on binding */
    if (slot >= 0 && slot < TILE_SLOT_COUNT && lbl_title_slot[slot]) {
        const char * title_to_show = NULL;
        if (b && (!strcmp(b, "local:templogger") || !strcmp(b, "temperaturelogger"))) {
            title_to_show = tr("Temperatuur", "Temperature");
        } else if (b && (!strcmp(b, "local:agenda") || !strcmp(b, "agenda") || (m && !strcmp(m->tile_type, "agenda_list")))) {
            title_to_show = tr("Agenda", "Calendar");
        } else if (b && !strcmp(b, "local:waste")) {
            title_to_show = tr("Afval", "Waste");
        } else if (b && !strcmp(b, "local:hue")) {
            title_to_show = "Philips Hue";
        } else if (b && m && (m->tile_title[0] || m->id[0])) {
            title_to_show = tile_slots_integration_title(m);
        } else {
            /* Default titles */
            switch (slot) {
                case TILE_SLOT_ENERGY: title_to_show = tr("Energie", "Energy"); break;
                case TILE_SLOT_FAMILY: title_to_show = tr("Familie", "Family"); break;
                case TILE_SLOT_VENT:   title_to_show = tr("Ventilatie", "Vent"); break;
                case TILE_SLOT_WATER:  title_to_show = tr("Water", "Water"); break;
                default: break;
            }
        }
        if (title_to_show) {
            ui_label_set_text(lbl_title_slot[slot], title_to_show);
        }
    }

    {   /* the text overlay only for a plain built-in content (the other overlays draw their own) */
        int texty = b && !strncmp(b, "local:", 6) && strcmp(b, "local:hue") && strcmp(b, "local:agenda") &&
                    strcmp(b, "local:waste") && strcmp(b, "local:templogger");
        if (ai >= 0 && ai < 4 && slot_text[ai].root && !texty) ui_obj_add_flag(slot_text[ai].root, LV_OBJ_FLAG_HIDDEN);
    }
    if (b && !strcmp(b, "local:hue")) {
        if (slot_waste[ai]) ui_obj_add_flag(slot_waste[ai], LV_OBJ_FLAG_HIDDEN);
        if (slot_agenda[ai]) ui_obj_add_flag(slot_agenda[ai]->root, LV_OBJ_FLAG_HIDDEN);
        if (slot_templogger[ai]) ui_obj_add_flag(slot_templogger[ai]->root, LV_OBJ_FLAG_HIDDEN);
        if (slot_hue[ai]) {
            fill_hue_overlay(slot_hue[ai]);
            ui_obj_clear_flag(slot_hue[ai]->root, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(slot_hue[ai]->root);
        }
        return 1;
    }
    if (slot_hue[ai]) ui_obj_add_flag(slot_hue[ai]->root, LV_OBJ_FLAG_HIDDEN);

    if (b && (!strcmp(b, "local:agenda") || !strcmp(b, "agenda") || (m && !strcmp(m->tile_type, "agenda_list")))) {
        if (slot_waste[ai]) ui_obj_add_flag(slot_waste[ai], LV_OBJ_FLAG_HIDDEN);
        if (slot_templogger[ai]) ui_obj_add_flag(slot_templogger[ai]->root, LV_OBJ_FLAG_HIDDEN);
        fill_agenda_overlay(slot_agenda[ai]);
        if (slot_agenda[ai]) { ui_obj_clear_flag(slot_agenda[ai]->root, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(slot_agenda[ai]->root); }
        return 1;
    }
    if (slot_agenda[ai]) ui_obj_add_flag(slot_agenda[ai]->root, LV_OBJ_FLAG_HIDDEN);

    if (b && !strcmp(b, "local:waste")) {
        if (slot_templogger[ai]) ui_obj_add_flag(slot_templogger[ai]->root, LV_OBJ_FLAG_HIDDEN);
        fill_waste_overlay(slot_waste[ai]);
        if (slot_waste[ai]) {
            ui_obj_clear_flag(slot_waste[ai], LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(slot_waste[ai]);
        }
        return 1;
    }
    if (slot_waste[ai]) ui_obj_add_flag(slot_waste[ai], LV_OBJ_FLAG_HIDDEN);

    if (b && (!strcmp(b, "local:templogger") || !strcmp(b, "temperaturelogger"))) {
        if (slot_templogger[ai]) {
            update_templogger_view(slot_templogger[ai]);
            ui_obj_clear_flag(slot_templogger[ai]->root, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(slot_templogger[ai]->root);
        }
        return 1;
    }
    if (slot_templogger[ai]) ui_obj_add_flag(slot_templogger[ai]->root, LV_OBJ_FLAG_HIDDEN);

    return render_tile_slot(slot, lbl_main, lbl_sub);
}

/* Render an integration's latest_value/subtitle into the given pair of
 * labels (the value shrunk to fit the tile when scale_val). Generic for any
 * marketplace app; render_tile_slot() decides whether a binding exists. */
static void render_meta_labels(const integration_meta_t * m, int scale_val,
                               lv_obj_t * lbl_main, lv_obj_t * lbl_sub) {
    if (lbl_main) {
        const char * v = (const char *)m->latest_value;
        char val_txt[96];
        if (v && v[0]) snprintf(val_txt, sizeof val_txt, "%s%s%s", v,
                                m->value_unit[0] ? " " : "", m->value_unit);
        else           snprintf(val_txt, sizeof val_txt, "%s...", m->tile_title);
        size_t vlen = strlen(val_txt);
        lv_obj_t * pt = lv_obj_get_parent(lbl_main);
        lv_coord_t avail_w = pt ? (lv_obj_get_content_width(pt) - 8) : 0;
        if (avail_w <= 0) avail_w = SX(200);

        if (vlen > 15) {
            lv_obj_set_width(lbl_main, avail_w);
            lv_label_set_long_mode(lbl_main, LV_LABEL_LONG_WRAP);
            lv_obj_set_style_text_align(lbl_main, LV_TEXT_ALIGN_CENTER, 0);
            ui_obj_set_style_text_font(lbl_main, SF(vlen > 35 ? 15 : 18), 0);
        } else {
            lv_obj_set_width(lbl_main, LV_SIZE_CONTENT);
            lv_label_set_long_mode(lbl_main, LV_LABEL_LONG_CLIP);
            if (scale_val && pt) {
                lv_coord_t th = lv_obj_get_height(pt);
                int start_px = (th >= 150) ? 48 : (th >= 125 ? 36 : (th >= 110 ? 28 : 22));
                static const int VSTEPS[] = { 48, 36, 28, 22, 18, 14 };
                const lv_font_t * vf = SF(14);
                for (unsigned i = 0; i < sizeof VSTEPS / sizeof VSTEPS[0]; i++) {
                    if (VSTEPS[i] > start_px) continue;
                    const lv_font_t * cand = SF(VSTEPS[i]);
                    lv_point_t sz;
                    lv_txt_get_size(&sz, val_txt, cand, 0, 0, LV_COORD_MAX, 0);
                    if (sz.x <= avail_w) { vf = cand; break; }
                }
                ui_obj_set_style_text_font(lbl_main, vf, 0);
            }
        }
        ui_label_set_text(lbl_main, val_txt);
    }
    if (lbl_sub) {
        const char * s = (const char *)m->latest_subtitle;
        if (s && s[0])
            ui_label_set_text_fmt(lbl_sub, "%s%s%s", s,
                                  m->subtitle_unit[0] ? " " : "",
                                  m->subtitle_unit);
        else
            ui_label_set_text(lbl_sub, "");
    }
}

static int render_tile_slot(int slot, lv_obj_t * lbl_main, lv_obj_t * lbl_sub) {
    const integration_meta_t * m = tile_slots_meta_for(slot);
    if (!m) {
        const char * lb = tile_slots_binding(slot);
        slot_text_view_t * v = (slot >= 0 && slot < 4) ? &slot_text[slot] : NULL;
        if (v && v->root && lb && !strncmp(lb, "local:", 6)) {   /* a built-in content chosen in Tegelinhoud */
            render_local_into(lb, v->title, v->main, v->sub);
            ui_obj_clear_flag(v->root, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(v->root);
            return 1;
        }
        if (v && v->root) ui_obj_add_flag(v->root, LV_OBJ_FLAG_HIDDEN);
        if (slot == TILE_SLOT_VENT) {
            vt_slot_own();
        } else if (slot == TILE_SLOT_ENERGY) {
            et_slot_own();
        }
        return 0;
    }

    /* An integration is bound to this slot — clear hardware-specific overlays generically */
    if (slot == TILE_SLOT_VENT) {
        vt_slot_app();
    } else if (slot == TILE_SLOT_ENERGY) {
        et_slot_app();
    }

    if (lbl_main) {
        ui_obj_clear_flag(lbl_main, LV_OBJ_FLAG_HIDDEN);
        ui_obj_set_style_text_color(lbl_main, lv_color_hex(THEME_TEXT_HI), 0);
    }
    if (lbl_sub) ui_obj_clear_flag(lbl_sub, LV_OBJ_FLAG_HIDDEN);
    render_meta_labels(m, slot >= TILE_SLOT_P1_0, lbl_main, lbl_sub);
    return 1;
}

/* Shrink a slot tile's title and subtitle to fit its width (not in a tile
 * lower than 110 px; the starting font size follows the tile height). */
static void fit_slot_ends(lv_obj_t * title, lv_obj_t * sub) {
    lv_obj_t * pt = title ? lv_obj_get_parent(title) : (sub ? lv_obj_get_parent(sub) : NULL);
    if (!pt) return;
    lv_coord_t tw = lv_obj_get_content_width(pt);
    lv_coord_t th = lv_obj_get_height(pt);
    if (tw <= 0 || th < 110) return;  /* horizontal 1-row tiles keep their compact layout */
    int base = (th >= 150) ? 28 : (th >= 110 ? 22 : 18);
#ifdef TOON1
    if (base > 22) base = 22;
    else if (base == 22) base = 20;
    else if (base == 18) base = 14;
#endif
    if (title) {
        const char * txt = lv_label_get_text(title);
        if (txt && txt[0]) fit_font(title, txt, tw - 4, base);
    }
    if (sub && !lv_obj_has_flag(sub, LV_OBJ_FLAG_HIDDEN)) {
        const char * txt = lv_label_get_text(sub);
        if (txt && txt[0]) fit_font(sub, txt, tw - 4, base);
    }
}

/* Render a specific integration's latest value/subtitle/title into a page-1
 * tile's labels (used by the auto-rotate slot, which shows arbitrary
 * integrations rather than a fixed binding). */
static void render_meta_into(const integration_meta_t * m,
                             lv_obj_t * title, lv_obj_t * main, lv_obj_t * sub) {
    if (!m) return;
    if (title) ui_label_set_text(title, tile_slots_integration_title(m));
    render_meta_labels(m, 1, main, sub);
    fit_slot_ends(title, sub);
}

/* Render a built-in ("local:") integration's live value into the rotate slot's
 * labels — energy/water/vent/family/air. Mirrors the fixed tiles' data sources
 * so the auto-rotate tile can cycle the local integrations too. */
static void render_local_into(const char * id, lv_obj_t * title,
                              lv_obj_t * main, lv_obj_t * sub) {
    if (sub) ui_label_set_text(sub, "");
    {   /* a picked Bluetooth sensor (blesens.h) */
        char bt[48], bm[48], bs[64];
        if (blesens_tile_text(id, bt, sizeof bt, bm, sizeof bm, bs, sizeof bs)) {
            if (main) {
                lv_obj_t * pt = lv_obj_get_parent(main);
                lv_coord_t th = pt ? lv_obj_get_height(pt) : 0;
                ui_obj_set_style_text_font(main, (th >= 230) ? SF(48) : (th >= 130 ? SF(28) : SF(22)), 0);
                ui_obj_set_style_text_color(main, lv_color_hex(THEME_TEXT_HI), 0);
                ui_obj_align(main, LV_ALIGN_CENTER, 0, th >= 130 ? -8 : 0);
                ui_label_set_text(main, bm);
            }
            if (title) ui_label_set_text(title, bt);
            if (sub)   ui_label_set_text(sub, bs);
            return;
        }
    }
    if (main) {
        lv_obj_t * pt = lv_obj_get_parent(main);
        lv_coord_t th = pt ? lv_obj_get_height(pt) : 0;
        const lv_font_t * vf = (th >= 230) ? SF(48) : (th >= 130 ? SF(28) : SF(22));
        ui_obj_set_style_text_font(main, vf, 0);
        ui_obj_set_style_text_color(main, lv_color_hex(THEME_TEXT_HI), 0);
        ui_obj_align(main, LV_ALIGN_CENTER, 0, th >= 130 ? -8 : 0);
    }
    if (!strcmp(id, "local:energy")) {
        if (title) ui_label_set_text(title, tr("Energie", "Energy"));
        if (main) {
            if (energy_connected()) ui_label_set_text_fmt(main, "%.0f W", energy_power_w());
            else                    ui_label_set_text(main, "-- W");
        }
    } else if (!strcmp(id, "local:water")) {
        if (title) ui_label_set_text(title, tr("Water", "Water"));
        if (water_available()) {
            if (main) ui_label_set_text_fmt(main, "%.1f L/min", water_now_lpm());
            if (sub) {
                float today = energy_water_today_m3();
                double m = water_meter_m3();
                if ((settings.water_tile_mode == 1 || m < 0) && today >= 0)   /* no meter reading: today */
                    ui_label_set_text_fmt(sub, tr("vandaag %.0f L", "today %.0f L"), (double)today * 1000.0);
                else if (m >= 0)
                    ui_label_set_text_fmt(sub, "%.2f m³", m);
                else
                    ui_label_set_text(sub, "");
            }
        } else {
            if (main) ui_label_set_text(main, "--");
            if (sub)  ui_label_set_text(sub, "");
        }
    } else if (!strcmp(id, "local:vent")) {
        if (title) ui_label_set_text(title, tr("Ventilatie", "Ventilation"));
        if (vent_state.connected) {
            if (main) ui_label_set_text_fmt(main, "%d%%", vent_state.exh_fan_pct);
        } else if (main) ui_label_set_text(main, tr("offline", "offline"));
    } else if (!strcmp(id, "local:family")) {
        if (title) ui_label_set_text(title, tr("Familie", "Family"));
        if (main)  ui_label_set_text(main, ha_state.loc_a[0] ? (const char *)ha_state.loc_a : "-");
        if (sub)   ui_label_set_text(sub,  (const char *)ha_state.loc_b);
        if (fam_tile_label_c()) ui_label_set_text(fam_tile_label_c(), ha_state.loc_c[0] ? (const char *)ha_state.loc_c : "");
    } else if (!strcmp(id, "local:clock")) {
        if (title) ui_label_set_text(title, tr("Klok", "Clock"));
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        char hm[16], dt[48];
        strftime(hm, sizeof hm, "%H:%M", &tm);
        i18n_date_short(dt, sizeof dt, &tm);
        if (main) ui_label_set_text(main, hm);
        if (sub)  ui_label_set_text(sub, dt);
    } else if (!strcmp(id, "local:weathernow")) {
        if (title) ui_label_set_text(title, tr("Weer nu", "Weather now"));
        if (weather_state.connected) {
            char desc[sizeof weather_state.current_desc];
            snprintf(desc, sizeof desc, "%s", weather_state.current_desc);
            hy_fold_text(desc);                       /* the UI fonts have no Latin-1 */
            if (main) ui_label_set_text_fmt(main, "%.1f°", (double)weather_display_temp());
            if (sub)  ui_label_set_text(sub, desc);
        } else {
            if (main) ui_label_set_text(main, "--");
            if (sub)  ui_label_set_text(sub, "");
        }
    } else if (!strcmp(id, "local:thermostat")) {
        if (title) ui_label_set_text(title, tr("Thermostaat", "Thermostat"));
        if (main) {
            if (toon_state.indoor_temp > 0) ui_label_set_text_fmt(main, "%.1f°", (double)toon_state.indoor_temp);
            else ui_label_set_text(main, "--");
        }
        if (sub) {
            if (toon_state.setpoint > 0)
                ui_label_set_text_fmt(sub, "%s %.1f°%s", tr("doel", "set"), (double)toon_state.setpoint,
                                      toon_state.burner_on ? tr(", verwarmt", ", heating") : "");
            else ui_label_set_text(sub, "");
        }
    } else if (!strcmp(id, "local:air")) {
        if (title) ui_label_set_text(title, tr("Lucht", "Air"));
        if (main)  ui_label_set_text_fmt(main, "%d ppm", toon_state.eco2);
        if (sub)   ui_label_set_text(sub, air_quality_label(toon_state.eco2, toon_state.tvoc));
    } else if (!strcmp(id, "local:waste")) {
        if (title) ui_label_set_text(title, tr("Afval", "Waste"));
        waste_pickup_t p1 = {0}, p2 = {0};
        int n = waste_state.connected ? waste_next_2_pickups(&p1, &p2) : 0;
        if (n >= 1) {
            char w1[32], w2[32];
            waste_when_text(p1.date, w1, sizeof w1);
            if (main) ui_label_set_text_fmt(main, "%s %s", w1, p1.labels);
            if (sub) {
                if (n >= 2) {
                    waste_when_text(p2.date, w2, sizeof w2);
                    ui_label_set_text_fmt(sub, "%s %s", w2, p2.labels);
                } else {
                    ui_label_set_text(sub, "");
                }
            }
        } else {
            if (main) ui_label_set_text(main, waste_state.connected ? tr("geen", "none") : "...");
            if (sub)  ui_label_set_text(sub, "");
        }
    } else if (!strcmp(id, "local:agenda")) {
        if (title) ui_label_set_text(title, tr("Agenda", "Calendar"));
        if (calendar_state.count > 0) {
            calendar_event_t * ev = &calendar_state.ev[0];
            if (main) ui_label_set_text(main, ev->summary);
            if (sub)  ui_label_set_text_fmt(sub, "%s %s", ev->date + 5, ev->time[0] ? ev->time : "");
        } else {
            if (main) ui_label_set_text(main, tr("Geen afspraken", "No events"));
            if (sub)  ui_label_set_text(sub, "");
        }
    }
}

/* The Verlichting tile's rows: what they control is resolved on every use
 * from settings.tile_light1..8 (tile_lights.c), chosen with a long press on
 * the tile (screen_tile_lights.c). A dimmable light gets a slider when the
 * row is wide enough (not on the Toon 1: its resistive panel drags badly);
 * else a long press on its row opens a dim popup. */
static void update_tile_lights(void);
static void tl_open_chooser(void) { ui_push_owned(screen_tile_lights_create()); }

static void on_tl_row_click(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= TL_SLOTS || tl_rows[i].slot < 0) return;
    tl_toggle(tl_rows[i].slot);
    update_tile_lights();
}

/* ---- dim popup (narrow rows, Toon 1) ---- */
static lv_obj_t * tl_pop = NULL, * tl_pop_slider = NULL, * tl_pop_val = NULL, * tl_pop_sw = NULL;
static int        tl_pop_slot = -1;
static uint32_t   tl_pop_hold_ms = 0;
static void tl_pop_close(void) {
    if (tl_pop) lv_obj_del(tl_pop);
    tl_pop = tl_pop_slider = tl_pop_val = tl_pop_sw = NULL;
    tl_pop_slot = -1;
}
static void tl_pop_close_async(void * u) { (void)u; tl_pop_close(); }
static void on_tl_pop_bg(lv_event_t * e) {
    if (lv_event_get_target(e) == lv_event_get_current_target(e)) lv_async_call(tl_pop_close_async, NULL);
}
static void on_tl_pop_close(lv_event_t * e) { (void)e; lv_async_call(tl_pop_close_async, NULL); }
static void tl_pop_refresh(void) {
    if (!tl_pop || tl_pop_slot < 0) return;
    tl_src_t s = tl_resolve(tl_pop_slot);
    char nm[80];
    int on = 0, known = tl_status(&s, nm, sizeof nm, &on);
    if (tl_pop_sw) {
        lv_obj_t * l = lv_obj_get_child(tl_pop_sw, 0);
        if (l) ui_label_set_text(l, !known ? "--" : on ? tr("AAN", "ON") : tr("UIT", "OFF"));
        ui_obj_set_style_bg_color(tl_pop_sw, lv_color_hex((known && on) ? 0x2e6e3a : 0x283848), 0);
    }
    int lv = tl_level(&s);
    if (tl_pop_slider && lv >= 0 && !lv_obj_has_state(tl_pop_slider, LV_STATE_PRESSED)
        && (!tl_pop_hold_ms || lv_tick_elaps(tl_pop_hold_ms) > 4000)) {
        int v = lv < 1 ? 1 : lv;
        if (lv_slider_get_value(tl_pop_slider) != v) lv_slider_set_value(tl_pop_slider, v, LV_ANIM_OFF);
    }
    if (tl_pop_val && tl_pop_slider) ui_label_set_text_fmt(tl_pop_val, "%d%%", (int)lv_slider_get_value(tl_pop_slider));
}
static void on_tl_pop_slider(lv_event_t * e) {
    tl_pop_hold_ms = lv_tick_get() | 1;
    if (tl_pop_val) ui_label_set_text_fmt(tl_pop_val, "%d%%", (int)lv_slider_get_value(tl_pop_slider));
    if (lv_event_get_code(e) == LV_EVENT_RELEASED && tl_pop_slot >= 0) {
        tl_set_level(tl_pop_slot, (int)lv_slider_get_value(tl_pop_slider));
        update_tile_lights();
    }
}
static void on_tl_pop_toggle(lv_event_t * e) {
    (void)e;
    if (tl_pop_slot < 0) return;
    tl_toggle(tl_pop_slot);
    update_tile_lights();
    tl_pop_refresh();
}
static void on_tl_pop_choose(lv_event_t * e) {
    (void)e;
    lv_async_call(tl_pop_close_async, NULL);
    tl_open_chooser();
}
static lv_obj_t * tl_pop_btn(lv_obj_t * parent, const char * txt, int w, int h, uint32_t col, lv_event_cb_t cb) {
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, 10, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(col), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(b);
    lv_obj_set_style_text_font(l, SF(20), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_label_set_text(l, txt);
    lv_obj_center(l);
    return b;
}
static void tl_pop_open(int slot) {
    tl_pop_close();
    tl_src_t s = tl_resolve(slot);
    if (tl_level(&s) < 0) return;
    int t1 = DISP_VER < 600;
    char nm[80];
    int on = 0;
    tl_status(&s, nm, sizeof nm, &on);
    tl_pop_slot = slot;
    tl_pop_hold_ms = 0;
    tl_pop = lv_obj_create(lv_scr_act());
    lv_obj_set_size(tl_pop, DISP_HOR, DISP_VER);
    lv_obj_set_pos(tl_pop, 0, 0);
    lv_obj_set_style_bg_color(tl_pop, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(tl_pop, LV_OPA_50, 0);
    lv_obj_set_style_border_width(tl_pop, 0, 0);
    lv_obj_set_style_radius(tl_pop, 0, 0);
    lv_obj_clear_flag(tl_pop, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(tl_pop, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(tl_pop, on_tl_pop_bg, LV_EVENT_CLICKED, NULL);

    int cw = t1 ? 600 : SX(640), ch = t1 ? 260 : SY(280);
    lv_obj_t * card = lv_obj_create(tl_pop);
    lv_obj_set_size(card, cw, ch);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(UI_TILE_LIGHTS), 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_pad_all(card, t1 ? 14 : SX(18), 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * title = lv_label_create(card);
    lv_obj_set_style_text_font(title, SF(24), 0);
    lv_obj_set_style_text_color(title, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_obj_set_width(title, cw - (t1 ? 140 : SX(150)));
    lv_label_set_text(title, nm);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 4);

    tl_pop_val = lv_label_create(card);
    lv_obj_set_style_text_font(tl_pop_val, SF(24), 0);
    lv_obj_set_style_text_color(tl_pop_val, lv_color_hex(UI_TILE_LIGHTS), 0);
    lv_label_set_text(tl_pop_val, "");
    lv_obj_align(tl_pop_val, LV_ALIGN_TOP_RIGHT, 0, 4);

    tl_pop_slider = lv_slider_create(card);
    lv_obj_set_size(tl_pop_slider, cw - (t1 ? 80 : SX(90)), t1 ? 22 : SY(24));
    lv_obj_align(tl_pop_slider, LV_ALIGN_CENTER, 0, t1 ? -6 : SY(-6));
    lv_slider_set_range(tl_pop_slider, 1, 100);
    lv_obj_set_style_bg_color(tl_pop_slider, lv_color_hex(0x283848), LV_PART_MAIN);
    lv_obj_set_style_bg_color(tl_pop_slider, lv_color_hex(UI_TILE_LIGHTS), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(tl_pop_slider, lv_color_hex(0xffffff), LV_PART_KNOB);
    lv_obj_set_style_pad_all(tl_pop_slider, t1 ? 8 : SY(9), LV_PART_KNOB);
    lv_obj_set_ext_click_area(tl_pop_slider, t1 ? 18 : SY(20));
    lv_obj_add_event_cb(tl_pop_slider, on_tl_pop_slider, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(tl_pop_slider, on_tl_pop_slider, LV_EVENT_RELEASED, NULL);
    int lv = tl_level(&s);
    lv_slider_set_value(tl_pop_slider, lv < 1 ? 1 : lv, LV_ANIM_OFF);

    int gap = t1 ? 10 : SX(12);
    int bh = t1 ? 50 : SY(54), bw = (cw - 2 * (t1 ? 14 : SX(18)) - 2 * gap) / 3;
    tl_pop_sw = tl_pop_btn(card, "", bw, bh, 0x283848, on_tl_pop_toggle);
    lv_obj_align(tl_pop_sw, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_t * ch_b = tl_pop_btn(card, tr("Lampen kiezen", "Choose lights"), bw, bh, THEME_BTN_BG, on_tl_pop_choose);
    lv_obj_align(ch_b, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_t * cl_b = tl_pop_btn(card, tr("Sluiten", "Close"), bw, bh, THEME_BTN_BG, on_tl_pop_close);
    lv_obj_align(cl_b, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    tl_pop_refresh();
}

/* Long press on the tile: the chooser. On a row of a dimmable light without
 * a slider: the dim popup. wait_release drops the release, so no CLICKED (no
 * toggle, no hub) follows. */
static void on_lights_tile_longpress(lv_event_t * e) {
    lv_indev_t * in = lv_indev_get_act();
    if (in) lv_indev_wait_release(in);
    intptr_t i = (intptr_t)lv_event_get_user_data(e);
    if (i >= 1 && i <= TL_SLOTS) {
        const tl_row_t * r = &tl_rows[i - 1];
        if (r->slot >= 0 && (!r->slider || lv_obj_has_flag(r->slider, LV_OBJ_FLAG_HIDDEN))) {
            tl_src_t s = tl_resolve(r->slot);
            if (tl_level(&s) >= 0) { tl_pop_open(r->slot); return; }
        }
    }
    tl_open_chooser();
}

static void on_tl_slider(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= TL_SLOTS) return;
    tl_row_t * r = &tl_rows[i];
    r->hold_ms = lv_tick_get() | 1;
    if (lv_event_get_code(e) == LV_EVENT_RELEASED && r->slot >= 0) {
        tl_set_level(r->slot, (int)lv_slider_get_value(r->slider));
        update_tile_lights();
    }
}

/* The forecast band: hourly (starting at the next slot, "now" is in the header),
 * continued with the daily forecast past the hourly horizon, or daily only. */
static void home_band_fill(void) {
    int show_hourly = settings.forecast_mode != FORECAST_DAILY
                      && weather_state.hour_count > 0;
    for (int i = 0; i < WEATHER_FORECAST_DAYS; i++) {
        if (!hb_blk[i]) continue;
        wxb_data_t d;
        memset(&d, 0, sizeof d);
        d.temp = d.temp2 = WXB_NO_TEMP;
        d.wind_bft = -1;
        const weather_day_t * dd = NULL;
        if (show_hourly) {
            int si = i + 1;
            if (si < weather_state.hour_count) {
                const weather_hour_t * h = &weather_state.hours[si];
                snprintf(d.label, sizeof d.label, "%s", h->label);
                d.temp = weather_hour_display_temp(h);
                snprintf(d.icon, sizeof d.icon, "%s", h->icon);
                snprintf(d.wind_dir, sizeof d.wind_dir, "%s", h->wind_dir);
                d.wind_bft = h->wind_bft;
            } else if (si - weather_state.hour_count < weather_state.day_count) {
                dd = &weather_state.days[si - weather_state.hour_count];
            }
        } else if (i < weather_state.day_count) {
            dd = &weather_state.days[i];
        }
        if (dd) {
            snprintf(d.label, sizeof d.label, "%s", dd->day);
            d.temp = dd->max_temp;
            d.temp2 = dd->min_temp;
            snprintf(d.icon, sizeof d.icon, "%s", dd->icon);
            snprintf(d.wind_dir, sizeof d.wind_dir, "%s", dd->wind_dir);
            d.wind_bft = dd->wind_bft;
        }
        wxb_set(hb_blk[i], &d);
    }
}

/* A preview of the weather band (LT_FORECAST) for the "Tegel toevoegen" window (tile_preview.c): the card at w x h px
 * with one weather block per day, filled like the home band. Leaves the home band's blocks alone. */
lv_obj_t * home_forecast_preview(lv_obj_t * parent, int w, int h) {
    lv_obj_t * box = lv_obj_create(parent);
    lv_obj_set_size(box, w, h);
    tile_paint(box, 0x2f8fff);
    lv_obj_set_style_radius(box, 12, 0);
    ui_obj_set_style_border_width(box, 0, 0);
    lv_obj_set_style_pad_all(box, 6, 0);
    ui_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    int pad = 6;
    int inner_w = w - 2 * pad; if (inner_w < WEATHER_FORECAST_DAYS * 16) inner_w = WEATHER_FORECAST_DAYS * 16;
    int inner_h = h - 2 * pad; if (inner_h < 36) inner_h = 36;
    int col_w = inner_w / WEATHER_FORECAST_DAYS;
    wxb_t * saved[WEATHER_FORECAST_DAYS];
    memcpy(saved, hb_blk, sizeof saved);
    for (int i = 0; i < WEATHER_FORECAST_DAYS; i++)
        hb_blk[i] = wxb_create(box, i * col_w + 2, 0, col_w - 4, inner_h, WXB_AUTO, WXB_LIGHT | WXB_BUBBLE | WXB_TWOTONE);
    home_band_fill();
    memcpy(hb_blk, saved, sizeof saved);
    return box;
}

/* The same for the rain tile (LT_RAINFALL): the card with the Buienradar graph (3 hours). */
lv_obj_t * home_rain_preview(lv_obj_t * parent, int w, int h) {
    lv_obj_t * card = lv_obj_create(parent);
    lv_obj_set_size(card, w, h);
    tile_paint(card, 0x2fb5d8);
    ui_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    ui_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    int rin = SX(6);
    rg_t * rg = rg_create(card, w - 2 * rin, h - 2 * rin, RG_HEADER);
    if (rg) {
        lv_obj_set_pos(rg_obj(rg), rin, rin);
        rg_set_bg(rg, THEME_CARD_BG);
        buienradar_rain_snapshot_t snap;
        buienradar_rain_get_snapshot(&snap);
        rg_set_snapshot(rg, &snap, RG_SPAN_3H);
    }
    return card;
}

/* Binnenklimaat tile: "--" for any value the sensor hasn't reported (0). */


static void update_tile_lights(void) {
    if (!tile_lights_lbl_default || !tl_rows[0].btn) return;
    int t1 = DISP_VER < 600;
    int cap = tl_rows_fit * tl_max_cols;
    if (cap > TL_SLOTS) cap = TL_SLOTS;

    /* The filled places the tile can show, in order; empty ones leave no gap. */
    tl_src_t src[TL_SLOTS];
    int slot[TL_SLOTS], lvl[TL_SLOTS], n = 0;
    for (int k = 0; k < cap; k++) {
        tl_src_t s = tl_resolve(k);
        if (s.kind == TL_NONE) continue;
        src[n] = s; slot[n] = k; lvl[n] = tl_level(&s); n++;
    }
    for (int i = n; i < TL_SLOTS; i++) {
        tl_rows[i].slot = -1;
        ui_obj_add_flag(tl_rows[i].btn, LV_OBJ_FLAG_HIDDEN);
    }
    if (!n) {
        ui_obj_clear_flag(tile_lights_lbl_default, LV_OBJ_FLAG_HIDDEN);
        tl_geo_sig = 0;
        tl_pop_refresh();
        return;
    }
    ui_obj_add_flag(tile_lights_lbl_default, LV_OBJ_FLAG_HIDDEN);

    /* Two columns only when one column can't hold them all. */
    int cols = (n > tl_rows_fit && tl_max_cols > 1) ? 2 : 1;
    int per = (n + cols - 1) / cols;
    int gap = t1 ? 6 : SX(8);
    int colw = (tl_cw - (cols - 1) * gap) / cols;
    int rh = t1 ? 32 : SY(38), pitch = t1 ? 36 : SY(44), y0 = t1 ? 40 : SY(40);
    int sw_w = SX(56);
    /* A slider takes 30% of the row; only when the name keeps ~120 px. */
    int slider_room = !t1 && colw - sw_w - colw * 30 / 100 - SX(30) >= SX(120);

    /* Geometry only when it changes: set_size/set_pos on every refresh tick would
     * re-layout the tile for nothing. */
    unsigned sig = 2166136261u ^ (unsigned)(n * 16 + cols);
    for (int i = 0; i < n; i++) sig = (sig ^ (unsigned)(slot[i] * 2 + (slider_room && lvl[i] >= 0))) * 16777619u;
    sig ^= (unsigned)tl_cw * 7919u;
    if (sig != tl_geo_sig) {
        tl_geo_sig = sig;
        for (int i = 0; i < n; i++) {
            tl_row_t * r = &tl_rows[i];
            int has_slider = slider_room && lvl[i] >= 0;
            int w = n == 1 ? tl_cw : colw;
            if (n == 1) {
                lv_obj_set_size(r->btn, w, t1 ? 38 : SY(46));
                lv_obj_align(r->btn, LV_ALIGN_CENTER, 0, SY(12));
            } else {
                lv_obj_set_size(r->btn, w, rh);
                lv_obj_align(r->btn, LV_ALIGN_TOP_LEFT, (i / per) * (colw + gap), y0 + (i % per) * pitch);
            }
            /* A tap between two rows went to neither: each row reaches half way into the gap around it
             * (the smaller of the row and the column gap, so never into its neighbour). */
            int half = ((pitch - rh) < gap ? (pitch - rh) : gap) / 2;
            lv_obj_set_ext_click_area(r->btn, n == 1 ? SY(8) : half);
            int slw = has_slider ? w * 30 / 100 : 0;
            lv_obj_set_width(r->name, w - sw_w - slw - (has_slider ? SX(30) : SX(16)));
            if (has_slider) {
                lv_obj_set_size(r->slider, slw, SY(10));
                lv_obj_align(r->slider, LV_ALIGN_RIGHT_MID, -(sw_w + SX(14)), 0);
                lv_obj_clear_flag(r->slider, LV_OBJ_FLAG_HIDDEN);
            } else lv_obj_add_flag(r->slider, LV_OBJ_FLAG_HIDDEN);
        }
    }

    for (int i = 0; i < n; i++) {
        tl_row_t * r = &tl_rows[i];
        r->slot = slot[i];
        ui_obj_clear_flag(r->btn, LV_OBJ_FLAG_HIDDEN);
        char name[80];
        int on = 0;
        int known = tl_status(&src[i], name, sizeof name, &on);
        int has_slider = !lv_obj_has_flag(r->slider, LV_OBJ_FLAG_HIDDEN);
        ui_label_set_text_cached(r->name, name, r->name_txt, sizeof r->name_txt);
        if (tl_is_run(&src[i])) {                  /* a flow / scene / script: a Start button, no state */
            ui_label_set_text(r->st, known ? tr("START", "RUN") : "--");
            ui_obj_set_style_bg_color(r->sw, lv_color_hex(known ? 0x2e5e8a : (settings.home_light_mode ? 0xd0d8e2 : 0x283848)), 0);
            ui_obj_set_style_text_color(r->st, lv_color_hex(known ? 0xffffff : (settings.home_light_mode ? 0x485868 : 0x88aabb)), 0);
            continue;
        }
        if (!known)                                ui_label_set_text(r->st, "--");
        else if (on && lvl[i] >= 0 && !has_slider) ui_label_set_text_fmt(r->st, "%d%%", lvl[i] < 1 ? 1 : lvl[i]);
        else                                       ui_label_set_text(r->st, on ? tr("AAN", "ON") : tr("UIT", "OFF"));
        ui_obj_set_style_bg_color(r->sw, lv_color_hex((known && on) ? 0x2e6e3a : (settings.home_light_mode ? 0xd0d8e2 : 0x283848)), 0);
        ui_obj_set_style_text_color(r->st, lv_color_hex((known && on) ? 0xffffff : (settings.home_light_mode ? 0x485868 : 0x88aabb)), 0);
        if (has_slider) {
            ui_obj_set_style_bg_color(r->slider, lv_color_hex((known && on) ? UI_TILE_LIGHTS : 0x667080), LV_PART_INDICATOR);
            /* the user's drag wins until the source has had time to report it */
            if (!lv_obj_has_state(r->slider, LV_STATE_PRESSED) && (!r->hold_ms || lv_tick_elaps(r->hold_ms) > 4000)) {
                int v = lvl[i] < 1 ? 1 : lvl[i];
                if (lv_slider_get_value(r->slider) != v) lv_slider_set_value(r->slider, v, LV_ANIM_OFF);
            }
        }
    }
    tl_pop_refresh();
}

/* A short value (a temperature) as big as the tile allows, like the app values (render_meta_labels):
 * 48 px in a tall tile, smaller in a low one, and smaller again until it fits the width. */
static void set_value_fit(lv_obj_t * mn, const char * txt) {
    lv_obj_t * pt = lv_obj_get_parent(mn);
    lv_coord_t th = pt ? lv_obj_get_height(pt) : 0;
    lv_coord_t avail_w = pt ? lv_obj_get_content_width(pt) - 8 : 0;
    if (avail_w <= 0) avail_w = SX(200);
    int start_px = (th >= 150) ? 48 : (th >= 125 ? 36 : (th >= 110 ? 28 : 22));
    static const int VSTEPS[] = { 48, 36, 28, 22, 18, 14 };
    const lv_font_t * vf = SF(14);
    for (unsigned i = 0; i < sizeof VSTEPS / sizeof VSTEPS[0]; i++) {
        if (VSTEPS[i] > start_px) continue;
        lv_point_t sz;
        lv_txt_get_size(&sz, txt, SF(VSTEPS[i]), 0, 0, LV_COORD_MAX, 0);
        if (sz.x <= avail_w) { vf = SF(VSTEPS[i]); break; }
    }
    lv_obj_set_width(mn, LV_SIZE_CONTENT);
    lv_label_set_long_mode(mn, LV_LABEL_LONG_CLIP);
    ui_obj_set_style_text_font(mn, vf, 0);
    ui_label_set_text(mn, txt);
}

/* An assignable slot (page 2, or an Integratie tile on the home page):
 * the bound local content or integration, or a "tap to assign" placeholder. */
static void render_assignable_slot(int slot, lv_obj_t * t, lv_obj_t * mn, lv_obj_t * sb) {
    const char * b = tile_slots_binding(slot);
    lv_obj_t * tile = mn ? lv_obj_get_parent(mn) : NULL;
    if (tile && !(b && !strcmp(b, "local:ext"))) {                /* no device (any more): no colour */
        ui_obj_set_style_border_width(tile, 0, 0);
        ui_label_pill(mn, 0, lv_color_black(), 0, 0);
    }
    if (b && !strcmp(b, "local:wifiqr")) { wq_slot_render(t, mn, sb); return; }   /* WiFi QR code */
    wq_slot_clear(mn);                                                           /* bound to something else now */
    tile_ext_t x;
    if (b && !strcmp(b, "local:ext") && tile_ext_get(slot, &x)) {   /* an HA entity / Domoticz device */
        unsigned int scol = 0;
        int coloured = tile_ext_state_rgb(slot, &x, &scol);       /* red / green by on / off */
        if (tile) {                                               /* the coloured edge */
            ui_obj_set_style_border_width(tile, coloured ? 3 : 0, 0);
            if (coloured) ui_obj_set_style_border_color(tile, lv_color_hex(scol), 0);
        }
        if (t) ui_label_set_text(t, x.name[0] ? x.name : x.id);
        if (mn) {
            lv_obj_t * pt = lv_obj_get_parent(mn);
            lv_coord_t th = pt ? lv_obj_get_height(pt) : 0;
            const lv_font_t * vf = (th >= 230) ? SF(48) : (th >= 130 ? SF(28) : SF(22));
            ui_obj_set_style_text_font(mn, vf, 0);
            /* coloured: the value in a pill of that colour, dark text on it */
            ui_label_pill(mn, coloured, lv_color_hex(scol), th >= 130 ? SX(18) : SX(10), th >= 230 ? SY(4) : SY(2));
            ui_obj_set_style_text_color(mn, lv_color_hex(coloured ? 0x0e1622 : x.switchable && x.on ? 0xffcc44 : THEME_TEXT_HI), 0);
            /* A pill is taller than the text: in a tile that is not tall, lifting it 8 px (as the plain value)
             * pushed it into the title. It sits in the middle of the room between the title and the age line. */
            int dy = th >= 130 ? -8 : 0;
            if (coloured && th < 230 && t && sb)
                dy = (lv_obj_get_height(t) - lv_obj_get_height(sb)) / 2;
            if (th >= 110) ui_obj_align(mn, LV_ALIGN_CENTER, 0, dy);
            else ui_obj_align(mn, LV_ALIGN_RIGHT_MID, -4, 0);
            ui_label_set_text(mn, x.have ? x.value : (x.error ? tr("geen antwoord", "no answer") : "..."));
        }
        if (sb) {
            char age[40];
            tile_ext_age(x.have ? x.changed : 0, age, sizeof age);
            ui_label_set_text(sb, age);
        }
        fit_slot_ends(t, sb);
        return;
    }
    if (b && !strcmp(b, "local:agenda")) {
        if (t) ui_label_set_text(t, tr("Agenda", "Calendar"));
        if (calendar_state.count > 0) {
            calendar_event_t * ev = &calendar_state.ev[0];
            if (mn) ui_label_set_text(mn, ev->summary);
            if (sb)  ui_label_set_text_fmt(sb, "%s %s", ev->date + 5, ev->time[0] ? ev->time : "");
        } else {
            if (mn) ui_label_set_text(mn, tr("Geen afspraken", "No events"));
            if (sb)  ui_label_set_text(sb, "");
        }
        fit_slot_ends(t, sb);
        return;
    }
    if (b && !strcmp(b, "local:waste")) {
        if (t) ui_label_set_text(t, tr("Afval", "Waste"));
        waste_pickup_t p1 = {0}, p2 = {0};
        int n = waste_state.connected ? waste_next_2_pickups(&p1, &p2) : 0;
        if (n >= 1) {
            char w1[32], w2[32];
            waste_when_text(p1.date, w1, sizeof w1);
            if (mn) ui_label_set_text_fmt(mn, "%s %s", w1, p1.labels);
            if (sb) {
                if (n >= 2) {
                    waste_when_text(p2.date, w2, sizeof w2);
                    ui_label_set_text_fmt(sb, "%s %s", w2, p2.labels);
                } else {
                    ui_label_set_text(sb, "");
                }
            }
        } else {
            if (mn) ui_label_set_text(mn, waste_state.connected ? tr("geen", "none") : "...");
            if (sb)  ui_label_set_text(sb, "");
        }
        fit_slot_ends(t, sb);
        return;
    }
    if (b && (!strcmp(b, "local:templogger") || !strcmp(b, "temperaturelogger"))) {
        if (t) ui_label_set_text(t, tr("Temperatuur", "Temperature"));
        float r = 0, sp = 0, out = 0;
        templogger_get_latest(&r, &sp, &out);
        if (mn) {
            char v[24];
            if (r > 0.0f) snprintf(v, sizeof v, "%.1f °C", r);
            else snprintf(v, sizeof v, "--.- °C");
            set_value_fit(mn, v);                /* as big as the other tiles' values (was the label's small font) */
        }
        if (sb) {
            if (out > -50.0f && sp > 0.0f)
                ui_label_set_text_fmt(sb, tr("buiten %.1f° | doel %.1f°", "out %.1f° | set %.1f°"), out, sp);
            else if (out > -50.0f)
                ui_label_set_text_fmt(sb, tr("buiten %.1f°", "out %.1f°"), out);
            else
                ui_label_set_text(sb, "");
        }
        fit_slot_ends(t, sb);
        return;
    }
    if (b && strncmp(b, "local:", 6) == 0) {
        render_local_into(b, t, mn, sb);
        fit_slot_ends(t, sb);
        return;
    }
    const integration_meta_t * m = tile_slots_meta_for(slot);
    if (m) {
        if (t) ui_label_set_text(t, tile_slots_integration_title(m));
        render_tile_slot(slot, mn, sb);
        fit_slot_ends(t, sb);
    } else {
        if (t) ui_label_set_text(t, "");
        if (mn) {
            ui_obj_set_style_text_font(mn, SF(14), 0);
            ui_obj_set_style_text_color(mn, lv_color_hex(THEME_TEXT_DIM), 0);
            ui_label_set_text(mn, tr(LV_SYMBOL_PLUS "  Tik om te koppelen", LV_SYMBOL_PLUS "  Tap to assign"));
            ui_obj_align(mn, LV_ALIGN_CENTER, 0, 0);
        }
        if (sb)   ui_label_set_text(sb, "");
    }
}

static void on_home_screen_change(lv_event_t * e) { (void)e; nw_ticker_anim_sync(scr_root); }

/* The home screen deleted by someone else than screen_home_destroy() (which clears scr_root
 * first), e.g. the simulator's rain-test: stop the refresh, or it could run on a new screen that
 * got the freed screen's address and touch the gone tiles (a crash on x86 in CI). */
static void on_home_root_deleted(lv_event_t * e) {
    if (lv_event_get_target(e) != scr_root) return;
    if (refresh_timer) { lv_timer_del(refresh_timer); refresh_timer = NULL; }
    scr_root = NULL;
}

/* The texts, colours and icons of the thermostat tile (thermo_tile_build) from the state of now. */
static void thermo_tile_refresh(void) {
    /* also the "--.-°C" placeholder: th_temp_dy (font grown or digits moved
     * up in a low tile) applies to it too, else it sits on the preset row */
    {
        const int have_t = toon_state.indoor_temp > 0;
        if (have_t)
            ui_label_set_text_fmt(lbl_t_temp, "%.1f", toon_state.indoor_temp);
        /* Uiterlijk > Kleur temperatuur (lazy: only when it changed) */
        ui_obj_set_style_text_color(lbl_t_temp, lv_color_hex(theme_pick(settings.temp_color, THEME_TEXT_HI)), 0);
        if (lbl_t_temp_unit) ui_obj_set_style_text_color(lbl_t_temp_unit, lv_color_hex(theme_pick(settings.temp_color, THEME_TEXT_HI)), 0);
        int temp_y = (th_is_compact ? 2 : (DISP_VER < 600 ? 6 : 14)) + th_temp_dy;
        const lv_font_t * tfont = lv_obj_get_style_text_font(lbl_t_temp, LV_PART_MAIN);
        lv_coord_t temp_dx = th_dot_center_dx(lv_label_get_text(lbl_t_temp), tfont);
        if (th_tiny_tile) {
            /* 2x2: digits and degree sign together in the middle of the space above the preset row */
            lv_point_t us;
            lv_txt_get_size(&us, "°", th_unit_font(tfont), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            temp_dx = -(us.x + 4) / 2;
            temp_y = (th_tiny_area - th_digit_h(tfont)) / 2 - th_digit_top(tfont) - 2;   /* a little up */
        }
        ui_obj_align(lbl_t_temp, LV_ALIGN_TOP_MID, temp_dx, temp_y);
        /* the unit hangs small at the top right of the number, outside the
         * centring, so the '.' stays in the middle */
        if (lbl_t_temp_unit) {
            if (have_t) {
                const lv_font_t * uf = th_unit_font(tfont);
                ui_obj_set_style_text_font(lbl_t_temp_unit, uf, 0);
                ui_obj_clear_flag(lbl_t_temp_unit, LV_OBJ_FLAG_HIDDEN);
                lv_obj_update_layout(lbl_t_temp);
                lv_obj_update_layout(lbl_t_temp_unit);
                int dy = dim_unit_dy(tfont, uf), top = lbl_t_temp->coords.y1 - lv_obj_get_parent(lbl_t_temp)->coords.y1 + dy;
                if (top < 0) dy -= top;   /* low tile: the box of the "°" stays inside the tile */
                lv_obj_align_to(lbl_t_temp_unit, lbl_t_temp, LV_ALIGN_OUT_RIGHT_TOP, 4, dy);
            } else {
                ui_obj_add_flag(lbl_t_temp_unit, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }
    /* Setpoint visible at all times; the "to" prefix only when the CH
     * burner is actively heating toward it (idle just shows the target
     * temperature, no arrow). */
    if (toon_state.setpoint > 0) {
        /* Pre-heating: the target is the NEXT block's setpoint (as qt-gui's
         * "To 20.0° in 1h30"); the countdown is left out here because the
         * label sits between the -/+ buttons. */
        if (th_tiny_tile)
            ui_label_set_text_fmt(lbl_t_setpoint, "%.1f°", toon_state.setpoint);
        else if (boxtalk_preheat_shown())
            ui_label_set_text_fmt(lbl_t_setpoint, tr("naar %.1f°", "to %.1f°"), boxtalk_preheat_target());
        else if (toon_state.burner_on)
            ui_label_set_text_fmt(lbl_t_setpoint, tr("naar %.1f°", "to %.1f°"), toon_state.setpoint);
        else
            ui_label_set_text_fmt(lbl_t_setpoint, "%.1f°", toon_state.setpoint);
    } else {
        ui_label_set_text(lbl_t_setpoint, "");
    }
    /* a tile too narrow for the text between - and + (2x2): only the buttons */
    if (th_sp_room > 0) {
        char buf[32];
        snprintf(buf, sizeof buf, "%s", lv_label_get_text(lbl_t_setpoint));
        lv_point_t sz;
        lv_txt_get_size(&sz, buf, lv_obj_get_style_text_font(lbl_t_setpoint, LV_PART_MAIN), 0, 0,
                        LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        char * num = strrchr(buf, ' ');
        if (sz.x > th_sp_room && num) {             /* "naar 20.5°" does not fit: only the number */
            memmove(buf, num + 1, strlen(num + 1) + 1);
            ui_label_set_text(lbl_t_setpoint, buf);
            lv_txt_get_size(&sz, buf, lv_obj_get_style_text_font(lbl_t_setpoint, LV_PART_MAIN), 0, 0,
                            LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        }
        if (sz.x > th_sp_room) ui_label_set_text(lbl_t_setpoint, "");
    }
    /* plain "20.5°C": its '.' in the middle too (a "naar ..." text stays centred) */
    {
        const char * st = lv_label_get_text(lbl_t_setpoint);
        lv_coord_t dx = (st && st[0] >= '0' && st[0] <= '9')
            ? th_dot_center_dx(st, lv_obj_get_style_text_font(lbl_t_setpoint, LV_PART_MAIN)) : 0;
        ui_obj_align(lbl_t_setpoint, LV_ALIGN_CENTER, dx + th_sp_dx, 0);
    }

    /* Mirror the stock UI's setActiveProgramState() (Toon mobile.js, the HCB web
     * app — the authoritative reference). Two INDEPENDENT things:
     *   1. the active preset (activeState 0..3) is highlighted ALWAYS — even in
     *      Manual (stock adds 'ui-btn-sel' to activeState regardless of mode);
     *   2. the Manual/Program toggle reflects programState only: "program" for
     *      BASE/TEMPOVERRIDE/PROGOVERRIDE/LOCKEDBASE (1/2/3/8), "manual" for
     *      MANUAL/HOLIDAY (0/4/5). */
    int ps = toon_state.program_state;
    int temp_origin = boxtalk_temp_override_origin();
    int on_program = (ps == 1 || ps == 2 || ps == 3 || ps == 8) || (temp_origin >= 0);

    if (tile_btn_mode_manual) {
        ui_obj_set_style_border_width(tile_btn_mode_manual, on_program ? 0 : 2, 0);
        ui_obj_set_style_bg_color(tile_btn_mode_manual, lv_color_hex(on_program ? idle_btn_bg(TH_ACCENT) : 0x6a5424), 0);
        lv_obj_t * ml = lv_obj_get_child(tile_btn_mode_manual, 0);
        if (ml) ui_obj_set_style_text_color(ml, lv_color_hex(on_program ? THEME_TEXT_DIM : 0xffffff), 0);
    }
    if (tile_btn_mode_program) {
        ui_obj_set_style_border_width(tile_btn_mode_program, on_program ? 2 : 0, 0);
        ui_obj_set_style_bg_color(tile_btn_mode_program, lv_color_hex(on_program ? 0x2f6b6b : idle_btn_bg(TH_ACCENT)), 0);
        if (lbl_t_program) {
            ui_label_set_text(lbl_t_program, tr("Programma", "Program"));
            ui_obj_set_style_text_color(lbl_t_program, lv_color_hex(on_program ? 0xffffff : THEME_TEXT_DIM), 0);
        }
    }

    /* Preset row: selected preset in full colour with white border when in program mode,
     * or highlighted border only (without inner background color) when in manual mode.
     * Unselected presets in dark background. All 4 buttons remain visible (CR3). */
    {
        static const uint32_t preset_cols[4] = {0xcc7733, 0x3377cc, 0x553388, 0x557788};
        int temp_origin = boxtalk_temp_override_origin();
        int hi;
        if (toon_state.active_state >= 0 && toon_state.active_state <= 3) {
            hi = toon_state.active_state;
        } else if (temp_origin >= 0 && temp_origin <= 3) {
            hi = temp_origin;
        } else {
            hi = -1;
        }
        uint32_t border_col = settings.home_light_mode ? 0x1e2838 : 0xffffff;
        for (int i = 0; i < 4; i++) {
            if (!tile_btn_preset[i]) continue;
            ui_obj_clear_flag(tile_btn_preset[i], LV_OBJ_FLAG_HIDDEN);
            int is_active = (i == hi);
            if (is_active) {
                ui_obj_set_style_border_width(tile_btn_preset[i], 2, 0);
                ui_obj_set_style_border_color(tile_btn_preset[i], lv_color_hex(border_col), 0);
                if (on_program) {
                    /* Program mode: solid preset background */
                    ui_obj_set_style_bg_color(tile_btn_preset[i], lv_color_hex(preset_cols[i]), 0);
                } else {
                    /* Manual mode: highlighted border ONLY, no inner background color */
                    ui_obj_set_style_bg_color(tile_btn_preset[i],
                                              lv_color_hex(idle_btn_bg(TH_ACCENT)), 0);
                }
                lv_obj_t * bl = lv_obj_get_child(tile_btn_preset[i], 0);
                if (bl) {
                    ui_obj_set_style_text_color(bl, lv_color_hex(settings.home_light_mode ? 0x223344 : 0xffffff), 0);
                }
            } else {
                /* Inactive button */
                ui_obj_set_style_border_width(tile_btn_preset[i], 0, 0);
                ui_obj_set_style_bg_color(tile_btn_preset[i],
                                          lv_color_hex(idle_btn_bg(TH_ACCENT)), 0);
                lv_obj_t * bl = lv_obj_get_child(tile_btn_preset[i], 0);
                if (bl) {
                    ui_obj_set_style_text_color(bl, lv_color_hex(settings.home_light_mode ? 0x223344 : THEME_TEXT_DIM), 0);
                }
            }
            ui_obj_set_style_opa(tile_btn_preset[i], LV_OPA_COVER, 0);
        }
    }

    if (lbl_t_burner) ui_label_set_text(lbl_t_burner, "");
    th_status_update();
}

static void refresh_cb(lv_timer_t * t) {
    (void)t;
    nw_ticker_anim_sync(scr_root);
    if (!scr_root || lv_scr_act() != scr_root) return;
    tile_slots_rot_frame();             /* the turns of rotating tiles follow this refresh */

    static int zw_poll_ticks = 0;
    if (++zw_poll_ticks >= 4) {
        zw_poll_ticks = 0;
        zwave_poll();
    }

    update_tile_lights();
    sp_tile_update();
    pn_tile_update();
    cl_tile_update();
    wxn_tile_update();
    eflow_tile_update();
    tf_tile_update();
    td_tile_update();
    update_rain_tile_ui();

    /* Only manage page-0 tile visibility while page 0 is showing — otherwise
     * this would clear the HIDDEN flag on the page-0 tiles every tick and let
     * them (e.g. the Family/Life360 tile) bleed through behind the page-2
     * swipe slots. */
    if (home_tile_page == 0) apply_offline_tile_visibility();

    /* Custom-layout info tiles — fill from cached state (no I/O). */
    nw_sum_update();   /* news summary tile (tile_news.c) */
    agenda_tile_refresh();

    so_tile_update();

    /* Marketplace tile overrides — if a slot is bound, render the
     * integration's data into the matching tile's labels and remember
     * to skip the built-in refresh path further down. The vent tile's
     * buttons/fan stay visible (no separate hide pass) — accepted UX
     * trade-off for keeping refresh logic local. */
    int slot_active[TILE_SLOT_COUNT] = {0};
    slot_active[TILE_SLOT_ENERGY] = slot_render_or_agenda(TILE_SLOT_ENERGY, 0,
                                                    lbl_energy_w, lbl_energy_gas);
    slot_active[TILE_SLOT_FAMILY] = slot_render_or_agenda(TILE_SLOT_FAMILY, 1,
                                                    lbl_life360_a, lbl_life360_b);
    slot_active[TILE_SLOT_VENT]   = slot_render_or_agenda(TILE_SLOT_VENT, 2,
                                                    lbl_boiler_state, lbl_boiler_pressure);
    slot_active[TILE_SLOT_WATER]  = slot_render_or_agenda(TILE_SLOT_WATER, 3,
                                                    lbl_inbox_main, lbl_inbox_sub);

    /* Page-1 (swipe) slots — render the bound integration, or a placeholder.
     * Slot 0 is reserved for the efanlamp tile when a host is configured. */
    for (int i = 0; i < g_p1_count; i++) {
        if (i == 0 && settings.efanlamp_host[0]) {
            /* efanlamp tile: show fan speed + light state */
            if (p1_title[i]) ui_label_set_text(p1_title[i], tr("Ventilator", "Fan Lamp"));
            if (p1_main[i]) {
                if (!efanlamp.connected)
                    ui_label_set_text(p1_main[i], "...");
                else if (efanlamp.fan_on)
                    ui_label_set_text_fmt(p1_main[i], "L%d", efanlamp.fan_speed);
                else
                    ui_label_set_text(p1_main[i], tr("Uit", "Off"));
            }
            if (p1_sub[i]) {
                if (efanlamp.connected && efanlamp.light_on)
                    ui_label_set_text_fmt(p1_sub[i], tr("lamp %d%%", "lamp %d%%"), efanlamp.light_brightness);
                else if (efanlamp.connected)
                    ui_label_set_text(p1_sub[i], tr("lamp uit", "lamp off"));
                else
                    ui_label_set_text(p1_sub[i], "");
            }
            continue;
        }
        render_assignable_slot(TILE_SLOT_P1_0 + i, p1_title[i], p1_main[i], p1_sub[i]);
    }

    /* Integratie tiles on the home page (custom layout) */
    for (int i = 0; i < g_hs_count; i++)
        render_assignable_slot(TILE_SLOT_HOME_0 + i, hs_title[i], hs_main[i], hs_sub[i]);
    wq_tile_update();   /* WiFi QR tile: the network may have changed */
    /* Page 3 (custom layout) */
    for (int i = 0; i < g_p3_count; i++)
        render_assignable_slot(TILE_SLOT_P3_0 + i, p3_title[i], p3_main[i], p3_sub[i]);

    nw_ticker_update(home_tile_page);   /* ticker text + visibility (tile_news.c) */
    nw_modal_update();                  /* the open news reader (tile_news.c) */
    rot_dots_update();                  /* the dots of the tiles that rotate */

    /* Update-available banner — toggled live so the user sees it within
     * a refresh tick of the background checker finding a new release. */
    if (update_banner && update_banner_lbl) {
        char ver[UPDATE_VERSION_MAX];
        int relevant = update_modal_offered(ver, sizeof ver), big = settings.update_banner;
        int n = app_updates_banner_wanted() ? app_updates_get(NULL, 0) : 0;
        if (!relevant) update_modal_set_minimized(false);

        /* Auto-warn on newly detected release by popping up the FT update modal once */
        static char s_warned_version[UPDATE_VERSION_MAX] = "";
        if (relevant && strcmp(s_warned_version, ver) != 0) {
            snprintf(s_warned_version, sizeof s_warned_version, "%s", ver);
            if (big) update_modal_open(scr_root);
        }

        /* Banner when relevant + not minimized; the small icon when minimized.
         * With no FreeToon update to show, the same banner announces
         * marketplace app updates (tap = Marketplace, hides it until the set
         * of updates changes). With update_banner off there is only the
         * number on the gear, for both. */
        s_banner_is_apps = 0;
        if (big && relevant && !update_modal_is_minimized()) {
            ui_label_set_text_fmt(update_banner_lbl,
                                  tr("%s beschikbaar  -  tik voor details",
                                     "%s available  -  tap for details"),
                                  ver);
            ui_obj_clear_flag(update_banner, LV_OBJ_FLAG_HIDDEN);
        } else if (big && !relevant && n > 0) {
            s_banner_is_apps = 1;
            if (n == 1)
                ui_label_set_text(update_banner_lbl, tr("1 app-update  -  tik voor Marktplaats",
                                                        "1 app update  -  tap for Marketplace"));
            else
                ui_label_set_text_fmt(update_banner_lbl, tr("%d app-updates  -  tik voor Marktplaats",
                                                            "%d app updates  -  tap for Marketplace"), n);
            ui_obj_clear_flag(update_banner, LV_OBJ_FLAG_HIDDEN);
        } else {
            ui_obj_add_flag(update_banner, LV_OBJ_FLAG_HIDDEN);
        }
        if (update_env_btn) {
            if (big && relevant && update_modal_is_minimized()) ui_obj_clear_flag(update_env_btn, LV_OBJ_FLAG_HIDDEN);
            else                                                ui_obj_add_flag(update_env_btn, LV_OBJ_FLAG_HIDDEN);
        }
        ui_count_badge_set(gear_badge, big ? 0 : relevant + n);
    }

    /* Inbox envelope — show it whenever happ_usermsg has messages; the red
     * badge carries the unread count. The inbox model is fed live by the
     * BoxTalk notifications subscription (msg_eneco_dataset). */
    if (envelope_btn) {
        if (inbox_count > 0) ui_obj_clear_flag(envelope_btn, LV_OBJ_FLAG_HIDDEN);
        else                 ui_obj_add_flag(envelope_btn, LV_OBJ_FLAG_HIDDEN);
        ui_count_badge_set(envelope_badge, inbox_count > 0 ? inbox_unread : 0);
    }

    /* Update/About modal tick */
    update_modal_tick();

    /* Expire any pending +/- temporary override once the schedule advances. */
    boxtalk_tick();

    ck_tile_update();   /* clock tile time + date (tile_clock.c) */

    thermo_tile_refresh();

    if (lbl_t_pressure) {
        if (toon_state.water_pressure > 0.1f)
            ui_label_set_text_fmt(lbl_t_pressure, "%.1f bar",
                                  toon_state.water_pressure);
        else
            ui_label_set_text(lbl_t_pressure, "-- bar");
    }
    /* Low-pressure banner. Thresholds: <0.6 = critical (red), <0.8 =
       warning (amber). >=0.8 or unknown (0) → hidden. */
    if (pressure_banner && pressure_banner_lbl) {
        float p = toon_state.water_pressure;
        if (p > 0.1f && p < 0.6f) {
            ui_obj_set_style_bg_color(pressure_banner,
                                      lv_color_hex(0xff3344), 0);
            ui_obj_set_style_bg_opa(pressure_banner, LV_OPA_COVER, 0);
            ui_label_set_text_fmt(pressure_banner_lbl,
                                  tr("CV-waterdruk KRITIEK: %.1f bar",
                                     "CH water pressure CRITICAL: %.1f bar"), p);
            ui_obj_clear_flag(pressure_banner, LV_OBJ_FLAG_HIDDEN);
        } else if (p > 0.1f && p < 0.8f) {
            ui_obj_set_style_bg_color(pressure_banner,
                                      lv_color_hex(0xffcc44), 0);
            ui_obj_set_style_bg_opa(pressure_banner, LV_OPA_COVER, 0);
            ui_label_set_text_fmt(pressure_banner_lbl,
                                  tr("CV-waterdruk laag: %.1f bar",
                                     "CH water pressure low: %.1f bar"), p);
            ui_obj_clear_flag(pressure_banner, LV_OBJ_FLAG_HIDDEN);
        } else {
            ui_obj_add_flag(pressure_banner, LV_OBJ_FLAG_HIDDEN);
        }
    }
    rt_hvac_banner_sync(rt_hvac_banner);
    if (lbl_t_humidity && toon_state.humidity > 0)
        ui_label_set_text_fmt(lbl_t_humidity, tr("RV %.0f%%", "RH %.0f%%"),
                              toon_state.humidity);
    if (lbl_t_ppm && toon_state.eco2)
        ui_label_set_text_fmt(lbl_t_ppm, "%d ppm", toon_state.eco2);
    if (lbl_t_tvoc && toon_state.tvoc)
        ui_label_set_text_fmt(lbl_t_tvoc, tr("TVOC %d", "TVOC %d"), toon_state.tvoc);
    if (lbl_t_aq) {
        const char * aql = air_quality_label(toon_state.eco2, toon_state.tvoc);
        if (*aql) {
            ui_label_set_text_fmt(lbl_t_aq, tr("Lucht: %s", "Air: %s"), aql);
            ui_obj_set_style_text_color(lbl_t_aq,
                lv_color_hex(air_quality_color(toon_state.eco2, toon_state.tvoc)),
                0);
        } else {
            ui_label_set_text(lbl_t_aq, "");
        }
    }

    /* (Air quality tile removed — those readings now live on the
       Heater bottom strip.) */

    /* Waste tile (tile_waste.c): the next pickups with their icons. */
    wst_tile_update();

    /* Humidity tile is gone — humidity now lives on the Heater bottom strip.
       Keep the guarded write for any legacy reference. */
    if (toon_state.humidity > 0 && lbl_humid_val)
        ui_label_set_text_fmt(lbl_humid_val, "%.0f %%", toon_state.humidity);

    /* Energy tile (tile_energy.c): its values, or left to an app bound to the slot; NILM. */
    et_tile_update(slot_active[TILE_SLOT_ENERGY]);

    /* Vent tile (tile_vent.c): mode, buttons, % / rpm, fan; or left to an app bound to the slot. */
    vt_tile_update(slot_active[TILE_SLOT_VENT]);

    /* Forecast band: honour settings.forecast_mode (auto / forced hourly /
       forced daily). Forced-hourly still falls back to daily if the hourly
       fetch has nothing yet. */
    home_band_fill();

    /* "Medemblik - 14.7 C now" header above the forecast strip. Life360
     * moved to its own tile so this stays purely weather. */
    if (lbl_forecast_city) {
        const char * city = settings.weather_location[0] ? settings.weather_location : tr("Weer", "Forecast");
        if (weather_state.connected)
            ui_label_set_text_fmt(lbl_forecast_city, tr("%s  -  %.1f°C nu", "%s  -  %.1f°C now"),
                                  city, weather_display_temp());
        else
            ui_label_set_text(lbl_forecast_city, city);
    }

    /* Family tile (tile_family.c): the people's places, or left to an app bound to the slot. */
    fam_tile_update(slot_active[TILE_SLOT_FAMILY]);




    /* (Old splat-recovered "(soon)" override block removed — it was
       clobbering the real waste-pickup text written earlier in this
       refresh callback.) */

    /* Water tile (tile_water.c): its value, or left to an app bound to the slot; spinner. */
    wt_tile_update(slot_active[TILE_SLOT_WATER]);

    /* Devices button: only once some device backend is configured (Hue and
     * Z-Wave lists arrive asynchronously, so this is decided per tick). */
    {
        int dv = devices_btn && devices_hub_available();
        if (devices_btn) {
            if (dv) ui_obj_clear_flag(devices_btn, LV_OBJ_FLAG_HIDDEN);
            else    ui_obj_add_flag(devices_btn, LV_OBJ_FLAG_HIDDEN);
        }
        /* Top-right row: gear, then devices, envelope, update, each as big as the gear (54) with a
         * 6 px gap and the same top. Hidden buttons leave no hole: the rest slide to the right. */
        int x = 66;                                /* right offset of the first slot left of the gear */
        if (dv) x += 60;
        if (envelope_btn && !lv_obj_has_flag(envelope_btn, LV_OBJ_FLAG_HIDDEN)) {
            ui_obj_align(envelope_btn,   LV_ALIGN_TOP_RIGHT, -x, 4);
            if (envelope_badge) ui_obj_align(envelope_badge, LV_ALIGN_TOP_RIGHT, -(x - 6), 2);
            x += 60;
        } else if (envelope_btn) {
            ui_obj_align(envelope_btn,   LV_ALIGN_TOP_RIGHT, -x, 4);
            if (envelope_badge) ui_obj_align(envelope_badge, LV_ALIGN_TOP_RIGHT, -(x - 6), 2);
        }
        if (update_env_btn) ui_obj_align(update_env_btn, LV_ALIGN_TOP_RIGHT, -x, 4);
    }
    /* No lv_obj_invalidate(scr_root) here: with the ui_lazy.h setters an
     * idle tick changes nothing, and LVGL already invalidates what does. */
}

/* ---------- screen builder ---------- */
/* Open the Devices hub (#53): every backend's lights/plugs in one list.
 * Used by the swipe-right gesture, the devices button next to the envelope
 * and the Verlichting / Slimme stekker tiles. */
static void open_devices_hub(void) {
    ui_push_owned(screen_devices_create());
}
/* Click handler for the optional LT_LIGHTS grid tile (custom layout). */
static void on_lights_tile(lv_event_t * e) { (void)e; open_devices_hub(); }
static void on_devices_btn(lv_event_t * e) { (void)e; open_devices_hub(); }

/* ---- swipeable tile pages ---- */
static void home_set_dot(int active) {
    if (home_pg_btn) {                             /* over the pages (each is brought to the front when shown) */
        char t[16];
        snprintf(t, sizeof t, "%d " LV_SYMBOL_RIGHT, (active + 1) % (home_npages > 0 ? home_npages : 1) + 1);
        if (home_pg_lbl) ui_label_set_text(home_pg_lbl, t);
        lv_obj_move_foreground(home_pg_btn);
    }
    for (int i = 0; i < LAYOUT_PAGES; i++)
        if (home_dot[i]) {
            ui_obj_set_style_bg_opa(home_dot[i],
                                    i == active ? LV_OPA_COVER : LV_OPA_30, 0);
            lv_obj_move_foreground(home_dot[i]);   /* over the forecast strip and pages 2/3 */
        }
}
static void home_show_page(int n) {
    home_tile_page = n;
    lv_obj_t * p0[5] = { tile_waste, tile_energy, tile_vent, tile_family, tile_water };
    static const int p0_type[5] = { LT_WASTE, LT_ENERGY, LT_VENT, LT_FAMILY, LT_WATER };
    if (n == 0) {
        for (int i = 0; i < 5; i++) {
            if (!p0[i]) continue;
            /* The layout decides visibility — don't un-hide a tile the user
             * removed/hid. */
            const layout_tile_t * L = layout_find(p0_type[i]);
            if (!L || !L->visible) { ui_obj_add_flag(p0[i], LV_OBJ_FLAG_HIDDEN); continue; }
            ui_obj_clear_flag(p0[i], LV_OBJ_FLAG_HIDDEN);
        }
        if (home_page1) ui_obj_add_flag(home_page1, LV_OBJ_FLAG_HIDDEN);
        if (home_page2) ui_obj_add_flag(home_page2, LV_OBJ_FLAG_HIDDEN);
        nw_ticker_page0();  /* the ticker belongs to page 0 (tile_news.c) */
        apply_offline_tile_visibility();   /* re-hide offline tiles after un-hiding */
    } else {
        for (int i = 0; i < 5; i++) if (p0[i]) ui_obj_add_flag(p0[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_t * show = (n == 2 && home_page2) ? home_page2 : home_page1;
        lv_obj_t * hide = show == home_page1 ? home_page2 : home_page1;
        if (hide) ui_obj_add_flag(hide, LV_OBJ_FLAG_HIDDEN);
        if (show) {
            ui_obj_clear_flag(show, LV_OBJ_FLAG_HIDDEN);
            /* bring to front so a full-screen custom page covers the thermostat
             * + weather strip (which are created later, hence higher z). */
            lv_obj_move_foreground(show);
            /* the rain tile is built later on the same page: keep the pencil on top */
            if (n < LAYOUT_PAGES && page_edit_btn[n]) lv_obj_move_foreground(page_edit_btn[n]);
        }
        nw_ticker_hide();   /* the page-0 ticker must not draw over the page-2 slots (tile_news.c) */
    }
    if (tile_rain) {
        const layout_tile_t * Lr = layout_find(LT_RAINFALL);
        if (Lr && Lr->page == 0) {
            if (n == 0 && Lr->visible) ui_obj_clear_flag(tile_rain, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_rain, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (tile_pinned) {
        const layout_tile_t * Lpn = layout_find(LT_PINNED);
        if (Lpn && Lpn->page == 0) {
            if (n == 0 && Lpn->visible) ui_obj_clear_flag(tile_pinned, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_pinned, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (tile_smartplug) {
        const layout_tile_t * Lsp = layout_find(LT_SMARTPLUG);
        if (Lsp && Lsp->page == 0) {
            if (n == 0 && Lsp->visible) ui_obj_clear_flag(tile_smartplug, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_smartplug, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (tile_climate) {
        const layout_tile_t * Lc = layout_find(LT_CLIMATE);
        if (Lc && Lc->page == 0) {
            if (n == 0 && Lc->visible) ui_obj_clear_flag(tile_climate, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_climate, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (tile_clockstudio) {
        const layout_tile_t * Lk = layout_find(LT_CLOCKSTUDIO);
        if (Lk && Lk->page == 0) {
            if (n == 0 && Lk->visible) ui_obj_clear_flag(tile_clockstudio, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_clockstudio, LV_OBJ_FLAG_HIDDEN);
        }
    }
    for (int k = 0; k < g_hs_count; k++)
        if (hs_tile[k]) {
            if (n == 0) ui_obj_clear_flag(hs_tile[k], LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(hs_tile[k], LV_OBJ_FLAG_HIDDEN);
        }
    if (tile_tdial) {
        const layout_tile_t * Ld = layout_find(LT_THERMO_DIAL);
        if (Ld && Ld->page == 0) {
            if (n == 0 && Ld->visible) ui_obj_clear_flag(tile_tdial, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_tdial, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (tile_wxnow) {
        const layout_tile_t * Lx = layout_find(LT_WEATHER_NOW);
        if (Lx && Lx->page == 0) {
            if (n == 0 && Lx->visible) ui_obj_clear_flag(tile_wxnow, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_wxnow, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (tile_eflow) {
        const layout_tile_t * Le = layout_find(LT_ENERGYFLOW);
        if (Le && Le->page == 0) {
            if (n == 0 && Le->visible) ui_obj_clear_flag(tile_eflow, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_eflow, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (tile_wifiqr) {
        const layout_tile_t * Lw = layout_find(LT_WIFIQR);
        if (Lw && Lw->page == 0) {
            if (n == 0 && Lw->visible) ui_obj_clear_flag(tile_wifiqr, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_wifiqr, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (tile_radar) {
        const layout_tile_t * Lr = layout_find(LT_RADAR);
        if (Lr && Lr->page == 0) {
            if (n == 0 && Lr->visible) ui_obj_clear_flag(tile_radar, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_radar, LV_OBJ_FLAG_HIDDEN);
        }
    }
    for (int k = 0; k < CAM_MAX; k++) {
        const layout_tile_t * Lc = tile_camera[k] ? layout_find(cam_tile_type(k)) : NULL;
        if (Lc && Lc->page == 0) {
            if (n == 0 && Lc->visible) ui_obj_clear_flag(tile_camera[k], LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_camera[k], LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (tile_hflows) {
        const layout_tile_t * Lf = layout_find(LT_HOMEY_FLOWS);
        if (Lf && Lf->page == 0) {
            if (n == 0 && Lf->visible) ui_obj_clear_flag(tile_hflows, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_hflows, LV_OBJ_FLAG_HIDDEN);
        }
    }
    home_set_dot(n);
}
/* LVGL sends CLICKED on release even after LONG_PRESSED: a long press on a
 * slot tile opened "Tegel toewijzen" AND then acted as a tap (opened the app
 * or the WiFi QR over the dialog, or toggled an HA switch). */
/* ---- Domoticz selector switch on an Integratie tile: pick a level ---- */
static lv_obj_t * g_sel_modal = NULL;
static int g_sel_slot = -1;
static void selector_close(void) {
    if (g_sel_modal) { lv_obj_del(g_sel_modal); g_sel_modal = NULL; }
}
static void on_selector_bg(lv_event_t * e) {
    if (lv_event_get_target(e) == g_sel_modal) selector_close();     /* tap outside the card */
}
static void on_selector_close(lv_event_t * e) { (void)e; selector_close(); }
static void on_selector_pick(lv_event_t * e) {
    int level = (int)(intptr_t)lv_event_get_user_data(e);
    tile_ext_set_level(g_sel_slot, level);
    selector_close();
}
static void selector_open(int slot) {
    tile_ext_t c;
    if (!tile_ext_get(slot, &c) || !c.selector || c.nlevels < 1) return;
    selector_close();
    g_sel_slot = slot;
    int light = settings.home_light_mode;
    g_sel_modal = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(g_sel_modal);
    lv_obj_set_size(g_sel_modal, DISP_HOR, DISP_VER);
    lv_obj_set_style_bg_color(g_sel_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_sel_modal, LV_OPA_60, 0);
    lv_obj_add_flag(g_sel_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_sel_modal, on_selector_bg, LV_EVENT_CLICKED, NULL);

    int first = c.off_hidden ? 1 : 0;
    int n = c.nlevels - first;
    int cols = n > 6 ? 3 : (n > 2 ? 2 : n);
    int rows = (n + cols - 1) / cols;
    int bw = SX(cols == 3 ? 220 : 280), bh = SY(64), gap = SX(12);
    int cw = cols * bw + (cols + 1) * gap;
    int ch = SY(80) + rows * (bh + gap) + gap;
    lv_obj_t * card = lv_obj_create(g_sel_modal);
    lv_obj_set_size(card, cw, ch);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(light ? 0xffffff : 0x16243a), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);             /* taps on the card do not close */

    lv_obj_t * t = lv_label_create(card);
    lv_obj_set_style_text_font(t, SF(24), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_width(t, cw - SX(100));
    lv_label_set_text(t, c.name);
    lv_obj_set_pos(t, gap + SX(4), SY(22));

    lv_obj_t * x = lv_btn_create(card);
    lv_obj_set_size(x, SX(56), SY(48));
    lv_obj_align(x, LV_ALIGN_TOP_RIGHT, -gap, SY(12));
    lv_obj_set_style_bg_color(x, lv_color_hex(light ? 0xd0d8e2 : 0x2a3a52), 0);
    lv_obj_add_event_cb(x, on_selector_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t * xl = lv_label_create(x);
    lv_label_set_text(xl, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_color(xl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(xl);

    for (int i = 0; i < n; i++) {
        int li = first + i;                                    /* level index: level = li * 10 */
        int act = li * 10 == c.level;
        lv_obj_t * b = lv_btn_create(card);
        lv_obj_set_size(b, bw, bh);
        lv_obj_set_pos(b, gap + (i % cols) * (bw + gap), SY(80) + (i / cols) * (bh + gap));
        lv_obj_set_style_radius(b, 12, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(act ? 0x2f6fd6 : (light ? 0xe2e8f0 : 0x24344c)), 0);
        lv_obj_set_style_border_width(b, act ? 2 : 0, 0);
        lv_obj_set_style_border_color(b, lv_color_hex(light ? 0x14202e : 0xffffff), 0);
        lv_obj_add_event_cb(b, on_selector_pick, LV_EVENT_CLICKED, (void *)(intptr_t)(li * 10));
        lv_obj_t * l = lv_label_create(b);
        lv_obj_set_style_text_font(l, SF(20), 0);
        lv_obj_set_style_text_color(l, lv_color_hex(act ? 0xffffff : THEME_TEXT_HI), 0);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_width(l, bw - SX(16));
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_text(l, c.levels[li]);
        lv_obj_center(l);
    }
}

static int after_long_press(lv_event_t * e) {
    lv_indev_t * in = lv_event_get_indev(e);
    return in && in->proc.long_pr_sent;
}
static void on_page1_slot(lv_event_t * e) {
    if (after_long_press(e)) return;
    lv_obj_t * tapped = lv_event_get_current_target(e);
    for (int i = 0; i < g_p1_count; i++) {
        if (p1_main[i] && tapped == lv_obj_get_parent(p1_main[i])) {
            const char * b0 = tile_slots_binding(4 + i);
            if (check_slot_integration_open(4 + i)) return;

            /* Slot 0: efanlamp tile when configured and unassigned */
            if (i == 0 && settings.efanlamp_host[0] && (!b0 || !b0[0])) {
                ui_push_owned(screen_efanlamp_create());
                return;
            }

            /* Unassigned or unhandled slot: open single-slot assignment modal specifically for this slot! */
            screen_settings_open_tile_slot_single_modal(4 + i);
            return;
        }
    }
}

/* Integratie tile on the home page: open the bound app, else choose one. */
static void on_home_slot(lv_event_t * e) {
    if (after_long_press(e)) return;
    lv_obj_t * tapped = lv_event_get_current_target(e);
    for (int k = 0; k < g_hs_count; k++)
        if (tapped == hs_tile[k]) {
            if (check_slot_integration_open(TILE_SLOT_HOME_0 + k)) return;
            screen_settings_open_tile_slot_single_modal(TILE_SLOT_HOME_0 + k);
            return;
        }
}
/* Page-3 tile: open the bound app, else choose one. */
static void on_page3_slot(lv_event_t * e) {
    if (after_long_press(e)) return;
    lv_obj_t * tapped = lv_event_get_current_target(e);
    for (int i = 0; i < g_p3_count; i++)
        if (p3_main[i] && tapped == lv_obj_get_parent(p3_main[i])) {
            if (check_slot_integration_open(TILE_SLOT_P3_0 + i)) return;
            screen_settings_open_tile_slot_single_modal(TILE_SLOT_P3_0 + i);
            return;
        }
}
static void on_page1_slot_longpress(lv_event_t * e);
/* Pencil top right on pages 2 and 3: the layout editor, on that page. */
static void on_page_edit(lv_event_t * e) {
    screen_layout_editor_show_page((int)(intptr_t)lv_event_get_user_data(e));
}
static void add_page_edit_btn(lv_obj_t * page, int page_no) {
    lv_obj_t * b = lv_btn_create(page);
    lv_obj_set_size(b, SX(44), SX(44));
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -SX(6), SY(6));
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    ui_obj_set_style_bg_color(b, lv_color_hex(settings.home_light_mode ? 0xdde3ea : 0x101820), 0);
    ui_obj_set_style_bg_opa(b, LV_OPA_80, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_ext_click_area(b, 10);
    lv_obj_add_event_cb(b, on_page_edit, LV_EVENT_CLICKED, (void *)(intptr_t)page_no);
    if (page_no >= 0 && page_no < LAYOUT_PAGES) page_edit_btn[page_no] = b;
    lv_obj_t * l = lv_label_create(b);
    ui_label_set_text(l, LV_SYMBOL_EDIT);
    ui_obj_set_style_text_color(l, lv_color_hex(settings.home_light_mode ? 0x1e2838 : 0xdddddd), 0);
    ui_obj_set_style_text_font(l, SF(18), 0);
    lv_obj_center(l);
    lv_obj_move_foreground(b);
}
/* One assignable slot tile (pages 2 and 3): title / value / subtitle labels;
 * a long press opens the picker for `slot`. */
static void make_slot_tile(lv_obj_t * parent, int x, int y, int w, int h, uint32_t col,
                           lv_event_cb_t on_tap, int slot,
                           lv_obj_t ** title, lv_obj_t ** main, lv_obj_t ** sub) {
    tile_t s;
    make_tile(parent, x, y, w, h, LT_NONE, "", col, on_tap, &s);
    *title = s.title;   /* make_tile's title label, reused */
    /* Short, wide block → lay title + value horizontally on one row (like
     * the curtains strip); taller block → stacked with a value font that
     * scales to the height (and room for the subtitle below). */
    int horiz = h < 110;
    *main = lv_label_create(s.tile);
    ui_obj_set_style_text_color(*main, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(*main, SF(14), 0);
    ui_label_set_text(*main, tr(LV_SYMBOL_PLUS "  Tik om te koppelen", LV_SYMBOL_PLUS "  Tap to assign"));
    if (horiz) {
        ui_obj_align(*title, LV_ALIGN_LEFT_MID, 0, 0);   /* title left-of-centre */
        ui_obj_align(*main,  LV_ALIGN_RIGHT_MID, -4, 0); /* value right, same line */
    } else {
        ui_obj_align(*main, LV_ALIGN_CENTER, 0, 0);
    }
    *sub = lv_label_create(s.tile);
    ui_obj_set_style_text_color(*sub, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(*sub, SF(18), 0);
    ui_label_set_text(*sub, "");
    if (horiz) ui_obj_add_flag(*sub, LV_OBJ_FLAG_HIDDEN);   /* no room on one row */
    else ui_obj_align(*sub, LV_ALIGN_BOTTOM_MID, 0, -4);
    lv_obj_add_event_cb(s.tile, on_page1_slot_longpress, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)slot);
    rot_dots_attach(s.tile, slot);
}
static void on_page1_slot_longpress(lv_event_t * e) {
    int slot = (int)(intptr_t)lv_event_get_user_data(e);
    screen_settings_open_tile_slot_single_modal(slot);
}
void screen_home_dismiss_modals(void) {
    wq_close_big();
    nw_modal_dismiss();       /* the news reader, if open (tile_news.c) */
    fam_map_close_all();      /* the Life360 map, if open (tile_family.c) */
}

void screen_home_reset_to_main(void) {
    screen_home_dismiss_modals();
    if (home_tile_page != 0) home_show_page(0);
}
/* Headless-sim helper: page 2 is gesture-only, so the sim can't swipe to it. */
void screen_home_force_page(int n) { home_show_page(n); }
#ifdef SIM
lv_obj_t * screen_home_sim_camera(int k) { return tile_camera[k]; }
lv_obj_t * screen_home_sim_update(int which) { return which == 0 ? update_banner : which == 1 ? update_env_btn : gear_badge; }
#endif
int screen_home_page(void) { return home_tile_page; }
/* The page button (bottom right): the next page, after the last the first. */
static void on_home_pg_btn(lv_event_t * e) {
    (void)e;
    if (home_npages > 1) home_show_page((home_tile_page + 1) % home_npages);
}

static void on_home_gesture(lv_event_t * e) {
    (void)e;
    lv_indev_t * indev = lv_indev_get_act();
    if (!indev) return;
    lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    lv_point_t p; lv_indev_get_point(indev, &p);
    /* Off page 0, a right-swipe goes back wherever it lands. A custom page 2
     * is full-screen+opaque so the touch lands left of x≈556 (over the covered
     * thermostat zone) — gating the back-swipe on x there left the user stuck on
     * page 2 (BUG 8). The devices-hub shortcut only applies on page 0. */
    /* Pages 2 and 3: right = back one page, left = on to page 3 (if any). */
    if (home_tile_page != 0) {
        if (dir == LV_DIR_RIGHT) {
            lv_indev_wait_release(indev);
            home_show_page(home_tile_page - 1);
        } else if (dir == LV_DIR_LEFT) {
            /* also on the last page: swallow the release, else it lands as a
             * tap on the tile under the finger (opened "Tegel toewijzen") */
            lv_indev_wait_release(indev);
            if (home_tile_page + 1 < home_npages) home_show_page(home_tile_page + 1);
        }
        return;
    }
    /* Page 0: right of x≈556 is the tile zone: swipe pages between tile sets.
     * Left of it (the thermostat) a swipe right opens the Devices hub (it used
     * to open the lights screen). The split is in design pixels, so scale it
     * like the tile column (SX(556)) or a Toon 1 would split at ~70%. */
    if (p.x >= SX(556)) {
        if (dir == LV_DIR_LEFT) {
            lv_indev_wait_release(indev);
            home_show_page(1);
        }
    } else if (dir == LV_DIR_RIGHT) {
        lv_indev_wait_release(indev);
        open_devices_hub();
    }
}


/* Public entry so other screens (e.g. the stock-theme home's Trackers tile)
 * can open the same Life360 location map modal. */
void life360_map_open(void) { open_family_map(NULL); }

/* Tap on the Familie tile: an app bound to its slot opens, else the Life360 map (tile_family.c). */
static void open_family_map(lv_event_t * e) {
    (void)e;
    if (check_slot_integration_open(1)) return;
    fam_map_open();
}

/* The lights tile's content on a tile made by make_tile(): the "Kies apparaten" text and the TL_SLOTS rows. */
static void lights_tile_fill(lv_obj_t * tile) {
    tile_lights_lbl_default = lv_label_create(tile);
    ui_obj_set_style_text_color(tile_lights_lbl_default, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(tile_lights_lbl_default, SF(28), 0);
    ui_label_set_text(tile_lights_lbl_default, tr("Kies apparaten", "Choose devices"));   /* a tap opens the Apparaten screen: its + puts them here */
    lv_obj_update_layout(tile);
    fit_font_sf(tile_lights_lbl_default, tr("Kies apparaten", "Choose devices"), lv_obj_get_content_width(tile), 28);   /* a 2 column tile: smaller */
    ui_obj_align(tile_lights_lbl_default, LV_ALIGN_CENTER, 0, 6);

    for (int i = 0; i < TL_SLOTS; i++) {
        tl_row_t * r = &tl_rows[i];
        memset(r, 0, sizeof *r);
        r->slot = -1;
        r->btn = lv_btn_create(tile);
        lv_obj_set_size(r->btn, LV_PCT(92), (DISP_VER < 600) ? 32 : SY(38));
        lv_obj_set_style_radius(r->btn, 8, 0);
        ui_obj_set_style_bg_color(r->btn, lv_color_hex(settings.home_light_mode ? 0xedf2f7 : 0x1e2838), 0);
        ui_obj_set_style_border_width(r->btn, 0, 0);
        lv_obj_set_style_shadow_width(r->btn, 0, 0);
        lv_obj_set_style_pad_hor(r->btn, 6, 0);
        lv_obj_set_style_pad_ver(r->btn, 0, 0);
        ui_obj_clear_flag(r->btn, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(r->btn, on_tl_row_click, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_add_event_cb(r->btn, on_lights_tile_longpress, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)(i + 1));

        r->name = lv_label_create(r->btn);
        ui_obj_set_style_text_font(r->name, SF(16), 0);
        ui_obj_set_style_text_color(r->name, lv_color_hex(THEME_TEXT_HI), 0);
        lv_label_set_long_mode(r->name, LV_LABEL_LONG_DOT);
        lv_obj_set_width(r->name, LV_PCT(60));
        ui_obj_align(r->name, LV_ALIGN_LEFT_MID, SX(2), 0);
        ui_label_set_text(r->name, "");

        r->slider = lv_slider_create(r->btn);
        lv_slider_set_range(r->slider, 1, 100);
        lv_obj_set_size(r->slider, SX(80), SY(10));
        lv_obj_set_style_bg_color(r->slider, lv_color_hex(settings.home_light_mode ? 0xd0d8e2 : 0x283848), LV_PART_MAIN);
        lv_obj_set_style_bg_color(r->slider, lv_color_hex(UI_TILE_LIGHTS), LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(r->slider, lv_color_hex(0xffffff), LV_PART_KNOB);
        lv_obj_set_style_pad_all(r->slider, SY(5), LV_PART_KNOB);
        lv_obj_set_ext_click_area(r->slider, SY(12));
        lv_obj_add_event_cb(r->slider, on_tl_slider, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)i);
        lv_obj_add_event_cb(r->slider, on_tl_slider, LV_EVENT_RELEASED, (void *)(intptr_t)i);
        ui_obj_add_flag(r->slider, LV_OBJ_FLAG_HIDDEN);

        r->sw = lv_obj_create(r->btn);
        lv_obj_set_size(r->sw, SX(56), SY(28));
        ui_obj_align(r->sw, LV_ALIGN_RIGHT_MID, SX(-2), 0);
        lv_obj_set_style_radius(r->sw, 6, 0);
        ui_obj_set_style_border_width(r->sw, 0, 0);
        ui_obj_set_style_bg_color(r->sw, lv_color_hex(settings.home_light_mode ? 0xd0d8e2 : 0x283848), 0);
        lv_obj_set_style_pad_all(r->sw, 0, 0);
        ui_obj_clear_flag(r->sw, LV_OBJ_FLAG_SCROLLABLE);
        ui_obj_clear_flag(r->sw, LV_OBJ_FLAG_CLICKABLE);
        ui_obj_add_flag(r->sw, LV_OBJ_FLAG_EVENT_BUBBLE);

        r->st = lv_label_create(r->sw);
        ui_obj_set_style_text_font(r->st, SF(15), 0);
        ui_obj_set_style_text_color(r->st, lv_color_hex(settings.home_light_mode ? 0x485868 : 0x88aabb), 0);
        lv_obj_center(r->st);
        ui_label_set_text(r->st, "");
        ui_obj_add_flag(r->btn, LV_OBJ_FLAG_HIDDEN);
    }
}

/* How many rows / columns fit a tile of tw x th px (pad_all 10); the rows are placed by update_tile_lights(). */
static void lights_tile_geometry(int tw, int th) {
    int t1 = DISP_VER < 600;
    tl_cw = tw - 20; tl_ch = th - 20;
    int rh = t1 ? 32 : SY(38), pitch = t1 ? 36 : SY(44), y0 = t1 ? 40 : SY(40);
    tl_rows_fit = (tl_ch - y0 - rh) / pitch + 1;
    if (tl_rows_fit < 1) tl_rows_fit = 1;
    tl_max_cols = tl_cw >= 2 * (t1 ? 130 : SX(140)) + (t1 ? 6 : SX(8)) ? 2 : 1;
    tl_geo_sig = 0;
}

/* A preview of the tile for the "Tegel toevoegen" window (tile_preview.c): the rows of the places that are set,
 * with their real state. Leaves the home tile's rows alone. */
void home_lights_preview(lv_obj_t * tile, lv_obj_t * title) {
    (void)title;
    lv_obj_t * s_lbl = tile_lights_lbl_default;
    tl_row_t s_rows[TL_SLOTS];
    memcpy(s_rows, tl_rows, sizeof s_rows);
    int s_fit = tl_rows_fit, s_cols = tl_max_cols, s_cw = tl_cw, s_ch = tl_ch;
    unsigned s_sig = tl_geo_sig;
    lights_tile_fill(tile);
    lv_obj_update_layout(tile);
    lights_tile_geometry((int)lv_obj_get_width(tile), (int)lv_obj_get_height(tile));
    update_tile_lights();
    tile_lights_lbl_default = s_lbl;
    memcpy(tl_rows, s_rows, sizeof tl_rows);
    tl_rows_fit = s_fit; tl_max_cols = s_cols; tl_cw = s_cw; tl_ch = s_ch; tl_geo_sig = s_sig;
}

/* The inside of the thermostat tile th (th_w x th_h px): temperature, presets, - setpoint +. preview: for a picture
 * (home_thermostat_preview), without the camera button, ReToon's banner and the moving flame. */
static void thermo_tile_build(lv_obj_t * th, int th_w, int th_h, int preview) {
    th_is_compact = (th_h <= 210 || th_w <= 270);
    /* 4x3: a narrow tile 3 rows high gets a smaller bottom part (setpoint row, 2x2 presets), so the temperature can be larger */
    const int th_narrow = (th_w < DISP_HOR * 310 / 800);   /* 4 columns or fewer */
    const int th_small_bottom = (th_narrow && th_h >= 160 && th_h < 220);
    /* 2x2: the + and - as a small column on the left, the setpoint on the right */
    const int th_tiny = (th_w < DISP_HOR * 25 / 120 && th_h < 160);   /* 2 columns */
    /* two-row tiles (3x2, 4x2, ...): smaller +/- buttons with more room around them */
    const int th_slim = (!th_tiny && th_h < 160);
    const int th_inset = 0;   /* the - button on the left edge of the C button, the + on the right edge of the W button */
    const int th_grid2 = (th_narrow && th_h >= 160);   /* 4x3, 4x4: presets as a 2x2 grid */
    const int th_roomy = (DISP_VER >= 600);              /* Toon 2: room for larger buttons */
    const int th_pgap = th_roomy ? 6 : 4;
    const int th_inner = th_w - 2 * (th_is_compact ? 6 : 10);
    const int th_pbw = th_grid2 ? (th_inner - th_pgap) / 2 : (th_inner - 3 * th_pgap) / 4;
    /* what is left of the row width after the preset buttons (integer division) */
    const int th_right_slack = th_inner - (th_grid2 ? 2 * th_pbw + th_pgap : 4 * th_pbw + 3 * th_pgap);
    th_tile_h = th_h;

    tile_paint(th, TH_ACCENT);   /* thermostat: warm orange in Kleurrijk */
    ui_obj_set_style_border_width(th, 0, 0);
    lv_obj_set_style_radius(th, 18, 0);
    lv_obj_set_style_pad_all(th, th_is_compact ? 6 : 10, 0);
    ui_obj_clear_flag(th, LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_add_flag(th, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(th, open_thermostat, LV_EVENT_CLICKED, NULL);

    lbl_t_temp = lv_label_create(th);
    ui_obj_set_style_text_color(lbl_t_temp, lv_color_hex(THEME_TEXT_HI), 0);   /* #63: white as on the dim screen */
    const lv_font_t * font_temp;
    if (th_w >= 450 || th_h >= 280) {
        font_temp = SF(64);
    } else {
        font_temp = th_is_compact ? SF(36) : (DISP_VER < 600 ? SF(36) : SF(48));
    }
    font_temp = th_temp_family(font_temp);
    ui_obj_set_style_text_font(lbl_t_temp, font_temp, 0);
    ui_label_set_text(lbl_t_temp, "--.-");
    ui_obj_align(lbl_t_temp, LV_ALIGN_TOP_MID, 0, (th_is_compact ? 2 : (DISP_VER < 600 ? 6 : 14)));
    lbl_t_temp_unit = lv_label_create(th);
    ui_obj_set_style_text_color(lbl_t_temp_unit, lv_color_hex(THEME_TEXT_HI), 0);   /* #63: white as on the dim screen */
    ui_obj_set_style_text_font(lbl_t_temp_unit, th_unit_font(font_temp), 0);
    ui_label_set_text(lbl_t_temp_unit, "°");   /* only the degree sign, as on the dim screen */
    ui_obj_add_flag(lbl_t_temp_unit, LV_OBJ_FLAG_HIDDEN);

    /* Flame / burner indicator sitting horizontally right next to the temp value */
    tile_img_flame = lv_img_create(th);
    ui_img_set_src(tile_img_flame, &icon_radiator);
    lv_img_set_zoom(tile_img_flame, th_icon_zoom(th_w));
    lv_img_set_pivot(tile_img_flame, 0, 0);      /* zoomed from the top-left (th_status_update) */
    ui_obj_set_style_img_recolor(tile_img_flame, lv_color_hex(UI_FLAME), 0);
    ui_obj_set_style_img_recolor_opa(tile_img_flame, 255, 0);
    lv_obj_align_to(tile_img_flame, lbl_t_temp, LV_ALIGN_OUT_BOTTOM_MID, 0, th_is_compact ? 2 : 4);
    ui_obj_add_flag(tile_img_flame, LV_OBJ_FLAG_HIDDEN);
    if (!preview) flame_anim_attach(tile_img_flame);

    tile_img_faucet = lv_img_create(th);
    ui_img_set_src(tile_img_faucet, &icon_faucet);
    lv_img_set_zoom(tile_img_faucet, th_icon_zoom(th_w));
    lv_img_set_pivot(tile_img_faucet, 0, 0);
    ui_obj_set_style_img_recolor(tile_img_faucet, lv_color_hex(UI_FLAME), 0);
    ui_obj_set_style_img_recolor_opa(tile_img_faucet, 255, 0);
    lv_obj_align_to(tile_img_faucet, lbl_t_temp, LV_ALIGN_OUT_BOTTOM_MID, 0, th_is_compact ? 2 : 4);
    ui_obj_add_flag(tile_img_faucet, LV_OBJ_FLAG_HIDDEN);

    tile_img_drop = lv_img_create(th);
    ui_img_set_src(tile_img_drop, &icon_drop);
    lv_img_set_zoom(tile_img_drop, (th_is_compact ? 180 : (DISP_VER < 600 ? 200 : 256)));
    ui_obj_set_style_img_recolor(tile_img_drop, lv_color_hex(UI_FLAME), 0);
    ui_obj_set_style_img_recolor_opa(tile_img_drop, 255, 0);
    lv_obj_align_to(tile_img_drop, tile_img_faucet, LV_ALIGN_OUT_RIGHT_MID, 6, 0);
    ui_obj_add_flag(tile_img_drop, LV_OBJ_FLAG_HIDDEN);

    /* Setpoint row: [-] setpoint [+] (compacted per user feedback to make room for preset buttons) */
    int sp_row_h = th_tiny ? 30 * DISP_HOR / 800 : (th_slim ? 28 * DISP_HOR / 800 : (th_small_bottom ? (th_roomy ? 40 : 30) : (th_is_compact ? 38 : (DISP_VER < 600 ? 44 : 50))));
    lv_obj_t * sp_row = lv_obj_create(th);
    lv_obj_set_size(sp_row, LV_PCT(100), sp_row_h);
    ui_obj_align(sp_row, LV_ALIGN_BOTTOM_MID, 0, -4);
    ui_obj_set_style_bg_opa(sp_row, LV_OPA_TRANSP, 0);
    ui_obj_set_style_border_width(sp_row, 0, 0);
    lv_obj_set_style_pad_all(sp_row, 0, 0);
    ui_obj_clear_flag(sp_row, LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_clear_flag(sp_row, LV_OBJ_FLAG_CLICKABLE);

    int btn_sz_w = th_tiny ? 28 * DISP_HOR / 800 : (th_slim ? 34 * DISP_HOR / 800 : (th_small_bottom ? (th_roomy ? 44 : 36) : (th_is_compact ? 42 : (DISP_VER < 600 ? 48 : 52))));
    int btn_sz_h = th_tiny ? 26 * DISP_HOR / 800 : (th_slim ? 24 * DISP_HOR / 800 : (th_small_bottom ? (th_roomy ? 32 : 26) : (th_is_compact ? 34 : (DISP_VER < 600 ? 38 : 44))));
    const uint32_t sign_col = settings.home_light_mode ? 0x1e2838 : 0xffffff;
    th_sp_dx = 0;
    th_tiny_tile = th_tiny;
    /* the camera button left of the "+" (Toon 1, when switched on); a 2x2 tile has no room for it */
    const int cam_gap = 6;
    const int th_cam = (!preview && !th_tiny && video_button_wanted()) ? btn_sz_w + cam_gap : 0;

    lv_obj_t * btn_dn = lv_btn_create(sp_row);
    lv_obj_set_size(btn_dn, btn_sz_w, btn_sz_h);
    ui_obj_align(btn_dn, LV_ALIGN_LEFT_MID, th_inset, 0);
    ui_obj_set_style_bg_color(btn_dn, lv_color_hex(THEME_BTN_ACCENT), 0);
    lv_obj_set_style_radius(btn_dn, th_is_compact ? 8 : 10, 0);
    lv_obj_set_ext_click_area(btn_dn, 8);
    lv_obj_add_event_cb(btn_dn, on_tile_sp_down, LV_EVENT_CLICKED, NULL);
    th_sign_make(btn_dn, 0, btn_sz_h * 4 / 10, sign_col);

    lbl_t_setpoint = lv_label_create(sp_row);
    ui_obj_set_style_text_color(lbl_t_setpoint, lv_color_hex(THEME_TEXT_DIM), 0);   /* grey: the room temperature is the one that pops out */
    const lv_font_t * font_sp;
    if (th_w >= 450 || th_h >= 280) {
        font_sp = SF(36);
    } else if (th_w >= 360 || th_h >= 240) {
        font_sp = SF(28);
    } else {
        font_sp = th_small_bottom ? SF(16) : (th_is_compact ? SF(18) : (DISP_VER < 600 ? SF(20) : SF(24)));
    }
    /* never wider than the room between the - and + buttons (it ran into
     * them on a 4x4 tile): the largest size that fits "naar 28.8°C" there */
    {
        static const lv_font_t * const sp_sizes[] = {
            &lv_font_montserrat_36, &lv_font_montserrat_28, &lv_font_montserrat_24, &lv_font_montserrat_22,
            &lv_font_montserrat_20, &lv_font_montserrat_18, &lv_font_montserrat_14, &lv_font_montserrat_12,
        };
        int room = th_w - 2 * (th_is_compact ? 6 : 10) - 2 * (th_inset + btn_sz_w) - 12;
        const char * widest = th_tiny ? "28.8°" : tr("naar 28.8°", "to 28.8°");
        lv_point_t sz;
        if (th_cam) {
            /* the setpoint stays in the middle of the tile when it fits there, else in the middle of what is left */
            lv_txt_get_size(&sz, widest, SF(14), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            if (sz.x <= room - 2 * th_cam) room -= 2 * th_cam;
            else {
                room -= th_cam;
                th_sp_dx = -th_cam / 2;
                if (sz.x > room) widest = "28.8°";   /* narrow: only the number (refresh_cb drops "naar") */
            }
        }
        th_sp_room = room;
        lv_txt_get_size(&sz, widest, font_sp, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        for (unsigned i = 0; sz.x > room && i < sizeof sp_sizes / sizeof sp_sizes[0]; i++) {
            if (lv_font_get_line_height(sp_sizes[i]) >= lv_font_get_line_height(font_sp)) continue;
            font_sp = sp_sizes[i];
            lv_txt_get_size(&sz, widest, font_sp, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        }
    }
    ui_obj_set_style_text_font(lbl_t_setpoint, font_sp, 0);
    ui_label_set_text(lbl_t_setpoint, "--.-°");
    ui_obj_align(lbl_t_setpoint, LV_ALIGN_CENTER, 0, 0);

    lv_obj_t * btn_up = lv_btn_create(sp_row);
    lv_obj_set_size(btn_up, btn_sz_w, btn_sz_h);
    ui_obj_align(btn_up, LV_ALIGN_RIGHT_MID, -(th_inset + th_right_slack), 0);
    ui_obj_set_style_bg_color(btn_up, lv_color_hex(THEME_BTN_ACCENT), 0);
    lv_obj_set_style_radius(btn_up, th_is_compact ? 8 : 10, 0);
    lv_obj_set_ext_click_area(btn_up, 8);
    lv_obj_add_event_cb(btn_up, on_tile_sp_up, LV_EVENT_CLICKED, NULL);
    th_sign_make(btn_up, 1, btn_sz_h * 4 / 10, sign_col);

    if (th_cam) video_install_button(sp_row, btn_up, cam_gap);

    /* Live water-flow indicator */
    tile_img_water = lv_img_create(th);
    ui_img_set_src(tile_img_water, &icon_drop);
    lv_img_set_zoom(tile_img_water, 200);
    ui_obj_set_style_img_recolor(tile_img_water, lv_color_hex(settings.home_light_mode ? 0x0284c7 : 0x66bbff), 0);
    ui_obj_set_style_img_recolor_opa(tile_img_water, 255, 0);
    ui_obj_align(tile_img_water, LV_ALIGN_TOP_LEFT, 4, 10);
    ui_obj_add_flag(tile_img_water, LV_OBJ_FLAG_HIDDEN);

    tile_lbl_water = lv_label_create(th);
    ui_obj_set_style_text_color(tile_lbl_water, lv_color_hex(settings.home_light_mode ? 0x0284c7 : 0x66bbff), 0);
    ui_obj_set_style_text_font(tile_lbl_water, SF(14), 0);
    ui_label_set_text(tile_lbl_water, "");
    lv_obj_align_to(tile_lbl_water, tile_img_water, LV_ALIGN_OUT_RIGHT_MID, 4, 0);
    ui_obj_add_flag(tile_lbl_water, LV_OBJ_FLAG_HIDDEN);

    /* Pressure warning banner */
    pressure_banner = lv_obj_create(th);
    lv_obj_set_size(pressure_banner, LV_PCT(100), 32);
    ui_obj_align(pressure_banner, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_radius(pressure_banner, 8, 0);
    ui_obj_set_style_border_width(pressure_banner, 0, 0);
    ui_obj_clear_flag(pressure_banner, LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_add_flag(pressure_banner, LV_OBJ_FLAG_EVENT_BUBBLE);
    ui_obj_add_flag(pressure_banner, LV_OBJ_FLAG_HIDDEN);

    pressure_banner_lbl = lv_label_create(pressure_banner);
    ui_obj_set_style_text_color(pressure_banner_lbl, lv_color_hex(0x000000), 0);
    ui_obj_set_style_text_font(pressure_banner_lbl, SF(16), 0);
    ui_label_set_text(pressure_banner_lbl, "");
    lv_obj_center(pressure_banner_lbl);
    ui_obj_add_flag(pressure_banner_lbl, LV_OBJ_FLAG_EVENT_BUBBLE);

    /* ReToon's thermostat off: over the pressure banner (created after it) */
    if (!preview && rt_hvac_ui_active()) {
        rt_hvac_banner = rt_hvac_banner_create_ex(th, 0, th_is_compact ? 14 : 16, 1);   /* the whole tile */
        ui_obj_align(rt_hvac_banner, LV_ALIGN_TOP_MID, 0, 0);
    }

    /* 4 preset buttons (Comfort, Thuis, Slapen, Weg / C, T, S, W per CR3) */
    /* A narrow tile that is at least 3 rows high (4x3, 4x4): the four presets as a
     * 2x2 grid with the full names, which uses the height and brings the
     * buttons up to the temperature. */
    /* Heights for a finger (they were 20 to 34 px, 22 on a Toon 1's default tile, and hard to hit): the
     * temperature above them is fitted to the room that is left (th_fit_temp_font), so it gets a little
     * smaller. Two-row tiles keep lower buttons, else the temperature would not fit. */
    int p_btn_h = th_is_compact ? 34 : (th_roomy ? 40 : 36);
    if (th_grid2) p_btn_h = (th_h >= 220 || th_roomy) ? 40 : 30;
    if (th_slim && !th_tiny) p_btn_h = 26 * DISP_HOR / 800;   /* two-row tiles: lower preset buttons, so the temperature still fits */
    int p_row_h = th_grid2 ? 2 * p_btn_h + 4 + 2 : p_btn_h + 2;
    const int p_row_space = p_row_h;   /* what the row takes from the temperature */
    lv_obj_t * p_row = lv_obj_create(th);
    lv_obj_set_size(p_row, LV_PCT(100), p_row_h);
    ui_obj_set_style_bg_opa(p_row, LV_OPA_TRANSP, 0);
    ui_obj_set_style_border_width(p_row, 0, 0);
    lv_obj_set_style_pad_all(p_row, 0, 0);
    ui_obj_clear_flag(p_row, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align_to(p_row, sp_row, LV_ALIGN_OUT_TOP_MID, 0, (th_small_bottom || th_slim) ? -4 : -8);

    int use_short = (th_w < 310) && !th_grid2;
    int p_gap = th_pgap;
    int p_btn_w = th_grid2 ? (th_w - (th_is_compact ? 12 : 20) - p_gap) / 2
                           : (th_w - (th_is_compact ? 12 : 20) - (3 * p_gap)) / 4;
    if (p_btn_w < 24) p_btn_w = 24;

    const char * full_names[4] = {
        tr("Comfort", "Comfort"),
        tr("Thuis", "Home"),
        tr("Slapen", "Sleep"),
        tr("Weg", "Away")
    };
    const char * short_names[4] = { "C", "T", "S", "W" };

    for (int i = 0; i < 4; i++) {
        tile_btn_preset[i] = lv_btn_create(p_row);
        lv_obj_set_size(tile_btn_preset[i], p_btn_w, p_btn_h);
        if (th_grid2)
            ui_obj_align(tile_btn_preset[i], LV_ALIGN_TOP_LEFT, (i % 2) * (p_btn_w + p_gap),
                         (i / 2) * (p_btn_h + p_gap));
        else
            ui_obj_align(tile_btn_preset[i], LV_ALIGN_LEFT_MID, i * (p_btn_w + p_gap), 0);
        lv_obj_set_style_radius(tile_btn_preset[i], 6, 0);
        ui_obj_set_style_border_width(tile_btn_preset[i], 0, 0);
        ui_obj_set_style_border_color(tile_btn_preset[i], lv_color_hex(0xffffff), 0);
        ui_obj_set_style_bg_color(tile_btn_preset[i], lv_color_hex(idle_btn_bg(TH_ACCENT)), 0);
        lv_obj_set_ext_click_area(tile_btn_preset[i], p_gap / 2);   /* a near miss counts, half the gap: never the neighbour */
        lv_obj_add_event_cb(tile_btn_preset[i], on_tile_preset, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t * pl = lv_label_create(tile_btn_preset[i]);
        ui_label_set_text(pl, use_short ? short_names[i] : full_names[i]);
        ui_obj_set_style_text_font(pl, use_short ? SF(16) : (th_grid2 ? (th_small_bottom && !th_roomy ? SF(14) : SF(16)) : SF(13)), 0);
        ui_obj_set_style_text_color(pl, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_center(pl);
    }

    /* Room temperature as large as the tile allows: it may grow into the free
     * space above the preset buttons. The tap and the radiator sit left and
     * right of its digits (th_status_update), so the width keeps room for
     * both, or, when that gives a larger temperature, in a row under the
     * digits (th_icons_below), so the height keeps room for them. */
    {
        int pad = th_is_compact ? 6 : 10;
        int temp_y = th_is_compact ? 2 : (DISP_VER < 600 ? 6 : 14);
        int prow_y = (th_h - 2 * pad) - 4 - sp_row_h - ((th_small_bottom || th_slim || th_tiny) ? 4 : 8) - p_row_space;
        th_tiny_area = prow_y;   /* 2x2: the temperature sits centred above the preset row */
        int zoom = th_icon_zoom(th_w);
        int gap = th_is_compact ? 4 : 8;
        int side = icon_radiator.header.w * zoom / 256 + gap;
        int row  = icon_radiator.header.h * zoom / 256 + gap;
        int cw = th_w - 2 * pad;
        int top_o   = th_digit_top(font_temp);           /* digits keep their top line */
        int below_o = lv_font_get_line_height(font_temp) - top_o - th_digit_h(font_temp);
        int avail_h = prow_y - (temp_y + top_o) - below_o - 4;
        const lv_font_t * f_side  = th_fit_temp_font(cw - 2 * side, avail_h, font_temp);
        const lv_font_t * f_below = th_fit_temp_font(cw - 8, avail_h - row, font_temp);
        th_icons_below = th_digit_h(f_below) > th_digit_h(f_side);
        const lv_font_t * f = th_icons_below ? f_below : f_side;
        th_temp_dy = 0;
        /* Too low or narrow even for the normal size (a 2-row tile on Toon 1:
         * the digits ran into the C/T/S/W buttons): the preset row a little
         * lower and closer, the digits up to the top, and then the largest
         * smaller size that fits. */
        if (!th_grid2 && f == font_temp && (th_digit_h(font_temp) > avail_h ||
                               th_temp_fit_w(font_temp) > cw - 2 * side)) {
            int pb = p_btn_h - 4;
            for (int i = 0; i < 4; i++) if (tile_btn_preset[i]) lv_obj_set_height(tile_btn_preset[i], pb);
            lv_obj_set_height(p_row, pb + 2);
            lv_obj_align_to(p_row, sp_row, LV_ALIGN_OUT_TOP_MID, 0, -4);
            int room_h = prow_y + 4 + 4 - 1 - 3;              /* digits from y 1, 3 px above the buttons */
            unsigned nsm;
            const lv_font_t * const * smaller = th_temp_ladder(&nsm);
            const lv_font_t * g = font_temp;
            for (unsigned i = 0; i < nsm; i++) {
                if (th_digit_h(smaller[i]) > th_digit_h(font_temp)) continue;
                g = smaller[i];
                if (th_digit_h(g) <= room_h && th_temp_fit_w(g) <= cw - 2 * side) break;
            }
            th_icons_below = 0;
            ui_obj_set_style_text_font(lbl_t_temp, g, 0);
            th_temp_dy = 1 - temp_y - th_digit_top(g);            /* digits at the top */
            f = font_temp;                                      /* font already set */
        }
        if (f != font_temp) {
            ui_obj_set_style_text_font(lbl_t_temp, f, 0);
            th_temp_dy = top_o - th_digit_top(f);
        }
        /* The room temperature must always stand out more than the setpoint:
         * the setpoint's digits get at most 60% of the temperature's height. */
        {
            static const lv_font_t * const sp_sizes2[] = {
                &lv_font_montserrat_36, &lv_font_montserrat_28, &lv_font_montserrat_24, &lv_font_montserrat_22,
                &lv_font_montserrat_20, &lv_font_montserrat_18, &lv_font_montserrat_16, &lv_font_montserrat_14,
                &lv_font_montserrat_12,
            };
            int lim = th_digit_h(lv_obj_get_style_text_font(lbl_t_temp, LV_PART_MAIN)) * 60 / 100;
            const lv_font_t * cur = lv_obj_get_style_text_font(lbl_t_setpoint, LV_PART_MAIN);
            if (th_digit_h(cur) > lim) {
                const lv_font_t * pick = sp_sizes2[sizeof sp_sizes2 / sizeof sp_sizes2[0] - 1];
                for (unsigned i = 0; i < sizeof sp_sizes2 / sizeof sp_sizes2[0]; i++)
                    if (th_digit_h(sp_sizes2[i]) <= lim) { pick = sp_sizes2[i]; break; }
                ui_obj_set_style_text_font(lbl_t_setpoint, pick, 0);
            }
        }
    }
}

/* A preview of the tile for the "Tegel toevoegen" window (tile_preview.c): the tile's own code on another card. The home
 * tile's objects and measures are put back after it. */
lv_obj_t * home_thermostat_preview(lv_obj_t * parent, int w, int h) {
#define TH_STATE(X) X(lbl_t_temp) X(lbl_t_temp_unit) X(lbl_t_setpoint) X(tile_btn_preset) X(tile_img_flame) X(tile_img_faucet) \
    X(tile_img_drop) X(tile_img_water) X(tile_lbl_water) X(pressure_banner) X(pressure_banner_lbl) X(th_is_compact) X(th_tile_h) \
    X(th_icons_below) X(th_temp_dy) X(th_sp_room) X(th_sp_dx) X(th_tiny_area) X(th_tiny_tile)
#define TH_SAVE(v) __typeof__(v) sv_##v; memcpy(&sv_##v, &v, sizeof v);
#define TH_LOAD(v) memcpy(&v, &sv_##v, sizeof v);
    TH_STATE(TH_SAVE)
    lv_obj_t * th = lv_obj_create(parent);
    lv_obj_set_size(th, w, h);
    thermo_tile_build(th, w, h, 1);
    lv_obj_update_layout(th);
    thermo_tile_refresh();
    TH_STATE(TH_LOAD)
#undef TH_SAVE
#undef TH_LOAD
#undef TH_STATE
    return th;
}

lv_obj_t * screen_home_create(void) {
    vent_homey_start();
    if (scr_root) return scr_root;

    /* Once, after the update that removed the old fixed home layout: a Toon 2 that still
     * showed it gets a tile layout that looks like it, its pinned devices in a Vastgepind
     * tile. Saving the settings drops the old key, so this runs only once. */
    if (settings_legacy_layout) {
        settings_legacy_layout = 0;
        int pins = pn_pinned_count();
        layout_migrate_legacy(settings.calendar_enabled, pins > 0);
        layout_save_named(settings.active_layout);
        settings_save();
        fprintf(stderr, "[home] old fixed layout -> tile layout (calendar %d, %d pinned)\n",
                settings.calendar_enabled, pins);
    }

    scr_root = lv_obj_create(NULL);
    lv_obj_add_event_cb(scr_root, on_home_root_deleted, LV_EVENT_DELETE, NULL);
    ui_obj_set_style_bg_color(scr_root, lv_color_hex(THEME_BG), 0);
    if (theme_is_colorful()) {   /* a little depth behind the tiles */
        lv_obj_set_style_bg_grad_color(scr_root, lv_color_hex(0x0a0820), 0);
        lv_obj_set_style_bg_grad_dir(scr_root, LV_GRAD_DIR_VER, 0);
    }
    ui_obj_clear_flag(scr_root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(scr_root, on_home_gesture, LV_EVENT_GESTURE, NULL);
    lv_obj_add_event_cb(scr_root, on_home_screen_change, LV_EVENT_SCREEN_LOADED, NULL);
    lv_obj_add_event_cb(scr_root, on_home_screen_change, LV_EVENT_SCREEN_UNLOADED, NULL);

    /* Top-of-screen package banner (hidden when queue is empty). Tap
     * dismisses the top entry. Receives from MQTT via packages.c. */
    packages_banner_attach(scr_root);

    /* Layout: every tile's place and size comes from the layout (layout_find() +
     * layout_cell_px(), 4 px inter-tile margin). A tile that is not in the layout
     * is built at its old fixed default spot and hidden. (The fixed 1024x600
     * layout that used to be sketched here is gone; see the migration above.) */

    /* --- Clock / Date tile (LT_CLOCK, tile_clock.c) --- */
    ck_tile_build(scr_root);

    /* --- Compact Thermostat Tile (LT_THERMOSTAT) ---
     * Shows indoor temperature + flame icon next to it, setpoint, and +/- buttons.
     * Tapping the tile opens the full thermostat detail screen. */
    lv_obj_t * th = lv_obj_create(scr_root);
    lv_obj_set_size(th, 330, 210);
    lv_obj_set_pos(th, 20, 175);
    int th_w = 330, th_h = 210;
    const layout_tile_t * L = layout_find(LT_THERMOSTAT);
    if (L && L->visible) {
        int x, y, w, h;
        layout_cell_px(L->col, L->row, L->w, L->h, &x, &y, &w, &h);
        x += 4; y += 4; w -= 8; h -= 8;     /* inter-tile margin */
        th_w = w; th_h = h;
        lv_obj_set_pos(th, x, y);
        lv_obj_set_size(th, w, h);
    } else if (L || layout_find(LT_THERMO_DIAL)) {
        /* hidden in the layout, or replaced by the round thermostat
         * (without either, the classic tile stays: never no thermostat) */
        ui_obj_add_flag(th, LV_OBJ_FLAG_HIDDEN);
    }
    thermo_tile_build(th, th_w, th_h, 0);

    /* Clean up unused legacy tile widgets */
    tile_btn_mode_manual  = NULL;
    tile_btn_mode_program = NULL;
    lbl_t_burner = NULL;
    lbl_t_humidity = NULL;
    lbl_t_ppm = NULL;
    lbl_t_tvoc = NULL;
    lbl_t_pressure = NULL;
    lbl_t_aq = NULL;

    /* --- Waste tile: two stacked pickup rows ---
       Each row gets its own type-specific icon (newspaper for Papier,
       milk carton for Plastic/PMD, leaf for GFT, trashcan fallback) so
       the user can read at a glance what's coming when. */
    tile_t waste_big;
    make_tile(scr_root, 560, 20, 220, 200, LT_WASTE, tr("Afval", "Waste"), 0x88dd66,
              open_waste_screen, &waste_big);
    tile_waste = waste_big.tile;

    /* the pickup rows (tile_waste.c) */
    wst_tile_build(waste_big.tile, waste_big.title);

    /* Live Energy tile (replaces the old Humidity tile — humidity is now
       on the Heater bottom strip). Big live power on top, gas total below,
       today's kWh in the corner. */
    tile_t energy_t;
    make_tile(scr_root, 790, 20, 214, 130, LT_ENERGY, tr("Energie", "Energy"), 0xaa77ff,
              open_stats, &energy_t);
    tile_energy = energy_t.tile;
    rot_dots_attach(tile_energy, TILE_SLOT_ENERGY);
    lbl_title_slot[TILE_SLOT_ENERGY] = energy_t.title;
    slot_agenda[0] = make_slot_agenda(tile_energy, 0x4477cc);
    make_slot_text(tile_energy, 0);
    tile_slots_rot_set_hit(rot_hit);          /* a press on a rotating tile pauses the rotation */
    slot_waste[0]  = make_slot_waste(tile_energy, 0x1e3a24);
    slot_hue[0]    = make_slot_hue(tile_energy, energy_t.title, TILE_SLOT_ENERGY);
    slot_templogger[0] = make_slot_templogger(tile_energy);
    int ew = 214, eh = 130;
    const layout_tile_t * Len = layout_find(LT_ENERGY);
    if (Len && Len->visible) {
        int x, y;
        layout_cell_px(Len->col, Len->row, Len->w, Len->h, &x, &y, &ew, &eh);
        ew -= 8; eh -= 8;
    }
    /* the watts, gas, price and NILM labels (tile_energy.c); watts and gas also show an
     * app bound to this slot */
    et_tile_build(energy_t.tile, energy_t.title, ew, eh, &lbl_energy_w, &lbl_energy_gas);

    /* Vent tile — spinning fan in centre, manual +/- on the sides, live
       % above and rpm below the fan. Tap on the fan itself opens the remote
       (the buttons get their own click handlers so they don't bubble). */
    tile_t vent;
    make_tile(scr_root, 560, 230, 220, 200, LT_VENT, tr("Ventilatie", "Vent"), 0x66bbdd,
              (lv_event_cb_t)open_vent, &vent);
    tile_vent = vent.tile;
    rot_dots_attach(tile_vent, TILE_SLOT_VENT);
    lbl_title_slot[TILE_SLOT_VENT] = vent.title;
    slot_agenda[2] = make_slot_agenda(tile_vent, 0x4477cc);
    make_slot_text(tile_vent, 2);
    slot_waste[2]  = make_slot_waste(tile_vent, 0x1e3a24);
    slot_hue[2]    = make_slot_hue(tile_vent, vent.title, TILE_SLOT_VENT);
    slot_templogger[2] = make_slot_templogger(tile_vent);

    /* status line, fan, the four buttons, % / rpm line, offline label (tile_vent.c); the status
     * and % / rpm labels also show an app bound to this slot */
    vt_tile_build(vent.tile, vent.title, &lbl_boiler_state, &lbl_boiler_pressure);

    /* Family tile — Life360 locations for the two tracked people. Sits
     * between the shrunken Energy and Water tiles in the right column. */
    tile_t family_t;
    make_tile(scr_root, 790, 160, 214, 130, LT_FAMILY, tr("Familie", "Family"), 0xff8866,
              open_family_map, &family_t);
    tile_family = family_t.tile;
    rot_dots_attach(tile_family, TILE_SLOT_FAMILY);
    lbl_title_slot[TILE_SLOT_FAMILY] = family_t.title;
    slot_agenda[1] = make_slot_agenda(tile_family, 0x4477cc);
    make_slot_text(tile_family, 1);
    slot_waste[1]  = make_slot_waste(tile_family, 0x1e3a24);
    slot_hue[1]    = make_slot_hue(tile_family, family_t.title, TILE_SLOT_FAMILY);
    slot_templogger[1] = make_slot_templogger(tile_family);
    /* the three people (tile_family.c); A and B also show an app bound to this slot */
    fam_tile_build(family_t.tile, &lbl_life360_a, &lbl_life360_b);

    tile_t water_t;
    make_tile(scr_root, 790, 300, 214, 130, LT_WATER, tr("Water", "Water"), 0x44aaff, open_placeholder, &water_t);

    /* Custom-layout-only tiles: a news-summary panel and a calendar/agenda tile.
     * Created only in custom layout mode (make_tile positions/hides them from
     * the grid); content is filled in refresh_cb. */
    tile_t nt, ct;
    make_tile(scr_root, 0, 0, 200, 150, LT_NEWS_SUMMARY, tr("Nieuws", "News"), 0x6666aa, nw_tap, &nt);
    nw_sum_build(nt.tile);   /* headline summary (tile_news.c) */

    make_tile(scr_root, 0, 0, 200, 150, LT_CALENDAR, tr("Agenda", "Calendar"), 0x4477cc, on_slot_agenda_tap, &ct);
    agenda_tile_build(ct.tile, ct.title);

    /* Lights: a placeable button tile that opens the lights screen (the same
     * backend as the retractable side handle). Hidden until added in the editor. */
    tile_t lt;
    make_tile(scr_root, 0, 0, 200, 150, LT_LIGHTS, tr("Lampen en scenes", "Lights and scenes"), UI_TILE_LIGHTS, on_lights_tile, &lt);
    lv_obj_add_event_cb(lt.tile, on_lights_tile_longpress, LV_EVENT_LONG_PRESSED, NULL);
    lights_tile_fill(lt.tile);

    /* How many rows / columns fit (the same geometry make_tile used). */
    {
        int tw = 200, th = 150, visible = 0;
        const layout_tile_t * Ll = layout_find(LT_LIGHTS);
        if (Ll) {
            int tx, ty;
            layout_cell_px(Ll->col, Ll->row, Ll->w, Ll->h, &tx, &ty, &tw, &th);
            tw -= 8; th -= 8;
            visible = Ll->visible;
        }
        lights_tile_geometry(tw, th);
        int cap = tl_rows_fit * tl_max_cols;
        tl_set_capacity(visible ? (cap > TL_SLOTS ? TL_SLOTS : cap) : 2);
    }

    /* Sonos tile in custom layout */
    tile_t sonos_t;
    make_tile(scr_root, 0, 0, 200, 150, LT_SONOS, "Sonos", 0x2077a0, so_tile_tap, &sonos_t);
    so_tile_build(sonos_t.tile);   /* app value + subtitle (tile_sonos.c) */

    /* Smart plug tile in custom layout */
    tile_t sp_t;
    make_tile(scr_root, 0, 0, 200, 150, LT_SMARTPLUG, tr("Slimme stekker", "Smart plug"), 0x3fbf7f, sp_tile_tap, &sp_t);
    tile_smartplug = sp_t.tile;

    sp_tile_build(tile_smartplug, sp_t.title);   /* name, on/off button, watts (tile_smartplug.c) */

    /* Vastgepind tile: the HA devices flagged Home (tile_pinned.c) */
    if (layout_find(LT_PINNED)) {
        tile_t pn_t;
        make_tile(scr_root, 0, 0, 300, 200, LT_PINNED, tr("HA-favorieten", "HA favourites"), 0x4a6fa5, pn_tile_tap, &pn_t);
        tile_pinned = pn_t.tile;
        pn_tile_build(tile_pinned, pn_t.title);
    }

    /* Binnenklimaat tile (#56), stacked so it fits the 2x2 minimum:
     * humidity big + caption, then the air-quality word (coloured) and
     * CO2 / TVOC on one line. Not tappable (no detail screen). */
    tile_t cl_t;
    make_tile(scr_root, 0, 0, 200, 150, LT_CLIMATE, tr("Binnenklimaat", "Indoor climate"), 0x4fb3a9, NULL, &cl_t);
    tile_climate = cl_t.tile;

    cl_tile_build(tile_climate);   /* humidity, air quality, CO2 / TVOC (tile_climate.c) */

    /* Integratie tiles on the home page, built like the page-2 slots. */
    g_hs_count = 0;
    for (int li = 0; li < g_layout.count && g_hs_count < TILE_SLOT_HOME_N; li++) {
        const layout_tile_t * L = &g_layout.tiles[li];
        if (L->type != LT_SLOT || L->page != 0 || !L->visible) continue;
        int hx, hy, hw, hh;
        layout_cell_px(L->col, L->row, L->w, L->h, &hx, &hy, &hw, &hh);
        int k = g_hs_count++;
        tile_t s;
        make_tile(scr_root, hx + 4, hy + 4, hw - 8, hh - 8, LT_NONE, "", 0x778899, on_home_slot, &s);
        hs_tile[k] = s.tile;
        hs_title[k] = s.title;
        int horiz = hh - 8 < 110;
        hs_main[k] = lv_label_create(s.tile);
        ui_obj_set_style_text_color(hs_main[k], lv_color_hex(THEME_TEXT_DIM), 0);
        ui_obj_set_style_text_font(hs_main[k], SF(14), 0);
        ui_label_set_text(hs_main[k], tr(LV_SYMBOL_PLUS "  Tik om te koppelen", LV_SYMBOL_PLUS "  Tap to assign"));
        if (horiz) {
            ui_obj_align(hs_title[k], LV_ALIGN_LEFT_MID, 0, 0);
            ui_obj_align(hs_main[k],  LV_ALIGN_RIGHT_MID, -4, 0);
        } else {
            ui_obj_align(hs_main[k], LV_ALIGN_CENTER, 0, 0);
        }
        hs_sub[k] = lv_label_create(s.tile);
        ui_obj_set_style_text_color(hs_sub[k], lv_color_hex(THEME_TEXT_DIM), 0);
        ui_obj_set_style_text_font(hs_sub[k], SF(18), 0);
        ui_label_set_text(hs_sub[k], "");
        if (horiz) ui_obj_add_flag(hs_sub[k], LV_OBJ_FLAG_HIDDEN);
        else ui_obj_align(hs_sub[k], LV_ALIGN_BOTTOM_MID, 0, -4);
        lv_obj_add_event_cb(s.tile, on_page1_slot_longpress, LV_EVENT_LONG_PRESSED,
                            (void *)(intptr_t)(TILE_SLOT_HOME_0 + k));
        rot_dots_attach(s.tile, TILE_SLOT_HOME_0 + k);
    }

    /* Round thermostat tile: dial + knob, -/+; tap in the middle = thermostat screen */
    if (layout_find(LT_THERMO_DIAL)) {
        tile_t td_t;
        make_tile(scr_root, 0, 0, 300, 300, LT_THERMO_DIAL, tr("Thermostaat", "Thermostat"), 0x3b6fb0, NULL, &td_t);
        tile_tdial = td_t.tile;
        td_tile_build(tile_tdial, td_t.title, open_thermostat);
    }

    /* WiFi QR tile: tap = big QR, long press = settings */
    if (layout_find(LT_WIFIQR)) {
        tile_t wq_t;
        make_tile(scr_root, 0, 0, 200, 200, LT_WIFIQR, "WiFi", 0x2f8f6f, NULL, &wq_t);
        tile_wifiqr = wq_t.tile;
        wq_tile_build(tile_wifiqr, wq_t.title);
    }

    /* Radar tile: the Buienradar map, still or animated (Instellingen > Weer);
     * tap = the forecast screen with the full radar */
    if (layout_find(LT_RADAR)) {
        tile_t rd_t;
        make_tile(scr_root, 0, 0, 200, 200, LT_RADAR, "Radar", 0x3a77aa, open_forecast, &rd_t);
        tile_radar = rd_t.tile;
        radar_tile_fill(tile_radar, rd_t.title);
    }

    /* Camera tiles: the camera's picture (tile_camera.c); tap = full screen, after starting its stream in HA */
    for (int k = 0; k < CAM_MAX; k++) {
        if (!layout_find(cam_tile_type(k))) continue;
        tile_t cm_t;
        make_tile(scr_root, 0, 0, 200, 100, cam_tile_type(k), "Camera", 0x7a5c9e, open_camera, &cm_t);
        tile_camera[k] = cm_t.tile;
        if (cm_t.title) ui_obj_add_flag(cm_t.title, LV_OBJ_FLAG_HIDDEN);
        camtile_build(k, tile_camera[k], 0x7a5c9e);
    }

    /* "Weer nu" tile: outside temperature + icon, like the dim screen */
    if (layout_find(LT_WEATHER_NOW)) {
        tile_t wx_t;
        make_tile(scr_root, 0, 0, 200, 200, LT_WEATHER_NOW, wxn_tile_title(), 0x4488aa, open_forecast, &wx_t);
        tile_wxnow = wx_t.tile;
        wxn_tile_build(tile_wxnow, wx_t.title);   /* place + the weather block (tile_wxnow.c) */
    }

    /* "Energiestroom" tile: sun, grid, gas and EV around the house (tile_eflow.c) */
    if (layout_find(LT_ENERGYFLOW)) {
        tile_t ef_t;
        make_tile(scr_root, 0, 0, 200, 200, LT_ENERGYFLOW, tr("Energiestroom", "Energy flow"), 0xc9a227, open_eflow, &ef_t);
        tile_eflow = ef_t.tile;
        eflow_tile_build(tile_eflow, ef_t.title);
    }

    /* Homey flows tile: a button per chosen flow; long press = chooser */
    if (layout_find(LT_HOMEY_FLOWS)) {
        tile_t hf_t;
        make_tile(scr_root, 0, 0, 200, 150, LT_HOMEY_FLOWS, tr("Homey flows", "Homey flows"), UI_TILE_FLOWS, NULL, &hf_t);
        tile_hflows = hf_t.tile;
        tf_tile_build(tile_hflows, hf_t.title);
    }

    /* Klok Studio tile (#55): the face object is the tile; tap = full screen */
    const layout_tile_t * Lks = layout_find(LT_CLOCKSTUDIO);
    if (Lks) {
        int kx, ky, kw, kh;
        layout_cell_px(Lks->col, Lks->row, Lks->w, Lks->h, &kx, &ky, &kw, &kh);
        kx += 4; ky += 4; kw -= 8; kh -= 8;     /* inter-tile margin */
        tile_clockstudio = cs_create(scr_root, CS_HOME, CS_CTX_TILE, kx, ky, kw, kh);
        if (!Lks->visible || Lks->page != 0) ui_obj_add_flag(tile_clockstudio, LV_OBJ_FLAG_HIDDEN);
        ui_obj_add_flag(tile_clockstudio, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(tile_clockstudio, tile_click_wrapper, LV_EVENT_CLICKED, (void *)on_clockstudio_click);
    }
    tile_water = water_t.tile;
    rot_dots_attach(tile_water, TILE_SLOT_WATER);
    lbl_title_slot[TILE_SLOT_WATER] = water_t.title;
    slot_agenda[3] = make_slot_agenda(tile_water, 0x4477cc);
    make_slot_text(tile_water, 3);
    slot_waste[3]  = make_slot_waste(tile_water, 0x1e3a24);
    slot_hue[3]    = make_slot_hue(tile_water, water_t.title, TILE_SLOT_WATER);
    slot_templogger[3] = make_slot_templogger(tile_water);

    /* Long-press on any of the four right-column tiles → tile-slots picker.
     * Same modal as Settings → Tiles. Cheap to attach; the handler only
     * fires when LVGL's long-press timer expires (default 400 ms), so a
     * normal tap still routes through the existing CLICKED handler. */
    lv_obj_add_event_cb(tile_energy, on_tile_longpress, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)TILE_SLOT_ENERGY);
    lv_obj_add_event_cb(tile_family, on_tile_longpress, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)TILE_SLOT_FAMILY);
    lv_obj_add_event_cb(tile_vent,   on_tile_longpress, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)TILE_SLOT_VENT);
    lv_obj_add_event_cb(tile_water,  on_tile_longpress, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)TILE_SLOT_WATER);
    /* the big number, the flow line and the spinner (tile_water.c); the two labels also
     * show an app bound to this slot */
    wt_tile_build(water_t.tile, &lbl_inbox_main, &lbl_inbox_sub);

    /* ---- Page-1 tile overlay (revealed by swiping the tile zone left) ----
     * Four configurable slots; tapping one opens the tile-slots picker so the
     * user can map any integration onto it. Sits on top of the tile zone and
     * is hidden until paged in. */
    home_page1 = lv_obj_create(scr_root);
    ui_obj_set_style_border_width(home_page1, 0, 0);
    lv_obj_set_style_pad_all(home_page1, 0, 0);
    ui_obj_clear_flag(home_page1, LV_OBJ_FLAG_SCROLLABLE);
    /* Start hidden so a full-screen+opaque custom page 2 never paints over the
     * thermostat on first show (BUG 8). home_show_page(0) below re-asserts this,
     * but a custom page-2 tile that overlaps the left zone is visible during the
     * rest of screen build until then — hide it up-front. */
    ui_obj_add_flag(home_page1, LV_OBJ_FLAG_HIDDEN);
    {
        /* Custom layout: render page 2 as the user's grid of assignable slots,
         * full-screen + opaque so it cleanly covers the thermostat/weather when
         * paged in. Otherwise: the original right-zone 2x2 of fixed slots. */
        const layout_tile_t * p1t[TILE_SLOT_P1_N];
        int np1 = 0;
        for (int i = 0; i < g_layout.count && np1 < TILE_SLOT_P1_N; i++)
                if (g_layout.tiles[i].page == 1 && g_layout.tiles[i].visible)
                    p1t[np1++] = &g_layout.tiles[i];

        /* per-slot geometry + colour */
        int sx[TILE_SLOT_P1_N], sy[TILE_SLOT_P1_N], sw[TILE_SLOT_P1_N], sh[TILE_SLOT_P1_N];
        static const uint32_t CYC[6] = { 0x88dd66, 0xaa77ff, 0x66bbdd, 0xff8866, 0x44aaff, 0xddaa44 };

        if (np1 > 0) {                       /* custom page 2 */
            lv_obj_set_pos(home_page1, 0, 0);
            lv_obj_set_size(home_page1, LV_HOR_RES, LV_VER_RES);
            ui_obj_set_style_bg_color(home_page1, lv_color_hex(THEME_BG), 0);
            ui_obj_set_style_bg_opa(home_page1, LV_OPA_COVER, 0);
            g_p1_count = np1;
            for (int i = 0; i < np1; i++) {
                int x, y, w, h;
                layout_cell_px(p1t[i]->col, p1t[i]->row, p1t[i]->w, p1t[i]->h, &x, &y, &w, &h);
                sx[i] = x + 4; sy[i] = y + 4; sw[i] = w - 8; sh[i] = h - 8;
            }
        } else {                             /* default right-zone 2x2 */
            lv_obj_set_pos(home_page1, SX(556), SY(16));
            lv_obj_set_size(home_page1, SX(456), SY(418));
            ui_obj_set_style_bg_opa(home_page1, LV_OPA_TRANSP, 0);
            g_p1_count = 4;
            static const int dx[4] = { 4, 234, 4, 234 }, dy[4] = { 4, 4, 214, 214 };
            for (int i = 0; i < 4; i++) { sx[i] = SX(dx[i]); sy[i] = SY(dy[i]); sw[i] = SX(214); sh[i] = SY(196); }
        }

        for (int i = 0; i < g_p1_count; i++)
            make_slot_tile(home_page1, sx[i], sy[i], sw[i], sh[i], CYC[i % 6], on_page1_slot,
                           TILE_SLOT_P1_0 + i, &p1_title[i], &p1_main[i], &p1_sub[i]);
        add_page_edit_btn(home_page1, 1);
    }

    /* ---- Page-3 overlay (custom layout only): swipe left from page 2. Like a
     * custom page 2: full-screen, opaque, the user's grid of slot tiles. ---- */
    home_page2 = NULL;
    g_p3_count = 0;
    home_npages = 2;
    const layout_tile_t * p3t[TILE_SLOT_P3_N];
    for (int i = 0; i < g_layout.count && g_p3_count < TILE_SLOT_P3_N; i++)
        if (g_layout.tiles[i].page == 2 && g_layout.tiles[i].visible && g_layout.tiles[i].type == LT_SLOT)
            p3t[g_p3_count++] = &g_layout.tiles[i];
    int rain3 = 0;
    const layout_tile_t * Lr3 = layout_find(LT_RAINFALL);
    if (Lr3 && Lr3->page == 2 && Lr3->visible) rain3 = 1;
    const layout_tile_t * Le3 = layout_find(LT_ENERGYFLOW);       /* Energiestroom may live on page 3 too */
    if (Le3 && Le3->page == 2 && Le3->visible) rain3 = 1;
    for (int k = 0; k < CAM_MAX; k++) {                           /* and so may the cameras */
        const layout_tile_t * Lc3 = layout_find(cam_tile_type(k));
        if (Lc3 && Lc3->page == 2 && Lc3->visible) rain3 = 1;
    }
    if (g_p3_count > 0 || rain3) {
        home_page2 = lv_obj_create(scr_root);
        ui_obj_set_style_border_width(home_page2, 0, 0);
        lv_obj_set_style_pad_all(home_page2, 0, 0);
        ui_obj_clear_flag(home_page2, LV_OBJ_FLAG_SCROLLABLE);
        ui_obj_add_flag(home_page2, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(home_page2, 0, 0);
        lv_obj_set_size(home_page2, LV_HOR_RES, LV_VER_RES);
        ui_obj_set_style_bg_color(home_page2, lv_color_hex(THEME_BG), 0);
        ui_obj_set_style_bg_opa(home_page2, LV_OPA_COVER, 0);
        static const uint32_t CYC3[6] = { 0x44aaff, 0xddaa44, 0x88dd66, 0xaa77ff, 0x66bbdd, 0xff8866 };
        for (int i = 0; i < g_p3_count; i++) {
            int x, y, w, h;
            layout_cell_px(p3t[i]->col, p3t[i]->row, p3t[i]->w, p3t[i]->h, &x, &y, &w, &h);
            make_slot_tile(home_page2, x + 4, y + 4, w - 8, h - 8, CYC3[i % 6], on_page3_slot,
                           TILE_SLOT_P3_0 + i, &p3_title[i], &p3_main[i], &p3_sub[i]);
        }
        add_page_edit_btn(home_page2, 2);
        home_npages = 3;
    }

    /* Pagination dots, centred in the gap under the tile zone. */
    for (int i = 0; i < LAYOUT_PAGES; i++) home_dot[i] = NULL;
    home_pg_btn = home_pg_lbl = NULL;
    for (int i = 0; i < home_npages; i++) {
        /* As low as they go: the bottom-right corner, inside the forecast
         * strip right of its last column; drawn on top (home_set_dot). */
        home_dot[i] = lv_obj_create(scr_root);
        lv_obj_set_size(home_dot[i], 8, 8);
        lv_obj_set_pos(home_dot[i], LV_HOR_RES - SX(24) - (home_npages - 1 - i) * SX(16), LV_VER_RES - SY(16));
        ui_obj_clear_flag(home_dot[i], LV_OBJ_FLAG_CLICKABLE);   /* taps go to the tile underneath */
        lv_obj_set_style_radius(home_dot[i], LV_RADIUS_CIRCLE, 0);
        ui_obj_set_style_bg_color(home_dot[i], lv_color_hex(settings.home_light_mode ? 0x1e2838 : 0xffffff), 0);
        ui_obj_set_style_border_width(home_dot[i], 0, 0);
        ui_obj_clear_flag(home_dot[i], LV_OBJ_FLAG_SCROLLABLE);
    }
    if (home_npages > 1) {
        /* the page button: around the dots, the label left of them, centred on their line */
        const lv_font_t * pf = SF(14);
        int lh = lv_font_get_line_height(pf);
        int dots_left = SX(24) + (home_npages - 1) * SX(16);          /* from the right edge */
        int bw = dots_left + SX(56), bh = SY(40);
        home_pg_btn = lv_obj_create(scr_root);
        lv_obj_remove_style_all(home_pg_btn);
        lv_obj_set_size(home_pg_btn, bw, bh);
        lv_obj_align(home_pg_btn, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
        ui_obj_clear_flag(home_pg_btn, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_CHAIN);
        ui_obj_add_flag(home_pg_btn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(home_pg_btn, on_home_pg_btn, LV_EVENT_CLICKED, NULL);
        home_pg_lbl = lv_label_create(home_pg_btn);
        ui_obj_set_style_text_font(home_pg_lbl, pf, 0);
        ui_obj_set_style_text_color(home_pg_lbl, lv_color_hex(settings.home_light_mode ? 0x1e2838 : 0xffffff), 0);
        int dot_mid = SY(16) - 4;                                     /* the dots' centre above the bottom */
        lv_obj_align(home_pg_lbl, LV_ALIGN_BOTTOM_RIGHT, -(dots_left + SX(8)), -(dot_mid - lh / 2));
    }
    home_show_page(0);

    /* City header above the forecast — labels the strip and shows the
     * current outside temperature so the user immediately sees where the
     * data is coming from. Refreshed from settings.weather_location and
     * weather_state.current_temp by refresh_cb. */
    lbl_forecast_city = lv_label_create(scr_root);
    ui_obj_set_style_text_color(lbl_forecast_city, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_forecast_city, SF(18), 0);
    ui_label_set_text(lbl_forecast_city, settings.weather_location);
    /* Location sits BELOW the ticker, as the forecast's header line. Shifted
       right of x=22 to leave room for the night-moon glyph that precedes it. */
    ui_obj_align(lbl_forecast_city, LV_ALIGN_TOP_LEFT, 54, 457);

    /* News ticker: own box in its layout cell, or the full-width strip (tile_news.c) */
    nw_ticker_build(scr_root);

    /* --- Forecast band — fills the area below the upper-row tiles.
           5 day columns; each shows day label + min/max temp + a big
           weather icon. Shifted down 14 px to make room for the city
           header above; height shrunk to match so the bottom edge stays
           flush with the screen. --- */
    forecast_box = lv_obj_create(scr_root);
    tile_paint(forecast_box, 0x2f8fff);   /* weather: sky blue in Kleurrijk */
    lv_obj_set_style_radius(forecast_box, 12, 0);
    ui_obj_set_style_border_width(forecast_box, 0, 0);
    lv_obj_set_style_pad_all(forecast_box, 6, 0);
    ui_obj_clear_flag(forecast_box, LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_add_flag(forecast_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(forecast_box, open_forecast, LV_EVENT_CLICKED, NULL);

    /* Geometry: the native full-width bottom strip, unless a custom layout
     * places the forecast tile elsewhere — then take its grid rect and SCALE
     * the day-columns/icons/text to fit (so a half-screen forecast doesn't clip
     * its icons off the edge). The city header is anchored to the native strip,
     * so it's hidden whenever the forecast is grid-placed. */
    int fbx = SX(10), fby = SY(480), fbw = SX(1004), fbh = SY(116);
    int fc_show = 1;
    const layout_tile_t * Lf = layout_find(LT_FORECAST);
    if (!Lf || !Lf->visible) fc_show = 0;
    else {
        layout_cell_px(Lf->col, Lf->row, Lf->w, Lf->h, &fbx, &fby, &fbw, &fbh);
        fbx += 4; fby += 4; fbw -= 8; fbh -= 8;     /* small inter-tile gap */
        if (lbl_forecast_city) ui_obj_add_flag(lbl_forecast_city, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_set_size(forecast_box, fbw, fbh);
    lv_obj_set_pos(forecast_box, fbx, fby);
    if (!fc_show) {
        ui_obj_add_flag(forecast_box, LV_OBJ_FLAG_HIDDEN);
        if (lbl_forecast_city) ui_obj_add_flag(lbl_forecast_city, LV_OBJ_FLAG_HIDDEN);
    }
    {
        /* Scale relative to the native column (200x104 inside the strip); never
         * upscale, and floor at 0.30 so it stays legible at tiny sizes. */
        int pad = 6;
        int inner_w = fbw - 2 * pad; if (inner_w < WEATHER_FORECAST_DAYS * 16) inner_w = WEATHER_FORECAST_DAYS * 16;
        int inner_h = fbh - 2 * pad; if (inner_h < 36) inner_h = 36;
        int col_w = inner_w / WEATHER_FORECAST_DAYS;
        float sh = inner_h / 104.0f;
        float hscale = sh < 1.0f ? sh : 1.0f;
        if (hscale < 0.5f) hscale = 0.5f;

        /* One generic weather block per column (wxblock.c): it picks the font and
         * icon size from the column size, so the parts never overlap. */
        for (int i = 0; i < WEATHER_FORECAST_DAYS; i++)
            hb_blk[i] = wxb_create(forecast_box, i * col_w + 2, 0, col_w - 4, inner_h,
                                   WXB_AUTO, WXB_LIGHT | WXB_BUBBLE | WXB_TWOTONE);
        (void)hscale;
    }

    /* Bottom row removed entirely — the live W + today's gas now live
       on the Energy tile (tile_energy.c). Its old refs stay NULL, so
       legacy refresh writers no-op cleanly. */

    /* (Old narrow bottom-row Waste tile + its trash icon removed — the
       full-size Waste tile is placed by the layout.) */

    /* Settings + Inbox icons are placed at the absolute screen top-right
       (not inside the big tile) per the user's spec: the envelope and
       devices buttons below, the gear last of all; refresh_cb lines them
       up left of the gear. */
    /* Update-available banner — sits along the top edge, between the
     * left-side schedule controls and the right-side buttons. Hidden
     * by default; refresh_cb shows it when g_update_state.available
     * flips on. Tap opens a modal with release notes + install hint. */
    update_banner = lv_btn_create(scr_root);
    lv_obj_set_size(update_banner, 380, 36);
    ui_obj_align(update_banner, LV_ALIGN_TOP_MID, 0, 6);
    ui_obj_set_style_bg_color(update_banner, lv_color_hex(0x2e6e3a), 0);
    lv_obj_set_style_radius(update_banner, 8, 0);
    lv_obj_set_ext_click_area(update_banner, 8);
    lv_obj_add_event_cb(update_banner, on_update_banner_click,
                        LV_EVENT_CLICKED, NULL);
    update_banner_lbl = lv_label_create(update_banner);
    ui_obj_set_style_text_color(update_banner_lbl, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_text_font(update_banner_lbl, SF(18), 0);
    ui_label_set_text(update_banner_lbl, tr("Update beschikbaar", "Update available"));
    lv_obj_center(update_banner_lbl);
    ui_obj_add_flag(update_banner, LV_OBJ_FLAG_HIDDEN);

    /* The small green icon: what the bar becomes when the user closes the
     * Update screen; tap re-opens it. Sits left of the inbox envelope.
     * Hidden until then. */
    update_env_btn = lv_btn_create(scr_root);
    lv_obj_set_size(update_env_btn, 54, 54);   /* same size as the gear */
    ui_obj_align(update_env_btn, LV_ALIGN_TOP_RIGHT, -118, 4);
    ui_obj_set_style_bg_color(update_env_btn, lv_color_hex(0x2e6e3a), 0);
    lv_obj_set_style_radius(update_env_btn, 27, 0);
    lv_obj_set_ext_click_area(update_env_btn, 14);
    lv_obj_add_event_cb(update_env_btn, on_update_modal_open_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * uenv = lv_label_create(update_env_btn);
    ui_label_set_text(uenv, LV_SYMBOL_ENVELOPE);
    ui_obj_set_style_text_color(uenv, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_text_font(uenv, &lv_font_montserrat_24, 0);
    lv_obj_center(uenv);
    ui_obj_add_flag(update_env_btn, LV_OBJ_FLAG_HIDDEN);

    envelope_btn = lv_btn_create(scr_root);
    lv_obj_set_size(envelope_btn, 54, 54);   /* same size as the gear */
    ui_obj_align(envelope_btn, LV_ALIGN_TOP_RIGHT, -66, 4);
    ui_obj_set_style_bg_color(envelope_btn, lv_color_hex(settings.home_light_mode ? 0xd0d8e2 : THEME_BTN_ACCENT), 0);
    lv_obj_set_style_radius(envelope_btn, 27, 0);
    lv_obj_set_ext_click_area(envelope_btn, 14);
    lv_obj_add_event_cb(envelope_btn, open_inbox, LV_EVENT_CLICKED, NULL);
    lv_obj_t * env_lbl = lv_label_create(envelope_btn);
    ui_label_set_text(env_lbl, LV_SYMBOL_ENVELOPE);
    ui_obj_set_style_text_color(env_lbl, lv_color_hex(settings.home_light_mode ? 0x1e2838 : 0xffffff), 0);
    ui_obj_set_style_text_font(env_lbl, &lv_font_montserrat_24, 0);
    lv_obj_center(env_lbl);

    envelope_badge = ui_count_badge(scr_root);
    ui_obj_align(envelope_badge, LV_ALIGN_TOP_RIGHT, -60, 2);
    ui_obj_add_flag(envelope_btn, LV_OBJ_FLAG_HIDDEN);

    /* Devices button (#53) — replaces the old left-edge lights handle, which
     * overlapped the thermostat tile. Round button right next to the gear;
     * the envelope + update envelope shift one slot left while it shows
     * (see the refresh tick). Opens the Devices hub, like swipe-right. Not
     * created when a visible Verlichting (LT_LIGHTS) or Slimme stekker
     * (LT_SMARTPLUG) tile already leads to the hub. */
    const layout_tile_t * Llt = layout_find(LT_LIGHTS);
    const layout_tile_t * Lsp = layout_find(LT_SMARTPLUG);
    int have_lights_tile = (Llt && Llt->visible) || (Lsp && Lsp->visible);
    devices_btn = NULL;
    if (!have_lights_tile) {
        devices_btn = lv_btn_create(scr_root);
        lv_obj_set_size(devices_btn, 54, 54);   /* same size and top as the gear */
        ui_obj_align(devices_btn, LV_ALIGN_TOP_RIGHT, -66, 4);
        ui_obj_set_style_bg_color(devices_btn, lv_color_hex(settings.home_light_mode ? 0xd0d8e2 : THEME_BTN_ACCENT), 0);
        lv_obj_set_style_radius(devices_btn, 27, 0);
        lv_obj_set_ext_click_area(devices_btn, 14);
        lv_obj_add_event_cb(devices_btn, on_devices_btn, LV_EVENT_CLICKED, NULL);
        lv_obj_t * dl = lv_label_create(devices_btn);
        ui_label_set_text(dl, LV_SYMBOL_CHARGE);
        ui_obj_set_style_text_color(dl, lv_color_hex(settings.home_light_mode ? 0xd97706 : 0xffe08a), 0);
        ui_obj_set_style_text_font(dl, &lv_font_montserrat_24, 0);
        lv_obj_center(dl);
        ui_obj_add_flag(devices_btn, LV_OBJ_FLAG_HIDDEN);   /* refresh shows it once a backend is up */
    }

    /* --- Buienradar rain forecast tile (LT_RAINFALL) --- */
    int rtx = SX(20), rty = SY(20), rtw = SX(330), rth = SY(180);
    int rt_show = 0;
    const layout_tile_t * Lr = layout_find(LT_RAINFALL);
    lv_obj_t * rain_parent = (Lr && Lr->page == 1) ? home_page1
                           : (Lr && Lr->page == 2 && home_page2) ? home_page2 : scr_root;
    if (Lr && Lr->visible) {
        layout_cell_px(Lr->col, Lr->row, Lr->w, Lr->h, &rtx, &rty, &rtw, &rth);
        rtx += 4; rty += 4; rtw -= 8; rth -= 8;
        rt_show = 1;
    }
    tile_rain = lv_obj_create(rain_parent);
    lv_obj_set_size(tile_rain, rtw, rth);
    lv_obj_set_pos(tile_rain, rtx, rty);
    tile_paint(tile_rain, 0x2fb5d8);
    ui_obj_set_style_border_width(tile_rain, 0, 0);
    lv_obj_set_style_radius(tile_rain, 18, 0);
    lv_obj_set_style_pad_all(tile_rain, 0, 0);
    ui_obj_clear_flag(tile_rain, LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_add_flag(tile_rain, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(tile_rain, open_forecast, LV_EVENT_CLICKED, NULL);
    if (!rt_show) ui_obj_add_flag(tile_rain, LV_OBJ_FLAG_HIDDEN);

    /* Energiestroom and the cameras on page 2 or 3: they were built on the screen (before the page overlays
     * exist); move them onto their page, at the same place (the overlays cover the whole screen),
     * under the page's pencil. */
    for (int k = -1; k < CAM_MAX; k++) {
        const layout_tile_t * Le = layout_find(k < 0 ? LT_ENERGYFLOW : cam_tile_type(k));
        lv_obj_t * t = k < 0 ? tile_eflow : tile_camera[k];
        lv_obj_t * ep = !t || !Le ? NULL
                      : Le->page == 1 ? home_page1 : (Le->page == 2 ? home_page2 : NULL);
        if (ep) {
            lv_obj_set_parent(t, ep);
            if (Le->page < LAYOUT_PAGES && page_edit_btn[Le->page]) lv_obj_move_foreground(page_edit_btn[Le->page]);
        }
    }

    /* The rain block fills the card, a few px in from the rounded corners. It is not clickable,
     * so a tap on it opens the weather screen (the tile's own click). */
    int rin = SX(6);
    rain_rg = rg_create(tile_rain, rtw - 2 * rin, rth - 2 * rin, RG_HEADER);
    lv_obj_set_pos(rg_obj(rain_rg), rin, rin);
    rg_set_bg(rain_rg, THEME_CARD_BG);

    /* One button in the top right corner that switches the view: "24u" while the 3 hours are on show,
     * "3u" while the 24 hours are (two buttons ran into the tile's text on a small tile). Big enough
     * for a finger (they were 42 x 24 px), with a touch margin into the free corner. Only when the tile
     * is wide enough to keep its title beside it; a narrow tile shows the 3 hours (a tap still opens
     * the weather screen with both). */
    rain_btn = NULL;
    if (rtw >= SX(200)) {
        int bw = SX(52) < 46 ? 46 : SX(52), bh = SY(34) < 30 ? 30 : SY(34);
        lv_obj_t * b = lv_btn_create(tile_rain);
        lv_obj_set_size(b, bw, bh);
        lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -rin, rin + SY(4));
        lv_obj_set_style_radius(b, 6, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_ext_click_area(b, SX(6));
        lv_obj_add_event_cb(b, on_rain_toggle, LV_EVENT_CLICKED, NULL);
        lv_obj_t * bl = lv_label_create(b);
        ui_obj_set_style_text_font(bl, SF(13), 0);
        lv_obj_center(bl);
        rain_btn = b;
        rg_reserve_corner(rain_rg, bw + SX(4), SY(4) + bh + SY(2));
    } else {
        rain_mode_24h = 0;
    }
    update_rain_tile_ui();

    /* Gear in the very top-right corner of the screen. */
    lv_coord_t gear_sz = 54;
    lv_obj_t * gear = lv_btn_create(scr_root);
    lv_obj_set_size(gear, gear_sz, gear_sz);
    ui_obj_align(gear, LV_ALIGN_TOP_RIGHT, -6, 4);
    ui_obj_set_style_bg_color(gear, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(gear, gear_sz / 2, 0);
    lv_obj_set_ext_click_area(gear, 25);
    lv_obj_add_event_cb(gear, open_settings, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(gear, on_gear_longpress, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_t * gear_lbl = lv_label_create(gear);
    ui_label_set_text(gear_lbl, LV_SYMBOL_SETTINGS);
    ui_obj_set_style_text_color(gear_lbl, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(gear_lbl, &lv_font_montserrat_24, 0);
    lv_obj_center(gear_lbl);

    /* Ensure gear is always in the foreground so nothing intercepts touches */
    lv_obj_move_foreground(gear);
    gear_badge = ui_count_badge(scr_root);
    ui_obj_align(gear_badge, LV_ALIGN_TOP_RIGHT, -2, 2);
    home_set_dot(home_tile_page);   /* the page dots over every tile built after them */

    if (!refresh_timer) refresh_timer = lv_timer_create(refresh_cb, 500, NULL);
    return scr_root;
}

void screen_home_destroy(void) {
    if (scr_root) {
        if (refresh_timer) { lv_timer_del(refresh_timer); refresh_timer = NULL; }
        fam_map_stop_timer();
        lv_obj_t * s = scr_root;
        scr_root = NULL;
        ck_tile_forget();
        lbl_t_temp = NULL;
        lbl_t_temp_unit = NULL;
        lbl_t_setpoint = NULL;
        lbl_t_burner = NULL;
        lbl_t_pressure = NULL;
        lbl_t_humidity = NULL;
        lbl_t_ppm = NULL;
        lbl_t_tvoc = NULL;
        lbl_t_aq = NULL;
        wst_tile_forget();
        pressure_banner = NULL;
        pressure_banner_lbl = NULL;
        rt_hvac_banner = NULL;
        lbl_t_program = NULL;
        tile_btn_mode_manual  = NULL;
        tile_btn_mode_program = NULL;
        for (int i = 0; i < 4; i++) tile_btn_preset[i] = NULL;
        tile_img_flame = NULL;
        tile_img_faucet = NULL;
        tile_img_drop = NULL;
        tile_img_water = NULL;
        tile_lbl_water = NULL;
        tile_lights_lbl_default = NULL;
        memset(tl_rows, 0, sizeof tl_rows);
        for (int i = 0; i < TL_SLOTS; i++) tl_rows[i].slot = -1;
        /* the dim popup is a child of this screen: deleted with it */
        tl_pop = tl_pop_slider = tl_pop_val = tl_pop_sw = NULL;
        tl_pop_slot = -1;
        tile_smartplug = NULL;
        sp_tile_forget();
        tile_pinned = NULL;
        pn_tile_forget();
        tile_climate = NULL;
        tile_clockstudio = NULL;
        tile_hflows = NULL;
        tile_tdial = NULL;
        tile_wifiqr = NULL;
        tile_radar = NULL;
        memset(tile_camera, 0, sizeof tile_camera); camtile_forget();
        tile_wxnow = NULL; wxn_tile_forget();
        tile_eflow = NULL; eflow_tile_forget();
        wq_tile_forget();
        for (int k = 0; k < TILE_SLOT_HOME_N; k++) hs_tile[k] = hs_title[k] = hs_main[k] = hs_sub[k] = NULL;
        g_hs_count = 0;
        cl_tile_forget();
        nw_forget();
        tile_cal_dates = NULL;
        tile_cal_times = NULL;
        tile_cal_titles = NULL;
        lbl_inbox_main = NULL;
        lbl_inbox_sub = NULL;
        wt_tile_forget();
        fam_tile_forget();
        et_tile_forget();
        forecast_box = NULL;
        for (int i = 0; i < WEATHER_FORECAST_DAYS; i++) {
            hb_blk[i] = NULL;
        }
        envelope_btn = NULL;
        envelope_badge = NULL;
        update_banner = NULL;
        update_banner_lbl = NULL;
        update_env_btn = NULL;
        gear_badge = NULL;
        lbl_forecast_city = NULL;
        lbl_life360_a = NULL;
        lbl_life360_b = NULL;
        tile_waste = NULL;
        tile_energy = NULL;
        memset(rot_dot, 0, sizeof rot_dot);      /* the tiles (and their dots) are gone */
        memset(rot_tile, 0, sizeof rot_tile);
        memset(slot_text, 0, sizeof slot_text);
        tile_vent = NULL;
        vt_tile_forget();
        lbl_boiler_state = NULL;
        lbl_boiler_pressure = NULL;
        tile_family = NULL;
        tile_water = NULL;
        for (int i = 0; i < 4; i++) {
            /* The view structs are calloc'd; their widgets die with scr_root
             * below, the structs used to leak on every home rebuild. */
            free(slot_agenda[i]);
            free(slot_templogger[i]);
            free(slot_hue[i]);
            slot_hue[i] = NULL;
            slot_agenda[i] = NULL;
            slot_waste[i] = NULL;
            slot_templogger[i] = NULL;
            lbl_title_slot[i] = NULL;
        }
        so_tile_forget();
        home_page1 = NULL;
        home_page2 = NULL;
        for (int k = 0; k < LAYOUT_PAGES; k++) home_dot[k] = page_edit_btn[k] = NULL;
        for (int k = 0; k < TILE_SLOT_P1_N; k++) p1_title[k] = p1_main[k] = p1_sub[k] = NULL;
        for (int k = 0; k < TILE_SLOT_P3_N; k++) p3_title[k] = p3_main[k] = p3_sub[k] = NULL;
        g_p1_count = 0;
        g_p3_count = 0;
        home_npages = 2;
        devices_btn = NULL;
        tile_rain = NULL;
        rain_rg = NULL;
        rain_btn = NULL;
        if (s == lv_scr_act()) {
            /* Park on one reusable blank screen while home is rebuilt (a new
             * blank per rebuild used to leak, one per theme/mode toggle). */
            static lv_obj_t * s_blank = NULL;
            if (!s_blank) s_blank = lv_obj_create(NULL);
            lv_scr_load(s_blank);
            lv_obj_del(s);
        } else {
            lv_obj_del(s);
        }
    }
}
