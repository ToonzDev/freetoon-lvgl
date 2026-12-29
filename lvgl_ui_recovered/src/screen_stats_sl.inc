/*
 * Statistieken > Elektriciteit > Sluipverbruik: what the house uses while everybody sleeps (docs/BACKLOG.md 153). Part of
 * screen_stats.c, next to Per graaddag (screen_stats_dd.inc), whose third button, "?" and message it shares. The
 * numbers come from stats_night.c.
 *
 *   Dagen -> "Nachten"   30 bars, one per night, with a dashed line at what is normal; the arrows go back 30 nights
 *   Dit jaar             January to December, next to the year before it in grey; the arrows go back a year
 *   the other periods    greyed
 *
 * Left: the last night (or the average), what it costs in a year, what is normal, and the difference in colour.
 */
#define SL_NIGHTS 30
static int        g_sl = 0;                     /* chosen; stays when you look at another metric in between */
static snight_t   g_slv;
static unsigned   g_sl_seen;
static int        g_sl_line = NU_NONE;          /* the dashed line, W */
static int        g_sl_first;                   /* the night of the first bar, a day number */
static int        g_sl_year;

static int sl_mode(void) { return g_sl && selected_metric == 0; }

static void sl_set(int on) {
    if (g_sl == on) return;
    g_sl = on;
    g_time_offset = 0;
    if (on && selected_period != PERIOD_THISYEAR) selected_period = PERIOD_DAYS;
}

static const char * sl_help_text(void) {
    return tr("Wat je huis gebruikt als iedereen slaapt: koelkast, modem en stand-by. FreeToon neemt het zuinigste uur "
              "tussen 0 en 6 uur. De lijn is wat normaal is voor jouw huis.\n"
              "Laad je 's nachts een auto, of heb je een warmtepomp of thuisbatterij, dan klopt het minder.",
              "What your house uses while everybody sleeps: fridge, modem and standby. FreeToon takes the lowest hour "
              "between 0:00 and 6:00. The line is what is normal for your house.\n"
              "With a car that charges at night, a heat pump or a home battery it is less exact.");
}

/* ---- what is on the screen ---- */
static int sl_year_of(int day) { int y, m, d; dd_date(day, &y, &m, &d); return y; }
static int sl_pages(void) {                     /* how far back the arrows can go */
    if (!g_slv.oldest) return 0;
    return selected_period == PERIOD_THISYEAR ? sl_year_of(g_slv.last) - sl_year_of(g_slv.oldest)
                                              : (g_slv.last - g_slv.oldest) / SL_NIGHTS;
}

static void sl_day_txt(char * o, size_t n, int day) {       /* "24 dec" */
    int y, m, d;
    dd_date(day, &y, &m, &d);
    snprintf(o, n, "%d %s", d, i18n_month_short(m - 1));
}

static void sl_tooltip(int b, char * buf, size_t sz) {
    nu_nights_t t = snight_nights(&g_slv);
    char day[24], w[2][24];
    if (selected_period == PERIOD_DAYS) {
        int v = nu_get(&t, g_sl_first + b);
        sl_day_txt(day, sizeof day, g_sl_first + b);
        if (v == NU_NONE) snprintf(w[0], sizeof w[0], "%s", tr("geen meting", "no reading"));
        else              snprintf(w[0], sizeof w[0], "%d W", v);
        snprintf(buf, sz, tr("Nacht voor %s\n%s", "Night before %s\n%s"), day, w[0]);
        return;
    }
    for (int k = 0; k < 2; k++) {
        int v = nu_month(&t, g_sl_year - k, b + 1, g_slv.last);
        if (v == NU_NONE) snprintf(w[k], sizeof w[k], "--"); else snprintf(w[k], sizeof w[k], "%d W", v);
    }
    snprintf(buf, sz, "%s %d: %s\n%s %d: %s", i18n_month_short(b), g_sl_year, w[0], i18n_month_short(b), g_sl_year - 1, w[1]);
}

