/*
 * Marketplace screen — browses the catalog at CATALOG_URL (the
 * freetoon-integrations repo's catalog/index.json, fetched TLS-verified)
 * and lets the user install, update or uninstall integrations on-device with
 * one tap. Apps in the built-in fallback list and apps already installed are
 * listed too when the catalog cannot be reached or lacks them.
 *
 * Install path: tap "Install" → runs `/mnt/data/integrations-install.sh <id>`
 * Uninstall path: tap "Verwijderen" → runs `/mnt/data/integrations-install.sh remove <id>`
 * via system() in a background thread. An update restarts the UI so the new
 * plugin is loaded.
 *
 * Layout (STYLEGUIDE 9.6): the choices stand in a column at the LEFT (Alle apps, Geinstalleerd, then the
 * categories; "Overige" only when an app has none; one is lit), the apps in a list at the right. A row has the standard button height + 10, an "Info..." button (a popup with the whole text) and one
 * action button (Installeren / Verwijderen... / Update nu). "Alles updaten (N)" and the fetch status are in the header.
 *
 * The catalog parse is intentionally brittle (grep + sed-style on the JSON
 * text) because we run on a busybox userland with no jq and don't want to
 * pull in cJSON for a single screen. Catalog shape is fixed enough that
 * "find next id/name/description/version/url" walks reliably.
 */
#include "screens.h"
#include "shell_util.h"
#include "display.h"
#include "i18n.h"
#include "http.h"
#include "settings.h"
#include "theme.h"
#include "ui_page.h"
#include "icons.h"
#include "ui_form.h"
#include "ui_style.h"
#include "update_view.h"
#include "fetchcache.h"
#include "tile_slots.h"
#include "tile_app.h"
#include "app_updates.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <strings.h>
#include <time.h>

#define CATALOG_URL "https://raw.githubusercontent.com/ToonzDev/freetoon-integrations/main/catalog/index.json"
#define INSTALL_HELPER_DEFAULT "/mnt/data/integrations-install.sh"
/* $TOONUI_INSTALL_HELPER: a fake helper for the sim and the tests (tests/fixtures/marketplace/fake-install.sh). */
static const char * install_helper_path(void) {
#ifdef SIM
    const char * h = getenv("TOONUI_INSTALL_HELPER");
    if (h && *h) return h;
#endif
    return INSTALL_HELPER_DEFAULT;
}
#define INSTALL_HELPER install_helper_path()
/* Data an app keeps across a reinstall (ToonChat: its identity key, so the chat id stays);
 * integrations-install.sh "remove <id>" leaves it, "--purge" deletes it. */
#define INTEG_DATA_DIR "/mnt/data/integrations-data"


static lv_obj_t * scr_root = NULL;
static lv_obj_t * list_box = NULL;
static lv_obj_t * s_status = NULL;       /* ui_page_status_create(): "Ophalen..." / "Bijgewerkt ..." at the top right */
static lv_obj_t * s_filter_box = NULL;   /* the column of choices at the left */
static char       catalog_buf[65536];   /* the catalog is ~10 KB with 22 apps */
static int        catalog_len = 0;

/* Categories. The catalog says which one an app is in ("category": "home" ...); an app without that
 * field (the built-in list for when there is no internet, a catalog kept from before) is placed by its id in g_cat_by_id; the rest is "Overige". */
enum { CAT_HOME, CAT_CLIMATE, CAT_INFO, CAT_LEISURE, CAT_MONEY, CAT_OTHER, CAT_COUNT };
static const struct { const char * key; const char * nl; const char * en; } g_cats[CAT_COUNT] = {
    { "home",    "Slim huis",         "Smart home" },
    { "climate", "Klimaat & energie", "Climate & energy" },
    { "info",    "Nieuws & info",     "News & info" },
    { "leisure", "Vrije tijd",        "Leisure" },
    { "money",   "Geld",              "Money" },
    { "other",   "Overige",           "Other" },
};
static const struct { const char * id; int cat; } g_cat_by_id[] = {
    { "homeassistant", CAT_HOME }, { "domoticz", CAT_HOME }, { "matter", CAT_HOME }, { "camera", CAT_HOME },
    { "daikin", CAT_CLIMATE }, { "radiatoren", CAT_CLIMATE }, { "ventilation", CAT_CLIMATE },
    { "inverters", CAT_CLIMATE }, { "temperaturelogger", CAT_CLIMATE },
    { "teletekst", CAT_INFO }, { "verkeer", CAT_INFO }, { "ns", CAT_INFO }, { "nlalert", CAT_INFO },
    { "p2000", CAT_INFO }, { "postnl", CAT_INFO }, { "agenda", CAT_INFO },
    { "sonos", CAT_LEISURE }, { "boardgames", CAT_LEISURE }, { "bambuddy", CAT_LEISURE }, { "toonchat", CAT_LEISURE },
    { "crypto", CAT_MONEY }, { "stocks", CAT_MONEY },
};

/* One row of the rendered list. */
typedef struct {
    char id[64];
    char name[64];
    char description[768];      /* the whole text: Omvormers has ~600 characters */
    char version[32];
    char min_toonui[24];        /* catalog "min_toonui"; "" = any toonui */
    char category[24];          /* catalog "category" ("" = not given) */
    int  cat;                   /* CAT_*, resolved after the catalog is read */
    char own_tile[12];          /* catalog "own_tile": the app draws its own tile (tile_app.h): "home", "dim" or "home,dim" */
    lv_obj_t * row;             /* NULL while the app is not in the list (another filter) */
    lv_obj_t * name_lbl;        /* "Name  v<installed>" */
    lv_obj_t * own_lbl;         /* the pill "Eigen tegel" before desc_lbl */
    lv_obj_t * desc_lbl;        /* one line: the text, or why the app cannot be updated */
    lv_obj_t * badge_lbl;       /* the symbol left of Info...: check (installed), refresh (update) */
    lv_obj_t * btn_action;
    lv_obj_t * btn_action_lbl;
    lv_obj_t * btn_info;        /* "Info...": opens the popup with the whole text */
    lv_obj_t * spin;            /* the spinner in the action button while it installs, updates or removes */
    volatile int action_status; /* 0=idle, 1=installing, 2=uninstalling, 3=err_install, 4=err_uninstall, 5=restarting */
    int is_installed;
    int is_updating;
    int purge;                  /* uninstall: also delete its data folder (--purge) */
    int gone;                   /* installed, but no longer in the (fetched) catalog: not started
                                   any more (integrations-install.sh run), only Verwijderen */
} integration_t;

/* Apps kept from the catalog. It was 16, and the 17th app in the catalog
 * (Bordspellen, 2026-12-10) silently never showed. */
#define MAX_INTEGRATIONS 48
static integration_t entries[MAX_INTEGRATIONS];
static int           entry_count = 0;
static volatile int  s_fetch_active = 0;
static volatile long s_fetch_ok_epoch = 0;     /* when the catalog last came in whole */
static volatile int  s_fetch_result = 0;       /* 0 none yet, 1 fetched, 2 failed (the built-in list is shown), 3 failed (the list of the last good fetch stays) */
static int           s_have_cache = 0;         /* the list on the screen came from the cache (fetchcache.h) */
/* RAM cache of the last good catalog: shown at once, then refreshed. */
#ifdef SIM
/* With $SIM_CATALOG (the fixture catalog) each run has a cache file of its own: tests that run side by side would
 * otherwise find or replace each other's cache. */
static const char * cache_name(void) {
    static char own[48];
    const char * cf = getenv("SIM_CATALOG");
    if (!cf || !*cf) return "marketplace_catalog";
    snprintf(own, sizeof own, "marketplace_catalog_fixture%d", (int)getpid());
    return own;
}
#define CATALOG_CACHE cache_name()
#else
#define CATALOG_CACHE "marketplace_catalog"
#endif
#define CATALOG_CACHE_KEY "v1"
#define CATALOG_CACHE_MAX_AGE (30L * 86400L)
static lv_timer_t *  s_refresh_timer = NULL;
static int           s_prev_count = -1;
static unsigned      s_prev_sig = 0;           /* installed / update state of every app: a change rebuilds the rows */
static lv_obj_t *    s_btn_upd_all = NULL;       /* "Alles updaten (N)" */
static lv_obj_t *    s_btn_upd_all_lbl = NULL;
static lv_coord_t    s_status_x0 = 0;            /* where the status text sits while there is no "Alles updaten" */
static int           s_status_x0_set = 0;        /* read at the first refresh, when the layout is done */
static volatile int  s_update_all_active = 0;
static int           s_update_all_count = 0;     /* entries[] the update-all thread walks */

/* The choices at the left: one of them is lit. "Alle apps", "Geinstalleerd" or one category. */
enum { SEL_ALL = -2, SEL_INSTALLED = -1 };       /* >= 0: a category (CAT_*) */
static int s_sel = SEL_ALL;
static lv_obj_t * s_sel_btn[2];                   /* Alle apps, Geinstalleerd */
static lv_obj_t * s_sel_cnt[2];
static lv_obj_t * s_cat_btn[CAT_COUNT];
static lv_obj_t * s_cat_cnt[CAT_COUNT];
static int        s_has_other = 0;                /* the "Overige" button is there */

/* fetch_thread fills this staging list, never entries[] itself: install and
 * uninstall threads hold a pointer into entries[] and the UI thread reads it.
 * refresh_cb copies it over once nothing points into entries[] any more. */
static integration_t s_fetched[MAX_INTEGRATIONS];
static int           s_fetched_count = 0;
static int           s_fetched_ready = 0;        /* __atomic: set by fetch_thread, cleared on the UI thread */

static void start_catalog_fetch(void);

