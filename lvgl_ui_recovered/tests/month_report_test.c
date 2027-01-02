/* Host test of month_report.c, the web page /maand (docs/BACKLOG.md 164), on a made-up house, clock and weather.
 *   make test-month-report          (MONTH_HTML=<folder>: keeps the pages, to look at) */
#include "../src/month_report.c"

settings_t settings;

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static long g_now;
time_t fake_time(time_t * t) { if (t) *t = g_now; return g_now; }
static int g_slept;                                     /* ms */
int fake_usleep(unsigned us) { g_slept += (int)(us / 1000); return 0; }

/* ---- the house ---- */
static double H_out;                                                                    /* > 0: this part of the solar power is delivered */
static int H_sun, H_no_out, H_water, H_fail, H_no_gas, H_first, H_gap0, H_gap1, H_new_meter, H_no_temp, H_busy;
static int wave(int day, int mod) { return (day * 7919 % 101) * mod / 101; }            /* the same every run */
static int H_frost;                                                                     /* a made-up November with frost */
static int temp_of(int day) {                                                           /* 0.1 degrees */
    static const short nov[30] = { 90, 100, 80, 70, 60, 50, 40, 60, 70, 50, 40, 50, 60, 50, 40, 60, 80, 90, 70, 50, 30, 20, 10, 0, -10, -20, -30, 0, 20, 40 };
    int n = day - dd_day(2026, 11, 1);
    if (H_frost && n >= 0 && n < 30) return nov[n];
    double y = cos((day - dd_day(2026, 1, 20)) / 365.25 * 2 * 3.14159265);
    return (int)(110 - 75 * y) + wave(day, 60) - 30 - (day >= dd_day(2026, 7, 1) ? 10 : 0);
}
static double gas_of(int day) {                                                         /* litres */
    int t = temp_of(day);
    double per = day < dd_day(2026, 7, 1) ? 42 : 33;                                    /* insulated in the summer of 2026 */
    return 500 + wave(day + 3, 200) + (t < 180 ? (180 - t) * per : 0);
}
static int H_sun_first;                                                                 /* the panels came this day */
static double sun_of(int day) {                                                         /* Wh */
    if (!H_sun || day < H_sun_first) return 0;
    double y = cos((day - dd_day(2026, 12, 21)) / 365.25 * 2 * 3.14159265);
    return (9000 - 8000 * y) * (0.3 + wave(day, 70) / 100.0);
}
static double out_of(int day) { return H_no_out ? 0 : H_out > 0 ? sun_of(day) * H_out : sun_of(day) * (day >= 20650 ? 0.6 : 0.7); }     /* from 16 July 2026 on more used at home */
static double in_of(int day)  { return 7000 + wave(day + 9, 5000) + (day % 7 == 2 ? 3000 : 0) - (H_sun ? sun_of(day) * 0.2 : 0); }
static double water_of(int day) { return 250 + wave(day + 1, 200); }

static double day_use(const char * s, int d) {
    if (!strcmp(s, "gas_quantity"))          return gas_of(d);
    if (!strcmp(s, "elec_quantity_nt"))      return in_of(d) * 0.6;
    if (!strcmp(s, "elec_quantity_lt"))      return in_of(d) * 0.4;
    if (!strcmp(s, "elec_quantity_nt_produ")) return out_of(d) * 0.7;
    if (!strcmp(s, "elec_quantity_lt_produ")) return out_of(d) * 0.3;
    if (!strcmp(s, "elec_solar_quantity"))   return sun_of(d);
    if (!strcmp(s, "water_quantity"))        return water_of(d);
    return NAN;
}
static double meter(const char * s, int d) {            /* the reading at the start of day d */
    double v = 1000000;
    int from = H_new_meter && d >= H_new_meter && strstr(s, "elec") ? H_new_meter : H_first;
    if (from == H_new_meter && H_new_meter) v = 0;
    for (int k = from; k < d; k++) v += day_use(s, k);
    return v;
}
static int n_reads;
int hist_read(const char * s, const char * res, long from, long to, int max, hist_pt_t * out, int flags) {
    CHECK(flags & HIST_SLOW, "%s read with short timeouts", s);
    n_reads++;
    if (H_fail) return HIST_EUNREACH;
    int water = !strcmp(s, "water_quantity");
    if (water && !H_water) return HIST_ENOSERIES;
    if (H_no_gas && !strcmp(s, "gas_quantity")) return HIST_ENOSERIES;
    if (!strcmp(s, "elec_solar_quantity") && !H_sun) return HIST_ENOSERIES;
    CHECK(!strcmp(res, water ? "10yrhours" : "10yrdays"), "%s in %s", s, res);
    int n = 0;
    long step = water ? 3600 : 86400;
    long now = g_now;
    CHECK((to - from) / step + 1 <= max, "%s: room for %d, asked %ld", s, max, (to - from) / step + 1);
    for (long ts = (from + step - 1) / step * step; ts <= to && n < max; ts += step) {
        int d = (int)(ts / DAY);
        out[n].ts = ts;
        out[n++].v = d < H_first || ts > now || (d >= H_gap0 && d < H_gap1) ? NAN : meter(s, d) + (ts % DAY ? 1 : 0);
    }
    return n;
}

