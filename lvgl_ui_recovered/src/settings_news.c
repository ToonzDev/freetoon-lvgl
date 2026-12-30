/*
 * settings_news.c - Settings window "Nieuwslezer" (RSS feeds for the ticker and the news screen).
 * Built on ui_form (STYLEGUIDE section 9, "Nieuwslezer").
 *
 * Tab Feeds: a list with one row per feed (a switch to show or hide it, a pencil, a bin) and, under the list, a dashed
 * row with "Feed toevoegen...". The list scrolls inside the card when there are more feeds than fit; the dashed row
 * stays in view. Tab Snelheid ticker: a slider with nine stops and a preview of the ticker.
 *
 * "Feed toevoegen" is a window of its own: the address, a few well known feeds and Terug / Test / Toevoegen. Toevoegen
 * on an address that was not tested yet tests it first, in a popup (testing, works, failed). The test runs on a thread.
 *
 * There is no on / off switch for the news: the feeds are read as soon as one feed is shown (settings.news_enabled
 * follows the list), and the ticker is on the home screen when the tile Nieuwsticker is. A Toon where the old switch
 * was off has feeds without a '#' and news_enabled 0: every feed then shows as off, and the first one switched on is on alone.
 */
#include "screens.h"
#include "strutil.h"
#include "settings.h"
#include "display.h"
#include "theme.h"
#include "i18n.h"
#include "news.h"
#include "ui_form.h"
#include "ui_style.h"
#include "ui_page.h"
#include "ui_lazy.h"
#include "settings_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <pthread.h>

#define FEEDS_MAX_SHOWN NEWS_MAX_FEEDS         /* the fetcher reads at most this many feeds */
#define FEEDS_READ_MAX  16                     /* lines read from the setting, so a longer list is never cut by a rewrite */
#define SPEED_STOPS     9                      /* 30, 45 ... 150 px/s */

/* ---- the feeds in settings.news_rss_url (one URL per line, a '#' in front hides it) ---- */
typedef struct { char url[300]; int off; } feed_t;

static int feeds_read(feed_t * f, int max) {
    char tmp[sizeof settings.news_rss_url];
    snprintf(tmp, sizeof tmp, "%s", settings.news_rss_url);
    int n = 0; char * sv = NULL;
    for (char * u = strtok_r(tmp, "\n", &sv); u && n < max; u = strtok_r(NULL, "\n", &sv)) {
        while (*u == ' ' || *u == '\t' || *u == '\r') u++;
        if (!*u) continue;
        int off = (*u == '#');
        if (off) { u++; while (*u == ' ') u++; }
        size_t len = strlen(u);
        while (len > 0 && (u[len - 1] == ' ' || u[len - 1] == '\r' || u[len - 1] == '\t')) len--;
        if (!len) continue;
        if (len >= sizeof f[n].url) len = sizeof f[n].url - 1;
        memcpy(f[n].url, u, len); f[n].url[len] = 0; f[n].off = off || !settings.news_enabled;
        n++;
    }
    return n;
}
static void feeds_write(const feed_t * f, int n) {
    char out[sizeof settings.news_rss_url] = "";
    for (int i = 0; i < n; i++) {
        size_t used = strlen(out);
        if (used + strlen(f[i].url) + 3 >= sizeof out) break;
        snprintf(out + used, sizeof out - used, "%s%s%s", i ? "\n" : "", f[i].off ? "#" : "", f[i].url);
    }
    snprintf(settings.news_rss_url, sizeof settings.news_rss_url, "%s", out);
}
static int feeds_active(const feed_t * f, int n) { int a = 0; for (int i = 0; i < n; i++) if (!f[i].off) a++; return a; }

/* 1 for an address the fetcher accepts (url_ok() in news.c): http(s), no spaces, quotes or backslash. The address stands
 * between single quotes on curl's command line, so a & ("?id=1&type=rss") is fine. */
static int url_valid(const char * u) {
    if (strncmp(u, "http://", 7) && strncmp(u, "https://", 8)) return 0;
    if (strlen(u) < 12) return 0;
    for (; *u; u++) if ((unsigned char)*u <= ' ' || strchr("'\"\\`", *u)) return 0;
    return 1;
}
/* the text of a field without the spaces around it */
static void trim_into(char * out, size_t n, const char * raw) {
    while (*raw == ' ' || *raw == '\t' || *raw == '\r' || *raw == '\n') raw++;
    size_t len = strlen(raw);
    while (len > 0 && (raw[len - 1] == ' ' || raw[len - 1] == '\t' || raw[len - 1] == '\r' || raw[len - 1] == '\n')) len--;
    if (len >= n) len = n - 1;
    memcpy(out, raw, len); out[len] = 0;
}
/* "feeds.nos.nl" of "https://feeds.nos.nl/nosnieuwsalgemeen" */
static void host_of(const char * url, char * out, size_t n) {
    const char * h = url;
    if (!strncmp(h, "https://", 8)) h += 8; else if (!strncmp(h, "http://", 7)) h += 7;
    size_t j = 0;
    while (h[j] && h[j] != '/' && h[j] != '?' && j + 1 < n) { out[j] = h[j]; j++; }
    out[j] = 0;
}
static const char * no_scheme(const char * url) {
    if (!strncmp(url, "https://", 8)) return url + 8;
    if (!strncmp(url, "http://", 7)) return url + 7;
    return url;
}

/* The state after a change: news is on while a feed is shown, and the feeds are fetched again. */
static int g_wait_seq = -1;        /* news_seq() when a fetch was asked for; the status says "Ophalen..." until it changes */
static time_t g_wait_t = 0;
static void news_changed(const feed_t * f, int n) {
    feeds_write(f, n);
    settings.news_enabled = feeds_active(f, n) > 0;
    settings_save();
    if (settings.news_enabled) { g_wait_seq = news_seq(); g_wait_t = time(NULL); news_wake_fetch(); }
}

/* ---- the window ---- */
static ui_tabs_t   g_tabs;
static lv_obj_t *  g_page0 = NULL;       /* the Feeds tab, built again when the list changes */
static lv_obj_t *  g_status = NULL;
static lv_obj_t *  g_list = NULL;
static lv_obj_t *  g_preview = NULL;     /* the scrolling line of the speed tab */
static lv_timer_t * g_timer = NULL;
static int g_w = 0;
static int g_shown_seq = -1;             /* news_seq() of the names in the list */

static void nullify_on_delete(lv_event_t * e) {
    lv_obj_t ** slot = (lv_obj_t **)lv_event_get_user_data(e);
    if (slot) *slot = NULL;
}
static void forget_on_delete(lv_obj_t * o, lv_obj_t ** slot) {
    if (o) lv_obj_add_event_cb(o, nullify_on_delete, LV_EVENT_DELETE, slot);
}

static void page_feeds(lv_obj_t * page, int W);
static void rebuild_feeds_cb(void * ud) {
    (void)ud;
    if (!g_page0 || !lv_obj_is_valid(g_page0)) return;
    lv_coord_t y = g_list ? lv_obj_get_scroll_y(g_list) : 0;       /* the list stays where it was ... */
    uint32_t rows = g_list ? lv_obj_get_child_cnt(g_list) : 0;
    lv_obj_clean(g_page0);
    page_feeds(g_page0, g_w);
    if (!g_list) return;
    if (rows && lv_obj_get_child_cnt(g_list) > rows) y = 4000;     /* ... a new feed is at the bottom: show it */
    lv_obj_update_layout(g_list);
    lv_obj_scroll_to_y(g_list, y, LV_ANIM_OFF);
}
static void rebuild_feeds(void) { lv_async_call(rebuild_feeds_cb, NULL); }   /* never inside the event of a row that is deleted */

