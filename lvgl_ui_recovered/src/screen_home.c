/*
 * Home screen — tile grid matching qt-gui's layout.
 * Big thermostat tile top-left (240*2+gap = 500 wide, 220*2+gap = 460 tall).
 * Smaller tiles laid out 4 per row to its right and below.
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
#ifdef WASM_BUILD
#  include <emscripten.h>   /* EM_ASM (Life360 map JS-fetch path) */
#endif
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

/* Clock / thermostat tile widgets — updated by refresh timer */
static lv_obj_t * lbl_t_clock_h = NULL;
static lv_obj_t * lbl_t_clock_colon = NULL;   /* pulsing ":" overlay */
static lv_obj_t * lbl_t_clock_m = NULL;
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
static lv_obj_t * lbl_t_date;
static lv_obj_t * lbl_t_aq;
static lv_obj_t * lbl_waste_date;
static lv_obj_t * lbl_waste_type;
static lv_obj_t * lbl_waste_date_2;
static lv_obj_t * lbl_waste_type_2;
static lv_obj_t * lbl_waste_date_3 = NULL;
static lv_obj_t * lbl_waste_type_3 = NULL;
static lv_obj_t * waste_icon_1;
static lv_obj_t * waste_icon_2;
static lv_obj_t * waste_icon_3 = NULL;
/* Pressure-warning banner — covers the top of the Heater tile when the
 * boiler's CH water pressure falls into the "low" / "very low" zones.
 * Hidden when pressure is OK or unknown. */
static lv_obj_t * pressure_banner = NULL;
static lv_obj_t * pressure_banner_lbl = NULL;
/* "Verwarming staat uit in ReToon" (retoon_hvac_ui.h), over the top of the
 * Heater tile like the pressure banner; ReToon only. */
static lv_obj_t * rt_hvac_banner = NULL;
static lv_obj_t * lbl_t_program;     /* small "Home (temp)" hint under buttons */
/* Mode toggle on the heater tile — two side-by-side buttons. Manual taps
 * to permanent hold; Program taps to resume schedule. Active mode gets a
 * white border so the user can read state at a glance. */
static lv_obj_t * tile_btn_mode_manual  = NULL;
static lv_obj_t * tile_btn_mode_program = NULL;
/* Four small one-tap preset buttons sitting just below the mode toggle —
 * Comfort / Home / Sleep / Away. Each fires thermostat_set_program(N) so the
 * Toon jumps straight to that preset (and the schedule keeps progressing
 * from there). Active preset gets a white border. */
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
static char       g_current_rot_id[48] = "";

/* Smart plug tile (LT_SMARTPLUG) */
static lv_obj_t * tile_smartplug = NULL;
static lv_obj_t * lbl_lt_sp_name = NULL;
static lv_obj_t * btn_lt_sp_toggle = NULL;
static lv_obj_t * lbl_lt_sp_toggle = NULL;
static lv_obj_t * lbl_lt_sp_power = NULL;

/* Binnenklimaat tile (LT_CLIMATE, #56): the Toon 2's own humidity + CO2/TVOC
 * sensor (toon_state.humidity / eco2 / tvoc). */
static lv_obj_t * tile_climate = NULL;
static lv_obj_t * tile_clockstudio = NULL;
static lv_obj_t * tile_hflows = NULL;
static lv_obj_t * tile_wifiqr = NULL;        /* WiFi QR (LT_WIFIQR, tile_wifiqr.c) */
static lv_obj_t * tile_radar = NULL;         /* Radar (LT_RADAR, radar_view.c) */
static lv_obj_t * tile_camera = NULL;        /* Camera (LT_CAMERA): ha_doorbell_open() */
static lv_obj_t * tile_tdial = NULL;         /* round thermostat (LT_THERMO_DIAL, tile_dial.c) */        /* Homey flows (LT_HOMEY_FLOWS, tile_flows.c) */   /* Klok Studio (LT_CLOCKSTUDIO, #55) */
static void on_clockstudio_click(lv_event_t * e) { (void)e; cs_open_fullscreen(); }
static lv_obj_t * lbl_cl_hum = NULL;       /* big "45%" */
/* "Weer nu" tile (LT_WEATHER_NOW): the dim screen's outside-temperature
 * block on the home screen. Big temperature with the weather icon next to
 * it, the Buienradar description under it; tap = weather screen. */
static lv_obj_t * tile_wxnow = NULL;
static wxn_t * wxn_blk = NULL;               /* the "Weer nu" block (wxblock.c) */
static lv_obj_t * wxn_title = NULL;         /* the place from the weather settings */
static char wxn_title_txt[48];             /* what it was set to (a "..." changes the label text) */
static const char * wxnow_title(void) {
    return settings.weather_location[0] ? settings.weather_location : tr("Buiten", "Outside");
}
/* The place as the tile title: the normal title font, smaller (16, 14) for
 * a long name, and only then cut off with "..." on one line. */
static void wxnow_title_set(void) {
    if (!wxn_title || !tile_wxnow) return;
    const char * t = wxnow_title();
    lv_coord_t w = lv_obj_get_content_width(tile_wxnow);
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
static lv_obj_t * lbl_cl_quality = NULL;   /* air-quality word, coloured */
static lv_obj_t * lbl_cl_air = NULL;       /* "CO2 650  TVOC 120" */
static int        cl_wide = 0;             /* tile wide enough for "Lucht: Goed" */

/* Bottom-row labels (Energy/Weather/Waste) — updated by refresh_cb */
static lv_obj_t * lbl_bot_energy;
static lv_obj_t * lbl_bot_weather;
static lv_obj_t * lbl_bot_waste;
static lv_obj_t * lbl_inbox_main;
static lv_obj_t * lbl_inbox_sub;
static lv_obj_t * water_spinner;
static lv_obj_t * forecast_box;
static lv_obj_t * lbl_outside_main;
static lv_obj_t * lbl_outside_sub;
static wxb_t * hb_blk[WEATHER_FORECAST_DAYS];   /* the forecast band: one weather block per column */
static lv_obj_t * envelope_btn;
static lv_obj_t * envelope_badge;
static lv_obj_t * envelope_badge_lbl;
static lv_obj_t * lbl_forecast_city = NULL;
static lv_obj_t * lbl_life360_a = NULL;
static lv_obj_t * lbl_life360_b = NULL;
static lv_obj_t * lbl_life360_c = NULL;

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

/* Whole-tile pointers so refresh_cb can flip their offline labels or
 * hide them entirely based on the matching enable_* flag +
 * settings.hide_offline_tiles. NULL until the screen is built. */
static lv_obj_t * tile_water    = NULL;
static lv_obj_t * tile_family   = NULL;
static lv_obj_t * tile_vent     = NULL;
static lv_obj_t * tile_energy   = NULL;
static lv_obj_t * tile_waste    = NULL;
/* Custom-layout-only info tiles (content labels; NULL unless created). */
static lv_obj_t * tile_news_sum_lbl = NULL;
static lv_obj_t * tile_cal_dates    = NULL;
static lv_obj_t * tile_cal_times    = NULL;
static lv_obj_t * tile_cal_titles   = NULL;
static lv_obj_t * tile_cal_title    = NULL;   /* the "Agenda" title of the tile */
/* Buienradar rain forecast tile (LT_RAINFALL) */
static lv_obj_t * tile_rain         = NULL;
static lv_obj_t * rain_lbl_title    = NULL;
static lv_obj_t * rain_lbl_summary  = NULL;
static lv_obj_t * rain_lbl_empty    = NULL;
static lv_obj_t * rain_thresh_lbl[3] = {0};
static lv_obj_t * rain_btn_3h       = NULL;
static lv_obj_t * rain_btn_24h      = NULL;
static lv_obj_t * rain_chart        = NULL;
static lv_chart_series_t * rain_ser = NULL;
static lv_obj_t * rain_lbl_times[5] = {0};
static int rain_mode_24h            = 0;
static int s_rain_compact           = 0;
static lv_obj_t * devices_btn       = NULL;   /* top-right, opens the Devices hub */

/* Swipeable tile pages. The five built-in tiles (Waste/Energy/Vent/Family/
 * Water) are "page 0". Swiping left in the tile zone reveals page 1 — an
 * overlay with extra configurable slots — and swiping right returns. We keep
 * page 0 absolutely positioned and just toggle visibility (no reparenting). */
static lv_obj_t * home_page1      = NULL;   /* page-1 overlay container */
static lv_obj_t * home_page2      = NULL;   /* page-2 overlay ("Pagina 3"), custom layout only */
static lv_obj_t * home_dot[LAYOUT_PAGES] = {0};   /* pagination dots */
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

/* RSS news ticker (above the forecast). Tap → headline list; tapping a headline
 * shows its article summary (from the RSS body) in the reading pane. */
static lv_obj_t * news_ticker    = NULL;
static char       news_last_first[NEWS_TITLE_MAX] = "";
static int        news_last_nn   = 0;
static lv_obj_t * news_box       = NULL;
static lv_obj_t * news_modal     = NULL;
static lv_obj_t * map_modal      = NULL;
static void map_forget(void);
static lv_obj_t * news_pane      = NULL;   /* scrollable right reading pane */
static lv_obj_t * news_body_lbl  = NULL;   /* reading pane article text */
static lv_obj_t * news_body_title = NULL;
static lv_obj_t * news_list      = NULL;   /* collapsible per-feed headline list */
static bool       news_collapsed[NEWS_MAX_FEEDS];  /* per-feed collapse state */
static int        news_modal_seq = -1;     /* last news_seq() rendered in news_modal */
static int        news_had_items = 0;      /* whether news_modal had items on last render */
static void news_list_rebuild(void);
static void news_show_body(int i);
/* Small banner at the top of the home screen — shown when the update
 * checker finds a newer freetoon-lvgl release. Tapping it opens a modal
 * with the release notes + the one-line install command. */
static lv_obj_t * update_banner     = NULL;
static lv_obj_t * update_banner_lbl = NULL;
static lv_obj_t * update_env_btn   = NULL; /* minimized-update envelope (top-right) */

/* Smaller tile widgets */
static lv_obj_t * lbl_humid_val;       /* removed widget — kept as NULL for old refs */
static lv_obj_t * lbl_energy_w;
static lv_obj_t * lbl_energy_gas;
static lv_obj_t * lbl_energy_today;
static int        g_energy_w_y;      /* the watts' y offset from the tile centre */
static int        g_energy_w_h;      /* line height of the watts' font, px */
static lv_obj_t * lbl_nilm_event = NULL;
static lv_obj_t * lbl_boiler_state;
static lv_obj_t * lbl_boiler_pressure;
static lv_obj_t * vent_fan_img = NULL;
/* Ventilation tile too narrow for two 60 px buttons side by side (a Toon 1
 * tile): buttons as wide as fits, no fan icon (the % / rpm line stays). */ 
static int vent_narrow = 0;
static lv_obj_t * lbl_vent_offline = NULL;
static int        vent_anim_period_ms = -1;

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

/* Generic tile: w x h pixels, given title, optional click handler.
 * `ltype` is the layout_tile_type_t for this tile; when custom_layout_enabled
 * is set, the position/size/visibility come from the grid layout instead of
 * the passed x/y/w/h (a tile absent from the layout is created hidden). When
 * the flag is off, x/y/w/h are used verbatim — original behaviour unchanged. */
static void make_tile(lv_obj_t * parent, int x, int y, int w, int h, int ltype,
                      const char * title, uint32_t accent_color,
                      lv_event_cb_t click_cb, tile_t * out) {
    int start_hidden = 0;
    if (settings.custom_layout_enabled && ltype != LT_NONE) {
        const layout_tile_t * L = layout_find(ltype);
        if (L) {
            layout_cell_px(L->col, L->row, L->w, L->h, &x, &y, &w, &h);
            x += 4; y += 4; w -= 8; h -= 8;     /* inter-tile margin */
            if (!L->visible) start_hidden = 1;
        } else {
            start_hidden = 1;   /* not in the user's layout → don't show */
        }
    }
    lv_obj_t * t = lv_obj_create(parent);
    lv_obj_set_size(t, w, h);
    lv_obj_set_pos(t, x, y);
    if (start_hidden) ui_obj_add_flag(t, LV_OBJ_FLAG_HIDDEN);
    ui_obj_set_style_bg_color(t, lv_color_hex(THEME_CARD_BG), 0);
    ui_obj_set_style_border_width(t, 0, 0);
    lv_obj_set_style_radius(t, 14, 0);
    lv_obj_set_style_pad_all(t, 10, 0);
    ui_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE);
    if (click_cb) {
        ui_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(t, tile_click_wrapper, LV_EVENT_CLICKED, (void *)click_cb);
    }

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
    ui_obj_set_style_text_color(lbl_title, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_title, SF(18), 0);
    ui_label_set_text(lbl_title, title);
    ui_obj_align(lbl_title, LV_ALIGN_TOP_LEFT, 0, 14);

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

/* Direct preset tap on one of the four pill-side buttons. */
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
    (void)e;
    screen_settings_open_tile_slots_modal();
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

/* Forward-declared here because on_vent_mode (next) writes to it but the
 * full set of vent statics below also references it from the timer handler.
 * See the 90-s window logic in refresh_cb's src_tag branch. */
static uint32_t   vent_local_press_ms = 0;

/* The remaining corner buttons send virtual-remote commands directly.
 * user_data is a literal C string (low/high/auto). The async send keeps
 * the LVGL event loop snappy — the HTTP roundtrip used to block ~1 s. */
static void on_vent_mode(lv_event_t * e) {
    const char * cmd = (const char *)lv_event_get_user_data(e);
    /* via Homey the Auto button is "Uit" ("auto" itself = cancel a timer) */
    if (cmd && !strcmp(cmd, "auto") && vent_homey_active()) cmd = "off";
    if (cmd) {
        vent_local_press_ms = lv_tick_get();
        vent_send_vremote_async(cmd);
    }
}

/* Low/High are back as discrete corner buttons; the switch flip-flopped
 * on each refresh when sync'd to fan_info, and "Auto" / "Timer" don't map
 * onto a 2-position toggle anyway. The buttons reuse on_vent_mode with
 * cmd="low" / "high". */

/* --- Pinned device quick-tiles (home bottom-left) ---------------------------
 * Any device flagged pin_home in the device manager appears as a compact
 * strip here: covers get Open/Stop/Close + a position slider, lights an
 * On/Off toggle + brightness slider, switches an On/Off toggle, scripts/
 * scenes a Run button. State is refreshed from ha_devices[] in refresh_cb.
 * Replaces the old fixed curtain + blinds tiles (covers are now just pinned
 * cover devices, configurable in Settings -> Devices). */
#define HOME_PIN_MAX 3
/* A pinned tile is bound to its device by entity_id, not by position in
 * ha_devices[]: ha_device_remove() shifts that array and the home screen is
 * not rebuilt, so an index made the tile show (and toggle!) a different
 * entity after a device above it was removed. Event user data is the tile's
 * own slot in home_pins[]; the device is looked up on every use. */
typedef struct {
    char       entity[64];  /* ha_devices[].entity_id this tile controls */
    char       name[48];    /* shown if the device has been removed */
    lv_obj_t * tile;
    lv_obj_t * lbl;         /* "<name>  <state>" */
    lv_obj_t * slider;      /* cover position / light brightness, or NULL */
    lv_obj_t * btn;         /* light/switch toggle or script Run, or NULL */
    lv_obj_t * btn_lbl;
} home_pin_t;
static home_pin_t home_pins[HOME_PIN_MAX];
static int        home_pin_count = 0;

/* Current ha_devices[] index of pinned tile `slot`, or -1 if gone. */
static int pin_dev(int slot) {
    if (slot < 0 || slot >= home_pin_count || !home_pins[slot].entity[0]) return -1;
    for (int i = 0; i < ha_device_count; i++)
        if (strcmp(ha_devices[i].entity_id, home_pins[slot].entity) == 0) return i;
    return -1;
}
static int pin_ev_idx(lv_event_t * e) { return pin_dev((int)(intptr_t)lv_event_get_user_data(e)); }
static void on_pin_open (lv_event_t * e) { int i = pin_ev_idx(e); if (i>=0 && i<ha_device_count) ha_device_cover_async(ha_devices[i].entity_id, "open");  }
static void on_pin_stop (lv_event_t * e) { int i = pin_ev_idx(e); if (i>=0 && i<ha_device_count) ha_device_cover_async(ha_devices[i].entity_id, "stop");  }
static void on_pin_close(lv_event_t * e) { int i = pin_ev_idx(e); if (i>=0 && i<ha_device_count) ha_device_cover_async(ha_devices[i].entity_id, "close"); }
static void on_pin_toggle(lv_event_t * e) { int i = pin_ev_idx(e); if (i>=0 && i<ha_device_count) ha_device_toggle_async(ha_devices[i].type, ha_devices[i].entity_id); }
static void on_pin_run(lv_event_t * e) { int i = pin_ev_idx(e); if (i>=0 && i<ha_device_count) ha_device_run_async(ha_devices[i].type, ha_devices[i].entity_id); }
static void on_pin_pos(lv_event_t * e) {
    int i = pin_ev_idx(e);
    if (i < 0 || i >= ha_device_count) return;
    int v = lv_slider_get_value(lv_event_get_target(e));
    if (ha_devices[i].type == HADEV_LIGHT) ha_light_set_brightness_async(ha_devices[i].entity_id, v);
    else                                   ha_cover_set_position_async(ha_devices[i].entity_id, v);
}

/* Build one pinned tile at row `slot` (0-based) for ha_devices[dev_idx]. */
static void build_pin_tile(lv_obj_t * parent, int dev_idx, int slot) {
    if (home_pin_count >= HOME_PIN_MAX) return;
    ha_device_t * D = &ha_devices[dev_idx];
    home_pin_t * P = &home_pins[home_pin_count];
    memset(P, 0, sizeof *P);
    snprintf(P->entity, sizeof P->entity, "%s", D->entity_id);
    snprintf(P->name, sizeof P->name, "%s", D->name);
    /* Event user data: this tile's slot, resolved to a device via pin_dev(). */
    void * ud = (void *)(intptr_t)home_pin_count;

    lv_obj_t * t = lv_obj_create(parent);
    P->tile = t;
    lv_obj_set_size(t, 520, 44);
    lv_obj_set_pos(t, 20, 386 + slot * 48);
    ui_obj_set_style_bg_color(t, lv_color_hex(THEME_CARD_BG), 0);
    ui_obj_set_style_border_width(t, 0, 0);
    lv_obj_set_style_radius(t, 12, 0);
    lv_obj_set_style_pad_all(t, 6, 0);
    ui_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE);

    P->lbl = lv_label_create(t);
    ui_obj_set_style_text_color(P->lbl, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(P->lbl, SF(14), 0);
    ui_label_set_text(P->lbl, D->name);
    ui_obj_align(P->lbl, LV_ALIGN_TOP_LEFT, 8, 2);

    if (D->type == HADEV_COVER || D->type == HADEV_LIGHT) {
        P->slider = lv_slider_create(t);
        lv_obj_set_size(P->slider, 240, 6);
        ui_obj_align(P->slider, LV_ALIGN_BOTTOM_LEFT, 8, -4);
        lv_slider_set_range(P->slider, 0, 100);
        lv_slider_set_value(P->slider, 0, LV_ANIM_OFF);
        ui_obj_set_style_bg_color(P->slider, lv_color_hex(0x223344), LV_PART_MAIN);
        ui_obj_set_style_bg_color(P->slider,
            lv_color_hex(THEME_ACCENT_BLUE), LV_PART_INDICATOR);   /* lights + covers, as on the Lights screen */
        lv_obj_remove_style(P->slider, NULL, LV_PART_KNOB);
        lv_obj_add_event_cb(P->slider, on_pin_pos, LV_EVENT_RELEASED, ud);
    }

    if (D->type == HADEV_COVER) {
        struct { const char * txt; uint32_t col; lv_event_cb_t cb; int x; } cb[] = {
            { tr("Open", "Open"),    0x2e6e3a, on_pin_open, -156 },
            { tr("Stop", "Stop"),    0x6a5424, on_pin_stop,  -82 },
            { tr("Dicht", "Close"),  0x6e3a3a, on_pin_close,  -8 },
        };
        for (size_t i = 0; i < 3; i++) {
            lv_obj_t * b = lv_btn_create(t);
            lv_obj_set_size(b, 70, 32);
            ui_obj_align(b, LV_ALIGN_RIGHT_MID, cb[i].x, 0);
            ui_obj_set_style_bg_color(b, lv_color_hex(cb[i].col), 0);
            lv_obj_set_style_radius(b, 8, 0);
            lv_obj_add_event_cb(b, cb[i].cb, LV_EVENT_CLICKED, ud);
            lv_obj_t * l = lv_label_create(b);
            ui_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
            ui_obj_set_style_text_font(l, SF(14), 0);
            ui_label_set_text(l, cb[i].txt);
            lv_obj_center(l);
        }
    } else {
        int run = (D->type == HADEV_SCRIPT || D->type == HADEV_SCENE);
        P->btn = lv_btn_create(t);
        lv_obj_set_size(P->btn, run ? 90 : 70, 32);
        ui_obj_align(P->btn, LV_ALIGN_RIGHT_MID, -8, 0);
        ui_obj_set_style_bg_color(P->btn, lv_color_hex(run ? 0x2e5e8a : 0x3a4658), 0);
        lv_obj_set_style_radius(P->btn, 8, 0);
        lv_obj_add_event_cb(P->btn, run ? on_pin_run : on_pin_toggle, LV_EVENT_CLICKED,
                            ud);
        P->btn_lbl = lv_label_create(P->btn);
        ui_obj_set_style_text_color(P->btn_lbl, lv_color_hex(0xffffff), 0);
        ui_obj_set_style_text_font(P->btn_lbl, SF(14), 0);
        ui_label_set_text(P->btn_lbl, run ? (D->type == HADEV_SCENE ? tr("Activeer", "Activate") : tr("Start", "Run")) : tr("Uit", "Off"));
        lv_obj_center(P->btn_lbl);
    }
    home_pin_count++;
}

/* Timer button cycles 10 → 20 → 30 → off and updates its own label.
 * "off" maps to vremotecmd=auto (the most natural resting state). */
static lv_obj_t * vent_timer_lbl = NULL;
/* Vent preset buttons — refs kept so refresh_cb can highlight the one that
 * matches vent_state.fan_info (white outline = currently active preset). */
static lv_obj_t * vent_btn_low   = NULL;
static lv_obj_t * vent_btn_high  = NULL;
static lv_obj_t * vent_btn_auto  = NULL;
static lv_obj_t * vent_btn_timer = NULL;
static int        vent_timer_step = 0;
static void on_vent_timer(lv_event_t * e) {
    (void)e;
    vent_timer_step = (vent_timer_step + 1) & 3;
    const char * cmd; const char * label;
    switch (vent_timer_step) {
        case 1:  cmd = "timer1"; label = "10m"; break;
        case 2:  cmd = "timer2"; label = "20m"; break;
        case 3:  cmd = "timer3"; label = "30m"; break;
        default: cmd = "auto";   label = tr("Timer", "Timer"); vent_timer_step = 0; break;
    }
    if (vent_timer_lbl) ui_label_set_text(vent_timer_lbl, label);
    vent_local_press_ms = lv_tick_get();
    vent_send_vremote_async(cmd);
}

/* Apply rotation animation directly to the fan image. TRUE_COLOR_ALPHA
 * format rotates fine via lv_img_set_angle. */
static void vent_fan_anim_cb(void * obj, int32_t v) {
    lv_img_set_angle((lv_obj_t *)obj, v);
}
static void vent_apply_fan_anim(int rpm) {
    if (!vent_fan_img) return;
    /* Drive the spin off rpm — the only signal that's actually physical on
       this unit. Itho's ExhFanSpeed (%) is broken (Error:16, stuck at 0 in
       High) AND its "Low" button can produce higher rpm than "High", so
       any percentage-derived rate gives the wrong visual.

       Park the icon below 50 rpm (fan off / coasting down). */
    if (rpm < 50) {
        if (vent_anim_period_ms == 0) return;
        vent_anim_period_ms = 0;
        lv_anim_del(vent_fan_img, NULL);
        return;
    }
    /* Linear rpm → ms/turn mapped onto this CVE's REAL rpm band so the spin
       visibly tracks Low→High. After the 2026-06-15 remote fix the band is
       ~1150 rpm (low/idle) → ~2700 rpm (high) → ~2900 (boost). The old
       3500-rpm curve only reached ~800 ms at high (not obviously fast); this
       steeper curve (~1.3 ms/rpm) gives:
         ~1150 rpm → ~2.4 s/turn — slow
         ~1800 rpm → ~1.6 s/turn — medium
         ~2700 rpm → ~0.4 s/turn — fast blur */
    int period = 2600 - (rpm - 1000) * 13 / 10;
    if (period < 280)  period = 280;
    if (period > 2600) period = 2600;
    /* Hysteresis: rpm jitters ±1 every 8 s poll. Without this every poll
       would lv_anim_del + restart the spin, snapping the icon back to 0°
       (visible glitch — that's what "spinner acting weird" actually was). */
    if (abs(period - vent_anim_period_ms) < 100) return;
    vent_anim_period_ms = period;
    lv_anim_del(vent_fan_img, NULL);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, vent_fan_img);
    lv_anim_set_exec_cb(&a, vent_fan_anim_cb);
    lv_anim_set_values(&a, 0, 3600);
    lv_anim_set_time(&a, period);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_start(&a);
}

/* Shrink a label's font (never grow) so `txt` fits within max_w px WITHOUT
 * truncation — proper scaling for narrow custom tiles. Tries the enabled
 * Montserrat ladder downward starting at the label's design size `base_px`;
 * picks the largest that fits, falling back to the smallest. */
