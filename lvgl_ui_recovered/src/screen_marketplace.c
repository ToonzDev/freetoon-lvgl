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
 * plugin is loaded. The WASM client has no shell and asks the master instead.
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
#include "tile_slots.h"
#include "app_updates.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#define CATALOG_URL "https://raw.githubusercontent.com/ToonzDev/freetoon-integrations/main/catalog/index.json"
#define INSTALL_HELPER "/mnt/data/integrations-install.sh"
/* Data an app keeps across a reinstall (ToonChat: its identity key, so the chat id stays);
 * integrations-install.sh "remove <id>" leaves it, "--purge" deletes it. */
#define INTEG_DATA_DIR "/mnt/data/integrations-data"


static lv_obj_t * scr_root = NULL;
static lv_obj_t * list_box = NULL;
static lv_obj_t * status_lbl = NULL;
static char       catalog_buf[65536];   /* the catalog is ~6 KB with 17 apps */
static int        catalog_len = 0;

/* One row of the rendered list. */
typedef struct {
    char id[64];
    char name[64];
    char description[256];
    char version[32];
    char min_toonui[24];        /* catalog "min_toonui"; "" = any toonui */
    lv_obj_t * row;
    lv_obj_t * name_lbl;        /* "Name  v<installed>" (+ new catalog version) */
    lv_obj_t * badge_lbl;
    lv_obj_t * btn_update;
    lv_obj_t * btn_update_lbl;
    lv_obj_t * btn_action;
    lv_obj_t * btn_action_lbl;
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
static char          g_fetch_msg[128] = "";
static volatile int  g_fetch_dirty = 0;
static volatile int  s_fetch_active = 0;
static lv_timer_t *  s_refresh_timer = NULL;
static int           s_prev_count = -1;
static lv_obj_t *    s_btn_upd_all = NULL;       /* "Alles updaten (N)" */
static lv_obj_t *    s_btn_upd_all_lbl = NULL;
static volatile int  s_update_all_active = 0;
static int           s_update_all_count = 0;     /* entries[] the update-all thread walks */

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
        char obj[1024];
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
        sanitize_unicode_to_ascii(e->name);
        sanitize_unicode_to_ascii(e->description);
        s_fetched_count++;
        scan = after_id;   /* move past this id so the next pass picks the next */
    }
}

