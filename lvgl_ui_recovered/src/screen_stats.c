/*
 * Statistics screen V2.
 * - Metric tabs: Elektriciteit / Zon / Gas / Water / CV bar / Stekkers
 *   (Z-Wave plugs, only when there are any)
 * - Period tabs: now (an hour of 5-minute flow) / hours / days / weeks /
 *   months / years, and "Dit jaar" (Jan..Dec against the year before)
 * - lv_chart of values from the matching hcb_rrd archive
 *
 * Live (flow) metrics use the 5-min archive for the "now" window. Cumulative
 * meters use 5yrhours for the hours, 10yrdays for days / weeks / months
 * (water: 10yrhours, its only archive) and year bounds for the years —
 * values are diffed between adjacent samples to show usage-per-period
 * rather than the raw cumulative.
 */
#include "screens.h"
#include "display.h"
#include "i18n.h"
#include "stats.h"
#include "stats_now.h"
#include "hist.h"
#include "airhist.h"
#include "homewizard.h"
#include "meteradapter.h"
#include "p1esphome.h"
#include "energy.h"
#include "settings.h"
#include "theme.h"
#include "ui_page.h"
#include "boxtalk.h"
#include "plugs.h"
#include "energy_prices.h"
#include "stats_curve.h"   /* Nu as a day curve (#136) */
#include "use_sun.h"       /* ... with the house's own use and the sun (#146) */
#include "day_totals.h"    /* day_totals_battery */
#include "energy_check.h"  /* Grafiek nakijken, the night check's line */
#include "ui_form.h"       /* the standard button */
#include "stats_degday.h"  /* Gas > Per graaddag */
#include "stats_night.h"   /* Elektriciteit > Sluipverbruik */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <time.h>

static lv_obj_t * scr_root = NULL;
static lv_obj_t * chart;
static lv_chart_series_t * cs;
static lv_obj_t * lbl_metric_name;
static lv_obj_t * lbl_unit;
static lv_obj_t * lbl_value;
static lv_obj_t * lbl_legend = NULL;   /* left column under the rates: source / export */
static lv_obj_t * tab_metric_btns[6];
#define N_PERIOD 7
static lv_obj_t * tab_period_btns[N_PERIOD];

/* "Dit jaar" view (PERIOD_THISYEAR): Jan..Dec of one year, each month next
 * to the same month of the year before (grey, the `cs` series on the left;
 * `g_cs_cur` on the right holds the year itself). Months still to come show
 * a transparent forecast bar: last year's month x this year's trend so far. The
 * second series exists only while this view is shown: LVGL 8.3 also counts
 * hidden series when it sizes the bars. */
static lv_chart_series_t * g_cs_cur = NULL;
static double g_yr_prev[12], g_yr_cur[12], g_yr_fc[12];
static int    g_yr_have_prev[12], g_yr_have_cur[12];
static int    g_yr_year = 0;        /* the year shown */
static int    g_yr_cm = -1;         /* current month (0-11) in the shown year, -1 = a past year */
static int    g_yr_any_prev = 0;    /* last year has data at all */
#define YR_PREV_COLOR (settings.home_light_mode ? 0xa9b6c4 : 0x66788e)   /* last year's bars */

/* Mode (UoM vs Euro) & rate widgets */
static lv_obj_t * btn_mode_uom = NULL;
static lv_obj_t * btn_mode_euro = NULL;
static lv_obj_t * lbl_rates_title = NULL;
static lv_obj_t * btn_rate_elec = NULL;
static lv_obj_t * lbl_rate_elec = NULL;
static lv_obj_t * btn_rate_gas = NULL;
static lv_obj_t * lbl_rate_gas = NULL;

static int g_gas_now_hourly_fallback = 0;

/* Rate edit modal */
static lv_obj_t * g_rate_backdrop = NULL;
static lv_obj_t * g_rate_ta = NULL;
static int        g_rate_edit_target = 0; /* 0 = elec, 1 = gas */

static void close_rate_modal(void) {
    if (g_rate_backdrop) {
        lv_obj_del(g_rate_backdrop);
        g_rate_backdrop = NULL;
        g_rate_ta = NULL;
    }
}

/* Time navigation widgets */
static lv_obj_t * btn_nav_prev = NULL;
static lv_obj_t * btn_nav_next = NULL;
static lv_obj_t * lbl_nav_range = NULL;
static int        g_time_offset = 0;     /* 0 = present, -1 = 1 window back, etc. */
static lv_obj_t * g_curve = NULL;        /* Nu as a day curve (render_curve) */
static lv_obj_t * btn_line = NULL;       /* its Lijn button */
static long       g_current_start_t = 0;
static long       g_current_end_t = 0;

typedef enum {
    PERIOD_NOW,     /* 12 x 5-minute intervals (past 1 hour) */
    PERIOD_HOURS,   /* 24 hours (24 hourly bars) */
    PERIOD_DAYS,    /* 31 days (31 daily bars) */
    PERIOD_WEEKS,   /* 12 weeks (12 weekly bars) */
    PERIOD_MONTHS,  /* 12 months (12 monthly bars) */
    PERIOD_YEARS,   /* 12 years (12 yearly bars) */
    PERIOD_THISYEAR /* Jan..Dec of one year vs the year before (tab between Maanden and Jaren) */
} period_t;

typedef struct {
    const char * label;
    const char * unit_flow;   /* W / l/h / l/min */
    const char * unit_cum;    /* kWh / m3 */
    /* Logger names for flow and (where applicable) cumulative */
    const char * flow_logger;
    const char * cum_logger;
    /* For Electricity we sum two tariffs (nt + lt). */
    const char * cum_logger_extra;
    uint32_t color;
    /* local_hist: not in hcb_rrd — read from freetoon's airhist recorder
       (instantaneous values, never diffed; it reads the pressure ring).
       No metric sets it at present. */
    int local_hist;
} metric_t;
static const metric_t metrics[6] = {
    {"Electricity", "W",     "kWh",  "elec_flow",                  "elec_quantity_nt",      "elec_quantity_lt",      0xaa77ff, 0},
    /* Solar: the stock solar-meter loggers (analog S0 sensor on the meter
     * adapter); fallback = P1 return delivery (*_produ), see solar_produ(). */
    {"Solar",       "W",     "kWh",  "elec_solar_flow",            "elec_solar_quantity",   NULL,                    0xeeaa22, 0},
    {"Gas",         "m³/h",  "m³",   "gas_flow",                   "gas_quantity",          NULL,                    0xffaa44, 0},
    {"Water",       "l/min", "m³",   "water_flow",                 "water_quantity",        NULL,                    0x44aaff, 0},
    {"CV bar",      "bar",   "bar",  "thermstat_boilerChPressure", "thermstat_boilerChPressure", NULL,          0x5fb3ff, 0},
    /* Z-Wave smart plugs: logger chosen at run time (plugs.c) */
    {"Plugs",       "W",     "kWh",  NULL,                         NULL,                    NULL,                    0x3fbf7f, 0},
};
#define N_METRIC ((int)(sizeof metrics / sizeof metrics[0]))
#define M_PLUG   5

/* Z-Wave smart plugs found in the hcb_rrd config (tab hidden when none). */
static plug_t g_plugs[PLUG_MAX];
static int    g_plug_n = 0;
static int    g_plug_sel = 0;
static lv_obj_t * btn_plug_next = NULL;
static int selected_metric;   /* defined below */

static int is_plug(void) { return selected_metric == M_PLUG && g_plug_n > 0; }
/* Elektriciteit, Zon, Gas, Water: meters with years of daily history
 * ("Dit jaar" view); CV bar and the plugs keep a month or a year at most. */
static int metric_has_year(void) { return selected_metric >= 0 && selected_metric <= 3; }

/* A "Dit jaar" amount: kWh / m3, or euro in the euro view. */
static int metric_has_euro(void);
static void yr_fmt(char * o, size_t n, double v) {
    if (settings.stats_show_euro && metric_has_euro()) {
        if (v >= 100) snprintf(o, n, "€ %.0f", v);
        else          snprintf(o, n, "€ %.2f", v);
    } else {
        const char * u = metrics[selected_metric].unit_cum;
        if (v >= 100)      snprintf(o, n, "%.0f %s", v, u);
        else if (v >= 10)  snprintf(o, n, "%.1f %s", v, u);
        else               snprintf(o, n, "%.2f %s", v, u);
    }
}
/* Euro view: electricity, solar, gas and the plugs (electricity tariff). */
static int metric_has_euro(void) { return selected_metric <= 2 || is_plug(); }

static const char * metric_title(int i) {
    switch (i) {
        case 0: return tr("Elektriciteit", "Electricity");
        case 1: return tr("Zon", "Solar");
        case 2: return tr("Gas", "Gas");
        case 3: return tr("Water", "Water");
        case 4: return tr("CV bar", "CH bar");
        case 5: return tr("Stekkers", "Plugs");
        default: return "";
    }
}

static int      selected_metric = 0;
static period_t selected_period = PERIOD_NOW;
static stats_series_t  series;
static stats_series_t  series2;   /* for elec second tariff */

/* Solar tab without a solar meter: fall back to the P1 return-delivery
 * counters (two tariffs, summed like electricity). Sets g_solar_produ so the
 * diff/sum step treats series2 as the second tariff. */
static int g_solar_produ = 0;
static int solar_produ(const char * rra, long from, long to, int n) {
    g_solar_produ = 1;
    if (stats_fetch_range("elec_quantity_lt_produ", rra, from, to, n, &series2) != 0)
        series2.n = 0;
    return stats_fetch_range("elec_quantity_nt_produ", rra, from, to, n, &series);
}

/* Interactive tooltip balloon for bar values */
static lv_obj_t   * s_tooltip_box = NULL;
static lv_obj_t   * s_tooltip_lbl = NULL;
static lv_timer_t * s_tooltip_timer = NULL;
static int          s_tooltip_last_id = -1;