/* Built-in fallback catalog items in case remote catalog is unreachable */
static const struct {
    const char * id;
    const char * name;
    const char * version;
    const char * description;      /* Dutch */
    const char * description_en;
} g_builtin_catalog[] = {
    { "temperaturelogger", "Temperature Logger", "1.0.0",
      "24-uurs temperatuurlogger met grafiek (kamer, setpoint, buiten).",
      "24-hour temperature logger with chart (room, setpoint, outdoor)." },
    { "crypto", "Crypto Tracker", "1.0.0",
      "Live crypto koersen en 24h verandering via CoinGecko.",
      "Live crypto prices and 24h change via CoinGecko." },
    { "stocks", "AEX & Aandelen", "1.0.0",
      "Actuele koersen van AEX en aandelen met grafiek en aandeelselectie.",
      "Current AEX and stock prices with chart and stock selection." },
    { "teletekst", "NOS Teletekst", "1.0.5",
      "Actueel nieuws, sport, weer en verkeer via NOS Teletekst.",
      "Latest news, sport, weather and traffic via NOS Teletekst." },
    { "sonos", "Sonos Player", "1.0.0",
      "Native Sonos UPnP / SOAP controller met favorieten, radio en volume.",
      "Native Sonos UPnP / SOAP controller with favourites, radio and volume." },
    { "domoticz", "Domoticz Home Automation", "1.0.0",
      "Schakelaars, dimmers en zonwering via Domoticz HTTP JSON API.",
      "Switches, dimmers and sun shades via the Domoticz HTTP JSON API." },
    { "homeassistant", "Home Assistant", "1.0.0",
      "Verbindt FreeToon met Home Assistant via REST & WebSocket.",
      "Connects FreeToon to Home Assistant via REST & WebSocket." },
    { "agenda", "Agenda & Kalender", "1.0.0",
      "Synchroniseert afspraken uit Home Assistant en iCal/Google Calendar.",
      "Syncs appointments from Home Assistant and iCal/Google Calendar." },
    { "ventilation", "Itho Ventilatie", "1.0.0",
      "Itho CVE-S ventilatieregeling via MQTT en virtuele afstandsbediening.",
      "Itho CVE-S ventilation control via MQTT and a virtual remote." },
    { "camera", "Deurbel & Camera", "1.0.0",
      "Deurbel- en camerameldingen via webhook op poort 8765 en live video overlay.",
      "Doorbell and camera alerts via a webhook on port 8765 and a live video overlay." },
};

/* ===================================================================== */
/* JSON walker — finds the next "field" : "value" or "field": value pair. */
/* ===================================================================== */
static const char * find_json_str(const char * src, const char * key,
                                  char * out, size_t outsz) {
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char * p = strstr(src, pat);
    if (!p) return NULL;
    p = strchr(p, ':');
    if (!p) return NULL;
    p++;
    while (*p == ' ' || *p == '\n' || *p == '\t') p++;
    if (*p != '"') return NULL;
    p++;
    size_t n = 0;
    while (*p && *p != '"' && n + 1 < outsz) {
        if (*p == '\\' && p[1]) { p++; }   /* tolerate basic escapes */
        out[n++] = *p++;
    }
    out[n] = 0;
    return p;
}

/* Map unsupported Unicode glyphs from catalog JSON to ASCII equivalents */
static void sanitize_unicode_to_ascii(char * s) {
    if (!s) return;
    char * r = s;
    char * w = s;
    while (*r) {
        if ((unsigned char)r[0] == 0xE2 && (unsigned char)r[1] == 0x80 && (unsigned char)r[2] == 0x94) {
            *w++ = '-';
            r += 3;
        } else if ((unsigned char)r[0] == 0xE2 && (unsigned char)r[1] == 0x80 && (unsigned char)r[2] == 0xA6) {
            *w++ = '.'; *w++ = '.'; *w++ = '.';
            r += 3;
        } else if ((unsigned char)r[0] == 0xE2 && (unsigned char)r[1] == 0x86 && (unsigned char)r[2] == 0x92) {
            *w++ = '-'; *w++ = '>';
            r += 3;
        } else {
            *w++ = *r++;
        }
    }
    *w = '\0';
}

/* The category of an app: what the catalog says, else the built-in table by id, else Overige. */
static int resolve_cat(const integration_t * e) {
    if (e->category[0])
        for (int c = 0; c < CAT_OTHER; c++)
            if (strcmp(e->category, g_cats[c].key) == 0) return c;
    if (!e->category[0])
        for (size_t i = 0; i < sizeof g_cat_by_id / sizeof g_cat_by_id[0]; i++)
            if (strcmp(e->id, g_cat_by_id[i].id) == 0) return g_cat_by_id[i].cat;
    return CAT_OTHER;
}
static const char * cat_name(int c) {
    if (c < 0 || c >= CAT_COUNT) c = CAT_OTHER;
    return tr(g_cats[c].nl, g_cats[c].en);
}

/* Parse catalog_buf into s_fetched[]. Tolerant of formatting and missing
 * fields — anything we couldn't find stays as empty string. */
static void parse_catalog(void) {
    s_fetched_count = 0;
    const char * scan = strstr(catalog_buf, "\"integrations\"");
    if (!scan) return;
    while (s_fetched_count < MAX_INTEGRATIONS) {
        const char * next = strstr(scan, "\"id\"");
        if (!next) break;
        integration_t * e = &s_fetched[s_fetched_count];
        memset(e, 0, sizeof *e);
        const char * after_id = find_json_str(next, "id", e->id, sizeof e->id);
        if (!after_id) break;
        /* The id becomes a directory name and an argument to the install
         * helper. Anything but [A-Za-z0-9_-] is a malformed or hostile
         * catalog entry — skip it. */
        if (!sh_is_ident(e->id, 32)) {
            fprintf(stderr, "[marketplace] skipping catalog entry with invalid id\n");
            memset(e, 0, sizeof *e);
            scan = after_id;
            continue;
        }
        /* Search only within this entry's object so a field it lacks (e.g.
         * the optional min_toonui) is not taken from the next entry. */
        char obj[2048];   /* one catalog entry: Omvormers has ~700 characters of text */
        const char * open = next;
        while (open > scan && *open != '{') open--;
        const char * end = (*open == '{') ? app_json_obj_end(open) : NULL;
        size_t ol = end ? (size_t)(end - next) : strlen(next);
        if (ol >= sizeof obj) ol = sizeof obj - 1;
        memcpy(obj, next, ol);
        obj[ol] = 0;
        find_json_str(obj, "name",        e->name,        sizeof e->name);
        find_json_str(obj, "description", e->description, sizeof e->description);
        find_json_str(obj, "version",     e->version,     sizeof e->version);
        find_json_str(obj, "min_toonui",  e->min_toonui,  sizeof e->min_toonui);
        char only[4] = "";
        find_json_str(obj, "only_toon",   only,           sizeof only);
        app_catalog_only_toon(only, e->min_toonui, sizeof e->min_toonui);
        find_json_str(obj, "category",    e->category,    sizeof e->category);
        find_json_str(obj, "own_tile",    e->own_tile,    sizeof e->own_tile);
        sanitize_unicode_to_ascii(e->name);
        sanitize_unicode_to_ascii(e->description);
        s_fetched_count++;
        scan = after_id;   /* move past this id so the next pass picks the next */
    }
}

/* ===================================================================== */
/* Background fetcher                                                    */
/* ===================================================================== */
/* catalog_buf holds a catalog (rc 0): parse it, merge the built-in list (offline only) and the installed apps, resolve the
 * categories. Fills s_fetched[]. Returns 1 when the catalog came in whole ("online"). from_cache: the catalog is the one of
 * the last good fetch, not a new one (the ids for the installer are saved from a new one only). */
static int build_list(int rc, int from_cache) {
    catalog_len = (int)strlen(catalog_buf);
    if (rc == 0 && catalog_len > 0) {
        parse_catalog();
    }
    /* The online catalog is the truth when it came in whole: what is not in
     * it was taken out. Then the built-in list below (an offline fallback)
     * is not added, installed apps missing from it are marked gone, and the
     * ids go to integrations-install.sh, which no longer starts those. */
    int online = (rc == 0 && s_fetched_count >= 5);
    if (online && !from_cache) {
        const char * ids[MAX_INTEGRATIONS];
        for (int i = 0; i < s_fetched_count; i++) ids[i] = s_fetched[i].id;
        app_catalog_save_ids(ids, s_fetched_count);
    }

    /* Merge standard built-in catalog fallbacks so uninstalled apps don't vanish */
    for (size_t k = 0; !online && k < sizeof(g_builtin_catalog)/sizeof(g_builtin_catalog[0]) && s_fetched_count < MAX_INTEGRATIONS; k++) {
        int exists = 0;
        for (int j = 0; j < s_fetched_count; j++) {
            if (strcmp(s_fetched[j].id, g_builtin_catalog[k].id) == 0) { exists = 1; break; }
        }
        if (!exists) {
            integration_t * e = &s_fetched[s_fetched_count];
            memset(e, 0, sizeof *e);
            snprintf(e->id, sizeof e->id, "%s", g_builtin_catalog[k].id);
            snprintf(e->name, sizeof e->name, "%s", g_builtin_catalog[k].name);
            snprintf(e->version, sizeof e->version, "%s", g_builtin_catalog[k].version);
            snprintf(e->description, sizeof e->description, "%s", tr(g_builtin_catalog[k].description,
                                                        g_builtin_catalog[k].description_en));
            s_fetched_count++;
        }
    }

    /* Merge any additional locally installed integrations from tile_slots */
    int n = tile_slots_integration_count();
    for (int i = 0; i < n && s_fetched_count < MAX_INTEGRATIONS; i++) {
        const integration_meta_t * meta = tile_slots_integration_at(i);
        if (!meta) continue;
        int exists = 0;
        for (int j = 0; j < s_fetched_count; j++) {
            if (strcmp(s_fetched[j].id, meta->id) == 0) { exists = 1; break; }
        }
        if (exists) continue;

        integration_t * e = &s_fetched[s_fetched_count];
        memset(e, 0, sizeof *e);
        snprintf(e->id, sizeof e->id, "%s", meta->id);
        snprintf(e->name, sizeof e->name, "%s", meta->name[0] ? meta->name : meta->id);
        if (strcmp(meta->id, "temperaturelogger") == 0) {
            snprintf(e->description, sizeof e->description, "%s",
                     tr("24-uurs temperatuurlogger met grafiek (kamer, setpoint, buiten).",
                        "24-hour temperature logger with chart (room, setpoint, outdoor)."));
        } else if (strcmp(meta->id, "crypto") == 0) {
            snprintf(e->description, sizeof e->description, "%s",
                     "Crypto tracker via CoinGecko API.");
        } else {
            snprintf(e->description, sizeof e->description, "%s", meta->tile_title);
        }
        snprintf(e->version, sizeof e->version, "%s", meta->version[0] ? meta->version : "1.0.0");
        e->gone = online;
        s_fetched_count++;
    }

    for (int i = 0; i < s_fetched_count; i++) s_fetched[i].cat = resolve_cat(&s_fetched[i]);
    return online;
}