/* Over the empty chart: why there is nothing to see. NULL = there is. */
static const char * sl_message(void) {
    int need_all = selected_period == PERIOD_THISYEAR || g_time_offset < 0 || !g_slv.oldest;
    if (!g_slv.done || (need_all && !g_slv.all))
        return g_slv.failed ? tr("De stroomgeschiedenis is nu niet te lezen.", "The electricity history cannot be read now.")
                            : tr("Berekenen...", "Working it out...");
    if (g_slv.oldest) return NULL;
    if (g_slv.still > 10) return tr("De meter staat 's nachts stil. Dat hoort zo bij een thuisbatterij.",
                                    "The meter stands still at night. With a home battery that is as it should be.");
    return tr("Er zijn nog geen nachten gemeten.", "No nights have been measured yet.");
}

/* EUR per kWh: the fixed rate; with a dynamic contract the average of the last four weeks, all in (standby use runs day
 * and night, so every hour counts the same). */
static double sl_rate(void) {
    if (!ep_dynamic(EP_ELEC)) return settings.rate_elec_kwh;
    long today = (long)time(NULL) / 86400;
    ep_request_days(EP_K_AVG_E, NULL, NULL, today - 28, today - 1);
    double sum = 0, mk;
    int n = 0;
    for (long d = today - 28; d < today; d++) if (ep_day_market(EP_K_AVG_E, d, &mk)) { sum += mk; n++; }
    return n ? ep_allin(EP_ELEC, sum / n) : settings.rate_elec_kwh;
}

