/*
 * Statistieken > Gas > Per graaddag: gas use with the weather taken out (docs/DEGREE-DAYS-PLAN.md). Part of
 * screen_stats.c: it draws with that screen's chart, tabs and labels. The numbers come from stats_degday.c.
 *
 *   Dit jaar -> "Deze winter"   October to April, last winter (grey) next to this one; the arrows go back a winter
 *   Jaren    -> "Winters"       one bar per winter; the running one is transparent
 *   the other periods           greyed: a day or a week says too little
 *
 * Left: the figure so far, last winter's over the same dates, and what the difference is worth.
 */
static int        g_dd = 0;                     /* chosen; stays when you look at another metric in between */
static sdd_t      g_ddv;
static unsigned   g_dd_seen;
static lv_obj_t * btn_mode_dd = NULL, * btn_dd_help = NULL, * lbl_dd_msg = NULL, * g_dd_dlg = NULL;

static int dd_mode(void) { return g_dd && selected_metric == 2; }
static int sl_mode(void);                       /* Sluipverbruik, screen_stats_sl.inc */
static const char * sl_help_text(void);
static void sl_set(int on);

static void dd_set(int on) {
    if (g_dd == on) return;
    g_dd = on;
    g_time_offset = 0;
    if (on && selected_period != PERIOD_YEARS) selected_period = PERIOD_THISYEAR;
}

/* Verbruik, Euro, and Per graaddag or Sluipverbruik: the chosen one blue. The letters follow: white on light grey was not to be read. */
static void mode_buttons_style(void) {
    lv_obj_t * b[3] = { btn_mode_uom, btn_mode_euro, btn_mode_dd };
    int sel = dd_mode() || sl_mode() ? 2 : settings.stats_show_euro ? 1 : 0;
    for (int i = 0; i < 3; i++) {
        if (!b[i]) continue;
        lv_obj_set_style_bg_color(b[i], lv_color_hex(i == sel ? THEME_ACCENT_BLUE : THEME_BTN_BG), 0);
        lv_obj_t * l = lv_obj_get_child(b[i], 0);
        if (l) lv_obj_set_style_text_color(l, lv_color_hex(i == sel ? 0xffffff : THEME_TEXT_HI), 0);
    }
}

/* ---- the explanation ---- */
static void on_dd_help_delete(lv_event_t * e) { (void)e; g_dd_dlg = NULL; }
static void dd_help_close(void) { if (g_dd_dlg) lv_obj_del(g_dd_dlg); }
static void on_dd_help(lv_event_t * e) {
    (void)e;
    if (g_dd_dlg || !scr_root) return;
    hide_tooltip();
    g_dd_dlg = ui_form_dialog(scr_root, sl_mode() ? tr("Sluipverbruik", "Standby use") : tr("Gas per graaddag", "Gas per degree day"),
        sl_mode() ? sl_help_text() :
        tr("Hoeveel gas je huis gebruikt voor elke graad dat het buiten kouder is dan 18°, per dag. Zo telt een koude "
           "of zachte winter niet mee, en zie je of je huis echt zuiniger is geworden. Lager is zuiniger.\n"
           "Warm water en koken zijn eraf gehaald. Zon, wind en een week weg maken ook verschil: kijk naar de hele "
           "winter, niet naar losse maanden.",
           "How much gas your house uses for every degree it is colder than 18° outside, per day. So a cold or mild "
           "winter does not count, and you see whether your house really does better. Lower is better.\n"
           "Hot water and cooking are taken off. Sun, wind and a week away matter too: look at the whole winter, not "
           "at single months."),
        NULL, tr("Sluiten", "Close"), 0, NULL, NULL);
    lv_obj_add_event_cb(g_dd_dlg, on_dd_help_delete, LV_EVENT_DELETE, NULL);
}

static void on_mode_dd_click(lv_event_t * e) {
    (void)e;
    if (selected_metric == 0) sl_set(1); else dd_set(1);
    reload_and_render();
}