static void * fetch_thread(void * arg) {
    (void)arg;
    /* Always ensure installed integration metadata is fresh */
    tile_slots_init();

    /* Append cache-busting timestamp query param to bypass CDN caching */
    char url[256];
    snprintf(url, sizeof url, "%s?t=%ld", CATALOG_URL, (long)time(NULL));

    /* Try to fetch online catalog */
    /* TLS-verified: the catalog decides what gets installed as root. */
    int rc = -1;
#ifdef SIM
    {   /* $SIM_CATALOG: a catalog file for the sim and the tests (all apps, no network): tests/fixtures/marketplace/ */
        const char * cf = getenv("SIM_CATALOG");
        FILE * f = (cf && *cf) ? fopen(cf, "rb") : NULL;
        if (!f) rc = http_fetch_secure(url, catalog_buf, sizeof catalog_buf, 10);
        if (f) {
            size_t got = fread(catalog_buf, 1, sizeof catalog_buf - 1, f);
            catalog_buf[got] = 0;
            fclose(f);
            rc = got > 0 ? 0 : -1;
            { const char * sl = getenv("SIM_CATALOG_SLOW"); usleep((sl && *sl) ? 3000000 : 300000); }   /* the status "Ophalen..." is there to see */
        }
        if (getenv("SIM_CATALOG_FAIL")) {      /* the fetch gets no answer (test of the cache: the old list stays) */
            catalog_buf[0] = 0; rc = -1;
            usleep(300000);
        }
    }
#else
    rc = http_fetch_secure(url, catalog_buf, sizeof catalog_buf, 10);
#endif
    if (rc != 0 && s_have_cache) {                         /* no answer: the list of the last good fetch stays */
        s_fetch_result = 3;
        s_fetch_active = 0;
        return NULL;
    }
    int online = build_list(rc, 0);
    if (online) {
        fc_save(CATALOG_CACHE, CATALOG_CACHE_KEY, catalog_buf, strlen(catalog_buf));   /* the next opening shows it at once */
        s_fetch_ok_epoch = (long)time(NULL); s_fetch_result = 1;
    } else s_fetch_result = 2;
    __atomic_store_n(&s_fetched_ready, 1, __ATOMIC_RELEASE);   /* list complete: refresh_cb takes it */
    s_fetch_active = 0;
    return NULL;
}

/* The last good catalog from the RAM cache: the list is there at once, the fetch then replaces it. UI thread, before the
 * fetch thread starts (it shares s_fetched[] and catalog_buf). */
static int entries_busy(void);
static void take_fetched(void) {
    memcpy(entries, s_fetched, sizeof entries);
    entry_count = s_fetched_count;
    __atomic_store_n(&s_fetched_ready, 0, __ATOMIC_RELAXED);
    s_prev_count = -1;   /* rebuild the rows, even when the count is the same */
}
static void load_cached_catalog(void) {
    s_have_cache = 0;
    time_t mt = 0;
    long n = fc_load(CATALOG_CACHE, CATALOG_CACHE_KEY, catalog_buf, sizeof catalog_buf, CATALOG_CACHE_MAX_AGE, &mt);
    if (n <= 0) return;
    tile_slots_init();
    if (!build_list(0, 1)) return;                          /* not a whole catalog: do not show it */
    s_have_cache = 1;
    s_fetch_ok_epoch = (long)mt;
    /* Taken here, not by a later refresh: the fetch thread that starts next writes in the same s_fetched[]. */
    if (!entries_busy()) take_fetched();
}

static void start_catalog_fetch(void) {
    if (s_fetch_active) return;
    s_fetch_active = 1;
    /* On the UI thread, like the copy in refresh_cb: a list not yet taken is
     * dropped before the new fetch starts rewriting s_fetched[]. */
    __atomic_store_n(&s_fetched_ready, 0, __ATOMIC_RELAXED);
    load_cached_catalog();
    pthread_t t;
    if (pthread_create(&t, NULL, fetch_thread, NULL) == 0) {
        pthread_detach(t);
    } else {
        s_fetch_active = 0;
    }
}

/* ===================================================================== */
/* Install / Uninstall actions                                           */
/* ===================================================================== */
static int install_helper_ok(void) {
    struct stat st;
    return stat(INSTALL_HELPER, &st) == 0 && (st.st_mode & S_IXUSR);
}


/* The action button while an app installs, updates, removes or restarts: no text (a word does not fit on a Toon 1), a
 * spinner like the one of the fetch status at the top right. */
