/* Host test of month_note.c: the message that the monthly report is ready (docs/BACKLOG.md 191), on a made-up clock and history.
 *   make test-month-note          (and test-month-note-tsan) */
#include "../src/month_note.c"
#include <stdlib.h>
#include <unistd.h>

settings_t settings;
static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static long g_now;
time_t fake_time(time_t * t) { if (t) *t = g_now; return g_now; }
static void at(int y, int m, int d, int hh, int mm) {
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    tm.tm_year = y - 1900; tm.tm_mon = m - 1; tm.tm_mday = d; tm.tm_hour = hh; tm.tm_min = mm; tm.tm_isdst = -1;
    g_now = (long)mktime(&tm);
}
void bg_thread_begin(int prio) { (void)prio; }
static lv_timer_cb_t g_tick;
lv_timer_t * lv_timer_create(lv_timer_cb_t cb, uint32_t ms, void * ud) { (void)ms; (void)ud; g_tick = cb; return (lv_timer_t *)&g_tick; }
static int  n_shown, n_cleared, n_saved, n_read, H_days = 31, H_ym, H_refuse;
static char g_msg[256], H_ip[40] = "192.168.1.20";
int  notify_show(const char * type, const char * sub, const char * text) {
    if (H_refuse) return -1;
    n_shown += !strcmp(type, "energy") && !strcmp(sub, "month_report"); snprintf(g_msg, sizeof g_msg, "%s", text); return 0;
}
int  notify_clear(const char * type, const char * sub) { (void)type; n_cleared += !strcmp(sub, "month_report"); return 0; }
void settings_save(void) { n_saved++; }
void ft_lan_ip(char * out, size_t n) { snprintf(out, n, "%s", H_ip); }
int month_report_days(int y, int m) { __atomic_add_fetch(&n_read, 1, __ATOMIC_SEQ_CST); __atomic_store_n(&H_ym, y * 100 + m, __ATOMIC_SEQ_CST); return __atomic_load_n(&H_days, __ATOMIC_SEQ_CST); }

static void minutes(int n) {
    for (; n > 0; n--) {
        g_tick(NULL);
        for (int i = 0; i < 2000; i++) {
            pthread_mutex_lock(&g_mtx); int busy = g_busy; pthread_mutex_unlock(&g_mtx);
            if (!busy) break;
            usleep(1000);
        }
        g_now += 60;
    }
}

int main(void) {
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1); tzset();
    char url[2][80];
    settings.month_note = 1;
    month_note_start();
    at(2027, 2, 1, 7, 30);
    minutes(29);
    CHECK(!n_shown && !n_read, "before eight: nothing is read");
    minutes(5);
    CHECK(n_shown == 1 && H_ym == 202701 && settings.month_told == 202701 && n_saved == 1, "the 1st at eight: shown %d, month %d", n_shown, H_ym);
    CHECK(strstr(g_msg, "maandoverzicht van januari staat klaar") && strstr(g_msg, "http://192.168.1.20:10081/maand ") && !strstr(g_msg, "jaar"), "%s", g_msg);
    CHECK(month_note_urls(g_msg, url) == 1 && !strcmp(url[0], "http://192.168.1.20:10081/maand"), "its address: %s", url[0]);
    minutes(600);
    CHECK(n_shown == 1 && n_read == 1, "only once");
    at(2027, 3, 8, 9, 0); minutes(10);
    CHECK(n_shown == 1, "the second week: too late");
    at(2027, 4, 7, 22, 0); minutes(3);
    CHECK(n_shown == 2 && settings.month_told == 202703, "a Toon that comes on at the end of the first week");

    settings.language = LANG_EN;
    at(2028, 1, 1, 8, 0); minutes(3);
    CHECK(n_shown == 3 && settings.month_told == 202712 && strstr(g_msg, "monthly report of December and your yearly report of 2027 are ready"), "January: the year too: %s", g_msg);
    CHECK(month_note_urls(g_msg, url) == 2 && strstr(url[0], "/maand") && !strcmp(url[1], "http://192.168.1.20:10081/jaar"), "two addresses");
    settings.language = LANG_NL;
    { char t[256]; month_note_text(2027, 12, "192.168.178.123", t, sizeof t); CHECK(strlen(t) < 230 && strstr(t, "/jaar in een browser."), "the longest text fits (%d)", (int)strlen(t)); }
    CHECK(month_note_urls("no address", url) == 0 && month_note_urls("open http://<toon>:10081/maand in", url) == 0 && month_note_urls("http://a", url) == 1, "odd texts");

    /* no history, a history that does not answer, no network, a message that is refused */
    __atomic_store_n(&H_days, 9, __ATOMIC_SEQ_CST);
    at(2028, 2, 1, 9, 0); minutes(20);
    CHECK(n_shown == 3 && settings.month_told == 202801, "too few days: no message, and not asked again");
    __atomic_store_n(&H_days, -1, __ATOMIC_SEQ_CST); int r = n_read;
    at(2028, 3, 1, 9, 0); minutes(25);
    CHECK(n_shown == 3 && settings.month_told == 202801 && n_read - r >= 2 && n_read - r <= 4, "no answer: again after ten minutes (%d times in 25)", n_read - r);
    __atomic_store_n(&H_days, 29, __ATOMIC_SEQ_CST); minutes(15);
    CHECK(n_shown == 4 && settings.month_told == 202802, "and then it comes");
    H_ip[0] = 0; at(2028, 4, 1, 9, 0); minutes(15);
    CHECK(n_shown == 4 && settings.month_told == 202802, "no network: it waits");
    snprintf(H_ip, sizeof H_ip, "192.168.1.20"); H_refuse = 1; minutes(15);
    CHECK(settings.month_told == 202802, "the message could not be made: it waits");
    H_refuse = 0; minutes(25);
    CHECK(n_shown == 5 && settings.month_told == 202803, "and it comes");

    settings.month_note = 0; at(2028, 5, 1, 9, 0); minutes(5); CHECK(n_shown == 5, "switched off");
    settings.month_note = 1; settings.client_mode = 1; minutes(5); CHECK(n_shown == 5, "a client: its master tells it");
    settings.client_mode = 0; at(1970, 1, 1, 9, 0); minutes(5); CHECK(n_shown == 5, "the clock is not set yet");
    month_note_clear(); CHECK(n_cleared == 1, "the switch goes off: the message goes");

    pthread_mutex_lock(&g_mtx); pthread_mutex_unlock(&g_mtx);
    printf("month_note: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