/* ---- the weather ---- */
void daytemp_want(void) { }
void daytemp_get(daytemp_t * o, short * buf) {
    memset(o, 0, sizeof *o);
    snprintf(o->name, sizeof o->name, "De Bilt <test>");
    o->busy = H_busy;
    if (H_no_temp) return;
    o->state = DAYTEMP_OK;
    o->temps.first = dd_day(2020, 1, 1);
    o->temps.n = (int)(g_now / DAY) - o->temps.first;                                    /* up to yesterday */
    o->temps.t = buf;
    for (int i = 0; i < o->temps.n; i++) buf[i] = (short)temp_of(o->temps.first + i);
}

/* ---- the prices: D0 + the day of the month / 1000; P_* say how they come in ---- */
static int P_dyn_e, P_dyn_g, P_after, P_never, P_rough, P_asked, P_span = 31;                         /* P_after: ms until they are there */
int ep_dynamic(int com) { return com == EP_GAS ? P_dyn_g : P_dyn_e; }
int ep_dynamic_any(void) { return P_dyn_e || P_dyn_g; }
double ep_allin(int com, double m) { return com == EP_GAS ? m + 0.5 : m + 0.1; }
int ep_busy(void) { return !P_never && !P_rough && g_slept < P_after; }
void ep_request_days(int kind, const char * l1, const char * l2, long d0, long d1) {
    CHECK(kind == EP_K_GAS ? !strcmp(l1, "gas_quantity") && !l2 : kind == EP_K_ELEC && !strcmp(l1, "elec_quantity_nt") && !strcmp(l2, "elec_quantity_lt"), "request %d", kind);
    CHECK(d1 >= d0 && d1 - d0 < P_span && d1 < g_now / DAY, "request %ld..%ld", d0, d1);
    P_asked++;
}
static double market(int kind, long day) { int y, m, d; dd_date((int)day, &y, &m, &d); return (kind == EP_K_GAS ? 0.6 : 0.1) + d / 1000.0; }
int ep_day_market(int kind, long day, double * mk) {
    if (P_never || g_slept < P_after) return 0;
    *mk = market(kind, day);
    return P_rough ? 2 : 1;
}

/* ---- the nights: from day H_night_from on H_night_up W more ---- */
static int H_night_from, H_night_up;
int snight_until(void) { return H_sun ? 5 : 6; }
int snight_read(int from, int n, int until, short * w) {
    CHECK(until == (H_sun ? 5 : 6) && n >= 1 && n <= 31, "snight_read n %d", n);
    for (int i = 0; i < n; i++) w[i] = (short)(from >= H_first ? 120 + (from + i) % 5 + (H_night_from && from + i >= H_night_from ? H_night_up : 0) : NU_NONE);
    return 0;
}

/* ---- helpers ---- */
static void house(void) {
    H_out = 0;
    H_sun = H_no_out = H_water = H_fail = H_no_gas = H_gap0 = H_gap1 = H_new_meter = H_no_temp = H_busy = 0;
    P_dyn_e = P_dyn_g = P_after = P_never = P_rough = P_asked = 0;
    H_night_from = H_night_up = 0;
    H_first = dd_day(2024, 6, 1);
    memset(&settings, 0, sizeof settings);
    settings.language = LANG_NL;
    settings.rate_elec_kwh = 0.30f;
    settings.rate_gas_m3 = 1.35f;
    g_now = dd_day(2026, 12, 30) * DAY + 10 * 3600;
    g_slept = n_reads = 0;
}
static char * (*g_page)(const char *) = month_report_html;
static char * get(const char * q, const char * file) {
    g_slept = 0;
    char * h = g_page(q);
    CHECK(h != NULL, "no page for %s", q ? q : "-");
    if (!h) return strdup("");
    CHECK(strstr(h, "</html>") && !strstr(h, "nan") && !strstr(h, "inf") && !strstr(h, "(null)"), "%s: a broken page", file);
    const char * dir = getenv("MONTH_HTML");
    if (dir && file) {
        char p[300];
        snprintf(p, sizeof p, "%s/%s.html", dir, file);
        FILE * f = fopen(p, "w");
        if (f) { fputs(h, f); fclose(f); }
    }
    return h;
}
#define HAS(h, t)  CHECK(strstr(h, t) != NULL, "not on the page: %s", t)
#define HASNT(h, t) CHECK(strstr(h, t) == NULL, "should not be on the page: %s", t)
static double sum_of(double (*f)(int), int y, int m, int days) { double s = 0; for (int k = 0; k < days; k++) s += f(dd_day(y, m, 1) + k); return s / 1000; }
/* "name</td><td>value" as the table writes it */
static void has_row(const char * h, const char * name, double v, int dec, const char * unit) {
    char t[160];
    snprintf(t, sizeof t, "<td>%s</td><td>%s&nbsp;%s</td>", name, num(v, dec).s, unit);
    HAS(h, t);
}
static void has_eur(const char * h, const char * name, double v) {
    char t[160];
    snprintf(t, sizeof t, "<td>%s</td><td>&euro;&nbsp;%s</td>", name, num(v, 0).s);
    HAS(h, t);
}

