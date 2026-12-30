/* Host test of meteradapter.c: what a flow notify does to "Verbruik nu" (docs/BACKLOG.md 166).
 *   make test-meter-notify */
#include "../src/meteradapter.c"

settings_t settings;
static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const char * g_answer;           /* happ_pwrusage; NULL = it does not answer */
static int n_asked;
int http_fetch_to(const char * url, char * out, size_t sz, int secs) {
    (void)secs;
    CHECK(strstr(url, "GetCurrentUsage") != NULL, "%s", url);
    n_asked++;
    if (!g_answer) return -1;
    snprintf(out, sz, "%s", g_answer);
    return 0;
}
int  zwave_own_driver(void) { return 0; }
int  ma_has_usage(const char * u) { (void)u; return 0; }
int  meteradapter_own_start(void) { return 0; }
void canonical_state_notify(uint32_t e) { (void)e; }
int  hist_delta(const char * s, const char * r, long a, long b, double * d, double * l, int f) { (void)s; (void)r; (void)a; (void)b; (void)d; (void)l; (void)f; return 0; }

#define USE(v, p) "{\"result\":\"ok\",\n\"powerUsage\": {\"value\":" v ",\"avgValue\":" v "},\n\"powerProduction\": {\"value\":" p ",\"avgValue\":" p "},\n\"gasUsage\": {\"value\":null,\"avgValue\":null}\n}"

/* the watchdog's second: 1 = it asked */
static int second(void) { int n = n_asked; if (poke_due((long)time(NULL))) probe_happ_pwrusage(); return n_asked - n; }
static void later(int s) { g_asked_at -= s; }

int main(void) {
    settings.energy_source = ENERGY_SRC_ADAPTER;
    g_answer = USE("250", "0");
    CHECK(!second(), "asked without a notify");
    meteradapter_on_notify(0);                          /* the channel of the other tariff */
    CHECK(second() && meter_state.power_w == 250 && meter_state.connected, "%.0f W", meter_state.power_w);
    for (int i = 0; i < 20; i++) {                      /* plugs of 6 W and the empty channel, one after the other */
        meteradapter_on_notify(i & 1 ? 6 : 0);
        CHECK(meter_state.power_w == 250, "the notify came through: %.0f W", meter_state.power_w);
        second();
        CHECK(meter_state.power_w == 250, "%.0f W", meter_state.power_w);
    }
    CHECK(n_asked <= 2, "asked %d times within a second or two", n_asked);
    g_answer = USE("1450", "0");                        /* the kettle: there two seconds later */
    later(2);
    CHECK(second() && meter_state.power_w == 1450, "%.0f W", meter_state.power_w);
    CHECK(!second(), "asked again without news");
    g_answer = USE("0", "620");                         /* delivering back */
    later(2);
    meteradapter_on_notify(NAN);                        /* a meter reading */
    CHECK(second() && meter_state.power_w == -620, "%.0f W", meter_state.power_w);
    /* no meter on the adapter, only a plug: that plug is not the house */
    g_answer = USE("null", "null");
    meter_state.power_w = 0; meter_state.connected = 0; later(100);
    meteradapter_on_notify(35);
    second();
    CHECK(!meter_state.connected && meter_state.power_w == 0, "a plug became the house: %.0f W", meter_state.power_w);
    /* happ_pwrusage does not answer: then the notify, as before */
    g_answer = NULL;
    later(2);
    meteradapter_on_notify(240);
    CHECK(second() == 1, "not asked");
    meteradapter_on_notify(240);
    CHECK(meter_state.connected && meter_state.power_w == 240, "%.0f W", meter_state.power_w);
    g_answer = USE("260", "0");                         /* and back */
    later(3);
    second();
    meteradapter_on_notify(0);
    CHECK(meter_state.power_w == 260, "%.0f W", meter_state.power_w);
    /* another source, or a client: not our business */
    int n = n_asked;
    settings.energy_source = ENERGY_SRC_HOMEWIZARD; later(9);
    meteradapter_on_notify(5);
    CHECK(!second() && n_asked == n && meter_state.power_w == 260, "another source: asked, or %.0f W", meter_state.power_w);
    settings.energy_source = ENERGY_SRC_ADAPTER; settings.client_mode = 1;
    CHECK(!second(), "a client asked");
    printf("meter_notify: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