/* ---- the texts on the left ---- */
typedef enum { SL_GOOD, SL_BAD, SL_PLAIN } sl_col_t;
static void sl_left(int w, const char * caption, const char * ref, sl_col_t col, const char * line) {
    lv_label_set_text(lbl_metric_name, tr("Sluipverbruik", "Standby use"));
    lv_obj_clear_flag(lbl_metric_name, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(lbl_unit, caption);
    if (w == NU_NONE) lv_label_set_text(lbl_value, "--"); else lv_label_set_text_fmt(lbl_value, "%d W", w);

    int light = settings.home_light_mode, l = 0;
    char txt[256] = "";
    double rate = sl_rate();
    if (w != NU_NONE && rate > 0)
        l = snprintf(txt, sizeof txt, tr("Ongeveer € %.0f per jaar\n", "About € %.0f a year\n"), w * 8.76 * rate);
    if (ref[0]) l += snprintf(txt + l, sizeof txt - (size_t)l, "%s\n", ref);
    /* this line must not wrap: LVGL loses text where a recoloured word breaks off */
    unsigned c = col == SL_GOOD ? (light ? 0x15803d : 0x4ade80) : col == SL_BAD ? (light ? 0xb45309 : 0xfbbf24) : THEME_TEXT_HI & 0xffffff;
    if (line[0]) snprintf(txt + l, sizeof txt - (size_t)l, "#%06x %s#", c, line);
    lv_obj_set_style_text_color(lbl_legend, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_label_set_text(lbl_legend, txt);
}

/* "6% minder" / "Zoals normaal" for a difference that counts from `from` % on */
static sl_col_t sl_diff(char * o, size_t n, int pct, int from, const char * same) {
    if (pct >= from)  { snprintf(o, n, tr("%d%% meer", "%d%% more"), pct); return SL_BAD; }
    if (pct <= -from) { snprintf(o, n, tr("%d%% minder", "%d%% less"), -pct); return SL_GOOD; }
    snprintf(o, n, "%s", same);
    return SL_PLAIN;
}

static void sl_left_night(const nu_nights_t * t) {          /* the newest page: about the last night */
    nu_state_t s;
    char ref[48] = "", line[64] = "", day[24];
    sl_col_t col = SL_PLAIN;
    nu_judge(t, g_slv.last, &s);
    g_sl_line = s.normal;
    if (s.normal != NU_NONE) snprintf(ref, sizeof ref, tr("Normaal: %d W", "Normal: %d W"), s.normal);
    switch (s.kind) {
        case NU_NEW:  snprintf(line, sizeof line, "%s", tr("Normaal: na 3 weken", "Normal: after 3 weeks")); break;
        case NU_LESS: snprintf(line, sizeof line, tr("%d%% minder", "%d%% less"), -s.pct); col = SL_GOOD; break;
        case NU_MORE:
            col = SL_BAD;
            sl_day_txt(day, sizeof day, s.since);
            if (s.since < g_slv.last) snprintf(line, sizeof line, tr("%d%% meer, sinds %s", "%d%% more, since %s"), s.pct, day);
            else                      snprintf(line, sizeof line, tr("%d%% meer", "%d%% more"), s.pct);
            break;
        case NU_LASTING:
            col = SL_BAD;
            snprintf(line, sizeof line, tr("%d%% meer, al weken", "%d%% more, for weeks"), s.pct);
            break;
        default: snprintf(line, sizeof line, "%s", s.now == NU_NONE ? tr("Geen meting vannacht", "No reading last night") : tr("Zoals normaal", "As usual")); break;
    }
    sl_left(s.now, tr("Afgelopen nacht", "Last night"), ref, col, line);
}

static void sl_left_before(const nu_nights_t * t) {         /* an older page: the 30 nights together */
    int w = nu_median(t, g_sl_first, g_sl_first + SL_NIGHTS, 5, NULL), normal = nu_normal(t, g_sl_first, 1);
    char ref[48] = "", line[64] = "";
    sl_col_t col = SL_PLAIN;
    g_sl_line = normal;
    if (normal != NU_NONE) snprintf(ref, sizeof ref, tr("Daarvoor: %d W", "Before it: %d W"), normal);
    if (w != NU_NONE && normal != NU_NONE) col = sl_diff(line, sizeof line, nu_pct(w, normal), 10, tr("Ongeveer gelijk", "About the same"));
    sl_left(w, tr("Gemiddeld", "Average"), ref, col, line);
}

static void sl_left_year(const nu_nights_t * t) {
    int before, w = nu_year(t, g_sl_year, g_slv.last, &before);
    char cap[48], ref[48] = "", line[64] = "";
    sl_col_t col = SL_PLAIN;
    if (g_time_offset == 0) snprintf(cap, sizeof cap, "%s", tr("Gemiddeld dit jaar", "Average this year"));
    else                    snprintf(cap, sizeof cap, tr("Gemiddeld in %d", "Average in %d"), g_sl_year);
    if (before != NU_NONE) {
        if (g_time_offset == 0) snprintf(ref, sizeof ref, tr("Vorig jaar: %d W", "Last year: %d W"), before);
        else                    snprintf(ref, sizeof ref, "%d: %d W", g_sl_year - 1, before);
        if (w != NU_NONE) col = sl_diff(line, sizeof line, nu_pct(w, before), 4, tr("Ongeveer gelijk", "About the same"));
    }
    sl_left(w, cap, ref, col, line);
}

/* ---- the chart ---- */
static int sl_top(int hi) {                     /* the ceiling, W: four whole steps */
    static const int step[] = { 5, 10, 15, 20, 25, 30, 40, 50, 75, 100, 125, 150, 200, 250, 300, 400, 500, 750, 1000, 1500, 2000, 2500, 5000 };
    for (unsigned i = 0; i < sizeof step / sizeof step[0]; i++) if (hi * 21 <= step[i] * 80) return step[i] * 4;
    return hi + hi / 10;
}

/* The dashed line over the bars, also over the gaps between them. */
static void on_sl_line_draw(lv_event_t * e) {
    if (!sl_mode() || selected_period != PERIOD_DAYS || g_sl_line == NU_NONE || g_bar_count <= 0) return;
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_hex(settings.home_light_mode ? 0x1e293b : 0xffffff);
    d.width = 2;
    d.dash_width = 8;
    d.dash_gap = 5;
    lv_coord_t y = chart_value_y((lv_coord_t)(g_sl_line * g_y_scale));
    lv_point_t a = { (lv_coord_t)(chart->coords.x1 + SX(8)), y }, b = { (lv_coord_t)(chart->coords.x2 - SX(8)), y };
    lv_draw_line(lv_event_get_draw_ctx(e), &d, &a, &b);
}

static void sl_nav(void) {
    int can[2] = { -g_time_offset < sl_pages(), g_time_offset < 0 };
    lv_obj_t * b[2] = { btn_nav_prev, btn_nav_next };
    for (int i = 0; i < 2; i++) {
        if (!b[i]) continue;
        lv_obj_clear_flag(b[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_opa(b[i], can[i] ? LV_OPA_COVER : LV_OPA_30, 0);
        if (can[i]) lv_obj_add_flag(b[i], LV_OBJ_FLAG_CLICKABLE); else lv_obj_clear_flag(b[i], LV_OBJ_FLAG_CLICKABLE);
    }
}

static void sl_render(void) {
    snight_want(1);
    g_sl_seen = snight_version();
    snight_get(&g_slv);
    if (g_slv.all && -g_time_offset > sl_pages()) g_time_offset = -sl_pages();
    const char * msg = sl_message();
    int pair = selected_period == PERIOD_THISYEAR;
    uint32_t col = metrics[0].color;
    nu_nights_t t = snight_nights(&g_slv);
    g_sl_line = NU_NONE;
    g_sl_first = g_slv.last - SL_NIGHTS * (1 - g_time_offset) + 1;
    g_sl_year = g_slv.last ? sl_year_of(g_slv.last) + g_time_offset : 0;

    line_button_sync();
    if (g_curve) lv_obj_add_flag(g_curve, LV_OBJ_FLAG_HIDDEN);
    if (btn_plug_next) lv_obj_add_flag(btn_plug_next, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(chart, LV_OBJ_FLAG_HIDDEN);
    mode_buttons_style();
    chart_pair(pair, col);

    int hi = 0;
    g_bar_count = msg ? 0 : pair ? 12 : SL_NIGHTS;
    int val[SL_NIGHTS], prev[SL_NIGHTS];
    for (int i = 0; i < g_bar_count; i++) {
        val[i]  = pair ? nu_month(&t, g_sl_year, i + 1, g_slv.last) : nu_get(&t, g_sl_first + i);
        prev[i] = pair ? nu_month(&t, g_sl_year - 1, i + 1, g_slv.last) : NU_NONE;
        if (val[i] > hi) hi = val[i];
        if (prev[i] > hi) hi = prev[i];
        g_bar_val[i] = val[i] == NU_NONE ? 0 : val[i];
        if (pair) snprintf(g_bar_label[i], sizeof g_bar_label[0], "%.7s", i18n_month_short(i));
        else {                                  /* "24-12": "24 dec" would wrap on a Toon 1 */
            int y, m, d;
            dd_date(g_sl_first + i, &y, &m, &d);
            snprintf(g_bar_label[i], sizeof g_bar_label[0], "%02d-%02d", d % 100, m % 100);
        }
    }

    char range[128] = "";
    if (msg) {
        sl_left(NU_NONE, "", "", SL_PLAIN, "");
        lv_label_set_text(lbl_unit, "");
    } else if (pair) {
        sl_left_year(&t);
        int two = 0;
        for (int i = 0; i < 12; i++) two |= prev[i] != NU_NONE;
        if (two) snprintf(range, sizeof range, tr("#%06x %d#  t.o.v.  #%06x %d#", "#%06x %d#  vs  #%06x %d#"), key_col_cur(), g_sl_year, key_col_prev(), g_sl_year - 1);
        else     snprintf(range, sizeof range, "#%06x %d#", key_col_cur(), g_sl_year);
    } else {
        if (g_time_offset == 0) sl_left_night(&t); else sl_left_before(&t);
        char a[24], b[24];
        sl_day_txt(a, sizeof a, g_sl_first);
        sl_day_txt(b, sizeof b, g_sl_first + SL_NIGHTS - 1);
        int l = g_time_offset == 0 ? snprintf(range, sizeof range, "%s", tr("Afgelopen 30 nachten", "Last 30 nights"))
                                   : snprintf(range, sizeof range, tr("%s t/m %s", "%s to %s"), a, b);
        if (g_sl_line != NU_NONE) snprintf(range + l, sizeof range - (size_t)l, "%s", tr("   (lijn = normaal)", "   (line = normal)"));
    }
    if (g_sl_line > hi) hi = g_sl_line;

    int top = sl_top(hi > 0 ? hi : 100);
    g_y_scale = top <= 3000 ? 10 : 1;           /* LVGL counts in 16 bits */
    g_y_min_s = 0;
    g_y_max_s = (lv_coord_t)(top * g_y_scale);
    int pc = g_bar_count < 2 ? 2 : g_bar_count;
    lv_chart_set_point_count(chart, (uint16_t)pc);
    lv_chart_set_range(chart, LV_CHART_AXIS_PRIMARY_Y, 0, g_y_max_s);
    #define SL_PT(v) ((lv_coord_t)((v) == NU_NONE ? LV_CHART_POINT_NONE : (v) * g_y_scale))
    for (int i = 0; i < pc; i++) {
        int in = i < g_bar_count;
        cs->y_points[i] = !in ? LV_CHART_POINT_NONE : SL_PT(pair ? prev[i] : val[i]);
        if (g_cs_cur) g_cs_cur->y_points[i] = !in ? LV_CHART_POINT_NONE : SL_PT(val[i]);
    }
    lv_chart_refresh(chart);
    place_x_labels();
    lv_label_set_recolor(lbl_nav_range, true);
    lv_label_set_text(lbl_nav_range, range);
    sl_nav();
    if (msg) chart_message(msg);
}

/* Every second: ask on, and draw again when there is something new. */
static void sl_tick(void) {
    if (!scr_root || lv_scr_act() != scr_root || !sl_mode()) return;
    snight_want(1);
    if (snight_version() != g_sl_seen) reload_and_render();
}

/* From the message in Berichten: Statistieken with this view open. */
void screen_stats_open_night(void) {
    selected_metric = 0;
    selected_period = PERIOD_DAYS;
    g_time_offset = 0;
    g_sl = 1;
    lv_obj_t * s = screen_stats_create();
    for (int i = 0; i < N_METRIC; i++) style_metric_tab(i, i == selected_metric);
    if (lv_scr_act() != s) ui_push(s);
}

#ifdef SIM
/* `stats_sl...` in the simulator: the view on a made-up house (stats_night.h); kind NULL = plain Statistieken. */
void stats_sim_night(const char * kind, int year, int back) {
    snight_sim(kind);
    g_sl = kind != NULL;
    selected_metric = 0;
    selected_period = !kind ? PERIOD_NOW : year ? PERIOD_THISYEAR : PERIOD_DAYS;
    g_time_offset = -back;
    if (scr_root) for (int i = 0; i < N_METRIC; i++) style_metric_tab(i, i == selected_metric);
}
/* `night-test`: what to tap (0..9) and what to read (10..) */
lv_obj_t * stats_sim_obj(int what, int i) {
    switch (what) {
        case 0:  return btn_mode_dd;
        case 1:  return i < N_PERIOD ? tab_period_btns[i] : NULL;
        case 2:  return i < N_METRIC ? tab_metric_btns[i] : NULL;
        case 3:  return btn_dd_help;
        case 4:  return i ? btn_nav_next : btn_nav_prev;
        case 5:  return i ? btn_mode_euro : btn_mode_uom;
        case 6:  return chart;
        case 7:  return g_dd_dlg;
        case 8:  return i ? btn_rate_gas : btn_rate_elec;
        case 10: return lbl_value;
        case 11: return lbl_unit;
        case 12: return lbl_legend;
        case 13: return lbl_nav_range;
        case 14: return lbl_dd_msg;
        case 15: return s_tooltip_box && !lv_obj_has_flag(s_tooltip_box, LV_OBJ_FLAG_HIDDEN) ? s_tooltip_lbl : NULL;
        case 16: return lbl_metric_name;
        default: return NULL;
    }
}
int stats_sim_period(void) { return (int)selected_period; }
int stats_sim_bar(int b, int * x, int * y) {            /* the foot of a bar on the screen, also of one without a reading; how many there are */
    lv_point_t p;
    if (b >= g_bar_count) return g_bar_count;
    lv_obj_update_layout(chart);
    bar_point(b, &p);
    *x = chart->coords.x1 + p.x;
    *y = chart->coords.y2 - SY(20);
    return g_bar_count;
}
#endif