/* ---- the year: /jaar ---- */
static double year_of(double (*f)(int), int y, int days) { return sum_of(f, y, 1, days); }
static void years(void) {
    char * h, t[300];
    g_page = year_report_html;
    P_span = 367;

    /* 2 January: last year, gas and electricity */
    house();
    g_now = dd_day(2027, 1, 2) * DAY + 14 * 3600;
    h = get(NULL, "jaar");
    HAS(h, "<h1>Jaaroverzicht 2026</h1>");
    HAS(h, "<th>2026</th><th>2025</th>");
    double g = year_of(gas_of, 2026, 365), g0 = year_of(gas_of, 2025, 365), e = year_of(in_of, 2026, 365);
    has_row(h, "Gas", g, 0, "m&sup3;");
    has_row(h, "Stroom", e, 0, "kWh");
    has_eur(h, "Kosten samen", g * 1.35f + e * 0.30f);
    snprintf(t, sizeof t, "<td>%s&nbsp;m&sup3;</td><td class=\"p\">&minus;%d%%</td></tr>", num(g0, 0).s, -pct_of(g, g0));
    HAS(h, t);
    HAS(h, "href=\"/jaar?j=2025\"");
    HAS(h, "class=\"btn\" href=\"/jaar?j=2027\"");
    HAS(h, "minder gas</b>.");
    HAS(h, "Gas per graaddag");
    HAS(h, "<b>122 W</b> in de nacht in december, een jaar eerder 122 W");
    HAS(h, "<th>1 januari 2026</th><th>1 januari 2027</th>");
    double r0 = meter("gas_quantity", dd_day(2026, 1, 1)) / 1000, r1 = meter("gas_quantity", dd_day(2027, 1, 1)) / 1000;
    snprintf(t, sizeof t, "<td>Gas</td><td>%s</td><td>%s&nbsp;m&sup3;</td><td>%s&nbsp;m&sup3;</td>", num(r0, 1).s, num(r1, 1).s, num(r1 - r0, 1).s);
    HAS(h, t);
    /* every month, and the months together are the year */
    double all = 0;
    for (int k = 1; k <= 12; k++) {
        double v = sum_of(gas_of, 2026, k, dd_day(k == 12 ? 2027 : 2026, k == 12 ? 1 : k + 1, 1) - dd_day(2026, k, 1));
        all += v;
        snprintf(t, sizeof t, "<a href=\"/maand?m=2026-%02d\">%s</a></td><td>%s&nbsp;m&sup3;</td>", k, month_name(k), num(v, 0).s);
        HAS(h, t);
        snprintf(t, sizeof t, "<title>%s: 2026 %s m&sup3;</title>", month_name(k), num(v, 0).s);
        HAS(h, t);
    }
    HAS(h, ">mrt</text>");
    CHECK(fabs(all - g) < 0.01, "months %f, year %f", all, g);
    HASNT(h, "zonnestroom"); HASNT(h, "Zonne"); HASNT(h, "Water"); HASNT(h, "http-equiv"); HASNT(h, "&nbsp;*");
    free(h);

    /* everything */
    house();
    g_now = dd_day(2027, 1, 2) * DAY + 14 * 3600;
    H_sun = H_water = 1;
    settings.water_offset_m3 = 500;
    h = get("j=2026", "jaar_alles");
    double in = year_of(in_of, 2026, 365), sun = year_of(sun_of, 2026, 365), back = year_of(out_of, 2026, 365);
    has_row(h, "Stroom van het net", in, 0, "kWh");
    has_row(h, "Zonnepanelen", sun, 0, "kWh");
    has_row(h, "Teruggeleverd", back, 0, "kWh");
    has_row(h, "In huis gebruikt", in + sun - back, 0, "kWh");
    has_row(h, "Zonnestroom zelf gebruikt", sun - back, 0, "kWh");
    has_row(h, "Water", year_of(water_of, 2026, 365), 1, "m&sup3;");
    snprintf(t, sizeof t, "Van je zonnestroom gebruikte je <b>%d%% zelf</b> (vorig jaar 30%%). Dat was %d%% van alle stroom in huis.</p>", pct_part(sun - back, sun), pct_part(sun - back, in + sun - back));
    HAS(h, t);
    snprintf(t, sizeof t, "<td>Water</td><td>%s</td><td>%s&nbsp;m&sup3;</td>", num(meter("water_quantity", dd_day(2026, 1, 1)) / 1000 + 500, 1).s, num(meter("water_quantity", dd_day(2027, 1, 1)) / 1000 + 500, 1).s);
    HAS(h, t);
    HAS(h, "<th>Gas</th><th>Van het net</th><th>Zon</th><th>Zelf gebruikt</th><th>Terug</th><th>Water</th><th>Kosten</th>");
    double mo = sum_of(sun_of, 2026, 6, 30) - sum_of(out_of, 2026, 6, 30);
    snprintf(t, sizeof t, "<title>juni: zelf gebruikt %s kWh</title>", num(mo, 0).s);
    HAS(h, t);
    HASNT(h, "&nbsp;*");
    free(h);

    /* panels and meter since August: the months that are known, with a * */
    H_first = dd_day(2026, 8, 1);
    h = get("j=2026", "jaar_eerste");
    double s5 = 0, b5 = 0;
    for (int d = dd_day(2026, 8, 1); d < dd_day(2027, 1, 1); d++) { s5 += sun_of(d) / 1000; b5 += out_of(d) / 1000; }
    snprintf(t, sizeof t, "<td>Zonnestroom zelf gebruikt</td><td>%s&nbsp;kWh&nbsp;*</td>", num(s5 - b5, 0).s);
    HAS(h, t);
    HAS(h, "* Niet van alle dagen");
    snprintf(t, sizeof t, "gebruikte je <b>%d%% zelf</b>.", pct_part(s5 - b5, s5));
    HAS(h, t);
    free(h);

    /* the panels came in May, the meter was there: the part used at home is of the months with panels only */
    house();
    g_now = dd_day(2027, 1, 2) * DAY + 14 * 3600;
    H_sun = 1;
    H_sun_first = dd_day(2026, 5, 1);
    h = get("j=2026", "jaar_panelen_in_mei");
    s5 = b5 = 0;
    for (int d = H_sun_first; d < dd_day(2027, 1, 1); d++) { s5 += sun_of(d) / 1000; b5 += out_of(d) / 1000; }
    snprintf(t, sizeof t, "gebruikte je <b>%d%% zelf</b>.", pct_part(s5 - b5, s5));
    HAS(h, t);
    free(h);
    H_sun_first = 0;

    /* the running year: up to yesterday, next to the same days */
    house();
    h = get("j=2026", "jaar_lopend");                       /* 30 December */
    HAS(h, "Tot en met 29 december, naast dezelfde dagen van 2025.");
    has_row(h, "Gas", year_of(gas_of, 2026, 363), 0, "m&sup3;");
    snprintf(t, sizeof t, "<td>%s&nbsp;m&sup3;</td><td class=\"p\">", num(year_of(gas_of, 2025, 363), 0).s);
    HAS(h, t);
    HAS(h, "class=\"btn off\" href=\"/jaar?j=2027\"");
    HAS(h, "in de nacht in november");
    free(h);
    g_now = dd_day(2026, 3, 12) * DAY + 3600;
    h = get("j=2026", "jaar_maart");
    HAS(h, "Tot en met 11 maart, naast dezelfde dagen van 2025.");
    has_row(h, "Gas", year_of(gas_of, 2026, 70), 0, "m&sup3;");
    HASNT(h, ">april</a>");
    free(h);
    g_now = dd_day(2027, 1, 1) * DAY + 3600;
    h = get("j=2027", NULL);
    HAS(h, "jaar is net begonnen");
    free(h);
    /* a leap year next to a normal one */
    g_now = dd_day(2025, 1, 5) * DAY;
    H_first = dd_day(2023, 1, 1);
    h = get(NULL, "jaar_2024");
    has_row(h, "Gas", year_of(gas_of, 2024, 366), 0, "m&sup3;");
    free(h);

    /* a dynamic contract: each day at its own price */
    house();
    g_now = dd_day(2027, 1, 2) * DAY + 14 * 3600;
    P_dyn_e = P_dyn_g = 1;
    P_after = 1200;
    double ce = 0;
    for (int d = dd_day(2026, 1, 1); d < dd_day(2027, 1, 1); d++) ce += in_of(d) / 1000 * (market(EP_K_ELEC, d) + 0.1);
    h = get(NULL, "jaar_dynamisch");
    CHECK(P_asked == 4, "asked %d", P_asked);
    has_eur(h, "Kosten stroom", ce);
    HAS(h, "per kWh, in 2025 &euro;&nbsp;");
    free(h);
    P_after = 60000;
    h = get("j=2026", NULL);
    HAS(h, "content=\"6;url=/jaar?j=2026&amp;w=1\"");
    HASNT(h, "Kosten stroom");
    free(h);
    h = get("j=2026&w=40", NULL);
    HASNT(h, "http-equiv");
    free(h);

    /* nothing there, not reachable, a query that means nothing, English */
    house();
    g_now = dd_day(2027, 1, 2) * DAY + 14 * 3600;
    h = get("j=2020", NULL);
    HAS(h, "geen meterstanden");
    free(h);
    H_fail = 1;
    n_reads = 0;
    h = get(NULL, NULL);
    HAS(h, "nu niet te lezen");
    CHECK(n_reads == 1, "%d reads", n_reads);
    free(h);
    H_fail = 0;
    static const char * const bad[] = { "", "j=", "j=2028", "j=-3", "j=<script>", "w=-4", "m=2026-03" };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) { h = get(bad[i], NULL); HAS(h, "Jaaroverzicht 2026"); HASNT(h, "<script"); free(h); }
    H_no_temp = H_no_gas = H_sun = 1;
    settings.language = LANG_EN;
    h = get(NULL, "jaar_english");
    HAS(h, "<h1>Yearly report 2026</h1>");
    HASNT(h, "Stroom"); HASNT(h, "gemiddeld"); HASNT(h, "maand "); HASNT(h, "<td>Gas</td>");
    free(h);
    g_page = month_report_html;
    P_span = 31;
}