/* "Bijgewerkt 13:42", "Ophalen..." while a fetch we asked for runs, a dim line when nothing is fetched yet. */
static void status_tick(lv_timer_t * t) {
    (void)t;
    if (!g_status || !lv_obj_is_valid(g_status)) {
        if (g_timer) { lv_timer_del(g_timer); g_timer = NULL; }
        return;
    }
    if (news_seq() != g_shown_seq) { g_shown_seq = news_seq(); rebuild_feeds(); }     /* fetched: the feeds have their names now */
    int waiting = g_wait_seq >= 0 && news_seq() == g_wait_seq && time(NULL) - g_wait_t < 60;     /* twelve feeds take a while */
    if (waiting) { ui_page_status_set(g_status, tr("Ophalen...", "Fetching..."), THEME_TEXT_DIM, 1); return; }
    time_t u = news_last_update();
    if (!u) { ui_page_status_set(g_status, tr("Nog niet opgehaald", "Not fetched yet"), THEME_TEXT_DIM, 0); return; }
    struct tm tm; localtime_r(&u, &tm);
    char b[48];
    snprintf(b, sizeof b, tr("Bijgewerkt %02d:%02d", "Updated %02d:%02d"), tm.tm_hour, tm.tm_min);
    ui_page_status_set(g_status, b, THEME_TEXT_DIM, 0);
}

static void on_open_news(lv_event_t * e) {
    if (settings.news_enabled) news_wake_fetch();
    modal_close(e);
    screen_home_open_news();
}

/* ---- tab Feeds ---- */
static void on_feed_switch(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    feed_t f[FEEDS_READ_MAX];
    int n = feeds_read(f, FEEDS_READ_MAX);
    if (idx < 0 || idx >= n) return;
    f[idx].off = !lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    news_changed(f, n);
    rebuild_feeds();
}
static void feed_remove(int idx) {
    feed_t f[FEEDS_READ_MAX];
    int n = feeds_read(f, FEEDS_READ_MAX);
    if (idx < 0 || idx >= n) return;
    for (int i = idx; i < n - 1; i++) f[i] = f[i + 1];
    news_changed(f, n - 1);
    rebuild_feeds();
}
static void on_remove_yes(lv_event_t * e) { feed_remove((int)(intptr_t)lv_event_get_user_data(e)); }
static void on_feed_del(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    feed_t f[FEEDS_READ_MAX];
    int n = feeds_read(f, FEEDS_READ_MAX);
    if (idx < 0 || idx >= n) return;
    char host[64], body[200];
    host_of(f[idx].url, host, sizeof host);
    snprintf(body, sizeof body, tr("De feed \"%s\" verdwijnt van deze Toon. De nieuwssite zelf blijft bestaan.",
                                   "The feed \"%s\" is removed from this Toon. The news site itself stays as it is."), host);
    static char keep[48];
    if (strlen(host) <= 14) snprintf(keep, sizeof keep, tr("Behoud \"%s\"", "Keep \"%s\""), host);
    else snprintf(keep, sizeof keep, "%s", tr("Behoud feed", "Keep feed"));
    ui_form_dialog(cur_modal, tr("Feed verwijderen?", "Remove feed?"), body, keep, tr("Verwijderen", "Remove"),
                   UI_BAD_BG, on_remove_yes, (void *)(intptr_t)idx);
}
void open_news_add_modal(lv_event_t * e);
void open_news_edit_modal(int idx);
void open_news_known_modal(lv_event_t * e);
static void on_feed_edit(lv_event_t * e) { open_news_edit_modal((int)(intptr_t)lv_event_get_user_data(e)); }

static void page_feeds(lv_obj_t * page, int W) {
    feed_t f[FEEDS_READ_MAX];
    int n = feeds_read(f, FEEDS_READ_MAX);
    ui_form_t fm = ui_form_begin(page, 0, 0, W);
    char head[64];
    snprintf(head, sizeof head, tr("FEEDS (%d VAN %d)", "FEEDS (%d OF %d)"), n, FEEDS_MAX_SHOWN);
    ui_form_t g = ui_form_group_begin(&fm, 1, head);
    int rows = n < 2 ? 2 : n > 4 ? 4 : n;                     /* 4 rows in view, more scroll inside the card */
    g_list = ui_form_list(&g, 1, rows, tr("Nog geen feed toegevoegd", "No feed added yet"), NULL, on_feed_edit, on_feed_del);
    forget_on_delete(g_list, &g_list);
    ui_form_list_on_switch(g_list, on_feed_switch);
    g_shown_seq = news_seq();
    for (int i = 0; i < n; i++) {
        char nm[64] = "", row[160];
        if (news_name_of_url(f[i].url, nm, sizeof nm) != 0) host_of(f[i].url, nm, sizeof nm);
        snprintf(row, sizeof row, "%.40s\t%.80s", nm, no_scheme(f[i].url));
        ui_form_list_add_sw(g_list, row, !f[i].off, i);
    }
    {
        char full[96];
        snprintf(full, sizeof full, tr("Lijst vol (%d van %d). Verwijder een feed.", "List full (%d of %d). Remove a feed."), n, FEEDS_MAX_SHOWN);
        int isfull = n >= FEEDS_MAX_SHOWN;
        lv_obj_t * add = ui_form_slot_row(&g, 1, isfull ? full : tr("Een andere RSS-feed", "Another RSS feed"),
                                          tr("Feed toevoegen...", "Add feed..."), open_news_add_modal, NULL);
        if (isfull) ui_form_slot_row_full(add);
    }
    ui_form_group_end(&g);
    ui_form_end(&fm);
}