/* ===================================================================== */
/* Background fetcher                                                    */
/* ===================================================================== */
static void * fetch_thread(void * arg) {
    (void)arg;
    snprintf(g_fetch_msg, sizeof(g_fetch_msg), "%s", tr("Catalogus ophalen...", "Fetching catalog..."));
    g_fetch_dirty = 1;

    /* Always ensure installed integration metadata is fresh */
    tile_slots_init();

    /* Append cache-busting timestamp query param to bypass CDN caching */
    char url[256];
    snprintf(url, sizeof url, "%s?t=%ld", CATALOG_URL, (long)time(NULL));

    /* Try to fetch online catalog */
    /* TLS-verified: the catalog decides what gets installed as root. */
    int rc = http_fetch_secure(url, catalog_buf, sizeof catalog_buf, 10);
    catalog_len = (int)strlen(catalog_buf);
    if (rc == 0 && catalog_len > 0) {
        parse_catalog();
    }
    /* The online catalog is the truth when it came in whole: what is not in
     * it was taken out. Then the built-in list below (an offline fallback)
     * is not added, installed apps missing from it are marked gone, and the
     * ids go to integrations-install.sh, which no longer starts those. */
    int online = (rc == 0 && s_fetched_count >= 5);
    if (online) {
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

    snprintf(g_fetch_msg, sizeof(g_fetch_msg),
             tr("%d integraties beschikbaar", "%d integrations available"),
             s_fetched_count);
    g_fetch_dirty = 1;
    __atomic_store_n(&s_fetched_ready, 1, __ATOMIC_RELEASE);   /* list complete: refresh_cb takes it */
    s_fetch_active = 0;
    return NULL;
}

static void start_catalog_fetch(void) {
    if (s_fetch_active) return;
    s_fetch_active = 1;
    /* On the UI thread, like the copy in refresh_cb: a list not yet taken is
     * dropped before the new fetch starts rewriting s_fetched[]. */
    __atomic_store_n(&s_fetched_ready, 0, __ATOMIC_RELAXED);
    snprintf(g_fetch_msg, sizeof(g_fetch_msg), "%s", tr("Catalogus ophalen...", "Fetching catalog..."));
    g_fetch_dirty = 1;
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

#ifdef WASM_BUILD
/* WASM client has no shell — route through master Toon */
extern void wasm_push_event(const char * topic, const char * payload);
#endif

static void * install_thread(void * arg) {
    integration_t * e = (integration_t *)arg;
    int is_upd = e->is_updating;
#ifdef WASM_BUILD
    char payload[96];
    snprintf(payload, sizeof payload, "{\"id\":\"%s\"}", e->id);
    wasm_push_event("/api/install", payload);
    e->action_status = 0;
    return NULL;
#else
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
#endif
}

static void * uninstall_thread(void * arg) {
    integration_t * e = (integration_t *)arg;
#ifdef WASM_BUILD
    char payload[96];
    snprintf(payload, sizeof payload, "{\"id\":\"%s\"}", e->id);
    wasm_push_event("/api/uninstall", payload);
    e->action_status = 0;
    return NULL;
#else
    if (!sh_is_ident(e->id, 32)) { e->action_status = 3; return NULL; }
    char cmd[256];
    snprintf(cmd, sizeof cmd, "%s remove %s%s", INSTALL_HELPER, e->id, e->purge ? " --purge" : "");
    int rc = system(cmd);
    /* No rm -rf fallback here: when the helper refuses, it is because the
     * integration's inittab rows could not be dropped, and deleting the files
     * anyway leaves init respawning a binary that no longer exists. */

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
#endif
}

#ifndef WASM_BUILD
static void start_uninstall(integration_t * ent, int purge) {
    ent->purge = purge;
    ent->action_status = 2;
    if (ent->btn_action_lbl) lv_label_set_text(ent->btn_action_lbl, tr("Verwijderen...", "Removing..."));
    if (ent->btn_action)
        lv_obj_set_style_bg_color(ent->btn_action, lv_color_hex(UI_AMBER_BG), 0);
    pthread_t t;
    if (pthread_create(&t, NULL, uninstall_thread, ent) == 0)
        pthread_detach(t);
    else
        ent->action_status = 4;
}

/* ---- "Verwijderen" of an app with a data folder: keep the data, or delete it too ---- */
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
    if (ent && ent->action_status == 0) start_uninstall(ent, purge);
}
static lv_obj_t * rm_dlg_btn(lv_obj_t * parent, const char * text, uint32_t bg, lv_align_t al, lv_event_cb_t cb) {
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_size(b, SX(250), SY(60));
    lv_obj_align(b, al, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, SF(22), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_center(l);
    return b;
}
static void rm_dlg_open(integration_t * ent) {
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
    lv_obj_set_size(p, SX(640), SY(360));
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(p, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, 16, 0);
    lv_obj_set_style_pad_all(p, SX(20), 0);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * t = lv_label_create(p);
    lv_label_set_text_fmt(t, tr("%s verwijderen?", "Uninstall %s?"), ent->name);
    lv_obj_set_style_text_font(t, SF(26), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t * b = lv_label_create(p);
    lv_obj_set_width(b, SX(600));
    lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
    lv_label_set_text(b, tr("Je gegevens van deze app blijven bewaard, zodat je ze terugkrijgt als je "
                            "de app later opnieuw installeert (bij ToonChat: je chat-id, contacten en berichten).",
                            "Your data of this app is kept, so you get it back when you install the app "
                            "again later (for ToonChat: your chat id, contacts and messages)."));
    lv_obj_set_style_text_font(b, SF(18), 0);
    lv_obj_set_style_text_color(b, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, 0, SY(46));

    lv_obj_t * sl = lv_label_create(p);
    lv_label_set_text(sl, tr("Ook mijn gegevens wissen", "Also delete my data"));
    lv_obj_set_style_text_font(sl, SF(20), 0);
    lv_obj_set_style_text_color(sl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(sl, LV_ALIGN_LEFT_MID, 0, SY(40));
    s_rm_sw = lv_switch_create(p);
    lv_obj_set_size(s_rm_sw, SX(84), SY(42));
    lv_obj_align(s_rm_sw, LV_ALIGN_RIGHT_MID, 0, SY(40));

    rm_dlg_btn(p, tr("Annuleren", "Cancel"), 0x44556a, LV_ALIGN_BOTTOM_LEFT, on_rm_cancel);
    rm_dlg_btn(p, tr("Verwijderen", "Uninstall"), 0xcc5544, LV_ALIGN_BOTTOM_RIGHT, on_rm_ok);
}

static int has_data_dir(const char * id) {
    char path[160];
    struct stat st;
    snprintf(path, sizeof path, "%s/%s", INTEG_DATA_DIR, id);
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}
#endif

static void on_action_clicked(lv_event_t * e) {
    integration_t * ent = (integration_t *)lv_event_get_user_data(e);
    if (!ent) return;
    if (ent->action_status != 0) return; /* busy */
    ent->is_updating = 0;

    int is_inst = (tile_slots_integration_by_id(ent->id) != NULL);
    if (is_inst) {
#ifdef WASM_BUILD
        char payload[96];
        snprintf(payload, sizeof payload, "{\"id\":\"%s\"}", ent->id);
        wasm_push_event("/api/uninstall", payload);
        if (ent->btn_action_lbl) lv_label_set_text(ent->btn_action_lbl, tr("Naar master gestuurd", "Sent to master"));
#else
        if (!install_helper_ok()) {
            if (ent->btn_action_lbl)
                lv_label_set_text(ent->btn_action_lbl, tr("Helper nodig", "Need helper"));
            return;
        }
        if (has_data_dir(ent->id)) rm_dlg_open(ent);   /* keep or delete its data? */
        else start_uninstall(ent, 0);
#endif
    } else {
        /* Plugin ABI gate: the loader would refuse this build's plugin. */
        if (!app_catalog_compatible(ent->min_toonui)) return;
#ifdef WASM_BUILD
        char payload[96];
        snprintf(payload, sizeof payload, "{\"id\":\"%s\"}", ent->id);
        wasm_push_event("/api/install", payload);
        if (ent->btn_action_lbl) lv_label_set_text(ent->btn_action_lbl, tr("Naar master gestuurd", "Sent to master"));
#else
        if (!install_helper_ok()) {
            if (ent->btn_action_lbl)
                lv_label_set_text(ent->btn_action_lbl, tr("Helper nodig", "Need helper"));
            return;
        }
        ent->action_status = 1;
        if (ent->btn_action_lbl) lv_label_set_text(ent->btn_action_lbl, tr("Installeren...", "Installing..."));
        if (ent->btn_action)
            lv_obj_set_style_bg_color(ent->btn_action, lv_color_hex(UI_AMBER_BG), 0);
        pthread_t t;
        if (pthread_create(&t, NULL, install_thread, ent) == 0)
            pthread_detach(t);
        else
            ent->action_status = 3;
#endif
    }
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

static void on_update_clicked(lv_event_t * e) {
    integration_t * ent = (integration_t *)lv_event_get_user_data(e);
    if (!ent) return;
    if (ent->action_status != 0) return; /* busy */
    if (!app_catalog_compatible(ent->min_toonui)) return;
#ifndef WASM_BUILD
    if (!install_helper_ok()) {
        if (ent->btn_action_lbl)
            lv_label_set_text(ent->btn_action_lbl, tr("Helper nodig", "Need helper"));
        return;
    }
#endif
    ent->is_updating = 1;
    ent->action_status = 1;
    if (ent->btn_action_lbl) lv_label_set_text(ent->btn_action_lbl, tr("Updaten...", "Updating..."));
    if (ent->btn_action) lv_obj_set_style_bg_color(ent->btn_action, lv_color_hex(UI_AMBER_BG), 0);
    if (ent->btn_update) lv_obj_add_flag(ent->btn_update, LV_OBJ_FLAG_HIDDEN);
#ifdef WASM_BUILD
    char payload[96];
    snprintf(payload, sizeof payload, "{\"id\":\"%s\"}", ent->id);
    wasm_push_event("/api/install", payload);
    ent->action_status = 0;
#else
    pthread_t t;
    if (pthread_create(&t, NULL, install_thread, ent) == 0)
        pthread_detach(t);
    else
        ent->action_status = 3;
#endif
}

static void update_row_state(integration_t * ent) {
    if (!ent || !ent->row) return;

    if (ent->action_status == 5) {
        if (ent->btn_update) lv_obj_add_flag(ent->btn_update, LV_OBJ_FLAG_HIDDEN);
        if (ent->badge_lbl) lv_label_set_text(ent->badge_lbl, "");
        if (ent->btn_action_lbl) lv_label_set_text(ent->btn_action_lbl, tr("Herstarten...", "Restarting..."));
        if (ent->btn_action) lv_obj_set_style_bg_color(ent->btn_action, lv_color_hex(UI_AMBER_BG), 0);
        return;
    }
    if (ent->action_status == 1) {
        if (ent->btn_update) lv_obj_add_flag(ent->btn_update, LV_OBJ_FLAG_HIDDEN);
        if (ent->badge_lbl) lv_label_set_text(ent->badge_lbl, "");
        if (ent->btn_action_lbl)
            lv_label_set_text(ent->btn_action_lbl, ent->is_updating ? tr("Updaten...", "Updating...")
                                                                    : tr("Installeren...", "Installing..."));
        if (ent->btn_action) lv_obj_set_style_bg_color(ent->btn_action, lv_color_hex(UI_AMBER_BG), 0);
        return;
    }
    if (ent->action_status == 2) {
        if (ent->btn_update) lv_obj_add_flag(ent->btn_update, LV_OBJ_FLAG_HIDDEN);
        if (ent->badge_lbl) lv_label_set_text(ent->badge_lbl, "");
        if (ent->btn_action_lbl) lv_label_set_text(ent->btn_action_lbl, tr("Verwijderen...", "Removing..."));
        if (ent->btn_action) lv_obj_set_style_bg_color(ent->btn_action, lv_color_hex(UI_AMBER_BG), 0);
        return;
    }
    if (ent->action_status == 3 || ent->action_status == 4) {
        if (ent->btn_update) lv_obj_add_flag(ent->btn_update, LV_OBJ_FLAG_HIDDEN);
        if (ent->badge_lbl) lv_label_set_text(ent->badge_lbl, "");
        if (ent->btn_action_lbl) lv_label_set_text(ent->btn_action_lbl, tr("Mislukt", "Failed"));
        if (ent->btn_action) lv_obj_set_style_bg_color(ent->btn_action, lv_color_hex(UI_BAD_BG), 0);
        return;
    }

    const integration_meta_t * meta = tile_slots_integration_by_id(ent->id);
    int is_inst = (meta != NULL);
    ent->is_installed = is_inst;

    int compatible = app_catalog_compatible(ent->min_toonui);
    int newer = 0;
    if (is_inst && meta && ent->version[0] && meta->version[0]) {
        if (semver_cmp(ent->version, meta->version) > 0) {
            newer = 1;
        }
    }
    int update_available = newer && compatible;

    /* Title: the INSTALLED version for an installed app (the catalog's when
     * not installed), plus the catalog's when it is newer. Re-done on every
     * state refresh so it is right straight after an update. */
    if (ent->name_lbl) {
        const char * shown = (is_inst && meta->version[0]) ? meta->version : ent->version;
        if (newer)
            lv_label_set_text_fmt(ent->name_lbl, tr("%s  v%s  (nieuw: v%s)", "%s  v%s  (new: v%s)"),
                                  ent->name, shown, ent->version);
        else if (shown[0])
            lv_label_set_text_fmt(ent->name_lbl, "%s  v%s", ent->name, shown);
        else
            lv_label_set_text(ent->name_lbl, ent->name);
    }

    if (is_inst && ent->gone) {
        /* Taken out of the catalog: not started any more; offer removal only. */
        if (ent->btn_update) lv_obj_add_flag(ent->btn_update, LV_OBJ_FLAG_HIDDEN);
        if (ent->badge_lbl) {
            lv_obj_clear_flag(ent->badge_lbl, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(ent->badge_lbl, tr("Niet meer in\nde catalogus", "No longer in\nthe catalog"));
            lv_obj_set_style_text_color(ent->badge_lbl, lv_color_hex(THEME_WARN_ORANGE), 0);
        }
        if (ent->btn_action_lbl) lv_label_set_text(ent->btn_action_lbl, tr("Verwijderen", "Uninstall"));
        if (ent->btn_action) lv_obj_set_style_bg_color(ent->btn_action, lv_color_hex(UI_BAD_BG), 0);
        return;
    }
    if (is_inst) {
        if (newer && !compatible) {
            /* An update exists but needs a newer FreeToon: say so instead of
             * offering a plugin the loader would refuse. */
            if (ent->btn_update) lv_obj_add_flag(ent->btn_update, LV_OBJ_FLAG_HIDDEN);
            if (ent->badge_lbl) {
                lv_obj_clear_flag(ent->badge_lbl, LV_OBJ_FLAG_HIDDEN);
                lv_label_set_text_fmt(ent->badge_lbl, tr("Update vereist\nFreeToon %s", "Update needs\nFreeToon %s"),
                                      ent->min_toonui);
                lv_obj_set_style_text_color(ent->badge_lbl, lv_color_hex(THEME_TEXT_DIM), 0);
            }
        } else if (update_available) {
            if (ent->badge_lbl) lv_obj_add_flag(ent->badge_lbl, LV_OBJ_FLAG_HIDDEN);
            if (ent->btn_update) {
                lv_obj_clear_flag(ent->btn_update, LV_OBJ_FLAG_HIDDEN);
                if (ent->btn_update_lbl)
                    lv_label_set_text_fmt(ent->btn_update_lbl, "%s %s", LV_SYMBOL_REFRESH, tr("Update nu", "Update now"));
            }
        } else {
            if (ent->btn_update) lv_obj_add_flag(ent->btn_update, LV_OBJ_FLAG_HIDDEN);
            if (ent->badge_lbl) {
                lv_obj_clear_flag(ent->badge_lbl, LV_OBJ_FLAG_HIDDEN);
                lv_label_set_text_fmt(ent->badge_lbl, LV_SYMBOL_OK " %s", tr("Geinstalleerd", "Installed"));
                lv_obj_set_style_text_color(ent->badge_lbl, lv_color_hex(0x3ec263), 0);
            }
        }
        if (ent->btn_action_lbl) {
            lv_label_set_text(ent->btn_action_lbl, tr("Verwijderen", "Uninstall"));
        }
        if (ent->btn_action) {
            lv_obj_set_style_bg_color(ent->btn_action, lv_color_hex(UI_BAD_BG), 0);
        }
    } else {
        if (ent->btn_update) lv_obj_add_flag(ent->btn_update, LV_OBJ_FLAG_HIDDEN);
        if (ent->badge_lbl) {
            lv_label_set_text(ent->badge_lbl, "");
            lv_obj_add_flag(ent->badge_lbl, LV_OBJ_FLAG_HIDDEN);
        }
        if (!compatible) {
            if (ent->btn_action_lbl)
                lv_label_set_text_fmt(ent->btn_action_lbl, tr("Vereist %s", "Needs %s"), ent->min_toonui);
            if (ent->btn_action)
                lv_obj_set_style_bg_color(ent->btn_action, lv_color_hex(THEME_BTN_BG), 0);
            return;
        }
        if (ent->btn_action_lbl) {
            lv_label_set_text(ent->btn_action_lbl,
                              install_helper_ok() ? tr("Installeren", "Install")
                                                  : tr("Geen helper", "No helper"));
        }
        if (ent->btn_action) {
            lv_obj_set_style_bg_color(ent->btn_action, lv_color_hex(0x2a4060), 0);
        }
    }
}

/* ===================================================================== */
/* Screen build                                                          */
/* ===================================================================== */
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

static void sort_entries_updates_first(void) {
    integration_t sorted[MAX_INTEGRATIONS];
    int count = 0;

    for (int i = 0; i < entry_count && count < MAX_INTEGRATIONS; i++) {
        if (entry_has_update(&entries[i])) {
            sorted[count++] = entries[i];
        }
    }

    for (int i = 0; i < entry_count && count < MAX_INTEGRATIONS; i++) {
        if (!entry_has_update(&entries[i])) {
            sorted[count++] = entries[i];
        }
    }

    for (int i = 0; i < count; i++) {
        entries[i] = sorted[i];
    }
    entry_count = count;
}

static void build_rows(void) {
    /* Wipe any previous rows */
    lv_obj_clean(list_box);

    /* Place apps with an available update on top of the list */
    sort_entries_updates_first();

    for (int i = 0; i < entry_count; i++) {
        integration_t * ent = &entries[i];
        ent->row = lv_obj_create(list_box);
        lv_obj_set_size(ent->row, SX(940), SY(90));
        lv_obj_set_style_bg_color(ent->row, lv_color_hex(THEME_CARD_BG), 0);
        lv_obj_set_style_border_color(ent->row, lv_color_hex(THEME_BORDER), 0);
        lv_obj_set_style_border_width(ent->row, settings.home_light_mode ? 1 : 0, 0);
        lv_obj_set_style_radius(ent->row, 12, 0);
        lv_obj_set_style_pad_all(ent->row, 10, 0);
        lv_obj_clear_flag(ent->row, LV_OBJ_FLAG_SCROLLABLE);

        /* Name + version on top row */
        lv_obj_t * lbl = lv_label_create(ent->row);
        lv_obj_set_style_text_font(lbl, SF(22), 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(THEME_TEXT_HI), 0);
        if (ent->version[0])
            lv_label_set_text_fmt(lbl, "%s  v%s", ent->name, ent->version);
        else
            lv_label_set_text(lbl, ent->name);
        lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, SX(4), 0);
        ent->name_lbl = lbl;   /* update_row_state() shows the installed version */

        /* Description, scrolling if long */
        lv_obj_t * desc = lv_label_create(ent->row);
        lv_obj_set_style_text_font(desc, SF(18), 0);
        lv_obj_set_style_text_color(desc, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_width(desc, SX(560));
        lv_label_set_long_mode(desc, LV_LABEL_LONG_WRAP);
        lv_label_set_text(desc, ent->description);
        lv_obj_align(desc, LV_ALIGN_TOP_LEFT, SX(4), SY(30));
        /* A long description wraps to a third line (e.g. the inverters app's
         * set-up page) that the fixed 90 px row cut off: grow the row to fit. */
        {
            lv_point_t ts;
            const lv_font_t * f = lv_obj_get_style_text_font(desc, 0);
            lv_txt_get_size(&ts, ent->description, f, lv_obj_get_style_text_letter_space(desc, 0),
                            lv_obj_get_style_text_line_space(desc, 0), SX(560), LV_TEXT_FLAG_NONE);
            lv_coord_t need = SY(30) + ts.y + 2 * 10 + SY(4);   /* text top + text + pad_all + margin */
            if (need > SY(90)) lv_obj_set_height(ent->row, need);
        }

        /* Status badge (e.g. "✓ Geïnstalleerd") */
        ent->badge_lbl = lv_label_create(ent->row);
        lv_obj_set_style_text_font(ent->badge_lbl, SF(18), 0);
        lv_obj_align(ent->badge_lbl, LV_ALIGN_RIGHT_MID, SX(-180), 0);

        /* Update button (shown when an update is available) */
        ent->btn_update = lv_btn_create(ent->row);
        lv_obj_set_size(ent->btn_update, SX(150), SY(52));
        lv_obj_align(ent->btn_update, LV_ALIGN_RIGHT_MID, SX(-180), 0);
        lv_obj_set_style_radius(ent->btn_update, 10, 0);
        lv_obj_set_style_bg_color(ent->btn_update, lv_color_hex(settings.home_light_mode ? 0x2563eb : 0x2a5d96), 0);
        lv_obj_add_event_cb(ent->btn_update, on_update_clicked, LV_EVENT_CLICKED, ent);

        ent->btn_update_lbl = lv_label_create(ent->btn_update);
        lv_obj_set_style_text_color(ent->btn_update_lbl, lv_color_hex(0xffffff), 0);
        lv_obj_set_style_text_font(ent->btn_update_lbl, SF(17), 0);
        lv_label_set_text_fmt(ent->btn_update_lbl, "%s %s", LV_SYMBOL_REFRESH, tr("Update nu", "Update now"));
        lv_obj_center(ent->btn_update_lbl);
        lv_obj_add_flag(ent->btn_update, LV_OBJ_FLAG_HIDDEN);

        /* Action button (Install or Uninstall) */
        ent->btn_action = lv_btn_create(ent->row);
        lv_obj_set_size(ent->btn_action, SX(160), SY(52));
        lv_obj_align(ent->btn_action, LV_ALIGN_RIGHT_MID, SX(-8), 0);
        lv_obj_set_style_radius(ent->btn_action, 10, 0);
        lv_obj_add_event_cb(ent->btn_action, on_action_clicked,
                            LV_EVENT_CLICKED, ent);

        ent->btn_action_lbl = lv_label_create(ent->btn_action);
        lv_obj_set_style_text_color(ent->btn_action_lbl,
                                    lv_color_hex(0xffffff), 0);
        lv_obj_set_style_text_font(ent->btn_action_lbl,
                                    SF(19), 0);
        lv_obj_center(ent->btn_action_lbl);

        update_row_state(ent);
    }
}

/* Something still points into entries[]: a single install/uninstall/update
 * thread (status 1/2/5; checked over the whole array, since reopening the
 * screen sets entry_count to 0 while such a thread may still run), the
 * update-all thread, or the open uninstall dialog (s_rm_ent). */
static int entries_busy(void) {
    if (s_update_all_active) return 1;
#ifndef WASM_BUILD
    if (s_rm_dlg) return 1;
#endif
    for (int i = 0; i < MAX_INTEGRATIONS; i++) {
        int st = entries[i].action_status;
        if (st == 1 || st == 2 || st == 5) return 1;
    }
    return 0;
}

/* Called by the periodic refresh timer (every 500 ms). */
static void refresh_cb(lv_timer_t * t) {
    (void)t;
    /* Take a finished catalog fetch, unless a thread or the dialog still holds
     * an entry: then wait for a later tick. */
    if (__atomic_load_n(&s_fetched_ready, __ATOMIC_ACQUIRE) && !entries_busy()) {
        memcpy(entries, s_fetched, sizeof entries);
        entry_count = s_fetched_count;
        __atomic_store_n(&s_fetched_ready, 0, __ATOMIC_RELAXED);
        s_prev_count = -1;   /* rebuild the rows, even when the count is the same */
    }
    if (g_fetch_dirty) {
        if (status_lbl) lv_label_set_text(status_lbl, g_fetch_msg);
        g_fetch_dirty = 0;
    }
    if (entry_count != s_prev_count) {
        build_rows();
        s_prev_count = entry_count;
    }
    int n_upd = 0;
    for (int i = 0; i < entry_count; i++) {
        update_row_state(&entries[i]);
        if (entry_has_update(&entries[i])) n_upd++;
    }
    /* "Alles updaten (N)" — only while there is something to update and no
     * update-all run is in progress. Compare-before-set: this runs 2x/s. */
    if (s_btn_upd_all && s_btn_upd_all_lbl) {
        if (n_upd > 0 && !s_update_all_active) {
            char t[48];
            snprintf(t, sizeof t, tr("Alles updaten (%d)", "Update all (%d)"), n_upd);
            if (strcmp(lv_label_get_text(s_btn_upd_all_lbl), t) != 0) lv_label_set_text(s_btn_upd_all_lbl, t);
            lv_obj_clear_flag(s_btn_upd_all, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_btn_upd_all, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

/* ---- Update all (#35) ----------------------------------------------------
 * Runs the install helper for every app with a compatible update, one after
 * the other on a background thread (each row shows "Updaten..."), then
 * restarts the UI once so the new plugins are loaded. */
static void * update_all_thread(void * arg) {
    (void)arg;
#ifndef WASM_BUILD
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
#endif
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
    status_lbl = NULL;
    s_btn_upd_all = NULL;
#ifndef WASM_BUILD
    s_rm_dlg = NULL; s_rm_sw = NULL; s_rm_ent = NULL;   /* deleted with the screen */
#endif
    s_btn_upd_all_lbl = NULL;
}

static void on_marketplace_refresh(lv_event_t * e) {
    (void)e;
    if (s_update_all_active) return;   /* don't rebuild entries[] under the update-all thread */
    tile_slots_init();
    s_prev_count = -1;
    start_catalog_fetch();
}

lv_obj_t * screen_marketplace_create(void) {
    if (scr_root) {
        lv_obj_del(scr_root);
        scr_root = NULL;
    }

    /* ui_page: title left, X right (ui_pop). Refresh and "Alles updaten" are header buttons
     * left of the X; the first call is the rightmost. */
    ui_page_t pg = ui_page_create(tr("Marktplaats", "Marketplace"), 0);
    scr_root = pg.root;
    lv_obj_add_event_cb(scr_root, on_scr_deleted, LV_EVENT_DELETE, NULL);

    ui_page_add_button_ex(&pg, LV_SYMBOL_REFRESH, on_marketplace_refresh, NULL,
                          UI_PAGE_BTN_NEUTRAL, 70);

    /* "Alles updaten (N)" left of refresh: text and visibility are set by refresh_cb */
    s_btn_upd_all = ui_page_add_button_ex(&pg, "", on_update_all, NULL, UI_PAGE_BTN_ACCENT, 230);
    s_btn_upd_all_lbl = lv_obj_get_child(s_btn_upd_all, 0);
    lv_obj_add_flag(s_btn_upd_all, LV_OBJ_FLAG_HIDDEN);

    /* Status line shown above the list while we fetch + report errors. */
    status_lbl = lv_label_create(scr_root);
    lv_obj_set_style_text_color(status_lbl, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(status_lbl, SF(18), 0);
    lv_label_set_text(status_lbl, tr("Catalogus ophalen...", "Fetching catalog..."));
    lv_obj_align(status_lbl, LV_ALIGN_TOP_LEFT, SX(22), SY(80));

    /* Scrollable container for the rows */
    list_box = lv_obj_create(scr_root);
    lv_obj_set_size(list_box, SX(980), SY(470));
    lv_obj_align(list_box, LV_ALIGN_TOP_LEFT, SX(22), SY(110));
    lv_obj_set_style_bg_opa(list_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(list_box, 0, 0);
    lv_obj_set_style_pad_all(list_box, 4, 0);
    lv_obj_set_style_pad_row(list_box, 10, 0);
    lv_obj_set_flex_flow(list_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(list_box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list_box, LV_SCROLLBAR_MODE_AUTO);

    /* Reset state and start fresh catalog fetch */
    catalog_len = 0;
    entry_count = 0;
    s_prev_count = -1;
    start_catalog_fetch();

    if (s_refresh_timer) lv_timer_del(s_refresh_timer);
    s_refresh_timer = lv_timer_create(refresh_cb, 500, NULL);

    return scr_root;
}