static void busy_look(integration_t * ent, int on) {
    if (!ent || !ent->btn_action) return;
    if (!on) {
        if (ent->spin) { lv_obj_del(ent->spin); ent->spin = NULL; }
        return;
    }
    if (ent->btn_action_lbl && strcmp(lv_label_get_text(ent->btn_action_lbl), "") != 0) lv_label_set_text(ent->btn_action_lbl, "");
    lv_obj_set_style_bg_color(ent->btn_action, lv_color_hex(UI_FORM_BTN_SEC), 0);
    if (ent->spin) return;
    ent->spin = lv_spinner_create(ent->btn_action, 1000, 60);
    lv_obj_set_size(ent->spin, SX(32), SX(32));
    lv_obj_set_style_arc_width(ent->spin, 4, LV_PART_MAIN);
    lv_obj_set_style_arc_width(ent->spin, 4, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(ent->spin, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_arc_opa(ent->spin, LV_OPA_20, LV_PART_MAIN);
    lv_obj_set_style_arc_color(ent->spin, lv_color_hex(UI_OK), LV_PART_INDICATOR);
    lv_obj_clear_flag(ent->spin, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(ent->spin);
}

static void * install_thread(void * arg) {
    integration_t * e = (integration_t *)arg;
    int is_upd = e->is_updating;
    if (!sh_is_ident(e->id, 32)) { e->action_status = 3; return NULL; }
    char cmd[256];
    snprintf(cmd, sizeof cmd, "%s %s", INSTALL_HELPER, e->id);
    int rc = system(cmd);
    tile_slots_init();
    app_updates_recompute();   /* home banner / Settings tile follow */
    if (rc == 0) {
        if (is_upd) {
            e->action_status = 5;
            fprintf(stderr, "[marketplace] plugin '%s' updated — restarting UI\n", e->id);
            usleep(700000); /* 700 ms to display "Herstarten..." badge */
            ui_request_restart();
            return NULL;
        }
        e->action_status = 0;
    } else {
        e->action_status = 3;
    }
    return NULL;
}

static void * uninstall_thread(void * arg) {
    integration_t * e = (integration_t *)arg;
    if (!sh_is_ident(e->id, 32)) { e->action_status = 3; return NULL; }
    char cmd[256];
    snprintf(cmd, sizeof cmd, "%s remove %s%s", INSTALL_HELPER, e->id, e->purge ? " --purge" : "");
    int rc = system(cmd);
    /* No rm -rf fallback here: when the helper refuses, it is because the
     * integration's inittab rows could not be dropped, and deleting the files
     * anyway leaves init respawning a binary that no longer exists. */

    if (rc == 0 && e->purge) tile_app_cfg_file(e->id, 1);

    /* Unbind from any tile slot in settings if currently bound (only when the
     * helper actually removed it — otherwise the integration is still there) */
    for (int s = 0; rc == 0 && s < TILE_SLOT_COUNT; s++) {
        const char * b = tile_slots_binding_raw(s);
        if (b && (strcmp(b, e->id) == 0 || (strncmp(b, "local:", 6) == 0 && strcmp(b + 6, e->id) == 0))) {
            tile_slots_bind(s, "");
        }
    }

    /* Rescan installed integrations so tile_slots drops it */
    tile_slots_init();
    app_updates_recompute();

    if (rc == 0 || tile_slots_integration_by_id(e->id) == NULL) {
        e->action_status = 0;
    } else {
        e->action_status = 4;
    }
    return NULL;
}

static void start_uninstall(integration_t * ent, int purge) {
    ent->purge = purge;
    ent->action_status = 2;
    busy_look(ent, 1);
    pthread_t t;
    if (pthread_create(&t, NULL, uninstall_thread, ent) == 0)
        pthread_detach(t);
    else
        ent->action_status = 4;
}

static int has_data_dir(const char * id) {
    char path[160];
    struct stat st;
    if (tile_app_cfg_file(id, 0)) return 1;                    /* what its own tile keeps */
    snprintf(path, sizeof path, "%s/%s", INTEG_DATA_DIR, id);
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/* ---- "Verwijderen...": the question before an app goes. Left "Behoud <app>", right the red "Verwijder". An app with a
 * data folder also gets a switch: keep the data (the default) or delete it too. ---- */
static lv_obj_t *       s_rm_dlg = NULL;
static lv_obj_t *       s_rm_sw = NULL;
static integration_t *  s_rm_ent = NULL;

static void rm_dlg_close(void) {
    if (s_rm_dlg) lv_obj_del_async(s_rm_dlg);   /* from inside one of its buttons' handlers */
    s_rm_dlg = NULL; s_rm_sw = NULL; s_rm_ent = NULL;
}
static void on_rm_cancel(lv_event_t * e) { (void)e; rm_dlg_close(); }
static void on_rm_ok(lv_event_t * e) {
    (void)e;
    integration_t * ent = s_rm_ent;
    int purge = s_rm_sw && lv_obj_has_state(s_rm_sw, LV_STATE_CHECKED);
    rm_dlg_close();
    if (!ent || ent->action_status != 0) return;
    start_uninstall(ent, purge);
}
static lv_obj_t * rm_dlg_btn(lv_obj_t * parent, const char * text, int w, uint32_t bg, lv_align_t al, lv_event_cb_t cb) {
    lv_obj_t * b = ui_form_button(parent, text, w, bg, cb, NULL);   /* the standard button (STYLEGUIDE 9.1 rule 10) */
    lv_obj_align(b, al, 0, 0);
    return b;
}
static void rm_dlg_open(integration_t * ent, int has_data) {
    if (s_rm_dlg || !scr_root) return;
    s_rm_ent = ent;
    /* full-screen backdrop on the screen itself (goes with it), eats the taps behind it */
    s_rm_dlg = lv_obj_create(scr_root);
    lv_obj_remove_style_all(s_rm_dlg);
    lv_obj_set_size(s_rm_dlg, DISP_HOR, DISP_VER);
    lv_obj_set_pos(s_rm_dlg, 0, 0);
    lv_obj_set_style_bg_color(s_rm_dlg, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_rm_dlg, LV_OPA_60, 0);
    lv_obj_add_flag(s_rm_dlg, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(s_rm_dlg, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * p = lv_obj_create(s_rm_dlg);
    lv_obj_set_size(p, SX(640), SY(has_data ? 340 : 280));
    lv_obj_align(p, LV_ALIGN_CENTER, 0, SY(30));
    lv_obj_set_style_bg_color(p, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(p, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, 16, 0);
    lv_obj_set_style_pad_all(p, SX(20), 0);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * t = lv_label_create(p);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_width(t, SX(600));
    lv_label_set_text_fmt(t, tr("Verwijder %s?", "Uninstall %s?"), ent->name);
    lv_obj_set_style_text_font(t, SF(26), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t * b = lv_label_create(p);
    lv_obj_set_width(b, SX(600));
    lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
    lv_label_set_text(b, has_data
        ? tr("Je gegevens van deze app blijven bewaard, zodat je ze terugkrijgt als je de app later opnieuw "
             "installeert (bij ToonChat: je chat-id, contacten en berichten).",
             "Your data of this app is kept, so you get it back when you install the app again later "
             "(for ToonChat: your chat id, contacts and messages).")
        : tr("De app gaat van deze Toon af. Je kunt hem later weer installeren.",
             "The app is removed from this Toon. You can install it again later."));
    lv_obj_set_style_text_font(b, SF(18), 0);
    lv_obj_set_style_text_color(b, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, 0, SY(50));

    if (has_data) {
        lv_obj_t * sl = lv_label_create(p);
        lv_label_set_text(sl, tr("Ook mijn gegevens wissen", "Also delete my data"));
        lv_obj_set_style_text_font(sl, SF(20), 0);
        lv_obj_set_style_text_color(sl, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_align(sl, LV_ALIGN_LEFT_MID, 0, SY(40));
        s_rm_sw = lv_switch_create(p);
        lv_obj_set_size(s_rm_sw, SX(84), SY(42));
        lv_obj_align(s_rm_sw, LV_ALIGN_RIGHT_MID, 0, SY(40));
    }

    char keep[96];
    snprintf(keep, sizeof keep, tr("Behoud %s", "Keep %s"), ent->name);
    rm_dlg_btn(p, keep, 340, UI_FORM_BTN_SEC, LV_ALIGN_BOTTOM_LEFT, on_rm_cancel);
    rm_dlg_btn(p, tr("Verwijder", "Uninstall"), 220, UI_BAD_BG, LV_ALIGN_BOTTOM_RIGHT, on_rm_ok);
    ui_page_raise_header(scr_root);                          /* the X of the window still works */
}


static int semver_cmp(const char * a, const char * b) {
    if (!a && !b) return 0;
    if (!a || !a[0]) return -1;
    if (!b || !b[0]) return 1;
    while (*a == 'v' || *a == 'V' || *a == ' ') a++;
    while (*b == 'v' || *b == 'V' || *b == ' ') b++;
    int a1 = 0, a2 = 0, a3 = 0;
    int b1 = 0, b2 = 0, b3 = 0;
    sscanf(a, "%d.%d.%d", &a1, &a2, &a3);
    sscanf(b, "%d.%d.%d", &b1, &b2, &b3);
    if (a1 != b1) return a1 - b1;
    if (a2 != b2) return a2 - b2;
    if (a3 != b3) return a3 - b3;
    return strcmp(a, b);
}

/* ===================================================================== */
/* Actions: what a button does to one app                                */
/* ===================================================================== */
static int entry_installed(const integration_t * ent) {
    return tile_slots_integration_by_id(ent->id) != NULL;
}

/* "Vereist FreeToon 1.0.53", but "Vereist Toon 2" for an app that is for the other Toon */
static const char * needs_what(const integration_t * ent) {
    return strncmp(ent->min_toonui, "Toon ", 5) ? "FreeToon " : "";
}

static void do_update(integration_t * ent) {
    if (!ent || ent->action_status != 0) return; /* busy */
    if (!app_catalog_compatible(ent->min_toonui)) return;
    if (!install_helper_ok()) {
        if (ent->btn_action_lbl)
            lv_label_set_text(ent->btn_action_lbl, tr("Helper nodig", "Need helper"));
        return;
    }
    ent->is_updating = 1;
    ent->action_status = 1;
    busy_look(ent, 1);
    pthread_t t;
    if (pthread_create(&t, NULL, install_thread, ent) == 0)
        pthread_detach(t);
    else
        ent->action_status = 3;
}

static void do_remove(integration_t * ent) {
    if (!ent || ent->action_status != 0) return; /* busy */
    ent->is_updating = 0;
    if (!install_helper_ok()) {
        if (ent->btn_action_lbl)
            lv_label_set_text(ent->btn_action_lbl, tr("Helper nodig", "Need helper"));
        return;
    }
    rm_dlg_open(ent, has_data_dir(ent->id));       /* the question first; with data: keep it or delete it too */
}

static void do_install(integration_t * ent) {
    if (!ent || ent->action_status != 0) return; /* busy */
    ent->is_updating = 0;
    /* Plugin ABI gate: the loader would refuse this build's plugin. */
    if (!app_catalog_compatible(ent->min_toonui)) return;
    if (!install_helper_ok()) {
        if (ent->btn_action_lbl)
            lv_label_set_text(ent->btn_action_lbl, tr("Helper nodig", "Need helper"));
        return;
    }
    ent->action_status = 1;
    busy_look(ent, 1);
    pthread_t t;
    if (pthread_create(&t, NULL, install_thread, ent) == 0)
        pthread_detach(t);
    else
        ent->action_status = 3;
}

static int entry_has_update(const integration_t * ent);

/* The one button of a row: Update nu, Verwijderen or Installeren, whichever the app needs. */
static void do_primary(integration_t * ent) {
    if (!ent || ent->action_status != 0) return;
    if (entry_installed(ent)) {
        if (entry_has_update(ent) && !ent->gone) do_update(ent);
        else do_remove(ent);
    } else {
        do_install(ent);
    }
}
static void on_action_clicked(lv_event_t * e) { do_primary((integration_t *)lv_event_get_user_data(e)); }

/* ===================================================================== */
/* One row: its texts and its button follow the state of the app          */
/* ===================================================================== */
static void set_text(lv_obj_t * l, const char * t) {
    if (l && strcmp(lv_label_get_text(l), t) != 0) lv_label_set_text(l, t);
}
static void set_bg(lv_obj_t * o, uint32_t hex) {
    if (!o) return;
    lv_color_t c = lv_color_hex(hex);
    if (lv_obj_get_style_bg_color(o, 0).full != c.full) lv_obj_set_style_bg_color(o, c, 0);
}
static void set_color(lv_obj_t * l, uint32_t hex) {
    if (!l) return;
    lv_color_t c = lv_color_hex(hex);
    if (lv_obj_get_style_text_color(l, 0).full != c.full) lv_obj_set_style_text_color(l, c, 0);
}
/* The action button: its text and its colour (the text colour follows the colour, as ui_form_button does). */
static void set_action(integration_t * ent, const char * text, uint32_t bg) {
    set_text(ent->btn_action_lbl, text);
    set_bg(ent->btn_action, bg);
    set_color(ent->btn_action_lbl, theme_text_on(bg));
}
/* The symbol left of Info...: a green check (installed), an amber refresh (update), nothing. */
static void set_marker(integration_t * ent, int kind) {
    if (!ent->badge_lbl) return;
    set_text(ent->badge_lbl, kind == 1 ? LV_SYMBOL_OK : kind == 2 ? LV_SYMBOL_REFRESH : "");
    set_color(ent->badge_lbl, kind == 2 ? UI_AMBER : UI_OK);
}
static void set_desc(integration_t * ent, const char * text, uint32_t color) {
    set_text(ent->desc_lbl, text);
    set_color(ent->desc_lbl, color);
}

/* The column of choices at the left, the list at the right */
#define COL_X   16      /* design px */
#define COL_W   262
#define COL_TOP 76
#define COL_H   (DESIGN_VER - COL_TOP - 8)
#define LIST_X  (COL_X + COL_W + 12)
#define LIST_W  (DESIGN_HOR - LIST_X - 14)
#define ROW_H   (UI_FORM_BTN_H + 10)          /* a list row: the standard button + 5 above and below (rule 6 of 9.2) */
#define BTN_ACT_W  160
#define BTN_INFO_W 112
#define ROW_RIGHT  (8 + BTN_ACT_W + 8 + BTN_INFO_W + 8 + 30)      /* what the buttons and the symbol take at the right of a row */
/* The app draws its own tile: says the catalog, or the installed app itself (one that is not in the catalog). */
static int own_tile(const integration_t * e) { return e->own_tile[0] || tile_app_has(e->id) ? 1 : 0; }
static lv_obj_t * pill(lv_obj_t * parent, const char * text) {
    lv_obj_t * l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, SF(14), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_bg_color(l, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(l, 14, 0);
    lv_obj_set_style_pad_hor(l, SX(12), 0);
    lv_obj_set_style_pad_ver(l, SY(4), 0);
    return l;
}
#define OWN_TILE_TXT tr("Eigen tegel", "Own tile")
/* The pill at the start of the second line, the text after it: a name can be too long to have it behind it. */
static void place_own(integration_t * ent) {
    int own = own_tile(ent), x = 0;
    if (own == (ent->own_lbl != NULL)) return;
    if (own) {
        ent->own_lbl = pill(ent->row, OWN_TILE_TXT);
        lv_obj_set_style_pad_ver(ent->own_lbl, SY(1), 0);
        lv_obj_align(ent->own_lbl, LV_ALIGN_TOP_LEFT, SX(12), SY(33));
        lv_obj_update_layout(ent->own_lbl);
        x = lv_obj_get_width(ent->own_lbl) + SX(6);
    } else { lv_obj_del(ent->own_lbl); ent->own_lbl = NULL; }
    lv_obj_set_width(ent->desc_lbl, SX(LIST_W - 12 - 14 - ROW_RIGHT) - x);
    lv_obj_align(ent->desc_lbl, LV_ALIGN_TOP_LEFT, SX(14) + x, SY(34));
}

static void update_row_state(integration_t * ent) {
    if (!ent || !ent->row) return;

    if (ent->action_status == 5 || ent->action_status == 1 || ent->action_status == 2) {
        set_marker(ent, 0);
        busy_look(ent, 1);                        /* a spinner, no text: it installs, updates, removes or restarts */
        return;
    }
    busy_look(ent, 0);
    if (ent->action_status == 3 || ent->action_status == 4) {
        set_marker(ent, 0);
        set_action(ent, tr("Mislukt", "Failed"), UI_BAD_BG);
        return;
    }

    const integration_meta_t * meta = tile_slots_integration_by_id(ent->id);
    int is_inst = (meta != NULL);
    ent->is_installed = is_inst;

    int compatible = app_catalog_compatible(ent->min_toonui);
    int newer = 0;
    if (is_inst && ent->version[0] && meta->version[0] && semver_cmp(ent->version, meta->version) > 0) newer = 1;
    int update_available = newer && compatible;

    /* Title: the INSTALLED version for an installed app (the catalog's when not installed). Done on every
     * refresh so it is right straight after an update. */
    if (ent->name_lbl) {
        const char * shown = (is_inst && meta->version[0]) ? meta->version : ent->version;
        char t[160];
        if (shown[0]) snprintf(t, sizeof t, "%s  v%s", ent->name, shown);
        else snprintf(t, sizeof t, "%s", ent->name);
        set_text(ent->name_lbl, t);
    }
    place_own(ent);

    uint32_t dim = THEME_TEXT_DIM;
    if (is_inst && ent->gone) {
        /* Taken out of the catalog: not started any more; offer removal only. */
        set_marker(ent, 0);
        set_desc(ent, tr("Niet meer in de catalogus", "No longer in the catalog"), THEME_WARN_ORANGE);
        set_action(ent, tr("Verwijderen...", "Uninstall..."), UI_BAD_BG);
        return;
    }
    if (is_inst) {
        if (newer && !compatible) {
            /* An update exists but needs a newer FreeToon: say so instead of offering a plugin the loader refuses. */
            char t[96];
            snprintf(t, sizeof t, tr("Update vereist %s%s", "Update needs %s%s"), needs_what(ent), ent->min_toonui);
            set_desc(ent, t, THEME_WARN_ORANGE);
        } else {
            set_desc(ent, ent->description, dim);
        }
        set_marker(ent, update_available ? 2 : 1);
        if (update_available) set_action(ent, tr("Update nu", "Update now"), UI_FORM_BTN_DO);
        else                  set_action(ent, tr("Verwijderen...", "Uninstall..."), UI_FORM_BTN_SEC);
    } else {
        set_marker(ent, 0);
        set_desc(ent, ent->description, dim);
        if (!compatible) {
            char t[48];
            snprintf(t, sizeof t, tr("Vereist %s", "Needs %s"), ent->min_toonui);
            set_action(ent, t, UI_FORM_BTN_SEC);
        } else if (!install_helper_ok()) {
            set_action(ent, tr("Geen helper", "No helper"), UI_FORM_BTN_SEC);
        } else {
            set_action(ent, tr("Installeren", "Install"), UI_FORM_BTN_DO);
        }
    }
}

static int entry_has_update(const integration_t * ent) {
    if (!ent) return 0;
    const integration_meta_t * meta = tile_slots_integration_by_id(ent->id);
    if (!meta) return 0;
    if (!app_catalog_compatible(ent->min_toonui)) return 0;
    if (ent->version[0] && meta->version[0] && semver_cmp(ent->version, meta->version) > 0) {
        return 1;
    }
    return 0;
}


/* ===================================================================== */
/* The choices at the left, the list at the right                         */
/* ===================================================================== */

static int entry_visible(const integration_t * ent) {
    int inst = entry_installed(ent);
    if (s_sel == SEL_INSTALLED) return inst;
    if (s_sel >= 0) return ent->cat == s_sel;
    return 1;
}

/* The order of the list: apps with an update first, then by name. Indexes only: entries[] is not moved
 * (a thread may hold a pointer into it). */
static int order_cmp(const void * a, const void * b) {
    const integration_t * x = &entries[*(const int *)a], * y = &entries[*(const int *)b];
    int ux = entry_has_update(x), uy = entry_has_update(y);
    if (ux != uy) return uy - ux;
    return strcasecmp(x->name, y->name);
}

static void on_info_clicked(lv_event_t * e);

static void build_rows(int keep_scroll) {
    lv_coord_t sy = (keep_scroll && list_box) ? lv_obj_get_scroll_y(list_box) : 0;
    for (int i = 0; i < MAX_INTEGRATIONS; i++) {          /* the old rows go: no pointer into them stays */
        entries[i].row = NULL; entries[i].name_lbl = NULL; entries[i].own_lbl = NULL; entries[i].desc_lbl = NULL; entries[i].badge_lbl = NULL;
        entries[i].btn_action = NULL; entries[i].btn_action_lbl = NULL; entries[i].btn_info = NULL; entries[i].spin = NULL;
    }
    lv_obj_clean(list_box);

    int order[MAX_INTEGRATIONS], n = 0;
    for (int i = 0; i < entry_count; i++) if (entry_visible(&entries[i])) order[n++] = i;
    qsort(order, (size_t)n, sizeof order[0], order_cmp);

    if (n == 0 && entry_count > 0) {                        /* while the catalog comes in the status says it */
        lv_obj_t * l = lv_label_create(list_box);
        lv_obj_set_style_text_font(l, SF(18), 0);
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_label_set_text(l, tr("Geen apps in deze keuze", "No apps in this choice"));
    }
    for (int k = 0; k < n; k++) {
        integration_t * ent = &entries[order[k]];
        ent->row = lv_obj_create(list_box);
        lv_obj_set_size(ent->row, SX(LIST_W - 12), SY(ROW_H));
        lv_obj_set_style_bg_color(ent->row, lv_color_hex(THEME_CARD_BG), 0);
        lv_obj_set_style_border_color(ent->row, lv_color_hex(THEME_BORDER), 0);
        lv_obj_set_style_border_width(ent->row, settings.home_light_mode ? 1 : 0, 0);
        lv_obj_set_style_radius(ent->row, 12, 0);
        lv_obj_set_style_pad_all(ent->row, 0, 0);
        lv_obj_clear_flag(ent->row, LV_OBJ_FLAG_SCROLLABLE);

        /* Name and version on the top line, the text under it: both cut with "..." before they reach a button
         * (rule 8 of 9.2). The whole text is in the Info... popup. */
        ent->name_lbl = lv_label_create(ent->row);
        lv_obj_set_style_text_font(ent->name_lbl, SF(20), 0);
        lv_obj_set_style_text_color(ent->name_lbl, lv_color_hex(THEME_TEXT_HI), 0);
        lv_label_set_long_mode(ent->name_lbl, LV_LABEL_LONG_DOT);
        lv_obj_set_width(ent->name_lbl, SX(LIST_W - 12 - 14 - ROW_RIGHT));
        ent->own_lbl = NULL;
        lv_obj_set_height(ent->name_lbl, lv_font_get_line_height(SF(20)));   /* one line: "..." only comes with a fixed height */
        lv_label_set_text(ent->name_lbl, ent->name);
        lv_obj_align(ent->name_lbl, LV_ALIGN_TOP_LEFT, SX(14), SY(6));

        ent->desc_lbl = lv_label_create(ent->row);
        lv_obj_set_style_text_font(ent->desc_lbl, SF(14), 0);
        lv_obj_set_style_text_color(ent->desc_lbl, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_label_set_long_mode(ent->desc_lbl, LV_LABEL_LONG_DOT);
        lv_obj_set_width(ent->desc_lbl, SX(LIST_W - 12 - 14 - ROW_RIGHT));
        lv_obj_set_height(ent->desc_lbl, lv_font_get_line_height(SF(14)));
        lv_obj_add_flag(ent->desc_lbl, UI_CUT_OK_FLAG);           /* cut on purpose: Info... has the whole text */
        lv_label_set_text(ent->desc_lbl, ent->description);
        lv_obj_align(ent->desc_lbl, LV_ALIGN_TOP_LEFT, SX(14), SY(34));

        ent->btn_action = ui_form_button(ent->row, "", BTN_ACT_W, UI_FORM_BTN_SEC, on_action_clicked, ent);
        lv_obj_align(ent->btn_action, LV_ALIGN_RIGHT_MID, SX(-8), 0);
        ent->btn_action_lbl = lv_obj_get_child(ent->btn_action, 0);

        ent->btn_info = ui_form_button(ent->row, tr("Info...", "Info..."), BTN_INFO_W, UI_FORM_BTN_SEC, on_info_clicked, ent);
        lv_obj_align(ent->btn_info, LV_ALIGN_RIGHT_MID, SX(-(8 + BTN_ACT_W + 8)), 0);

        ent->badge_lbl = lv_label_create(ent->row);
        lv_obj_set_style_text_font(ent->badge_lbl, SF(20), 0);
        lv_label_set_text(ent->badge_lbl, "");
        lv_obj_align(ent->badge_lbl, LV_ALIGN_RIGHT_MID, SX(-(8 + BTN_ACT_W + 8 + BTN_INFO_W + 10)), 0);

        update_row_state(ent);
    }
    lv_obj_update_layout(list_box);
    lv_obj_scroll_to_y(list_box, sy, LV_ANIM_OFF);
}

/* ---- the column of choices ---- */
static void paint_choice(lv_obj_t * btn, lv_obj_t * cnt, int lit) {
    if (!btn) return;
    uint32_t bg = lit ? THEME_BTN_ACCENT : THEME_BTN_BG;   /* as ui_form_choice: the chosen one lit */
    set_bg(btn, bg);
    set_color(lv_obj_get_child(btn, 0), theme_text_on(bg));
    set_color(cnt, lit ? theme_text_on(bg) : THEME_TEXT_DIM);
}
static void style_filters(void) {
    paint_choice(s_sel_btn[0], s_sel_cnt[0], s_sel == SEL_ALL);
    paint_choice(s_sel_btn[1], s_sel_cnt[1], s_sel == SEL_INSTALLED);
    for (int c = 0; c < CAT_COUNT; c++) paint_choice(s_cat_btn[c], s_cat_cnt[c], s_sel == c);
}

static void count_filters(void) {
    int all = 0, inst = 0, cat[CAT_COUNT] = {0};
    for (int i = 0; i < entry_count; i++) {
        all++;
        if (entry_installed(&entries[i])) inst++;
        cat[entries[i].cat]++;
    }
    char t[16];
    snprintf(t, sizeof t, "%d", all);  if (s_sel_cnt[0]) set_text(s_sel_cnt[0], t);
    snprintf(t, sizeof t, "%d", inst); if (s_sel_cnt[1]) set_text(s_sel_cnt[1], t);
    for (int c = 0; c < CAT_COUNT; c++) if (s_cat_cnt[c]) { snprintf(t, sizeof t, "%d", cat[c]); set_text(s_cat_cnt[c], t); }
}

static void refilter(void) {
    style_filters();
    /* the rows are built right here; s_prev_sig stays, so the next refresh does not build them again */
    build_rows(0);
    if (list_box) lv_obj_scroll_to_y(list_box, 0, LV_ANIM_OFF);
}
/* user data: the choice + 2 (SEL_ALL = 0, SEL_INSTALLED = 1, category c = c + 2) */
static void on_choice_clicked(lv_event_t * e) { s_sel = (int)(intptr_t)lv_event_get_user_data(e) - 2; refilter(); }

/* One choice button: the standard shape, the name at the left and the number of apps at the right. */
static lv_obj_t * filter_btn(int y, int h, const char * text, intptr_t ud, lv_obj_t ** cnt) {
    lv_obj_t * b = ui_form_button(s_filter_box, "", COL_W, UI_FORM_BTN_SEC, on_choice_clicked, (void *)ud);
    lv_obj_set_height(b, SY(h));
    lv_obj_set_style_pad_all(b, 0, 0);                  /* the text and the number have the whole button */
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, 0, SY(y));
    lv_obj_t * l = lv_obj_get_child(b, 0);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, SF(16), 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_width(l, SX(COL_W - 64));
    lv_obj_set_height(l, lv_font_get_line_height(SF(16)));
    lv_obj_align(l, LV_ALIGN_LEFT_MID, SX(14), 0);
    lv_obj_t * c = lv_label_create(b);
    lv_obj_set_style_text_font(c, SF(16), 0);
    lv_label_set_text(c, "");
    lv_obj_align(c, LV_ALIGN_RIGHT_MID, SX(-14), 0);
    *cnt = c;
    return b;
}

/* "Alle apps" and "Geinstalleerd", a gap, then the categories (Overige only when an app has no category). One of them
 * is lit; a tap on another one replaces it, a tap on "Alle apps" shows everything again. Every button is the standard
 * height (UI_FORM_BTN_H = 52): seven or eight of them fit the 600 px of the screen, there are no heading words. */
static void build_filters(void) {
    if (!s_filter_box) return;
    lv_obj_clean(s_filter_box);
    memset(s_sel_btn, 0, sizeof s_sel_btn); memset(s_sel_cnt, 0, sizeof s_sel_cnt);
    memset(s_cat_btn, 0, sizeof s_cat_btn); memset(s_cat_cnt, 0, sizeof s_cat_cnt);
    s_has_other = 0;
    for (int i = 0; i < entry_count; i++) if (entries[i].cat == CAT_OTHER) s_has_other = 1;
    if (!s_has_other && s_sel == CAT_OTHER) s_sel = SEL_ALL;
    const int GAP = 4, SEP = 12, h = UI_FORM_BTN_H;
    int y = 0;
    s_sel_btn[0] = filter_btn(y, h, tr("Alle apps", "All apps"), SEL_ALL + 2, &s_sel_cnt[0]);          y += h + GAP;
    s_sel_btn[1] = filter_btn(y, h, tr("Geinstalleerd", "Installed"), SEL_INSTALLED + 2, &s_sel_cnt[1]); y += h + GAP;
    y += SEP - GAP;
    for (int c = 0; c < CAT_COUNT; c++) {
        if (c == CAT_OTHER && !s_has_other) continue;
        s_cat_btn[c] = filter_btn(y, h, cat_name(c), c + 2, &s_cat_cnt[c]);
        y += h + GAP;
    }
    style_filters();
    count_filters();
}

/* ===================================================================== */
/* The Info... popup: the whole text, the version, what the app needs      */
/* ===================================================================== */
static lv_obj_t *      s_info_dlg = NULL;
static integration_t * s_info_ent = NULL;

static void info_close(void) {
    if (s_info_dlg) lv_obj_del_async(s_info_dlg);   /* from inside one of its buttons' handlers */
    s_info_dlg = NULL; s_info_ent = NULL;
}
static void on_info_close(lv_event_t * e) { (void)e; info_close(); }
static void on_info_remove(lv_event_t * e) { (void)e; integration_t * ent = s_info_ent; info_close(); do_remove(ent); }
static void on_info_action(lv_event_t * e) {
    (void)e;
    integration_t * ent = s_info_ent;
    info_close();
    if (!ent) return;
    if (entry_installed(ent) && entry_has_update(ent) && !ent->gone) do_update(ent);
    else if (!entry_installed(ent)) do_install(ent);
}

static void info_open(integration_t * ent) {
    if (s_info_dlg || !scr_root || !ent) return;
    s_info_ent = ent;
    const integration_meta_t * meta = tile_slots_integration_by_id(ent->id);
    int inst = meta != NULL;
    int compat = app_catalog_compatible(ent->min_toonui);
    int upd = inst && entry_has_update(ent) && !ent->gone;

    /* a backdrop over the whole screen, on the screen itself (it goes with it), eats the taps behind it */
    s_info_dlg = lv_obj_create(scr_root);
    lv_obj_remove_style_all(s_info_dlg);
    lv_obj_set_size(s_info_dlg, DISP_HOR, DISP_VER);
    lv_obj_set_pos(s_info_dlg, 0, 0);
    lv_obj_set_style_bg_color(s_info_dlg, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_info_dlg, LV_OPA_60, 0);
    lv_obj_add_flag(s_info_dlg, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(s_info_dlg, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * p = lv_obj_create(s_info_dlg);
    lv_obj_set_size(p, SX(700), SY(440));
    lv_obj_align(p, LV_ALIGN_CENTER, 0, SY(30));
    lv_obj_set_style_bg_color(p, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(p, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, 16, 0);
    lv_obj_set_style_pad_all(p, SX(20), 0);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * t = lv_label_create(p);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_width(t, SX(660));
    {
        const char * shown = (inst && meta->version[0]) ? meta->version : ent->version;
        if (shown[0]) lv_label_set_text_fmt(t, "%s   v%s", ent->name, shown);
        else lv_label_set_text(t, ent->name);
    }
    lv_obj_set_style_text_font(t, SF(26), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t * chip = pill(p, cat_name(ent->cat));
    lv_obj_align(chip, LV_ALIGN_TOP_LEFT, 0, SY(42));
    int own = own_tile(ent);
    if (own) lv_obj_align_to(pill(p, OWN_TILE_TXT), chip, LV_ALIGN_OUT_RIGHT_TOP, SX(8), 0);

    /* the whole text: it scrolls when it is long (Omvormers) */
    lv_obj_t * box = lv_obj_create(p);
    lv_obj_set_size(box, SX(660), SY(206));
    lv_obj_align(box, LV_ALIGN_TOP_LEFT, 0, SY(84));
    lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(box, 0, 0);
    lv_obj_set_style_pad_all(box, 0, 0);
    lv_obj_set_style_pad_right(box, SX(14), 0);
    lv_obj_set_scroll_dir(box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(box, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_t * d = lv_label_create(box);
    lv_obj_set_width(d, SX(640));
    lv_label_set_long_mode(d, LV_LABEL_LONG_WRAP);
    if (own) {                                             /* what the label means, and how to get that tile on the screen */
        int dim = strstr(ent->own_tile, "dim") != NULL, home = !dim || strstr(ent->own_tile, "home") != NULL;
        lv_label_set_text_fmt(d, "%s\n\n%s", ent->description,
            home && dim ? tr("Deze app tekent zijn eigen tegel, ook op het dimscherm. Neerzetten: Instellingen > Weergave > Tegelindeling, "
                             "+ Tegel, tab Apps. Voor het dimscherm: eerst Dimscherm onderaan, dan + Tegel.",
                             "This app draws its own tile, on the dim screen too. To add it: Settings > Appearance > Tile layout, "
                             "+ Tile, tab Apps. For the dim screen: first Dim screen at the bottom, then + Tile.")
            : dim       ? tr("Deze app tekent zijn eigen tegel op het dimscherm. Neerzetten: Instellingen > Weergave > Tegelindeling, "
                             "Dimscherm onderaan, + Tegel.",
                             "This app draws its own tile on the dim screen. To add it: Settings > Appearance > Tile layout, "
                             "Dim screen at the bottom, + Tile.")
                        : tr("Deze app tekent zijn eigen tegel. Neerzetten: Instellingen > Weergave > Tegelindeling, + Tegel, tab Apps.",
                             "This app draws its own tile. To add it: Settings > Appearance > Tile layout, + Tile, tab Apps."));
    } else lv_label_set_text(d, ent->description);
    lv_obj_set_style_text_font(d, SF(18), 0);
    lv_obj_set_style_text_color(d, lv_color_hex(THEME_TEXT_DIM), 0);

    /* what the user must know before the button: a new version, a FreeToon that is too old, a catalog without it */
    lv_obj_t * x = lv_label_create(p);
    char xs[128];
    uint32_t xc = THEME_TEXT_DIM;
    if (inst && ent->gone)            { snprintf(xs, sizeof xs, "%s", tr("Niet meer in de catalogus", "No longer in the catalog")); xc = THEME_WARN_ORANGE; }
    else if (upd)                     { snprintf(xs, sizeof xs, tr("Nieuw: v%s (nu v%s)", "New: v%s (now v%s)"), ent->version, meta->version); xc = UI_AMBER; }
    else if (inst && !compat && ent->version[0] && meta->version[0] && semver_cmp(ent->version, meta->version) > 0)
                                      { snprintf(xs, sizeof xs, tr("Update vereist %s%s", "Update needs %s%s"), needs_what(ent), ent->min_toonui); xc = THEME_WARN_ORANGE; }
    else if (!inst && !compat)        { snprintf(xs, sizeof xs, tr("Vereist %s%s", "Needs %s%s"), needs_what(ent), ent->min_toonui); xc = THEME_WARN_ORANGE; }
    else if (inst)                    { snprintf(xs, sizeof xs, LV_SYMBOL_OK " %s", tr("Geinstalleerd", "Installed")); xc = UI_OK; }
    else                              { snprintf(xs, sizeof xs, "%s", tr("Nog niet geinstalleerd", "Not installed yet")); }
    lv_label_set_text(x, xs);
    lv_obj_set_style_text_font(x, SF(16), 0);
    lv_obj_set_style_text_color(x, lv_color_hex(xc), 0);
    lv_obj_align(x, LV_ALIGN_TOP_LEFT, 0, SY(298));

    /* the buttons: Sluiten at the left (nothing changes), the action at the right, Verwijderen next to it */
    lv_obj_t * b = ui_form_button(p, tr("Sluiten", "Close"), 160, UI_FORM_BTN_SEC, on_info_close, NULL);
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    int aw = 190;
    if (upd)              b = ui_form_button(p, tr("Update nu", "Update now"), aw, UI_FORM_BTN_DO, on_info_action, NULL);
    else if (!inst && compat && install_helper_ok())
                          b = ui_form_button(p, tr("Installeren", "Install"), aw, UI_FORM_BTN_DO, on_info_action, NULL);
    else if (!inst && !compat) {
        char vb[48];
        snprintf(vb, sizeof vb, tr("Vereist %s", "Needs %s"), ent->min_toonui);
        b = ui_form_button(p, vb, aw, UI_FORM_BTN_SEC, NULL, NULL);
    }
    else if (!inst)       b = ui_form_button(p, tr("Geen helper", "No helper"), aw, UI_FORM_BTN_SEC, NULL, NULL);
    else                  b = NULL;
    if (b) lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    if (inst) {
        lv_obj_t * r = ui_form_button(p, tr("Verwijderen...", "Uninstall..."), 190, UI_BAD_BG, on_info_remove, NULL);
        lv_obj_align(r, LV_ALIGN_BOTTOM_RIGHT, SX(b ? -(aw + 12) : 0), 0);
    }
    ui_page_raise_header(scr_root);                          /* the X of the window still works */
}
static void on_info_clicked(lv_event_t * e) { info_open((integration_t *)lv_event_get_user_data(e)); }

/* ===================================================================== */
/* Refresh timer, header, screen                                          */
/* ===================================================================== */
/* Something still points into entries[]: a single install/uninstall/update
 * thread (status 1/2/5; checked over the whole array, since reopening the
 * screen sets entry_count to 0 while such a thread may still run), the
 * update-all thread, or an open popup (s_rm_ent, s_info_ent). */
static int entries_busy(void) {
    if (s_update_all_active) return 1;
    if (s_info_dlg) return 1;
    if (s_rm_dlg) return 1;
    for (int i = 0; i < MAX_INTEGRATIONS; i++) {
        int st = entries[i].action_status;
        if (st == 1 || st == 2 || st == 5) return 1;
    }
    return 0;
}

/* The status at the top right, as the Update screen has it. */
static void status_refresh(void) {
    if (!s_status) return;
    if (s_fetch_active) {
        ui_page_status_set(s_status, tr("Ophalen...", "Fetching..."), THEME_TEXT_DIM, 1);
    } else if (s_fetch_result == 2) {
        ui_page_status_set(s_status, tr("Ophalen mislukt", "Fetch failed"), UI_BAD, 0);
    } else if (s_fetch_result == 3) {
        ui_page_status_set(s_status, tr("Ophalen mislukt, oude lijst", "Fetch failed, old list"), UI_BAD, 0);
    } else if (s_fetch_result == 1) {
        char when[48], buf[80];
        upd_fmt_when(s_fetch_ok_epoch, (long)time(NULL), settings.language == LANG_NL, when, sizeof when);
        snprintf(buf, sizeof buf, tr("Bijgewerkt %s", "Updated %s"), when);
        ui_page_status_set(s_status, buf, THEME_TEXT_DIM, 0);
    } else {
        ui_page_status_set(s_status, "", THEME_TEXT_DIM, 0);
    }
}

/* Called by the periodic refresh timer (every 500 ms). */
static void refresh_cb(lv_timer_t * t) {
    (void)t;
    /* Take a finished catalog fetch, unless a thread or a popup still holds
     * an entry: then wait for a later tick. */
    if (__atomic_load_n(&s_fetched_ready, __ATOMIC_ACQUIRE) && !entries_busy()) {
        take_fetched();
    }
    status_refresh();

    int n_upd = 0;
    unsigned sig = 0;
    for (int i = 0; i < entry_count; i++) {
        int inst = entry_installed(&entries[i]), upd = entry_has_update(&entries[i]);
        sig = sig * 5u + (unsigned)(inst ? 1 : 0) + (upd ? 2u : 0);
        if (upd) n_upd++;
    }
    int has_other = 0;
    for (int i = 0; i < entry_count; i++) if (entries[i].cat == CAT_OTHER) has_other = 1;
    if (entry_count != s_prev_count) {
        build_filters();
        build_rows(0);
        s_prev_count = entry_count;
        s_prev_sig = sig;
    } else if (has_other != s_has_other) {
        build_filters();
    } else if (sig != s_prev_sig) {
        build_rows(1);       /* an app was installed or removed: it may move to another list; the scroll stays */
        s_prev_sig = sig;
    }
    for (int i = 0; i < entry_count; i++) update_row_state(&entries[i]);
    count_filters();

    /* "Alles updaten (N)": only while there is something to update and no update-all run is in progress.
     * The status text makes room for it (it sits left of the button). Compare-before-set: this runs 2x/s. */
    int show_btn = (n_upd > 0 && !s_update_all_active);
    if (s_btn_upd_all && s_btn_upd_all_lbl) {
        if (show_btn) {
            char tx[48];
            snprintf(tx, sizeof tx, tr("Alles updaten (%d)", "Update all (%d)"), n_upd);
            set_text(s_btn_upd_all_lbl, tx);
            lv_obj_clear_flag(s_btn_upd_all, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_btn_upd_all, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (s_status && !s_status_x0_set) { lv_obj_update_layout(scr_root); s_status_x0 = lv_obj_get_x(s_status); s_status_x0_set = 1; }
    if (s_status) {
        lv_coord_t x = show_btn ? lv_obj_get_x(s_btn_upd_all) - SX(8) - lv_obj_get_width(s_status) : s_status_x0;
        if (lv_obj_get_x(s_status) != x) lv_obj_set_x(s_status, x);
    }
}

/* ---- Update all (#35) ----------------------------------------------------
 * Runs the install helper for every app with a compatible update, one after
 * the other on a background thread (each row shows "Updaten..."), then
 * restarts the UI once so the new plugins are loaded. */
static void * update_all_thread(void * arg) {
    (void)arg;
    int ok = 0;
    for (int i = 0; i < s_update_all_count && i < MAX_INTEGRATIONS; i++) {
        integration_t * e = &entries[i];
        if (!e->is_updating) continue;            /* marked on the UI thread */
        if (!sh_is_ident(e->id, 32)) { e->action_status = 3; continue; }
        char cmd[256];
        snprintf(cmd, sizeof cmd, "%s %s", INSTALL_HELPER, e->id);
        if (system(cmd) == 0) { ok++; e->action_status = 5; }
        else                  e->action_status = 3;
    }
    tile_slots_init();
    app_updates_recompute();
    if (ok > 0) {
        fprintf(stderr, "[marketplace] update all: %d app(s) updated — restarting UI\n", ok);
        usleep(700000);
        ui_request_restart();
    }
    s_update_all_active = 0;
    return NULL;
}

static void on_update_all(lv_event_t * e) {
    (void)e;
    if (s_update_all_active || s_fetch_active) return;
    if (!install_helper_ok()) return;
    int n = 0;
    for (int i = 0; i < entry_count; i++) {
        integration_t * ent = &entries[i];
        ent->is_updating = 0;
        if (ent->action_status != 0 || !entry_has_update(ent)) continue;
        ent->is_updating = 1;
        ent->action_status = 1;                    /* row: "Updaten..." */
        n++;
    }
    if (n == 0) return;
    s_update_all_count = entry_count;   /* reopening the screen zeroes entry_count under the thread */
    s_update_all_active = 1;
    pthread_t t;
    if (pthread_create(&t, NULL, update_all_thread, NULL) == 0) pthread_detach(t);
    else s_update_all_active = 0;
}

static void on_scr_deleted(lv_event_t * e) {
    (void)e;
    if (s_refresh_timer) {
        lv_timer_del(s_refresh_timer);
        s_refresh_timer = NULL;
    }
    scr_root = NULL;
    list_box = NULL;
    s_status = NULL;
    s_filter_box = NULL;
    s_btn_upd_all = NULL;
    s_btn_upd_all_lbl = NULL;
    s_info_dlg = NULL; s_info_ent = NULL;               /* deleted with the screen */
    s_rm_dlg = NULL; s_rm_sw = NULL; s_rm_ent = NULL;
    memset(s_sel_btn, 0, sizeof s_sel_btn); memset(s_sel_cnt, 0, sizeof s_sel_cnt);
    memset(s_cat_btn, 0, sizeof s_cat_btn); memset(s_cat_cnt, 0, sizeof s_cat_cnt);
    for (int i = 0; i < MAX_INTEGRATIONS; i++) {         /* no row exists any more */
        entries[i].row = NULL; entries[i].name_lbl = NULL; entries[i].own_lbl = NULL; entries[i].desc_lbl = NULL; entries[i].badge_lbl = NULL;
        entries[i].btn_action = NULL; entries[i].btn_action_lbl = NULL; entries[i].btn_info = NULL; entries[i].spin = NULL;
    }
}

lv_obj_t * screen_marketplace_create(void) {
    if (scr_root) {
        lv_obj_del(scr_root);
        scr_root = NULL;
    }

    /* ui_page: title left, X right (ui_pop). The status (like the Update screen) and "Alles updaten" are left of
     * the X; there is no refresh button: the catalog is fetched when the window opens. */
    ui_page_t pg = ui_page_create(tr("Marktplaats", "Marketplace"), 0);
    scr_root = pg.root;
    lv_obj_add_event_cb(scr_root, on_scr_deleted, LV_EVENT_DELETE, NULL);

    s_status = ui_page_status_create(&pg);
    s_status_x0_set = 0;

    /* "Alles updaten (N)" next to the X: text and visibility are set by refresh_cb */
    s_btn_upd_all = ui_page_add_button_ex(&pg, "", on_update_all, NULL, UI_PAGE_BTN_ACCENT, 220);
    s_btn_upd_all_lbl = lv_obj_get_child(s_btn_upd_all, 0);
    lv_obj_add_flag(s_btn_upd_all, LV_OBJ_FLAG_HIDDEN);

    /* the choices at the left */
    s_filter_box = lv_obj_create(scr_root);
    lv_obj_remove_style_all(s_filter_box);
    lv_obj_set_size(s_filter_box, SX(COL_W), SY(COL_H));
    lv_obj_align(s_filter_box, LV_ALIGN_TOP_LEFT, SX(COL_X), SY(COL_TOP));
    lv_obj_clear_flag(s_filter_box, LV_OBJ_FLAG_SCROLLABLE);
    s_sel = SEL_ALL;

    /* the list at the right */
    list_box = lv_obj_create(scr_root);
    lv_obj_set_size(list_box, SX(LIST_W), SY(COL_H));
    lv_obj_align(list_box, LV_ALIGN_TOP_LEFT, SX(LIST_X), SY(COL_TOP));
    lv_obj_set_style_bg_opa(list_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(list_box, 0, 0);
    lv_obj_set_style_pad_all(list_box, 0, 0);
    lv_obj_set_style_pad_row(list_box, SY(4), 0);
    lv_obj_set_flex_flow(list_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(list_box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list_box, LV_SCROLLBAR_MODE_AUTO);

    /* Reset state and start fresh catalog fetch */
    catalog_len = 0;
    if (!s_fetch_active) entry_count = 0;      /* opened again during a fetch: keep the list, that fetch may bring none */
    s_prev_count = -1;
    s_prev_sig = 0;
    s_fetch_result = 0;
    build_filters();
    build_rows(0);
    start_catalog_fetch();
    refresh_cb(NULL);                          /* the cached list is on the screen at once */

    if (s_refresh_timer) lv_timer_del(s_refresh_timer);
    s_refresh_timer = lv_timer_create(refresh_cb, 500, NULL);

    return scr_root;
}

#ifdef SIM
/* For the sim test (sim.c markttest): the parts of the window. */
lv_obj_t * screen_marketplace_sim_obj(int what, int i) {
    switch (what) {
    case 0: return list_box;
    case 1: return s_status;
    case 2: return (i >= 0 && i < 2) ? s_sel_btn[i] : NULL;             /* 0 = Alle apps, 1 = Geinstalleerd */
    case 3: return (i >= 0 && i < CAT_COUNT) ? s_cat_btn[i] : NULL;     /* CAT_* */
    case 4: return s_btn_upd_all;
    case 5: return s_info_dlg;
    case 6: return scr_root;
    case 7: return (i >= 0 && i < CAT_COUNT) ? s_cat_cnt[i] : NULL;
    case 8: return s_rm_dlg;
    case 10: return s_rm_sw;
    case 9: return (i >= 0 && i < 2) ? s_sel_cnt[i] : NULL;
    default: return NULL;
    }
}
/* The entry whose row is the n-th in the list (the order on the screen). */
static integration_t * sim_entry_at(int n) {
    if (!list_box) return NULL;
    int k = 0;
    for (uint32_t c = 0; c < lv_obj_get_child_cnt(list_box); c++) {
        lv_obj_t * r = lv_obj_get_child(list_box, c);
        for (int i = 0; i < entry_count; i++)
            if (entries[i].row == r) { if (k++ == n) return &entries[i]; break; }
    }
    return NULL;
}
/* The n-th row: part 0 row, 1 name, 2 text, 3 action button, 4 Info... button, 5 symbol. */
lv_obj_t * screen_marketplace_sim_row(int n, int part) {
    integration_t * e = sim_entry_at(n);
    if (!e) return NULL;
    switch (part) {
    case 0: return e->row;
    case 1: return e->name_lbl;
    case 2: return e->desc_lbl;
    case 3: return e->btn_action;
    case 4: return e->btn_info;
    case 6: return e->own_lbl;
    default: return e->badge_lbl;
    }
}
/* How many rows are in the list; row n's app id and category (CAT_*). */
int screen_marketplace_sim_rows(void) { int k = 0; for (int i = 0; i < entry_count; i++) if (entries[i].row) k++; return k; }
const char * screen_marketplace_sim_row_id(int n, int * cat) {
    integration_t * e = sim_entry_at(n);
    if (cat) *cat = e ? e->cat : 0;
    return e ? e->id : "";
}
int screen_marketplace_sim_entries(void) { return entry_count; }
#endif