int main(void) {
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    tzset();
    char * h, t[200];

    /* numbers */
    house();
    CHECK(!strcmp(num(1234567.4, 0).s, "1.234.567") && !strcmp(num(999.96, 1).s, "1.000,0") && !strcmp(num(-0.04, 1).s, "0,0") &&
          !strcmp(num(-1234.5, 1).s, "-1.234,5") && !strcmp(num(0.215, 3).s, "0,215"), "numbers %s %s", num(1234567.4, 0).s, num(-1234.5, 1).s);
    settings.language = LANG_EN;
    CHECK(!strcmp(num(1234.5, 1).s, "1,234.5"), "English %s", num(1234.5, 1).s);
    CHECK(nice_top(0) == 1 && nice_top(9.1) == 10 && nice_top(10) == 10 && nice_top(12) == 20 && nice_top(23) == 30 && fabs(nice_top(0.34) - 0.4) < 1e-9, "axis");

    /* gas and electricity, the last whole month */
    house();
    h = get(NULL, "gewoon");
    HAS(h, "<h1>Maandoverzicht november 2026</h1>");
    double g = sum_of(gas_of, 2026, 11, 30), e = sum_of(in_of, 2026, 11, 30), g0 = sum_of(gas_of, 2025, 11, 30);
    has_row(h, "Gas", g, 0, "m&sup3;");
    has_row(h, "Stroom", e, 0, "kWh");
    has_eur(h, "Kosten gas", g * 1.35f);
    has_eur(h, "Kosten stroom", e * 0.30f);
    has_eur(h, "Kosten samen", g * 1.35f + e * 0.30f);
    snprintf(t, sizeof t, "<td>%s&nbsp;m&sup3;</td><td class=\"p\">&minus;%d%%</td></tr>", num(g0, 0).s, -pct_of(g, g0));
    HAS(h, t);
    HAS(h, "tarieven die nu op je Toon staan. Zonder vaste kosten.");
    HAS(h, "kouder</b> dan vorig jaar");
    HASNT(h, "Teruglevering");
    HAS(h, "minder gas</b>.");
    HAS(h, "Gas per graaddag");
    HAS(h, "<b>122 W</b> in de nacht, in oktober 122 W, vorig jaar 122 W");
    HAS(h, "(KNMI De Bilt &lt;test&gt;)");
    HAS(h, "Standen van 1 uur in de nacht");
    HAS(h, "href=\"/maand?m=2026-10\"");
    HAS(h, "href=\"/maand?m=2026-12\"");
    HASNT(h, "Zonnepanelen");
    HASNT(h, "Teruggeleverd");
    HASNT(h, "Water");
    HASNT(h, "http-equiv");
    HASNT(h, "* Niet van alle");
    HASNT(h, "&nbsp;*");
    /* the readings and what is between them */
    double r0 = meter("gas_quantity", dd_day(2026, 11, 1)) / 1000, r1 = meter("gas_quantity", dd_day(2026, 12, 1)) / 1000;
    snprintf(t, sizeof t, "<td>Gas</td><td>%s</td><td>%s&nbsp;m&sup3;</td><td>%s&nbsp;m&sup3;</td>", num(r0, 1).s, num(r1, 1).s, num(r1 - r0, 1).s);
    HAS(h, t);
    CHECK(fabs(r1 - r0 - g) < 0.01, "readings %f, days %f", r1 - r0, g);
    HAS(h, "<th>1 november</th><th>1 december</th>");
    free(h);

    /* the standby use went up: how much, and the cost of a year */
    house();
    static const struct { int from, up; const char * nl; } N[] = {
        { 2026 * 100 + 3, 53, "vorig jaar 122 W<br>Dat is <b>53 W meer</b> dan vorig jaar. Blijft dat zo, dan kost het ongeveer <b>&euro;&nbsp;140 per jaar</b>.</td>" },
        { 2026 * 100 + 3, 25, "<b>25 W meer</b> dan vorig jaar" },
        { 2026 * 100 + 3, 24, NULL },                       /* too little */
        { 2026 * 100 + 3, -40, NULL } };                    /* it went down */
    for (int i = 0; i < 4; i++) {
        H_night_from = dd_day(N[i].from / 100, N[i].from % 100, 1); H_night_up = N[i].up;
        h = get(NULL, i ? NULL : "sluip");
        if (N[i].nl) HAS(h, N[i].nl); else HASNT(h, "W meer</b>");
        free(h);
    }
    H_night_from = dd_day(2026, 11, 1); H_night_up = 60;    /* since this month, and last year is not known */
    H_first = dd_day(2026, 2, 1);
    h = get(NULL, NULL);
    HAS(h, "Dat is <b>60 W meer</b> dan in oktober. Blijft");
    free(h);
    g_now = dd_day(2026, 12, 10) * DAY + 10 * 3600;         /* nine days of a month: too early to say */
    H_night_from = dd_day(2026, 12, 1);
    h = get("m=2026-12", NULL);
    HASNT(h, "W meer</b>");
    free(h);
    house();
    settings.language = LANG_EN;
    H_night_from = dd_day(2026, 3, 1); H_night_up = 53;
    h = get(NULL, NULL);
    HAS(h, "That is <b>53 W more</b> than last year. If it stays, it costs about <b>&euro;&nbsp;140 a year</b>.");
    free(h);
    /* gas for the weather: told from 5 % on */
    {
        mon_t mm[M_N]; memset(mm, 0, sizeof mm);
        for (int k = 0; k < M_N; k++) { for (int u = 0; u < U_N; u++) mm[k].sum[u] = NAN; mm[k].temp = mm[k].house = mm[k].own = NAN; }
        static const struct { double f; const char * t; } F[] = { { 0.49, "<b>6% less gas</b>" }, { 0.495, "<b>5% less gas</b>" }, { 0.50, "same amount of gas" }, { 0.54, "same amount of gas" }, { 0.55, "<b>6% more gas</b>" } };
        for (int i = 0; i < 5; i++) {
            sb_t sb; memset(&sb, 0, sizeof sb);
            mm[M_THIS].fig = F[i].f; mm[M_YEAR].fig = 0.521;
            in_short(&sb, mm);
            CHECK(sb.s && strstr(sb.s, F[i].t), "%.3f next to 0.521: %s", F[i].f, sb.s ? sb.s : "-");
            free(sb.s);
        }
    }

    /* frost: 0 degrees is a line of its own, and it is told where */
    house();
    H_frost = 1;
    h = get(NULL, "vorst");
    HAS(h, "class=\"gr ze\"");
    HAS(h, ">0&deg;</text>");
    HAS(h, ">-10&deg;</text>");
    HAS(h, ">10&deg;</text>");
    HAS(h, "<title>27 november: -3,0&deg;</title>");
    HAS(h, "gemiddeld <b>4,4&deg;</b> buiten");
    free(h);
    H_frost = 0;

    /* everything: solar panels, delivered back, water */
    house();
    H_sun = H_water = 1;
    settings.water_offset_m3 = 500;
    h = get("m=2026-09", "alles");
    double in = sum_of(in_of, 2026, 9, 30), sun = sum_of(sun_of, 2026, 9, 30), back = sum_of(out_of, 2026, 9, 30);
    has_row(h, "Stroom van het net", in, 0, "kWh");
    has_row(h, "Zonnepanelen", sun, 0, "kWh");
    has_row(h, "Teruggeleverd", back, 0, "kWh");
    has_row(h, "In huis gebruikt", in + sun - back, 0, "kWh");
    has_row(h, "Zonnestroom zelf gebruikt", sun - back, 0, "kWh");
    snprintf(t, sizeof t, "Van je zonnestroom gebruikte je <b>40%% zelf</b> (vorig jaar 30%%). Dat was %d%% van alle stroom in huis.</p>", pct_part(sun - back, in + sun - back));
    HAS(h, t);
    has_row(h, "Water", sum_of(water_of, 2026, 9, 30), 1, "m&sup3;");
    HAS(h, "en zonder wat je voor teruglevering krijgt");
    snprintf(t, sizeof t, "<td>Water</td><td>%s</td>", num(meter("water_quantity", dd_day(2026, 9, 1)) / 1000 + 500, 1).s);
    HAS(h, t);
    HAS(h, "Standen van 2 uur in de nacht");                /* summer time */
    free(h);
    h = get(NULL, "alles_nov");
    HAS(h, "<b>40% zelf</b>");
    free(h);
    H_no_out = 1;                                           /* a meter that does not tell what is delivered: no 100 % */
    h = get("m=2026-09", "geen_teruglevering");
    HAS(h, "Zonnepanelen");
    HASNT(h, "zelf gebruikt");
    HASNT(h, "zonnestroom");
    free(h);
    H_no_out = 0;
    static const struct { double out; int shown; } O[] = {
        { 1.0, 1 },                                         /* sun from 11 to 14, all use from 15 to 23: all of it delivered, 0 used at home */
        { 1.01, 1 },                                        /* two meters that differ a little */
        { 1.3, 0 } };                                       /* more delivered than made: panels that are not measured */
    for (int i = 0; i < 3; i++) {
        H_out = O[i].out;
        h = get("m=2026-09", "alles_terug");
        if (O[i].shown) { has_row(h, "Zonnestroom zelf gebruikt", 0, 0, "kWh"); HAS(h, "<b>0% zelf</b>"); HAS(h, "Dat was 0% van"); }
        else HASNT(h, "zelf gebruikt");
        free(h);
    }
    H_out = 0;
    H_first = dd_day(2026, 8, 1);                           /* panels and meter since the summer: this month without last year */
    h = get("m=2026-09", "eerste_jaar");
    HAS(h, "<b>40% zelf</b>. Dat was ");
    free(h);

    /* a dynamic contract: each day at its own price */
    house();
    P_dyn_e = P_dyn_g = 1;
    P_after = 1200;
    double ce = 0, cg = 0;
    for (int k = 0; k < 30; k++) {
        int d = dd_day(2026, 11, 1) + k;
        ce += in_of(d) / 1000 * (market(EP_K_ELEC, d) + 0.1);
        cg += gas_of(d) / 1000 * (market(EP_K_GAS, d) + 0.5);
    }
    h = get(NULL, "dynamisch");
    CHECK(P_asked == 6, "asked %d", P_asked);
    CHECK(g_slept >= 1200 && g_slept < 1500, "waited %d", g_slept);
    has_eur(h, "Kosten stroom", ce);
    has_eur(h, "Kosten gas", cg);
    snprintf(t, sizeof t, "<td>Stroomprijs</td><td>je betaalde gemiddeld <b>&euro;&nbsp;%s</b> per kWh, in oktober", num(ce / e, 3).s);
    HAS(h, t);
    HAS(h, "<td>Gasprijs</td>");
    HAS(h, "elke dag met de prijzen van die dag");
    HASNT(h, "http-equiv");
    free(h);
    /* only electricity is dynamic */
    P_dyn_g = 0;
    h = get(NULL, "dynamisch_stroom");
    has_eur(h, "Kosten stroom", ce);
    has_eur(h, "Kosten gas", g * 1.35f);
    HAS(h, "gas met je tarief van nu");
    HASNT(h, "<td>Gasprijs</td>");
    free(h);
    /* the prices take long: the page comes, and asks again; not for ever */
    P_after = 60000;
    h = get("m=2026-11", "dynamisch_wacht");
    CHECK(g_slept >= WAIT_MS && g_slept < WAIT_MS + 500, "waited %d", g_slept);
    HAS(h, "content=\"6;url=/maand?m=2026-11&amp;w=1\"");
    HAS(h, "prijzen worden nog opgehaald");
    HASNT(h, "Kosten stroom");
    has_row(h, "Stroom", e, 0, "kWh");
    free(h);
    h = get("m=2026-11&w=4", NULL);
    HAS(h, "&amp;w=5\"");
    free(h);
    h = get("m=2026-11&w=12", NULL);
    HASNT(h, "http-equiv");
    free(h);
    /* no prices at all: no long wait */
    P_after = 0;
    P_never = 1;
    h = get(NULL, "dynamisch_geen");
    CHECK(g_slept < 1000, "waited %d", g_slept);
    HASNT(h, "http-equiv");
    HASNT(h, "Kosten stroom");
    HAS(h, "prijzen zijn nu niet op te halen");
    free(h);
    /* the day's average only: that is what there is */
    P_never = 0;
    P_rough = 1;
    h = get(NULL, NULL);
    CHECK(g_slept < 1000, "waited %d", g_slept);
    has_eur(h, "Kosten stroom", ce);
    free(h);

    /* the running month: whole days, next to as many days of the others */
    house();
    h = get("m=2026-12", "lopend");
    HAS(h, "Tot en met 29 december");
    has_row(h, "Gas", sum_of(gas_of, 2026, 12, 29), 0, "m&sup3;");
    snprintf(t, sizeof t, "<td>%s&nbsp;m&sup3;</td><td class=\"p\">", num(sum_of(gas_of, 2025, 12, 29), 0).s);
    HAS(h, t);
    HAS(h, "class=\"btn off\"");
    HAS(h, "<th>30 december</th>");
    free(h);
    g_now = dd_day(2026, 12, 1) * DAY + 3600;
    h = get("m=2026-12", "net_begonnen");
    HAS(h, "net begonnen");
    free(h);

    /* January: the month before is in another year; a query that means nothing */
    house();
    g_now = dd_day(2027, 1, 1) * DAY + 8 * 3600;
    h = get(NULL, NULL);
    HAS(h, "Maandoverzicht december 2026");
    HAS(h, "href=\"/maand?m=2027-01\"");
    free(h);
    h = get("m=2026-01", "januari");
    HAS(h, "<th>december 2025</th>");
    HAS(h, "<th>januari 2025</th>");
    free(h);
    static const char * const bad[] = { "", "m=", "m=2027-02", "m=2026-13", "m=2026-0", "m=1999-01", "m=-5--3", "m=99999999999-1", "x=1&&m=<script>", "w=-4", "w=2-1" };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) { h = get(bad[i], NULL); HAS(h, "Maandoverzicht december 2026"); HASNT(h, "<script"); free(h); }

    /* no last year, no temperatures, electricity only */
    house();
    H_first = dd_day(2026, 9, 14);
    H_no_temp = H_no_gas = 1;
    h = get(NULL, "nieuw");
    HAS(h, "nog geen vergelijking met vorig jaar");
    has_row(h, "Stroom", e, 0, "kWh");
    HASNT(h, "<td>Gas</td>");
    HASNT(h, "Kosten gas");
    HASNT(h, "Kosten samen");
    HASNT(h, "<td>Weer</td>");
    free(h);
    h = get("m=2026-09", "halve_maand");                    /* the first readings halfway */
    HAS(h, "&nbsp;*</td>");
    HAS(h, "* Niet van alle dagen");
    free(h);
    h = get("m=2026-03", "niets");
    HAS(h, "geen meterstanden");
    free(h);

    /* the temperatures are still being fetched */
    house();
    H_no_temp = H_busy = 1;
    h = get(NULL, NULL);
    HAS(h, "http-equiv");
    HASNT(h, "prijzen worden");
    free(h);

    /* days without readings: spread, the total stays right */
    house();
    H_gap0 = dd_day(2026, 11, 8);
    H_gap1 = dd_day(2026, 11, 12);
    h = get(NULL, "gat");
    has_row(h, "Gas", g, 0, "m&sup3;");
    free(h);

    /* a new meter: the day of the change is lost, nothing negative or enormous */
    house();
    H_new_meter = dd_day(2026, 11, 15);
    h = get(NULL, "nieuwe_meter");
    has_row(h, "Stroom", e - in_of(H_new_meter - 1) / 1000, 0, "kWh");
    HAS(h, "&nbsp;kWh</td><td>&ndash;</td></tr>");
    free(h);

    /* the store cannot be reached (a client whose master is off): one try, no long wait */
    house();
    H_fail = 1;
    h = get(NULL, "onbereikbaar");
    HAS(h, "nu niet te lezen");
    CHECK(n_reads == 1, "%d reads", n_reads);
    free(h);

    /* English */
    house();
    H_sun = 1;
    P_dyn_e = 1;
    settings.language = LANG_EN;
    h = get(NULL, "english");
    HAS(h, "<h1>Monthly report November 2026</h1>");
    HAS(h, "Electricity from the grid");
    HAS(h, "less gas</b>.");
    HASNT(h, "Stroom");
    HASNT(h, "gemiddeld");
    HAS(h, "You used <b>40% of your solar power yourself</b> (last year 30%). That was ");
    HAS(h, "Solar power used yourself");
    free(h);

    years();
    printf("month_report: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