static void hide_tooltip(void) {
    if (s_tooltip_box && !lv_obj_has_flag(s_tooltip_box, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(s_tooltip_box, LV_OBJ_FLAG_HIDDEN);
    }
    s_tooltip_last_id = -1;
}

/* The auto-hide timer lives as long as the screen and is paused, not
 * deleted, after it fires. It used to be a repeat_count=1 timer: LVGL frees
 * those itself after the tick, but s_tooltip_timer kept pointing at it, so
 * the next tap wrote into freed memory and leaving the screen double-freed. */
static void tooltip_timer_cb(lv_timer_t * t) {
    hide_tooltip();
    lv_timer_pause(t);
}

/* dynamic-price refresh (defined further down) */
static lv_timer_t * g_price_timer;
static lv_obj_t *   btn_prices;
static void on_price_news(void);

static void on_scr_delete(lv_event_t * e) {
    (void)e;
    if (g_price_timer) { lv_timer_del(g_price_timer); g_price_timer = NULL; }
    ep_remove_listener(on_price_news);
    btn_prices = NULL;
    if (s_tooltip_timer) {
        lv_timer_del(s_tooltip_timer);
        s_tooltip_timer = NULL;
    }
    s_tooltip_box = NULL;
    s_tooltip_lbl = NULL;
    s_tooltip_last_id = -1;
    btn_plug_next = NULL;
    lbl_legend = NULL;
    g_curve = NULL;
    btn_line = NULL;
    g_cs_cur = NULL;          /* went with the chart */
    for (int i = 0; i < N_METRIC; i++) tab_metric_btns[i] = NULL;
    scr_root = NULL;
}

/* ---- Meterstanden (absolute P1 meter readings) ---------------------------
 * Like the stock UI's "Meterstanden" button on the Grafiek screen: a pop-up
 * with the current cumulative readings. They come from the same hcb_rrd
 * loggers the charts use (Wh / litres); the latest sample is the current
 * reading. Through stats_fetch_range, so client mode reads the master. */
static lv_obj_t * s_meter_modal = NULL;

static void meter_modal_close(void) {
    if (s_meter_modal) { lv_obj_del(s_meter_modal); s_meter_modal = NULL; }
}
static void on_meter_close(lv_event_t * e) { (void)e; meter_modal_close(); }
static void on_meter_modal_delete(lv_event_t * e) {
    if (lv_event_get_target(e) == s_meter_modal) s_meter_modal = NULL;
}

/* Latest real (non-NaN) reading of a cumulative logger, or NAN. */
static double meter_latest(const char * logger) {
    static stats_series_t s;
    long now = (long)time(NULL);
    /* the newest value, the running hour included: a read without a range
     * shows the bin that is still filling (a range shows it as empty, as
     * hcb_rrd does), so a client shows its master's reading right away and
     * not only after the hour is over (.16 / .18, 2026-12-17) */
    double lv;
    long lts = 0;
    if (hist_last(logger, "5yrhours", &lv, &lts, 0) == 0 && !isnan(lv) && lv > 0 && lts > now - 6 * 3600)
        return lv;
    /* hcb_rrd stamps hourly buckets with their end time, so include the
     * running hour that ends in the future. */
    if (stats_fetch_range(logger, "5yrhours", now - 6 * 3600, now + 3600, 8, &s) != 0) return NAN;
    for (int i = s.n - 1; i >= 0; i--)
        if (!isnan(s.samples[i]) && s.samples[i] > 0) return s.samples[i];
    return NAN;
}

/* "7.384" — Dutch grouping, whole units without decimals. */
static void fmt_reading(char * out, size_t n, double v) {
    if (v < 0) v = 0;
    long long whole = (long long)(v + 0.5);   /* round to nearest whole unit */
    char digits[32];
    snprintf(digits, sizeof digits, "%lld", whole);
    char grouped[48];
    int len = (int)strlen(digits), o = 0;
    for (int i = 0; i < len && o < (int)sizeof grouped - 2; i++) {
        if (i > 0 && (len - i) % 3 == 0) grouped[o++] = '.';
        grouped[o++] = digits[i];
    }
    grouped[o] = 0;
    snprintf(out, n, "%s", grouped);
}

static void meter_row(lv_obj_t * card, int row, const char * name, double v,
                      double div, const char * unit) {
    lv_obj_t * l = lv_label_create(card);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(l, SF(20), 0);
    lv_label_set_text(l, name);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(24), SY(78 + row * 52));

    char val[48], txt[64];
    if (isnan(v)) snprintf(txt, sizeof txt, "--");
    else { fmt_reading(val, sizeof val, v / div); snprintf(txt, sizeof txt, "%s %s", val, unit); }
    lv_obj_t * r = lv_label_create(card);
    lv_obj_set_style_text_color(r, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(r, SF(24), 0);
    lv_label_set_text(r, txt);
    lv_obj_align(r, LV_ALIGN_TOP_RIGHT, SX(-24), SY(76 + row * 52));
}

static void on_meter_open(lv_event_t * e) {
    (void)e;
    if (s_meter_modal || !scr_root) return;
    hide_tooltip();

    /* The meter's own registers, in Wh / litres (rows divide by 1000):
     *  - HomeWizard / ESPHome P1 as energy source: the P1 telegram totals.
     *    Dutch DSMR: tariff 1 (1.8.1) is LOW, tariff 2 (1.8.2) is NORMAL.
     *  - otherwise happ_pwrusage's powerUsage/gasUsage datasets (boxtalk.c),
     *    exactly what the stock "Meterstanden" pop-up shows.
     * Only without any of those: the hcb_rrd loggers. Those are hcb_rrd's
     * own running totals and can differ from the meter (backlog #38: after a
     * meter swap they kept counting from the old values), so say so. */
    energy_readings_t rd;
    int have = energy_readings(&rd);
    double e_nt = rd.elec_normal_wh, e_lt = rd.elec_low_wh, gas = rd.gas_l,
           p_nt = rd.prod_normal_wh, p_lt = rd.prod_low_wh;
    int from_rrd = 0;
    if (!have) {
        /* local hcb_rrd (or the master's in client mode), a few small requests */
        e_nt = meter_latest("elec_quantity_nt");
        e_lt = meter_latest("elec_quantity_lt");
        gas  = meter_latest("gas_quantity");
        p_nt = meter_latest("elec_quantity_nt_produ");
        p_lt = meter_latest("elec_quantity_lt_produ");
        from_rrd = !isnan(e_nt) || !isnan(e_lt) || !isnan(gas);
    }
    fprintf(stderr, "[meter] Meterstanden source: %s (normal %.0f, low %.0f, gas %.0f)\n",
            have ? rd.source : from_rrd ? "hcb_rrd fallback (no happ_pwrusage dataset)" : "none",
            e_nt, e_lt, gas);
    int has_prod = !isnan(p_nt) || !isnan(p_lt);

    s_meter_modal = lv_obj_create(scr_root);
    lv_obj_remove_style_all(s_meter_modal);
    lv_obj_set_size(s_meter_modal, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_meter_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_meter_modal, LV_OPA_60, 0);
    lv_obj_add_flag(s_meter_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_meter_modal, on_meter_close, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_meter_modal, on_meter_modal_delete, LV_EVENT_DELETE, NULL);

    int rows = 3 + (has_prod ? 2 : 0);
    lv_obj_t * card = lv_obj_create(s_meter_modal);
    lv_obj_set_size(card, SX(560), SY(150 + rows * 52));
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);       /* taps on the card don't close */

    lv_obj_t * t = lv_label_create(card);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(26), 0);
    lv_label_set_text(t, tr("Meterstanden", "Meter readings"));
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, SX(24), SY(20));

    int row = 0;
    meter_row(card, row++, tr("Stroom normaal", "Electricity normal"), e_nt, 1000.0, "kWh");
    meter_row(card, row++, tr("Stroom laag", "Electricity low"),       e_lt, 1000.0, "kWh");
    meter_row(card, row++, tr("Gas", "Gas"),                           gas,  1000.0, "m³");
    if (has_prod) {
        meter_row(card, row++, tr("Teruglevering normaal", "Export normal"), p_nt, 1000.0, "kWh");
        meter_row(card, row++, tr("Teruglevering laag", "Export low"),       p_lt, 1000.0, "kWh");
    }

    lv_obj_t * b = lv_btn_create(card);
    lv_obj_set_size(b, SX(160), SY(48));
    lv_obj_align(b, LV_ALIGN_BOTTOM_MID, 0, SY(-18));
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_add_event_cb(b, on_meter_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bl = lv_label_create(b);
    lv_obj_set_style_text_color(bl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(bl, SF(20), 0);
    lv_label_set_text(bl, tr("Sluiten", "Close"));
    lv_obj_center(bl);
}

static void on_prices_open(lv_event_t * e) { (void)e; ui_push_owned(screen_prices_create()); }

/* The X: close the open dialogs first, then the page closes as usual. */
static void dd_help_close(void);        /* Per graaddag, screen_stats_dd.inc */
static int  dd_mode(void);
static void dd_tooltip(int b, char * buf, size_t sz);
static int  sl_mode(void);              /* Sluipverbruik, screen_stats_sl.inc */
static void sl_tooltip(int b, char * buf, size_t sz);
static void on_sl_line_draw(lv_event_t * e);

static int close_hook(void * u) {
    (void)u;
    close_rate_modal();
    meter_modal_close();
    hide_tooltip();
    energy_popup_close_all();       /* Grafiek nakijken / herstellen: the page stays alive, its popups must not */
    dd_help_close();
    return 0;
}

static void reload_and_render(void);

/* Final bar values + labels, produced by render_chart's bucketing step.
 * The chart shows these directly (one bar per bucket). */
static double g_bar_val[64];
static int    g_unit_wh = 0;   /* plug bars shown in Wh (tiny kWh values) */
static char   g_bar_label[64][8];
static int    g_bar_count = 0;
static int    g_y_scale = 1;
static int    g_dd_running = -1;      /* Per graaddag > Winters: the bar of the running winter (transparent) */

/* Teruglevering (Elektriciteit tab): the P1 return-delivery counters
 * (elec_quantity_nt/lt_produ, "Nu" = elec_produ_flow), one value per import
 * bar, drawn below the zero line in EXPORT_COLOR. Not in the euro view. */
#define EXPORT_COLOR 0x3ccf7a
static stats_series_t series3, series4;
static int    g_exp_loaded = 0;      /* series3 (+4) hold this view's export data */
static double g_exp_val[64];
static int    g_exp_have = 0;        /* some export in this view: chart goes below 0 */
static lv_coord_t g_y_min_s = 0, g_y_max_s = 1;   /* chart range, scaled units */
/* lbl_legend: declared at the top */

/* Manual X-axis labels under the chart: one per bar up to 16 bars, else 7
 * evenly spaced ones (place_x_labels). */
#define XLBL_COUNT 24
static lv_obj_t * g_xlbl[XLBL_COUNT] = {0};
#define XLBL_Y SY(535)

/* Position of bar b (chart-relative). With the "Dit jaar" pair: the middle
 * of the two bars, at the taller one. */
static void bar_point(int b, lv_point_t * pt) {
    lv_chart_get_point_pos_by_id(chart, cs, (uint16_t)b, pt);
    if (g_cs_cur) {
        lv_point_t p2;
        lv_chart_get_point_pos_by_id(chart, g_cs_cur, (uint16_t)b, &p2);
        pt->x = (pt->x + p2.x) / 2;
        if (p2.y < pt->y) pt->y = p2.y;
    }
}

static void place_x_labels(void) {
    for (int i = 0; i < XLBL_COUNT; i++)
        if (g_xlbl[i]) lv_obj_add_flag(g_xlbl[i], LV_OBJ_FLAG_HIDDEN);
    if (g_bar_count <= 0 || !chart || !cs) return;

    lv_obj_update_layout(chart);
    lv_coord_t chart_x = lv_obj_get_x(chart);

    int shown = (g_bar_count <= 16) ? g_bar_count : 7;
    if (shown > XLBL_COUNT) shown = XLBL_COUNT;

    for (int k = 0; k < shown; k++) {
        int b = (g_bar_count <= 16) ? k
              : (shown > 1 ? k * (g_bar_count - 1) / (shown - 1) : 0);
        lv_point_t pt;
        bar_point(b, &pt);
        int cx = chart_x + pt.x;

        if (!g_xlbl[k]) continue;
        lv_label_set_text(g_xlbl[k], g_bar_label[b]);
        lv_obj_set_width(g_xlbl[k], SX(58));
        lv_obj_set_style_text_align(g_xlbl[k], LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(g_xlbl[k], cx - SX(29), XLBL_Y);
        lv_obj_clear_flag(g_xlbl[k], LV_OBJ_FLAG_HIDDEN);
    }
}

static void show_tooltip(int b, int bar_screen_x, int bar_screen_y) {
    if (b < 0 || b >= g_bar_count || !scr_root || !chart) return;

    const metric_t * m = &metrics[selected_metric];
    int show_euro = settings.stats_show_euro && metric_has_euro() && !dd_mode() && !sl_mode();
    char buf[112];
    double val = g_bar_val[b];

    if (dd_mode()) {
        dd_tooltip(b, buf, sizeof buf);
    } else if (sl_mode()) {
        sl_tooltip(b, buf, sizeof buf);
    } else if (selected_period == PERIOD_THISYEAR) {
        /* "mrt • 2026: 312 kWh" + "2025: 340 kWh", or the forecast */
        char a[32], p[32];
        yr_fmt(a, sizeof a, b == g_yr_cm || g_yr_cm < 0 || b < g_yr_cm ? g_yr_cur[b] : g_yr_fc[b]);
        yr_fmt(p, sizeof p, g_yr_prev[b]);
        int future = g_yr_cm >= 0 && b > g_yr_cm;
        int l = snprintf(buf, sizeof buf, "%s • %d: %s%s", g_bar_label[b], g_yr_year,
                         future ? "~" : "", (future || g_yr_have_cur[b]) ? a : "--");
        if (future) snprintf(buf + l, sizeof buf - (size_t)l, "%s", tr(" (verwachting)", " (forecast)"));
        else if (b == g_yr_cm) {
            char f[32];
            yr_fmt(f, sizeof f, g_yr_fc[b]);
            snprintf(buf + l, sizeof buf - (size_t)l, tr(" (verw. %s)", " (exp. %s)"), f);
        }
        l = (int)strlen(buf);
        if (g_yr_any_prev)
            snprintf(buf + l, sizeof buf - (size_t)l, "\n%d: %s", g_yr_year - 1, g_yr_have_prev[b] ? p : "--");
    } else if (show_euro) {
        if (selected_period == PERIOD_NOW) {
            snprintf(buf, sizeof buf, tr("%s • € %.2f/u", "%s • € %.2f/h"), g_bar_label[b], val);
        } else {
            snprintf(buf, sizeof buf, "%s • € %.2f", g_bar_label[b], val);
        }
    } else if (selected_period == PERIOD_NOW && !is_plug()) {   /* plugs: hourly kWh */
        if (strcmp(m->unit_flow, "W") == 0) {
            snprintf(buf, sizeof buf, "%s • %.0f W", g_bar_label[b], val);
        } else if (strcmp(m->unit_flow, "m³/h") == 0) {
            snprintf(buf, sizeof buf, "%s • %.2f m³/h", g_bar_label[b], val);
        } else if (strcmp(m->unit_flow, "l/min") == 0 || strcmp(m->unit_flow, "l/h") == 0) {
            snprintf(buf, sizeof buf, "%s • %.0f l/min", g_bar_label[b], val);
        } else {
            snprintf(buf, sizeof buf, "%s • %.2f %s", g_bar_label[b], val, m->unit_flow);
        }
    } else {
        if (strcmp(m->label, "CV bar") == 0) {
            snprintf(buf, sizeof buf, "%s • %.2f bar", g_bar_label[b], val);
        } else if (g_unit_wh) {
            snprintf(buf, sizeof buf, "%s • %.0f Wh", g_bar_label[b], val);
        } else if (val < 10.0 && val > 0.0) {
            snprintf(buf, sizeof buf, "%s • %.3f %s", g_bar_label[b], val, m->unit_cum);
        } else if (val < 100.0) {
            snprintf(buf, sizeof buf, "%s • %.2f %s", g_bar_label[b], val, m->unit_cum);
        } else {
            snprintf(buf, sizeof buf, "%s • %.1f %s", g_bar_label[b], val, m->unit_cum);
        }
    }

    if (!s_tooltip_box) {
        s_tooltip_box = lv_obj_create(scr_root);
        lv_obj_remove_style_all(s_tooltip_box);
        lv_obj_set_size(s_tooltip_box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(s_tooltip_box, lv_color_hex(0x0e1a2a), 0);
        lv_obj_set_style_bg_opa(s_tooltip_box, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(s_tooltip_box, 2, 0);
        lv_obj_set_style_radius(s_tooltip_box, 6, 0);
        lv_obj_set_style_pad_hor(s_tooltip_box, SX(8), 0);
        lv_obj_set_style_pad_ver(s_tooltip_box, SY(4), 0);
        lv_obj_clear_flag(s_tooltip_box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

        s_tooltip_lbl = lv_label_create(s_tooltip_box);
        lv_obj_set_style_text_color(s_tooltip_lbl, lv_color_hex(0xffffff), 0);
        lv_obj_set_style_text_font(s_tooltip_lbl, SF(15), 0);
        lv_obj_center(s_tooltip_lbl);
    }

    if (g_exp_have && !show_euro && g_exp_val[b] > 0) {
        size_t l = strlen(buf);
        if (selected_period == PERIOD_NOW)
            snprintf(buf + l, sizeof buf - l, tr("\nterug %.0f W", "\nexport %.0f W"), g_exp_val[b]);
        else
            snprintf(buf + l, sizeof buf - l, tr("\nterug %.2f kWh", "\nexport %.2f kWh"), g_exp_val[b]);
    }

    lv_obj_set_style_border_color(s_tooltip_box, lv_color_hex(m->color), 0);
    lv_label_set_text(s_tooltip_lbl, buf);
    lv_obj_update_layout(s_tooltip_box);

    lv_coord_t tip_w = lv_obj_get_width(s_tooltip_box);
    lv_coord_t tip_h = lv_obj_get_height(s_tooltip_box);

    lv_area_t coords;
    lv_obj_get_coords(chart, &coords);

    lv_coord_t tip_x = bar_screen_x - (tip_w / 2);
    if (tip_x < coords.x1 + SX(4)) tip_x = coords.x1 + SX(4);
    if (tip_x + tip_w > coords.x2 - SX(4)) tip_x = coords.x2 - SX(4) - tip_w;

    lv_coord_t tip_y;
    if (bar_screen_y < SY(285)) {
        tip_y = bar_screen_y + SY(8); /* place slightly inside the tall bar */
    } else {
        tip_y = bar_screen_y - tip_h - SY(6); /* place right above the bar */
    }

    lv_obj_set_pos(s_tooltip_box, tip_x, tip_y);
    lv_obj_clear_flag(s_tooltip_box, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_tooltip_box);

    s_tooltip_last_id = b;

    /* Start / reset 5-second auto-hide timer */
    if (!s_tooltip_timer) {
        s_tooltip_timer = lv_timer_create(tooltip_timer_cb, 5000, NULL);
    } else {
        lv_timer_reset(s_tooltip_timer);
        lv_timer_resume(s_tooltip_timer);
    }
}

static void on_chart_click(lv_event_t * e) {
    (void)e;
    if (g_bar_count <= 0 || !chart || !cs) return;

    lv_indev_t * indev = lv_indev_get_act();
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);

    lv_area_t coords;
    lv_obj_get_coords(chart, &coords);

    /* Check if click was within chart horizontally */
    if (p.x < coords.x1 - 10 || p.x > coords.x2 + 10) return;

    /* Find the closest bar to the touch X coordinate */
    int best_b = -1;
    int best_dist = 999999;
    lv_point_t best_pt = {0};

    for (int b = 0; b < g_bar_count; b++) {
        lv_point_t pt;
        bar_point(b, &pt);
        int bar_screen_x = coords.x1 + pt.x;
        int d = abs(p.x - bar_screen_x);
        if (d < best_dist) {
            best_dist = d;
            best_b = b;
            best_pt = pt;
        }
    }

    if (best_b < 0) return;

    /* If tapping the same bar that is currently open, toggle it off */
    if (s_tooltip_last_id == best_b && s_tooltip_box && !lv_obj_has_flag(s_tooltip_box, LV_OBJ_FLAG_HIDDEN)) {
        hide_tooltip();
        return;
    }

    show_tooltip(best_b, coords.x1 + best_pt.x, coords.y1 + best_pt.y);
}

/* The colour key above the chart ("2026 t.o.v. 2025") in the colours of the bars. As text on the light theme those are
 * too pale (orange, yellow, light grey): there a darker shade of the same colour. */
static unsigned key_col_cur(void) {
    static const uint32_t dark[4] = { 0x6d28d9, 0x854d0e, 0xb0450a, 0x0369a1 };    /* Elektriciteit, Zon, Gas, Water */
    int m = selected_metric;
    return (settings.home_light_mode && m >= 0 && m < 4 ? dark[m] : metrics[m].color) & 0xffffff;
}
static unsigned key_col_prev(void) { return settings.home_light_mode ? 0x55657a : YR_PREV_COLOR; }

static void update_nav_range_label(long start_t, long end_t) {
    if (!lbl_nav_range) return;
    char buf[96] = "";
    struct tm tm_start, tm_end;
    time_t ts = (time_t)start_t, te = (time_t)end_t;
    localtime_r(&ts, &tm_start);
    localtime_r(&te, &tm_end);

    switch (selected_period) {
        case PERIOD_NOW:
            if (g_time_offset == 0) {
                snprintf(buf, sizeof(buf), "%s", is_plug() ? tr("Afgelopen 12 uur", "Past 12 hours")
                                                     : tr("Afgelopen uur (5-min)", "Past hour (5-min)"));
            } else {
                snprintf(buf, sizeof(buf), "%d %s %02d:%02d - %02d:%02d",
                         tm_end.tm_mday, i18n_month_short(tm_end.tm_mon),
                         tm_start.tm_hour, tm_start.tm_min,
                         tm_end.tm_hour, tm_end.tm_min);
            }
            break;
        case PERIOD_HOURS:
            if (g_time_offset == 0) {
                snprintf(buf, sizeof(buf), "%s", tr("Afgelopen 24 uur", "Past 24 hours"));
            } else if (g_time_offset == -1) {
                snprintf(buf, sizeof(buf), "%s (%d %s)",
                         tr("Gisteren", "Yesterday"),
                         tm_start.tm_mday, i18n_month_short(tm_start.tm_mon));
            } else {
                snprintf(buf, sizeof(buf), "%d %s %04d",
                         tm_start.tm_mday, i18n_month_short(tm_start.tm_mon), tm_start.tm_year + 1900);
            }
            break;
        case PERIOD_DAYS:
            snprintf(buf, sizeof(buf), "%d %s - %d %s %04d",
                     tm_start.tm_mday, i18n_month_short(tm_start.tm_mon),
                     tm_end.tm_mday, i18n_month_short(tm_end.tm_mon), tm_end.tm_year + 1900);
            break;
        case PERIOD_WEEKS:
            snprintf(buf, sizeof(buf), "%s (%d %s - %d %s %04d)",
                     tr("12 weken", "12 weeks"),
                     tm_start.tm_mday, i18n_month_short(tm_start.tm_mon),
                     tm_end.tm_mday, i18n_month_short(tm_end.tm_mon), tm_end.tm_year + 1900);
            break;
        case PERIOD_MONTHS:
            snprintf(buf, sizeof(buf), "%s %04d - %s %04d",
                     i18n_month_short(tm_start.tm_mon), tm_start.tm_year + 1900,
                     i18n_month_short(tm_end.tm_mon), tm_end.tm_year + 1900);
            break;
        case PERIOD_YEARS:
            snprintf(buf, sizeof(buf), "%s", tr("Jaaroverzicht", "Yearly overview"));
            break;
        case PERIOD_THISYEAR:
            /* the colour key: the year in the metric colour, the year before grey */
            if (g_yr_any_prev)
                snprintf(buf, sizeof(buf), tr("#%06x %d#  t.o.v.  #%06x %d#%s", "#%06x %d#  vs  #%06x %d#%s"),
                         key_col_cur(), g_yr_year,
                         key_col_prev(), g_yr_year - 1,
                         g_yr_cm >= 0 ? tr("   (transparant = verwachting)", "   (transparent = forecast)") : "");
            else
                snprintf(buf, sizeof(buf), "%d", g_yr_year);
            break;
    }
    lv_label_set_recolor(lbl_nav_range, selected_period == PERIOD_THISYEAR);
    lv_label_set_text(lbl_nav_range, buf);
}

static void on_nav_prev(lv_event_t * e) {
    (void)e;
    g_time_offset--;
    reload_and_render();
}

static void on_nav_next(lv_event_t * e) {
    (void)e;
    if (g_time_offset < 0) {
        g_time_offset++;
        reload_and_render();
    }
}

/* hcb_rrd keeps water_quantity in ONE archive, "10yrhours" (checked on two
 * Toons): there is no "5yrhours" and no "10yrdays" for it, unlike
 * electricity and gas. Asking for those gave "unknown rra", so every water
 * chart except "Nu" showed "geen data". */
static int metric_is_water(void) { return selected_metric == 3; }
static const char * cum_rra_hours(void) { return metric_is_water() ? "10yrhours" : "5yrhours"; }

/* 00:00 UTC of a civil date as epoch seconds (Howard Hinnant's
 * days-from-civil; no timegm(): it is not in the Toon ABI baseline).
 * yy is the two-digit year of hcb_rrd's labels (20yy). */
static long utc_midnight_epoch(int mday, int mon, int yy) {
    int y = 2000 + yy - (mon <= 2);
    int era = (y >= 0 ? y : y - 399) / 400;
    int yoe = y - era * 400;
    int doy = (153 * (mon + (mon > 2 ? -3 : 9)) + 2) / 5 + mday - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return ((long)era * 146097 + doe - 719468) * 86400L;
}
/* hcb_rrd stamps a daily sample at 00:00 UTC, shown in local time: "01:00"
 * in winter (CET), "02:00" in summer (CEST). Local hour of 00:00 UTC on the
 * given local date. */
static int utc_midnight_local_hour(int mday, int mon, int yy) {
    time_t t = (time_t)utc_midnight_epoch(mday, mon, yy);
    struct tm lt;
    localtime_r(&t, &lt);
    return lt.tm_hour;
}

/* Daily samples for a logger that only has an hourly archive: the hourly
 * sample at 00:00 UTC of each day, which is exactly what the "10yrdays"
 * archive of the other meters holds (verified against elec/gas on a Toon).
 * Fetched in 20-day chunks (480 hourly samples, under STATS_MAX_SAMPLES). */
static int fetch_daily_from_hourly(const char * logger, const char * rra,
                                   long from, long to, stats_series_t * out) {
    static stats_series_t chunk;
    out->n = 0;
    out->min = +1e30; out->max = -1e30;
    int any_ok = 0;
    double last_val = NAN;             /* newest real hourly sample */
    for (long cf = from; cf < to && out->n < STATS_MAX_SAMPLES; cf += 20 * 86400L) {
        long ct = cf + 20 * 86400L;
        if (ct > to) ct = to;
        if (stats_fetch_range(logger, rra, cf, ct, 500, &chunk) != 0) continue;
        any_ok = 1;
        for (int i = 0; i < chunk.n; i++)
            if (!isnan(chunk.samples[i])) last_val = chunk.samples[i];
        for (int i = 0; i < chunk.n && out->n < STATS_MAX_SAMPLES; i++) {
            const char * lab = chunk.labels[i];             /* "DD-MM HH:MM" */
            if (strlen(lab) < 11 || lab[9] != '0' || lab[10] != '0') continue;   /* on the hour */
            int hh = atoi(lab + 6);
            if (hh != utc_midnight_local_hour(atoi(lab), atoi(lab + 3), atoi(chunk.year2[i]))) continue;
            /* a daily value is stamped at the END of its day (00:00 UTC); hcb_rrd
             * only returns days that start at or after `from`. Match that, or one
             * extra day makes 32 values and two bars merge in the Dagen view. */
            if (utc_midnight_epoch(atoi(lab), atoi(lab + 3), atoi(chunk.year2[i])) - 86400L < from) continue;
            /* chunk edges overlap by one sample: skip a repeated day */
            if (out->n > 0 && strcmp(out->labels[out->n - 1], lab) == 0 &&
                strcmp(out->year2[out->n - 1], chunk.year2[i]) == 0) continue;
            out->samples[out->n] = chunk.samples[i];
            memcpy(out->labels[out->n], chunk.labels[i], sizeof out->labels[0]);
            memcpy(out->year2[out->n],  chunk.year2[i],  sizeof out->year2[0]);
            if (!isnan(chunk.samples[i])) {
                if (chunk.samples[i] < out->min) out->min = chunk.samples[i];
                if (chunk.samples[i] > out->max) out->max = chunk.samples[i];
            }
            out->n++;
        }
    }
    /* The running day: the daily archives stamp it at the next 00:00 UTC
     * with the meter's current value. Mimic that with the newest hourly
     * sample, so today's bar is there too. */
    long now = (long)time(NULL);
    if (to >= now - 3600 && !isnan(last_val) && out->n < STATS_MAX_SAMPLES) {
        time_t tm1 = (time_t)((now / 86400 + 1) * 86400);   /* the next 00:00 UTC */
        struct tm lt;
        localtime_r(&tm1, &lt);
        char lab[sizeof out->labels[0]], yy[sizeof out->year2[0]];
        snprintf(lab, sizeof lab, "%02u-%02u %02u:00", (unsigned)lt.tm_mday % 100u, (unsigned)(lt.tm_mon + 1) % 100u, (unsigned)lt.tm_hour % 100u);
        snprintf(yy, sizeof yy, "%02u", (unsigned)lt.tm_year % 100u);
        if (out->n == 0 || strcmp(out->labels[out->n - 1], lab) != 0) {
            out->samples[out->n] = last_val;
            memcpy(out->labels[out->n], lab, sizeof lab);
            memcpy(out->year2[out->n], yy, sizeof yy);
            if (last_val < out->min) out->min = last_val;
            if (last_val > out->max) out->max = last_val;
            out->n++;
        }
    }
    if (out->min > out->max) { out->min = 0; out->max = 0; }
    return any_ok ? 0 : -1;
}

/* Jaren view: the meter reading at the start of each calendar year, and the
 * newest one; diffed, every year gets exactly its own usage. (Daily archives:
 * the summed daily usage in its place, see below; water: the readings.)
 *
 * It used to ask hcb_rrd for the whole archive as 120 samples. hcb_rrd makes
 * those 30-day bins counted back from today, so a "year" was 12 or 13 bins
 * from somewhere in January: 2024 ran to 26-01-2025 (390 days, +17% gas on a
 * real Toon), most other years were 360 days short, and the bars shifted a
 * little every day (user report).
 *
 * A year starts at 00:00 UTC of 1 January: the daily archive's own day
 * boundary, the same one the Maanden view counts months by. Every slot is
 * there (NaN when the meter has no reading for it), so two loggers that are
 * summed (the two tariffs) line up index by index: YEAR_SLOTS boundaries plus
 * the newest reading. */
#define YEAR_SLOTS 11
static int fetch_year_bounds(const char * logger, const char * rra, stats_series_t * out) {
    const long DAY = 86400;
    long now = (long)time(NULL);
    struct tm lt;
    time_t tn = (time_t)now;
    localtime_r(&tn, &lt);
    int ycur = lt.tm_year + 1900;
    int y0 = ycur - (YEAR_SLOTS - 1);
    long b[YEAR_SLOTS];
    double v[YEAR_SLOTS + 1];
    for (int k = 0; k < YEAR_SLOTS; k++) { b[k] = utc_midnight_epoch(1, 1, (y0 + k) - 2000); v[k] = NAN; }
    v[YEAR_SLOTS] = NAN;
    long newest_ts = 0;
    int hourly = strstr(rra, "hours") != NULL;
    int got_any = 0;

    if (!hourly) {
        /* The daily archive: one read of every day (no thinning: samples is
         * more than the days asked), from the day that ends at b[0]. */
        long from = b[0] - DAY, to = now + 2 * DAY;
        int max = (int)((to - from) / DAY) + 4;
        hist_pt_t * pts = malloc(sizeof(hist_pt_t) * (size_t)max);
        if (!pts) return -1;
        int n = hist_read(logger, rra, from, to, max, pts, 0);
        if (n < 0) { free(pts); return n == HIST_EUNREACH ? -1 : -2; }
        got_any = 1;
        /* Not the meter readings themselves but the sum of the daily usage
         * up to them: a new meter starts again near 0 (two meter swaps on a
         * real Toon), and a year with a swap would else be lost or wrong.
         * The day of a drop counts as nothing, as in the Maanden view, and so
         * does a day above that view's cap (4e6 Wh / litres: a glitch). */
        double acc = 0, prev = NAN;
        for (int i = 0; i < n; i++) {
            double x = pts[i].v;
            if (isnan(x) || x < -1e10 || x > 1e10) continue;
            if (!isnan(prev) && x >= prev && x - prev <= 4000000.0) acc += x - prev;
            prev = x;
            for (int k = 0; k < YEAR_SLOTS; k++) {
                long end = k + 1 < YEAR_SLOTS ? b[k + 1] : now + 2 * DAY;
                if (pts[i].ts >= b[k] && pts[i].ts < end && isnan(v[k])) v[k] = acc;   /* first reading of the year */
            }
            if (pts[i].ts > b[YEAR_SLOTS - 1] && pts[i].ts >= newest_ts) { newest_ts = pts[i].ts; v[YEAR_SLOTS] = acc; }
        }
        free(pts);
    } else {
        /* Water: only an hourly archive (ten years of hours is too much for one
         * read). A week from each 1 January, newest year first; stop at the
         * first year without any reading (the meter's history starts there). */
        hist_pt_t pts[200];
        int n = hist_read(logger, rra, now - 2 * DAY, now + 7200, 60, pts, 0);
        if (n < 0) return n == HIST_EUNREACH ? -1 : -2;
        got_any = 1;
        for (int i = 0; i < n; i++)
            if (!isnan(pts[i].v) && pts[i].ts > b[YEAR_SLOTS - 1]) { newest_ts = pts[i].ts; v[YEAR_SLOTS] = pts[i].v; }
        for (int k = YEAR_SLOTS - 1; k >= 0; k--) {
            n = hist_read(logger, rra, b[k] - 3600, b[k] + 7 * DAY, 200, pts, 0);
            if (n < 0) break;
            for (int i = 0; i < n && isnan(v[k]); i++)
                if (!isnan(pts[i].v) && pts[i].ts >= b[k]) v[k] = pts[i].v;
            if (isnan(v[k])) break;
        }
    }

    out->n = 0;
    out->min = +1e30; out->max = -1e30;
    for (int k = 0; k <= YEAR_SLOTS; k++) {
        int y = k < YEAR_SLOTS ? y0 + k : ycur;
        out->samples[k] = v[k];
        snprintf(out->labels[k], sizeof out->labels[0], "01-01 00:00");
        snprintf(out->year2[k], sizeof out->year2[0], "%02u", (unsigned)y % 100u);
        if (!isnan(v[k])) {
            if (v[k] < out->min) out->min = v[k];
            if (v[k] > out->max) out->max = v[k];
        }
        out->n++;
    }
    if (out->min > out->max) { out->min = 0; out->max = 0; }
    fprintf(stderr, "[stats] %s/%s: year starts %d..%d, newest %ld\n", logger, rra, y0, ycur, newest_ts);
    return got_any ? 0 : -1;
}

/* Per-period data fetching. Supports stepping backward/forward in time via g_time_offset. */
static int load_for_period(void) {
    const metric_t * m = &metrics[selected_metric];
    long now = (long)time(NULL);
    long from = 0, to = 0;

    const long HOUR = 3600;
    const long DAY = 86400;
    const long WEEK_SPAN = 12 * 7 * DAY;     /* 12 weeks = 84 days */
    const long DAYS_SPAN = 31 * DAY;         /* 31 days */

    switch (selected_period) {
        case PERIOD_NOW:
            to = now + (long)g_time_offset * HOUR;
            from = to - HOUR;
            break;
        case PERIOD_HOURS:
            to = now + (long)g_time_offset * DAY;
            from = to - DAY;
            break;
        case PERIOD_DAYS:
            to = now + (long)g_time_offset * DAYS_SPAN;
            from = to - DAYS_SPAN;
            break;
        case PERIOD_WEEKS:
            to = now + (long)g_time_offset * WEEK_SPAN;
            from = to - WEEK_SPAN;
            break;
        case PERIOD_MONTHS: {
            /* Exactly 12 calendar months: from 1st of (now - 11 months) to end of month / now */
            struct tm tm_now;
            time_t t_now = (time_t)now;
            localtime_r(&t_now, &tm_now);

            int target_year = tm_now.tm_year + g_time_offset;
            int target_mon  = tm_now.tm_mon;

            struct tm tm_to = {0};
            tm_to.tm_year = target_year;
            tm_to.tm_mon  = target_mon + 1;
            tm_to.tm_mday = 1;
            tm_to.tm_isdst = -1;
            to = (long)mktime(&tm_to);
            if (g_time_offset == 0 && to > now) to = now;

            struct tm tm_from = {0};
            tm_from.tm_year = target_year - 1;
            tm_from.tm_mon  = target_mon + 1;
            tm_from.tm_mday = 1;
            tm_from.tm_isdst = -1;
            from = (long)mktime(&tm_from);
            break;
        }
        case PERIOD_YEARS:
        case PERIOD_THISYEAR:   /* not used: render_year() loads its own data */
            to = now;
            from = 0;
            break;
    }

    g_current_start_t = from;
    g_current_end_t = to;
    g_solar_produ = 0;

    if (strcmp(m->label, "CV bar") == 0) {
        series2.n = 0;
        int samples;
        switch (selected_period) {
            case PERIOD_NOW:    samples = 12; break; /* 12 x 5-minute intervals */
            case PERIOD_HOURS:  samples = 24; break; /* 24 hourly intervals */
            case PERIOD_DAYS:   samples = 31; break; /* 31 daily intervals */
            case PERIOD_WEEKS:  samples = 28; break; /* 4 weeks within 30-day retention */
            case PERIOD_MONTHS: samples = 30; break; /* up to 30 days */
            case PERIOD_YEARS:  samples = 30; break;
            default:            samples = 24; break;
        }
        int rc = stats_fetch_range("thermstat_boilerChPressure", "30days", from, to, samples, &series);
        if (rc != 0 || series.n == 0) {
            /* Fallback if local/master hcb_rrd doesn't have thermstat_boilerChPressure */
            rc = airhist_pres_series_range(from, to, 365, &series);
        }
        if (series.n > 0) {
            for (int i = 0; i < series.n; i++) {
                if (!isnan(series.samples[i]) && series.samples[i] > 0.05) {
                    /* same rule as boxtalk.c pressure_bar(): only where the
                     * result is a real CH pressure; "6.00" is no 0.6 bar */
                    double v = series.samples[i];
                    if (v >= 100.0 && v <= 400.0)    series.samples[i] = v / 100.0; /* centibar -> bar */
                    else if (v >= 10.0 && v <= 40.0) series.samples[i] = v / 10.0;  /* decibar  -> bar */
                    else if (v < 0.2 || v > 4.0)     series.samples[i] = NAN;       /* no CH pressure */
                }
            }
        }
        return rc;
    }

    if (m->local_hist) {                /* freetoon's recorder hourly ring */
        series2.n = 0;
        return airhist_pres_series_range(from, to, 365, &series);
    }

    /* Z-Wave smart plug: hcb_rrd keeps its kWh counter in "1monthhour"
     * (hourly, one month) and "1yearday" (daily, one year). No 5-minute
     * archive, so "Nu" shows the last 12 hours. Diffed like the meters. */
    if (selected_metric == M_PLUG) {
        series2.n = 0;
        if (!is_plug()) { series.n = 0; return -1; }
        const char * lg = g_plugs[g_plug_sel].logger_q;
        switch (selected_period) {
            case PERIOD_NOW: {          /* 12-hour window, arrows step 12 h */
                long pto = now + (long)g_time_offset * 12 * HOUR;
                g_current_start_t = pto - 12 * HOUR;
                g_current_end_t = pto;
                return stats_fetch_range(lg, "1monthhour", pto - 13 * HOUR, pto, 14, &series);
            }
            case PERIOD_HOURS:
                return stats_fetch_range(lg, "1monthhour", from - HOUR, to, 26, &series);
            case PERIOD_DAYS:
                /* A HomeWizard socket's logger has no device, so hcb_rrd keeps
                 * no running day in 1yearday (only closed bins can be written).
                 * Take the days from the hourly archive (31 days), which also
                 * gives today up to the last full hour — as for water. */
                if (g_plugs[g_plug_sel].hw_slot != -1)
                    return fetch_daily_from_hourly(lg, "1monthhour", from - DAY, to, &series);
                return stats_fetch_range(lg, "1yearday", from - DAY, to, 34, &series);
            case PERIOD_WEEKS:
                return stats_fetch_range(lg, "1yearday", from - DAY, to, 88, &series);
            case PERIOD_MONTHS:
                return stats_fetch_range(lg, "1yearday", from - DAY, to, 370, &series);
            case PERIOD_YEARS:
        case PERIOD_THISYEAR:   /* not used: render_year() loads its own data */
                return stats_fetch_range(lg, "1yearday", 0, 0, 370, &series);
        }
        return -1;
    }

    int is_solar = (selected_metric == 1);

    switch (selected_period) {
        case PERIOD_NOW: {
            /* Live 5-minute flow: 12 samples over 1 hour */
            int rc = stats_fetch_range(m->flow_logger, "5min", from, to, 12, &series);
            if ((rc != 0 || series.n == 0) && is_solar) {
                rc = stats_fetch_range("elec_produ_flow", "5min", from, to, 12, &series);
            }
            int valid_cnt = 0;
            for (int i = 0; i < series.n; i++) {
                if (!isnan(series.samples[i])) valid_cnt++;
            }
            if (valid_cnt == 0 && selected_metric == 2) {
                /* Gas fallback: gas_flow is often empty/NaN on stock Toon (DSMR meters).
                 * Fetch the last 13-14 hours from gas_quantity 5yrhours to show recent hourly bars. */
                rc = stats_fetch_range("gas_quantity", "5yrhours", to - 13 * HOUR, to, 14, &series);
                g_gas_now_hourly_fallback = 1;
            } else {
                g_gas_now_hourly_fallback = 0;
            }
            return rc;
        }

        case PERIOD_HOURS:
            /* Cumulative meter, hourly samples — diff'd to per-hour usage.
             * 24 hours -> 26 samples with from - 3600 so hour 0 has prev sample. */
            if (m->cum_logger_extra) {
                stats_fetch_range(m->cum_logger_extra, "5yrhours", from - 3600, to, 26, &series2);
            } else {
                series2.n = 0;
            }
            {
                int rc = stats_fetch_range(m->cum_logger, cum_rra_hours(), from - 3600, to, 26, &series);
                if ((rc != 0 || series.n == 0) && is_solar) {
                    series2.n = 0;
                    rc = solar_produ("5yrhours", from - 3600, to, 26);
                }
                return rc;
            }

        case PERIOD_DAYS:
            /* 31 days of daily cumulative meter samples -> diff'd to 31 daily bars */
            if (m->cum_logger_extra) {
                stats_fetch_range(m->cum_logger_extra, "10yrdays", from - DAY, to, 34, &series2);
            } else {
                series2.n = 0;
            }
            {
                int rc = metric_is_water()
                       ? fetch_daily_from_hourly(m->cum_logger, "10yrhours", from - DAY, to, &series)
                       : stats_fetch_range(m->cum_logger, "10yrdays", from - DAY, to, 34, &series);
                if ((rc != 0 || series.n == 0) && is_solar) {
                    series2.n = 0;
                    rc = solar_produ("10yrdays", from - DAY, to, 34);
                }
                return rc;
            }

        case PERIOD_WEEKS:
            /* 12 weeks = 84 days of daily cumulative meter samples -> diff'd to 84 daily deltas,
             * bucketed into 12 weekly bars */
            if (m->cum_logger_extra) {
                stats_fetch_range(m->cum_logger_extra, "10yrdays", from - DAY, to, 88, &series2);
            } else {
                series2.n = 0;
            }
            {
                int rc = metric_is_water()
                       ? fetch_daily_from_hourly(m->cum_logger, "10yrhours", from - DAY, to, &series)
                       : stats_fetch_range(m->cum_logger, "10yrdays", from - DAY, to, 88, &series);
                if ((rc != 0 || series.n == 0) && is_solar) {
                    series2.n = 0;
                    rc = solar_produ("10yrdays", from - DAY, to, 88);
                }
                return rc;
            }

        case PERIOD_MONTHS:
            /* 12 months = 365 days of daily cumulative meter samples -> diff'd to daily deltas,
             * bucketed by calendar month */
            if (m->cum_logger_extra) {
                stats_fetch_range(m->cum_logger_extra, "10yrdays", from - DAY, to, 370, &series2);
            } else {
                series2.n = 0;
            }
            {
                int rc = metric_is_water()
                       ? fetch_daily_from_hourly(m->cum_logger, "10yrhours", from - DAY, to, &series)
                       : stats_fetch_range(m->cum_logger, "10yrdays", from - DAY, to, 370, &series);
                if ((rc != 0 || series.n == 0) && is_solar) {
                    series2.n = 0;
                    rc = solar_produ("10yrdays", from - DAY, to, 370);
                }
                return rc;
            }

        case PERIOD_YEARS:
        case PERIOD_THISYEAR:   /* not used: render_year() loads its own data */
            /* The meter reading at each 1 January (fetch_year_bounds) -> one bar per year */
            if (m->cum_logger_extra) {
                if (fetch_year_bounds(m->cum_logger_extra, "10yrdays", &series2) != 0) series2.n = 0;
            } else {
                series2.n = 0;
            }
            {
                int rc = fetch_year_bounds(m->cum_logger, metric_is_water() ? "10yrhours" : "10yrdays", &series);
                if ((rc != 0 || series.n == 0) && is_solar) {
                    g_solar_produ = 1;     /* as solar_produ(): the P1 return counters, two tariffs */
                    if (fetch_year_bounds("elec_quantity_lt_produ", "10yrdays", &series2) != 0) series2.n = 0;
                    rc = fetch_year_bounds("elec_quantity_nt_produ", "10yrdays", &series);
                }
                return rc;
            }
    }
    return -1;
}

static void style_metric_tab(int i, int sel) {
    if (i < 0 || i >= N_METRIC || !tab_metric_btns[i]) return;
    lv_obj_set_style_bg_color(tab_metric_btns[i],
        lv_color_hex(sel ? metrics[i].color : THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(tab_metric_btns[i],
        lv_color_hex(sel ? (settings.home_light_mode ? 0x1d4ed8 : 0xffffff) : THEME_BORDER), 0);
    lv_obj_set_style_border_width(tab_metric_btns[i], sel ? 2 : 1, 0);
    lv_obj_t * lbl = lv_obj_get_child(tab_metric_btns[i], 0);
    if (lbl) lv_obj_set_style_text_color(lbl, lv_color_hex(sel ? 0xffffff : THEME_TEXT_HI), 0);
}
static void style_period_tab(int i, int sel) {
    if (i < 0 || i >= N_PERIOD || !tab_period_btns[i]) return;
    lv_obj_set_style_bg_color(tab_period_btns[i],
        lv_color_hex(sel ? (settings.home_light_mode ? 0x2563eb : 0x3388aa) : THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(tab_period_btns[i],
        lv_color_hex(sel ? (settings.home_light_mode ? 0x1d4ed8 : 0xffffff) : THEME_BORDER), 0);
    lv_obj_set_style_border_width(tab_period_btns[i], sel ? 2 : 1, 0);
    lv_obj_t * lbl = lv_obj_get_child(tab_period_btns[i], 0);
    if (lbl) lv_obj_set_style_text_color(lbl, lv_color_hex(sel ? 0xffffff : THEME_TEXT_HI), 0);
    /* "Dit jaar" needs a year of meter history: not for CV bar / plugs */
    int can = i != PERIOD_THISYEAR || metric_has_year();
    if (dd_mode()) can = i == PERIOD_THISYEAR || i == PERIOD_YEARS;     /* a day or a week says too little */
    if (sl_mode()) can = i == PERIOD_THISYEAR || i == PERIOD_DAYS;
    lv_obj_set_style_opa(tab_period_btns[i], can ? LV_OPA_COVER : LV_OPA_40, 0);
}

/* Diff a cumulative series in place to per-sample usage deltas (Wh / litres).
 * Diffs against the previous *real* (non-NaN) sample, skipping NaN gaps —
 * crucial when a wide window returns the real readings scattered among NaN
 * slots (otherwise every reading sits next to a NaN and all deltas vanish).
 * Drops the cross-tariff artefact jumps above `cap`. */
/*
 * The usage d = v[i] - v[prev] covers the interval between the two readings,
 * so it is labelled with the timestamp of the PREVIOUS reading (the start of
 * the interval). hcb_rrd stamps a consolidated bucket with its END: at 20:30
 * on 10-11 the daily archive already returns "11-11 01:00" holding today's
 * running total. Labelling the delta with v[i]'s own timestamp put today's
 * usage under tomorrow (user report), the last day of a month in the next
 * month, and hour 20-21 under "21:00". The year bucket moves with it. */
static void diff_in_place(stats_series_t * s, int n, double cap);
/* The second tariff (series2: low tariff, or the second export / solar
 * counter) diffed and added to series' first n usage values, matched by
 * interval label (and year), not by position: the two series need not be
 * equally long. FreeToon's own store has a bin only once a value came in, and
 * a meter adapter reports the counter that does not run (low tariff in the
 * day) only now and then, so its newest bin can be missing. Before, the
 * whole second tariff was then left out ("series2.n >= n"), and the hours at
 * night showed nothing (.18 on ReToon, 2026-12-17). Call after series was
 * diffed. */
static void add_second_tariff(int n, double cap) {
    int n2 = series2.n > STATS_MAX_SAMPLES ? STATS_MAX_SAMPLES : series2.n;
    if (n2 <= 0) return;
    diff_in_place(&series2, n2, cap);
    int j = 0;
    for (int i = 0; i < n; i++) {
        int k = -1;
        for (int t = 0; t < n2; t++) {                 /* usually at j: start there */
            int c = (j + t) % n2;
            if (!strcmp(series2.labels[c], series.labels[i]) && !strcmp(series2.year2[c], series.year2[i])) {
                k = c;
                break;
            }
        }
        if (k < 0) continue;
        j = k + 1 < n2 ? k + 1 : 0;
        double v2 = series2.samples[k];
        if (isnan(v2)) continue;
        if (isnan(series.samples[i])) series.samples[i] = v2;
        else                          series.samples[i] += v2;
    }
}

static void diff_in_place(stats_series_t * s, int n, double cap) {
    double prev = NAN;   /* previous real cumulative reading */
    char prev_lab[sizeof s->labels[0]] = "";
    char prev_yy[sizeof s->year2[0]] = "";
    for (int i = 0; i < n; i++) {
        double v = s->samples[i];
        if (isnan(v)) continue;            /* leave NaN slots, keep prev */
        char cur_lab[sizeof s->labels[0]], cur_yy[sizeof s->year2[0]];
        memcpy(cur_lab, s->labels[i], sizeof cur_lab);
        memcpy(cur_yy, s->year2[i], sizeof cur_yy);
        if (!isnan(prev)) {
            double d = (v >= prev) ? (v - prev) : NAN;
            if (!isnan(d) && d > cap) d = NAN;
            s->samples[i] = d;
            memcpy(s->labels[i], prev_lab, sizeof prev_lab);   /* interval start */
            memcpy(s->year2[i], prev_yy, sizeof prev_yy);
        } else {
            s->samples[i] = NAN;           /* first reading: no interval yet */
        }
        prev = v;
        memcpy(prev_lab, cur_lab, sizeof prev_lab);
        memcpy(prev_yy, cur_yy, sizeof prev_yy);
    }
}

/* Screen y of a value (scaled units) in the chart, as lv_chart computes it
 * for its bars (draw_series_bar). */
static lv_coord_t chart_value_y(lv_coord_t v) {
    lv_coord_t h = (lv_coord_t)(((int32_t)lv_obj_get_content_height(chart) * lv_chart_get_zoom_y(chart)) >> 8);
    lv_coord_t y_ofs = lv_obj_get_style_pad_top(chart, LV_PART_MAIN) - lv_obj_get_scroll_top(chart)
                     + lv_obj_get_style_border_width(chart, LV_PART_MAIN);
    int32_t span = (int32_t)g_y_max_s - g_y_min_s;
    if (span <= 0) span = 1;
    int32_t yt = ((int32_t)v - g_y_min_s) * h / span;
    return (lv_coord_t)(h - yt + chart->coords.y1 + y_ofs);
}

static void chart_draw_event_cb(lv_event_t * e) {
    lv_obj_draw_part_dsc_t * dsc = lv_event_get_draw_part_dsc(e);
    if (!dsc) return;
    /* "Dit jaar": months still to come are a transparent forecast bar; the
     * running month gets a light extension up to its expected total. */
    if (g_cs_cur && dsc->part == LV_PART_ITEMS && dsc->type == LV_CHART_DRAW_PART_BAR && dsc->draw_area) {
        int id = (int)dsc->id;
        int cur = dsc->sub_part_ptr == g_cs_cur;
        if (lv_event_get_code(e) == LV_EVENT_DRAW_PART_BEGIN) {
            lv_coord_t zy0 = chart_value_y(0);
            dsc->draw_area->y2 = zy0;
            if (dsc->draw_area->y1 > zy0) dsc->draw_area->y1 = zy0;
            /* lv_chart reuses one rect descriptor for all bars: set it every time */
            if (dsc->rect_dsc)
                dsc->rect_dsc->bg_opa = dsc->value <= 0 ? LV_OPA_TRANSP   /* 0: no bar */
                                      : (cur && g_yr_cm >= 0 && id > g_yr_cm) ? LV_OPA_40 : LV_OPA_COVER;
        } else if (cur && g_yr_cm >= 0 && id == g_yr_cm && id < 12 && g_yr_fc[id] > g_yr_cur[id]) {
            lv_area_t a = *dsc->draw_area;
            a.y2 = a.y1 - 1;
            a.y1 = chart_value_y((lv_coord_t)(g_yr_fc[id] * g_y_scale + 0.5));
            if (a.y2 > a.y1) {
                lv_draw_rect_dsc_t rd;
                lv_draw_rect_dsc_init(&rd);
                rd.bg_color = lv_color_hex(metrics[selected_metric].color);
                rd.bg_opa = LV_OPA_40;
                rd.radius = 3;
                lv_draw_rect(dsc->draw_ctx, &rd, &a);
            }
        }
        return;
    }
    /* lv_chart draws bars up from the chart's bottom edge, which is not the
     * zero line (axis padding, and with teruglevering the range goes below
     * 0): start every bar at the zero line, and draw the export of the same
     * bar below it. */
    if (dsc->part == LV_PART_ITEMS && dsc->type == LV_CHART_DRAW_PART_BAR && dsc->draw_area) {
        lv_coord_t zy = chart_value_y(0);
        if (lv_event_get_code(e) == LV_EVENT_DRAW_PART_BEGIN) {
            dsc->draw_area->y2 = zy;
            if (dsc->draw_area->y1 > zy) dsc->draw_area->y1 = zy;
            /* a 0 value is an empty slot, not a hairline bar (lv_chart
             * reuses one rect descriptor for all bars: set it every time) */
            if (dsc->rect_dsc)
                dsc->rect_dsc->bg_opa = dsc->value <= 0 ? LV_OPA_TRANSP
                                      : (int)dsc->id == g_dd_running ? LV_OPA_40 : LV_OPA_COVER;
        } else if (g_exp_have && dsc->id < (uint32_t)g_bar_count && g_exp_val[dsc->id] > 0) {
            lv_coord_t ev = (lv_coord_t)(g_exp_val[dsc->id] * g_y_scale + 0.5);
            lv_area_t a = *dsc->draw_area;
            a.y1 = zy + 1;
            a.y2 = chart_value_y((lv_coord_t)-ev);
            if (a.y2 > a.y1) {
                lv_draw_rect_dsc_t rd;
                lv_draw_rect_dsc_init(&rd);
                rd.bg_color = lv_color_hex(EXPORT_COLOR);
                rd.bg_opa = LV_OPA_COVER;
                rd.radius = 3;
                lv_draw_rect(dsc->draw_ctx, &rd, &a);
            }
        }
        return;
    }
    if (lv_event_get_code(e) != LV_EVENT_DRAW_PART_BEGIN) return;
    /* The bottom of the graph is the 0 line: the box edge (with its rounded
     * corners) is that line, so do not draw a grid line over it. */
    if (dsc->type == LV_CHART_DRAW_PART_DIV_LINE_HOR && g_y_min_s == 0 && dsc->line_dsc && dsc->id == 4) {
        dsc->line_dsc->opa = LV_OPA_TRANSP;
        return;
    }
    if (dsc->part == LV_PART_TICKS && dsc->type == LV_CHART_DRAW_PART_TICK_LABEL && dsc->id == LV_CHART_AXIS_PRIMARY_Y) {
        if (dsc->text) {
            int show_euro = settings.stats_show_euro && metric_has_euro() && !dd_mode() && !sl_mode();
            if (show_euro) {
                if (dsc->value == 0) {
                    lv_snprintf(dsc->text, dsc->text_length, "€0");
                } else if (g_y_scale == 100) {
                    float v = (float)dsc->value / 100.0f;
                    if ((dsc->value % 100) == 0)
                        lv_snprintf(dsc->text, dsc->text_length, "€%d", (int)v);
                    else if ((dsc->value % 10) == 0)
                        lv_snprintf(dsc->text, dsc->text_length, "€%.1f", v);
                    else
                        lv_snprintf(dsc->text, dsc->text_length, "€%.2f", v);
                } else if (g_y_scale == 10) {
                    float v = (float)dsc->value / 10.0f;
                    if ((dsc->value % 10) == 0)
                        lv_snprintf(dsc->text, dsc->text_length, "€%d", (int)v);
                    else
                        lv_snprintf(dsc->text, dsc->text_length, "€%.1f", v);
                } else {
                    lv_snprintf(dsc->text, dsc->text_length, "€%d", dsc->value);
                }
            } else {
                if (dsc->value == 0) {
                    lv_snprintf(dsc->text, dsc->text_length, "0");
                } else if (g_y_scale == 1000) {      /* Per graaddag, a house with little gas */
                    lv_snprintf(dsc->text, dsc->text_length, "%.2f", (float)dsc->value / 1000.0f);
                } else if (g_y_scale == 100) {
                    float v = (float)dsc->value / 100.0f;
                    if ((dsc->value % 100) == 0)
                        lv_snprintf(dsc->text, dsc->text_length, "%d", (int)v);
                    else if ((dsc->value % 10) == 0)
                        lv_snprintf(dsc->text, dsc->text_length, "%.1f", v);
                    else
                        lv_snprintf(dsc->text, dsc->text_length, "%.2f", v);
                } else if (g_y_scale == 10) {
                    float v = (float)dsc->value / 10.0f;
                    if ((dsc->value % 10) == 0)
                        lv_snprintf(dsc->text, dsc->text_length, "%d", (int)v);
                    else
                        lv_snprintf(dsc->text, dsc->text_length, "%.1f", v);
                } else {
                    lv_snprintf(dsc->text, dsc->text_length, "%d", dsc->value);
                }
            }
        }
    }
}

/* Calculate a clean, human-friendly Y-axis ceiling for 4 intervals (5 ticks) */
static double calculate_nice_top(double hi) {
    if (hi <= 0.001) return 4.0; /* sensible fallback */

    /* Headroom: target 105% of tallest bar so it doesn't touch the top ceiling */
    double target_top = hi * 1.05;
    double raw_step = target_top / 4.0;

    double exponent = floor(log10(raw_step));
    double mag = pow(10.0, exponent);
    double frac = raw_step / mag; /* 1.0 <= frac <= 10.0 */

    double nice_frac;
    if (frac <= 1.0)       nice_frac = 1.0;
    else if (frac <= 1.25) nice_frac = 1.25;
    else if (frac <= 1.5)  nice_frac = 1.5;
    else if (frac <= 2.0)  nice_frac = 2.0;
    else if (frac <= 2.5)  nice_frac = 2.5;
    else if (frac <= 3.0)  nice_frac = 3.0;
    else if (frac <= 4.0)  nice_frac = 4.0;
    else if (frac <= 5.0)  nice_frac = 5.0;
    else if (frac <= 6.0)  nice_frac = 6.0;
    else if (frac <= 7.5)  nice_frac = 7.5;
    else if (frac <= 8.0)  nice_frac = 8.0;
    else                   nice_frac = 10.0;

    double step = nice_frac * mag;
    return step * 4.0;
}

/* ---- dynamic contract (#44) ---------------------------------------------
 * With a dynamic contract for the metric's commodity (settings.dyn_elec /
 * dyn_gas) the Euro view prices every sample at its own hour's (or day's
 * usage-weighted) all-in price instead of one fixed rate. */
static int g_dyn_applied = 0;     /* samples already in EUR (x1000) */
static int g_dyn_pending = 0;     /* some prices still loading: fixed rate used */

static int metric_com(void) { return selected_metric == 2 ? EP_GAS : EP_ELEC; }
static float fixed_rate(void) {
    return selected_metric == 2 ? settings.rate_gas_m3 : settings.rate_elec_kwh;
}
/* EUR per kWh / m3 right now: the all-in hour price, or the fixed rate. */
static double rate_now(void) {
    if (ep_dynamic(metric_com())) {
        double mk;
        if (ep_market_at(metric_com(), (long)time(NULL), &mk)) return ep_allin(metric_com(), mk);
        g_dyn_pending = 1;
    }
    return fixed_rate();
}

/* epoch of a series label "DD-MM HH:MM" + 2-digit year (local time) */
static long sample_epoch(const char * lab, const char * yy) {
    if (!lab || strlen(lab) < 11 || !yy || !yy[0]) return 0;
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    tm.tm_mday = atoi(lab);
    tm.tm_mon  = atoi(lab + 3) - 1;
    tm.tm_hour = atoi(lab + 6);
    tm.tm_min  = atoi(lab + 9);
    tm.tm_year = 100 + atoi(yy);
    tm.tm_isdst = -1;
    return (long)mktime(&tm);
}

/* the price kind + hourly loggers for the usage weighting */
static int dyn_kind(const char ** l1, const char ** l2) {
    *l1 = NULL; *l2 = NULL;
    if (is_plug()) return EP_K_AVG_E;
    switch (selected_metric) {
        case 0: *l1 = "elec_quantity_nt"; *l2 = "elec_quantity_lt"; return EP_K_ELEC;
        case 1:
            if (g_solar_produ) { *l1 = "elec_quantity_nt_produ"; *l2 = "elec_quantity_lt_produ"; }
            else                 *l1 = "elec_solar_quantity";
            return EP_K_SOLAR;
        default: *l1 = "gas_quantity"; return EP_K_GAS;
    }
}

/* All-in price for usage in [t0, t1): the hour price for an hourly sample,
 * the mean of the days' usage-weighted prices for a longer one. */
static double dyn_factor(int kind, long t0, long t1) {
    int com = metric_com();
    double mk;
    if (t1 - t0 <= 2 * 3600) {
        if (ep_market_at(com, t0, &mk)) return ep_allin(com, mk);
        if (ep_day_market(kind, t0 / 86400, &mk)) return ep_allin(com, mk);
    } else {
        double s = 0; int n = 0;
        for (long d = t0 / 86400; d <= (t1 - 1) / 86400 && n < 400; d++)
            if (ep_day_market(kind, d, &mk)) { s += mk; n++; }
        if (n > 0) return ep_allin(com, s / n);
    }
    g_dyn_pending = 1;
    return fixed_rate();
}

/* Turn per-sample usage deltas (Wh / L) into EUR x 1000 in place. */
static void apply_dynamic_prices(int n) {
    const char * l1, * l2;
    int kind = dyn_kind(&l1, &l2);
    long * t = malloc(sizeof *t * (size_t)(n ? n : 1));
    if (!t) return;
    long tmin = 0, tmax = 0;
    for (int i = 0; i < n; i++) {
        t[i] = isnan(series.samples[i]) ? 0 : sample_epoch(series.labels[i], series.year2[i]);
        if (t[i] && (!tmin || t[i] < tmin)) tmin = t[i];
        if (t[i] > tmax) tmax = t[i];
    }
    if (tmin) ep_request_days(kind, l1, l2, tmin / 86400, tmax / 86400 + 1);
    for (int i = 0; i < n; i++) {
        if (!t[i]) continue;
        long t1 = 0;                          /* start of the next sample */
        for (int k = i + 1; k < n && !t1; k++) if (t[k] > t[i]) t1 = t[k];
        if (!t1) {                            /* last one: guess from the period */
            long step = (selected_period == PERIOD_HOURS || selected_period == PERIOD_NOW) ? 3600 : 86400;
            if (i > 0 && t[i - 1] && t[i] > t[i - 1]) step = t[i] - t[i - 1];
            t1 = t[i] + step;
            if (t1 > (long)time(NULL) && t[i] < (long)time(NULL)) t1 = (long)time(NULL) + 1;
        }
        series.samples[i] *= dyn_factor(kind, t[i], t1);
    }
    free(t);
    g_dyn_applied = 1;
}

/* Bars from per-sample values: years / months grouped by calendar,
 * shorter periods spread over `want` bars. Usage (is_cum) is summed, levels
 * are averaged. Returns the number of bars. */
static int bucket_series(const stats_series_t * sr, int n, int is_cum, double * val, char (*olab)[8], int maxb) {
    int cnt = 0;
    if (selected_period == PERIOD_YEARS) {
        /* Group the samples by calendar year -> exactly 1 bar per year (the
         * diffed year bounds of fetch_year_bounds: one sample per year) */
        char cur_yy[3] = "";
        int bar_cnt[64] = {0};
        for (int i = 0; i < n && cnt < maxb; i++) {
            if (isnan(sr->samples[i])) continue;
            const char * yy = sr->year2[i];
            if (!yy[0]) continue;
            if (strncmp(yy, cur_yy, 2) != 0) {
                cur_yy[0] = yy[0]; cur_yy[1] = yy[1]; cur_yy[2] = 0;
                val[cnt] = 0;
                bar_cnt[cnt] = 0;
                snprintf(olab[cnt], 8, "20%s", yy);
                cnt++;
            }
            val[cnt - 1] += sr->samples[i];
            bar_cnt[cnt - 1]++;
        }
        if (!is_cum) {
            for (int k = 0; k < cnt; k++) {
                if (bar_cnt[k] > 0) val[k] /= bar_cnt[k];
            }
        }
    } else if (selected_period == PERIOD_MONTHS) {
        /* Group consecutive daily samples by calendar month+year */
        int cur_mm = -1; char cur_yy[3] = "";
        int bar_cnt[64] = {0};
        for (int i = 0; i < n && cnt < maxb; i++) {
            if (isnan(sr->samples[i])) continue;
            const char * lab = sr->labels[i];
            int mm = (lab[3]-'0')*10 + (lab[4]-'0');
            const char * yy = sr->year2[i];
            if (mm != cur_mm || strncmp(yy, cur_yy, 2) != 0) {
                cur_mm = mm;
                cur_yy[0] = yy[0]; cur_yy[1] = yy[1]; cur_yy[2] = 0;
                val[cnt] = 0;
                bar_cnt[cnt] = 0;
                if (mm >= 1 && mm <= 12)
                    snprintf(olab[cnt], 8, "%s", i18n_month_short(mm - 1));
                else
                    snprintf(olab[cnt], 8, "?");
                cnt++;
            }
            val[cnt-1] += sr->samples[i];
            bar_cnt[cnt-1]++;
        }
        if (!is_cum) {
            for (int k = 0; k < cnt; k++) {
                if (bar_cnt[k] > 0) val[k] /= bar_cnt[k];
            }
        }
    } else {
        int want;
        switch (selected_period) {
            case PERIOD_NOW:   want = 12; break;
            case PERIOD_HOURS: want = 24; break;
            case PERIOD_DAYS:  want = 31; break;
            case PERIOD_WEEKS: want = 12; break;
            default:           want = 12; break;
        }

        static double comp[STATS_MAX_SAMPLES];
        static int    compi[STATS_MAX_SAMPLES];
        int cn = 0;
        for (int i = 0; i < n; i++)
            if (!isnan(sr->samples[i])) { comp[cn] = sr->samples[i]; compi[cn] = i; cn++; }
        int bars = (want < cn) ? want : cn;
        if (bars > maxb) bars = maxb;
        for (int b = 0; b < bars; b++) {
            int s = b * cn / bars, e = (b + 1) * cn / bars;
            if (e <= s) e = s + 1;
            if (e > cn) e = cn;
            double acc = 0; int kn = 0;
            for (int k = s; k < e; k++) { acc += comp[k]; kn++; }
            val[b] = is_cum ? acc : (kn ? acc / kn : 0);
            const char * lab = sr->labels[compi[s]];
            if (selected_period == PERIOD_NOW || selected_period == PERIOD_HOURS)
                snprintf(olab[b], 8, "%.5s", lab + 6); /* HH:MM */
            else
                snprintf(olab[b], 8, "%.5s", lab);     /* DD-MM */
            cnt++;
        }
    }
    return cnt;
}

static void update_legend(void);

static void render_chart(void) {
    const metric_t * m = &metrics[selected_metric];
    int n = series.n > STATS_MAX_SAMPLES ? STATS_MAX_SAMPLES : series.n;
    if (n < 0) n = 0;

    int is_cum = ((selected_period != PERIOD_NOW) || is_plug())   /* plugs: "Nu" = hourly kWh */
              && (strcmp(m->label, "CV bar") != 0) && !m->local_hist;

    /* Cumulative meters → per-sample usage deltas. The elec / solar NT/LT split is
     * diffed separately then summed. */
    if (is_cum) {
        double cap;
        switch (selected_period) {
            case PERIOD_HOURS:  cap = 30000.0; break;
            case PERIOD_DAYS:   cap = 200000.0; break;
            case PERIOD_WEEKS:  cap = 1000000.0; break;
            case PERIOD_MONTHS: cap = 4000000.0; break;
            case PERIOD_YEARS:  cap = 50000000.0; break;
            default:            cap = 200000.0; break;
        }
        diff_in_place(&series, n, cap);
        if (m->cum_logger_extra || g_solar_produ) add_second_tariff(n, cap);
    }

    g_dyn_applied = 0;
    g_dyn_pending = 0;
    if (is_cum && settings.stats_show_euro && metric_has_euro() && ep_dynamic(metric_com()))
        apply_dynamic_prices(n);

    g_bar_count = 0;

    if (selected_period == PERIOD_NOW && selected_metric == 2 && g_gas_now_hourly_fallback) {
        /* Group hourly cumulative gas readings into usage deltas (m3/h) */
        for (int i = 1; i < n && g_bar_count < 12; i++) {
            double prev = series.samples[i - 1];
            double cur_s = series.samples[i];
            if (!isnan(prev) && !isnan(cur_s) && cur_s >= prev) {
                double diff_m3 = (cur_s - prev) / 1000.0; /* Liters to m3 */
                if (diff_m3 < 50.0) {
                    g_bar_val[g_bar_count] = diff_m3;
                    /* interval start (see diff_in_place) */
                    const char * lab = series.labels[i - 1];
                    snprintf(g_bar_label[g_bar_count], sizeof g_bar_label[0], "%.5s", lab + 6);
                    g_bar_count++;
                }
            }
        }
    } else {
        g_bar_count = bucket_series(&series, n, is_cum, g_bar_val, g_bar_label, 64);
    }

    /* Cumulative bars are summed deltas in Wh/L — convert to kWh/m3 */
    if (is_cum)
        for (int i = 0; i < g_bar_count; i++) g_bar_val[i] /= 1000.0;

    /* Teruglevering: the same steps on the export series, matched to the
     * import bars by label. */
    g_exp_have = 0;
    if (g_exp_loaded && selected_metric == 0 && !is_plug() && !settings.stats_show_euro) {
        int n3 = series3.n > STATS_MAX_SAMPLES ? STATS_MAX_SAMPLES : series3.n;
        if (is_cum) {
            double cap;
            switch (selected_period) {
                case PERIOD_HOURS:  cap = 30000.0; break;
                case PERIOD_DAYS:   cap = 200000.0; break;
                case PERIOD_WEEKS:  cap = 1000000.0; break;
                case PERIOD_MONTHS: cap = 4000000.0; break;
                case PERIOD_YEARS:  cap = 50000000.0; break;
                default:            cap = 200000.0; break;
            }
            diff_in_place(&series3, n3, cap);
            if (series4.n >= n3) {
                diff_in_place(&series4, n3, cap);
                for (int i = 0; i < n3; i++) {
                    if (isnan(series3.samples[i]) && !isnan(series4.samples[i]))
                        series3.samples[i] = series4.samples[i];
                    else if (!isnan(series3.samples[i]) && !isnan(series4.samples[i]))
                        series3.samples[i] += series4.samples[i];
                }
            }
        }
        static double ev[64];
        static char   el[64][8];
        int ec = bucket_series(&series3, n3, is_cum, ev, el, 64);
        /* both lists run oldest first; labels can repeat (a 12-month
         * view starts and ends in the same month), so match in order */
        int k0 = 0;
        for (int b = 0; b < g_bar_count; b++) {
            g_exp_val[b] = 0;
            for (int k = k0; k < ec; k++)
                if (!strcmp(el[k], g_bar_label[b])) {
                    double v = is_cum ? ev[k] / 1000.0 : ev[k];
                    if (v > 0) { g_exp_val[b] = v; g_exp_have = 1; }
                    k0 = k + 1;
                    break;
                }
        }
    }

    /* Gas flow in PERIOD_NOW: convert L/h to m3/h when from gas_flow */
    if (selected_period == PERIOD_NOW && selected_metric == 2 && !g_gas_now_hourly_fallback)
        for (int i = 0; i < g_bar_count; i++) g_bar_val[i] /= 1000.0;

    /* Extra safeguard: ensure CV bar values are in bar (e.g. 1.3 bar, not 13 or 130) */
    if (strcmp(m->label, "CV bar") == 0) {
        for (int i = 0; i < g_bar_count; i++) {
            if (g_bar_val[i] >= 100.0)     g_bar_val[i] /= 100.0;
            else if (g_bar_val[i] >= 10.0) g_bar_val[i] /= 10.0;
        }
    }

    /* If Euro mode is enabled, convert bar values for Electricity, Solar, Gas
     * and the plugs (electricity rate) */
    if (settings.stats_show_euro && metric_has_euro() && !g_dyn_applied) {
        double rate = rate_now();     /* fixed rate, or the current hour price (Nu view) */
        for (int i = 0; i < g_bar_count; i++) {
            if (selected_period == PERIOD_NOW && !is_plug()) {   /* plugs: kWh bars */
                if (selected_metric == 0 || selected_metric == 1) {
                    g_bar_val[i] = (g_bar_val[i] / 1000.0) * rate; /* W -> kW * rate = €/h */
                } else if (selected_metric == 2) {
                    g_bar_val[i] = g_bar_val[i] * rate;            /* m3/h * rate = €/h */
                }
            } else {
                g_bar_val[i] = g_bar_val[i] * rate;                /* kWh or m3 * rate = € */
            }
        }
    }

    /* A smart plug often uses only a few Wh per hour; in kWh the axis would
     * read 0.01 / 0.01 / 0. Show such small bars in Wh. */
    g_unit_wh = 0;
    if (is_plug() && is_cum && !settings.stats_show_euro) {
        double mx = 0;
        for (int i = 0; i < g_bar_count; i++) if (g_bar_val[i] > mx) mx = g_bar_val[i];
        if (mx < 0.1) {
            for (int i = 0; i < g_bar_count; i++) g_bar_val[i] *= 1000.0;
            g_unit_wh = 1;
        }
    }

#ifdef SIM
    /* Simulator only: SIM_STATS_FAKE=1 fills the bars with test values */
    if (getenv("SIM_STATS_FAKE")) {
        g_bar_count = 24;
        for (int i = 0; i < g_bar_count; i++) {
            g_bar_val[i] = 0.2 + 0.15 * (i % 7) + (i % 3) * 0.1;
            if (i % 6 == 2 || i == 11) g_bar_val[i] = 0;   /* a few zeros */
            snprintf(g_bar_label[i], sizeof g_bar_label[0], "%02d", i);
        }
        if (getenv("SIM_STATS_EXPORT")) {
            for (int i = 0; i < g_bar_count; i++) {
                g_exp_val[i] = (i % 4 == 0) ? 0 : 0.15 * (i % 5);
                if (g_exp_val[i] > 0) g_exp_have = 1;
            }
        }
    }
    /* SIM_STATS_BARS=1: print the bars (label, value) to check the sums */
    if (getenv("SIM_STATS_BARS"))
        for (int i = 0; i < g_bar_count; i++)
            fprintf(stderr, "[stats-bar] %s %.3f\n", g_bar_label[i], g_bar_val[i]);
#endif

    /* Y range from 0 baseline up to clean quantized nice-step top */
    double hi = 0;
    for (int i = 0; i < g_bar_count; i++) if (g_bar_val[i] > hi) hi = g_bar_val[i];
    double top, bottom = 0;
    double lo = 0;
    if (g_exp_have)
        for (int i = 0; i < g_bar_count; i++) if (g_exp_val[i] > lo) lo = g_exp_val[i];
    if (lo > 0) {
        /* 4 intervals in all (the Y axis has 5 ticks): b of them below zero,
         * the split that gives the smallest step */
        double best = 0; int bb = 1;
        for (int b = 1; b <= 3; b++) {
            double need = hi * 4.0 / (4 - b);
            if (lo * 4.0 / b > need) need = lo * 4.0 / b;
            double st = calculate_nice_top(need) / 4.0;
            if (b == 1 || st < best) { best = st; bb = b; }
        }
        top = best * (4 - bb);
        bottom = best * bb;
    } else if (strcmp(m->label, "CV bar") == 0) {
        if (hi <= 1.7) top = 2.0;       /* Standard 2.0 bar scale (ticks: 0, 0.5, 1, 1.5, 2) */
        else if (hi <= 2.2) top = 2.5;
        else if (hi <= 2.6) top = 3.0;
        else top = calculate_nice_top(hi);
    } else {
        top = calculate_nice_top(hi);
    }

    double step = (top + bottom) / 4.0;
    /* Determine scale factor so that each of the 4 tick values is an exact integer in chart coords.
     * When top <= 200.0, use scale 100 so bars retain 2 decimal places and don't round to integer coordinates! */
    if (top + bottom <= 200.0) {
        g_y_scale = 100;
    } else if (fabs(step - floor(step + 0.0001)) < 0.001) {
        g_y_scale = 1;
    } else if (fabs(step * 10.0 - floor(step * 10.0 + 0.0001)) < 0.001) {
        g_y_scale = 10;
    } else {
        g_y_scale = 100;
    }

    int pc = g_bar_count < 2 ? 2 : g_bar_count;
    lv_chart_set_point_count(chart, pc);
    lv_coord_t top_scaled = (lv_coord_t)(top * g_y_scale + 0.5);
    if (top_scaled < 1) top_scaled = 1;
    lv_coord_t bottom_scaled = (lv_coord_t)(bottom * g_y_scale + 0.5);
    g_y_min_s = (lv_coord_t)-bottom_scaled;
    g_y_max_s = top_scaled;
    lv_chart_set_range(chart, LV_CHART_AXIS_PRIMARY_Y, g_y_min_s, top_scaled);
    for (int i = 0; i < pc; i++) {
        if (i < g_bar_count) {
            cs->y_points[i] = (lv_coord_t)(g_bar_val[i] * g_y_scale + 0.5);
        } else {
            cs->y_points[i] = LV_CHART_POINT_NONE;
        }
    }

    lv_chart_refresh(chart);
    place_x_labels();
    update_nav_range_label(g_current_start_t, g_current_end_t);

    /* Update navigation buttons */
    if (btn_nav_prev && btn_nav_next) {
        if (selected_period == PERIOD_YEARS) {
            lv_obj_add_flag(btn_nav_prev, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(btn_nav_next, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_clear_flag(btn_nav_prev, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(btn_nav_next, LV_OBJ_FLAG_HIDDEN);
            if (g_time_offset >= 0) {
                lv_obj_set_style_opa(btn_nav_next, LV_OPA_30, 0);
                lv_obj_clear_flag(btn_nav_next, LV_OBJ_FLAG_CLICKABLE);
            } else {
                lv_obj_set_style_opa(btn_nav_next, LV_OPA_COVER, 0);
                lv_obj_add_flag(btn_nav_next, LV_OBJ_FLAG_CLICKABLE);
            }
        }
    }

    /* Caption + headline value. */
    int show_euro = settings.stats_show_euro && metric_has_euro();
    /* Plug, "Nu": the live power from hdrv_zwave rather than the 12 h total. */
    if (is_plug() && selected_period == PERIOD_NOW && g_time_offset == 0 && g_plugs[g_plug_sel].have_power) {
        double w = g_plugs[g_plug_sel].power_w;
        lv_label_set_text(lbl_unit, tr("Huidig", "Current"));
        if (show_euro)
            lv_label_set_text_fmt(lbl_value, tr("€ %.2f/u", "€ %.2f/h"), (w / 1000.0) * rate_now());
        else if (w < 100.0)
            lv_label_set_text_fmt(lbl_value, "%.1f W", w);
        else
            lv_label_set_text_fmt(lbl_value, "%.0f W", w);
        return;
    }
    if (!is_cum) {
        if (g_time_offset == 0)
            lv_label_set_text(lbl_unit, tr("Huidig", "Current"));
        else
            lv_label_set_text(lbl_unit, tr("Gemiddelde", "Average"));

        double cur = NAN;
        if (g_time_offset == 0) {
            if (selected_metric == 0 && energy_connected())                      cur = energy_power_w();
            else if (selected_metric == 1 && energy_have_solar())                cur = energy_solar_w();
            else if (selected_metric == 2) {
                /* the newest 5-minute slot; the sources' figure is the past hour added up */
                double lph = g_gas_now_hourly_fallback ? NAN : stats_now_latest(series.samples, series.n);
                if (!isnan(lph)) cur = lph / 1000.0;
                else if (energy_gas_hour_m3() >= 0) cur = energy_gas_hour_m3();
                else if (hw_state.gas_hour_m3 >= 0) cur = hw_state.gas_hour_m3;
            }
            else if (selected_metric == 3 && water_available())                  cur = water_now_lpm();
            else if (strcmp(m->label, "CV bar") == 0 && toon_state.water_pressure > 0.05f) cur = toon_state.water_pressure;
        }
        int hourly_gas = selected_metric == 2 && g_gas_now_hourly_fallback;
        if (g_time_offset != 0) {       /* an earlier period: the average of what is shown */
            cur = hourly_gas ? stats_now_average(g_bar_val, g_bar_count)
                             : stats_now_average(series.samples, series.n);
            if (selected_metric == 2 && !hourly_gas) cur /= 1000.0;
        } else if (selected_metric == 0) {
            /* the power now or "--": never the last stored 5 minutes, which looks like a value that hangs when the
             * meter is gone (user report: 1105 W) */
        } else if (isnan(cur) || cur == 0) {
            if (selected_metric == 2 && g_gas_now_hourly_fallback && g_bar_count > 0) {
                cur = g_bar_val[g_bar_count - 1];
            } else {
                for (int i = series.n - 1; i >= 0; i--) {
                    if (!isnan(series.samples[i])) {
                        cur = series.samples[i];
                        if (selected_metric == 2 && !g_gas_now_hourly_fallback) cur /= 1000.0f;
                        break;
                    }
                }
            }
        }
        if (isnan(cur)) {
            lv_label_set_text(lbl_value, "--");
        } else if (show_euro) {
            double rate = rate_now();
            double eur_h;
            if (selected_metric == 2 && g_gas_now_hourly_fallback && g_bar_count > 0 &&
                (g_time_offset != 0 || cur == g_bar_val[g_bar_count - 1])) {   /* bars: in euro already */
                eur_h = cur;
            } else if (selected_metric == 0 || selected_metric == 1) {
                eur_h = (cur / 1000.0) * rate;
            } else {
                eur_h = cur * rate;
            }
            lv_label_set_text_fmt(lbl_value, tr("€ %.2f/u", "€ %.2f/h"), eur_h);
        } else if (strcmp(m->unit_flow, "W") == 0) {
            lv_label_set_text_fmt(lbl_value, "%.0f %s", cur, m->unit_flow);
        } else if (strcmp(m->unit_flow, "m³/h") == 0) {
            lv_label_set_text_fmt(lbl_value, "%.2f %s", cur, m->unit_flow);
        } else {
            lv_label_set_text_fmt(lbl_value, "%.1f %s", cur, m->unit_flow);
        }
    } else {
        lv_label_set_text(lbl_unit, tr("Periodetotaal", "Period total"));
        if (g_bar_count == 0) {
            lv_label_set_text(lbl_value, tr("geen data", "no data"));
        } else {
            double total = 0;   /* g_bar_val already in kWh/m3 (or €) for cumulative */
            for (int i = 0; i < g_bar_count; i++) total += g_bar_val[i];
            if (show_euro) {
                lv_label_set_text_fmt(lbl_value, "€ %.2f", total);
            } else if (g_unit_wh) {
                lv_label_set_text_fmt(lbl_value, "%.0f Wh", total);
            } else if (total < 10.0 && total > 0.0) {
                lv_label_set_text_fmt(lbl_value, "%.2f %s", total, m->unit_cum);
            } else {
                lv_label_set_text_fmt(lbl_value, "%.1f %s", total, m->unit_cum);
            }
        }
    }
}

/* Rate buttons: per commodity the fixed rate, or (dynamic contract) the
 * all-in price right now. The caption says which, and when prices load. */
static lv_obj_t * btn_prices = NULL;
static void update_rate_labels(void) {
    char b[64];
    double mk;
    int de = ep_dynamic(EP_ELEC), dg = ep_dynamic(EP_GAS);
    if (lbl_rate_elec) {
        if (!de)
            snprintf(b, sizeof b, tr("Stroom: € %.2f/kWh", "Power: € %.2f/kWh"), (double)settings.rate_elec_kwh);
        else if (ep_market_at(EP_ELEC, (long)time(NULL), &mk))
            snprintf(b, sizeof b, tr("Stroom nu: € %.2f/kWh", "Power now: € %.2f/kWh"), ep_allin(EP_ELEC, mk));
        else
            snprintf(b, sizeof b, "%s", tr("Stroom: dynamisch", "Power: dynamic"));
        lv_label_set_text(lbl_rate_elec, b);
    }
    if (lbl_rate_gas) {
        if (!dg)
            snprintf(b, sizeof b, "Gas: € %.2f/m³", (double)settings.rate_gas_m3);
        else if (ep_market_at(EP_GAS, (long)time(NULL), &mk))
            snprintf(b, sizeof b, tr("Gas nu: € %.2f/m³", "Gas now: € %.2f/m³"), ep_allin(EP_GAS, mk));
        else
            snprintf(b, sizeof b, "%s", tr("Gas: dynamisch", "Gas: dynamic"));
        lv_label_set_text(lbl_rate_gas, b);
    }
    if (lbl_rates_title)
        lv_label_set_text(lbl_rates_title,
            (g_dyn_pending && settings.stats_show_euro)
                ? tr("Prijzen laden... (tijdelijk vast tarief)", "Loading prices... (fixed rate for now)")
            : (de && dg) ? tr("Dynamisch tarief (tik = wijzig):", "Dynamic rate (tap = edit):")
                         : tr("Tarieven (tik = wijzig):", "Rates (tap = edit):"));
    if (btn_prices) {
        if (de || dg) lv_obj_clear_flag(btn_prices, LV_OBJ_FLAG_HIDDEN);
        else          lv_obj_add_flag(btn_prices, LV_OBJ_FLAG_HIDDEN);
    }
}

/* New prices / day factors from the worker: redraw once it is idle (or at
 * most every 10 s while a long first calculation runs). The chart data is
 * diffed in place, so a redraw is a full reload. */
static void reload_and_render(void);
static int  g_price_news = 0;
static long g_price_redraw = 0;
static lv_timer_t * g_price_timer = NULL;
static void on_price_news(void) { g_price_news = 1; }
static void dd_tick(void);
static void sl_tick(void);
static void price_timer_cb(lv_timer_t * t) {
    (void)t;
    dd_tick();
    sl_tick();
    if (!g_price_news || !scr_root || lv_scr_act() != scr_root) return;
    if (!ep_dynamic_any()) { g_price_news = 0; return; }
    long now = (long)time(NULL);
    if (ep_busy() && now - g_price_redraw < 10) return;
    g_price_news = 0;
    g_price_redraw = now;
    if ((settings.stats_show_euro && metric_has_euro()) || sl_mode()) reload_and_render();
    else update_rate_labels();
}

/* Teruglevering for the Elektriciteit tab: the same window and archives as
 * load_for_period used for the import counters. */
static void load_export(void) {
    g_exp_loaded = 0;
    series3.n = series4.n = 0;
    if (selected_metric != 0 || is_plug() || settings.stats_show_euro) return;
    long from = g_current_start_t, to = g_current_end_t;
    int rc = -1;
    switch (selected_period) {
        case PERIOD_NOW:
            rc = stats_fetch_range("elec_produ_flow", "5min", from, to, 12, &series3);
            break;
        case PERIOD_HOURS:
            rc = stats_fetch_range("elec_quantity_nt_produ", "5yrhours", from - 3600, to, 26, &series3);
            if (stats_fetch_range("elec_quantity_lt_produ", "5yrhours", from - 3600, to, 26, &series4) != 0) series4.n = 0;
            break;
        case PERIOD_DAYS:
        case PERIOD_WEEKS:
        case PERIOD_MONTHS: {
            int n = selected_period == PERIOD_DAYS ? 34 : selected_period == PERIOD_WEEKS ? 88 : 370;
            rc = stats_fetch_range("elec_quantity_nt_produ", "10yrdays", from - 86400, to, n, &series3);
            if (stats_fetch_range("elec_quantity_lt_produ", "10yrdays", from - 86400, to, n, &series4) != 0) series4.n = 0;
            break;
        }
        case PERIOD_YEARS:
        case PERIOD_THISYEAR:   /* not used: render_year() loads its own data */
            rc = fetch_year_bounds("elec_quantity_nt_produ", "10yrdays", &series3);
            if (fetch_year_bounds("elec_quantity_lt_produ", "10yrdays", &series4) != 0) series4.n = 0;
            break;
    }
    g_exp_loaded = (rc == 0 && series3.n > 0);
}

/* Left column under the rates: where the Zon numbers come from, or the
 * teruglevering in this view (Elektriciteit). */
static void update_legend(void) {
    if (!lbl_legend) return;
    char b[128] = "";
    uint32_t col = THEME_TEXT_DIM;
    if (selected_metric == 1) {
        snprintf(b, sizeof b, "%s", g_solar_produ
            ? tr("Bron: teruglevering P1\n(zonder zonnemeter)", "Source: P1 export\n(no solar meter)")
            : tr("Bron: opwek (zonnemeter of omvormer)", "Source: production (solar meter or inverter)"));
    } else if (selected_metric == 0 && g_exp_have) {
        double t = 0;
        for (int i = 0; i < g_bar_count; i++) t += g_exp_val[i];
        if (selected_period == PERIOD_NOW) {
            double last = 0;
            for (int i = g_bar_count - 1; i >= 0; i--) if (g_exp_val[i] > 0) { last = g_exp_val[i]; break; }
            snprintf(b, sizeof b, tr("Teruglevering nu: %.0f W", "Export now: %.0f W"), last);
        } else {
            snprintf(b, sizeof b, tr("Teruglevering: %.1f kWh", "Export: %.1f kWh"), t);
        }
        if (settings.language != LANG_EN) { char * d = strchr(b, '.'); if (d) *d = ','; }
        col = EXPORT_COLOR;
    }
    lv_obj_set_style_text_color(lbl_legend, lv_color_hex(col), 0);
    lv_label_set_text(lbl_legend, b);
}

/* ---- "Dit jaar" (PERIOD_THISYEAR) ---------------------------------------
 * Usage per calendar month of `year`, through the same steps as the
 * Maanden view: daily meter readings (10yrdays; water from its hourly
 * archive; the elec tariffs summed; solar falls back to the P1 export),
 * diffed, priced in the euro view, and summed per month. */
static void year_months(int year, double out[12], int have[12]) {
    const metric_t * m = &metrics[selected_metric];
    const long DAY = 86400;
    for (int k = 0; k < 12; k++) { out[k] = 0; have[k] = 0; }
    struct tm a = {0};
    a.tm_year = year - 1900; a.tm_mon = 0; a.tm_mday = 1; a.tm_isdst = -1;
    long from = (long)mktime(&a);
    struct tm b = {0};
    b.tm_year = year + 1 - 1900; b.tm_mon = 0; b.tm_mday = 1; b.tm_isdst = -1;
    long to = (long)mktime(&b);
    long now = (long)time(NULL);
    if (to > now) to = now;
    if (to <= from) return;

    g_solar_produ = 0;
    if (m->cum_logger_extra) {
        if (stats_fetch_range(m->cum_logger_extra, "10yrdays", from - DAY, to, 370, &series2) != 0) series2.n = 0;
    } else {
        series2.n = 0;
    }
    int rc = metric_is_water()
           ? fetch_daily_from_hourly(m->cum_logger, "10yrhours", from - DAY, to, &series)
           : stats_fetch_range(m->cum_logger, "10yrdays", from - DAY, to, 370, &series);
    if ((rc != 0 || series.n == 0) && selected_metric == 1) {
        series2.n = 0;
        rc = solar_produ("10yrdays", from - DAY, to, 370);
    }
    if (rc != 0) return;
    int n = series.n > STATS_MAX_SAMPLES ? STATS_MAX_SAMPLES : series.n;
    diff_in_place(&series, n, 4000000.0);
    if (m->cum_logger_extra || g_solar_produ) add_second_tariff(n, 4000000.0);
    int euro = settings.stats_show_euro && metric_has_euro();
    g_dyn_applied = 0;
    if (euro && ep_dynamic(metric_com())) apply_dynamic_prices(n);

    char yy[3];
    int y2 = ((year % 100) + 100) % 100;
    yy[0] = (char)('0' + y2 / 10); yy[1] = (char)('0' + y2 % 10); yy[2] = 0;
    for (int i = 0; i < n; i++) {
        if (isnan(series.samples[i]) || strncmp(series.year2[i], yy, 2) != 0) continue;
        int mm = atoi(series.labels[i] + 3);      /* "DD-MM HH:MM": the day the usage is for */
        if (mm < 1 || mm > 12) continue;
        out[mm - 1] += series.samples[i];
        have[mm - 1] = 1;
    }
    double f = (euro && !g_dyn_applied) ? fixed_rate() : 1.0;
    for (int k = 0; k < 12; k++) out[k] = out[k] / 1000.0 * f;   /* Wh / L -> kWh / m3 (or EUR) */
}

static void render_year(void) {
    time_t tn = time(NULL);
    struct tm lt;
    localtime_r(&tn, &lt);
    g_yr_year = lt.tm_year + 1900 + g_time_offset;
    g_current_start_t = g_current_end_t = 0;

    year_months(g_yr_year - 1, g_yr_prev, g_yr_have_prev);
    year_months(g_yr_year, g_yr_cur, g_yr_have_cur);
    g_yr_any_prev = 0;
    for (int k = 0; k < 12; k++) if (g_yr_have_prev[k]) g_yr_any_prev = 1;
    g_yr_cm = g_time_offset == 0 ? lt.tm_mon : -1;

    /* Forecast: last year's month x the trend so far (this year / last year
     * over the full months both have; early in a month with only January,
     * the running month itself), clamped to 0.5 .. 2. */
    double frac = 1.0;                       /* part of the running month gone */
#ifdef SIM
    if (getenv("SIM_STATS_FAKE")) {
        for (int k = 0; k < 12; k++) {
            g_yr_prev[k] = 90.0 + 41.0 * ((k * 5) % 7); g_yr_have_prev[k] = 1;   /* a year of four digits */
            g_yr_cur[k] = g_yr_prev[k] * (0.8 + 0.05 * (k % 4)); g_yr_have_cur[k] = 1;
            if (k == 2) g_yr_have_cur[k] = 0;   /* no data */
            if (k == 6) g_yr_cur[k] = 0;        /* a real 0 */
        }
        g_yr_any_prev = 1;
    }
#endif
    for (int k = 0; k < 12; k++) g_yr_fc[k] = 0;
    if (g_yr_cm >= 0) {
        static const int mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
        int dim = mdays[g_yr_cm];
        int y = g_yr_year;
        if (g_yr_cm == 1 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) dim = 29;
        frac = (lt.tm_mday - 1 + lt.tm_hour / 24.0) / dim;
        double sc = 0, sp = 0, ratio = 1.0;
        for (int k = 0; k < g_yr_cm; k++)
            if (g_yr_have_cur[k] && g_yr_have_prev[k] && g_yr_prev[k] > 0) { sc += g_yr_cur[k]; sp += g_yr_prev[k]; }
        if (sp > 0) ratio = sc / sp;
        else if (g_yr_have_prev[g_yr_cm] && g_yr_prev[g_yr_cm] > 0 && frac >= 0.3)
            ratio = g_yr_cur[g_yr_cm] / (g_yr_prev[g_yr_cm] * frac);
        if (ratio < 0.5) ratio = 0.5;
        if (ratio > 2.0) ratio = 2.0;
        for (int k = g_yr_cm + 1; k < 12; k++)
            g_yr_fc[k] = g_yr_have_prev[k] ? g_yr_prev[k] * ratio : 0;
        g_yr_fc[g_yr_cm] = g_yr_cur[g_yr_cm] +
            (g_yr_have_prev[g_yr_cm] ? g_yr_prev[g_yr_cm] * ratio * (1.0 - frac) : 0);
    }

    g_bar_count = 12;
    g_exp_have = 0;
    g_unit_wh = 0;
    double hi = 0;
    for (int k = 0; k < 12; k++) {
        snprintf(g_bar_label[k], sizeof g_bar_label[0], "%.7s", i18n_month_short(k));
        g_bar_val[k] = (g_yr_cm >= 0 && k > g_yr_cm) ? g_yr_fc[k] : g_yr_cur[k];
        if (g_yr_prev[k] > hi) hi = g_yr_prev[k];
        if (g_yr_cur[k] > hi) hi = g_yr_cur[k];
        if (g_yr_fc[k] > hi) hi = g_yr_fc[k];
    }
    double top = calculate_nice_top(hi);
    double step = top / 4.0;
    if (top <= 200.0)                                                     g_y_scale = 100;
    else if (fabs(step - floor(step + 0.0001)) < 0.001)                  g_y_scale = 1;
    else if (fabs(step * 10.0 - floor(step * 10.0 + 0.0001)) < 0.001)    g_y_scale = 10;
    else                                                                  g_y_scale = 100;
    lv_chart_set_point_count(chart, 12);
    lv_coord_t top_scaled = (lv_coord_t)(top * g_y_scale + 0.5);
    if (top_scaled < 1) top_scaled = 1;
    g_y_min_s = 0;
    g_y_max_s = top_scaled;
    lv_chart_set_range(chart, LV_CHART_AXIS_PRIMARY_Y, 0, top_scaled);
    for (int k = 0; k < 12; k++) {
        cs->y_points[k] = g_yr_have_prev[k] ? (lv_coord_t)(g_yr_prev[k] * g_y_scale + 0.5) : LV_CHART_POINT_NONE;
        int shown = (g_yr_cm >= 0 && k > g_yr_cm) ? g_yr_fc[k] > 0 : g_yr_have_cur[k];
        g_cs_cur->y_points[k] = shown ? (lv_coord_t)(g_bar_val[k] * g_y_scale + 0.5) : LV_CHART_POINT_NONE;
    }
    lv_chart_refresh(chart);
    place_x_labels();
    update_nav_range_label(0, 0);

    if (btn_nav_prev && btn_nav_next) {
        lv_obj_clear_flag(btn_nav_prev, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(btn_nav_next, LV_OBJ_FLAG_HIDDEN);
        if (g_time_offset >= 0) {
            lv_obj_set_style_opa(btn_nav_next, LV_OPA_30, 0);
            lv_obj_clear_flag(btn_nav_next, LV_OBJ_FLAG_CLICKABLE);
        } else {
            lv_obj_set_style_opa(btn_nav_next, LV_OPA_COVER, 0);
            lv_obj_add_flag(btn_nav_next, LV_OBJ_FLAG_CLICKABLE);
        }
    }

    /* Headline: the total so far; left column: the year before over the
     * same stretch, and the forecast for the whole year. */
    double tot = 0, prev_same = 0, fc_year = 0;
    int any_cur = 0;
    for (int k = 0; k < 12; k++) {
        if (g_yr_have_cur[k]) { tot += g_yr_cur[k]; any_cur = 1; }
        if (g_yr_cm < 0 || k < g_yr_cm) prev_same += g_yr_prev[k];
        else if (k == g_yr_cm)          prev_same += g_yr_prev[k] * frac;
    }
    if (g_yr_cm >= 0) {
        for (int k = 0; k < g_yr_cm; k++) fc_year += g_yr_cur[k];
        for (int k = g_yr_cm; k < 12; k++) fc_year += g_yr_fc[k];
    }
    char b1[32], b2[32], txt[200];
    if (g_yr_cm >= 0)
        lv_label_set_text_fmt(lbl_unit, tr("Jan t/m %s", "Jan to %s"), i18n_month_short(g_yr_cm));
    else
        lv_label_set_text_fmt(lbl_unit, tr("Heel %d", "All of %d"), g_yr_year);
    if (!any_cur) lv_label_set_text(lbl_value, tr("geen data", "no data"));
    else { yr_fmt(b1, sizeof b1, tot); lv_label_set_text(lbl_value, b1); }

    if (lbl_legend) {
        /* two short lines: below them is "Grafiek nakijken...", which covered the last two of four */
        int l = 0;
        txt[0] = 0;
        if (g_yr_any_prev && any_cur && prev_same > 0) {
            yr_fmt(b2, sizeof b2, prev_same);
            double pct = (tot - prev_same) / prev_same * 100.0;
            l += snprintf(txt + l, sizeof txt - (size_t)l,
                          g_yr_cm >= 0 ? tr("%d t/m nu: %s (%+.0f%%)", "%d to date: %s (%+.0f%%)")
                                       : tr("%d: %s (%+.0f%%)", "%d: %s (%+.0f%%)"),
                          g_yr_year - 1, b2, pct);
        }
        if (g_yr_cm >= 0 && g_yr_any_prev && fc_year > 0) {
            yr_fmt(b2, sizeof b2, fc_year);
            l += snprintf(txt + l, sizeof txt - (size_t)l, tr("%sVerwacht %d: ~%s", "%sExpected %d: ~%s"),
                          l ? "\n" : "", g_yr_year, b2);
        }
        lv_obj_set_style_text_color(lbl_legend, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_label_set_text(lbl_legend, txt);
    }
}

/* ---- Uren as a curve (settings.stats_line, backlog #136) ------------------
 * Electricity and solar: the same 24 hours as the Uren bars (ending now, the
 * arrows step a day), but as 5-minute power (the flow loggers' "5min"
 * archive) in a filled curve (stats_curve.c). The archive keeps about a
 * month, so the arrows stop 30 days back. */
#define CURVE_MAX_BACK 30

static int line_possible(void) {
    return selected_period == PERIOD_HOURS && (selected_metric == 0 || selected_metric == 1) && !is_plug();
}
static int curve_mode(void) { return settings.stats_line && line_possible() && g_curve; }

static void line_button_sync(void) {
    if (!btn_line) return;
    if (!line_possible()) { lv_obj_add_flag(btn_line, LV_OBJ_FLAG_HIDDEN); return; }
    lv_obj_clear_flag(btn_line, LV_OBJ_FLAG_HIDDEN);
    uint32_t bg = settings.stats_line ? THEME_ACCENT_BLUE : THEME_BTN_BG;
    lv_obj_set_style_bg_color(btn_line, lv_color_hex(bg), 0);
    if (lv_obj_get_child(btn_line, 0)) lv_obj_set_style_text_color(lv_obj_get_child(btn_line, 0), lv_color_hex(theme_text_on(bg)), 0);
}

/* A day of 5-minute values into slots from d0 (a 5-minute boundary): the bins
 * are labelled with their end. Net power below 0 (a meter adapter on ReToon
 * reports import minus export) counts as export. */
#ifdef SIM
/* Made-up history for the Lijn view (sim.c, SIM_USESUN and stats-sun-test): fills pts as hist_read, < 0 = none given */
int (*stats_sim_flow)(const char * logger, long d0, int max, hist_pt_t * pts);
lv_obj_t * stats_sim_curve(void) { return g_curve; }
/* the page opens on Uren of this metric, `back` days ago */
void stats_sim_uren(int metric, int back) { selected_metric = metric; selected_period = PERIOD_HOURS; g_time_offset = -back; }
#endif
static void curve_fetch(const char * logger, long d0, float * use, float * prod) {
    static hist_pt_t pts[SC_MAX_POINTS + 8];
    int n = -1;
#ifdef SIM
    if (stats_sim_flow) n = stats_sim_flow(logger, d0, SC_MAX_POINTS + 8, pts);
    if (!stats_sim_flow)
#endif
    n = hist_read(logger, "5min", d0, d0 + 86400, SC_MAX_POINTS + 8, pts, 0);
    for (int k = 0; k < n; k++) {
        if (isnan(pts[k].v)) continue;
        long slot = (pts[k].ts - 300 - d0) / 300;
        if (slot < 0 || slot >= SC_MAX_POINTS) continue;
        if (pts[k].v < 0 && prod) { prod[slot] = (float)-pts[k].v; if (isnan(use[slot])) use[slot] = 0; }
        else use[slot] = (float)pts[k].v;
    }
}

/* With solar panels the power from the grid is not what the house uses. When everything is known, use gets the house's
 * own power (use_sun.h) and sun the production; 0 = the chart as before: no panels, a home battery (what goes into it
 * would count as used), or a meter that does not measure what goes back. */
static int curve_with_sun(long d0, float * use, const float * prod, float * sun, use_sun_t * day) {
    static float house[SC_MAX_POINTS];
    if (day_totals_battery()) return 0;
    for (int i = 0; i < SC_MAX_POINTS; i++) sun[i] = NAN;
    curve_fetch("elec_solar_flow", d0, sun, NULL);
    if (!use_sun(use, prod, sun, SC_MAX_POINTS, house, day)) return 0;
    memcpy(use, house, sizeof house);
    return 1;
}

static void render_curve(void) {
    const metric_t * m = &metrics[selected_metric];
    if (g_time_offset < -CURVE_MAX_BACK) g_time_offset = -CURVE_MAX_BACK;
    lv_obj_add_flag(chart, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < XLBL_COUNT; i++) if (g_xlbl[i]) lv_obj_add_flag(g_xlbl[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(g_curve, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(lbl_metric_name, metric_title(selected_metric));
    lv_obj_clear_flag(lbl_metric_name, LV_OBJ_FLAG_HIDDEN);
    if (btn_plug_next) lv_obj_add_flag(btn_plug_next, LV_OBJ_FLAG_HIDDEN);

    /* the Uren window (load_for_period): 24 hours up to now, a day per arrow;
     * its end rounded up to the next 5 minutes so the slots match the bins */
    time_t nowt = time(NULL);
    long to = (long)nowt + (long)g_time_offset * 86400L;
    long d0 = (to + 299) / 300 * 300 - 86400L;

    static float use[SC_MAX_POINTS], prod[SC_MAX_POINTS], sun[SC_MAX_POINTS];
    int with_sun = 0;
    use_sun_t day = { 0, 0, 0, 0 };
    for (int i = 0; i < SC_MAX_POINTS; i++) use[i] = prod[i] = NAN;
    if (selected_metric == 1) {                         /* solar: the solar meter, else the P1 export */
        curve_fetch(m->flow_logger, d0, use, NULL);
        int any = 0;
        for (int i = 0; i < SC_MAX_POINTS && !any; i++) any = !isnan(use[i]);
        if (!any) curve_fetch("elec_produ_flow", d0, use, NULL);
        sc_set_colours(g_curve, m->color, EXPORT_COLOR);
        sc_set(g_curve, use, NULL, SC_MAX_POINTS, 300, d0, g_time_offset ? 0 : (long)nowt);
    } else {
        curve_fetch(m->flow_logger, d0, use, prod);
        curve_fetch("elec_produ_flow", d0, prod, NULL);   /* the export meter, where there is one */
        with_sun = curve_with_sun(d0, use, prod, sun, &day);
        if (with_sun) {
            int light = settings.home_light_mode;       /* the metric colours are too pale there for a thin line */
            sc_set_colours(g_curve, light ? 0x7a3fe0 : m->color, light ? 0xb86e00 : metrics[1].color);
            sc_set(g_curve, use, NULL, SC_MAX_POINTS, 300, d0, g_time_offset ? 0 : (long)nowt);
            sc_set_sun(g_curve, sun);
        } else {
            sc_set_colours(g_curve, m->color, EXPORT_COLOR);
            sc_set(g_curve, use, prod, SC_MAX_POINTS, 300, d0, g_time_offset ? 0 : (long)nowt);
        }
    }
    lv_obj_set_height(g_curve, SY(280) + (with_sun ? SC_KEY_H : 0));

    /* the left column: now (today) or the day's peak */
    float last = NAN, peak = NAN;
    for (int i = 0; i < SC_MAX_POINTS; i++)
        if (!isnan(use[i])) { last = use[i]; if (isnan(peak) || use[i] > peak) peak = use[i]; }
    if (with_sun) lv_label_set_text(lbl_unit, g_time_offset ? tr("Piek van het huis", "Peak of the home") : tr("Huis nu", "Home now"));
    else lv_label_set_text(lbl_unit, g_time_offset ? tr("Piek", "Peak") : tr("Huidig", "Current"));
    float v = g_time_offset ? peak : last;
    if (isnan(v)) lv_label_set_text(lbl_value, tr("geen data", "no data"));
    else lv_label_set_text_fmt(lbl_value, "%.0f W", (double)v);
    if (lbl_legend) {
        char b[160] = "";
        if (with_sun && day.known) {
            snprintf(b, sizeof b, tr("Huis %.1f kWh, zon %.1f kWh\nZon zelf gebruikt: %.1f kWh", "Home %.1f kWh, sun %.1f kWh\nSun used at home: %.1f kWh"),
                     (double)day.house_kwh, (double)day.sun_kwh, (double)day.own_kwh);
            if (settings.language != LANG_EN) for (char * c = b; (c = strchr(c, '.')); ) *c = ',';
        }
        lv_obj_set_style_text_color(lbl_legend, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_label_set_text(lbl_legend, b);
    }

    g_current_start_t = to - 86400L;
    g_current_end_t = to;
    update_nav_range_label(to - 86400L, to);            /* the same title as the bars */
    if (btn_nav_prev && btn_nav_next) {                 /* today: no forward; a month: no back */
        int fwd = g_time_offset < 0, back = g_time_offset > -CURVE_MAX_BACK;
        lv_obj_clear_flag(btn_nav_prev, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(btn_nav_next, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_opa(btn_nav_next, fwd ? LV_OPA_COVER : LV_OPA_30, 0);
        lv_obj_set_style_opa(btn_nav_prev, back ? LV_OPA_COVER : LV_OPA_30, 0);
        if (fwd) lv_obj_add_flag(btn_nav_next, LV_OBJ_FLAG_CLICKABLE); else lv_obj_clear_flag(btn_nav_next, LV_OBJ_FLAG_CLICKABLE);
        if (back) lv_obj_add_flag(btn_nav_prev, LV_OBJ_FLAG_CLICKABLE); else lv_obj_clear_flag(btn_nav_prev, LV_OBJ_FLAG_CLICKABLE);
    }
}

static void on_line_toggle(lv_event_t * e) {
    (void)e;
    settings.stats_line = !settings.stats_line;
    settings_save();
    g_time_offset = 0;
    reload_and_render();
}

#include "screen_stats_dd.inc"
#include "screen_stats_sl.inc"

static void reload_and_render(void) {
    hide_tooltip();
    dd_layout();
    if (dd_mode()) { dd_render(); return; }
    if (sl_mode()) { sl_render(); return; }
    line_button_sync();
    if (curve_mode()) {
        render_curve();
        update_rate_labels();
        return;
    }
    if (g_curve) lv_obj_add_flag(g_curve, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(chart, LV_OBJ_FLAG_HIDDEN);
    if (btn_nav_prev) {                                 /* render_curve may have dimmed it */
        lv_obj_set_style_opa(btn_nav_prev, LV_OPA_COVER, 0);
        lv_obj_add_flag(btn_nav_prev, LV_OBJ_FLAG_CLICKABLE);
    }
    if (selected_period == PERIOD_THISYEAR && metric_has_year()) {
        /* the pair of bars: last year (cs, grey, left) and this year */
        lv_label_set_text(lbl_metric_name, metric_title(selected_metric));
        lv_obj_clear_flag(lbl_metric_name, LV_OBJ_FLAG_HIDDEN);
        if (btn_plug_next) lv_obj_add_flag(btn_plug_next, LV_OBJ_FLAG_HIDDEN);
        if (!g_cs_cur) {
            g_cs_cur = lv_chart_add_series(chart, lv_color_hex(metrics[selected_metric].color), LV_CHART_AXIS_PRIMARY_Y);
            /* LVGL 8.3 leaves x_points uninitialised for non-scatter charts
             * and lv_chart_remove_series() frees it: on the Toon that was a
             * stale pointer -> "free(): invalid pointer", UI restart when
             * going from Dit jaar to another tab (user report). */
            if (g_cs_cur) { g_cs_cur->x_points = NULL; g_cs_cur->x_ext_buf_assigned = 0; }
        }
        lv_chart_set_series_color(chart, cs, lv_color_hex(YR_PREV_COLOR));
        lv_chart_set_series_color(chart, g_cs_cur, lv_color_hex(metrics[selected_metric].color));
        render_year();
        mode_buttons_style();
        update_rate_labels();
        return;
    }
    if (g_cs_cur) { lv_chart_remove_series(chart, g_cs_cur); g_cs_cur = NULL; }
    lv_chart_set_series_color(chart, cs, lv_color_hex(metrics[selected_metric].color));
    lv_label_set_text(lbl_metric_name, metric_title(selected_metric));
    if (is_plug()) {
        /* The plug name in a green button (tab colour) instead of the dim
         * metric caption: which plug is shown must be obvious at a glance.
         * Tap = next plug ("›" only with 2+ plugs). */
        plugs_refresh_power(&g_plugs[g_plug_sel], 1);       /* live watts + name */
        lv_obj_add_flag(lbl_metric_name, LV_OBJ_FLAG_HIDDEN);
        if (btn_plug_next) {
            lv_obj_t * l = lv_obj_get_child(btn_plug_next, 0);
            if (l) {
                if (g_plug_n > 1) lv_label_set_text_fmt(l, "%s  " LV_SYMBOL_RIGHT, g_plugs[g_plug_sel].name);
                else              lv_label_set_text(l, g_plugs[g_plug_sel].name);
            }
            lv_obj_clear_flag(btn_plug_next, LV_OBJ_FLAG_HIDDEN);
        }
    } else {
        lv_obj_clear_flag(lbl_metric_name, LV_OBJ_FLAG_HIDDEN);
        if (btn_plug_next) lv_obj_add_flag(btn_plug_next, LV_OBJ_FLAG_HIDDEN);
    }
    load_for_period();
    load_export();
    render_chart();
    update_legend();

    mode_buttons_style();
    update_rate_labels();
}

static void on_metric_tap(lv_event_t * e) {
    int idx = (int)(long)lv_event_get_user_data(e);
    if (idx < 0 || idx >= N_METRIC) return;
    if (idx == M_PLUG && g_plug_n == 0) return;
    selected_metric = idx;
    g_time_offset = 0;
    if (selected_period == PERIOD_THISYEAR && !metric_has_year()) selected_period = PERIOD_MONTHS;
    if (dd_mode() && selected_period != PERIOD_YEARS) selected_period = PERIOD_THISYEAR;
    if (sl_mode() && selected_period != PERIOD_THISYEAR) selected_period = PERIOD_DAYS;
    for (int i = 0; i < N_METRIC; i++) style_metric_tab(i, i == idx);
    for (int i = 0; i < N_PERIOD; i++) style_period_tab(i, i == (int)selected_period);
    reload_and_render();
}
/* Next smart plug (button next to the plug name). */
static void on_plug_next(lv_event_t * e) {
    (void)e;
    if (g_plug_n < 2) return;
    g_plug_sel = (g_plug_sel + 1) % g_plug_n;
    reload_and_render();
}
static void on_period_tap(lv_event_t * e) {
    int idx = (int)(long)lv_event_get_user_data(e);
    if (idx < 0 || idx >= N_PERIOD) return;
    if (idx == PERIOD_THISYEAR && !metric_has_year()) return;
    if (dd_mode() && idx != PERIOD_THISYEAR && idx != PERIOD_YEARS) return;
    if (sl_mode() && idx != PERIOD_THISYEAR && idx != PERIOD_DAYS) return;
    selected_period = (period_t)idx;
    g_time_offset = 0;
    for (int i = 0; i < N_PERIOD; i++) style_period_tab(i, i == idx);
    reload_and_render();
}

/* Rate modal state: the Vast / Dynamisch switch is applied on Save. */
static int        g_rate_dyn = 0;
static lv_obj_t * g_rate_title = NULL;
static lv_obj_t * g_rate_hint = NULL;

static void rate_modal_texts(void) {
    int gas = (g_rate_edit_target != 0);
    char cur[32];
    if (g_rate_dyn) {
        lv_label_set_text(g_rate_title, gas ? tr("Gas: opslag + belasting", "Gas: surcharge + tax")
                                            : tr("Stroom: opslag + belasting", "Power: surcharge + tax"));
        lv_label_set_text(g_rate_hint, gas
            ? tr("€ per m³ incl. btw, bovenop de marktprijs x 1,21", "€ per m³ incl. VAT, on top of market price x 1.21")
            : tr("€ per kWh incl. btw, bovenop de marktprijs x 1,21", "€ per kWh incl. VAT, on top of market price x 1.21"));
        snprintf(cur, sizeof cur, "%.4f", (double)(gas ? settings.dyn_gas_surcharge : settings.dyn_elec_surcharge));
    } else {
        lv_label_set_text(g_rate_title, gas ? tr("Gastarief (€ / m³)", "Gas rate (€ / m³)")
                                            : tr("Stroomtarief (€ / kWh)", "Electricity rate (€ / kWh)"));
        lv_label_set_text(g_rate_hint, tr("Vast tarief, incl. btw", "Fixed rate, incl. VAT"));
        snprintf(cur, sizeof cur, "%.2f", (double)(gas ? settings.rate_gas_m3 : settings.rate_elec_kwh));
    }
    lv_textarea_set_text(g_rate_ta, cur);
}

static void on_rate_dyn_switch(lv_event_t * e) {
    g_rate_dyn = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    rate_modal_texts();
}

static void on_rate_save(lv_event_t * e) {
    (void)e;
    if (g_rate_ta) {
        const char * txt = lv_textarea_get_text(g_rate_ta);
        float val = (txt && *txt) ? strtof(txt, NULL) : -1.0f;
        int gas = (g_rate_edit_target != 0);
        if (g_rate_dyn) {
            if (val >= 0.0f && val < 10.0f) {
                if (gas) settings.dyn_gas_surcharge = val; else settings.dyn_elec_surcharge = val;
            }
        } else if (val > 0.0001f) {
            if (gas) settings.rate_gas_m3 = val; else settings.rate_elec_kwh = val;
        }
        if (gas) settings.dyn_gas = g_rate_dyn; else settings.dyn_elec = g_rate_dyn;
        settings_save();
        if (g_rate_dyn) ep_start();
    }
    close_rate_modal();
    reload_and_render();
}

static void on_rate_cancel(lv_event_t * e) {
    (void)e;
    close_rate_modal();
}

static void open_rate_modal(int target) {
    close_rate_modal();
    g_rate_edit_target = target;

    g_rate_backdrop = lv_obj_create(lv_scr_act());
    lv_obj_remove_style_all(g_rate_backdrop);
    lv_obj_set_size(g_rate_backdrop, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(g_rate_backdrop, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_rate_backdrop, LV_OPA_70, 0);
    lv_obj_add_flag(g_rate_backdrop, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(g_rate_backdrop, LV_OBJ_FLAG_SCROLLABLE);

    int panel_w = (DISP_HOR < 800) ? DISP_HOR - 40 : 440;
    int panel_h = (DISP_VER < 600) ? DISP_VER - 40 : 430;
    lv_obj_t * panel = lv_obj_create(g_rate_backdrop);
    lv_obj_set_size(panel, panel_w, panel_h);
    lv_obj_center(panel);
    lv_obj_set_style_bg_color(panel, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_radius(panel, 12, 0);
    lv_obj_set_style_pad_all(panel, 12, 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    g_rate_dyn = ep_dynamic(target ? EP_GAS : EP_ELEC);

    g_rate_title = lv_label_create(panel);
    lv_obj_set_style_text_color(g_rate_title, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(g_rate_title, SF(20), 0);
    lv_obj_align(g_rate_title, LV_ALIGN_TOP_MID, 0, 0);

    /* Vast / Dynamisch (EnergyZero prices, #44), per commodity: plenty of
     * households have a dynamic power contract and fixed gas, or vice versa */
    lv_obj_t * dl = lv_label_create(panel);
    lv_label_set_text(dl, target ? tr("Dynamisch gascontract (dagprijs)", "Dynamic gas contract (daily price)")
                                 : tr("Dynamisch stroomcontract (uurprijs)", "Dynamic power contract (hourly)"));
    lv_obj_set_style_text_color(dl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(dl, SF(16), 0);
    lv_obj_align(dl, LV_ALIGN_TOP_LEFT, 0, SY(42));
    lv_obj_t * sw = lv_switch_create(panel);
    lv_obj_set_size(sw, SX(60), SY(30));
    lv_obj_align(sw, LV_ALIGN_TOP_RIGHT, 0, SY(36));
    if (g_rate_dyn) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, on_rate_dyn_switch, LV_EVENT_VALUE_CHANGED, NULL);

    g_rate_hint = lv_label_create(panel);
    lv_obj_set_style_text_color(g_rate_hint, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(g_rate_hint, SF(13), 0);
    lv_obj_set_width(g_rate_hint, panel_w - 24);
    lv_obj_set_style_text_align(g_rate_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(g_rate_hint, LV_ALIGN_TOP_MID, 0, SY(78));

    g_rate_ta = lv_textarea_create(panel);
    lv_textarea_set_one_line(g_rate_ta, true);
    lv_textarea_set_max_length(g_rate_ta, 10);
    lv_obj_set_width(g_rate_ta, panel_w - 60);
    lv_obj_align(g_rate_ta, LV_ALIGN_TOP_MID, 0, SY(100));
    lv_obj_set_style_text_font(g_rate_ta, SF(22), 0);
    lv_obj_set_style_text_align(g_rate_ta, LV_TEXT_ALIGN_CENTER, 0);
    rate_modal_texts();

    /* Numeric keyboard */
    lv_obj_t * kb = lv_keyboard_create(panel);
    lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_NUMBER);
    lv_keyboard_set_textarea(kb, g_rate_ta);
    lv_obj_set_size(kb, panel_w - 24, SY(170));
    lv_obj_align(kb, LV_ALIGN_TOP_MID, 0, SY(152));
    lv_obj_add_event_cb(kb, on_rate_save, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb, on_rate_cancel, LV_EVENT_CANCEL, NULL);

    /* Cancel & Save buttons row */
    lv_obj_t * btn_cancel = lv_btn_create(panel);
    lv_obj_set_size(btn_cancel, (panel_w - 40) / 2, SY(38));
    lv_obj_align(btn_cancel, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_color(btn_cancel, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(btn_cancel, 8, 0);
    lv_obj_add_event_cb(btn_cancel, on_rate_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l_c = lv_label_create(btn_cancel);
    lv_label_set_text(l_c, tr("Annuleren", "Cancel"));
    lv_obj_center(l_c);

    lv_obj_t * btn_save = lv_btn_create(panel);
    lv_obj_set_size(btn_save, (panel_w - 40) / 2, SY(38));
    lv_obj_align(btn_save, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(btn_save, lv_color_hex(THEME_ACCENT_BLUE), 0);
    lv_obj_set_style_radius(btn_save, 8, 0);
    lv_obj_add_event_cb(btn_save, on_rate_save, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l_s = lv_label_create(btn_save);
    lv_label_set_text(l_s, tr("Opslaan", "Save"));
    lv_obj_center(l_s);
}

static void on_mode_uom_click(lv_event_t * e) {
    (void)e;
    dd_set(0);
    sl_set(0);
    settings.stats_show_euro = 0;
    settings_save();
    reload_and_render();
}

static void on_mode_euro_click(lv_event_t * e) {
    (void)e;
    dd_set(0);
    sl_set(0);
    settings.stats_show_euro = 1;
    settings_save();
    reload_and_render();
}

static void on_rate_elec_click(lv_event_t * e) {
    (void)e;
    open_rate_modal(0);
}

static void on_rate_gas_click(lv_event_t * e) {
    (void)e;
    open_rate_modal(1);
}

static int scr_light_mode = -1;

/* ---- does a chart jump (energy_check.c)? ---- */
static lv_obj_t * g_found_box = NULL, * g_found_lbl = NULL;
static void on_found_delete(lv_event_t * e) { (void)e; g_found_box = g_found_lbl = NULL; }
static void on_check_open(lv_event_t * e) { (void)e; energy_check_open(scr_root); }
static void on_fix_open(lv_event_t * e) { (void)e; energy_check_fix_open(scr_root); }
static void found_refresh(void) {
    if (!g_found_box) return;
    char line[128];
    if (energy_check_found(line, sizeof line) && !settings.client_mode) {
        lv_label_set_text(g_found_lbl, line);
        if (!lv_obj_has_flag(g_found_box, LV_OBJ_FLAG_HIDDEN)) return;      /* not again over a window that is open */
        lv_obj_clear_flag(g_found_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(g_found_box);
    } else lv_obj_add_flag(g_found_box, LV_OBJ_FLAG_HIDDEN);
}

lv_obj_t * screen_stats_create(void) {
    if (scr_root && scr_light_mode == THEME_KEY) {
        found_refresh();
        reload_and_render();
        return scr_root;
    }
    if (scr_root) {
        close_rate_modal();
        lv_obj_del(scr_root);
        scr_root = NULL;
    }
    btn_mode_uom = NULL;
    btn_mode_euro = NULL;
    lbl_rates_title = NULL;
    btn_rate_elec = NULL;
    lbl_rate_elec = NULL;
    btn_rate_gas = NULL;
    lbl_rate_gas = NULL;
    scr_light_mode = THEME_KEY;
    btn_prices = NULL;
    g_curve = NULL;
    btn_line = NULL;

    ui_page_t pg = ui_page_create(tr("Statistieken", "Statistics"), 0);
    scr_root = pg.root;
    ui_page_set_on_close(&pg, close_hook, NULL);
    lv_obj_add_event_cb(scr_root, on_scr_delete, LV_EVENT_DELETE, NULL);

    /* Header: "Meterstanden" next to the X, "Energieprijzen" (dynamic contract only) left of it */
    ui_page_add_button_ex(&pg, tr("Meterstanden", "Meter readings"), on_meter_open, NULL, UI_PAGE_BTN_NEUTRAL, 210);

    /* "Energieprijzen" (dynamic contract only): hourly price chart */
    btn_prices = ui_page_add_button_ex(&pg, tr("Energieprijzen", "Energy prices"), on_prices_open, NULL,
                                       UI_PAGE_BTN_NEUTRAL, 210);
    if (!ep_dynamic_any()) lv_obj_add_flag(btn_prices, LV_OBJ_FLAG_HIDDEN);
    ep_add_listener(on_price_news);
    if (!g_price_timer) g_price_timer = lv_timer_create(price_timer_cb, 1000, NULL);

    /* Metric tabs row: Electricity, Solar, Gas, Water, CV bar, and "Stekkers"
     * when hcb_rrd logs Z-Wave smart plugs (narrower tabs then). */
    g_plug_n = plugs_scan(g_plugs, PLUG_MAX);
    if (g_plug_sel >= g_plug_n) g_plug_sel = 0;
    if (selected_metric == M_PLUG && g_plug_n == 0) selected_metric = 0;
#ifdef SIM
    if (getenv("SIM_STATS_METRIC")) selected_metric = atoi(getenv("SIM_STATS_METRIC"));
    if (getenv("SIM_STATS_PERIOD")) selected_period = (period_t)atoi(getenv("SIM_STATS_PERIOD"));
#endif
    int n_tabs = g_plug_n > 0 ? N_METRIC : N_METRIC - 1;
    int tab_w = n_tabs == 6 ? 152 : 180, tab_step = n_tabs == 6 ? 165 : 198;
    for (int i = 0; i < N_METRIC; i++) {
        tab_metric_btns[i] = NULL;
        if (i >= n_tabs) continue;
        lv_obj_t * t = lv_obj_create(scr_root);
        lv_obj_set_size(t, SX(tab_w), SY(54));
        lv_obj_set_pos(t, SX(26 + i * tab_step), SY(100));
        lv_obj_set_style_radius(t, 12, 0);
        lv_obj_set_style_pad_all(t, 0, 0);
        lv_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(t, on_metric_tap, LV_EVENT_CLICKED, (void *)(long)i);
        lv_obj_t * lbl = lv_label_create(t);
        lv_label_set_text(lbl, metric_title(i));
        lv_obj_set_style_text_font(lbl, SF(n_tabs == 6 ? 18 : 20), 0);
        lv_obj_center(lbl);
        tab_metric_btns[i] = t;
        style_metric_tab(i, i == selected_metric);
    }

    /* Period tabs row (7 tabs: Nu, Uren, Dagen, Weken, Maanden, Dit jaar,
     * Jaren). Index = period_t; `order` is the place on screen. */
    const char * periods[N_PERIOD] = {
        tr("Nu", "Now"),
        tr("Uren", "Hours"),
        tr("Dagen", "Days"),
        tr("Weken", "Weeks"),
        tr("Maanden", "Months"),
        tr("Jaren", "Years"),
        tr("Dit jaar", "This year")
    };
    static const int order[N_PERIOD] = { 0, 1, 2, 3, 4, 6, 5 };
    for (int i = 0; i < N_PERIOD; i++) {
        lv_obj_t * t = lv_obj_create(scr_root);
        lv_obj_set_size(t, SX(130), SY(44));
        lv_obj_set_pos(t, SX(26 + order[i] * 139), SY(164));
        lv_obj_set_style_radius(t, 10, 0);
        lv_obj_set_style_pad_all(t, 0, 0);
        lv_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(t, on_period_tap, LV_EVENT_CLICKED, (void *)(long)i);
        lv_obj_t * lbl = lv_label_create(t);
        lv_label_set_text(lbl, periods[i]);
        lv_obj_set_style_text_font(lbl, SF(17), 0);
        lv_obj_center(lbl);
        tab_period_btns[i] = t;
        style_period_tab(i, i == (int)selected_period);
    }

    /* Time navigation row above chart */
    btn_nav_prev = lv_btn_create(scr_root);
    lv_obj_set_size(btn_nav_prev, SX(46), SY(32));
    lv_obj_set_pos(btn_nav_prev, SX(360), SY(214));
    lv_obj_set_style_bg_color(btn_nav_prev, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(btn_nav_prev, 6, 0);
    lv_obj_set_style_border_color(btn_nav_prev, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(btn_nav_prev, 1, 0);
    lv_obj_set_ext_click_area(btn_nav_prev, 10);
    lv_obj_add_event_cb(btn_nav_prev, on_nav_prev, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl_prev = lv_label_create(btn_nav_prev);
    lv_label_set_text(lbl_prev, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_color(lbl_prev, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_prev, SF(16), 0);
    lv_obj_center(lbl_prev);

    lbl_nav_range = lv_label_create(scr_root);
    lv_obj_set_size(lbl_nav_range, SX(550), SY(30));
    lv_obj_set_pos(lbl_nav_range, SX(390), SY(218));
    lv_obj_set_style_text_color(lbl_nav_range, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_nav_range, SF(18), 0);
    lv_obj_set_style_text_align(lbl_nav_range, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(lbl_nav_range, "");

    btn_nav_next = lv_btn_create(scr_root);
    lv_obj_set_size(btn_nav_next, SX(46), SY(32));
    lv_obj_set_pos(btn_nav_next, SX(944), SY(214));
    lv_obj_set_style_bg_color(btn_nav_next, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(btn_nav_next, 6, 0);
    lv_obj_set_style_border_color(btn_nav_next, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(btn_nav_next, 1, 0);
    lv_obj_set_ext_click_area(btn_nav_next, 10);
    lv_obj_add_event_cb(btn_nav_next, on_nav_next, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl_next = lv_label_create(btn_nav_next);
    lv_label_set_text(lbl_next, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_color(lbl_next, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_next, SF(16), 0);
    lv_obj_center(lbl_next);

    /* Headline */
    lbl_metric_name = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_metric_name, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(lbl_metric_name, SF(22), 0);
    lv_label_set_text(lbl_metric_name, metric_title(0));
    lv_obj_align(lbl_metric_name, LV_ALIGN_TOP_LEFT, SX(30), SY(245));
    lv_label_set_long_mode(lbl_metric_name, LV_LABEL_LONG_DOT);
    lv_obj_set_width(lbl_metric_name, SX(170));

    /* Stekkers: the selected plug's name as a green button in place of the
     * metric caption; tap = next plug. */
    btn_plug_next = lv_btn_create(scr_root);
    lv_obj_set_size(btn_plug_next, SX(215), SY(36));
    lv_obj_set_pos(btn_plug_next, SX(30), SY(236));
    lv_obj_set_style_bg_color(btn_plug_next, lv_color_hex(metrics[M_PLUG].color), 0);
    lv_obj_set_style_border_color(btn_plug_next, lv_color_hex(settings.home_light_mode ? 0x1d4ed8 : 0xffffff), 0);
    lv_obj_set_style_border_width(btn_plug_next, 2, 0);
    lv_obj_set_style_radius(btn_plug_next, 10, 0);
    lv_obj_set_ext_click_area(btn_plug_next, 8);
    lv_obj_add_event_cb(btn_plug_next, on_plug_next, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl_pn = lv_label_create(btn_plug_next);
    lv_label_set_text(lbl_pn, "");
    lv_label_set_long_mode(lbl_pn, LV_LABEL_LONG_DOT);
    lv_obj_set_width(lbl_pn, SX(195));
    lv_obj_set_style_text_align(lbl_pn, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(lbl_pn, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(lbl_pn, SF(20), 0);
    lv_obj_center(lbl_pn);
    lv_obj_add_flag(btn_plug_next, LV_OBJ_FLAG_HIDDEN);

    /* Repurposed as the "Current" / "Period total" caption above the
     * value. Was rendering a duplicated unit ("W" under "369.0 W"). */
    lbl_unit = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_unit, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(lbl_unit, SF(18), 0);
    lv_label_set_text(lbl_unit, tr("Huidig", "Current"));
    lv_obj_align(lbl_unit, LV_ALIGN_TOP_LEFT, SX(30), SY(280));

    lbl_value = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_value, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_value, SF(36), 0);
    lv_label_set_text(lbl_value, "--");
    lv_obj_align(lbl_value, LV_ALIGN_TOP_LEFT, SX(30), SY(310));

    /* Euro / UoM toggle buttons */
    btn_mode_uom = lv_btn_create(scr_root);
    lv_obj_set_size(btn_mode_uom, SX(115), SY(32));
    lv_obj_set_pos(btn_mode_uom, SX(30), SY(365));
    lv_obj_set_style_radius(btn_mode_uom, 6, 0);
    lv_obj_add_event_cb(btn_mode_uom, on_mode_uom_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl_mu = lv_label_create(btn_mode_uom);
    lv_label_set_text(lbl_mu, tr("Verbruik", "Usage"));
    lv_obj_set_style_text_font(lbl_mu, SF(15), 0);
    lv_obj_center(lbl_mu);

    btn_mode_euro = lv_btn_create(scr_root);
    lv_obj_set_size(btn_mode_euro, SX(95), SY(32));
    lv_obj_set_pos(btn_mode_euro, SX(150), SY(365));
    lv_obj_set_style_radius(btn_mode_euro, 6, 0);
    lv_obj_add_event_cb(btn_mode_euro, on_mode_euro_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl_me = lv_label_create(btn_mode_euro);
    lv_label_set_text(lbl_me, tr("Euro", "Euro"));
    lv_obj_set_style_text_font(lbl_me, SF(15), 0);
    lv_obj_center(lbl_me);

    dd_create();                    /* "Per graaddag" (Gas) or "Sluipverbruik" (Elektriciteit) under them */

    /* Rates section */
    lbl_rates_title = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_rates_title, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(lbl_rates_title, SF(13), 0);
    lv_label_set_text(lbl_rates_title, tr("Tarieven (tik = wijzig):", "Rates (tap = edit):"));
    lv_obj_set_pos(lbl_rates_title, SX(30), SY(403));

    btn_rate_elec = lv_btn_create(scr_root);
    /* 250 wide (was 215): "Stroom nu: € 0,25/kWh" (dynamic contract) left less than
     * 12 px padding on Toon 1. The chart's axis starts at x 334, so there is room. */
    lv_obj_set_size(btn_rate_elec, SX(250), SY(34));
    lv_obj_set_pos(btn_rate_elec, SX(30), SY(424));
    lv_obj_set_style_bg_color(btn_rate_elec, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_border_color(btn_rate_elec, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(btn_rate_elec, 1, 0);
    lv_obj_set_style_radius(btn_rate_elec, 6, 0);
    lv_obj_add_event_cb(btn_rate_elec, on_rate_elec_click, LV_EVENT_CLICKED, NULL);
    lbl_rate_elec = lv_label_create(btn_rate_elec);
    lv_label_set_text(lbl_rate_elec, "");
    lv_obj_set_style_text_color(lbl_rate_elec, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_rate_elec, SF(14), 0);
    lv_obj_center(lbl_rate_elec);

    btn_rate_gas = lv_btn_create(scr_root);
    lv_obj_set_size(btn_rate_gas, SX(250), SY(34));
    lv_obj_set_pos(btn_rate_gas, SX(30), SY(462));
    lv_obj_set_style_bg_color(btn_rate_gas, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_border_color(btn_rate_gas, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(btn_rate_gas, 1, 0);
    lv_obj_set_style_radius(btn_rate_gas, 6, 0);
    lv_obj_add_event_cb(btn_rate_gas, on_rate_gas_click, LV_EVENT_CLICKED, NULL);
    lbl_rate_gas = lv_label_create(btn_rate_gas);
    lv_label_set_text(lbl_rate_gas, "");
    update_rate_labels();
    lv_obj_set_style_text_color(lbl_rate_gas, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_rate_gas, SF(14), 0);
    lv_obj_center(lbl_rate_gas);

    /* Chart */
    chart = lv_chart_create(scr_root);
    lv_obj_set_size(chart, SX(660), SY(280));
    lv_obj_align(chart, LV_ALIGN_TOP_RIGHT, SX(-30), SY(250));
    /* Bars, like the original Toon energy view. Rounded top corners + a
     * little inter-bar gap so they read as discrete usage blocks. */
    lv_chart_set_type(chart, LV_CHART_TYPE_BAR);
    lv_chart_set_div_line_count(chart, 5, 0);
    lv_obj_set_style_radius(chart, 3, LV_PART_ITEMS);
    lv_obj_set_style_pad_column(chart, 3, LV_PART_MAIN);
    /* Y axis tick labels — 5 major divisions, draw_size 60 reserves space. */
    lv_chart_set_axis_tick(chart, LV_CHART_AXIS_PRIMARY_Y, 8, 4, 5, 2, true, 60);
    /* X axis: short tick marks only, no built-in labels — we draw our own
     * labels (place_x_labels) under the chart since lv_chart's bar tick
     * labels never rendered reliably. */
    lv_chart_set_axis_tick(chart, LV_CHART_AXIS_PRIMARY_X, 6, 0, 2, 0, false, 14);
    lv_obj_set_style_bg_color(chart, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(chart, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(chart, 1, 0);
    lv_obj_set_style_radius(chart, 12, 0);
    /* the 0 line is the bottom of the graph: no gap below it */
    lv_obj_set_style_pad_bottom(chart, 0, 0);
    cs = lv_chart_add_series(chart, lv_color_hex(metrics[0].color),
                             LV_CHART_AXIS_PRIMARY_Y);
    lv_obj_add_event_cb(chart, chart_draw_event_cb, LV_EVENT_DRAW_PART_BEGIN, NULL);
    lv_obj_add_event_cb(chart, chart_draw_event_cb, LV_EVENT_DRAW_PART_END, NULL);
    lv_obj_add_event_cb(chart, on_sl_line_draw, LV_EVENT_DRAW_POST_BEGIN, NULL);

    lbl_legend = lv_label_create(scr_root);
    lv_obj_set_style_text_font(lbl_legend, SF(14), 0);
    lv_obj_set_style_text_color(lbl_legend, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_label_set_long_mode(lbl_legend, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lbl_legend, SX(285));
    lv_obj_set_pos(lbl_legend, SX(30), SY(500));
    lv_label_set_text(lbl_legend, "");
    lv_obj_add_flag(chart, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(chart, on_chart_click, LV_EVENT_CLICKED, NULL);

    /* Nu as a day curve (settings.stats_line): the curve on the chart's
     * place, and the Lijn button left of the time arrows */
    g_curve = sc_create(scr_root, SX(660), SY(280));
    lv_obj_align(g_curve, LV_ALIGN_TOP_RIGHT, SX(-30), SY(250));
    lv_obj_add_flag(g_curve, LV_OBJ_FLAG_HIDDEN);
    btn_line = lv_btn_create(scr_root);
    lv_obj_set_size(btn_line, SX(110), SY(32));
    lv_obj_set_pos(btn_line, SX(236), SY(214));
    lv_obj_set_style_radius(btn_line, 6, 0);
    lv_obj_set_style_border_color(btn_line, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(btn_line, 1, 0);
    lv_obj_set_ext_click_area(btn_line, 8);
    lv_obj_add_event_cb(btn_line, on_line_toggle, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl_line = lv_label_create(btn_line);
    lv_label_set_text(lbl_line, tr("Lijn", "Line"));
    lv_obj_set_style_text_color(lbl_line, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_line, SF(16), 0);
    lv_obj_center(lbl_line);

    /* Manual X-axis label widgets under the chart. */
    for (int i = 0; i < XLBL_COUNT; i++) {
        g_xlbl[i] = lv_label_create(scr_root);
        lv_obj_set_style_text_color(g_xlbl[i], lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(g_xlbl[i], SF(14), 0);
        lv_label_set_text(g_xlbl[i], "");
        lv_obj_add_flag(g_xlbl[i], LV_OBJ_FLAG_HIDDEN);
    }

    /* "Grafiek nakijken..." at the bottom left (energy_check.c): looks for a jump now. Not on a client: its charts
     * are its master's. */
    if (!settings.client_mode) {
        lv_obj_t * fb = ui_form_button(scr_root, tr("Grafiek nakijken...", "Check the chart..."), 250, UI_FORM_BTN_SEC, on_check_open, NULL);
        lv_obj_set_height(fb, SY(44));
        lv_obj_set_pos(fb, SX(30), SY(544));
    }
    /* the night check found a jump: a line at the bottom of the chart with "Herstellen..." */
    g_found_box = lv_obj_create(scr_root);
    lv_obj_remove_style_all(g_found_box);
    lv_obj_set_size(g_found_box, SX(640), SY(62));
    lv_obj_align(g_found_box, LV_ALIGN_TOP_RIGHT, SX(-40), SY(460));
    lv_obj_set_style_bg_color(g_found_box, lv_color_hex(settings.home_light_mode ? 0xfde7c0 : 0x4a3a1a), 0);
    lv_obj_set_style_bg_opa(g_found_box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(g_found_box, 10, 0);
    lv_obj_clear_flag(g_found_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_found_box, LV_OBJ_FLAG_CLICKABLE);      /* taps on it are not taps on the chart */
    g_found_lbl = lv_label_create(g_found_box);
    lv_obj_set_style_text_font(g_found_lbl, SF(16), 0);
    lv_obj_set_style_text_color(g_found_lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(g_found_lbl, LV_ALIGN_TOP_LEFT, SX(12), SY(8));
    lv_obj_t * fl2 = lv_label_create(g_found_box);
    lv_obj_set_style_text_font(fl2, SF(14), 0);
    lv_obj_set_style_text_color(fl2, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_label_set_text(fl2, tr("Gevonden bij de controle van vannacht.", "Found by tonight's check."));
    lv_obj_align(fl2, LV_ALIGN_TOP_LEFT, SX(12), SY(34));
    lv_obj_t * hb = ui_form_button(g_found_box, tr("Herstellen...", "Repair..."), 200, UI_FORM_BTN_DO, on_fix_open, NULL);
    lv_obj_set_height(hb, SY(46));
    lv_obj_align(hb, LV_ALIGN_RIGHT_MID, -SX(8), 0);
    lv_obj_add_event_cb(g_found_box, on_found_delete, LV_EVENT_DELETE, NULL);
    found_refresh();

    reload_and_render();
    return scr_root;
}

#ifdef SIM
/* Sim/test: daily samples derived from an hourly archive must equal the
 * logger's own daily archive. Run against a real hcb_rrd on 127.0.0.1:10080
 * (e.g. an ssh tunnel to a Toon): `toonui-sim rrddaily <logger> <hourly-rra>`. */
int stats_sim_daily_check(const char * logger, const char * hourly_rra) {
    static stats_series_t daily, derived;
    long now = (long)time(NULL);
    long from = now - 40 * 86400L;
    if (stats_fetch_range(logger, "10yrdays", from, now, 60, &daily) != 0) {
        /* no daily archive (water): just list what we derive */
        if (fetch_daily_from_hourly(logger, hourly_rra, now - 6 * 86400L, now, &derived) != 0) { printf("hourly fetch failed\n"); return 1; }
        for (int j = 0; j < derived.n; j++) printf("  %s/%s %.0f\n", derived.labels[j], derived.year2[j], derived.samples[j]);
        return 0;
    }
    if (fetch_daily_from_hourly(logger, hourly_rra, from, now, &derived) != 0) { printf("hourly fetch failed\n"); return 1; }
    int match = 0, diff = 0, missing = 0;
    for (int i = 0; i < daily.n; i++) {
        int found = 0;
        for (int j = 0; j < derived.n; j++) {
            if (strcmp(daily.labels[i], derived.labels[j]) != 0) continue;
            found = 1;
            if ((isnan(daily.samples[i]) && isnan(derived.samples[j])) ||
                fabs(daily.samples[i] - derived.samples[j]) < 0.5) match++;
            else { diff++; printf("  DIFF %s: daily %.0f derived %.0f\n", daily.labels[i], daily.samples[i], derived.samples[j]); }
            break;
        }
        if (!found) { missing++; printf("  MISSING in derived: %s (%.0f)\n", daily.labels[i], daily.samples[i]); }
    }
    if (daily.n && derived.n)
        printf("  first daily %s, first derived %s\n", daily.labels[0], derived.labels[0]);
    printf("daily archive %d samples, derived %d: %d equal, %d different, %d missing\n",
           daily.n, derived.n, match, diff, missing);
    if (daily.n)   printf("  last daily   %s = %.0f\n", daily.labels[daily.n - 1], daily.samples[daily.n - 1]);
    if (derived.n) printf("  last derived %s = %.0f\n", derived.labels[derived.n - 1], derived.samples[derived.n - 1]);
    return diff || missing;
}
#endif