static void fit_font(lv_obj_t * lbl, const char * txt, lv_coord_t max_w, int base_px) {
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
static void open_camera(lv_event_t * e) {
    (void)e;
    ha_doorbell_open();               /* start the stream, then the doorbell overlay */
}
static void open_forecast(lv_event_t * e) {
    (void)e;
    fprintf(stderr, "[ui] forecast tap\n");
    ui_push(screen_forecast_create());
}
static void open_inbox(lv_event_t * e) {
    (void)e;
    screen_inbox_show();
}

static void update_rain_tile_ui(void) {
    if (!tile_rain) return;
    buienradar_rain_snapshot_t snap;
    buienradar_rain_get_snapshot(&snap);

    int light = settings.home_light_mode;

    if (rain_btn_3h) {
        ui_obj_set_style_border_width(rain_btn_3h, (!rain_mode_24h) ? 2 : 0, 0);
        ui_obj_set_style_border_color(rain_btn_3h, lv_color_hex(light ? 0x224488 : 0xffffff), 0);
        ui_obj_set_style_bg_color(rain_btn_3h, lv_color_hex((!rain_mode_24h) ? (light ? 0x90c0f0 : 0x3a6090) : (light ? 0xccddee : 0x243242)), 0);
        lv_obj_t * bl = lv_obj_get_child(rain_btn_3h, 0);
        if (bl) ui_obj_set_style_text_color(bl, lv_color_hex((!rain_mode_24h) ? (light ? 0x112233 : 0xffffff) : (light ? 0x445566 : 0x88aabb)), 0);
    }
    if (rain_btn_24h) {
        ui_obj_set_style_border_width(rain_btn_24h, (rain_mode_24h) ? 2 : 0, 0);
        ui_obj_set_style_border_color(rain_btn_24h, lv_color_hex(light ? 0x224488 : 0xffffff), 0);
        ui_obj_set_style_bg_color(rain_btn_24h, lv_color_hex((rain_mode_24h) ? (light ? 0x90c0f0 : 0x3a6090) : (light ? 0xccddee : 0x243242)), 0);
        lv_obj_t * bl = lv_obj_get_child(rain_btn_24h, 0);
        if (bl) ui_obj_set_style_text_color(bl, lv_color_hex((rain_mode_24h) ? (light ? 0x112233 : 0xffffff) : (light ? 0x445566 : 0x88aabb)), 0);
    }

    int has_rain = (!rain_mode_24h) ? snap.has_rain_3h : snap.has_rain_24h;

    if (rain_lbl_empty) {
        if (snap.is_valid && !has_rain) {
            ui_label_set_text(rain_lbl_empty, rain_mode_24h ?
                              tr("Geen neerslag verwacht (24u)", "No rain expected (24h)") :
                              tr("Geen neerslag verwacht", "No rain expected"));
            ui_obj_clear_flag(rain_lbl_empty, LV_OBJ_FLAG_HIDDEN);
            if (rain_lbl_summary) ui_obj_add_flag(rain_lbl_summary, LV_OBJ_FLAG_HIDDEN);
            if (rain_chart) ui_obj_add_flag(rain_chart, LV_OBJ_FLAG_HIDDEN);
            for (int i = 0; i < 3; i++) {
                if (rain_thresh_lbl[i]) ui_obj_add_flag(rain_thresh_lbl[i], LV_OBJ_FLAG_HIDDEN);
            }
            for (int i = 0; i < 5; i++) {
                if (rain_lbl_times[i]) ui_obj_add_flag(rain_lbl_times[i], LV_OBJ_FLAG_HIDDEN);
            }
        } else {
            ui_obj_add_flag(rain_lbl_empty, LV_OBJ_FLAG_HIDDEN);
            if (rain_lbl_summary) {
                if (s_rain_compact) ui_obj_add_flag(rain_lbl_summary, LV_OBJ_FLAG_HIDDEN);
                else ui_obj_clear_flag(rain_lbl_summary, LV_OBJ_FLAG_HIDDEN);
            }
            if (rain_chart) ui_obj_clear_flag(rain_chart, LV_OBJ_FLAG_HIDDEN);
            for (int i = 0; i < 3; i++) {
                if (rain_thresh_lbl[i]) ui_obj_clear_flag(rain_thresh_lbl[i], LV_OBJ_FLAG_HIDDEN);
            }
            for (int i = 0; i < 5; i++) {
                if (rain_lbl_times[i]) ui_obj_clear_flag(rain_lbl_times[i], LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    if (!rain_mode_24h) {
        if (rain_chart) {
            lv_chart_set_div_line_count(rain_chart, 4, 4);
        }
        if (rain_lbl_summary) {
            ui_label_set_text(rain_lbl_summary, snap.summary_3h[0] ? snap.summary_3h : tr("Laden...", "Loading..."));
        }
        if (rain_chart && rain_ser) {
            int n = snap.count_3h;
            if (n <= 0) n = 38;
            lv_chart_set_point_count(rain_chart, n);
            for (int i = 0; i < n; i++) {
                int v = (i < snap.count_3h) ? snap.points_3h[i].value : 0;
                rain_ser->y_points[i] = v;
            }
            lv_chart_refresh(rain_chart);
        }
        if (snap.count_3h > 0) {
            int n = snap.count_3h;
            if (rain_lbl_times[0]) ui_label_set_text(rain_lbl_times[0], tr("Nu", "Now"));
            if (rain_lbl_times[1]) ui_label_set_text(rain_lbl_times[1], snap.points_3h[n / 3].time_str);
            if (rain_lbl_times[2]) ui_label_set_text(rain_lbl_times[2], snap.points_3h[2 * n / 3].time_str);
            if (rain_lbl_times[3]) ui_label_set_text(rain_lbl_times[3], snap.points_3h[n - 1].time_str);
            if (rain_lbl_times[4]) ui_obj_add_flag(rain_lbl_times[4], LV_OBJ_FLAG_HIDDEN);

            if (rain_chart) {
                int chart_w = lv_obj_get_width(rain_chart);
                for (int i = 0; i < 4; i++) {
                    if (!rain_lbl_times[i]) continue;
                    ui_obj_clear_flag(rain_lbl_times[i], LV_OBJ_FLAG_HIDDEN);
                    lv_obj_update_layout(rain_lbl_times[i]);
                    if (i == 0) {
                        lv_obj_align_to(rain_lbl_times[i], rain_chart, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 2);
                    } else if (i == 3) {
                        lv_obj_align_to(rain_lbl_times[i], rain_chart, LV_ALIGN_OUT_BOTTOM_RIGHT, 0, 2);
                    } else {
                        lv_coord_t w = lv_obj_get_width(rain_lbl_times[i]);
                        lv_obj_align_to(rain_lbl_times[i], rain_chart, LV_ALIGN_OUT_BOTTOM_LEFT, (chart_w * i) / 3 - w / 2, 2);
                    }
                }
            }
        }
    } else {
        if (rain_chart) {
            lv_chart_set_div_line_count(rain_chart, 4, 5);
        }
        if (rain_lbl_summary) {
            ui_label_set_text(rain_lbl_summary, snap.summary_24h[0] ? snap.summary_24h : tr("Laden...", "Loading..."));
        }
        if (rain_chart && rain_ser) {
            int n = snap.count_24h;
            if (n <= 0) n = 24;
            lv_chart_set_point_count(rain_chart, n);
            for (int i = 0; i < n; i++) {
                int v = (i < snap.count_24h) ? snap.points_24h[i].value : 0;
                rain_ser->y_points[i] = v;
            }
            lv_chart_refresh(rain_chart);
        }
        if (snap.count_24h > 0) {
            int n = snap.count_24h;
            int idxs[5] = { 0, 6, 12, 18, 24 };
            int chart_w = rain_chart ? lv_obj_get_width(rain_chart) : 0;

            for (int i = 0; i < 5; i++) {
                if (!rain_lbl_times[i]) continue;
                ui_obj_clear_flag(rain_lbl_times[i], LV_OBJ_FLAG_HIDDEN);
                int idx = idxs[i];
                char hbuf[8] = "";
                const char * ts = "";
                if (idx < n) {
                    ts = snap.points_24h[idx].time_str;
                } else if (idx == 24 && snap.points_24h[24].time_str[0]) {
                    ts = snap.points_24h[24].time_str;
                } else {
                    ts = snap.points_24h[0].time_str;
                }

                if (ts[0]) {
                    snprintf(hbuf, sizeof(hbuf), "%.2s", ts);
                } else {
                    snprintf(hbuf, sizeof(hbuf), "%02d", (i * 6) % 24);
                }
                ui_label_set_text(rain_lbl_times[i], hbuf);
                lv_obj_update_layout(rain_lbl_times[i]);

                if (rain_chart) {
                    if (i == 0) {
                        lv_obj_align_to(rain_lbl_times[i], rain_chart, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 2);
                    } else if (i == 4) {
                        lv_obj_align_to(rain_lbl_times[i], rain_chart, LV_ALIGN_OUT_BOTTOM_RIGHT, 0, 2);
                    } else {
                        lv_coord_t w = lv_obj_get_width(rain_lbl_times[i]);
                        lv_obj_align_to(rain_lbl_times[i], rain_chart, LV_ALIGN_OUT_BOTTOM_LEFT, (chart_w * i) / 4 - w / 2, 2);
                    }
                }
            }
        }
    }
}

static void on_rain_toggle_3h(lv_event_t * e) {
    (void)e;
    rain_mode_24h = 0;
    update_rain_tile_ui();
}

static void on_rain_toggle_24h(lv_event_t * e) {
    (void)e;
    rain_mode_24h = 1;
    update_rain_tile_ui();
}

/* ---------- refresh timer ---------- */
/* Per-tile offline rendering. Computes whether the tile's integration is
 * "live" right now (toggle on + remote reachable), and then either:
 *   - hides the entire tile (settings.hide_offline_tiles=1), or
 *   - lets the per-tile refresh below paint an "offline" placeholder
 *     (default — keeps the layout stable, matches Energy's existing
 *     "P1 offline" treatment).
 * Called once per refresh tick from refresh_cb. */
static void apply_offline_tile_visibility(void) {
    int hide = settings.hide_offline_tiles;
    int energy_live = energy_connected();
    int water_live  = water_available();            /* energy.h: every water source */
    int vent_live   = (settings.enable_vent     || settings.client_mode || vent_homey_active()) && vent_state.connected && (vent_state.itho_online != 0);
    int family_live = settings.enable_ha || (settings.client_mode && (ha_state.connected || ha_state.loc_a[0]));
    struct { lv_obj_t * tile; int live; int ltype; } v[] = {
        { tile_energy,   energy_live, LT_ENERGY },
        { tile_water,    water_live,  LT_WATER  },
        { tile_vent,     vent_live,   LT_VENT   },
        { tile_family,   family_live, LT_FAMILY },
        /* Pinned device tiles show their own "(HA offline)" text in refresh_cb. */
    };
    for (size_t i = 0; i < sizeof(v)/sizeof(v[0]); i++) {
        if (!v[i].tile) continue;
        /* With a custom layout, the layout decides visibility: a tile the user
         * removed/hid (or that isn't in the layout, e.g. curtains) stays hidden
         * — don't let the offline-gate re-show it every tick. */
        if (settings.custom_layout_enabled) {
            const layout_tile_t * L =
                (v[i].ltype != LT_NONE) ? layout_find(v[i].ltype) : NULL;
            if (!L || !L->visible) { ui_obj_add_flag(v[i].tile, LV_OBJ_FLAG_HIDDEN); continue; }
            ui_obj_clear_flag(v[i].tile, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        if (hide && !v[i].live) ui_obj_add_flag(v[i].tile, LV_OBJ_FLAG_HIDDEN);
        else                    ui_obj_clear_flag(v[i].tile, LV_OBJ_FLAG_HIDDEN);
    }
}

static int render_tile_slot(int slot, lv_obj_t * lbl_main, lv_obj_t * lbl_sub);  /* fwd */

/* Agenda overlay for the 4 swappable right-column tiles (ENERGY/FAMILY/VENT/
 * WATER). Shows a 2-column view (dates/times on the left, titles on the right)
 * when that slot is bound to "local:agenda" — shown/hidden in refresh_cb. */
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
static lv_obj_t * lbl_lt_sonos_main = NULL;
static lv_obj_t * lbl_lt_sonos_sub = NULL;

static void on_slot_agenda_tap(lv_event_t * e) {
    (void)e;
    screen_calendar_show();
}

static void on_lt_sonos_tap(lv_event_t * e) {
    (void)e;
    const integration_meta_t * m = tile_slots_integration_by_id("sonos");
    if (m) plugin_screen_open(m);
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
        ui_obj_set_style_bg_color(b, lv_color_hex(calendar_feed_color(calendar_state.ev[evi].feed)), 0);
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
 * another app's control. Shows the room/zone picked with "Tegel" on the Hue
 * screen (settings.hue_tile_group; none = all lamps) with an on/off button;
 * tapping the rest of the tile opens the Hue screen. */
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

static void on_slot_hue_toggle(lv_event_t * e) {
    (void)e;
    int gi = hue_tile_group_index();
    if (gi >= 0) {
        hue_group_t * G = &hue_state.groups[gi];
        hue_group_set_on_async(G->id, !G->any_on);
    } else {
        int any = 0;
        for (int i = 0; i < hue_state.count; i++) if (hue_state.lights[i].on) { any = 1; break; }
        if (any) hue_all_off_async(); else hue_all_on_async();
    }
}

static slot_hue_view_t * make_slot_hue(lv_obj_t * tile, lv_obj_t * title) {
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
    ui_obj_set_style_border_width(v->root, 0, 0);
    lv_obj_set_style_radius(v->root, 0, 0);
    lv_obj_set_style_pad_all(v->root, 0, 0);
    ui_obj_clear_flag(v->root, LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_add_flag(v->root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(v->root, on_slot_hue_open, LV_EVENT_CLICKED, NULL);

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
    int gi = hue_tile_group_index();
    int on = 0, n_on = 0, n = 0;
    if (gi >= 0) {
        const hue_group_t * G = &hue_state.groups[gi];
        ui_label_set_text(v->lbl_name, G->name);
        on = G->any_on;
        n = G->n_lights;
        if (on) ui_label_set_text_fmt(v->lbl_state, "%s  %d%%", G->all_on ? tr("aan", "on") : tr("deels aan", "partly on"), G->bri_pct);
        else    ui_label_set_text(v->lbl_state, tr("uit", "off"));
    } else {
        ui_label_set_text(v->lbl_name, tr("Alle lampen", "All lights"));
        for (int i = 0; i < hue_state.count; i++) if (hue_state.lights[i].on) n_on++;
        n = hue_state.count;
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
            int mo = atoi(pickups[i].date + 5);
            int d  = atoi(pickups[i].date + 8);
            char line[96];
            snprintf(line, sizeof line, "\n%d-%d  %s", d, mo, pickups[i].labels);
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
 * labels. Returns 1 if a binding existed (caller should skip the built-in
 * refresh path), 0 otherwise. Generic for any marketplace app. */
static int render_tile_slot(int slot, lv_obj_t * lbl_main, lv_obj_t * lbl_sub) {
    const integration_meta_t * m = tile_slots_meta_for(slot);
    if (!m) {
        if (slot == TILE_SLOT_VENT) {
            if (lbl_boiler_state) ui_obj_align(lbl_boiler_state, LV_ALIGN_TOP_RIGHT, -4, 14);
            if (lbl_boiler_pressure) {
                if (vent_narrow) ui_obj_align(lbl_boiler_pressure, LV_ALIGN_CENTER, 0, 10);
                else             ui_obj_align(lbl_boiler_pressure, LV_ALIGN_BOTTOM_MID, 0, -38);
            }
        } else if (slot == TILE_SLOT_ENERGY) {
            if (lbl_energy_today) ui_obj_clear_flag(lbl_energy_today, LV_OBJ_FLAG_HIDDEN);
            if (lbl_energy_gas) ui_obj_clear_flag(lbl_energy_gas, LV_OBJ_FLAG_HIDDEN);
            if (lbl_energy_w) ui_obj_align(lbl_energy_w, LV_ALIGN_CENTER, 0, g_energy_w_y);
            if (lbl_energy_gas) ui_obj_align(lbl_energy_gas, LV_ALIGN_BOTTOM_LEFT, 0, -4);
        }
        return 0;
    }

    /* An integration is bound to this slot — clear hardware-specific overlays generically */
    if (slot == TILE_SLOT_VENT) {
        if (vent_fan_img) ui_obj_add_flag(vent_fan_img, LV_OBJ_FLAG_HIDDEN);
        if (vent_btn_low) ui_obj_add_flag(vent_btn_low, LV_OBJ_FLAG_HIDDEN);
        if (vent_btn_high) ui_obj_add_flag(vent_btn_high, LV_OBJ_FLAG_HIDDEN);
        if (vent_btn_auto) ui_obj_add_flag(vent_btn_auto, LV_OBJ_FLAG_HIDDEN);
        if (vent_btn_timer) ui_obj_add_flag(vent_btn_timer, LV_OBJ_FLAG_HIDDEN);
        if (lbl_vent_offline) ui_obj_add_flag(lbl_vent_offline, LV_OBJ_FLAG_HIDDEN);
        if (lbl_boiler_state) ui_obj_align(lbl_boiler_state, LV_ALIGN_CENTER, 0, -10);
        if (lbl_boiler_pressure) ui_obj_align(lbl_boiler_pressure, LV_ALIGN_BOTTOM_MID, 0, -10);
    } else if (slot == TILE_SLOT_ENERGY) {
        if (lbl_energy_today) ui_obj_add_flag(lbl_energy_today, LV_OBJ_FLAG_HIDDEN);
        if (lbl_nilm_event) ui_obj_add_flag(lbl_nilm_event, LV_OBJ_FLAG_HIDDEN);
        if (lbl_energy_w) ui_obj_align(lbl_energy_w, LV_ALIGN_CENTER, 0, -10);
        if (lbl_energy_gas) ui_obj_align(lbl_energy_gas, LV_ALIGN_BOTTOM_MID, 0, -10);
    }

    if (lbl_main) {
        ui_obj_clear_flag(lbl_main, LV_OBJ_FLAG_HIDDEN);
        ui_obj_set_style_text_color(lbl_main, lv_color_hex(THEME_TEXT_HI), 0);
        const char * v = (const char *)m->latest_value;
        size_t vlen = v ? strlen(v) : 0;
        lv_obj_t * pt = lv_obj_get_parent(lbl_main);
        lv_coord_t avail_w = pt ? (lv_obj_get_width(pt) - 16) : 0;
        if (avail_w <= 0) avail_w = SX(200);

        if (vlen > 15) {
            lv_obj_set_width(lbl_main, avail_w);
            lv_label_set_long_mode(lbl_main, LV_LABEL_LONG_WRAP);
            lv_obj_set_style_text_align(lbl_main, LV_TEXT_ALIGN_CENTER, 0);
            if (vlen > 35) {
                ui_obj_set_style_text_font(lbl_main, SF(15), 0);
            } else {
                ui_obj_set_style_text_font(lbl_main, SF(18), 0);
            }
        } else {
            lv_obj_set_width(lbl_main, LV_SIZE_CONTENT);
            lv_label_set_long_mode(lbl_main, LV_LABEL_LONG_CLIP);
            if (slot >= TILE_SLOT_P1_0 && pt) {
                lv_coord_t th = lv_obj_get_height(pt);
                const lv_font_t * vf = (th >= 230) ? SF(48) : (th >= 130 ? SF(28) : SF(22));
                ui_obj_set_style_text_font(lbl_main, vf, 0);
            }
        }

        if (v && v[0])
            ui_label_set_text_fmt(lbl_main, "%s%s%s", v,
                                  m->value_unit[0] ? " " : "",
                                  m->value_unit);
        else
            ui_label_set_text_fmt(lbl_main, "%s...", m->tile_title);
    }
    if (lbl_sub) {
        ui_obj_clear_flag(lbl_sub, LV_OBJ_FLAG_HIDDEN);
        const char * s = (const char *)m->latest_subtitle;
        if (s && s[0])
            ui_label_set_text_fmt(lbl_sub, "%s%s%s", s,
                                  m->subtitle_unit[0] ? " " : "",
                                  m->subtitle_unit);
        else
            ui_label_set_text(lbl_sub, "");
    }
    return 1;
}

/* Render a specific integration's latest value/subtitle/title into a page-1
 * tile's labels (used by the auto-rotate slot, which shows arbitrary
 * integrations rather than a fixed binding). */
static void render_meta_into(const integration_meta_t * m,
                             lv_obj_t * title, lv_obj_t * main, lv_obj_t * sub) {
    if (!m) return;
    if (title) ui_label_set_text(title, tile_slots_integration_title(m));
    if (main) {
        const char * v = (const char *)m->latest_value;
        size_t vlen = v ? strlen(v) : 0;
        lv_obj_t * pt = lv_obj_get_parent(main);
        lv_coord_t avail_w = pt ? (lv_obj_get_width(pt) - 16) : 0;
        if (avail_w <= 0) avail_w = SX(200);

        if (vlen > 15) {
            lv_obj_set_width(main, avail_w);
            lv_label_set_long_mode(main, LV_LABEL_LONG_WRAP);
            lv_obj_set_style_text_align(main, LV_TEXT_ALIGN_CENTER, 0);
            if (vlen > 35) {
                ui_obj_set_style_text_font(main, SF(15), 0);
            } else {
                ui_obj_set_style_text_font(main, SF(18), 0);
            }
        } else {
            lv_obj_set_width(main, LV_SIZE_CONTENT);
            lv_label_set_long_mode(main, LV_LABEL_LONG_CLIP);
            if (pt) {
                lv_coord_t th = lv_obj_get_height(pt);
                const lv_font_t * vf = (th >= 230) ? SF(48) : (th >= 130 ? SF(28) : SF(22));
                ui_obj_set_style_text_font(main, vf, 0);
            }
        }

        if (v && v[0]) ui_label_set_text_fmt(main, "%s%s%s", v,
                              m->value_unit[0] ? " " : "", m->value_unit);
        else           ui_label_set_text_fmt(main, "%s...", m->tile_title);
    }
    if (sub) {
        const char * s = (const char *)m->latest_subtitle;
        if (s && s[0]) ui_label_set_text_fmt(sub, "%s%s%s", s,
                              m->subtitle_unit[0] ? " " : "", m->subtitle_unit);
        else           ui_label_set_text(sub, "");
    }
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
        if (main)  ui_label_set_text_fmt(main, "%.0f W", energy_power_w());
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
        if (lbl_life360_c) ui_label_set_text(lbl_life360_c, ha_state.loc_c[0] ? (const char *)ha_state.loc_c : "");
    } else if (!strcmp(id, "local:air")) {
        if (title) ui_label_set_text(title, tr("Lucht", "Air"));
        if (main)  ui_label_set_text_fmt(main, "%d ppm", toon_state.eco2);
        if (sub)   ui_label_set_text(sub, air_quality_label(toon_state.eco2, toon_state.tvoc));
    } else if (!strcmp(id, "local:waste")) {
        if (title) ui_label_set_text(title, tr("Afval", "Waste"));
        waste_pickup_t p1 = {0}, p2 = {0};
        int n = waste_state.connected ? waste_next_2_pickups(&p1, &p2) : 0;
        if (n >= 1) {
            int mo = atoi(p1.date + 5), d = atoi(p1.date + 8);
            if (main) ui_label_set_text_fmt(main, "%d-%d %s", d, mo, p1.labels);
            if (sub) {
                if (n >= 2) {
                    int mo2 = atoi(p2.date + 5), d2 = atoi(p2.date + 8);
                    ui_label_set_text_fmt(sub, "%d-%d %s", d2, mo2, p2.labels);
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

/* Return the n-th (wrapping) integration id from the comma-separated
 * settings.tile_rotate_members list. Returns 0 if the list is empty. */
static int rotate_member_at(int n, char * out, size_t sz) {
    const char * s = settings.tile_rotate_members;
    if (!s[0]) return 0;
    int count = 1;
    for (const char * p = s; *p; p++) if (*p == ',') count++;
    int want = ((n % count) + count) % count;
    int idx = 0;
    const char * start = s;
    for (const char * p = s; ; p++) {
        if (*p == ',' || *p == 0) {
            if (idx == want) {
                size_t len = (size_t)(p - start);
                if (len >= sz) len = sz - 1;
                memcpy(out, start, len); out[len] = 0;
                /* trim spaces */
                while (out[0] == ' ') memmove(out, out + 1, strlen(out));
                return out[0] ? 1 : 0;
            }
            idx++; start = p + 1;
            if (*p == 0) break;
        }
    }
    return 0;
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

static void update_tile_smartplug(void);

static void on_lt_smartplug_tap(lv_event_t * e) {
    (void)e;
    ui_push_owned(screen_devices_create());   /* hub (#53); Z-Wave management via its chip */
}

static void on_lt_sp_toggle(lv_event_t * e) {
    if (e) lv_event_stop_bubbling(e);
    zwave_toggle_switch(0);
    update_tile_smartplug();
}

static void update_tile_smartplug(void) {
    if (!tile_smartplug) return;
    zwave_dev_t d;
    if (zwave_get_switch(0, &d)) {
        char lb[64];
        if (lbl_lt_sp_name) ui_label_set_text(lbl_lt_sp_name, zwave_label(&d, lb, sizeof lb));
        int on = (d.state == 1);
        if (lbl_lt_sp_toggle) ui_label_set_text(lbl_lt_sp_toggle, on ? tr("AAN", "ON") : tr("UIT", "OFF"));
        if (btn_lt_sp_toggle) {
            ui_obj_set_style_bg_color(btn_lt_sp_toggle, lv_color_hex(on ? 0x2e6e3a : (settings.home_light_mode ? 0xd0d8e2 : 0x283848)), 0);
        }
        if (lbl_lt_sp_power) {
            if (d.power_w >= 0.05f) {
                if (d.power_w < 100.0f)
                    ui_label_set_text_fmt(lbl_lt_sp_power, "%.1f W", d.power_w);
                else
                    ui_label_set_text_fmt(lbl_lt_sp_power, "%.0f W", d.power_w);
            } else if (on) {
                ui_label_set_text(lbl_lt_sp_power, "0.0 W");
            } else {
                ui_label_set_text(lbl_lt_sp_power, "--- W");
            }
        }
    } else {
        if (lbl_lt_sp_name) ui_label_set_text(lbl_lt_sp_name, tr("Geen stekker", "No plug"));
        if (lbl_lt_sp_toggle) ui_label_set_text(lbl_lt_sp_toggle, "--");
        if (lbl_lt_sp_power) ui_label_set_text(lbl_lt_sp_power, "");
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

/* Binnenklimaat tile: "--" for any value the sensor hasn't reported (0). */
static void update_tile_wxnow(void) {
    if (!tile_wxnow || !wxn_blk) return;
    if (wxn_title && strcmp(wxn_title_txt, wxnow_title())) wxnow_title_set();   /* place changed in the settings */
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

static void update_tile_climate(void) {
    if (!tile_climate) return;
    float hum = toon_state.humidity;
    int eco2 = toon_state.eco2, tvoc = toon_state.tvoc;
    if (lbl_cl_hum) {
        if (hum > 0.5f) ui_label_set_text_fmt(lbl_cl_hum, "%d%%", (int)(hum + 0.5f));
        else            ui_label_set_text(lbl_cl_hum, "--%");
    }
    if (lbl_cl_air) {
        /* One line, no units, so it fits the 2x2 minimum (ppm / ppb). */
        char co2[16] = "--", voc[16] = "--";
        if (eco2 > 0) snprintf(co2, sizeof co2, "%d", eco2);
        if (tvoc > 0) snprintf(voc, sizeof voc, "%d", tvoc);
        ui_label_set_text_fmt(lbl_cl_air, "CO2 %s  TVOC %s", co2, voc);
    }
    if (lbl_cl_quality) {
        const char * q = air_quality_label(eco2, tvoc);   /* English word or "" */
        const char * t = "";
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

    /* Geometry only when it changes: set_size/set_pos every second would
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

/* An assignable slot (page 2, or an Integratie tile on the home page):
 * the bound local content or integration, or a "tap to assign" placeholder. */
static void render_assignable_slot(int slot, lv_obj_t * t, lv_obj_t * mn, lv_obj_t * sb) {
    const char * b = tile_slots_binding(slot);
    if (b && !strcmp(b, "local:wifiqr")) { wq_slot_render(t, mn, sb); return; }   /* WiFi QR code */
    wq_slot_clear(mn);                                                           /* bound to something else now */
    tile_ext_t x;
    if (b && !strcmp(b, "local:ext") && tile_ext_get(slot, &x)) {   /* an HA entity / Domoticz device */
        if (t) ui_label_set_text(t, x.name[0] ? x.name : x.id);
        if (mn) {
            lv_obj_t * pt = lv_obj_get_parent(mn);
            lv_coord_t th = pt ? lv_obj_get_height(pt) : 0;
            const lv_font_t * vf = (th >= 230) ? SF(48) : (th >= 130 ? SF(28) : SF(22));
            ui_obj_set_style_text_font(mn, vf, 0);
            ui_obj_set_style_text_color(mn, lv_color_hex(x.switchable && x.on ? 0xffcc44 : THEME_TEXT_HI), 0);
            if (th >= 110) ui_obj_align(mn, LV_ALIGN_CENTER, 0, th >= 130 ? -8 : 0);
            else ui_obj_align(mn, LV_ALIGN_RIGHT_MID, -4, 0);
            ui_label_set_text(mn, x.have ? x.value : (x.error ? tr("geen antwoord", "no answer") : "..."));
        }
        if (sb) {
            char age[40];
            tile_ext_age(x.have ? x.changed : 0, age, sizeof age);
            ui_label_set_text(sb, age);
        }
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
        return;
    }
    if (b && !strcmp(b, "local:waste")) {
        if (t) ui_label_set_text(t, tr("Afval", "Waste"));
        waste_pickup_t p1 = {0}, p2 = {0};
        int n = waste_state.connected ? waste_next_2_pickups(&p1, &p2) : 0;
        if (n >= 1) {
            int mo = atoi(p1.date + 5), d = atoi(p1.date + 8);
            if (mn) ui_label_set_text_fmt(mn, "%d-%d %s", d, mo, p1.labels);
            if (sb) {
                if (n >= 2) {
                    int mo2 = atoi(p2.date + 5), d2 = atoi(p2.date + 8);
                    ui_label_set_text_fmt(sb, "%d-%d %s", d2, mo2, p2.labels);
                } else {
                    ui_label_set_text(sb, "");
                }
            }
        } else {
            if (mn) ui_label_set_text(mn, waste_state.connected ? tr("geen", "none") : "...");
            if (sb)  ui_label_set_text(sb, "");
        }
        return;
    }
    if (b && (!strcmp(b, "local:templogger") || !strcmp(b, "temperaturelogger"))) {
        if (t) ui_label_set_text(t, tr("Temperatuur", "Temperature"));
        float r = 0, sp = 0, out = 0;
        templogger_get_latest(&r, &sp, &out);
        if (mn) {
            if (r > 0.0f) ui_label_set_text_fmt(mn, "%.1f °C", r);
            else ui_label_set_text(mn, "--.- °C");
        }
        if (sb) {
            if (out > -50.0f && sp > 0.0f)
                ui_label_set_text_fmt(sb, tr("buiten %.1f° | doel %.1f°", "out %.1f° | set %.1f°"), out, sp);
            else if (out > -50.0f)
                ui_label_set_text_fmt(sb, tr("buiten %.1f°", "out %.1f°"), out);
            else
                ui_label_set_text(sb, "");
        }
        return;
    }
    if (b && strncmp(b, "local:", 6) == 0) {
        render_local_into(b, t, mn, sb);
        return;
    }
    const integration_meta_t * m = tile_slots_meta_for(slot);
    if (m) {
        if (t) ui_label_set_text(t, tile_slots_integration_title(m));
        render_tile_slot(slot, mn, sb);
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

/* The news ticker scrolls only while it can be seen. A covered (dim screen,
 * sub-screen) or hidden (page 2) ticker kept LVGL's animation timer at its
 * 20 ms rate for nothing; under a dim screen with "animations also when
 * dimmed" on, that was 50 of the ~115 wake-ups a second (2026-12-10).
 * When the ticker shows again its text starts from the beginning. */
static int news_ticker_stopped;
static void news_ticker_anim_sync(void) {
    if (!news_ticker) return;
    int seen = scr_root && lv_scr_act() == scr_root
               && !lv_obj_has_flag(news_ticker, LV_OBJ_FLAG_HIDDEN)
               && !(news_box && lv_obj_has_flag(news_box, LV_OBJ_FLAG_HIDDEN));
    if (!seen) {
        /* also after a new text, which restarts the scroll by itself */
        if (lv_anim_get(news_ticker, NULL)) lv_anim_del(news_ticker, NULL);
        news_ticker_stopped = 1;
    } else if (news_ticker_stopped) {
        news_ticker_stopped = 0;
        lv_label_set_long_mode(news_ticker, LV_LABEL_LONG_SCROLL_CIRCULAR);   /* restarts the scroll */
    }
}
static void on_home_screen_change(lv_event_t * e) { (void)e; news_ticker_anim_sync(); }

static void refresh_cb(lv_timer_t * t) {
    (void)t;
    news_ticker_anim_sync();
    if (!scr_root || lv_scr_act() != scr_root) return;

    static int zw_poll_ticks = 0;
    if (++zw_poll_ticks >= 4) {
        zw_poll_ticks = 0;
        zwave_poll();
    }

    update_tile_lights();
    update_tile_smartplug();
    update_tile_climate();
    update_tile_wxnow();
    tf_tile_update();
    td_tile_update();
    update_rain_tile_ui();

    /* Only manage page-0 tile visibility while page 0 is showing — otherwise
     * this would clear the HIDDEN flag on the page-0 tiles every tick and let
     * them (e.g. the Family/Life360 tile) bleed through behind the page-2
     * swipe slots. */
    if (home_tile_page == 0) apply_offline_tile_visibility();

    /* Custom-layout info tiles — fill from cached state (no I/O). */
    if (tile_news_sum_lbl) {
        lv_coord_t th = lv_obj_get_height(lv_obj_get_parent(tile_news_sum_lbl));
        if (th <= 0) th = SY(150);
        int avail_h = th - SY(45);
        int line_h = SY(20);
        if (line_h < 14) line_h = 14;
        int max_lines = avail_h / line_h;
        if (max_lines < 3) max_lines = 3;
        if (max_lines > 20) max_lines = 20;

        char buf[1500] = ""; int nn = news_count(); if (nn > max_lines) nn = max_lines;
        for (int i = 0; i < nn; i++) {
            char ti[120];
            if (news_item(i, ti, sizeof ti, NULL, 0) != 0) continue;
            strncat(buf, "\xE2\x80\xA2 ", sizeof buf - strlen(buf) - 1);   /* bullet */
            strncat(buf, ti, sizeof buf - strlen(buf) - 1);
            strncat(buf, "\n", sizeof buf - strlen(buf) - 1);
        }
        ui_label_set_text(tile_news_sum_lbl, buf[0] ? buf : tr("Geen nieuws", "No news"));
    }
    if (tile_cal_dates && tile_cal_times && tile_cal_titles) {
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

    if (lbl_lt_sonos_main) {
        const integration_meta_t * m = tile_slots_integration_by_id("sonos");
        if (m) {
            const char * v = (const char *)m->latest_value;
            const char * s = (const char *)m->latest_subtitle;
            if (v && v[0]) ui_label_set_text(lbl_lt_sonos_main, v);
            else           ui_label_set_text(lbl_lt_sonos_main, "Sonos...");
            if (s && s[0]) ui_label_set_text(lbl_lt_sonos_sub, s);
            else           ui_label_set_text(lbl_lt_sonos_sub, "");
        } else {
            ui_label_set_text(lbl_lt_sonos_main, "Geen Sonos");
            ui_label_set_text(lbl_lt_sonos_sub, "");
        }
    }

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

    /* News ticker text — rebuild only when the lead headline changes (every
     * ~15 min) so the scroll animation isn't reset each second. */
    if (news_ticker) {
        /* In custom layout the ticker can be hidden via the layout — don't let
         * the text refresh re-show it. */
        int layout_hides_ticker = 0;
        if (settings.custom_layout_enabled) {
            const layout_tile_t * L = layout_find(LT_NEWS_TICKER);
            layout_hides_ticker = (!L || !L->visible);
        }
        if (settings.news_enabled && news_count() > 0 && home_tile_page == 0 && !layout_hides_ticker) {
            if (news_box) ui_obj_clear_flag(news_box, LV_OBJ_FLAG_HIDDEN);
            ui_obj_clear_flag(news_ticker, LV_OBJ_FLAG_HIDDEN);
            char t0[NEWS_TITLE_MAX], l0[NEWS_LINK_MAX];
            news_item(0, t0, sizeof t0, l0, sizeof l0);
            int nn = news_count();
            const char * cur_txt = news_ticker ? lv_label_get_text(news_ticker) : "";
            if (strcmp(t0, news_last_first) != 0 || nn != news_last_nn || !cur_txt || cur_txt[0] == '\0') {
                snprintf(news_last_first, sizeof news_last_first, "%s", t0);
                news_last_nn = nn;
                char buf[1400]; buf[0] = 0;
                int nf = news_feed_count();
                int per_feed = nf > 0 ? (12 + nf - 1) / nf : 12;
                int feed_cnt[NEWS_MAX_FEEDS] = {0};
                int added = 0;
                for (int i = 0; i < nn && added < 12; i++) {
                    int f = news_item_feed(i);
                    if (f >= 0 && f < NEWS_MAX_FEEDS) {
                        if (feed_cnt[f] >= per_feed) continue;
                        feed_cnt[f]++;
                    }
                    char ti[NEWS_TITLE_MAX], li[NEWS_LINK_MAX];
                    if (news_item(i, ti, sizeof ti, li, sizeof li) != 0) continue;
                    if (added > 0) strncat(buf, "    -    ", sizeof buf - strlen(buf) - 1);
                    strncat(buf, ti, sizeof buf - strlen(buf) - 1);
                    added++;
                }
                ui_label_set_text(news_ticker, buf);
            }
        } else {
            if (news_box) ui_obj_add_flag(news_box, LV_OBJ_FLAG_HIDDEN);
            ui_obj_add_flag(news_ticker, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (news_modal && news_seq() != news_modal_seq) {
        news_modal_seq = news_seq();
        news_list_rebuild();
        if (!news_had_items && news_count() > 0) {
            news_had_items = 1;
            news_show_body(0);
        }
    }

    /* Auto-rotate: page-1 slot 0 cycles through the chosen integrations every
     * tile_rotate_seconds. Driven off this 1 Hz refresh — no extra timer.
     * Only runs if slot 0 has not been explicitly assigned to another integration. */
    const char * slot0_bind = tile_slots_binding(TILE_SLOT_P1_0);
    if (settings.tile_rotate_enabled && settings.tile_rotate_members[0] &&
        (!slot0_bind || !slot0_bind[0])) {
        static int rot_ctr = 0, rot_idx = 0;
        int period = settings.tile_rotate_seconds < 3 ? 3 : settings.tile_rotate_seconds;
        if (++rot_ctr >= period) { rot_ctr = 0; rot_idx++; }
        char id[48];
        if (rotate_member_at(rot_idx, id, sizeof id)) {
            snprintf(g_current_rot_id, sizeof g_current_rot_id, "%s", id);
            if (strncmp(id, "local:", 6) == 0) {
                render_local_into(id, p1_title[0], p1_main[0], p1_sub[0]);
            } else {
                const integration_meta_t * m = tile_slots_integration_by_id(id);
                if (m) render_meta_into(m, p1_title[0], p1_main[0], p1_sub[0]);
            }
        }
    } else {
        g_current_rot_id[0] = '\0';
    }

    /* Update-available banner — toggled live so the user sees it within
     * a refresh tick of the background checker finding a new release. */
    if (update_banner && update_banner_lbl) {
        const char * sk = update_modal_get_skipped_version();
        int skipped = (sk[0] && strcmp(sk, g_update_state.latest_version) == 0);
        int relevant = g_update_state.available && !skipped && !update_modal_already_installed();
        if (!relevant) update_modal_set_minimized(false);

        /* Auto-warn on newly detected release by popping up the FT update modal once */
        static char s_warned_version[UPDATE_VERSION_MAX] = "";
        if (relevant && strcmp(s_warned_version, g_update_state.latest_version) != 0) {
            snprintf(s_warned_version, sizeof s_warned_version, "%s", g_update_state.latest_version);
            update_modal_open(scr_root);
        }

        /* Banner when relevant + not minimized; envelope when minimized.
         * With no FreeToon update to show, the same banner announces
         * marketplace app updates (tap = Marketplace, hides it until the set
         * of updates changes). */
        s_banner_is_apps = 0;
        if (relevant && !update_modal_is_minimized()) {
            ui_label_set_text_fmt(update_banner_lbl,
                                  tr("%s beschikbaar  -  tik voor details",
                                     "%s available  -  tap for details"),
                                  g_update_state.latest_version);
            ui_obj_clear_flag(update_banner, LV_OBJ_FLAG_HIDDEN);
        } else if (!relevant && app_updates_banner_wanted()) {
            int n = app_updates_get(NULL, 0);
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
            if (relevant && update_modal_is_minimized()) ui_obj_clear_flag(update_env_btn, LV_OBJ_FLAG_HIDDEN);
            else                                         ui_obj_add_flag(update_env_btn, LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* Inbox envelope — show it whenever happ_usermsg has messages; the red
     * badge carries the unread count. The inbox model is fed live by the
     * BoxTalk notifications subscription (msg_eneco_dataset). */
    if (envelope_btn && envelope_badge && envelope_badge_lbl) {
        if (inbox_count > 0) {
            ui_obj_clear_flag(envelope_btn, LV_OBJ_FLAG_HIDDEN);
            if (inbox_unread > 0) {
                if (inbox_unread > 9) ui_label_set_text(envelope_badge_lbl, "9+");
                else                  ui_label_set_text_fmt(envelope_badge_lbl, "%d", inbox_unread);
                ui_obj_clear_flag(envelope_badge, LV_OBJ_FLAG_HIDDEN);
            } else {
                ui_obj_add_flag(envelope_badge, LV_OBJ_FLAG_HIDDEN);
            }
        } else {
            ui_obj_add_flag(envelope_btn,   LV_OBJ_FLAG_HIDDEN);
            ui_obj_add_flag(envelope_badge, LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* Update/About modal tick */
    update_modal_tick();

    /* Expire any pending +/- temporary override once the schedule advances. */
    boxtalk_tick();

    /* Clock on clock tile */
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (lbl_t_clock_h && lbl_t_clock_m) {
        char ch[8], cm[8];
        strftime(ch, sizeof(ch), "%H", &tm);
        strftime(cm, sizeof(cm), "%M", &tm);
        ui_label_set_text(lbl_t_clock_h, ch);
        ui_label_set_text(lbl_t_clock_m, cm);
    }
    if (lbl_t_date) {
        char dt[48];
        i18n_date_short(dt, sizeof(dt), &tm);   /* localised — strftime is C-locale (always English) */
        ui_label_set_text(lbl_t_date, dt);
    }

    /* also the "--.-°C" placeholder: th_temp_dy (font grown or digits moved
     * up in a low tile) applies to it too, else it sits on the preset row */
    {
        const int have_t = toon_state.indoor_temp > 0;
        if (have_t)
            ui_label_set_text_fmt(lbl_t_temp, "%.1f", toon_state.indoor_temp);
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
                lv_obj_align_to(lbl_t_temp_unit, lbl_t_temp, LV_ALIGN_OUT_RIGHT_TOP, 4, dim_unit_dy(tfont, uf));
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
        ui_obj_set_style_bg_color(tile_btn_mode_manual, lv_color_hex(on_program ? 0x243242 : 0x6a5424), 0);
        lv_obj_t * ml = lv_obj_get_child(tile_btn_mode_manual, 0);
        if (ml) ui_obj_set_style_text_color(ml, lv_color_hex(on_program ? 0x88aabb : 0xffffff), 0);
    }
    if (tile_btn_mode_program) {
        ui_obj_set_style_border_width(tile_btn_mode_program, on_program ? 2 : 0, 0);
        ui_obj_set_style_bg_color(tile_btn_mode_program, lv_color_hex(on_program ? 0x2f6b6b : 0x243242), 0);
        if (lbl_t_program) {
            ui_label_set_text(lbl_t_program, tr("Programma", "Program"));
            ui_obj_set_style_text_color(lbl_t_program, lv_color_hex(on_program ? 0xffffff : 0x88aabb), 0);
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
                                              lv_color_hex(settings.home_light_mode ? 0xccddee : 0x243242), 0);
                }
                lv_obj_t * bl = lv_obj_get_child(tile_btn_preset[i], 0);
                if (bl) {
                    ui_obj_set_style_text_color(bl, lv_color_hex(settings.home_light_mode ? 0x223344 : 0xffffff), 0);
                }
            } else {
                /* Inactive button */
                ui_obj_set_style_border_width(tile_btn_preset[i], 0, 0);
                ui_obj_set_style_bg_color(tile_btn_preset[i],
                                          lv_color_hex(settings.home_light_mode ? 0xccddee : 0x243242), 0);
                lv_obj_t * bl = lv_obj_get_child(tile_btn_preset[i], 0);
                if (bl) {
                    ui_obj_set_style_text_color(bl, lv_color_hex(settings.home_light_mode ? 0x223344 : 0x88aabb), 0);
                }
            }
            ui_obj_set_style_opa(tile_btn_preset[i], LV_OPA_COVER, 0);
        }
    }

    if (lbl_t_burner) ui_label_set_text(lbl_t_burner, "");
    th_status_update();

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

        lv_coord_t th = tile_waste ? lv_obj_get_height(tile_waste) : 0;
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
                    fit_font(types[r], pk->labels, lv_obj_get_content_width(tile_waste) - tx - 4, 13);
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
                fit_font(lbl_waste_type, p1.labels, lv_obj_get_content_width(tile_waste) - 60, (n >= 2) ? 15 : 18);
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
                fit_font(lbl_waste_type_2, p2.labels, lv_obj_get_content_width(tile_waste) - 60, 14);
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

    /* Humidity tile is gone — humidity now lives on the Heater bottom strip.
       Keep the guarded write for any legacy reference. */
    if (toon_state.humidity > 0 && lbl_humid_val)
        ui_label_set_text_fmt(lbl_humid_val, "%.0f %%", toon_state.humidity);

    /* Energy tile — live power + cumulative gas. "Today" stays blank until
       we track a midnight-baseline; intent is to show kWh-since-midnight
       once that book-keeping lands. Skip when a marketplace integration
       has taken over this slot. */
    if (!slot_active[TILE_SLOT_ENERGY]) {
        if (lbl_energy_w) {
            if (energy_connected())
                ui_label_set_text_fmt(lbl_energy_w, "%.0f W", energy_power_w());
            else
                ui_label_set_text(lbl_energy_w, energy_offline_label());
        }
        /* Dynamic contract (#44): the current all-in price, top right,
         * coloured cheap / normal / expensive against today's quartiles,
         * plus the start of the cheapest 2-hour block. */
        if (lbl_energy_today) {
            double mk, q1, q3;
            if (ep_dynamic(EP_ELEC) && ep_market_at(EP_ELEC, (long)time(NULL), &mk)) {
                double p = ep_allin(EP_ELEC, mk);
                char pb[64];
                long cs; double ca;
                if (tile_energy && lv_obj_get_width(tile_energy) >= SX(300) &&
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

    /* Vent tile. Top-right line combines preset + remaining ("Auto", "High",
       "Timer 25m"); bottom line combines % + rpm + source ("100 % · 695 rpm
       · vremote"). All four physical signals (preset/pct/rpm/who) on two
       label widgets so the tile stays uncluttered. Skip the whole block
       when a marketplace integration has taken over the slot — the labels
       were already rewritten by render_tile_slot. */
    if (!slot_active[TILE_SLOT_VENT]) {
        int vent_hy = vent_homey_active();
        int vent_online = (settings.enable_vent || settings.client_mode || vent_hy) &&
                          vent_state.connected && (vent_state.itho_online != 0);

        if (!vent_online) {
            if (vent_fan_img) {
                ui_obj_add_flag(vent_fan_img, LV_OBJ_FLAG_HIDDEN);
                lv_anim_del(vent_fan_img, NULL);
                vent_anim_period_ms = -1;
            }
            if (vent_btn_low)   ui_obj_add_flag(vent_btn_low,   LV_OBJ_FLAG_HIDDEN);
            if (vent_btn_high)  ui_obj_add_flag(vent_btn_high,  LV_OBJ_FLAG_HIDDEN);
            if (vent_btn_auto)  ui_obj_add_flag(vent_btn_auto,  LV_OBJ_FLAG_HIDDEN);
            if (vent_btn_timer) ui_obj_add_flag(vent_btn_timer, LV_OBJ_FLAG_HIDDEN);
            if (lbl_boiler_state) {
                ui_label_set_text(lbl_boiler_state, "");
                ui_obj_add_flag(lbl_boiler_state, LV_OBJ_FLAG_HIDDEN);
            }
            if (lbl_boiler_pressure) {
                ui_label_set_text(lbl_boiler_pressure, "");
                ui_obj_add_flag(lbl_boiler_pressure, LV_OBJ_FLAG_HIDDEN);
            }
            if (lbl_vent_offline) {
                const char * off_txt = (!settings.enable_vent && !settings.client_mode && !vent_hy)
                    ? tr("Geen instellingen", "No settings")
                    : tr("Offline", "Offline");
                ui_label_set_text(lbl_vent_offline, off_txt);
                if (tile_vent)
                    fit_font(lbl_vent_offline, off_txt,
                             lv_obj_get_content_width(tile_vent) - SX(16), 22);
                ui_obj_clear_flag(lbl_vent_offline, LV_OBJ_FLAG_HIDDEN);
            }
        } else {
            if (lbl_vent_offline) ui_obj_add_flag(lbl_vent_offline, LV_OBJ_FLAG_HIDDEN);
            if (vent_fan_img && !vent_narrow) ui_obj_clear_flag(vent_fan_img, LV_OBJ_FLAG_HIDDEN);
            if (vent_btn_low)     ui_obj_clear_flag(vent_btn_low,     LV_OBJ_FLAG_HIDDEN);
            if (vent_btn_high)    ui_obj_clear_flag(vent_btn_high,    LV_OBJ_FLAG_HIDDEN);
            if (vent_btn_auto)    ui_obj_clear_flag(vent_btn_auto,    LV_OBJ_FLAG_HIDDEN);
            if (vent_btn_timer)   ui_obj_clear_flag(vent_btn_timer,   LV_OBJ_FLAG_HIDDEN);
            if (lbl_boiler_state) ui_obj_clear_flag(lbl_boiler_state, LV_OBJ_FLAG_HIDDEN);
            if (lbl_boiler_pressure) ui_obj_clear_flag(lbl_boiler_pressure, LV_OBJ_FLAG_HIDDEN);

            /* Same snapshot trick as last_source — fan_info is a non-
             * volatile char[] written by another thread; memcpy a local
             * copy each refresh to dodge stale-cache reads. */
            char fi_local[16];
            memcpy(fi_local, (const char *)vent_state.fan_info,
                   sizeof(fi_local));
            fi_local[sizeof(fi_local) - 1] = 0;
            /* Current Itho firmware no longer publishes FanInfo, so fall
             * back to last_cmd (itho/lastcmd MQTT) for the live mode. Both
             * are already swap-corrected to the user-intent label. */
            if (!fi_local[0]) {
                memcpy(fi_local, (const char *)vent_state.last_cmd,
                       sizeof(fi_local));
                fi_local[sizeof(fi_local) - 1] = 0;
            }
            /* Title is the clean mode word ("Low"/"High"/"Auto"/"Manual"/
             * "Timer 20m"); vent_mode_label() maps the raw "speed:N" the
             * slider produces to "Manual". The source ("via API"/"via TOON")
             * stays on the lower line only. fi_local is still used below for
             * the per-button highlight. */
            const char * preset_pretty = vent_mode_label();
            char vshown[32];
            if (vent_state.remaining_min > 0)
                snprintf(vshown, sizeof vshown, "%s %dm",
                         preset_pretty, vent_state.remaining_min);
            else
                snprintf(vshown, sizeof vshown, "%s", preset_pretty);
            if (lbl_boiler_state) {
                ui_label_set_text(lbl_boiler_state, vshown);
                /* Shrink the font (no truncation) so the mode label never collides
                 * with the "Vent" title in a narrow custom tile. */
                if (tile_vent) {
                    /* the room the title leaves (measured: "Ventilatie" is
                     * wider than the 64 px this assumed, user photo) */
                    lv_obj_t * vt = lbl_title_slot[TILE_SLOT_VENT];
                    int tw = (vt && !lv_obj_has_flag(vt, LV_OBJ_FLAG_HIDDEN)) ? lv_obj_get_width(vt) + SX(10) : 0;
                    if (tw < SX(40)) tw = SX(40);
                    fit_font(lbl_boiler_state, vshown,
                             lv_obj_get_content_width(tile_vent) - tw, 18);
                }
            }

            /* Highlight whichever preset button matches the current fan_info
             * (Timer wins when a countdown is running). White border = active,
             * 0 = idle. ventilation.c already translates wire→user-intent. */
            int act_low   = strcmp(fi_local, "low")    == 0;
            int act_high  = strcmp(fi_local, "high")   == 0;
            int act_auto  = strcmp(fi_local, "auto")   == 0
                         || strcmp(fi_local, "medium") == 0
                         || strcmp(fi_local, "off")    == 0;   /* Homey: the button is "Uit" */
            if (vent_btn_auto) {
                lv_obj_t * al = lv_obj_get_child(vent_btn_auto, 0);
                if (al) ui_label_set_text(al, vent_hy ? tr("Uit", "Off") : tr("Auto", "Auto"));
            }
            int act_timer = strncasecmp(fi_local, "timer", 5) == 0
                         || vent_state.remaining_min > 0;
            if (act_timer) { act_low = act_high = act_auto = 0; }
            if (vent_btn_low)
                ui_obj_set_style_border_width(vent_btn_low,   act_low   ? 2 : 0, 0);
            if (vent_btn_high)
                ui_obj_set_style_border_width(vent_btn_high,  act_high  ? 2 : 0, 0);
            if (vent_btn_auto)
                ui_obj_set_style_border_width(vent_btn_auto,  act_auto  ? 2 : 0, 0);
            if (vent_btn_timer)
                ui_obj_set_style_border_width(vent_btn_timer, act_timer ? 2 : 0, 0);

            if (lbl_boiler_pressure) {
                /* Classify source into a 3-char tag so the line stays compact:
                   API = HTML/vremote (toonui or HA), RF  = physical radio remote,
                   BTN = Itho front-panel button, ???  = anything unrecognised. */
                char src_local[64];
                memcpy(src_local, (const char *)vent_state.last_source,
                       sizeof(src_local));
                src_local[sizeof(src_local) - 1] = 0;
                const char * src_tag = "?";
                const char * s = src_local;
                int api_src = (strstr(s, "vremote") || strstr(s, "HTML")) ? 1 : 0;
                if      (api_src)                                   src_tag = "API";
                else if (strstr(s, "RFT")     || strstr(s, "RF"))   src_tag = "RF";
                else if (strstr(s, "button")  || strstr(s, "Itho")) src_tag = "BTN";
                else if (s[0])                                      src_tag = s;
                /* If the source looks like a vremote/HTML call AND we issued one
                 * locally within the last 90 s, attribute it to TOON. Itho can't
                 * distinguish callers — this is our only signal. */
                if (api_src && vent_local_press_ms != 0 &&
                    (lv_tick_get() - vent_local_press_ms) < 90000) {
                    src_tag = "TOON";
                }
                if (vent_hy) {
                    /* relays via Homey: no % / rpm, the Shelly's power if it reports it */
                    double w = vent_homey_watts();
                    if (w >= 0) ui_label_set_text_fmt(lbl_boiler_pressure, "%.0f W\nvia Homey", w);
                    else        ui_label_set_text(lbl_boiler_pressure, "via Homey");
                } else
                ui_label_set_text_fmt(lbl_boiler_pressure,
                                      tr("%d%%  %drpm\nvia %s", "%d%%  %drpm\nvia %s"),
                                      vent_state.speed_pct,
                                      vent_state.fan_rpm,
                                      src_tag);
            }

            /* Spin tracks the real fan rpm. */
            vent_apply_fan_anim(vent_state.fan_rpm);
        }
    }

    /* Pinned device quick-tiles — live state from ha_devices[]. */
    for (int p = 0; p < home_pin_count; p++) {
        home_pin_t * P = &home_pins[p];
        if (!P->lbl) continue;
        int di = pin_dev(p);
        if (di < 0) {                               /* device removed meanwhile */
            ui_label_set_text_fmt(P->lbl, tr("%s  (verwijderd)", "%s  (removed)"), P->name);
            continue;
        }
        ha_device_t * D = &ha_devices[di];
        if (!ha_state.connected) {
            ui_label_set_text_fmt(P->lbl, tr("%s  (HA offline)", "%s  (HA offline)"), D->name);
            continue;
        }
        if (D->type == HADEV_COVER) {
            char st[sizeof D->state];
            ha_device_get_state(di, st, sizeof st);   /* written by the HA thread */
            const char * s = st[0] ? st : "?";
            char pretty[24];
            snprintf(pretty, sizeof pretty, "%c%s",
                     (s[0] >= 'a' && s[0] <= 'z') ? s[0] - 'a' + 'A' : s[0], s + 1);
            ui_label_set_text_fmt(P->lbl, "%s  %s %d%%", D->name, pretty,
                                  D->position >= 0 ? D->position : 0);
            if (P->slider && D->position >= 0)
                lv_slider_set_value(P->slider, D->position, LV_ANIM_ON);
        } else if (D->type == HADEV_LIGHT || D->type == HADEV_SWITCH) {
            const char * st = !D->available ? tr("offline", "offline")
                                            : (D->on ? tr("aan", "on") : tr("uit", "off"));
            if (D->type == HADEV_LIGHT && D->available && D->on && D->brightness > 0)
                ui_label_set_text_fmt(P->lbl, tr("%s  aan %d%%", "%s  on %d%%"), D->name, D->brightness * 100 / 255);
            else
                ui_label_set_text_fmt(P->lbl, "%s  %s", D->name, st);
            if (P->btn_lbl) {
                ui_label_set_text(P->btn_lbl, D->on ? tr("Aan", "On") : tr("Uit", "Off"));
                ui_obj_set_style_text_color(P->btn_lbl, lv_color_hex(settings.home_light_mode && !D->on ? 0x1e2838 : 0xffffff), 0);
            }
            if (P->btn) ui_obj_set_style_bg_color(P->btn,
                            lv_color_hex(D->on ? THEME_ACCENT_BLUE   /* "on", same as Lights/Hue */
                                               : (settings.home_light_mode ? 0xd0d8e2 : 0x3a4658)), 0);
            if (P->slider && D->type == HADEV_LIGHT) {
                if (D->on && D->brightness > 0)
                    lv_slider_set_value(P->slider, D->brightness * 100 / 255, LV_ANIM_OFF);
                else if (!D->on)
                    lv_slider_set_value(P->slider, 0, LV_ANIM_OFF);
            }
        }
        /* script/scene: static label + Run button, nothing to refresh */
    }


    /* Energy bottom tile: live power only (gas removed per CR10) */
    if (lbl_bot_energy) {
        if (energy_connected()) {
            ui_label_set_text_fmt(lbl_bot_energy, "%.0f W", energy_power_w());
        } else {
            ui_label_set_text(lbl_bot_energy, energy_offline_label());
        }
    }
    if (lbl_bot_weather && lv_label_get_text(lbl_bot_weather)
        && strcmp(lv_label_get_text(lbl_bot_weather), "...") == 0)
        ui_label_set_text(lbl_bot_weather, tr("(binnenkort)", "(soon)"));
    if (lbl_bot_waste) {
        if (waste_state.connected) {
            char date[16], labels[40];
            waste_next_pickup(date, sizeof(date), labels, sizeof(labels));
            if (date[0]) {
                /* "YYYY-MM-DD" → "DD-M" short. Keep label tight. */
                int y = atoi(date), mo = atoi(date+5), d = atoi(date+8);
                (void)y;
                ui_label_set_text_fmt(lbl_bot_waste, "%d-%d  %s", d, mo, labels);
            } else {
                ui_label_set_text(lbl_bot_waste, tr("geen", "none"));
            }
        } else {
            ui_label_set_text(lbl_bot_waste, "...");
        }
    }

    /* Water tile: only show values when water meter is connected (CR10) */
    if (!slot_active[TILE_SLOT_WATER]) {
        if (!water_available()) {                       /* energy.h: every water source */
            if (lbl_inbox_main) ui_label_set_text(lbl_inbox_main, "--");
            if (lbl_inbox_sub)  ui_label_set_text(lbl_inbox_sub, "");
        } else {
            if (lbl_inbox_main)
                { char wb[32]; water_main_text(wb, sizeof wb); ui_label_set_text(lbl_inbox_main, wb); }
            if (lbl_inbox_sub) {
                float lpm = water_now_lpm(), sl = water_session_l();
                if (lpm > 0.05f)
                    ui_label_set_text_fmt(lbl_inbox_sub, "%.1f L/min  +%.1f L", lpm, sl);
                else if (sl > 0)
                    ui_label_set_text_fmt(lbl_inbox_sub, tr("+%.1f L zojuist getapt", "+%.1f L just poured"), sl);
                else
                    ui_label_set_text(lbl_inbox_sub, "0.0 L/min");
            }
        }
    }
    /* (water_spinner visibility decided ONCE at the bottom of refresh_cb
     * with the proper water_available() + >0.05 LPM gate. This earlier copy
     * was a splat-recovery duplicate with a too-loose 0.01 threshold and
     * no connected check, so meter wobble or stale data could leave the
     * spinner running indefinitely. Dropped.) */

    /* Outside tile — current temp + short description. */
    if (lbl_outside_main) {
        if (weather_state.connected)
            ui_label_set_text_fmt(lbl_outside_main, "%.1f°C", weather_display_temp());
        else
            ui_label_set_text(lbl_outside_main, "-- C");
    }

    /* Forecast band: honour settings.forecast_mode (auto / forced hourly /
       forced daily). Forced-hourly still falls back to daily if the hourly
       fetch has nothing yet. */
    home_band_fill();
    /* Show the spinner only while water is actually flowing. */
    if (water_spinner) {
        if (water_now_lpm() > 0.05f)                    /* 0 without a source */
            ui_obj_clear_flag(water_spinner, LV_OBJ_FLAG_HIDDEN);
        else
            ui_obj_add_flag(water_spinner, LV_OBJ_FLAG_HIDDEN);
    }

    /* Outside tile — current temp + short description on second line. */
    if (lbl_outside_main && weather_state.connected) {
        ui_label_set_text_fmt(lbl_outside_main, "%.1f°C",
                              weather_display_temp());
    }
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

    /* Family tile (Life360). Name prefix + scrolling address. When HA
     * integration is off there's no poller to populate ha_state, so
     * surface that explicitly instead of leaving a pair of stale "?"s
     * that could be mistaken for "in transit" or "out of range".
     * Skip when a marketplace integration owns this slot. */
    if (!slot_active[TILE_SLOT_FAMILY]) {
        int ha_up = settings.enable_ha || (settings.client_mode && (ha_state.connected || ha_state.loc_a[0]));
        if (lbl_life360_a) {
            if (!ha_up)
                ui_label_set_text(lbl_life360_a, tr("HA offline", "HA offline"));
            else
                ui_label_set_text_fmt(lbl_life360_a, "%s: %s",
                    settings.life360_a_name[0] ? settings.life360_a_name : "A",
                    ha_state.loc_a[0] ? ha_state.loc_a : "?");
        }
        if (lbl_life360_b) {
            if (!ha_up)
                ui_label_set_text(lbl_life360_b, "");
            else
                ui_label_set_text_fmt(lbl_life360_b, "%s: %s",
                    settings.life360_b_name[0] ? settings.life360_b_name : "B",
                    ha_state.loc_b[0]   ? ha_state.loc_b   : "?");
        }
        if (lbl_life360_c) {
            if (!ha_up || !settings.life360_c_entity[0])
                ui_label_set_text(lbl_life360_c, "");
            else
                ui_label_set_text_fmt(lbl_life360_c, "%s: %s",
                    settings.life360_c_name[0] ? settings.life360_c_name : "C",
                    ha_state.loc_c[0]   ? ha_state.loc_c   : "?");
        }
    }

    /* Energy bottom tile: live power + cumulative gas. */
    /* Energy bottom tile: live power only (gas removed per CR10) */
    if (lbl_bot_energy) {
        if (energy_connected()) {
            ui_label_set_text_fmt(lbl_bot_energy, "%.0f W", energy_power_w());
        } else {
            ui_label_set_text(lbl_bot_energy, energy_offline_label());
        }
    }
    if (lbl_bot_weather && lv_label_get_text(lbl_bot_weather)
        && strcmp(lv_label_get_text(lbl_bot_weather), "...") == 0)
        ui_label_set_text(lbl_bot_weather, tr("(binnenkort)", "(soon)"));
    if (lbl_bot_waste) {
        if (waste_state.connected) {
            char date[16], labels[40];
            waste_next_pickup(date, sizeof(date), labels, sizeof(labels));
            if (date[0]) {
                /* "YYYY-MM-DD" → "DD-M" short. Keep label tight. */
                int y = atoi(date), mo = atoi(date+5), d = atoi(date+8);
                (void)y;
                ui_label_set_text_fmt(lbl_bot_waste, "%d-%d  %s", d, mo, labels);
            } else {
                ui_label_set_text(lbl_bot_waste, tr("geen", "none"));
            }
        } else {
            ui_label_set_text(lbl_bot_waste, "...");
        }
    }

    /* Water tile: only show values when water meter is connected (CR10) */
    if (!slot_active[TILE_SLOT_WATER]) {
        if (!water_available()) {                       /* energy.h: every water source */
            if (lbl_inbox_main) ui_label_set_text(lbl_inbox_main, "--");
            if (lbl_inbox_sub)  ui_label_set_text(lbl_inbox_sub, "");
        } else {
            if (lbl_inbox_main)
                { char wb[32]; water_main_text(wb, sizeof wb); ui_label_set_text(lbl_inbox_main, wb); }
            if (lbl_inbox_sub) {
                float lpm = water_now_lpm(), sl = water_session_l();
                if (lpm > 0.05f)
                    ui_label_set_text_fmt(lbl_inbox_sub, "%.1f L/min  +%.1f L", lpm, sl);
                else if (sl > 0)
                    ui_label_set_text_fmt(lbl_inbox_sub, tr("+%.1f L zojuist getapt", "+%.1f L just poured"), sl);
                else
                    ui_label_set_text(lbl_inbox_sub, "0.0 L/min");
            }
        }
    }
    /* (water_spinner visibility decided ONCE at the bottom of refresh_cb
     * with the proper water_available() + >0.05 LPM gate. This earlier copy
     * was a splat-recovery duplicate with a too-loose 0.01 threshold and
     * no connected check, so meter wobble or stale data could leave the
     * spinner running indefinitely. Dropped.) */

    /* Outside tile — current temp + short description. */
    if (lbl_outside_main) {
        if (weather_state.connected)
            ui_label_set_text_fmt(lbl_outside_main, "%.1f°C", weather_display_temp());
        else
            ui_label_set_text(lbl_outside_main, "-- C");
    }

    /* Energy bottom tile: live power only (gas removed per CR10) */
    if (lbl_bot_energy) {
        if (energy_connected()) {
            ui_label_set_text_fmt(lbl_bot_energy, "%.0f W", energy_power_w());
        } else {
            ui_label_set_text(lbl_bot_energy, energy_offline_label());
        }
    }
    /* (Old splat-recovered "(soon)" override block removed — it was
       clobbering the real waste-pickup text written earlier in this
       refresh callback.) */

    /* Water tile: only show values when water meter is connected (CR10) */
    if (!slot_active[TILE_SLOT_WATER]) {
        if (!water_available()) {
            if (lbl_inbox_main) ui_label_set_text(lbl_inbox_main, "--");
            if (lbl_inbox_sub)  ui_label_set_text(lbl_inbox_sub, "");
        } else {
            if (lbl_inbox_main)
                { char wb[32]; water_main_text(wb, sizeof wb); ui_label_set_text(lbl_inbox_main, wb); }
            if (lbl_inbox_sub)
                ui_label_set_text_fmt(lbl_inbox_sub, "%.1f L/min", water_now_lpm());
        }
    }

    /* Devices button: only once some device backend is configured (Hue and
     * Z-Wave lists arrive asynchronously, so this is decided per tick). */
    {
        int dv = devices_btn && devices_hub_available();
        if (devices_btn) {
            if (dv) ui_obj_clear_flag(devices_btn, LV_OBJ_FLAG_HIDDEN);
            else    ui_obj_add_flag(devices_btn, LV_OBJ_FLAG_HIDDEN);
        }
        int off = dv ? 52 : 0;                    /* envelopes one slot left of it */
        if (envelope_btn)   ui_obj_align(envelope_btn,   LV_ALIGN_TOP_RIGHT,  -66 - off, 4);
        if (envelope_badge) ui_obj_align(envelope_badge, LV_ALIGN_TOP_RIGHT,  -60 - off, 2);
        if (update_env_btn) ui_obj_align(update_env_btn, LV_ALIGN_TOP_RIGHT, -118 - off, 4);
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
            /* In custom layout, the layout decides visibility — don't un-hide a
             * tile the user removed/hid (the offline pass only covers 4 of 5). */
            if (settings.custom_layout_enabled) {
                const layout_tile_t * L = layout_find(p0_type[i]);
                if (!L || !L->visible) { ui_obj_add_flag(p0[i], LV_OBJ_FLAG_HIDDEN); continue; }
            }
            ui_obj_clear_flag(p0[i], LV_OBJ_FLAG_HIDDEN);
        }
        if (home_page1) ui_obj_add_flag(home_page1, LV_OBJ_FLAG_HIDDEN);
        if (home_page2) ui_obj_add_flag(home_page2, LV_OBJ_FLAG_HIDDEN);
        /* ticker belongs to page 0 — show it again (if news is on, and the
         * custom layout hasn't hidden it). */
        if (news_ticker && settings.news_enabled) {
            const layout_tile_t * L = settings.custom_layout_enabled ? layout_find(LT_NEWS_TICKER) : NULL;
            if (!settings.custom_layout_enabled || (L && L->visible)) {
                if (news_box) ui_obj_clear_flag(news_box, LV_OBJ_FLAG_HIDDEN);
                ui_obj_clear_flag(news_ticker, LV_OBJ_FLAG_HIDDEN);
            } else {
                if (news_box) ui_obj_add_flag(news_box, LV_OBJ_FLAG_HIDDEN);
                ui_obj_add_flag(news_ticker, LV_OBJ_FLAG_HIDDEN);
            }
        }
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
        /* hide the page-0 ticker so it doesn't draw over the page-2 slots */
        if (news_box) ui_obj_add_flag(news_box, LV_OBJ_FLAG_HIDDEN);
        if (news_ticker) ui_obj_add_flag(news_ticker, LV_OBJ_FLAG_HIDDEN);
    }
    if (tile_rain) {
        const layout_tile_t * Lr = settings.custom_layout_enabled ? layout_find(LT_RAINFALL) : NULL;
        if (Lr && Lr->page == 0) {
            if (n == 0 && Lr->visible) ui_obj_clear_flag(tile_rain, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_rain, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (tile_smartplug) {
        const layout_tile_t * Lsp = settings.custom_layout_enabled ? layout_find(LT_SMARTPLUG) : NULL;
        if (Lsp && Lsp->page == 0) {
            if (n == 0 && Lsp->visible) ui_obj_clear_flag(tile_smartplug, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_smartplug, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (tile_climate) {
        const layout_tile_t * Lc = settings.custom_layout_enabled ? layout_find(LT_CLIMATE) : NULL;
        if (Lc && Lc->page == 0) {
            if (n == 0 && Lc->visible) ui_obj_clear_flag(tile_climate, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_climate, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (tile_clockstudio) {
        const layout_tile_t * Lk = settings.custom_layout_enabled ? layout_find(LT_CLOCKSTUDIO) : NULL;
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
        const layout_tile_t * Ld = settings.custom_layout_enabled ? layout_find(LT_THERMO_DIAL) : NULL;
        if (Ld && Ld->page == 0) {
            if (n == 0 && Ld->visible) ui_obj_clear_flag(tile_tdial, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_tdial, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (tile_wxnow) {
        const layout_tile_t * Lx = settings.custom_layout_enabled ? layout_find(LT_WEATHER_NOW) : NULL;
        if (Lx && Lx->page == 0) {
            if (n == 0 && Lx->visible) ui_obj_clear_flag(tile_wxnow, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_wxnow, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (tile_wifiqr) {
        const layout_tile_t * Lw = settings.custom_layout_enabled ? layout_find(LT_WIFIQR) : NULL;
        if (Lw && Lw->page == 0) {
            if (n == 0 && Lw->visible) ui_obj_clear_flag(tile_wifiqr, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_wifiqr, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (tile_radar) {
        const layout_tile_t * Lr = settings.custom_layout_enabled ? layout_find(LT_RADAR) : NULL;
        if (Lr && Lr->page == 0) {
            if (n == 0 && Lr->visible) ui_obj_clear_flag(tile_radar, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_radar, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (tile_camera) {
        const layout_tile_t * Lc = settings.custom_layout_enabled ? layout_find(LT_CAMERA) : NULL;
        if (Lc && Lc->page == 0) {
            if (n == 0 && Lc->visible) ui_obj_clear_flag(tile_camera, LV_OBJ_FLAG_HIDDEN);
            else ui_obj_add_flag(tile_camera, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (tile_hflows) {
        const layout_tile_t * Lf = settings.custom_layout_enabled ? layout_find(LT_HOMEY_FLOWS) : NULL;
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
            /* If slot 0 is auto-rotating and unassigned, open the currently displayed item */
            if (i == 0 && settings.tile_rotate_enabled && settings.tile_rotate_members[0] &&
                (!b0 || !b0[0]) && g_current_rot_id[0]) {
                if (open_integration_by_id(g_current_rot_id)) return;
            }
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
}
static void on_page1_slot_longpress(lv_event_t * e) {
    int slot = (int)(intptr_t)lv_event_get_user_data(e);
    screen_settings_open_tile_slot_single_modal(slot);
}
void screen_home_dismiss_modals(void) {
    wq_close_big();
    if (news_modal) {
        lv_obj_del_async(news_modal);
        news_modal = NULL;
    }
    if (map_modal) {
        /* Auto-dim / auto-home land here, possibly mid-download: stop the
         * map timer now, not just the modal (map_tick would paint freed objs). */
        lv_obj_t * m = map_modal;
        map_forget();
        lv_obj_del_async(m);
    }
}

void screen_home_reset_to_main(void) {
    screen_home_dismiss_modals();
    if (home_tile_page != 0) home_show_page(0);
}
/* Headless-sim helper: page 2 is gesture-only, so the sim can't swipe to it. */
void screen_home_force_page(int n) { home_show_page(n); }

static void on_home_gesture(lv_event_t * e) {
    (void)e;
    lv_indev_t * indev = lv_indev_get_act();
    if (!indev) return;
    lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    lv_point_t p; lv_indev_get_point(indev, &p);
    /* When already on page 2, any right-swipe returns to page 0. A custom page 2
     * is full-screen+opaque so the touch lands left of x≈556 (over the covered
     * thermostat zone) — gating the back-swipe on x there left the user stuck on
     * page 2 (BUG 8). The lights shortcut only applies on page 0. */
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
     * Left of it (the thermostat) keeps the swipe-right-for-lights shortcut. */
    if (p.x >= 556) {
        if (dir == LV_DIR_LEFT) {
            lv_indev_wait_release(indev);
            home_show_page(1);
        }
    } else if (dir == LV_DIR_RIGHT) {
        lv_indev_wait_release(indev);
        open_devices_hub();
    }
}

static void news_modal_close(lv_event_t * e) {
    if (e) lv_event_stop_bubbling(e);
    if (news_modal) {
        lv_obj_del_async(news_modal);
        news_modal = NULL;
        news_pane = NULL;
        news_body_lbl = NULL;
        news_body_title = NULL;
        news_list = NULL;
    }
}
/* Show the i-th article's title + summary in the reading pane. */
static void news_show_body(int i) {
    if (news_pane) lv_obj_scroll_to_y(news_pane, 0, LV_ANIM_OFF);
    if (news_count() == 0) {
        if (news_body_title) ui_label_set_text(news_body_title, tr("Geen artikelen geladen", "No articles loaded"));
        if (news_body_lbl)   ui_label_set_text(news_body_lbl,
            tr("Er zijn nog geen nieuwsberichten opgehaald.\n\nControleer of de Toon verbinding heeft met internet en of de RSS-feed URL klopt in Instellingen -> Nieuwslezer.",
               "No news articles loaded yet.\n\nCheck if Toon is connected to the internet and verify the RSS feed URL in Settings -> Newsreader."));
        return;
    }
    char title[NEWS_TITLE_MAX] = "", body[NEWS_BODY_MAX] = "";
    news_item(i, title, sizeof title, NULL, 0);
    news_body(i, body, sizeof body);
    if (news_body_title) ui_label_set_text(news_body_title, title);
    if (news_body_lbl)   ui_label_set_text(news_body_lbl,
                             body[0] ? body : tr("(geen samenvatting beschikbaar)", "(no summary available)"));
}
static void on_news_item(lv_event_t * e) {
    news_show_body((int)(intptr_t)lv_event_get_user_data(e));
}
/* Live ticker scroll-speed change from Settings (px/sec). */
void screen_home_set_ticker_speed(int spd) {
    if (!news_ticker) return;
    /* Below ~33 px/s the offset moves <1px per 30ms refresh, so the integer
       scroll position steps once a second instead of gliding — looks broken
       and choppy. Floor it to a smooth value. */
    if (spd < 30) spd = 30;
    lv_obj_set_style_anim_speed(news_ticker, spd, 0);
    /* lv_label only reads anim_speed when it (re)builds the scroll animation
       inside lv_label_refr_text — setting the style alone leaves the running
       anim at its old speed. Re-apply the long mode to rebuild it now so the
       change is visible immediately rather than at the next headline rotation. */
    lv_label_set_long_mode(news_ticker, LV_LABEL_LONG_SCROLL_CIRCULAR);
}

/* Tap a feed header → toggle that feed's section collapsed/expanded. */
static void on_news_feed_toggle(lv_event_t * e) {
    int f = (int)(intptr_t)lv_event_get_user_data(e);
    if (f >= 0 && f < NEWS_MAX_FEEDS) news_collapsed[f] = !news_collapsed[f];
    news_list_rebuild();
}

/* Add one tappable headline row (article i) to the list. */
static void news_add_item_row(int i) {
    char ti[NEWS_TITLE_MAX];
    if (news_item(i, ti, sizeof ti, NULL, 0) != 0) return;
    lv_obj_t * b = lv_list_add_btn(news_list, NULL, ti);
    ui_obj_set_style_text_font(b, SF(16), 0);
    ui_obj_set_style_bg_color(b, lv_color_hex(settings.home_light_mode ? 0xffffff : 0x16243a), 0);
    lv_obj_add_event_cb(b, on_news_item, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    lv_obj_t * bl = lv_obj_get_child(b, lv_obj_get_child_cnt(b) - 1);
    if (bl) {
        lv_label_set_long_mode(bl, LV_LABEL_LONG_DOT);
        lv_obj_set_width(bl, lv_pct(100));
        ui_obj_set_style_text_color(bl, lv_color_hex(settings.home_light_mode ? 0x1e2838 : 0xffffff), 0);
    }
}

/* Rebuild the headline list grouped by feed, honouring per-feed collapse. */
static void news_list_rebuild(void) {
    if (!news_list) return;
    lv_obj_clean(news_list);
    int nf = news_feed_count();
    int n  = news_count();
    if (n == 0) {
        lv_obj_t * empty = lv_list_add_text(news_list, tr("Geen artikelen geladen", "No articles loaded"));
        ui_obj_set_style_text_font(empty, SF(16), 0);
        ui_obj_set_style_text_color(empty, lv_color_hex(settings.home_light_mode ? 0x687c94 : 0x8899aa), 0);
        return;
    }
    for (int f = 0; f < nf; f++) {
        char fname[64]; news_feed_name(f, fname, sizeof fname);
        int cnt = 0;
        for (int i = 0; i < n; i++) if (news_item_feed(i) == f) cnt++;
        char hdr[128];
        snprintf(hdr, sizeof hdr, "%s  %s  (%d)",
                 news_collapsed[f] ? LV_SYMBOL_RIGHT : LV_SYMBOL_DOWN, fname, cnt);
        lv_obj_t * h = lv_list_add_btn(news_list, NULL, hdr);
        ui_obj_set_style_text_font(h, SF(16), 0);
        ui_obj_set_style_bg_color(h, lv_color_hex(settings.home_light_mode ? 0xd0d8e2 : 0x24364f), 0);
        ui_obj_set_style_bg_opa(h, LV_OPA_COVER, 0);
        ui_obj_set_style_text_color(h, lv_color_hex(settings.home_light_mode ? 0x1e2838 : 0x9fd0ff), 0);
        lv_obj_add_event_cb(h, on_news_feed_toggle, LV_EVENT_CLICKED, (void *)(intptr_t)f);
        if (news_collapsed[f]) continue;
        for (int i = 0; i < n; i++)
            if (news_item_feed(i) == f) news_add_item_row(i);
    }
    /* No feed grouping (e.g. pre-upgrade data) → flat list. */
    if (nf == 0)
        for (int i = 0; i < n; i++) news_add_item_row(i);
}

static void on_news_tap(lv_event_t * e) {
    (void)e;
    if (news_modal) return;
    if (news_count() == 0) news_wake_fetch();
    news_modal_seq = news_seq();
    news_had_items = (news_count() > 0);
    news_modal = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(news_modal);
    lv_obj_set_size(news_modal, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(news_modal, 0, 0);
    ui_obj_set_style_bg_color(news_modal, lv_color_hex(0x000000), 0);
    ui_obj_set_style_bg_opa(news_modal, LV_OPA_70, 0);
    ui_obj_clear_flag(news_modal, LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_add_flag(news_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(news_modal, news_modal_close, LV_EVENT_CLICKED, NULL);

    lv_obj_t * card = lv_obj_create(news_modal);
    lv_obj_set_size(card, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(card, 0, 0);
    ui_obj_set_style_bg_color(card, lv_color_hex(settings.home_light_mode ? 0xffffff : 0x16243a), 0);
    lv_obj_set_style_radius(card, 0, 0);
    ui_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    ui_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);   /* swallow taps */

    int margin_x = SX(12);
    int top_y    = (DISP_VER < 600) ? 50 : 56;
    int bot_pad  = SY(12);
    int avail_w  = LV_HOR_RES - (margin_x * 3);
    int list_w   = (avail_w * 44) / 100;
    int pane_w   = avail_w - list_w;
    int content_h = LV_VER_RES - top_y - bot_pad;

    lv_obj_t * t = lv_label_create(card);
    ui_obj_set_style_text_font(t, SF(24), 0);
    ui_obj_set_style_text_color(t, lv_color_hex(settings.home_light_mode ? 0x1e2838 : 0xffffff), 0);
    ui_label_set_text(t, tr("Nieuws", "News"));
    ui_obj_align(t, LV_ALIGN_TOP_LEFT, SX(16), (top_y - 24) / 2);

    news_list = lv_list_create(card);
    lv_obj_set_size(news_list, list_w, content_h);
    lv_obj_set_pos(news_list, margin_x, top_y);
    ui_obj_set_style_bg_color(news_list, lv_color_hex(settings.home_light_mode ? 0xf0f4f8 : 0x0e1a2a), 0);
    /* Start with every feed expanded; headers collapse/expand on tap. */
    for (int f = 0; f < NEWS_MAX_FEEDS; f++) news_collapsed[f] = false;
    news_list_rebuild();

    /* Reading pane (right) — full-height vertically scrollable column holding
       both the selected article's title and full body text. */
    news_pane = lv_obj_create(card);
    lv_obj_set_size(news_pane, pane_w, content_h);
    lv_obj_set_pos(news_pane, margin_x + list_w + margin_x, top_y);
    ui_obj_set_style_bg_color(news_pane, lv_color_hex(settings.home_light_mode ? 0xf0f4f8 : 0x0e1a2a), 0);
    ui_obj_set_style_border_width(news_pane, 0, 0);
    lv_obj_set_style_radius(news_pane, 10, 0);
    lv_obj_set_style_pad_all(news_pane, SX(12), 0);
    lv_obj_set_style_pad_row(news_pane, SY(10), 0);
    lv_obj_set_flex_flow(news_pane, LV_FLEX_FLOW_COLUMN);
    ui_obj_add_flag(news_pane, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(news_pane, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(news_pane, LV_SCROLLBAR_MODE_AUTO);

    news_body_title = lv_label_create(news_pane);
    ui_obj_set_style_text_font(news_body_title, SF(20), 0);
    ui_obj_set_style_text_color(news_body_title, lv_color_hex(settings.home_light_mode ? 0x1e2838 : 0xffffff), 0);
    lv_label_set_long_mode(news_body_title, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(news_body_title, lv_pct(100));

    news_body_lbl = lv_label_create(news_pane);
    ui_obj_set_style_text_font(news_body_lbl, SF(16), 0);
    ui_obj_set_style_text_color(news_body_lbl, lv_color_hex(settings.home_light_mode ? 0x334455 : 0xcdd9e6), 0);
    lv_obj_set_style_text_line_space(news_body_lbl, SY(4), 0);
    lv_label_set_long_mode(news_body_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(news_body_lbl, lv_pct(100));

    /* Top-right "X" close button — created last and moved to foreground so it is
       unconditionally on top of the reading pane and everything else */
    lv_obj_t * x = lv_btn_create(card);
    int x_w = (DISP_HOR < 1000) ? 80 : 88;
    lv_obj_set_size(x, x_w, top_y);
    ui_obj_align(x, LV_ALIGN_TOP_RIGHT, 0, 0);
    ui_obj_set_style_bg_color(x, lv_color_hex(settings.home_light_mode ? 0xd0d8e2 : 0x33445a), 0);
    lv_obj_set_style_radius(x, 0, 0);
    lv_obj_set_ext_click_area(x, 25);
    lv_obj_add_event_cb(x, news_modal_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t * xl = lv_label_create(x);
    ui_label_set_text(xl, LV_SYMBOL_CLOSE);
    ui_obj_set_style_text_font(xl, SF(22), 0);
    ui_obj_set_style_text_color(xl, lv_color_hex(settings.home_light_mode ? 0x1e2838 : 0xffffff), 0);
    lv_obj_center(xl);
    lv_obj_move_foreground(x);

    news_show_body(0);
    lv_obj_move_foreground(news_modal);
}

/* Open the news reader from elsewhere (e.g. Settings → News) so it's reachable
   even when the home-screen ticker is turned off. */
void screen_home_open_news(void) { on_news_tap(NULL); }

/* ===================== Life360 location map ===========================
 * Tapping the Family tile opens a map of the tracked person's current GPS.
 * We fetch a 2x2 block of OpenStreetMap raster tiles around their coordinate
 * (off the UI thread — downloads must never block LVGL) and overlay a marker.
 * A/B buttons switch between the two tracked people. */
#define MAP_TILE_DISP SX(200)      /* on-screen px per 256px OSM tile (downscaled to fit; SX-scaled for Toon 1) */
typedef struct { float lat, lon; int zoom; int gen; } map_req_t;

static int g_map_zoom   = 13;      /* OSM zoom level; lower = wider area / less detail */
static int g_map_person = 0;       /* which tracked person is shown */
static lv_obj_t  * map_box      = NULL;
static lv_obj_t  * map_imgs[4]  = {0};
static lv_obj_t  * map_marker   = NULL;
static lv_obj_t  * map_addr_lbl = NULL;
static lv_obj_t  * map_top_lbl  = NULL;   /* header: who + address */
static lv_obj_t  * map_btn_a    = NULL;
static lv_obj_t  * map_btn_b    = NULL;
static lv_obj_t  * map_btn_c    = NULL;
static lv_obj_t  * map_status   = NULL;
static lv_timer_t * map_timer   = NULL;
static volatile int g_map_ready = 0;            /* 0 loading, 1 ok, -1 fail */
static volatile int g_map_mx = 256, g_map_my = 256;  /* marker px in the 512 box */
/* Every zoom / person tap starts a new download thread. The generation lets
 * only the newest one publish: an older, slower fetch finishing last must
 * not overwrite the tiles or flip g_map_ready for the newer request. */
static volatile int g_map_gen = 0;

static void * map_fetch_thread(void * arg) {
    map_req_t r = *(map_req_t *)arg; free(arg);
    int z = r.zoom, n = 1 << z;
    double latrad = r.lat * M_PI / 180.0;
    double fx = (r.lon + 180.0) / 360.0 * n;
    double fy = (1.0 - asinh(tan(latrad)) / M_PI) / 2.0 * n;
    int left = (int)floor(fx - 0.5), top = (int)floor(fy - 0.5);
    int mx = (int)((fx - left) * 256.0);
    int my = (int)((fy - top) * 256.0);
    int ok = 1;
    /* Download into per-generation files, then rename into place only if
     * this is still the current request. */
    for (int row = 0; row < 2 && r.gen == g_map_gen; row++)
        for (int col = 0; col < 2 && r.gen == g_map_gen; col++) {
            int tx = left + col, ty = top + row;
            tx = ((tx % n) + n) % n;
            if (ty < 0) ty = 0;
            if (ty >= n) ty = n - 1;
            char cmd[400];
            snprintf(cmd, sizeof cmd,
                "curl -fsSL -m 12 -A 'freetoon-map/1.0' -o /tmp/map_g%d_%d.png "
                "'https://tile.openstreetmap.org/%d/%d/%d.png'",
                r.gen, row * 2 + col, z, tx, ty);
            if (system(cmd) != 0) ok = 0;
        }
    for (int i = 0; i < 4; i++) {
        char tmp[48], dst[32];
        snprintf(tmp, sizeof tmp, "/tmp/map_g%d_%d.png", r.gen, i);
        snprintf(dst, sizeof dst, "/tmp/map_%d.png", i);
        if (r.gen == g_map_gen && ok) rename(tmp, dst);
        else unlink(tmp);
    }
    if (r.gen != g_map_gen) return NULL;          /* superseded: publish nothing */
    g_map_mx = mx;
    g_map_my = my;
    g_map_ready = ok ? 1 : -1;
    return NULL;
}

static void map_tick(lv_timer_t * t) {
    (void)t;
    if (g_map_ready == 0) return;                 /* still downloading */
    if (map_timer) { lv_timer_del(map_timer); map_timer = NULL; }
    if (g_map_ready < 0) {
        if (map_status) ui_label_set_text(map_status, tr("Kaart laden mislukt (geen internet?)", "Map load failed (no internet?)"));
        return;
    }
    static const char * paths[4] = {
        "S:/tmp/map_0.png", "S:/tmp/map_1.png", "S:/tmp/map_2.png", "S:/tmp/map_3.png" };
    lv_img_cache_invalidate_src(NULL);            /* paths are reused — force reload */
    for (int i = 0; i < 4; i++) {
        if (!map_imgs[i]) continue;
        ui_img_set_src(map_imgs[i], paths[i]);
        lv_img_set_pivot(map_imgs[i], 0, 0);                  /* scale from top-left */
        lv_img_set_zoom(map_imgs[i], MAP_TILE_DISP);          /* 256 = 100%; downscale to fit */
        lv_obj_set_pos(map_imgs[i], (i % 2) * MAP_TILE_DISP, (i / 2) * MAP_TILE_DISP);
    }
    if (map_marker) {
        int mx = g_map_mx * MAP_TILE_DISP / 256;
        int my = g_map_my * MAP_TILE_DISP / 256;
        lv_obj_set_pos(map_marker, mx - 7, my - 7);
        ui_obj_clear_flag(map_marker, LV_OBJ_FLAG_HIDDEN);
    }
    if (map_status) ui_obj_add_flag(map_status, LV_OBJ_FLAG_HIDDEN);
}

static void start_map_fetch(int person) {
    if (person < 0 || person > 2) person = 0;
    g_map_person = person;
    float lat = person == 2 ? ha_state.lat_c : person == 1 ? ha_state.lat_b : ha_state.lat_a;
    float lon = person == 2 ? ha_state.lon_c : person == 1 ? ha_state.lon_b : ha_state.lon_a;
    const char * names[3] = { settings.life360_a_name, settings.life360_b_name, settings.life360_c_name };
    static const char * fallback[3] = { "A", "B", "C" };
    const char * who = names[person][0] ? names[person] : fallback[person];
    const char * loc = person == 2 ? (const char *)ha_state.loc_c
                     : person == 1 ? (const char *)ha_state.loc_b
                                   : (const char *)ha_state.loc_a;
    if (map_addr_lbl) ui_label_set_text_fmt(map_addr_lbl, "%s\n%s", who, loc[0] ? loc : "?");
    if (map_top_lbl)  ui_label_set_text_fmt(map_top_lbl, "%s  -  %s", who, loc[0] ? loc : "?");
    /* Highlight which person is selected. */
    if (map_btn_a) ui_obj_set_style_bg_color(map_btn_a,
                       lv_color_hex(person == 0 ? 0x2e6e3a : 0x2b3f5c), 0);
    if (map_btn_b) ui_obj_set_style_bg_color(map_btn_b,
                       lv_color_hex(person == 1 ? 0x2e6e3a : 0x2b3f5c), 0);
    if (map_btn_c) ui_obj_set_style_bg_color(map_btn_c,
                       lv_color_hex(person == 2 ? 0x2e6e3a : 0x2b3f5c), 0);
    if (map_marker)   ui_obj_add_flag(map_marker, LV_OBJ_FLAG_HIDDEN);
    if (map_status)   ui_obj_clear_flag(map_status, LV_OBJ_FLAG_HIDDEN);

    if (lat == 0.0f && lon == 0.0f) {
        if (map_status) ui_label_set_text(map_status, tr("Geen GPS-locatie bekend", "No GPS location known"));
        return;
    }
    if (map_status) ui_label_set_text(map_status, tr("Kaart laden...", "Loading map..."));
    g_map_ready = 0;
#ifdef WASM_BUILD
    /* WASM: no pthread + no system("curl"). Compute the 4 tile coords here
     * and hand them to wasm_map_kick (defined via EM_JS below), which fetches
     * the four OSM tiles in parallel and writes them into MEMFS at the same
     * /tmp/map_*.png paths the native thread uses. wasm_map_done() flips
     * g_map_ready so map_tick paints them. */
    {
        int z = g_map_zoom, n = 1 << z;
        double latrad = lat * M_PI / 180.0;
        double fx = (lon + 180.0) / 360.0 * n;
        double fy = (1.0 - asinh(tan(latrad)) / M_PI) / 2.0 * n;
        int left = (int)floor(fx - 0.5), topp = (int)floor(fy - 0.5);
        g_map_mx = (int)((fx - left) * 256.0);
        g_map_my = (int)((fy - topp) * 256.0);
        int tx[4], ty[4];
        for (int i = 0; i < 4; i++) {
            int rr = i / 2, cc = i % 2;
            int t  = ((left + cc) % n + n) % n;
            int v  = topp + rr;
            if (v < 0) v = 0; if (v >= n) v = n - 1;
            tx[i] = t; ty[i] = v;
        }
        extern void wasm_map_kick(int z,
            int tx0, int ty0, int tx1, int ty1,
            int tx2, int ty2, int tx3, int ty3);
        wasm_map_kick(z, tx[0],ty[0], tx[1],ty[1], tx[2],ty[2], tx[3],ty[3]);
    }
    if (!map_timer) map_timer = lv_timer_create(map_tick, 300, NULL);
    return;
#endif
    map_req_t * r = malloc(sizeof *r);
    if (!r) return;
    r->lat = lat; r->lon = lon; r->zoom = g_map_zoom;
    r->gen = ++g_map_gen;
    pthread_t th;
    if (pthread_create(&th, NULL, map_fetch_thread, r) == 0) pthread_detach(th);
    else { free(r); if (map_status) ui_label_set_text(map_status, tr("Kaart laden mislukt", "Map load failed")); return; }
    if (!map_timer) map_timer = lv_timer_create(map_tick, 300, NULL);
}

#ifdef WASM_BUILD
/* JS callback when the 4 OSM tile fetches finish (+1) or any fail (-1). */
EMSCRIPTEN_KEEPALIVE
void wasm_map_done(int rc) { g_map_ready = rc; }

/* JS-defined fetcher (EM_JS handles arbitrary commas in the body — EM_ASM
 * doesn't because the C preprocessor splits its args at top-level commas).
 * Goes through pwa_server's /api/tile proxy so the tile fetch is same-origin
 * (browsers block direct cross-origin fetches to tile.openstreetmap.org). */
EM_JS(void, wasm_map_kick, (int z,
                            int tx0, int ty0, int tx1, int ty1,
                            int tx2, int ty2, int tx3, int ty3), {
    var coords = [[tx0,ty0],[tx1,ty1],[tx2,ty2],[tx3,ty3]];
    Promise.all(coords.map(function(c, i) {
        var url  = '/api/tile?z=' + z + '&x=' + c[0] + '&y=' + c[1];
        var path = '/tmp/map_' + i + '.png';
        return fetch(url)
            .then(function(r) { return r.ok ? r.arrayBuffer() : Promise.reject(r.status); })
            .then(function(buf) {
                try { FS.unlink(path); } catch(e) {}
                FS.writeFile(path, new Uint8Array(buf));
            });
    })).then(function()  { Module._wasm_map_done(1); })
       .catch(function(e) { console.warn('[map] fetch fail:', e); Module._wasm_map_done(-1); });
});
#endif

/* Stop the map timer and forget every map widget. Must run whenever the
 * modal goes away: map_tick paints into map_imgs/map_status, so a timer
 * that outlives the modal writes into freed objects. */
static void map_forget(void) {
    if (map_timer) { lv_timer_del(map_timer); map_timer = NULL; }
    g_map_gen++;                                  /* in-flight download: publish nothing */
    map_modal = NULL;
    for (int i = 0; i < 4; i++) map_imgs[i] = NULL;
    map_box = map_marker = map_addr_lbl = map_status = NULL;
    map_top_lbl = map_btn_a = map_btn_b = map_btn_c = NULL;
}
/* Safety net for any other way the modal dies (e.g. the home screen being
 * deleted with the modal on it): clean up if it is still the current one. */
static void on_map_modal_delete(lv_event_t * e) {
    if (lv_event_get_target(e) == map_modal) map_forget();
}
static void map_close(lv_event_t * e) {
    (void)e;
    lv_obj_t * m = map_modal;
    map_forget();
    if (m) lv_obj_del(m);
}
static void on_map_a(lv_event_t * e) { (void)e; start_map_fetch(0); }
static void on_map_b(lv_event_t * e) { (void)e; start_map_fetch(1); }
static void on_map_c(lv_event_t * e) { (void)e; start_map_fetch(2); }
static void on_map_zoom_in(lv_event_t * e)  { (void)e; if (g_map_zoom < 18) { g_map_zoom++; start_map_fetch(g_map_person); } }
static void on_map_zoom_out(lv_event_t * e) { (void)e; if (g_map_zoom > 9)  { g_map_zoom--; start_map_fetch(g_map_person); } }

static void open_family_map(lv_event_t * e) {
    (void)e;
    if (check_slot_integration_open(1)) return;
    if (map_modal) return;

    map_modal = lv_obj_create(lv_scr_act());
    lv_obj_remove_style_all(map_modal);
    lv_obj_set_size(map_modal, LV_HOR_RES, LV_VER_RES);
    ui_obj_set_style_bg_color(map_modal, lv_color_hex(0x000000), 0);
    ui_obj_set_style_bg_opa(map_modal, LV_OPA_70, 0);
    ui_obj_add_flag(map_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(map_modal, map_close, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(map_modal, on_map_modal_delete, LV_EVENT_DELETE, NULL);

    lv_obj_t * card = lv_obj_create(map_modal);
    lv_obj_set_size(card, SX(640), SY(500));
    lv_obj_center(card);
    ui_obj_set_style_bg_color(card, lv_color_hex(0x16243a), 0);
    lv_obj_set_style_radius(card, 16, 0);
    ui_obj_set_style_border_width(card, 0, 0);
    ui_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * h = lv_label_create(card);
    ui_obj_set_style_text_font(h, SF(28), 0);
    ui_obj_set_style_text_color(h, lv_color_hex(0xffffff), 0);
    ui_label_set_text(h, tr("Locatie", "Location"));
    ui_obj_align(h, LV_ALIGN_TOP_LEFT, SX(16), SY(10));

    /* Header subtitle: who is selected + their address. */
    map_top_lbl = lv_label_create(card);
    ui_obj_set_style_text_font(map_top_lbl, SF(18), 0);
    ui_obj_set_style_text_color(map_top_lbl, lv_color_hex(0x9fd0ff), 0);
    lv_label_set_long_mode(map_top_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(map_top_lbl, SX(420));
    ui_obj_align(map_top_lbl, LV_ALIGN_TOP_LEFT, SX(150), SY(18));
    ui_label_set_text(map_top_lbl, "");

    /* Map area — 2x2 OSM tiles downscaled to MAP_TILE_DISP each. */
    map_box = lv_obj_create(card);
    lv_obj_set_size(map_box, MAP_TILE_DISP * 2, MAP_TILE_DISP * 2);
    ui_obj_align(map_box, LV_ALIGN_TOP_LEFT, SX(16), SY(52));
    ui_obj_set_style_bg_color(map_box, lv_color_hex(0x0e1a2a), 0);
    ui_obj_set_style_border_width(map_box, 0, 0);
    lv_obj_set_style_pad_all(map_box, 0, 0);
    lv_obj_set_style_radius(map_box, 8, 0);
    ui_obj_clear_flag(map_box, LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < 4; i++) {
        map_imgs[i] = lv_img_create(map_box);
        lv_obj_set_pos(map_imgs[i], (i % 2) * MAP_TILE_DISP, (i / 2) * MAP_TILE_DISP);
    }
    map_marker = lv_obj_create(map_box);
    lv_obj_set_size(map_marker, 14, 14);
    lv_obj_set_style_radius(map_marker, LV_RADIUS_CIRCLE, 0);
    ui_obj_set_style_bg_color(map_marker, lv_color_hex(0xff3030), 0);
    ui_obj_set_style_border_width(map_marker, 2, 0);
    ui_obj_set_style_border_color(map_marker, lv_color_hex(0xffffff), 0);
    ui_obj_add_flag(map_marker, LV_OBJ_FLAG_HIDDEN);

    map_status = lv_label_create(map_box);
    ui_obj_set_style_text_color(map_status, lv_color_hex(0xcdd9e6), 0);
    ui_obj_set_style_text_font(map_status, SF(20), 0);
    lv_obj_center(map_status);
    ui_label_set_text(map_status, tr("Kaart laden...", "Loading map..."));

    /* Right column: address + zoom + A/B switch + close. */
    int px = 16 + MAP_TILE_DISP * 2 + 16;     /* just right of the map */
    map_addr_lbl = lv_label_create(card);
    ui_obj_set_style_text_color(map_addr_lbl, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_text_font(map_addr_lbl, SF(18), 0);
    lv_label_set_long_mode(map_addr_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(map_addr_lbl, SX(168));
    ui_obj_align(map_addr_lbl, LV_ALIGN_TOP_LEFT, px, SY(56));

    /* Zoom −/+ */
    lv_obj_t * zo = lv_btn_create(card);
    lv_obj_set_size(zo, SX(78), SY(56));
    ui_obj_align(zo, LV_ALIGN_TOP_LEFT, px, SY(170));
    lv_obj_add_event_cb(zo, on_map_zoom_out, LV_EVENT_CLICKED, NULL);
    lv_obj_t * zol = lv_label_create(zo);
    ui_obj_set_style_text_font(zol, SF(28), 0);
    ui_label_set_text(zol, LV_SYMBOL_MINUS); lv_obj_center(zol);
    lv_obj_t * zi = lv_btn_create(card);
    lv_obj_set_size(zi, SX(78), SY(56));
    ui_obj_align(zi, LV_ALIGN_TOP_LEFT, px + SX(90), SY(170));
    lv_obj_add_event_cb(zi, on_map_zoom_in, LV_EVENT_CLICKED, NULL);
    lv_obj_t * zil = lv_label_create(zi);
    ui_obj_set_style_text_font(zil, SF(28), 0);
    ui_label_set_text(zil, LV_SYMBOL_PLUS); lv_obj_center(zil);

    map_btn_a = lv_btn_create(card);
    lv_obj_set_size(map_btn_a, SX(168), SY(50));
    ui_obj_align(map_btn_a, LV_ALIGN_TOP_LEFT, px, SY(240));
    lv_obj_add_event_cb(map_btn_a, on_map_a, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bal = lv_label_create(map_btn_a);
    ui_label_set_text(bal, settings.life360_a_name[0] ? settings.life360_a_name : "A");
    lv_obj_center(bal);

    if (settings.life360_b_entity[0]) {
        map_btn_b = lv_btn_create(card);
        lv_obj_set_size(map_btn_b, SX(168), SY(50));
        ui_obj_align(map_btn_b, LV_ALIGN_TOP_LEFT, px, SY(300));
        lv_obj_add_event_cb(map_btn_b, on_map_b, LV_EVENT_CLICKED, NULL);
        lv_obj_t * bbl = lv_label_create(map_btn_b);
        ui_label_set_text(bbl, settings.life360_b_name[0] ? settings.life360_b_name : "B");
        lv_obj_center(bbl);
    }

    if (settings.life360_c_entity[0]) {
        map_btn_c = lv_btn_create(card);
        lv_obj_set_size(map_btn_c, SX(168), SY(50));
        ui_obj_align(map_btn_c, LV_ALIGN_TOP_LEFT, px, SY(360));
        lv_obj_add_event_cb(map_btn_c, on_map_c, LV_EVENT_CLICKED, NULL);
        lv_obj_t * ccl = lv_label_create(map_btn_c);
        ui_label_set_text(ccl, settings.life360_c_name[0] ? settings.life360_c_name : "C");
        lv_obj_center(ccl);
    }

    lv_obj_t * x = lv_btn_create(card);
    int x_w = (DISP_HOR < 1000) ? 68 : 76;
    int x_h = (DISP_VER < 600) ? 46 : 50;
    lv_obj_set_size(x, x_w, x_h);
    ui_obj_align(x, LV_ALIGN_TOP_RIGHT, SX(-10), SY(6));
    ui_obj_set_style_bg_color(x, lv_color_hex(0x33445a), 0);
    lv_obj_set_style_radius(x, 12, 0);
    lv_obj_set_ext_click_area(x, 30);
    lv_obj_add_event_cb(x, map_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t * xl = lv_label_create(x);
    ui_label_set_text(xl, LV_SYMBOL_CLOSE);
    ui_obj_set_style_text_font(xl, SF(22), 0);
    ui_obj_set_style_text_color(xl, lv_color_hex(0xffffff), 0);
    lv_obj_center(xl);

    start_map_fetch(0);
}

/* Public entry so other screens (e.g. the stock-theme home's Trackers tile)
 * can open the same Life360 location map modal. */
void life360_map_open(void) { open_family_map(NULL); }

lv_obj_t * screen_home_create(void) {
    vent_homey_start();
    if (scr_root) return scr_root;

    scr_root = lv_obj_create(NULL);
    ui_obj_set_style_bg_color(scr_root, lv_color_hex(THEME_BG), 0);
    ui_obj_clear_flag(scr_root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(scr_root, on_home_gesture, LV_EVENT_GESTURE, NULL);
    lv_obj_add_event_cb(scr_root, on_home_screen_change, LV_EVENT_SCREEN_LOADED, NULL);
    lv_obj_add_event_cb(scr_root, on_home_screen_change, LV_EVENT_SCREEN_UNLOADED, NULL);

    /* Top-of-screen package banner (hidden when queue is empty). Tap
     * dismisses the top entry. Receives from MQTT via packages.c. */
    packages_banner_attach(scr_root);

    /* Layout (1024x600):
         Big thermostat tile:  20,20  520x420   (col 0-1 spanned, row 0-1 spanned)
         Tile col 2 row 0:    560,20  220x200   Air quality
         Tile col 3 row 0:    790,20  220x200   Humidity
         Tile col 2 row 1:    560,230 220x200   Boiler / heating
         Tile col 3 row 1:    790,230 220x200   Inbox (placeholder)
         Bottom row (4 small tiles): 20,450 -> 1004,580
           Energy (P1), Buienradar, Waste, Settings
    */

    /* --- Clock / Date tile (LT_CLOCK) --- */
    lv_obj_t * tile_clock = lv_obj_create(scr_root);
    lv_obj_set_size(tile_clock, 330, 140);
    lv_obj_set_pos(tile_clock, 20, 20);
    if (settings.custom_layout_enabled) {
        const layout_tile_t * Lc = layout_find(LT_CLOCK);
        if (Lc && Lc->visible) {
            int x, y, w, h;
            layout_cell_px(Lc->col, Lc->row, Lc->w, Lc->h, &x, &y, &w, &h);
            x += 4; y += 4; w -= 8; h -= 8;     /* inter-tile margin */
            lv_obj_set_pos(tile_clock, x, y);
            lv_obj_set_size(tile_clock, w, h);
        } else {
            /* hidden, or not in the layout at all (e.g. replaced by a Klok
             * Studio tile): don't leave it at its fixed default spot */
            ui_obj_add_flag(tile_clock, LV_OBJ_FLAG_HIDDEN);
        }
    }
    ui_obj_set_style_bg_color(tile_clock, lv_color_hex(THEME_CARD_BG), 0);
    ui_obj_set_style_border_width(tile_clock, 0, 0);
    lv_obj_set_style_radius(tile_clock, 18, 0);
    lv_obj_set_style_pad_all(tile_clock, 8, 0);
    ui_obj_clear_flag(tile_clock, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(tile_clock, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(tile_clock, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(tile_clock, (DISP_VER < 600 ? 2 : 4), 0);

    /* Clock row: Hours : Minutes centered horizontally */
    lv_obj_t * clk_row = lv_obj_create(tile_clock);
    lv_obj_set_size(clk_row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    ui_obj_set_style_bg_opa(clk_row, LV_OPA_TRANSP, 0);
    ui_obj_set_style_border_width(clk_row, 0, 0);
    lv_obj_set_style_pad_all(clk_row, 0, 0);
    lv_obj_set_style_pad_column(clk_row, (DISP_VER < 600 ? 1 : 2), 0);
    ui_obj_clear_flag(clk_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(clk_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(clk_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    const lv_font_t * font_clock = SF(64);

    lbl_t_clock_h = lv_label_create(clk_row);
    ui_obj_set_style_text_color(lbl_t_clock_h, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_t_clock_h, font_clock, 0);
    ui_label_set_text(lbl_t_clock_h, "--");

    lbl_t_clock_colon = lv_label_create(clk_row);
    ui_obj_set_style_text_color(lbl_t_clock_colon, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_t_clock_colon, font_clock, 0);
    ui_label_set_text(lbl_t_clock_colon, ":");

    lbl_t_clock_m = lv_label_create(clk_row);
    ui_obj_set_style_text_color(lbl_t_clock_m, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_t_clock_m, font_clock, 0);
    ui_label_set_text(lbl_t_clock_m, "--");

    /* The colon is the centre of the clock: hours and minutes get the same
     * fixed width (the widest two digits), the hours right-aligned and the minutes left-aligned
     * against it. Before, the row was centred as a whole, so 11:11 and 20:00
     * put the colon in different places. */
    {
        int wd = disp_width_2digits(font_clock);   /* widest "00".."99", not "88" */
        lv_label_set_long_mode(lbl_t_clock_h, LV_LABEL_LONG_CLIP);
        lv_label_set_long_mode(lbl_t_clock_m, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(lbl_t_clock_h, wd);
        lv_obj_set_width(lbl_t_clock_m, wd);
        lv_obj_set_style_text_align(lbl_t_clock_h, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_style_text_align(lbl_t_clock_m, LV_TEXT_ALIGN_LEFT, 0);
    }

    /* Date label centered horizontally */
    lbl_t_date = lv_label_create(tile_clock);
    ui_obj_set_style_text_color(lbl_t_date, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_t_date, SF(22), 0);
    lv_obj_set_style_text_align(lbl_t_date, LV_TEXT_ALIGN_CENTER, 0);
    ui_label_set_text(lbl_t_date, "");

    /* --- Compact Thermostat Tile (LT_THERMOSTAT) ---
     * Shows indoor temperature + flame icon next to it, setpoint, and +/- buttons.
     * Tapping the tile opens the full thermostat detail screen. */
    lv_obj_t * th = lv_obj_create(scr_root);
    lv_obj_set_size(th, 330, 210);
    lv_obj_set_pos(th, 20, 175);
    int th_w = 330, th_h = 210;
    if (settings.custom_layout_enabled) {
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
    }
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

    ui_obj_set_style_bg_color(th, lv_color_hex(THEME_CARD_BG), 0);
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
    flame_anim_attach(tile_img_flame);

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
        th_sp_room = room;
        lv_point_t sz;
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

    /* Camera button if video enabled */
    video_install_button(th, btn_up);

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
    if (rt_hvac_ui_active()) {
        rt_hvac_banner = rt_hvac_banner_create_ex(th, 0, th_is_compact ? 14 : 16, 1);   /* the whole tile */
        ui_obj_align(rt_hvac_banner, LV_ALIGN_TOP_MID, 0, 0);
    }

    /* 4 preset buttons (Comfort, Thuis, Slapen, Weg / C, T, S, W per CR3) */
    /* A narrow tile that is at least 3 rows high (4x3, 4x4): the four presets as a
     * 2x2 grid with the full names, which uses the height and brings the
     * buttons up to the temperature. */
    int p_btn_h = th_is_compact ? 26 : 30;
    if (th_grid2) p_btn_h = (th_h >= 220 || th_roomy) ? 34 : 22;
    if (th_slim && !th_tiny) p_btn_h = 20 * DISP_HOR / 800;   /* two-row tiles: low preset buttons, so the temperature can be larger */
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
        ui_obj_set_style_bg_color(tile_btn_preset[i], lv_color_hex(0x243242), 0);
        lv_obj_set_ext_click_area(tile_btn_preset[i], 4);
        lv_obj_add_event_cb(tile_btn_preset[i], on_tile_preset, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t * pl = lv_label_create(tile_btn_preset[i]);
        ui_label_set_text(pl, use_short ? short_names[i] : full_names[i]);
        ui_obj_set_style_text_font(pl, use_short ? SF(16) : (th_grid2 ? (th_small_bottom && !th_roomy ? SF(14) : SF(16)) : SF(13)), 0);
        ui_obj_set_style_text_color(pl, lv_color_hex(0x88aabb), 0);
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

#ifdef TOON1
    waste_icon_1 = NULL;
    lbl_waste_date = lv_label_create(waste_big.tile);
    ui_obj_set_style_text_color(lbl_waste_date, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_waste_date, SF(24), 0);
    ui_label_set_text(lbl_waste_date, "--");
    ui_obj_align(lbl_waste_date, LV_ALIGN_TOP_LEFT, 4, 38);

    lbl_waste_type = lv_label_create(waste_big.tile);
    ui_obj_set_style_text_color(lbl_waste_type, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_waste_type, SF(16), 0);
    ui_label_set_text(lbl_waste_type, "");
    ui_obj_align(lbl_waste_type, LV_ALIGN_TOP_LEFT, 4, 68);

    waste_icon_2 = NULL;
    lbl_waste_date_2 = lv_label_create(waste_big.tile);
    ui_obj_set_style_text_color(lbl_waste_date_2, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_waste_date_2, SF(20), 0);
    ui_label_set_text(lbl_waste_date_2, "");
    ui_obj_align(lbl_waste_date_2, LV_ALIGN_BOTTOM_LEFT, 4, -28);

    lbl_waste_type_2 = lv_label_create(waste_big.tile);
    ui_obj_set_style_text_color(lbl_waste_type_2, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_waste_type_2, SF(14), 0);
    ui_label_set_text(lbl_waste_type_2, "");
    ui_obj_align(lbl_waste_type_2, LV_ALIGN_BOTTOM_LEFT, 4, -8);
#else
    waste_icon_1 = lv_img_create(waste_big.tile);
    ui_img_set_src(waste_icon_1, &icon_trash);
    ui_obj_set_style_img_recolor_opa(waste_icon_1, 255, 0);
    ui_obj_align(waste_icon_1, LV_ALIGN_TOP_LEFT, 6, 42);
    ui_obj_add_flag(waste_icon_1, LV_OBJ_FLAG_EVENT_BUBBLE);

    lbl_waste_date = lv_label_create(waste_big.tile);
    ui_obj_set_style_text_color(lbl_waste_date, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_waste_date, SF(28), 0);
    ui_label_set_text(lbl_waste_date, "--");
    ui_obj_align(lbl_waste_date, LV_ALIGN_TOP_LEFT, 56, 44);

    lbl_waste_type = lv_label_create(waste_big.tile);
    ui_obj_set_style_text_color(lbl_waste_type, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_waste_type, SF(18), 0);
    ui_label_set_text(lbl_waste_type, "");
    ui_obj_align(lbl_waste_type, LV_ALIGN_TOP_LEFT, 56, 78);

    waste_icon_2 = lv_img_create(waste_big.tile);
    ui_img_set_src(waste_icon_2, &icon_trash);
    ui_obj_set_style_img_recolor_opa(waste_icon_2, 255, 0);
    ui_obj_align(waste_icon_2, LV_ALIGN_BOTTOM_LEFT, 6, -36);
    ui_obj_add_flag(waste_icon_2, LV_OBJ_FLAG_EVENT_BUBBLE);
    ui_obj_add_flag(waste_icon_2, LV_OBJ_FLAG_HIDDEN);

    lbl_waste_date_2 = lv_label_create(waste_big.tile);
    ui_obj_set_style_text_color(lbl_waste_date_2, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_waste_date_2, SF(22), 0);
    ui_label_set_text(lbl_waste_date_2, "");
    ui_obj_align(lbl_waste_date_2, LV_ALIGN_BOTTOM_LEFT, 56, -30);

    lbl_waste_type_2 = lv_label_create(waste_big.tile);
    ui_obj_set_style_text_color(lbl_waste_type_2, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_waste_type_2, SF(14), 0);
    ui_label_set_text(lbl_waste_type_2, "");
    ui_obj_align(lbl_waste_type_2, LV_ALIGN_BOTTOM_LEFT, 56, -8);

    waste_icon_3 = lv_img_create(waste_big.tile);
    ui_img_set_src(waste_icon_3, &icon_trash);
    ui_obj_set_style_img_recolor_opa(waste_icon_3, 255, 0);
    ui_obj_align(waste_icon_3, LV_ALIGN_BOTTOM_LEFT, 6, -36);
    ui_obj_add_flag(waste_icon_3, LV_OBJ_FLAG_EVENT_BUBBLE);
    ui_obj_add_flag(waste_icon_3, LV_OBJ_FLAG_HIDDEN);

    lbl_waste_date_3 = lv_label_create(waste_big.tile);
    ui_obj_set_style_text_color(lbl_waste_date_3, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_waste_date_3, SF(22), 0);
    ui_label_set_text(lbl_waste_date_3, "");
    ui_obj_align(lbl_waste_date_3, LV_ALIGN_BOTTOM_LEFT, 56, -30);
    ui_obj_add_flag(lbl_waste_date_3, LV_OBJ_FLAG_HIDDEN);

    lbl_waste_type_3 = lv_label_create(waste_big.tile);
    ui_obj_set_style_text_color(lbl_waste_type_3, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_waste_type_3, SF(14), 0);
    ui_label_set_text(lbl_waste_type_3, "");
    ui_obj_align(lbl_waste_type_3, LV_ALIGN_BOTTOM_LEFT, 56, -8);
    ui_obj_add_flag(lbl_waste_type_3, LV_OBJ_FLAG_HIDDEN);
#endif

    /* Live Energy tile (replaces the old Humidity tile — humidity is now
       on the Heater bottom strip). Big live power on top, gas total below,
       today's kWh in the corner. */
    tile_t energy_t;
    make_tile(scr_root, 790, 20, 214, 130, LT_ENERGY, tr("Energie", "Energy"), 0xaa77ff,
              open_stats, &energy_t);
    tile_energy = energy_t.tile;
    lbl_title_slot[TILE_SLOT_ENERGY] = energy_t.title;
    slot_agenda[0] = make_slot_agenda(tile_energy, 0x4477cc);
    slot_waste[0]  = make_slot_waste(tile_energy, 0x1e3a24);
    slot_hue[0]    = make_slot_hue(tile_energy, energy_t.title);
    slot_templogger[0] = make_slot_templogger(tile_energy);
    int ew = 214, eh = 130;
    if (settings.custom_layout_enabled) {
        const layout_tile_t * L = layout_find(LT_ENERGY);
        if (L && L->visible) {
            int x, y;
            layout_cell_px(L->col, L->row, L->w, L->h, &x, &y, &ew, &eh);
            ew -= 8; eh -= 8;
        }
    }
    const lv_font_t * font_ew;
    if (ew >= 360 || eh >= 220) {
        font_ew = SF(64);
    } else if (ew >= 260 || eh >= 170) {
        font_ew = SF(48);
    } else {
        font_ew = SF(28);
    }

    lbl_energy_w = lv_label_create(energy_t.tile);
    ui_obj_set_style_text_color(lbl_energy_w, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_energy_w, font_ew, 0);
    ui_label_set_text(lbl_energy_w, "-- W");
    g_energy_w_y = (eh >= 170 ? 0 : 6);
    g_energy_w_h = lv_font_get_line_height(font_ew);
    ui_obj_align(lbl_energy_w, LV_ALIGN_CENTER, 0, g_energy_w_y);

    lbl_energy_gas = lv_label_create(energy_t.tile);
    ui_obj_set_style_text_color(lbl_energy_gas, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_energy_gas, SF(18), 0);
    ui_label_set_text(lbl_energy_gas, "");
    ui_obj_add_flag(lbl_energy_gas, LV_OBJ_FLAG_HIDDEN);
    ui_obj_align(lbl_energy_gas, LV_ALIGN_BOTTOM_LEFT, 0, -4);

    lbl_energy_today = lv_label_create(energy_t.tile);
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
    lbl_nilm_event = lv_label_create(energy_t.tile);
    ui_obj_set_style_text_color(lbl_nilm_event, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_text_font(lbl_nilm_event, SF(11), 0);
    ui_label_set_text(lbl_nilm_event, "");
    /* next to the title, clear of the watts + price (top right can sit under
     * the floating status buttons) */
    ui_obj_align(lbl_nilm_event, LV_ALIGN_TOP_MID, 24, 2);
    ui_obj_add_flag(lbl_nilm_event, LV_OBJ_FLAG_HIDDEN);

    /* Vent tile — spinning fan in centre, manual +/- on the sides, live
       % above and rpm below the fan. Tap on the fan itself opens the remote
       (the buttons get their own click handlers so they don't bubble). */
    tile_t vent;
    make_tile(scr_root, 560, 230, 220, 200, LT_VENT, tr("Ventilatie", "Vent"), 0x66bbdd,
              (lv_event_cb_t)open_vent, &vent);
    tile_vent = vent.tile;
    lbl_title_slot[TILE_SLOT_VENT] = vent.title;
    slot_agenda[2] = make_slot_agenda(tile_vent, 0x4477cc);
    slot_waste[2]  = make_slot_waste(tile_vent, 0x1e3a24);
    slot_hue[2]    = make_slot_hue(tile_vent, vent.title);
    slot_templogger[2] = make_slot_templogger(tile_vent);

    /* Speed % shares the title row with the "Vent" label so the
       top-row buttons can sit cleanly below without overlap. */
    lbl_boiler_state = lv_label_create(vent.tile);
    ui_obj_set_style_text_color(lbl_boiler_state, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_boiler_state, SF(18), 0);
    ui_label_set_text(lbl_boiler_state, "-- %");
    ui_obj_align(lbl_boiler_state, LV_ALIGN_TOP_RIGHT, -4, 14);   /* font auto-fit at refresh */

    /* Spinning fan: 80x80 TRUE_COLOR_ALPHA icon (color baked in). Rotated
       directly with lv_img_set_angle — works reliably on this format.
       Scaled to ~50px (zoom 160) and parked dead-centre so it has clear
       space below it for the 2-line % / rpm / source label without any
       overlap on either side. */
    vent_fan_img = lv_img_create(vent.tile);
    ui_img_set_src(vent_fan_img, &icon_fan);
    lv_img_set_pivot(vent_fan_img, 40, 40);
    lv_img_set_zoom(vent_fan_img, 160);            /* 160/256 ≈ 62 % */
    ui_obj_align(vent_fan_img, LV_ALIGN_CENTER, 0, -6);
    ui_obj_add_flag(vent_fan_img, LV_OBJ_FLAG_EVENT_BUBBLE);  /* tap → tile */

    /* Four corner buttons — Low / High at top, Auto / Timer at bottom.
       Each issues an Itho-Wifi virtual-remote command (vremotecmd=…).
       Timer cycles 10/20/30 min and resets to "auto". */
    /* Buttons send user-intent commands ("low"/"high"). ventilation.c
     * applies the wire-side swap (VENT_SWAP_LOW_HIGH) and translates
     * FanInfo back, so UI code deals only in intuitive labels. */
    struct { lv_align_t a; int x, y; uint32_t col; const char * cmd;
             const char * txt; lv_event_cb_t cb; } btn[] = {
        { LV_ALIGN_TOP_LEFT,     4,  46, 0x224d70, "low",  "Low",   on_vent_mode  },
        { LV_ALIGN_TOP_RIGHT,   -4,  46, 0x804030, "high", "High",  on_vent_mode  },
        { LV_ALIGN_BOTTOM_LEFT,  4,  -4, 0x2e6e3a, "auto", "Auto",  on_vent_mode  },
        { LV_ALIGN_BOTTOM_RIGHT,-4,  -4, 0x6a5424, NULL,   "Timer", on_vent_timer },
    };
    /* As wide as the tile allows: two 60 px buttons and the fan between
     * them need ~180 px; a Toon 1 tile is ~120 px wide (user photo: Laag /
     * Hoog over the fan, Auto / Timer over each other). */
    lv_obj_update_layout(vent.tile);
    int vcw = lv_obj_get_content_width(vent.tile);
    int vbw = 60, vbh = 28;
    vent_narrow = vcw < 60 * 2 + 8;            /* two buttons side by side + a gap */
    if (vent_narrow) {
        vbw = (vcw - 6) / 2;
        if (vbw > 60) vbw = 60;
        if (vbw < 40) vbw = 40;
        vbh = 26;
        ui_obj_add_flag(vent_fan_img, LV_OBJ_FLAG_HIDDEN);
    }
    for (size_t i = 0; i < sizeof(btn)/sizeof(btn[0]); i++) {
        lv_obj_t * b = lv_btn_create(vent.tile);
        lv_obj_set_size(b, vbw, vbh);
        ui_obj_align(b, btn[i].a, vent_narrow ? (btn[i].x < 0 ? -1 : 1) : btn[i].x,
                     vent_narrow && btn[i].y > 0 ? 40 : btn[i].y);
        ui_obj_set_style_bg_color(b, lv_color_hex(btn[i].col), 0);
        lv_obj_set_style_radius(b, 8, 0);
        /* Pre-style border to 0 so the refresh-side toggle is a single
         * width change (color always white when shown). */
        ui_obj_set_style_border_color(b, lv_color_hex(0xffffff), 0);
        ui_obj_set_style_border_width(b, 0, 0);
        lv_obj_add_event_cb(b, btn[i].cb, LV_EVENT_CLICKED,
                            (void *)(intptr_t)(uintptr_t)btn[i].cmd);
        lv_obj_t * bl = lv_label_create(b);
        ui_obj_set_style_text_color(bl, lv_color_hex(0xffffff), 0);
        ui_obj_set_style_text_font(bl, vent_narrow ? SF(13) : SF(14), 0);
        /* btn[i].txt stays the stable English key for the strcmp() ref
         * matching below; only the visible label is translated. */
        const char * disp = btn[i].txt;
        if      (strcmp(disp, "Low")   == 0) disp = tr("Laag",  "Low");
        else if (strcmp(disp, "High")  == 0) disp = tr("Hoog",  "High");
        else if (strcmp(disp, "Auto")  == 0) disp = tr("Auto",  "Auto");
        else if (strcmp(disp, "Timer") == 0) disp = tr("Timer", "Timer");
        ui_label_set_text(bl, disp);
        lv_obj_center(bl);
        if (btn[i].cb == on_vent_timer) vent_timer_lbl = bl;
        /* Refs keyed by the visible label, not the cmd — the two are inverted
         * for low/high on this Itho. */
        if      (strcmp(btn[i].txt, "Low")   == 0) vent_btn_low   = b;
        else if (strcmp(btn[i].txt, "High")  == 0) vent_btn_high  = b;
        else if (strcmp(btn[i].txt, "Auto")  == 0) vent_btn_auto  = b;
        else if (btn[i].cb == on_vent_timer)       vent_btn_timer = b;
    }

    /* % + rpm + source on two lines just above the Auto/Timer buttons.
       Two lines so the per-line width stays narrow and the text doesn't
       have to overlap the fan icon. Brighter colour than the old DIM grey
       so it's actually readable against the navy tile. */
    lbl_boiler_pressure = lv_label_create(vent.tile);
    ui_obj_set_style_text_color(lbl_boiler_pressure, lv_color_hex(settings.home_light_mode ? 0x2b4f6e : 0xbbd6e8), 0);
    ui_obj_set_style_text_font(lbl_boiler_pressure, SF(14), 0);
    lv_obj_set_style_text_align(lbl_boiler_pressure, LV_TEXT_ALIGN_CENTER, 0);
    ui_label_set_text(lbl_boiler_pressure, "--\n--");
    ui_obj_align(lbl_boiler_pressure, LV_ALIGN_BOTTOM_MID, 0, -38);
    if (vent_narrow) ui_obj_align(lbl_boiler_pressure, LV_ALIGN_CENTER, 0, 10);   /* where the fan was */

    lbl_vent_offline = lv_label_create(vent.tile);
    ui_obj_set_style_text_color(lbl_vent_offline, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_vent_offline, SF(20), 0);
    lv_obj_set_style_text_align(lbl_vent_offline, LV_TEXT_ALIGN_CENTER, 0);
    ui_label_set_text(lbl_vent_offline, "");
    ui_obj_align(lbl_vent_offline, LV_ALIGN_CENTER, 0, 6);
    ui_obj_add_flag(lbl_vent_offline, LV_OBJ_FLAG_EVENT_BUBBLE);
    ui_obj_add_flag(lbl_vent_offline, LV_OBJ_FLAG_HIDDEN);

    /* Family tile — Life360 locations for the two tracked people. Sits
     * between the shrunken Energy and Water tiles in the right column. */
    tile_t family_t;
    make_tile(scr_root, 790, 160, 214, 130, LT_FAMILY, tr("Familie", "Family"), 0xff8866,
              open_family_map, &family_t);
    tile_family = family_t.tile;
    lbl_title_slot[TILE_SLOT_FAMILY] = family_t.title;
    slot_agenda[1] = make_slot_agenda(tile_family, 0x4477cc);
    slot_waste[1]  = make_slot_waste(tile_family, 0x1e3a24);
    slot_hue[1]    = make_slot_hue(tile_family, family_t.title);
    slot_templogger[1] = make_slot_templogger(tile_family);
    /* Two scrolling labels — the formatted address ("City > Street > Num")
     * almost always exceeds the 194-px tile width, so we use
     * SCROLL_CIRCULAR to slide the full string through the label area
     * with a short gap between repeats. Looks tidier than chopping with
     * an ellipsis and the user can read the entire address without
     * tapping into a detail view. */
    /* Person 1 — blue (matches dim screen's first row colour). The two
     * scrolling labels are coloured rather than name-prefixed; the colour
     * carries the identity so the scroll has full width for the address. */
    lbl_life360_a = lv_label_create(family_t.tile);
    ui_obj_set_style_text_color(lbl_life360_a, lv_color_hex(settings.home_light_mode ? 0x2563eb : 0x88aaff), 0);
    ui_obj_set_style_text_font(lbl_life360_a, SF(16), 0);
    lv_obj_set_width(lbl_life360_a, 194);
    lv_label_set_long_mode(lbl_life360_a, LV_LABEL_LONG_SCROLL_CIRCULAR);
    ui_label_set_text(lbl_life360_a, "?");
    ui_obj_align(lbl_life360_a, LV_ALIGN_TOP_LEFT, 0, 40);

    /* Person 2 — pink (mirrors dim screen). */
    lbl_life360_b = lv_label_create(family_t.tile);
    ui_obj_set_style_text_color(lbl_life360_b, lv_color_hex(settings.home_light_mode ? 0xd946ef : 0xff88cc), 0);
    ui_obj_set_style_text_font(lbl_life360_b, SF(16), 0);
    lv_obj_set_width(lbl_life360_b, 194);
    lv_label_set_long_mode(lbl_life360_b, LV_LABEL_LONG_SCROLL_CIRCULAR);
    ui_label_set_text(lbl_life360_b, "?");
    ui_obj_align(lbl_life360_b, LV_ALIGN_TOP_LEFT, 0, 68);

    /* Person 3 — green. */
    lbl_life360_c = lv_label_create(family_t.tile);
    ui_obj_set_style_text_color(lbl_life360_c, lv_color_hex(settings.home_light_mode ? 0x16a34a : 0x66cc88), 0);
    ui_obj_set_style_text_font(lbl_life360_c, SF(16), 0);
    lv_obj_set_width(lbl_life360_c, 194);
    lv_label_set_long_mode(lbl_life360_c, LV_LABEL_LONG_SCROLL_CIRCULAR);
    ui_label_set_text(lbl_life360_c, "");
    ui_obj_align(lbl_life360_c, LV_ALIGN_TOP_LEFT, 0, 96);

    tile_t water_t;
    make_tile(scr_root, 790, 300, 214, 130, LT_WATER, tr("Water", "Water"), 0x44aaff, open_placeholder, &water_t);

    /* Custom-layout-only tiles: a news-summary panel and a calendar/agenda tile.
     * Created only in custom layout mode (make_tile positions/hides them from
     * the grid); content is filled in refresh_cb. */
    if (settings.custom_layout_enabled) {
        tile_t nt, ct;
        make_tile(scr_root, 0, 0, 200, 150, LT_NEWS_SUMMARY, tr("Nieuws", "News"), 0x6666aa, on_news_tap, &nt);
        tile_news_sum_lbl = lv_label_create(nt.tile);
        ui_obj_set_style_text_color(tile_news_sum_lbl, lv_color_hex(THEME_TEXT_HI), 0);
        ui_obj_set_style_text_font(tile_news_sum_lbl, SF(14), 0);
        lv_label_set_long_mode(tile_news_sum_lbl, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(tile_news_sum_lbl, LV_PCT(94));
        ui_obj_align(tile_news_sum_lbl, LV_ALIGN_TOP_LEFT, 0, 38);
        ui_label_set_text(tile_news_sum_lbl, "...");

        make_tile(scr_root, 0, 0, 200, 150, LT_CALENDAR, tr("Agenda", "Calendar"), 0x4477cc, on_slot_agenda_tap, &ct);
        tile_cal_title = ct.title;
        tile_cal_dates = lv_label_create(ct.tile);
        ui_obj_set_style_text_color(tile_cal_dates, lv_color_hex(settings.home_light_mode ? 0x1d4ed8 : 0xaad4f5), 0);
        ui_obj_set_style_text_font(tile_cal_dates, SF(14), 0);
        lv_label_set_long_mode(tile_cal_dates, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(tile_cal_dates, SX(38));
        ui_obj_align(tile_cal_dates, LV_ALIGN_TOP_LEFT, 0, SY(38));
        ui_obj_add_flag(tile_cal_dates, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(tile_cal_dates, on_slot_agenda_tap, LV_EVENT_CLICKED, NULL);
        ui_label_set_text(tile_cal_dates, "");

        tile_cal_times = lv_label_create(ct.tile);
        ui_obj_set_style_text_color(tile_cal_times, lv_color_hex(settings.home_light_mode ? 0x2563eb : 0x88ccff), 0);
        ui_obj_set_style_text_font(tile_cal_times, SF(14), 0);
        lv_label_set_long_mode(tile_cal_times, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(tile_cal_times, SX(38));
        ui_obj_align(tile_cal_times, LV_ALIGN_TOP_LEFT, SX(42), SY(38));
        ui_obj_add_flag(tile_cal_times, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(tile_cal_times, on_slot_agenda_tap, LV_EVENT_CLICKED, NULL);
        ui_label_set_text(tile_cal_times, "");

        tile_cal_titles = lv_label_create(ct.tile);
        ui_obj_set_style_text_color(tile_cal_titles, lv_color_hex(THEME_TEXT_HI), 0);
        ui_obj_set_style_text_font(tile_cal_titles, SF(14), 0);
        lv_label_set_long_mode(tile_cal_titles, LV_LABEL_LONG_CLIP);
        ui_obj_align(tile_cal_titles, LV_ALIGN_TOP_LEFT, SX(86), SY(38));
        ui_obj_add_flag(tile_cal_titles, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(tile_cal_titles, on_slot_agenda_tap, LV_EVENT_CLICKED, NULL);
        ui_label_set_text(tile_cal_titles, "...");

        /* Lights: a placeable button tile that opens the lights screen (the same
         * backend as the retractable side handle). Hidden until added in the editor. */
        tile_t lt;
        make_tile(scr_root, 0, 0, 200, 150, LT_LIGHTS, tr("Verlichting", "Lighting"), UI_TILE_LIGHTS, on_lights_tile, &lt);
        lv_obj_add_event_cb(lt.tile, on_lights_tile_longpress, LV_EVENT_LONG_PRESSED, NULL);
        tile_lights_lbl_default = lv_label_create(lt.tile);
        ui_obj_set_style_text_color(tile_lights_lbl_default, lv_color_hex(THEME_TEXT_HI), 0);
        ui_obj_set_style_text_font(tile_lights_lbl_default, SF(28), 0);
        ui_label_set_text(tile_lights_lbl_default, tr("Lampen", "Lights"));
        ui_obj_align(tile_lights_lbl_default, LV_ALIGN_CENTER, 0, 6);

        /* How many rows / columns fit (the same geometry make_tile used). */
        {
            int t1 = DISP_VER < 600;
            int tw = 200, th = 150, visible = 0;
            const layout_tile_t * Ll = layout_find(LT_LIGHTS);
            if (Ll) {
                int tx, ty;
                layout_cell_px(Ll->col, Ll->row, Ll->w, Ll->h, &tx, &ty, &tw, &th);
                tw -= 8; th -= 8;
                visible = Ll->visible;
            }
            tl_cw = tw - 20; tl_ch = th - 20;              /* pad_all 10 */
            int rh = t1 ? 32 : SY(38), pitch = t1 ? 36 : SY(44), y0 = t1 ? 40 : SY(40);
            tl_rows_fit = (tl_ch - y0 - rh) / pitch + 1;
            if (tl_rows_fit < 1) tl_rows_fit = 1;
            tl_max_cols = tl_cw >= 2 * (t1 ? 130 : SX(140)) + (t1 ? 6 : SX(8)) ? 2 : 1;
            int cap = tl_rows_fit * tl_max_cols;
            tl_set_capacity(visible ? (cap > TL_SLOTS ? TL_SLOTS : cap) : 2);
            tl_geo_sig = 0;
        }
        for (int i = 0; i < TL_SLOTS; i++) {
            tl_row_t * r = &tl_rows[i];
            memset(r, 0, sizeof *r);
            r->slot = -1;
            r->btn = lv_btn_create(lt.tile);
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

        /* Sonos tile in custom layout */
        tile_t sonos_t;
        make_tile(scr_root, 0, 0, 200, 150, LT_SONOS, "Sonos", 0x2077a0, on_lt_sonos_tap, &sonos_t);
        lbl_lt_sonos_main = lv_label_create(sonos_t.tile);
        ui_obj_set_style_text_color(lbl_lt_sonos_main, lv_color_hex(THEME_TEXT_HI), 0);
        ui_obj_set_style_text_font(lbl_lt_sonos_main, SF(22), 0);
        lv_label_set_long_mode(lbl_lt_sonos_main, LV_LABEL_LONG_DOT);
        lv_obj_set_width(lbl_lt_sonos_main, LV_PCT(90));
        ui_obj_align(lbl_lt_sonos_main, LV_ALIGN_CENTER, 0, -8);
        ui_label_set_text(lbl_lt_sonos_main, "Sonos...");

        lbl_lt_sonos_sub = lv_label_create(sonos_t.tile);
        ui_obj_set_style_text_color(lbl_lt_sonos_sub, lv_color_hex(THEME_TEXT_DIM), 0);
        ui_obj_set_style_text_font(lbl_lt_sonos_sub, SF(16), 0);
        lv_label_set_long_mode(lbl_lt_sonos_sub, LV_LABEL_LONG_DOT);
        lv_obj_set_width(lbl_lt_sonos_sub, LV_PCT(90));
        ui_obj_align(lbl_lt_sonos_sub, LV_ALIGN_BOTTOM_MID, 0, -8);
        ui_label_set_text(lbl_lt_sonos_sub, "");

        /* Smart plug tile in custom layout */
        tile_t sp_t;
        make_tile(scr_root, 0, 0, 200, 150, LT_SMARTPLUG, tr("Slimme stekker", "Smart plug"), 0x3fbf7f, on_lt_smartplug_tap, &sp_t);
        tile_smartplug = sp_t.tile;

        /* Move tile title up and shrink font slightly to give room to the plug name */
        if (sp_t.title) {
            ui_obj_set_style_text_font(sp_t.title, SF(14), 0);
            ui_obj_align(sp_t.title, LV_ALIGN_TOP_LEFT, 0, SY(4));
        }

        lbl_lt_sp_name = lv_label_create(tile_smartplug);
        ui_obj_set_style_text_color(lbl_lt_sp_name, lv_color_hex(THEME_TEXT_HI), 0);
        ui_obj_set_style_text_font(lbl_lt_sp_name, SF(18), 0);
        lv_label_set_long_mode(lbl_lt_sp_name, LV_LABEL_LONG_DOT);
        lv_obj_set_width(lbl_lt_sp_name, LV_PCT(90));
        ui_obj_align(lbl_lt_sp_name, LV_ALIGN_TOP_LEFT, 0, SY(26));
        ui_label_set_text(lbl_lt_sp_name, "Stekker");

        btn_lt_sp_toggle = lv_btn_create(tile_smartplug);
        lv_obj_set_size(btn_lt_sp_toggle, LV_PCT(90), (DISP_VER < 600) ? 36 : SY(42));
        ui_obj_align(btn_lt_sp_toggle, LV_ALIGN_CENTER, 0, SY(12));
        ui_obj_set_style_bg_color(btn_lt_sp_toggle, lv_color_hex(settings.home_light_mode ? 0xd0d8e2 : 0x283848), 0);
        lv_obj_set_style_radius(btn_lt_sp_toggle, 8, 0);
        lv_obj_add_event_cb(btn_lt_sp_toggle, on_lt_sp_toggle, LV_EVENT_CLICKED, NULL);

        lbl_lt_sp_toggle = lv_label_create(btn_lt_sp_toggle);
        ui_obj_set_style_text_font(lbl_lt_sp_toggle, SF(18), 0);
        ui_obj_set_style_text_color(lbl_lt_sp_toggle, lv_color_hex(0xffffff), 0);
        lv_obj_center(lbl_lt_sp_toggle);
        ui_label_set_text(lbl_lt_sp_toggle, "UIT");

        lbl_lt_sp_power = lv_label_create(tile_smartplug);
        ui_obj_set_style_text_color(lbl_lt_sp_power, lv_color_hex(0x3fbf7f), 0);
        ui_obj_set_style_text_font(lbl_lt_sp_power, SF(19), 0);
        ui_obj_align(lbl_lt_sp_power, LV_ALIGN_BOTTOM_MID, 0, -SY(4));
        ui_label_set_text(lbl_lt_sp_power, "--- W");

        /* Binnenklimaat tile (#56), stacked so it fits the 2x2 minimum:
         * humidity big + caption, then the air-quality word (coloured) and
         * CO2 / TVOC on one line. Not tappable (no detail screen). */
        tile_t cl_t;
        make_tile(scr_root, 0, 0, 200, 150, LT_CLIMATE, tr("Binnenklimaat", "Indoor climate"), 0x4fb3a9, NULL, &cl_t);
        tile_climate = cl_t.tile;

        lbl_cl_hum = lv_label_create(tile_climate);
        ui_obj_set_style_text_color(lbl_cl_hum, lv_color_hex(THEME_TEXT_HI), 0);
        ui_obj_set_style_text_font(lbl_cl_hum, SF(28), 0);
        ui_obj_align(lbl_cl_hum, LV_ALIGN_TOP_LEFT, 0, SY(40));
        ui_label_set_text(lbl_cl_hum, "--%");

        lv_obj_t * cap = lv_label_create(tile_climate);
        ui_obj_set_style_text_color(cap, lv_color_hex(THEME_TEXT_DIM), 0);
        ui_obj_set_style_text_font(cap, SF(14), 0);
        ui_label_set_text(cap, tr("luchtvochtigheid", "humidity"));
        ui_obj_align(cap, LV_ALIGN_TOP_LEFT, 0, SY(72));

        /* Quality word right-aligned on the humidity row: the 2x2 minimum is
         * too low for a separate line. "Lucht:" prefix only on wider tiles. */
        lv_obj_update_layout(tile_climate);
        cl_wide = lv_obj_get_content_width(tile_climate) >= SX(200);
        lbl_cl_quality = lv_label_create(tile_climate);
        ui_obj_set_style_text_font(lbl_cl_quality, SF(16), 0);
        ui_obj_align(lbl_cl_quality, LV_ALIGN_TOP_RIGHT, 0, SY(48));
        ui_label_set_text(lbl_cl_quality, "");

        lbl_cl_air = lv_label_create(tile_climate);
        ui_obj_set_style_text_color(lbl_cl_air, lv_color_hex(THEME_TEXT_DIM), 0);
        ui_obj_set_style_text_font(lbl_cl_air, SF(14), 0);
        lv_obj_set_width(lbl_cl_air, LV_PCT(100));
        lv_label_set_long_mode(lbl_cl_air, LV_LABEL_LONG_DOT);
        ui_obj_align(lbl_cl_air, LV_ALIGN_BOTTOM_LEFT, 0, 0);
        ui_label_set_text(lbl_cl_air, "CO2 --  TVOC --");
        update_tile_climate();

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
            /* no title: the map says what it is, and gets the whole tile
             * (as the dim block) */
            if (rd_t.title) ui_obj_add_flag(rd_t.title, LV_OBJ_FLAG_HIDDEN);
            lv_obj_update_layout(tile_radar);
            int cw = lv_obj_get_content_width(tile_radar);
            int ch = lv_obj_get_content_height(tile_radar);
            lv_obj_t * rv = radar_view_create(tile_radar, cw, ch, 8, THEME_CARD_BG,
                                              &settings.radar_tile_mode, 0);
            if (rv) lv_obj_align(rv, LV_ALIGN_TOP_LEFT, 0, 0);
        }

        /* Camera tile: tap = start the doorbell camera's stream in HA and open the
         * doorbell overlay (Instellingen > Home Assistant > Deurbel) */
        if (layout_find(LT_CAMERA)) {
            tile_t cm_t;
            make_tile(scr_root, 0, 0, 200, 100, LT_CAMERA, "Camera", 0x7a5c9e, open_camera, &cm_t);
            tile_camera = cm_t.tile;
            if (cm_t.title) ui_obj_add_flag(cm_t.title, LV_OBJ_FLAG_HIDDEN);
            lv_obj_update_layout(tile_camera);
            int ch = lv_obj_get_content_height(tile_camera);
            lv_obj_t * col = lv_obj_create(tile_camera);
            lv_obj_remove_style_all(col);
            lv_obj_set_size(col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
            lv_obj_set_flex_flow(col, ch >= SY(150) ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
            lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_gap(col, SX(10), 0);
            lv_obj_clear_flag(col, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_center(col);
            lv_obj_t * ic = lv_label_create(col);
            ui_obj_set_style_text_font(ic, ch >= SY(150) ? &lv_font_montserrat_48 : &lv_font_montserrat_28, 0);
            ui_obj_set_style_text_color(ic, lv_color_hex(0xb39ddb), 0);
            ui_label_set_text(ic, LV_SYMBOL_VIDEO);
            lv_obj_t * tl = lv_label_create(col);
            ui_obj_set_style_text_font(tl, SF(20), 0);
            ui_obj_set_style_text_color(tl, lv_color_hex(THEME_TEXT_HI), 0);
            ui_label_set_text(tl, tr("Camera", "Camera"));
        }

        /* "Weer nu" tile: outside temperature + icon, like the dim screen */
        if (layout_find(LT_WEATHER_NOW)) {
            tile_t wx_t;
            make_tile(scr_root, 0, 0, 200, 200, LT_WEATHER_NOW, wxnow_title(), 0x4488aa, open_forecast, &wx_t);
            tile_wxnow = wx_t.tile;
            lv_obj_update_layout(tile_wxnow);
            int cw = lv_obj_get_content_width(tile_wxnow);
            wxn_title = wx_t.title;
            wxnow_title_set();                         /* fits a long place name */
            int ch = lv_obj_get_content_height(tile_wxnow);
            int top = SY(40);                          /* under the title */
            /* the generic "weather now" block fills the rest of the tile */
            wxn_blk = wxn_create(tile_wxnow, 0, top, cw, ch - top, WXN_DESC | WXN_LIGHT | WXN_BUBBLE);
            update_tile_wxnow();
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
    }
    tile_water = water_t.tile;
    lbl_title_slot[TILE_SLOT_WATER] = water_t.title;
    slot_agenda[3] = make_slot_agenda(tile_water, 0x4477cc);
    slot_waste[3]  = make_slot_waste(tile_water, 0x1e3a24);
    slot_hue[3]    = make_slot_hue(tile_water, water_t.title);
    slot_templogger[3] = make_slot_templogger(tile_water);

    /* Long-press on any of the four right-column tiles → tile-slots picker.
     * Same modal as Settings → Tiles. Cheap to attach; the handler only
     * fires when LVGL's long-press timer expires (default 400 ms), so a
     * normal tap still routes through the existing CLICKED handler. */
    lv_obj_add_event_cb(tile_energy, on_tile_longpress, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_event_cb(tile_family, on_tile_longpress, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_event_cb(tile_vent,   on_tile_longpress, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_event_cb(tile_water,  on_tile_longpress, LV_EVENT_LONG_PRESSED, NULL);
    lbl_inbox_main = lv_label_create(water_t.tile);
    ui_obj_set_style_text_color(lbl_inbox_main, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_inbox_main, SF(28), 0);
    ui_label_set_text(lbl_inbox_main, "-- m³");
    /* +6 matches the Energy tile so the two big numbers line up vertically. */
    ui_obj_align(lbl_inbox_main, LV_ALIGN_CENTER, 0, 6);
    lbl_inbox_sub = lv_label_create(water_t.tile);
    ui_obj_set_style_text_color(lbl_inbox_sub, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_inbox_sub, SF(18), 0);
    ui_label_set_text(lbl_inbox_sub, "-- L/min");
    ui_obj_align(lbl_inbox_sub, LV_ALIGN_BOTTOM_MID, 0, -4);

    /* Spinner overlay: visible only while water is flowing. lv_spinner draws
       a continuously-rotating arc that reads as "something is moving". */
    water_spinner = lv_spinner_create(water_t.tile, 1200, 80);
    lv_obj_set_size(water_spinner, 48, 48);
    ui_obj_align(water_spinner, LV_ALIGN_TOP_RIGHT, -4, 4);
    ui_obj_set_style_arc_color(water_spinner, lv_color_hex(0x223344), LV_PART_MAIN);
    ui_obj_set_style_arc_color(water_spinner, lv_color_hex(0x44aaff), LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(water_spinner, 6, LV_PART_MAIN);
    lv_obj_set_style_arc_width(water_spinner, 6, LV_PART_INDICATOR);
    ui_obj_add_flag(water_spinner, LV_OBJ_FLAG_HIDDEN);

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
        if (settings.custom_layout_enabled)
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
    if (settings.custom_layout_enabled) {
        const layout_tile_t * p3t[TILE_SLOT_P3_N];
        for (int i = 0; i < g_layout.count && g_p3_count < TILE_SLOT_P3_N; i++)
            if (g_layout.tiles[i].page == 2 && g_layout.tiles[i].visible && g_layout.tiles[i].type == LT_SLOT)
                p3t[g_p3_count++] = &g_layout.tiles[i];
        int rain3 = 0;
        const layout_tile_t * Lr3 = layout_find(LT_RAINFALL);
        if (Lr3 && Lr3->page == 2 && Lr3->visible) rain3 = 1;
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
    }

    /* Pagination dots, centred in the gap under the tile zone. */
    for (int i = 0; i < LAYOUT_PAGES; i++) home_dot[i] = NULL;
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
    home_show_page(0);

    /* --- Pinned device quick-tiles — replaces the old fixed curtain/blinds
           strips. Renders the devices flagged pin_home in the device manager
           (Settings -> Devices), stacked below the thermostat tile. Only in
           the default layout; the custom-layout grid uses its own tiles + the
           LT_LIGHTS tile, so hardcoded strips would collide with the grid.
           Moved to the foreground at the end of create() so they sit above
           the later-built forecast strip. --- */
    home_pin_count = 0;
    if (!settings.custom_layout_enabled) {
        int maxn = (DISP_VER >= 560) ? HOME_PIN_MAX : 2;
        for (int i = 0; i < ha_device_count && home_pin_count < maxn; i++)
            if (ha_devices[i].pin_home)
                build_pin_tile(scr_root, i, home_pin_count);
    }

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

    /* News ticker — in custom layout, rendered inside its own tile box adhering
     * to the grid cell bounds (width & height); in default layout, full-width strip
     * at the top of the bottom band. Tap opens the headline list + QR. */
    int ntx = SX(12), nty = SY(432), ntw = SX(1000), nth = SY(36);
    int custom_nt = 0;
    int nt_show = settings.news_enabled;
    if (settings.custom_layout_enabled) {
        const layout_tile_t * Lt = layout_find(LT_NEWS_TICKER);
        if (!Lt || !Lt->visible) {
            nt_show = 0;
        } else {
            layout_cell_px(Lt->col, Lt->row, Lt->w, Lt->h, &ntx, &nty, &ntw, &nth);
            ntx += 4; nty += 4; ntw -= 8; nth -= 8;     /* inter-tile margin */
            custom_nt = 1;
        }
    }

    if (custom_nt) {
        news_box = lv_obj_create(scr_root);
        lv_obj_set_pos(news_box, ntx, nty);
        lv_obj_set_size(news_box, ntw, nth);
        ui_obj_set_style_bg_color(news_box, lv_color_hex(THEME_CARD_BG), 0);
        lv_obj_set_style_radius(news_box, 14, 0);
        ui_obj_set_style_border_width(news_box, 0, 0);
        lv_obj_set_style_pad_all(news_box, 0, 0);
        ui_obj_clear_flag(news_box, LV_OBJ_FLAG_SCROLLABLE);
        ui_obj_add_flag(news_box, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(news_box, on_news_tap, LV_EVENT_CLICKED, NULL);

        /* Accent bar on top */
        lv_obj_t * bar = lv_obj_create(news_box);
        lv_obj_set_size(bar, ntw > 20 ? ntw - 20 : ntw, 4);
        ui_obj_align(bar, LV_ALIGN_TOP_MID, 0, 0);
        ui_obj_set_style_bg_color(bar, lv_color_hex(0x666688), 0);
        ui_obj_set_style_border_width(bar, 0, 0);
        lv_obj_set_style_radius(bar, 2, 0);
        ui_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);   /* accent bars are no longer shown */

        /* Title */
        lv_obj_t * tlbl = lv_label_create(news_box);
        ui_obj_set_style_text_color(tlbl, lv_color_hex(THEME_TEXT_DIM), 0);
        ui_obj_set_style_text_font(tlbl, SF(15), 0);
        ui_label_set_text(tlbl, tr("Nieuws", "News"));

        /* News ticker text scrolling within tile width */
        news_ticker = lv_label_create(news_box);
        lv_label_set_long_mode(news_ticker, LV_LABEL_LONG_SCROLL_CIRCULAR);
        lv_obj_set_style_anim_speed(news_ticker,
            settings.news_scroll_speed >= 30 ? settings.news_scroll_speed : 30, 0);
        ui_obj_set_style_text_color(news_ticker, lv_color_hex(THEME_TEXT_HI), 0);
        ui_label_set_text(news_ticker, "");
        ui_obj_add_flag(news_ticker, LV_OBJ_FLAG_EVENT_BUBBLE);

        if (nth < 56) {
            ui_obj_align(tlbl, LV_ALIGN_LEFT_MID, 10, 0);
            ui_obj_align(news_ticker, LV_ALIGN_LEFT_MID, 75, 0);
            lv_obj_set_width(news_ticker, ntw > 85 ? ntw - 85 : ntw);
            ui_obj_set_style_text_font(news_ticker, SF(16), 0);
        } else {
            ui_obj_align(tlbl, LV_ALIGN_TOP_LEFT, 10, 8);
            ui_obj_align(news_ticker, LV_ALIGN_TOP_LEFT, 10, nth >= 80 ? 38 : 28);
            lv_obj_set_width(news_ticker, ntw > 20 ? ntw - 20 : ntw);
            ui_obj_set_style_text_font(news_ticker, nth >= 80 ? SF(20) : SF(16), 0);
        }

        if (!nt_show) ui_obj_add_flag(news_box, LV_OBJ_FLAG_HIDDEN);
    } else {
        news_box = NULL;
        news_ticker = lv_label_create(scr_root);
        lv_label_set_long_mode(news_ticker, LV_LABEL_LONG_SCROLL_CIRCULAR);
        lv_obj_set_style_anim_speed(news_ticker,
            settings.news_scroll_speed >= 30 ? settings.news_scroll_speed : 30, 0);
        lv_obj_set_width(news_ticker, SX(1000));
        ui_obj_align(news_ticker, LV_ALIGN_TOP_LEFT, SX(12), SY(432));
        ui_obj_set_style_text_color(news_ticker, lv_color_hex(settings.home_light_mode ? 0x1e2838 : 0xcfe0f0), 0);
        ui_obj_set_style_text_font(news_ticker, SF(18), 0);
        ui_label_set_text(news_ticker, "");
        ui_obj_add_flag(news_ticker, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(news_ticker, 12);
        lv_obj_add_event_cb(news_ticker, on_news_tap, LV_EVENT_CLICKED, NULL);
        if (!nt_show) ui_obj_add_flag(news_ticker, LV_OBJ_FLAG_HIDDEN);
    }

    /* --- Forecast band — fills the area below the upper-row tiles.
           5 day columns; each shows day label + min/max temp + a big
           weather icon. Shifted down 14 px to make room for the city
           header above; height shrunk to match so the bottom edge stays
           flush with the screen. --- */
    forecast_box = lv_obj_create(scr_root);
    ui_obj_set_style_bg_color(forecast_box, lv_color_hex(THEME_CARD_BG), 0);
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
    if (settings.custom_layout_enabled) {
        const layout_tile_t * Lf = layout_find(LT_FORECAST);
        if (!Lf || !Lf->visible) fc_show = 0;
        else {
            layout_cell_px(Lf->col, Lf->row, Lf->w, Lf->h, &fbx, &fby, &fbw, &fbh);
            fbx += 4; fby += 4; fbw -= 8; fbh -= 8;     /* small inter-tile gap */
            if (lbl_forecast_city) ui_obj_add_flag(lbl_forecast_city, LV_OBJ_FLAG_HIDDEN);
        }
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

    /* Bottom row removed entirely — the live W + cumulative gas now live
       on the top-right Energy tile. Null the refs so legacy refresh
       writers no-op cleanly. */
    lbl_bot_energy   = NULL;
    lbl_outside_main = NULL;
    lbl_outside_sub  = NULL;
    lbl_bot_waste    = NULL;
    lbl_bot_weather  = NULL;

    /* (Old narrow bottom-row Waste tile + its trash icon removed — the
       full-size Waste tile now lives in the right column.) */

    /* Settings + Inbox icons are placed at the absolute screen top-right
       (not inside the big tile) per the user's spec. They float in the
       gap above the Humidity tile's accent bar — overlapping just the
       accent line, never the humidity value. */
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

    /* Minimized-update envelope — shown (green) when the user dismisses the
     * update banner; tap re-opens the update modal. Sits left of the inbox
     * envelope. Hidden until dismissed. */
    update_env_btn = lv_btn_create(scr_root);
    lv_obj_set_size(update_env_btn, 44, 44);
    ui_obj_align(update_env_btn, LV_ALIGN_TOP_RIGHT, -118, 4);
    ui_obj_set_style_bg_color(update_env_btn, lv_color_hex(0x2e6e3a), 0);
    lv_obj_set_style_radius(update_env_btn, 22, 0);
    lv_obj_set_ext_click_area(update_env_btn, 14);
    lv_obj_add_event_cb(update_env_btn, on_update_modal_open_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * uenv = lv_label_create(update_env_btn);
    ui_label_set_text(uenv, LV_SYMBOL_ENVELOPE);
    ui_obj_set_style_text_color(uenv, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_text_font(uenv, SF(18), 0);
    lv_obj_center(uenv);
    ui_obj_add_flag(update_env_btn, LV_OBJ_FLAG_HIDDEN);

    envelope_btn = lv_btn_create(scr_root);
    lv_obj_set_size(envelope_btn, 44, 44);
    ui_obj_align(envelope_btn, LV_ALIGN_TOP_RIGHT, -66, 4);
    ui_obj_set_style_bg_color(envelope_btn, lv_color_hex(settings.home_light_mode ? 0xd0d8e2 : 0x335577), 0);
    lv_obj_set_style_radius(envelope_btn, 22, 0);
    lv_obj_set_ext_click_area(envelope_btn, 14);
    lv_obj_add_event_cb(envelope_btn, open_inbox, LV_EVENT_CLICKED, NULL);
    lv_obj_t * env_lbl = lv_label_create(envelope_btn);
    ui_label_set_text(env_lbl, LV_SYMBOL_ENVELOPE);
    ui_obj_set_style_text_color(env_lbl, lv_color_hex(settings.home_light_mode ? 0x1e2838 : 0xffffff), 0);
    ui_obj_set_style_text_font(env_lbl, SF(18), 0);
    lv_obj_center(env_lbl);

    envelope_badge = lv_obj_create(scr_root);
    lv_obj_set_size(envelope_badge, 20, 20);
    ui_obj_align(envelope_badge, LV_ALIGN_TOP_RIGHT, -60, 2);
    ui_obj_set_style_bg_color(envelope_badge, lv_color_hex(0xff3344), 0);
    lv_obj_set_style_radius(envelope_badge, 10, 0);
    ui_obj_set_style_border_width(envelope_badge, 2, 0);
    ui_obj_set_style_border_color(envelope_badge, lv_color_hex(THEME_BG), 0);
    lv_obj_set_style_pad_all(envelope_badge, 0, 0);
    ui_obj_clear_flag(envelope_badge, LV_OBJ_FLAG_SCROLLABLE);
    envelope_badge_lbl = lv_label_create(envelope_badge);
    ui_obj_set_style_text_color(envelope_badge_lbl, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_text_font(envelope_badge_lbl, SF(14), 0);
    ui_label_set_text(envelope_badge_lbl, "0");
    lv_obj_center(envelope_badge_lbl);
    ui_obj_add_flag(envelope_btn,   LV_OBJ_FLAG_HIDDEN);
    ui_obj_add_flag(envelope_badge, LV_OBJ_FLAG_HIDDEN);

    /* Devices button (#53) — replaces the old left-edge lights handle, which
     * overlapped the thermostat tile. Round button right next to the gear;
     * the envelope + update envelope shift one slot left while it shows
     * (see the refresh tick). Opens the Devices hub, like swipe-right. Not
     * created when a visible Verlichting (LT_LIGHTS) or Slimme stekker
     * (LT_SMARTPLUG) tile already leads to the hub. */
    const layout_tile_t * Llt = settings.custom_layout_enabled ? layout_find(LT_LIGHTS) : NULL;
    const layout_tile_t * Lsp = settings.custom_layout_enabled ? layout_find(LT_SMARTPLUG) : NULL;
    int have_lights_tile = (Llt && Llt->visible) || (Lsp && Lsp->visible);
    devices_btn = NULL;
    if (!have_lights_tile) {
        devices_btn = lv_btn_create(scr_root);
        lv_obj_set_size(devices_btn, 44, 44);
        ui_obj_align(devices_btn, LV_ALIGN_TOP_RIGHT, -66, 4);
        ui_obj_set_style_bg_color(devices_btn, lv_color_hex(settings.home_light_mode ? 0xd0d8e2 : 0x335577), 0);
        lv_obj_set_style_radius(devices_btn, 22, 0);
        lv_obj_set_ext_click_area(devices_btn, 14);
        lv_obj_add_event_cb(devices_btn, on_devices_btn, LV_EVENT_CLICKED, NULL);
        lv_obj_t * dl = lv_label_create(devices_btn);
        ui_label_set_text(dl, LV_SYMBOL_CHARGE);
        ui_obj_set_style_text_color(dl, lv_color_hex(settings.home_light_mode ? 0xd97706 : 0xffe08a), 0);
        ui_obj_set_style_text_font(dl, SF(20), 0);
        lv_obj_center(dl);
        ui_obj_add_flag(devices_btn, LV_OBJ_FLAG_HIDDEN);   /* refresh shows it once a backend is up */
    }

    /* --- Buienradar rain forecast tile (LT_RAINFALL) --- */
    int rtx = SX(20), rty = SY(20), rtw = SX(330), rth = SY(180);
    int rt_show = 0;
    const layout_tile_t * Lr = settings.custom_layout_enabled ? layout_find(LT_RAINFALL) : NULL;
    lv_obj_t * rain_parent = (Lr && Lr->page == 1) ? home_page1
                           : (Lr && Lr->page == 2 && home_page2) ? home_page2 : scr_root;
    if (Lr && Lr->visible) {
        layout_cell_px(Lr->col, Lr->row, Lr->w, Lr->h, &rtx, &rty, &rtw, &rth);
        rtx += 4; rty += 4; rtw -= 8; rth -= 8;
        rt_show = 1;
    }
    tile_rain = lv_obj_create(rain_parent);
    s_rain_compact = (rth < 160);
    lv_obj_set_size(tile_rain, rtw, rth);
    lv_obj_set_pos(tile_rain, rtx, rty);
    ui_obj_set_style_bg_color(tile_rain, lv_color_hex(THEME_CARD_BG), 0);
    ui_obj_set_style_border_width(tile_rain, 0, 0);
    lv_obj_set_style_radius(tile_rain, 18, 0);
    lv_obj_set_style_pad_all(tile_rain, 8, 0);
    ui_obj_clear_flag(tile_rain, LV_OBJ_FLAG_SCROLLABLE);
    ui_obj_add_flag(tile_rain, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(tile_rain, open_forecast, LV_EVENT_CLICKED, NULL);
    if (!rt_show) ui_obj_add_flag(tile_rain, LV_OBJ_FLAG_HIDDEN);

    /* Header row: Droplet icon + "Neerslag" title + 3u/24u buttons */
    lv_obj_t * r_hdr = lv_obj_create(tile_rain);
    lv_obj_set_size(r_hdr, LV_PCT(100), 28);
    ui_obj_align(r_hdr, LV_ALIGN_TOP_MID, 0, 0);
    ui_obj_set_style_bg_opa(r_hdr, LV_OPA_TRANSP, 0);
    ui_obj_set_style_border_width(r_hdr, 0, 0);
    lv_obj_set_style_pad_all(r_hdr, 0, 0);
    ui_obj_clear_flag(r_hdr, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * r_icon = lv_img_create(r_hdr);
    ui_img_set_src(r_icon, &icon_drop);
    lv_img_set_zoom(r_icon, 160);
    ui_obj_set_style_img_recolor(r_icon, lv_color_hex(0x5a9bd3), 0);
    ui_obj_set_style_img_recolor_opa(r_icon, 255, 0);
    ui_obj_align(r_icon, LV_ALIGN_LEFT_MID, 2, 0);

    rain_lbl_title = lv_label_create(r_hdr);
    ui_obj_set_style_text_color(rain_lbl_title, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(rain_lbl_title, SF(16), 0);
    ui_label_set_text(rain_lbl_title, tr("Neerslag", "Rain"));
    lv_obj_align_to(rain_lbl_title, r_icon, LV_ALIGN_OUT_RIGHT_MID, 6, 0);

    /* Toggle buttons: 3u and 24u */
    rain_btn_24h = lv_btn_create(r_hdr);
    lv_obj_set_size(rain_btn_24h, 42, 22);
    ui_obj_align(rain_btn_24h, LV_ALIGN_RIGHT_MID, -2, 0);
    lv_obj_set_style_radius(rain_btn_24h, 6, 0);
    lv_obj_set_ext_click_area(rain_btn_24h, 6);
    lv_obj_add_event_cb(rain_btn_24h, on_rain_toggle_24h, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l24 = lv_label_create(rain_btn_24h);
    ui_label_set_text(l24, "24u");
    ui_obj_set_style_text_font(l24, SF(13), 0);
    lv_obj_center(l24);

    rain_btn_3h = lv_btn_create(r_hdr);
    lv_obj_set_size(rain_btn_3h, 42, 22);
    lv_obj_align_to(rain_btn_3h, rain_btn_24h, LV_ALIGN_OUT_LEFT_MID, -6, 0);
    lv_obj_set_style_radius(rain_btn_3h, 6, 0);
    lv_obj_set_ext_click_area(rain_btn_3h, 6);
    lv_obj_add_event_cb(rain_btn_3h, on_rain_toggle_3h, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l3 = lv_label_create(rain_btn_3h);
    ui_label_set_text(l3, "3u");
    ui_obj_set_style_text_font(l3, SF(13), 0);
    lv_obj_center(l3);

    /* Subtitle (summary text) - hidden on compact tiles (e.g. 3x2) */
    rain_lbl_summary = lv_label_create(tile_rain);
    ui_obj_set_style_text_color(rain_lbl_summary, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(rain_lbl_summary, SF(14), 0);
    lv_obj_set_width(rain_lbl_summary, rtw - 16);
    lv_label_set_long_mode(rain_lbl_summary, LV_LABEL_LONG_DOT);
    ui_label_set_text(rain_lbl_summary, tr("Laden...", "Loading..."));
    ui_obj_align(rain_lbl_summary, LV_ALIGN_TOP_LEFT, 6, 32);
    if (s_rain_compact) {
        ui_obj_add_flag(rain_lbl_summary, LV_OBJ_FLAG_HIDDEN);
    }

    /* Chart */
    rain_chart = lv_chart_create(tile_rain);
    int label_w = (rtw > 180) ? 44 : 0;
    int chart_w = rtw - 16 - label_w;
    int chart_h;
    if (s_rain_compact) {
        chart_h = rth - 84;
        if (chart_h > 60) chart_h = 60;
        if (chart_h < 40) chart_h = 40;
    } else {
        chart_h = rth - 92;
        if (chart_h < 50) chart_h = 50;
    }
    lv_obj_set_size(rain_chart, chart_w, chart_h);
    ui_obj_align(rain_chart, LV_ALIGN_BOTTOM_RIGHT, -4, -20);
    ui_obj_set_style_bg_color(rain_chart, lv_color_hex(settings.home_light_mode ? 0xeef4fa : 0x141e2a), 0);
    ui_obj_set_style_border_color(rain_chart, lv_color_hex(settings.home_light_mode ? 0xccdae8 : 0x1e2c3e), 0);
    ui_obj_set_style_border_width(rain_chart, 1, 0);
    lv_obj_set_style_radius(rain_chart, 8, 0);
    lv_obj_set_style_pad_ver(rain_chart, 2, 0);
    lv_obj_set_style_pad_hor(rain_chart, 0, 0);
    ui_obj_clear_flag(rain_chart, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_chart_set_type(rain_chart, LV_CHART_TYPE_BAR);
    lv_chart_set_range(rain_chart, LV_CHART_AXIS_PRIMARY_Y, 0, 100);
    lv_chart_set_div_line_count(rain_chart, 4, 4);
    ui_obj_set_style_line_color(rain_chart, lv_color_hex(settings.home_light_mode ? 0xccddee : 0x223344), LV_PART_MAIN);
    lv_obj_set_style_line_opa(rain_chart, LV_OPA_50, LV_PART_MAIN);
    lv_obj_set_style_pad_column(rain_chart, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(rain_chart, 2, LV_PART_ITEMS);

    rain_ser = lv_chart_add_series(rain_chart, lv_color_hex(0x5a9bd3), LV_CHART_AXIS_PRIMARY_Y);

    static const char * thresh_names[] = {"Zwaar", "Matig", "Licht"};
    for (int i = 0; i < 3; i++) {
        if (label_w > 0) {
            rain_thresh_lbl[i] = lv_label_create(tile_rain);
            ui_obj_set_style_text_color(rain_thresh_lbl[i], lv_color_hex(THEME_TEXT_DIM), 0);
            ui_obj_set_style_text_font(rain_thresh_lbl[i], SF(11), 0);
            ui_label_set_text(rain_thresh_lbl[i], thresh_names[i]);
            int y_off = (chart_h * i) / 3 - 6;
            lv_obj_align_to(rain_thresh_lbl[i], rain_chart, LV_ALIGN_OUT_LEFT_TOP, -4, y_off);
        } else {
            rain_thresh_lbl[i] = NULL;
        }
    }

    /* Time markers under chart */
    for (int i = 0; i < 5; i++) {
        rain_lbl_times[i] = lv_label_create(tile_rain);
        ui_obj_set_style_text_color(rain_lbl_times[i], lv_color_hex(THEME_TEXT_DIM), 0);
        ui_obj_set_style_text_font(rain_lbl_times[i], SF(12), 0);
        ui_label_set_text(rain_lbl_times[i], "");
        if (i == 0) {
            lv_obj_align_to(rain_lbl_times[i], rain_chart, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 2);
        } else if (i == 4) {
            lv_obj_align_to(rain_lbl_times[i], rain_chart, LV_ALIGN_OUT_BOTTOM_RIGHT, 0, 2);
        } else {
            lv_obj_align_to(rain_lbl_times[i], rain_chart, LV_ALIGN_OUT_BOTTOM_LEFT, (chart_w * i) / 4 - 6, 2);
        }
    }

    rain_lbl_empty = lv_label_create(tile_rain);
    ui_obj_set_style_text_color(rain_lbl_empty, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(rain_lbl_empty, SF(15), 0);
    ui_label_set_text(rain_lbl_empty, tr("Geen neerslag verwacht", "No rain expected"));
    ui_obj_align(rain_lbl_empty, LV_ALIGN_CENTER, 0, 15);
    ui_obj_add_flag(rain_lbl_empty, LV_OBJ_FLAG_HIDDEN);

    /* Gear in the very top-right corner of the screen. */
    lv_coord_t gear_sz = 54;
    lv_obj_t * gear = lv_btn_create(scr_root);
    lv_obj_set_size(gear, gear_sz, gear_sz);
    ui_obj_align(gear, LV_ALIGN_TOP_RIGHT, -6, 4);
    ui_obj_set_style_bg_color(gear, lv_color_hex(settings.home_light_mode ? 0xd0d8e2 : 0x223344), 0);
    lv_obj_set_style_radius(gear, gear_sz / 2, 0);
    lv_obj_set_ext_click_area(gear, 25);
    lv_obj_add_event_cb(gear, open_settings, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(gear, on_gear_longpress, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_t * gear_lbl = lv_label_create(gear);
    ui_label_set_text(gear_lbl, LV_SYMBOL_SETTINGS);
    ui_obj_set_style_text_color(gear_lbl, lv_color_hex(settings.home_light_mode ? 0x1e2838 : 0xffffff), 0);
    ui_obj_set_style_text_font(gear_lbl, &lv_font_montserrat_24, 0);
    lv_obj_center(gear_lbl);

    /* Pinned device tiles were built before the forecast strip, so raise them
     * above it now that every tile exists. */
    for (int p = 0; p < home_pin_count; p++)
        if (home_pins[p].tile) lv_obj_move_foreground(home_pins[p].tile);

    /* Ensure gear is always in the foreground so nothing intercepts touches */
    lv_obj_move_foreground(gear);
    home_set_dot(home_tile_page);   /* the page dots over every tile built after them */

    if (!refresh_timer) refresh_timer = lv_timer_create(refresh_cb, 500, NULL);
    return scr_root;
}

void screen_home_destroy(void) {
    if (scr_root) {
        if (refresh_timer) { lv_timer_del(refresh_timer); refresh_timer = NULL; }
        if (map_timer) { lv_timer_del(map_timer); map_timer = NULL; }
        lv_obj_t * s = scr_root;
        scr_root = NULL;
        lbl_t_clock_h = NULL;
        lbl_t_clock_colon = NULL;
        lbl_t_clock_m = NULL;
        lbl_t_temp = NULL;
        lbl_t_temp_unit = NULL;
        lbl_t_setpoint = NULL;
        lbl_t_burner = NULL;
        lbl_t_pressure = NULL;
        lbl_t_humidity = NULL;
        lbl_t_ppm = NULL;
        lbl_t_tvoc = NULL;
        lbl_t_date = NULL;
        lbl_t_aq = NULL;
        lbl_waste_date = NULL;
        lbl_waste_type = NULL;
        lbl_waste_date_2 = NULL;
        lbl_waste_type_2 = NULL;
        lbl_waste_date_3 = NULL;
        lbl_waste_type_3 = NULL;
        waste_icon_1 = NULL;
        waste_icon_2 = NULL;
        waste_icon_3 = NULL;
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
        lbl_lt_sp_name = NULL;
        btn_lt_sp_toggle = NULL;
        lbl_lt_sp_toggle = NULL;
        lbl_lt_sp_power = NULL;
        tile_climate = NULL;
        tile_clockstudio = NULL;
        tile_hflows = NULL;
        tile_tdial = NULL;
        tile_wifiqr = NULL;
        tile_radar = NULL;
        tile_camera = NULL;
        tile_wxnow = NULL; wxn_blk = NULL; wxn_title = NULL;
        wq_tile_forget();
        for (int k = 0; k < TILE_SLOT_HOME_N; k++) hs_tile[k] = hs_title[k] = hs_main[k] = hs_sub[k] = NULL;
        g_hs_count = 0;
        lbl_cl_hum = NULL;
        lbl_cl_quality = NULL;
        lbl_cl_air = NULL;
        tile_news_sum_lbl = NULL;
        tile_cal_dates = NULL;
        tile_cal_times = NULL;
        tile_cal_titles = NULL;
        lbl_bot_energy = NULL;
        lbl_bot_weather = NULL;
        lbl_bot_waste = NULL;
        lbl_inbox_main = NULL;
        lbl_inbox_sub = NULL;
        water_spinner = NULL;
        forecast_box = NULL;
        lbl_outside_main = NULL;
        lbl_outside_sub = NULL;
        for (int i = 0; i < WEATHER_FORECAST_DAYS; i++) {
            hb_blk[i] = NULL;
        }
        envelope_btn = NULL;
        envelope_badge = NULL;
        envelope_badge_lbl = NULL;
        update_banner = NULL;
        update_banner_lbl = NULL;
        update_env_btn = NULL;
        lbl_forecast_city = NULL;
        lbl_life360_a = NULL;
        lbl_life360_b = NULL;
        lbl_life360_c = NULL;
        tile_waste = NULL;
        tile_energy = NULL;
        tile_vent = NULL;
        vent_fan_img = NULL;
        lbl_vent_offline = NULL;
        vent_btn_low = NULL;
        vent_btn_high = NULL;
        vent_btn_auto = NULL;
        vent_btn_timer = NULL;
        vent_timer_lbl = NULL;
        lbl_boiler_state = NULL;
        lbl_boiler_pressure = NULL;
        vent_anim_period_ms = -1;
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
        lbl_lt_sonos_main = NULL;
        lbl_lt_sonos_sub = NULL;
        home_page1 = NULL;
        home_page2 = NULL;
        for (int k = 0; k < LAYOUT_PAGES; k++) home_dot[k] = page_edit_btn[k] = NULL;
        for (int k = 0; k < TILE_SLOT_P1_N; k++) p1_title[k] = p1_main[k] = p1_sub[k] = NULL;
        for (int k = 0; k < TILE_SLOT_P3_N; k++) p3_title[k] = p3_main[k] = p3_sub[k] = NULL;
        g_p1_count = 0;
        g_p3_count = 0;
        home_npages = 2;
        news_box = NULL;
        news_ticker = NULL;
        news_last_first[0] = '\0';
        news_last_nn = 0;
        devices_btn = NULL;
        tile_rain = NULL;
        rain_lbl_title = NULL;
        rain_lbl_summary = NULL;
        rain_btn_3h = NULL;
        rain_btn_24h = NULL;
        rain_chart = NULL;
        rain_ser = NULL;
        rain_lbl_empty = NULL;
        for (int i = 0; i < 3; i++) rain_thresh_lbl[i] = NULL;
        for (int i = 0; i < 5; i++) rain_lbl_times[i] = NULL;
        s_rain_compact = 0;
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
