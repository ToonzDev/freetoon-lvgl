/* Host test for wastecollection.c: a calendar file (.ics) becomes the dates on the screens, without the kinds that are
 * switched off (settings.waste_hidden). Made-up dates, relative to today. */
#include "../src/wastecollection.c"

settings_t settings;
int  http_fetch(const char * url, char * out, size_t n) { (void)url; (void)out; (void)n; return -1; }
int  bg_system(const char * cmd) { (void)cmd; return -1; }
void bg_thread_begin(int prio) { (void)prio; }

static int fails, checks;
#define CHECK(c, what) do { checks++; if (!(c)) { printf("FAIL: %s\n", what); fails++; } } while (0)

static char g_ics[40000];
static void ics(int in_days, const char * summary, const char * uid) {
    time_t t = time(NULL) + in_days * 86400L;
    struct tm tm; localtime_r(&t, &tm);
    char d[16]; strftime(d, sizeof d, "%Y%m%d", &tm);
    size_t n = strlen(g_ics);
    snprintf(g_ics + n, sizeof g_ics - n, "BEGIN:VEVENT\r\nUID:%s\r\nDTSTART;VALUE=DATE:%s\r\nSUMMARY:%s\r\nEND:VEVENT\r\n", uid, d, summary);
}
static int has_item(const char * l) { for (int i = 0; i < WASTE_TYPES; i++) if (!strcmp(waste_state.items[i].label, l)) return 1; return 0; }

int main(void) {
    ics(-3, "Oud papier", "a@x");
    ics(12, "Restafval", "b@x");
    ics(9, "Glas", "c@x");
    ics(5, "Plastic\\, metaal en drankpakken", "2026-34-pmd");       /* the short name comes from the UID */
    ics(3, "Groente\\, fruit", "e@x");
    ics(3, "Groente\\, fruit", "e2@x");                              /* twice in the file */
    ics(10, "Groente\\, fruit", "f@x");
    ics(20, "Oud papier  ", "g@x");                                  /* a fifth kind, spaces behind it */
    CHECK(parse_ics(g_ics) == 0, "the calendar is read");
    CHECK(waste_state.event_count == 6, "six pickups to come: not the past one, not the double one");
    CHECK(!strcmp(waste_state.events[0].label, "Groente, fruit") && !strcmp(waste_state.events[1].label, "PMD"), "sorted by date, names cleaned up");
    CHECK(!strcmp(waste_state.items[0].label, "Groente, fruit") && has_item("PMD") && has_item("Glas") && !has_item("Oud papier") && has_item("Restafval"),
          "the four kinds that come first; the fifth does not fit");
    waste_kind_row_t k[WASTE_KINDS_MAX];
    CHECK(waste_kinds(k, WASTE_KINDS_MAX) == 5, "the settings window lists all five");

    waste_kind_set("Glas", 0);
    CHECK(!has_item("Glas") && has_item("Oud papier") && waste_state.event_count == 5, "Glas off: gone, and there is room for Oud papier");
    CHECK(!waste_kind_on("Glas") && waste_kind_on("PMD"), "only Glas is off");
    CHECK(waste_kinds(k, WASTE_KINDS_MAX) == 5, "Glas stays in the settings window");
    CHECK(parse_ics(g_ics) == 0 && !has_item("Glas"), "the next fetch: still off");
    ics(1, "Kerstbomen", "h@x");
    CHECK(parse_ics(g_ics) == 0 && !strcmp(waste_state.items[0].label, "Kerstbomen"), "a new kind is on by itself");
    waste_pickup_t p[4];
    waste_kind_set("Groente, fruit", 0);
    CHECK(waste_next_n_windowed(365, p, 4) == 4 && !strcmp(p[0].labels, "Kerstbomen") && !strcmp(p[1].labels, "PMD"), "the tile skips what is off");
    waste_kind_set("Groente, fruit", 1); waste_kind_set("Glas", 1);
    CHECK(!settings.waste_hidden[0] && waste_state.event_count == 7, "all on: everything is back");

    int gen = waste_kinds_gen();
    CHECK(parse_ics("BEGIN:VEVENT\nDTSTART:20200101\nSUMMARY:Glas\nEND:VEVENT\n") == -1 && waste_state.event_count == 7 && gen == waste_kinds_gen(),
          "a calendar of a past year: a failed fetch, the dates from before stay");

    /* a client Toon without a calendar: the main Toon's dates are not touched by a switch */
    s_raw_n = 0;
    snprintf(waste_state.items[0].label, sizeof waste_state.items[0].label, "Van de hoofd-Toon");
    waste_kind_set("Glas", 0);
    CHECK(!strcmp(waste_state.items[0].label, "Van de hoofd-Toon"), "no calendar of its own: the main Toon's dates stay");

    /* a whole year of a busy calendar: more than the list of the Afval screen holds */
    g_ics[0] = 0; settings.waste_hidden[0] = 0;
    for (int d = 1; d <= 200; d++) ics(d, d % 2 ? "GFT" : "Restafval", "i@x");
    ics(300, "Kerstbomen", "j@x");
    CHECK(parse_ics(g_ics) == 0 && waste_state.event_count == WASTE_MAX_EVENTS, "the list stops at its size");
    CHECK(has_item("Kerstbomen"), "a kind that comes late in the year is still found");
    waste_kind_set("GFT", 0);
    CHECK(waste_state.event_count == 101, "with GFT off all the others fit");

    printf(fails ? "waste_calendar: %d failed\n" : "waste_calendar: %d checks ok\n", fails ? fails : checks);
    return fails != 0;
}