/* ---- tab Snelheid ticker ---- */
static void preview_apply(void) {
    if (!g_preview || !lv_obj_is_valid(g_preview)) return;
    int spd = settings.news_scroll_speed < 30 ? 30 : settings.news_scroll_speed;
    lv_obj_set_style_anim_speed(g_preview, spd, 0);
    lv_label_set_long_mode(g_preview, LV_LABEL_LONG_SCROLL_CIRCULAR);   /* rebuilds the animation with the new speed */
}
static void on_speed(lv_event_t * e) {
    int v = lv_slider_get_value(lv_event_get_target(e));
    settings.news_scroll_speed = 30 + 15 * v;
    screen_home_set_ticker_speed(settings.news_scroll_speed);   /* live on the home screen */
    preview_apply();
}
static void page_speed(lv_obj_t * page, int W) {
    ui_form_t fm = ui_form_begin(page, 0, 0, W);
    ui_form_t g = ui_form_group_begin(&fm, 1, tr("SNELHEID TICKER", "TICKER SPEED"));
    static const char * const empty[SPEED_STOPS] = { "", "", "", "", "", "", "", "", "" };
    int sel = (settings.news_scroll_speed - 30 + 7) / 15;
    if (sel < 0) sel = 0;
    if (sel > SPEED_STOPS - 1) sel = SPEED_STOPS - 1;
    lv_obj_t * sl = ui_form_stops(&g, 1, "", empty, SPEED_STOPS, sel, on_speed, NULL);
    ui_form_stops_ends(sl, tr("Langzaam", "Slow"), tr("Snel", "Fast"));
    lv_obj_t * cap = ui_form_note(&g, tr("Zo ziet het eruit:", "This is what it looks like:"));
    (void)cap;
    int bx, bw;
    lv_obj_t * bp = ui_form_custom(&g, 1, 40, &bx, &bw);
    lv_obj_t * box = lv_obj_create(bp);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, SX(bw), SY(38));
    lv_obj_align(box, LV_ALIGN_TOP_LEFT, SX(bx), SY(g.y));
    lv_obj_set_style_bg_color(box, lv_color_hex(THEME_BG), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(box, 8, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    g_preview = lv_label_create(box);
    forget_on_delete(g_preview, &g_preview);
    /* The latest headlines, as the ticker shows them; with none yet a sample text. Always longer than the box, so it scrolls. */
    char line[900] = "";
    for (int i = 0; i < news_count() && i < 5; i++) {
        char t0[NEWS_TITLE_MAX];
        if (news_item(i, t0, sizeof t0, NULL, 0) != 0) continue;
        if (line[0]) strncat(line, "    -    ", sizeof line - strlen(line) - 1);
        strncat(line, t0, sizeof line - strlen(line) - 1);
    }
    if (strlen(line) < 120)
        snprintf(line + strlen(line), sizeof line - strlen(line), "%s%s", line[0] ? "    -    " : "",
                 tr("Zo lopen de koppen over het scherm, een voor een, met de snelheid die je hebt gekozen. Verander de snelheid met de slider en kijk hier hoe het loopt.",
                    "This is how the headlines run across the screen, one by one, at the speed you chose. Change the speed with the slider and watch it here."));
    lv_label_set_text(g_preview, line);
    lv_obj_set_width(g_preview, SX(bw - 24));
    lv_obj_set_style_text_color(g_preview, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(g_preview, SF(16), 0);
    lv_obj_align(g_preview, LV_ALIGN_LEFT_MID, SX(12), 0);
    preview_apply();
    ui_form_note(&g, tr("De ticker staat op het hoofdscherm als je de tegel \"Nieuws (ticker)\" toevoegt en er een feed aan staat. Tik op de ticker om het nieuws te lezen.",
                        "The ticker is on the home screen when you add the tile \"News (ticker)\" and a feed is on. Tap the ticker to read the news."));
    ui_form_group_end(&g);
    ui_form_end(&fm);
}

void open_news_modal(lv_event_t * e) {
    (void)e;
#ifdef SIM
    if (getenv("SIM_NEWS_FEEDS")) {              /* the sim seeds a list of feeds, some of them hidden */
        static const char * const u[12] = { "feeds.nos.nl/nosnieuwsalgemeen", "www.nu.nl/rss/Algemeen", "tweakers.net/feeds/mixed.xml",
            "feeds.bbci.co.uk/news/rss.xml", "www.volkskrant.nl/voorpagina/rss.xml", "feeds.nos.nl/nossportalgemeen", "www.ad.nl/rss.xml", "www.nrc.nl/rss/",
            "www.trouw.nl/nieuws/rss.xml", "www.parool.nl/nieuws/rss.xml", "www.gld.nl/rss/nieuws", "l1.nl/rss/nieuws" };
        int k = atoi(getenv("SIM_NEWS_FEEDS"));
        settings.news_rss_url[0] = 0;
        settings.news_enabled = 1;
        for (int i = 0; i < k && i < 12; i++) {
            size_t used = strlen(settings.news_rss_url);
            snprintf(settings.news_rss_url + used, sizeof settings.news_rss_url - used, "%s%shttps://%s", i ? "\n" : "", i == 3 ? "#" : "", u[i]);
        }
    }
#endif
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Nieuwslezer", "Newsreader"), 560);
    const int W = modal_form_w();
    modal_set_subtitle(tr("Nieuws uit RSS-feeds", "News from RSS feeds"));
    modal_add_button(tr("Open nieuws", "Open news"), on_open_news, NULL);
    g_status = modal_status_create();
    forget_on_delete(g_status, &g_status);
    g_list = g_preview = NULL;
    static const char * names[2];
    names[0] = tr("Feeds", "Feeds"); names[1] = tr("Snelheid ticker", "Ticker speed");
    ui_tabs_create(&g_tabs, p, 4, 70, W, DESIGN_VER - 70 - UI_TABS_OVER - 12, names, 2);
    g_page0 = g_tabs.page[0];
    g_w = W;
    forget_on_delete(g_page0, &g_page0);
    lv_obj_add_flag(g_page0, LV_OBJ_FLAG_SCROLLABLE);          /* only when the card is higher than the page */
    lv_obj_set_scroll_dir(g_page0, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(g_page0, LV_SCROLLBAR_MODE_AUTO);
    page_feeds(g_page0, W);
    page_speed(g_tabs.page[1], W);
    if (!g_timer) g_timer = lv_timer_create(status_tick, 1000, NULL);
    status_tick(NULL);
#ifdef SIM
    if (getenv("SIM_NEWS_TAB")) ui_tabs_select(&g_tabs, atoi(getenv("SIM_NEWS_TAB")));
#endif
}

/* ---- Feed toevoegen ---- */
static lv_obj_t * ad_url = NULL, * ad_check = NULL, * ad_known = NULL, * ad_btn[3];
static lv_obj_t * g_pop = NULL, * g_pop_dot = NULL, * g_pop_stat = NULL, * g_pop_txt = NULL, * g_pop_btns = NULL;
static char g_tested_url[300];      /* the address that worked in the last test */
static int  g_tested_n;

/* KNOWN-FEEDS-BEGIN (scripts/check_news_feeds.py reads this table, one feed per line: name, category, address) */
typedef struct { const char * name, * cat, * url; } known_t;
static const known_t k_known[] = {
    { "NOS Nieuws",        "Nieuws",     "https://feeds.nos.nl/nosnieuwsalgemeen" },
    { "NU.nl",             "Nieuws",     "https://www.nu.nl/rss/Algemeen" },
    { "De Telegraaf",      "Nieuws",     "https://www.telegraaf.nl/rss" },
    { "AD",                "Nieuws",     "https://www.ad.nl/rss.xml" },
    { "NRC",               "Nieuws",     "https://www.nrc.nl/rss/" },
    { "de Volkskrant",     "Nieuws",     "https://www.volkskrant.nl/voorpagina/rss.xml" },
    { "Trouw",             "Nieuws",     "https://www.trouw.nl/nieuws/rss.xml" },
    { "Het Parool",        "Nieuws",     "https://www.parool.nl/nieuws/rss.xml" },
    { "NOS Economie",      "Nieuws",     "https://feeds.nos.nl/nosnieuwseconomie" },
    { "NU.nl Economie",    "Nieuws",     "https://www.nu.nl/rss/Economie" },
    { "Omroep Brabant",    "Regio",      "https://www.omroepbrabant.nl/rss" },
    { "Omroep Gelderland", "Regio",      "https://www.gld.nl/rss/nieuws" },
    { "RTV Noord",         "Regio",      "https://www.rtvnoord.nl/rss/nieuws.xml" },
    { "RTV Drenthe",       "Regio",      "https://www.rtvdrenthe.nl/rss/index.xml" },
    { "RTV Oost",          "Regio",      "https://www.rtvoost.nl/rss/nieuws" },
    { "RTV Utrecht",       "Regio",      "https://www.rtvutrecht.nl/rss/nieuws" },
    { "Omroep Zeeland",    "Regio",      "https://www.omroepzeeland.nl/rss/nieuws" },
    { "Omrop Fryslan",     "Regio",      "https://www.omropfryslan.nl/rss/nijs" },
    { "Rijnmond",          "Regio",      "https://www.rijnmond.nl/rss/nieuws" },
    { "Omroep West",       "Regio",      "https://www.omroepwest.nl/rss/nieuws" },
    { "L1 Limburg",        "Regio",      "https://l1.nl/rss/nieuws" },
    { "NOS Sport",         "Sport",      "https://feeds.nos.nl/nossportalgemeen" },
    { "NU.nl Sport",       "Sport",      "https://www.nu.nl/rss/Sport" },
    { "Tweakers",          "Tech",       "https://tweakers.net/feeds/mixed.xml" },
    { "NU.nl Tech",        "Tech",       "https://www.nu.nl/rss/Tech" },
    { "NOS Tech",          "Tech",       "https://feeds.nos.nl/nosnieuwstech" },
    { "Security.nl",       "Tech",       "https://www.security.nl/rss/headlines.xml" },
    { "BBC News",          "Buitenland", "https://feeds.bbci.co.uk/news/rss.xml" },
    { "NYT World",         "Buitenland", "https://rss.nytimes.com/services/xml/rss/nyt/World.xml" },
    { "Al Jazeera",        "Buitenland", "https://www.aljazeera.com/xml/rss/all.xml" },
    { "DW English",        "Buitenland", "https://rss.dw.com/rdf/rss-en-all" },
    { "VRT NWS",           "Buitenland", "https://www.vrt.be/vrtnws/nl.rss.articles.xml" },
    { "HLN",               "Buitenland", "https://www.hln.be/rss.xml" },
};
/* KNOWN-FEEDS-END */
#define KNOWN_N ((int)(sizeof k_known / sizeof k_known[0]))

/* ---- the test, on a thread (curl takes seconds): start, then a timer reads the answer ---- */
static struct { volatile int state; int gen; char url[300]; int n; char msg[160]; } T;   /* state 0 idle, 1 running, 2 done */
static int g_gen = 0;               /* a test whose generation is not this one is not wanted any more */
static char g_next[300];            /* an address to test when the one that runs is done (its answer is not wanted) */
static int  g_next_gen;
static lv_timer_t * g_ttimer = NULL;

static void * test_thread(void * arg) {
    (void)arg;
    char url[300], msg[160];
    snprintf(url, sizeof url, "%s", T.url);
    int n = news_test_feed(url, msg, sizeof msg);
    T.n = n;
    snprintf(T.msg, sizeof T.msg, "%s", msg);
    T.state = 2;
    return NULL;
}
static void pop_show(int st);       /* 0 testing, 1 works, 2 failed */
static void ep_result(int n);
static void test_done(void) {
    int wanted = T.gen == g_gen;
    int n = T.n;
    T.state = 0;
    if (!wanted) return;
    int ok = n > 0;
    if (ok) { snprintf(g_tested_url, sizeof g_tested_url, "%s", T.url); g_tested_n = n; }
    else g_tested_url[0] = 0;
    char now[300] = "";
    if (ad_url) trim_into(now, sizeof now, lv_textarea_get_text(ad_url));
    if (ad_check && !strcmp(now, T.url)) {                 /* not when the address was changed meanwhile */
        char b[160];
        if (ok) snprintf(b, sizeof b, tr("De feed werkt: %d artikelen.", "The feed works: %d articles."), n);
        else if (n == 0) snprintf(b, sizeof b, "%s", tr("Geen nieuws gevonden op dit adres.", "No news found at this address."));
        else snprintf(b, sizeof b, "%s", T.msg);
        ui_form_check_set(ad_check, 0, ok ? UI_CHECK_OK : UI_CHECK_BAD, b);
    }
    if (g_pop) pop_show(ok ? 1 : 2);
    ep_result(n);
}
static int test_run(const char * url) {
    snprintf(T.url, sizeof T.url, "%s", url);
    T.state = 1; T.gen = g_gen;
    pthread_t th;
    if (pthread_create(&th, NULL, test_thread, NULL) != 0) {        /* say "failed" instead of "Testen..." for ever */
        T.n = -1; snprintf(T.msg, sizeof T.msg, "%s", tr("De test start niet. Probeer het opnieuw.", "The test does not start. Try again."));
        T.state = 2;
        return 0;
    }
    pthread_detach(th);
    return 1;
}
static void test_poll(lv_timer_t * t) {
    (void)t;
    if (T.state == 2) {
        if (g_next[0] && g_next_gen == g_gen) {            /* the next one waited for this */
            char u[300];
            snprintf(u, sizeof u, "%s", g_next);
            g_next[0] = 0;
            if (test_run(u)) return;
        }
        if (g_ttimer) { lv_timer_del(g_ttimer); g_ttimer = NULL; }
        test_done();
    }
}
static void test_start(const char * url) {
    if (!(T.state == 1 && T.gen == g_gen && !strcmp(T.url, url))) {        /* else this address is being tested already */
        g_gen++;
        if (T.state == 1) { snprintf(g_next, sizeof g_next, "%s", url); g_next_gen = g_gen; }   /* one at a time (one buffer) */
        else { g_next[0] = 0; test_run(url); }
    }
    if (!g_ttimer) g_ttimer = lv_timer_create(test_poll, 200, NULL);
    if (ad_check) ui_form_check_set(ad_check, 0, UI_CHECK_WAIT, tr("Testen...", "Testing..."));
}

/* 1 when the feeds fit the setting (news_rss_url is one string of 640 bytes: twelve long addresses do not always fit) */
static int feeds_fit(const feed_t * f, int n) {
    size_t need = 0;
    for (int i = 0; i < n; i++) need += strlen(f[i].url) + (f[i].off ? 1 : 0) + 1;
    return need < sizeof settings.news_rss_url;
}
/* 0 added, -1 the list is full, -2 it is in the list already, -3 there is no room for this address in the setting */
static int add_feed(const char * url) {
    feed_t f[FEEDS_READ_MAX];
    int n = feeds_read(f, FEEDS_READ_MAX);
    if (n >= FEEDS_MAX_SHOWN) return -1;
    for (int i = 0; i < n; i++) if (!strcmp(f[i].url, url)) return -2;
    snprintf(f[n].url, sizeof f[n].url, "%s", url); f[n].off = 0;
    if (!feeds_fit(f, n + 1)) return -3;
    news_changed(f, n + 1);
    return 0;
}
static const char * add_err_text(int r) {
    static char b[96];
    if (r == -2) return tr("Deze feed staat al in de lijst.", "This feed is already in the list.");
    if (r == -3) return tr("Er is geen ruimte meer voor dit adres. Verwijder eerst een feed.", "There is no room for this address. Remove a feed first.");
    snprintf(b, sizeof b, tr("Er passen maximaal %d feeds.", "At most %d feeds fit."), FEEDS_MAX_SHOWN);
    return b;
}

/* the popup that tests an address (and adds it when it works) */
static void pop_close(void) { ui_form_popup_close(g_pop); g_pop = NULL; g_pop_dot = g_pop_stat = g_pop_txt = g_pop_btns = NULL; }
static void on_pop_back(lv_event_t * e) { (void)e; pop_close(); }
static void on_pop_stop(lv_event_t * e) { (void)e; g_gen++; pop_close(); if (ad_check) ui_form_check_set(ad_check, 0, UI_CHECK_HIDE, ""); }
static void on_pop_retry(lv_event_t * e) {
    (void)e;
    const char * u = ad_url ? lv_textarea_get_text(ad_url) : "";
    char url[300]; trim_into(url, sizeof url, u);
    test_start(url);
    pop_show(0);
}
static void on_pop_add_async(void * ud) {
    (void)ud;
    char url[300];
    trim_into(url, sizeof url, ad_url ? lv_textarea_get_text(ad_url) : "");
    int r = add_feed(url);
    pop_close();
    if (r == 0) { modal_close(NULL); rebuild_feeds(); }          /* the Add window; the list behind shows the new feed */
    else if (ad_check) ui_form_check_set(ad_check, 0, UI_CHECK_BAD,
                                         add_err_text(r));
}
static void on_pop_add(lv_event_t * e) { (void)e; lv_async_call(on_pop_add_async, NULL); }
static void pop_buttons(int st) {
    if (!g_pop_btns) return;
    lv_obj_clean(g_pop_btns);
    lv_obj_t * b;
    if (st == 0) {
        b = ui_form_button(g_pop_btns, tr("Stoppen", "Stop"), 200, UI_FORM_BTN_SEC, on_pop_stop, NULL);
        lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    } else {
        b = ui_form_button(g_pop_btns, tr("Terug", "Back"), 270, UI_FORM_BTN_SEC, on_pop_back, NULL);
        lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, 0, 0);
        b = st == 1 ? ui_form_button(g_pop_btns, tr("Toevoegen", "Add"), 270, UI_FORM_BTN_DO, on_pop_add, NULL)
                    : ui_form_button(g_pop_btns, tr("Opnieuw", "Try again"), 270, UI_FORM_BTN_SEC, on_pop_retry, NULL);
        lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    }
}
static void pop_show(int st) {
    if (!g_pop) return;
    uint32_t col = st == 0 ? UI_AMBER : st == 1 ? UI_OK : UI_BAD;
    lv_obj_set_style_bg_color(g_pop_dot, lv_color_hex(col), 0);
    lv_obj_set_style_text_color(g_pop_stat, lv_color_hex(col), 0);
    lv_label_set_text(g_pop_stat, st == 0 ? tr("Testen...", "Testing...") : st == 1 ? tr("De feed werkt", "The feed works")
                                                                                   : tr("Niet gelukt", "Failed"));
    char b[200];
    if (st == 0) snprintf(b, sizeof b, "%s", tr("Dit adres is nog niet getest. De Toon test het nu, dat duurt een paar seconden.",
                                                 "This address has not been tested yet. The Toon tests it now, which takes a few seconds."));
    else if (st == 1) snprintf(b, sizeof b, tr("%d artikelen gevonden. Kies Toevoegen om de feed te gebruiken.",
                                               "%d articles found. Choose Add to use the feed."), g_tested_n);
    else snprintf(b, sizeof b, "%s", T.n == 0 ? tr("Geen nieuws gevonden op dit adres. Controleer het adres en probeer opnieuw.",
                                                   "No news found at this address. Check the address and try again.")
                                              : T.msg);
    lv_label_set_text(g_pop_txt, b);
    pop_buttons(st);
}
static void pop_open(void) {
    lv_obj_t * panel;
    g_pop = ui_form_popup(cur_modal, tr("Feed testen", "Test feed"), 640, 300, &panel);
    forget_on_delete(g_pop, &g_pop);
    g_pop_dot = lv_obj_create(panel);
    lv_obj_remove_style_all(g_pop_dot);
    lv_obj_set_size(g_pop_dot, SX(10), SX(10));
    lv_obj_set_style_radius(g_pop_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(g_pop_dot, LV_OPA_COVER, 0);
    lv_obj_align(g_pop_dot, LV_ALIGN_TOP_LEFT, SX(24), SY(70));
    g_pop_stat = lv_label_create(panel);
    lv_obj_set_style_text_font(g_pop_stat, SF(18), 0);
    lv_obj_align(g_pop_stat, LV_ALIGN_TOP_LEFT, SX(24 + 10 + 8), SY(64));
    g_pop_txt = lv_label_create(panel);
    lv_obj_set_style_text_font(g_pop_txt, SF(16), 0);
    lv_obj_set_style_text_color(g_pop_txt, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_width(g_pop_txt, SX(592));
    lv_label_set_long_mode(g_pop_txt, LV_LABEL_LONG_WRAP);
    lv_obj_align(g_pop_txt, LV_ALIGN_TOP_LEFT, SX(24), SY(104));
    g_pop_btns = lv_obj_create(panel);
    lv_obj_remove_style_all(g_pop_btns);
    lv_obj_set_size(g_pop_btns, SX(592), SY(UI_FORM_BTN_H));
    lv_obj_align(g_pop_btns, LV_ALIGN_BOTTOM_MID, 0, -SY(20));
    lv_obj_clear_flag(g_pop_btns, LV_OBJ_FLAG_SCROLLABLE);
}

static void on_ad_changed(lv_event_t * e) {
    (void)e;
    if (ad_check && ui_form_check_get(ad_check, 0) != UI_CHECK_HIDE) ui_form_check_set(ad_check, 0, UI_CHECK_HIDE, "");
}
static void on_ad_back(lv_event_t * e) { modal_close(e); }
static int ad_prepare(char * url, size_t n) {
    trim_into(url, n, ad_url ? lv_textarea_get_text(ad_url) : "");
    const char * bad = NULL;
    if (!url[0]) bad = tr("Vul het adres van de feed in.", "Enter the address of the feed.");
    else if (!url_valid(url)) bad = tr("Dat is geen geldig adres. Begin met http:// of https://.", "That is not a valid address. Start with http:// or https://.");
    else {
        feed_t f[FEEDS_READ_MAX];
        int c = feeds_read(f, FEEDS_READ_MAX);
        for (int i = 0; i < c; i++) if (!strcmp(f[i].url, url)) bad = tr("Deze feed staat al in de lijst.", "This feed is already in the list.");
    }
    if (bad) { if (ad_check) ui_form_check_set(ad_check, 0, UI_CHECK_BAD, bad); return 0; }
    return 1;
}
static void on_ad_test(lv_event_t * e) {
    (void)e;
    char url[300];
    if (!ad_prepare(url, sizeof url)) return;
    test_start(url);
}
static void on_ad_ok(lv_event_t * e) {
    (void)e;
    char url[300];
    if (!ad_prepare(url, sizeof url)) return;
    if (!strcmp(url, g_tested_url)) {                       /* tested and it works: no popup */
        int r = add_feed(url);
        if (r == 0) { modal_close(NULL); rebuild_feeds(); }
        else if (ad_check) ui_form_check_set(ad_check, 0, UI_CHECK_BAD, add_err_text(r));
        return;
    }
    pop_open();                                            /* not tested yet: test it now, in a popup */
    test_start(url);
    pop_show(0);
}

void open_news_add_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Feed toevoegen", "Add feed"), 480);
    const int W = modal_form_w();
    modal_set_subtitle(tr("Een RSS-feed van een nieuwssite", "An RSS feed from a news site"));
    g_tested_url[0] = 0;
    ui_form_t f = ui_form_begin(p, 4, 70, W);
    ui_form_t ga = ui_form_group_begin(&f, 1, tr("ADRES", "ADDRESS"));
    ad_url = ui_form_field(&ga, 1, tr("Adres van de RSS-feed", "Address of the RSS feed"), 0);
    lv_textarea_set_placeholder_text(ad_url, "https://feeds.nos.nl/nosnieuwsalgemeen");
    lv_textarea_set_max_length(ad_url, 290);
    lv_obj_add_event_cb(ad_url, on_ad_changed, LV_EVENT_VALUE_CHANGED, NULL);
    ad_check = ui_form_checks(&ga, 1, 1);
    ui_form_group_end(&ga);
    ui_form_t gk = ui_form_group_begin(&f, 1, tr("OF KIES EEN BEKENDE FEED", "OR PICK A KNOWN FEED"));
    ui_form_btn_t kb[1] = { { tr("Kies een bekende feed...", "Pick a known feed..."), 360, open_news_known_modal, NULL, 0 } };
    ui_form_buttons_left(&gk, kb, 1, &ad_known);
    ui_form_group_end(&gk);
    ui_form_btn_t bb[3] = { { tr("Terug", "Back"), 160, on_ad_back, NULL, 0 },
                            { tr("Test", "Test"), 160, on_ad_test, NULL, 0 },
                            { tr("Toevoegen", "Add"), 200, on_ad_ok, NULL, 0 } };
    ui_form_buttons(&f, bb, 3, ad_btn);
    ui_form_end(&f);
    forget_on_delete(ad_url, &ad_url);
    forget_on_delete(ad_check, &ad_check);
#ifdef SIM
    if (getenv("SIM_NEWS_POP")) {                     /* the popup of a test: 0 testing, 1 works, 2 failed */
        int st = atoi(getenv("SIM_NEWS_POP"));
        lv_textarea_set_text(ad_url, "https://feeds.nos.nl/nosnieuwsalgemeen");
        g_tested_n = 20; T.n = st == 2 ? 0 : 20;
        pop_open();
        pop_show(st);
    }
    if (getenv("SIM_NEWS_CHECK")) {                   /* a tested address: the green line */
        lv_textarea_set_text(ad_url, "https://feeds.nos.nl/nosnieuwsalgemeen");
        ui_form_check_set(ad_check, 0, UI_CHECK_OK, tr("De feed werkt: 20 artikelen.", "The feed works: 20 articles."));
    }
#endif
}

/* ---- Bekende feeds: a window with a tab per category and a row per feed with its own "Toevoegen" button ---- */
#define KN_TABS 6
#define KN_ROWS 40
static ui_tabs_t kn_tabs;
static lv_obj_t * kn_btn[KN_TABS][KN_ROWS], * kn_ch[KN_TABS][KN_ROWS];
static int kn_id[KN_TABS][KN_ROWS], kn_n[KN_TABS];
static char kn_tabname[KN_TABS][32];
static lv_obj_t * kn_status = NULL;       /* "Lijst vol" at the top right while the list is full */
static int kn_over_add = 0;               /* 1 when the window was opened from the add window (it closes with it when the list gets full) */

static const char * cat_label(int c) {          /* c: 0 Nieuws ... 4 Buitenland */
    switch (c) {
    case 0: return tr("Nieuws", "News");     case 1: return tr("Regio", "Regional"); case 2: return tr("Sport", "Sports");
    case 3: return tr("Tech", "Tech");       default: return tr("Buitenland", "World");
    }
}
static int cat_index(const char * cat) {
    static const char * const c[5] = { "Nieuws", "Regio", "Sport", "Tech", "Buitenland" };
    for (int i = 0; i < 5; i++) if (!strcmp(cat, c[i])) return i;
    return 0;
}
/* A row shows "Toegevoegd" when its feed is in the list, else the button (greyed when the list is full). Nothing is deleted. */
static void kn_refresh(void) {
    feed_t f[FEEDS_READ_MAX];
    int n = feeds_read(f, FEEDS_READ_MAX);
    if (kn_status) {
        char b[48];
        snprintf(b, sizeof b, tr("Lijst vol (%d van %d)", "List full (%d of %d)"), n, FEEDS_MAX_SHOWN);
        ui_page_status_set(kn_status, n >= FEEDS_MAX_SHOWN ? b : "", UI_AMBER, 0);
    }
    for (int t = 0; t < KN_TABS; t++)
        for (int r = 0; r < kn_n[t]; r++) {
            if (!kn_btn[t][r] || !kn_ch[t][r]) continue;
            int added = 0;
            for (int i = 0; i < n; i++) if (!strcmp(f[i].url, k_known[kn_id[t][r]].url)) added = 1;
            if (added) { lv_obj_add_flag(kn_btn[t][r], LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(kn_ch[t][r], LV_OBJ_FLAG_HIDDEN); }
            else {
                lv_obj_clear_flag(kn_btn[t][r], LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(kn_ch[t][r], LV_OBJ_FLAG_HIDDEN);
                ui_form_button_usable(kn_btn[t][r], n < FEEDS_MAX_SHOWN);
            }
        }
}
/* The twelfth feed was added: the windows for adding have nothing left to do, so they close and the Feeds tab says the list is full. */
static void kn_close_full(void * ud) {
    (void)ud;
    modal_close(NULL);                                        /* Bekende feeds */
    if (kn_over_add) modal_close(NULL);                       /* Feed toevoegen */
    rebuild_feeds_cb(NULL);
    char b[96];
    snprintf(b, sizeof b, tr("Lijst vol (%d van %d). Verwijder een feed om een andere toe te voegen.",
                             "List full (%d of %d). Remove a feed to add another."), FEEDS_MAX_SHOWN, FEEDS_MAX_SHOWN);
    ui_page_toast(cur_modal, b);
}
static void on_known_add(lv_event_t * e) {
    int id = (int)(intptr_t)lv_event_get_user_data(e);
    if (id < 0 || id >= KNOWN_N) return;
    int r = add_feed(k_known[id].url);
    if (r == 0) {
        rebuild_feeds();                                      /* the Feeds tab behind the windows */
        feed_t f[FEEDS_READ_MAX];
        if (feeds_read(f, FEEDS_READ_MAX) >= FEEDS_MAX_SHOWN) { kn_refresh(); lv_async_call(kn_close_full, NULL); return; }
    }
    else if (r != -2) ui_page_toast(cur_modal, add_err_text(r));
    kn_refresh();
}
static void kn_build_page(int t, lv_obj_t * page, int W) {
    const int pitch = UI_FORM_BTN_H + 14, rowh = UI_FORM_BTN_H + 8, bw = 180;
    int y = 0, k = 0;
    kn_n[t] = 0;
    lv_obj_add_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(page, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(page, LV_SCROLLBAR_MODE_AUTO);
    for (int i = 0; i < KNOWN_N; i++) {
        int c = cat_index(k_known[i].cat);
        if (t > 0 && c != t - 1) continue;
        lv_obj_t * row = lv_obj_create(page);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, SX(W - 14), SY(rowh));
        lv_obj_set_pos(row, 0, SY(y));
        lv_obj_set_style_bg_color(row, lv_color_hex(THEME_ROW_BG), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(row, 8, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(row, LV_OBJ_FLAG_EVENT_BUBBLE);       /* a swipe on a row scrolls the list; a tap on the row does nothing */
        int tagw = t == 0 ? 100 : 0;
        int namew = W - 14 - 14 - bw - 20 - tagw;
        char fit[96], host[64];
        lv_obj_t * nm = lv_label_create(row);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_CLIP);
        lv_obj_set_size(nm, SX(namew), lv_font_get_line_height(SF(16)));
        lv_obj_set_style_text_font(nm, SF(16), 0);
        lv_obj_set_style_text_color(nm, lv_color_hex(THEME_TEXT_HI), 0);
        ui_text_fit(SF(16), SX(namew), k_known[i].name, fit, sizeof fit);
        lv_label_set_text(nm, fit);
        lv_obj_align(nm, LV_ALIGN_TOP_LEFT, SX(14), SY(6));
        lv_obj_t * hl = lv_label_create(row);
        lv_label_set_long_mode(hl, LV_LABEL_LONG_CLIP);
        lv_obj_set_size(hl, SX(namew), lv_font_get_line_height(SF(12)));
        lv_obj_set_style_text_font(hl, SF(12), 0);
        lv_obj_set_style_text_color(hl, lv_color_hex(THEME_TEXT_DIM), 0);
        host_of(k_known[i].url, host, sizeof host);
        ui_text_fit(SF(12), SX(namew), host, fit, sizeof fit);
        lv_label_set_text(hl, fit);
        lv_obj_align(hl, LV_ALIGN_TOP_LEFT, SX(14), SY(32));
        if (t == 0) {                                          /* on the tab Alles each row says its category */
            lv_obj_t * tg = lv_label_create(row);
            lv_obj_set_style_text_font(tg, SF(12), 0);
            lv_obj_set_style_text_color(tg, lv_color_hex(THEME_TEXT_DIM), 0);
            lv_obj_set_style_bg_color(tg, lv_color_hex(THEME_BTN_BG), 0);
            lv_obj_set_style_bg_opa(tg, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(tg, 5, 0);
            lv_obj_set_style_pad_hor(tg, SX(8), 0);
            lv_obj_set_style_pad_ver(tg, SY(3), 0);
            lv_label_set_text(tg, cat_label(c));
            lv_obj_align(tg, LV_ALIGN_RIGHT_MID, -SX(bw + 20), 0);
        }
        kn_btn[t][k] = ui_form_button(row, tr("Toevoegen", "Add"), bw, UI_FORM_BTN_DO, on_known_add, (void *)(intptr_t)i);
        lv_obj_align(kn_btn[t][k], LV_ALIGN_RIGHT_MID, -SX(8), 0);
        kn_ch[t][k] = ui_form_chosen(row, tr("Toegevoegd", "Added"), bw);
        lv_obj_align(kn_ch[t][k], LV_ALIGN_RIGHT_MID, -SX(8), 0);
        kn_id[t][k] = i;
        k++; y += pitch;
        if (k >= KN_ROWS) break;
    }
    kn_n[t] = k;
}
static void kn_gone(lv_event_t * e) {                         /* the window is deleted: forget its rows */
    (void)e;
    memset(kn_btn, 0, sizeof kn_btn); memset(kn_ch, 0, sizeof kn_ch); memset(kn_n, 0, sizeof kn_n);
}
void open_news_known_modal(lv_event_t * e) {
    kn_over_add = e != NULL;
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Bekende feeds", "Known feeds"), 560);
    const int W = modal_form_w();
    modal_set_subtitle(tr("Kies Toevoegen bij een feed", "Choose Add next to a feed"));
    kn_status = modal_status_create();
    forget_on_delete(kn_status, &kn_status);
    static const char * names[KN_TABS];
    int cnt[5] = { 0 };
    for (int i = 0; i < KNOWN_N; i++) cnt[cat_index(k_known[i].cat)]++;
    snprintf(kn_tabname[0], sizeof kn_tabname[0], "%s (%d)", tr("Alles", "All"), KNOWN_N);
    for (int c = 0; c < 5; c++) snprintf(kn_tabname[c + 1], sizeof kn_tabname[c + 1], "%s (%d)", cat_label(c), cnt[c]);
    for (int t = 0; t < KN_TABS; t++) names[t] = kn_tabname[t];
    memset(kn_btn, 0, sizeof kn_btn); memset(kn_ch, 0, sizeof kn_ch);
    ui_tabs_create(&kn_tabs, p, 4, 70, W, DESIGN_VER - 70 - UI_TABS_OVER - 12, names, KN_TABS);
    lv_obj_add_event_cb(kn_tabs.bar, kn_gone, LV_EVENT_DELETE, NULL);
    for (int t = 0; t < KN_TABS; t++) kn_build_page(t, kn_tabs.page[t], W);
    kn_refresh();
#ifdef SIM
    if (getenv("SIM_NEWS_KNOWN_TAB")) ui_tabs_select(&kn_tabs, atoi(getenv("SIM_NEWS_KNOWN_TAB")));
#endif
}

/* ---- Feed aanpassen: a popup with the address; Toepassen tests it first (nothing is applied that does not work) ---- */
static lv_obj_t * ep_bd = NULL, * ep_ta = NULL, * ep_dot = NULL, * ep_stat = NULL, * ep_keep = NULL, * ep_apply = NULL;
static int  ep_idx = 0, ep_gen = -1;     /* ep_gen: the test this popup asked for */
static char ep_old[300];

static void ep_status(int st, const char * text) {       /* st: 0 none, 1 testing (amber), 2 failed (red) */
    if (!ep_stat) return;
    uint32_t col = st == 1 ? UI_AMBER : UI_BAD;
    if (!st) { lv_obj_add_flag(ep_dot, LV_OBJ_FLAG_HIDDEN); lv_label_set_text(ep_stat, ""); return; }
    lv_obj_clear_flag(ep_dot, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_color(ep_dot, lv_color_hex(col), 0);
    lv_obj_set_style_text_color(ep_stat, lv_color_hex(col), 0);
    lv_label_set_text(ep_stat, text);
}
static void ep_gone(lv_event_t * e) { (void)e; ep_bd = ep_ta = ep_dot = ep_stat = ep_keep = ep_apply = NULL; }   /* the popup is deleted with its window */
static void ep_close(void) {
    ui_form_popup_close(ep_bd);
    ep_bd = ep_ta = ep_dot = ep_stat = ep_keep = ep_apply = NULL;
}
static void ep_apply_url(const char * url) {
    feed_t f[FEEDS_READ_MAX];
    int n = feeds_read(f, FEEDS_READ_MAX);
    if (ep_idx < 0 || ep_idx >= n) return;
    snprintf(f[ep_idx].url, sizeof f[ep_idx].url, "%s", url);
    if (!feeds_fit(f, n)) return;
    news_changed(f, n);
    rebuild_feeds();
}
/* the answer of the test, for the popup (test_done() calls this) */
static void ep_result(int n) {
    if (!ep_bd || T.gen != ep_gen) return;               /* a test of the add window that was still running */
    const char * url = T.url;
    if (n > 0) {
        feed_t f[FEEDS_READ_MAX];
        int c = feeds_read(f, FEEDS_READ_MAX);
        if (ep_idx >= 0 && ep_idx < c) { snprintf(f[ep_idx].url, sizeof f[ep_idx].url, "%s", url); if (!feeds_fit(f, c)) { ep_status(2, add_err_text(-3)); ui_form_button_usable(ep_apply, 1); return; } }
        ep_apply_url(url); ep_close(); return;
    }
    ep_status(2, n == 0 ? tr("Geen nieuws gevonden op dit adres.", "No news found at this address.") : T.msg);
    ui_form_button_usable(ep_apply, 1);
}
static void on_ep_keep(lv_event_t * e) { (void)e; g_gen++; ep_close(); }      /* the old address stays; a test that runs is not wanted */
static void on_ep_changed(lv_event_t * e) {
    (void)e;
    char url[300];
    trim_into(url, sizeof url, lv_textarea_get_text(ep_ta));
    if (ep_gen == g_gen) g_gen++;                        /* another address: the answer of the test that runs is not wanted */
    ep_status(0, "");
    ui_form_button_usable(ep_apply, strcmp(url, ep_old) != 0);
}
static void on_ep_apply(lv_event_t * e) {
    (void)e;
    char url[300];
    trim_into(url, sizeof url, lv_textarea_get_text(ep_ta));
    const char * bad = NULL;
    if (!url_valid(url)) bad = tr("Dat is geen geldig adres. Begin met http:// of https://.", "That is not a valid address. Start with http:// or https://.");
    feed_t f[FEEDS_READ_MAX];
    int n = feeds_read(f, FEEDS_READ_MAX);
    for (int i = 0; i < n && !bad; i++) if (i != ep_idx && !strcmp(f[i].url, url)) bad = tr("Deze feed staat al in de lijst.", "This feed is already in the list.");
    if (bad) { ep_status(2, bad); return; }
    if (!strcmp(url, g_tested_url)) { ep_apply_url(url); ep_close(); return; }      /* tested in the add window: it works */
    ui_form_button_usable(ep_apply, 0);
    ep_status(1, tr("Testen...", "Testing..."));
    test_start(url);
    ep_gen = g_gen;
}
void open_news_edit_modal(int idx) {
    feed_t f[FEEDS_READ_MAX];
    int n = feeds_read(f, FEEDS_READ_MAX);
    if (idx < 0 || idx >= n || ep_bd) return;
    ep_idx = idx; ep_gen = -1;
    snprintf(ep_old, sizeof ep_old, "%s", f[idx].url);
    lv_obj_t * panel;
    ep_bd = ui_form_popup(cur_modal, tr("Feed aanpassen", "Edit feed"), 640, 262, &panel);
    lv_obj_add_event_cb(ep_bd, ep_gone, LV_EVENT_DELETE, NULL);
    lv_obj_align(panel, LV_ALIGN_TOP_MID, 0, SY(68));       /* under the header, so the keyboard fits below it */
    lv_obj_t * cap = lv_label_create(panel);
    lv_obj_set_style_text_font(cap, SF(14), 0);
    lv_obj_set_style_text_color(cap, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_label_set_text(cap, tr("Adres van de RSS-feed", "Address of the RSS feed"));
    lv_obj_align(cap, LV_ALIGN_TOP_LEFT, SX(24), SY(60));
    ep_ta = lv_textarea_create(panel);
    lv_textarea_set_one_line(ep_ta, true);
    lv_textarea_set_max_length(ep_ta, 290);
    lv_textarea_set_text(ep_ta, f[idx].url);
    lv_obj_set_size(ep_ta, SX(592), SY(UI_FORM_FIELD_H));
    lv_obj_align(ep_ta, LV_ALIGN_TOP_LEFT, SX(24), SY(82));
    lv_obj_add_event_cb(ep_ta, on_ep_changed, LV_EVENT_VALUE_CHANGED, NULL);
    ep_dot = lv_obj_create(panel);
    lv_obj_remove_style_all(ep_dot);
    lv_obj_set_size(ep_dot, SX(10), SX(10));
    lv_obj_set_style_radius(ep_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(ep_dot, LV_OPA_COVER, 0);
    lv_obj_align(ep_dot, LV_ALIGN_TOP_LEFT, SX(24), SY(142));
    lv_obj_add_flag(ep_dot, LV_OBJ_FLAG_HIDDEN);
    ep_stat = lv_label_create(panel);
    lv_obj_set_style_text_font(ep_stat, SF(16), 0);
    lv_label_set_long_mode(ep_stat, LV_LABEL_LONG_DOT);
    lv_obj_set_size(ep_stat, SX(560), lv_font_get_line_height(SF(16)));
    lv_obj_align(ep_stat, LV_ALIGN_TOP_LEFT, SX(24 + 10 + 8), SY(136));
    lv_label_set_text(ep_stat, "");
    ep_keep = ui_form_button(panel, tr("Behoud oude URL", "Keep old URL"), 290, UI_FORM_BTN_SEC, on_ep_keep, NULL);
    lv_obj_align(ep_keep, LV_ALIGN_BOTTOM_LEFT, SX(24), -SY(20));
    ep_apply = ui_form_button(panel, tr("Toepassen", "Apply"), 290, UI_FORM_BTN_DO, on_ep_apply, NULL);
    lv_obj_align(ep_apply, LV_ALIGN_BOTTOM_RIGHT, -SX(24), -SY(20));
    ui_form_button_usable(ep_apply, 0);                                  /* nothing changed yet */
    if (ui_form_kb_hook) ui_form_kb_hook(panel);             /* the field opens the keyboard */
#ifdef SIM
    if (getenv("SIM_NEWS_EDIT")) {                          /* 1 testing, 2 failed: an address that was changed */
        int st = atoi(getenv("SIM_NEWS_EDIT"));
        lv_textarea_set_text(ep_ta, "https://feeds.nos.nl/nosnieuwsalgemeen/rss");
        ui_form_button_usable(ep_apply, st == 2);
        ep_status(st, st == 1 ? tr("Testen...", "Testing...") : tr("Geen nieuws gevonden op dit adres.", "No news found at this address."));
    }
#endif
}

#ifdef SIM
/* The sim test (sim.c, `formstest`) reaches the controls of the Nieuwslezer windows. which: 0 feed list, 1 address field,
 * 2 its check line, 3 the first known-feed button, 4 Toevoegen, 5 the test popup, 6 Test, 7 the speed slider's tabs bar */
lv_obj_t * settings_news_sim_obj(int which) {
    switch (which) {
    case 0: return g_list;     case 1: return ad_url;     case 2: return ad_check;   case 3: return ad_known;
    case 4: return ad_btn[2];  case 5: return g_pop;      case 6: return ad_btn[1];  case 7: return g_tabs.bar;
    case 8: return ep_bd;      case 9: return ep_ta;      case 10: return ep_apply;  case 11: return ep_keep;   case 12: return ep_stat;
    case 16: return g_pop_stat;
    case 13: return kn_btn[0][1];   case 14: return kn_btn[0][0];   case 15: return kn_ch[0][0];
    }
    return NULL;
}
void settings_news_sim_stop(void) { on_pop_stop(NULL); }
int settings_news_sim_testing(void) { return T.state != 0; }
void settings_news_sim_tab(int t) { ui_tabs_select(&g_tabs, t); }
#endif