/* ---- the widgets ---- */
static void dd_create(void) {
    btn_mode_dd = lv_btn_create(scr_root);
    lv_obj_set_size(btn_mode_dd, SX(215), SY(32));
    lv_obj_set_pos(btn_mode_dd, SX(30), SY(403));
    lv_obj_set_style_radius(btn_mode_dd, 6, 0);
    lv_obj_add_event_cb(btn_mode_dd, on_mode_dd_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(btn_mode_dd);
    lv_label_set_text(l, "");                   /* dd_layout() */
    lv_obj_set_style_text_font(l, SF(15), 0);
    lv_obj_center(l);

    btn_dd_help = lv_btn_create(scr_root);
    lv_obj_set_size(btn_dd_help, SY(36), SY(36));
    lv_obj_set_pos(btn_dd_help, SX(245) - SY(36), SY(314));
    lv_obj_set_style_radius(btn_dd_help, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(btn_dd_help, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_ext_click_area(btn_dd_help, 10);
    lv_obj_add_event_cb(btn_dd_help, on_dd_help, LV_EVENT_CLICKED, NULL);
    l = lv_label_create(btn_dd_help);
    lv_label_set_text(l, "?");
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(l);

    lbl_dd_msg = NULL;                          /* made over the chart when there is something to say */
}

/* Everything this view and Sluipverbruik (screen_stats_sl.inc) move or rename, for whatever is chosen now. */
static void dd_layout(void) {
    int gas = selected_metric == 2, elec = selected_metric == 0, dd = dd_mode(), sl = sl_mode(), on = dd || sl;
    #define DD_SHOW(o, yes) do { if (o) { if (yes) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); } } while (0)
    DD_SHOW(btn_mode_dd, gas || elec);
    lv_label_set_text(lv_obj_get_child(btn_mode_dd, 0), gas ? tr("Per graaddag", "Per degree day") : tr("Sluipverbruik", "Standby use"));
    DD_SHOW(btn_dd_help, on);
    /* the third button takes the place of the other rate; the view itself has no use for rates */
    DD_SHOW(lbl_rates_title, !on);
    DD_SHOW(btn_rate_elec, !gas && !on);
    DD_SHOW(btn_rate_gas, !elec && !on);
    lv_obj_set_y(lbl_rates_title, SY(gas || elec ? 441 : 403));
    lv_obj_set_y(btn_rate_elec, SY(elec ? 462 : 424));
    lv_obj_set_y(btn_rate_gas, SY(462));
    lv_obj_set_width(lbl_metric_name, SX(on ? 250 : 170));
    lv_label_set_recolor(lbl_legend, on);
    lv_obj_set_y(lbl_legend, SY(on ? 442 : 500));
    lv_obj_set_width(lbl_legend, SX(dd ? 260 : 285));
    if (lbl_dd_msg) lv_obj_add_flag(lbl_dd_msg, LV_OBJ_FLAG_HIDDEN);
    g_dd_running = -1;
    static const int tabs[3] = { PERIOD_THISYEAR, PERIOD_YEARS, PERIOD_DAYS };
    const char * txt[3] = { dd ? tr("Deze winter", "This winter") : tr("Dit jaar", "This year"),
                            dd ? tr("Winters", "Winters") : tr("Jaren", "Years"),
                            sl ? tr("Nachten", "Nights") : tr("Dagen", "Days") };
    for (int i = 0; i < 3; i++) {
        lv_obj_t * l = tab_period_btns[tabs[i]] ? lv_obj_get_child(tab_period_btns[tabs[i]], 0) : NULL;
        if (!l) continue;
        lv_label_set_text(l, txt[i]);
        lv_obj_set_style_text_font(l, SF(dd ? 15 : 17), 0);      /* "Deze winter" on a Toon 1 */
    }
    for (int i = 0; i < N_PERIOD; i++) style_period_tab(i, i == (int)selected_period);
    mode_buttons_style();
}

/* ---- texts ---- */
static void dd_fmt(char * o, size_t n, double v) { snprintf(o, n, v < 0.1 ? "%.3f m³" : "%.2f m³", v); }
static void dd_day_txt(char * o, size_t n, int upto) {      /* the last day that counts: "25 dec" */
    int y, m, d;
    dd_date(upto - 1, &y, &m, &d);
    snprintf(o, n, "%d %s", d, i18n_month_short(m - 1));
}
static const sdd_winter_t * dd_shown(void) {
    int i = g_ddv.n - 1 + (selected_period == PERIOD_YEARS ? 0 : g_time_offset);
    return i >= 0 && i < g_ddv.n ? &g_ddv.w[i] : NULL;
}

static void dd_tooltip(int b, char * buf, size_t sz) {
    char a[24], p[24];
    if (selected_period == PERIOD_YEARS) {
        if (b >= g_ddv.n) { buf[0] = 0; return; }
        const sdd_winter_t * w = &g_ddv.w[b];
        if (isnan(w->fig)) snprintf(a, sizeof a, "--"); else dd_fmt(a, sizeof a, w->fig);
        int l = snprintf(buf, sz, "%d/%02d • %s", w->year, (w->year + 1) % 100, a);
        if (w->running) {
            dd_day_txt(p, sizeof p, w->upto);
            l += snprintf(buf + l, sz - (size_t)l, tr(" (t/m %s)", " (to %s)"), p);
        }
        snprintf(buf + l, sz - (size_t)l, tr("\n%.0f m³ gas, %.0f graaddagen", "\n%.0f m³ gas, %.0f degree days"), w->gas, w->gd);
        return;
    }
    const sdd_winter_t * w = dd_shown();
    if (!w || b >= DD_WINTER_MONTHS) { buf[0] = 0; return; }
    int y = w->year + (b >= 3);
    if (isnan(w->month[b]))  snprintf(a, sizeof a, "--"); else dd_fmt(a, sizeof a, w->month[b]);
    if (isnan(w->before[b])) snprintf(p, sizeof p, "--"); else dd_fmt(p, sizeof p, w->before[b]);
    snprintf(buf, sz, "%s %d: %s\n%s %d: %s", g_bar_label[b], y, a, g_bar_label[b], y - 1, p);
}

/* Over the empty chart: why there is nothing to see. NULL = there is. */
static const char * dd_message(void) {
    if (!g_ddv.temps) switch (g_ddv.temp_state) {
        case DAYTEMP_NO_PLACE: return tr("Stel eerst je plaats in bij Instellingen > Weer.", "First set your place in Settings > Weather.");
        case DAYTEMP_TOO_FAR:  return tr("Er is geen KNMI-station binnen 75 km van je plaats.", "There is no KNMI station within 75 km of your place.");
        case DAYTEMP_FAILED:   return tr("De temperaturen ophalen lukt nu niet. De Toon probeert het steeds opnieuw.",
                                         "The temperatures cannot be fetched now. The Toon keeps trying.");
        default:               return tr("Temperaturen ophalen...", "Fetching the temperatures...");
    }
    if (!g_ddv.done) return g_ddv.failed ? tr("De gasgeschiedenis is nu niet te lezen.", "The gas history cannot be read now.")
                                         : tr("Berekenen...", "Working it out...");
    if (!g_ddv.gas)  return tr("Deze Toon heeft geen gasgeschiedenis.", "This Toon has no gas history.");
    if (!g_ddv.n)    return tr("Er zijn nog te weinig koude dagen gemeten.", "Too few cold days have been measured yet.");
    return NULL;
}

static void dd_left(const sdd_winter_t * w) {
    lv_label_set_text(lbl_metric_name, tr("Gas per graaddag", "Gas per degree day"));
    lv_obj_clear_flag(lbl_metric_name, LV_OBJ_FLAG_HIDDEN);
    if (!w) {
        lv_label_set_text(lbl_unit, "");
        lv_label_set_text(lbl_value, "--");
        lv_label_set_text(lbl_legend, "");
        return;
    }
    char v[24], day[24], txt[320];
    dd_day_txt(day, sizeof day, w->upto);
    lv_label_set_text_fmt(lbl_unit, tr("Okt t/m %s", "Oct to %s"), w->running ? day : i18n_month_short(3));
    if (isnan(w->fig)) snprintf(v, sizeof v, "--"); else dd_fmt(v, sizeof v, w->fig);
    lv_label_set_text(lbl_value, v);

    int light = settings.home_light_mode, l = 0;
    /* the coloured line must not wrap: LVGL loses text where a recoloured word breaks off (Toon 1: 195 px) */
    unsigned good = light ? 0x15803d : 0x4ade80, bad = light ? 0xb45309 : 0xfbbf24, hi = THEME_TEXT_HI & 0xffffff;
    if (!isnan(w->fig_before) && w->cmp != DD_CMP_NONE) {
        dd_fmt(v, sizeof v, w->fig_before);
        l = snprintf(txt, sizeof txt, w->running ? tr("Vorige winter: %s\n(zelfde dagen)\n", "Last winter: %s\n(same days)\n")
                                                 : tr("De winter ervoor: %s\n", "The winter before: %s\n"), v);
    }
    switch (w->cmp) {
        case DD_CMP_LESS:  l += snprintf(txt + l, sizeof txt - (size_t)l, tr("#%06x %.0f%% zuiniger#", "#%06x %.0f%% less gas#"), good, -w->pct); break;
        case DD_CMP_MORE:  l += snprintf(txt + l, sizeof txt - (size_t)l, tr("#%06x %.0f%% minder zuinig#", "#%06x %.0f%% more gas#"), bad, w->pct); break;
        case DD_CMP_SAME:  l += snprintf(txt + l, sizeof txt - (size_t)l, tr("#%06x Ongeveer gelijk#", "#%06x About the same#"), hi); break;
        case DD_CMP_SHORT: l += snprintf(txt + l, sizeof txt - (size_t)l, tr("#%06x Vergelijken kan na 8 weken#", "#%06x Comparing takes 8 weeks#"), hi); break;
        default:           l += snprintf(txt + l, sizeof txt - (size_t)l, "%s", tr("Nog geen vorige winter", "No winter before it yet")); break;
    }
    snprintf(txt + l, sizeof txt - (size_t)l, "\nKNMI: %s", g_ddv.station);
    lv_obj_set_style_text_color(lbl_legend, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_label_set_text(lbl_legend, txt);
}

/* ---- the chart ---- */
static double dd_top(double hi) {               /* the ceiling: four steps that read well in two decimals */
    static const double step[] = { .01, .02, .03, .05, .1, .15, .2, .25, .3, .5, 1, 2, 5, 10, 25 };
    for (unsigned i = 0; i < sizeof step / sizeof step[0]; i++) if (hi * 1.05 <= step[i] * 4) return step[i] * 4;
    return calculate_nice_top(hi);
}

static void dd_nav(void) {
    int winters = selected_period == PERIOD_YEARS;
    lv_obj_t * b[2] = { btn_nav_prev, btn_nav_next };
    int can[2] = { g_ddv.n - 1 + g_time_offset > 0, g_time_offset < 0 };
    for (int i = 0; i < 2; i++) {
        if (!b[i]) continue;
        DD_SHOW(b[i], !winters);
        lv_obj_set_style_opa(b[i], can[i] ? LV_OPA_COVER : LV_OPA_30, 0);
        if (can[i]) lv_obj_add_flag(b[i], LV_OBJ_FLAG_CLICKABLE); else lv_obj_clear_flag(b[i], LV_OBJ_FLAG_CLICKABLE);
    }
}

/* The second row of bars, as in "Dit jaar" (see the x_points note in reload_and_render): grey before, colour now. */
static void chart_pair(int pair, uint32_t col) {
    if (pair && !g_cs_cur) {
        g_cs_cur = lv_chart_add_series(chart, lv_color_hex(col), LV_CHART_AXIS_PRIMARY_Y);
        if (g_cs_cur) { g_cs_cur->x_points = NULL; g_cs_cur->x_ext_buf_assigned = 0; }
    } else if (!pair && g_cs_cur) {
        lv_chart_remove_series(chart, g_cs_cur);
        g_cs_cur = NULL;
    }
    if (g_cs_cur) lv_chart_set_series_color(chart, g_cs_cur, lv_color_hex(col));
    lv_chart_set_series_color(chart, cs, lv_color_hex(pair ? YR_PREV_COLOR : col));
    g_yr_cm = -1;                               /* no forecast bars */
    g_exp_have = 0;
    g_unit_wh = 0;
}

/* A text over the empty chart. */
static void chart_message(const char * msg) {
    if (!lbl_dd_msg) {
        lbl_dd_msg = lv_label_create(scr_root);
        lv_obj_set_style_text_font(lbl_dd_msg, SF(18), 0);
        lv_obj_set_style_text_align(lbl_dd_msg, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(lbl_dd_msg, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(lbl_dd_msg, SX(500));
        lv_obj_set_style_bg_opa(lbl_dd_msg, LV_OPA_COVER, 0);      /* no grid lines through it */
        lv_obj_set_style_pad_ver(lbl_dd_msg, SY(8), 0);
    }
    lv_obj_set_style_bg_color(lbl_dd_msg, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_text_color(lbl_dd_msg, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_text(lbl_dd_msg, msg);
    lv_obj_align_to(lbl_dd_msg, chart, LV_ALIGN_CENTER, SX(10), 0);
    lv_obj_clear_flag(lbl_dd_msg, LV_OBJ_FLAG_HIDDEN);
}

static void dd_render(void) {
    sdd_want();
    g_dd_seen = sdd_version();
    sdd_get(&g_ddv);
    if (g_time_offset < 1 - g_ddv.n) g_time_offset = g_ddv.n ? 1 - g_ddv.n : 0;
    const char * msg = dd_message();
    const sdd_winter_t * w = msg ? NULL : dd_shown();
    int pair = selected_period == PERIOD_THISYEAR;
    uint32_t col = metrics[2].color;

    line_button_sync();
    if (g_curve) lv_obj_add_flag(g_curve, LV_OBJ_FLAG_HIDDEN);
    if (btn_plug_next) lv_obj_add_flag(btn_plug_next, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(chart, LV_OBJ_FLAG_HIDDEN);
    mode_buttons_style();
    chart_pair(pair, col);

    double val[SDD_MAX], prev[SDD_MAX], hi = 0;
    g_bar_count = !w ? 0 : pair ? DD_WINTER_MONTHS : g_ddv.n;
    for (int i = 0; i < g_bar_count; i++) {
        val[i]  = pair ? w->month[i] : g_ddv.w[i].fig;
        prev[i] = pair ? w->before[i] : NAN;
        if (!isnan(val[i]) && val[i] > hi) hi = val[i];
        if (!isnan(prev[i]) && prev[i] > hi) hi = prev[i];
        g_bar_val[i] = isnan(val[i]) ? 0 : val[i];
        if (pair) snprintf(g_bar_label[i], sizeof g_bar_label[0], "%.7s", i18n_month_short((9 + i) % 12));
        else      snprintf(g_bar_label[i], sizeof g_bar_label[0], "%02d/%02d", g_ddv.w[i].year % 100, (g_ddv.w[i].year + 1) % 100);
        if (!pair && g_ddv.w[i].running) g_dd_running = i;
    }
    double top = dd_top(hi > 0 ? hi : 0.3);
    g_y_scale = top < 0.4 ? 1000 : 100;         /* small bars keep their height */
    g_y_min_s = 0;
    g_y_max_s = (lv_coord_t)(top * g_y_scale + 0.5);
    int pc = g_bar_count < 2 ? 2 : g_bar_count;
    lv_chart_set_point_count(chart, (uint16_t)pc);
    lv_chart_set_range(chart, LV_CHART_AXIS_PRIMARY_Y, 0, g_y_max_s);
    #define DD_PT(v) ((lv_coord_t)(isnan(v) ? LV_CHART_POINT_NONE : (lv_coord_t)((v) * g_y_scale + 0.5)))
    for (int i = 0; i < pc; i++) {
        int in = i < g_bar_count;
        cs->y_points[i] = !in ? LV_CHART_POINT_NONE : DD_PT(pair ? prev[i] : val[i]);
        if (g_cs_cur) g_cs_cur->y_points[i] = !in ? LV_CHART_POINT_NONE : DD_PT(val[i]);
    }
    lv_chart_refresh(chart);
    place_x_labels();

    char range[128] = "";
    int two = 0;                                /* is there a winter before it at all? */
    for (int i = 0; pair && i < g_bar_count; i++) two |= !isnan(prev[i]);
    if (w && pair && !two)
        snprintf(range, sizeof range, "#%06x Winter %d/%02d#", key_col_cur(), w->year, (w->year + 1) % 100);
    else if (w && pair)
        snprintf(range, sizeof range, tr("#%06x Winter %d/%02d#  t.o.v.  #%06x %d/%02d#", "#%06x Winter %d/%02d#  vs  #%06x %d/%02d#"),
                 key_col_cur(), w->year, (w->year + 1) % 100,
                 key_col_prev(), w->year - 1, w->year % 100);
    else if (w) {
        char day[24];
        dd_day_txt(day, sizeof day, w->upto);
        int l = snprintf(range, sizeof range, "%s", tr("Oktober t/m april", "October to April"));
        if (w->running) snprintf(range + l, sizeof range - (size_t)l, tr("   (transparant = t/m %s)", "   (transparent = to %s)"), day);
    }
    lv_label_set_recolor(lbl_nav_range, true);
    lv_label_set_text(lbl_nav_range, range);
    dd_nav();
    dd_left(w);

    if (msg) chart_message(msg);
}

/* Every second: ask on, and draw again when there is something new. */
static void dd_tick(void) {
    if (!scr_root || lv_scr_act() != scr_root || !dd_mode()) return;
    sdd_want();
    if (sdd_version() != g_dd_seen) reload_and_render();
}

#ifdef SIM
/* `stats_dd...` in the simulator: the view on a made-up house (stats_degday.h); kind NULL = plain Statistieken. */
void stats_sim_degday(const char * kind, int winters, int back) {
    sdd_sim(kind);
    g_dd = kind != NULL;
    selected_metric = kind ? 2 : 0;
    selected_period = !kind ? PERIOD_NOW : winters ? PERIOD_YEARS : PERIOD_THISYEAR;
    g_time_offset = -back;
    if (scr_root) for (int i = 0; i < N_METRIC; i++) style_metric_tab(i, i == selected_metric);
}
#endif
