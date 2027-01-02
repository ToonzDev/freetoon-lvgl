/*
 * Tile-reassignment registry — scans /mnt/data/integrations on startup,
 * parses each manifest.json, exposes the result via tile_slots_xxx so the
 * Settings modal and home-tile renderer can iterate. BoxTalk subscribes
 * to each service so notify frames feed the latest-value cache; apps that
 * POST their value to the web API (pwa_server.c) go through
 * tile_slots_set_value(). Also keeps the slot -> integration bindings
 * (settings.tile_slot_*).
 */
#include "tile_slots.h"
#include "tile_app.h"
#include "settings.h"
#include "tile_rot.h"
#include "boxtalk.h"
#include "notify.h"
#include "i18n.h"
#include "homey_parse.h"   /* hy_fold_text */
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define INTEG_ROOT "/mnt/data/integrations"

/* $TOONUI_INTEG_ROOT: a directory of fake apps for the sim and tests
 * (app_updates.c reads the same variable). */
static const char * integ_root(void) {
    const char * d = getenv("TOONUI_INTEG_ROOT");
    return (d && *d) ? d : INTEG_ROOT;
}

static integration_meta_t g_integ[MAX_INSTALLED_INTEGRATIONS];
static int                g_integ_count = 0;
/* Serialises the WRITERS of g_integ: a rescan (UI or Marketplace thread), app
 * posts (web-server threads), BoxTalk notifies and the client mirror. The UI
 * thread reads without it, as before. */
static pthread_mutex_t    g_integ_mu = PTHREAD_MUTEX_INITIALIZER;

const char * tile_slot_label(int slot) {
    static char buf[48];
    if (slot == 0) return tr("Energie", "Energy");
    if (slot == 1) return tr("Familie", "Family");
    if (slot == 2) return tr("Ventilatie", "Ventilation");
    if (slot == 3) return tr("Water", "Water");
    if (slot == 4) return tr("Pagina 2 - Linksboven", "Page 2 - Top left");
    if (slot == 5) return tr("Pagina 2 - Rechtsboven", "Page 2 - Top right");
    if (slot == 6) return tr("Pagina 2 - Linksonder", "Page 2 - Bottom left");
    if (slot == 7) return tr("Pagina 2 - Rechtsonder", "Page 2 - Bottom right");
    if (slot >= TILE_SLOT_P1_0 && slot < TILE_SLOT_P1_END) {
        snprintf(buf, sizeof buf, "%s %d", tr("Pagina 2 - Slot", "Page 2 - Slot"), slot - TILE_SLOT_P1_0 + 1);
        return buf;
    }
    if (slot >= TILE_SLOT_HOME_0 && slot < TILE_SLOT_HOME_0 + TILE_SLOT_HOME_N) {
        snprintf(buf, sizeof buf, "%s %d", tr("Hoofdscherm - Integratie", "Home - Integration"), slot - TILE_SLOT_HOME_0 + 1);
        return buf;
    }
    if (slot == TILE_SLOT_DIM) return tr("Dimscherm - Integratie", "Dim screen - Integration");
    if (tile_slot_dim_index(slot) > 0) {
        snprintf(buf, sizeof buf, "%s %d", tr("Dimscherm - Integratie", "Dim screen - Integration"), tile_slot_dim_index(slot) + 1);
        return buf;
    }
    if (slot >= TILE_SLOT_P3_0 && slot < TILE_SLOT_P3_0 + TILE_SLOT_P3_N) {
        snprintf(buf, sizeof buf, "%s %d", tr("Pagina 3 - Slot", "Page 3 - Slot"), slot - TILE_SLOT_P3_0 + 1);
        return buf;
    }
    if (slot >= TILE_SLOT_P4_0 && slot < TILE_SLOT_P4_0 + TILE_SLOT_P4_N) {
        snprintf(buf, sizeof buf, "%s %d", tr("Pagina 4 - Slot", "Page 4 - Slot"), slot - TILE_SLOT_P4_0 + 1);
        return buf;
    }
    if (slot >= TILE_SLOT_P5_0 && slot < TILE_SLOT_P5_0 + TILE_SLOT_P5_N) {
        snprintf(buf, sizeof buf, "%s %d", tr("Pagina 5 - Slot", "Page 5 - Slot"), slot - TILE_SLOT_P5_0 + 1);
        return buf;
    }
    return "?";
}

/* ===================================================================== */
/* manifest.json walker — same brittle-but-OK grep style used by
 * screen_marketplace.c. Pulls "key":"value" or "key":{...} fields. */
/* ===================================================================== */
static void fold_ui(const char * in, char * out, size_t n);   /* below */
static int extract_str(const char * src, const char * key,
                       char * out, size_t outsz) {
    char needle[64];
    snprintf(needle, sizeof needle, "\"%s\"", key);
    const char * p = strstr(src, needle);
    if (!p) return 0;
    p = strchr(p, ':');
    if (!p) return 0;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\n') p++;
    if (*p != '"') return 0;
    p++;
    size_t n = 0;
    while (*p && *p != '"' && n + 1 < outsz) {
        if (*p == '\\' && p[1]) p++;
        out[n++] = *p++;
    }
    out[n] = 0;
    return 1;
}

/* The tile.* sub-fields live inside a nested object. Find the "tile":{"
 * boundary first, then run extract_str against just that substring so
 * we don't accidentally pick up a top-level "title" or "color". */
static int extract_tile_str(const char * src, const char * key,
                            char * out, size_t outsz) {
    const char * obj = strstr(src, "\"tile\"");
    if (!obj) return 0;
    obj = strchr(obj, '{');
    if (!obj) return 0;
    const char * end = strchr(obj, '}');
    if (!end) return 0;
    /* Copy the sub-object into a local buffer so extract_str's strstr
     * doesn't escape it. 512 chars handles any reasonable tile spec. */
    char sub[512];
    size_t n = (size_t)(end - obj);
    if (n >= sizeof sub) n = sizeof sub - 1;
    memcpy(sub, obj, n);
    sub[n] = 0;
    return extract_str(sub, key, out, outsz);
}

/* A string value of a TOP-LEVEL key of a JSON object ("" and 0 when the key
 * is missing, nested or not a string). An app's state.json is the app's own
 * file for its detail screen: PostNL's has a parcel list and no "value" at
 * all, and a nested "value" is never the tile's. */
static int json_top_str(const char * js, const char * key, char * out, size_t outsz) {
    out[0] = 0;
    size_t klen = strlen(key);
    int depth = 0;
    const char * p = js;
    while (*p) {
        if (*p == '{' || *p == '[') { depth++; p++; continue; }
        if (*p == '}' || *p == ']') { depth--; p++; continue; }
        if (*p != '"') { p++; continue; }
        const char * s = ++p;                       /* a string: key or value */
        while (*p && *p != '"') { if (*p == '\\' && p[1]) p++; p++; }
        if (!*p) return 0;
        size_t len = (size_t)(p - s);
        p++;
        if (depth != 1) continue;
        const char * q = p;
        while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        if (*q != ':') continue;                    /* a value, not a key */
        if (len != klen || strncmp(s, key, klen) != 0) continue;
        q++;
        while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        if (*q != '"') return 0;
        q++;
        size_t o = 0;
        while (*q && *q != '"') {
            if (*q == '\\' && q[1]) q++;
            if (o + 1 < outsz) out[o++] = *q;
            q++;
        }
        out[o] = 0;
        return 1;
    }
    return 0;
}

/* Read one integration's manifest into *m (0 = ok). */
static int load_manifest(const char * dir_path, integration_meta_t * m) {
    char path[512];   /* dir_path (up to 256) + "/manifest.json" */
    snprintf(path, sizeof path, "%.400s/manifest.json", dir_path);
    FILE * f = fopen(path, "r");
    if (!f) return -1;

    static char json[4096];
    size_t n = fread(json, 1, sizeof json - 1, f);
    json[n] = 0;
    fclose(f);
    if (n == 0) return -1;

    memset(m, 0, sizeof *m);

    if (!extract_str(json, "id", m->id, sizeof m->id)) return -1;
    extract_str(json, "name",       m->name,       sizeof m->name);
    extract_str(json, "version",    m->version,    sizeof m->version);
    extract_str(json, "service_id", m->service_id, sizeof m->service_id);
    extract_tile_str(json, "type",          m->tile_type,     sizeof m->tile_type);
    extract_tile_str(json, "title",         m->tile_title,    sizeof m->tile_title);
    extract_tile_str(json, "color",         m->tile_color,    sizeof m->tile_color);
    extract_tile_str(json, "icon",          m->tile_icon,     sizeof m->tile_icon);
    extract_tile_str(json, "value_field",   m->value_field,   sizeof m->value_field);
    extract_tile_str(json, "value_unit",    m->value_unit,    sizeof m->value_unit);
    extract_tile_str(json, "subtitle_field",m->subtitle_field,sizeof m->subtitle_field);
    extract_tile_str(json, "subtitle_unit", m->subtitle_unit, sizeof m->subtitle_unit);
    extract_tile_str(json, "alert_field",   m->alert_field,   sizeof m->alert_field);

    /* Check for optional detail_screen */
    const char * ds = strstr(json, "\"detail_screen\"");
    if (ds) {
        const char * ds_obj = strchr(ds, '{');
        if (ds_obj) {
            extract_str(ds_obj, "type", m->detail_type, sizeof m->detail_type);
            extract_str(ds_obj, "title", m->detail_title, sizeof m->detail_title);
            extract_str(ds_obj, "y_unit", m->detail_y_unit, sizeof m->detail_y_unit);

            /* Parse series array if present */
            const char * s_arr = strstr(ds_obj, "\"series\"");
            if (s_arr) {
                const char * p = strchr(s_arr, '[');
                while (p && *p && m->series_count < INTEG_MAX_SERIES) {
                    const char * obj_start = strchr(p, '{');
                    if (!obj_start) break;
                    const char * obj_end = strchr(obj_start, '}');
                    if (!obj_end) break;

                    char sbuf[512];
                    size_t slen = (size_t)(obj_end - obj_start + 1);
                    if (slen >= sizeof sbuf) slen = sizeof sbuf - 1;
                    memcpy(sbuf, obj_start, slen);
                    sbuf[slen] = 0;

                    integ_series_meta_t * ser = &m->series[m->series_count];
                    extract_str(sbuf, "name", ser->name, sizeof ser->name);
                    extract_str(sbuf, "color", ser->color, sizeof ser->color);
                    extract_str(sbuf, "live_field", ser->live_field, sizeof ser->live_field);
                    extract_str(sbuf, "data_file", ser->data_file, sizeof ser->data_file);
                    m->series_count++;

                    p = obj_end + 1;
                    const char * next_arr_end = strchr(p, ']');
                    const char * next_obj = strchr(p, '{');
                    if (next_arr_end && (!next_obj || next_arr_end < next_obj)) break;
                }
            }
        }
    }

    /* First tile value until the app posts one: its state.json, when that has
     * a top-level "value" (stocks, teletekst, sonos, ...). Not there (PostNL,
     * P2000: their state.json is a list for the detail screen) -> nothing,
     * the tile shows its "<title>..." placeholder. This used to leave `raw`
     * uninitialised on a miss, so the tile showed whatever the PREVIOUS app's
     * state.json had left on the stack (PostNL showing the AEX change). */
    char state_path[512];   /* dir_path (up to 256) + "/state.json" */
    snprintf(state_path, sizeof state_path, "%.400s/state.json", dir_path);
    FILE * sf = fopen(state_path, "r");
    if (sf) {
        static char sbuf[4096];
        size_t sn = fread(sbuf, 1, sizeof sbuf - 1, sf);
        sbuf[sn] = 0;
        fclose(sf);
        char raw[INTEG_VALUE_MAX];
        if (json_top_str(sbuf, "value", raw, sizeof raw) && raw[0]) {
            fold_ui(raw, (char *)m->latest_value, sizeof m->latest_value);
            json_top_str(sbuf, "subtitle", raw, sizeof raw);
            fold_ui(raw, (char *)m->latest_subtitle, sizeof m->latest_subtitle);
            json_top_str(sbuf, "alert", (char *)m->latest_alert, sizeof m->latest_alert);
        }
    }

    fprintf(stderr,
        "[tiles] loaded integration: id=%s service=%s title='%s' "
        "value=%s%s subtitle=%s%s detail=%s (series=%d)\n",
        m->id, m->service_id, m->tile_title,
        m->value_field, m->value_unit,
        m->subtitle_field, m->subtitle_unit,
        m->detail_type[0] ? m->detail_type : "none",
        m->series_count);
    return 0;
}

int tile_slots_integration_count(void) {
    return g_integ_count;
}

const integration_meta_t * tile_slots_integration_at(int i) {
    if (i < 0 || i >= g_integ_count) return NULL;
    return &g_integ[i];
}

const integration_meta_t * tile_slots_integration_by_id(const char * id) {
    if (!id || !id[0]) return NULL;
    const char * bare_id = (strncmp(id, "local:", 6) == 0) ? id + 6 : id;
    for (int i = 0; i < g_integ_count; i++)
        if (strcmp(g_integ[i].id, id) == 0 || strcmp(g_integ[i].id, bare_id) == 0) return &g_integ[i];
    return NULL;
}

const char * tile_slots_integration_title(const integration_meta_t * m) {
    if (!m) return "";
    const char * t = m->tile_title[0] ? m->tile_title : (m->name[0] ? m->name : m->id);
    if (!strcasecmp(t, "weather") || !strcasecmp(m->id, "weather")) {
        return tr("Weer", "Weather");
    }
    return t;
}

/* The app's own name (its manifest "name", as in the Marketplace), for lists where the user
 * picks an app: the tile title can be replaced by what the app posts ("BTC", "Adyen", a place). */
const char * tile_slots_integration_name(const integration_meta_t * m) {
    if (!m) return "";
    if (!strcasecmp(m->id, "weather")) return tr("Weer", "Weather");
    return m->name[0] ? m->name : (m->tile_title[0] ? m->tile_title : m->id);
}

/* Registry indices ordered by tile_slots_integration_name(), case-insensitive (insertion sort:
 * at most MAX_INSTALLED_INTEGRATIONS entries). Returns how many were written. */
int tile_slots_integration_sorted(int * order, int max) {
    int n = tile_slots_integration_count();
    if (n > max) n = max;
    for (int i = 0; i < n; i++) {
        int k = i;
        const char * ni = tile_slots_integration_name(tile_slots_integration_at(i));
        while (k > 0 && strcasecmp(tile_slots_integration_name(tile_slots_integration_at(order[k - 1])), ni) > 0) {
            order[k] = order[k - 1];
            k--;
        }
        order[k] = i;
    }
    return n;
}

#include "blesens.h"
/* Built-in local integrations selectable for the auto-rotate tile. */
static const struct { const char * id; const char * label; const char * label_en; } g_locals[] = {
    { "local:energy", "Energie",        "Energy" },
    { "local:water",  "Water (P1)",     "Water (P1)" },
    { "local:vent",   "Ventilatie",     "Ventilation" },
    { "local:family", "Familie",        "Family" },
    { "local:air",    "Luchtkwaliteit", "Air quality" },
    { "local:waste",  "Afval",          "Waste" },
    { "local:agenda", "Agenda",         "Calendar" },
    { "local:templogger", "Temperatuurlog", "Temperature log" },
};
/* after these: the picked Bluetooth sensors, "local:ble1".."local:ble8" (blesens.h) */
#define N_FIXED_LOCALS ((int)(sizeof g_locals / sizeof g_locals[0]))
int tile_slots_local_count(void) {
    return N_FIXED_LOCALS + BLESENS_PICK_MAX;
}
const char * tile_slots_local_id(int i) {
    if (i >= N_FIXED_LOCALS) return blesens_tile_id(i - N_FIXED_LOCALS);
    return (i >= 0) ? g_locals[i].id : "";
}
const char * tile_slots_local_label(int i) {
    if (i >= N_FIXED_LOCALS) return blesens_tile_label(i - N_FIXED_LOCALS);
    return (i >= 0) ? tr(g_locals[i].label, g_locals[i].label_en) : "";
}
#include "homewizard.h"
#include "ventilation.h"
#include "homeassistant.h"
#include "energy.h"

int tile_slots_local_enabled(int i) {
    if (i >= N_FIXED_LOCALS) return blesens_tile_enabled(i - N_FIXED_LOCALS);
    switch (i) {
        case 0: return 1;                                 /* energy — core (meteradapter/P1) */
        case 1: return water_configured();                /* energy.h: any water source */
        case 2: return settings.enable_vent     || (settings.client_mode && vent_state.connected);
        case 3: return (settings.enable_ha || (settings.client_mode && ha_state.connected)) &&
                       (settings.life360_a_entity[0] || settings.life360_b_entity[0] || settings.life360_c_entity[0] || ha_state.loc_a[0]);
        case 4: return 1;                                 /* air quality — core sensor */
        case 5: return 1;                                 /* waste pickup */
        case 6: return settings.calendar_enabled;
        case 7: return 1;                                 /* templogger */
        default: return 0;
    }
}

integration_meta_t * tile_slots_integration_by_service(const char * service_id) {
    if (!service_id || !service_id[0]) return NULL;
    for (int i = 0; i < g_integ_count; i++)
        if (strcmp(g_integ[i].service_id, service_id) == 0) return &g_integ[i];
    return NULL;
}

/* ===================================================================== */
/* Slot binding accessors — read/write settings.tile_slot_<name>          */
/* ===================================================================== */
static char * slot_field(int slot) {
    switch (slot) {
        case TILE_SLOT_ENERGY: return settings.tile_slot_energy;
        case TILE_SLOT_FAMILY: return settings.tile_slot_family;
        case TILE_SLOT_VENT:   return settings.tile_slot_vent;
        case TILE_SLOT_WATER:  return settings.tile_slot_water;
        default:
            if (slot >= TILE_SLOT_P1_0 && slot < TILE_SLOT_P1_END)
                return settings.tile_slot_page1[slot - TILE_SLOT_P1_0];
            if (slot >= TILE_SLOT_HOME_0 && slot < TILE_SLOT_HOME_0 + TILE_SLOT_HOME_N)
                return settings.tile_slot_home[slot - TILE_SLOT_HOME_0];
            if (slot == TILE_SLOT_DIM) return settings.tile_slot_dim;
            if (slot >= TILE_SLOT_DIM2 && slot < TILE_SLOT_DIM2 + TILE_SLOT_DIM_N - 1)
                return settings.tile_slot_dim_more[slot - TILE_SLOT_DIM2];
            if (slot >= TILE_SLOT_P3_0 && slot < TILE_SLOT_P3_0 + TILE_SLOT_P3_N)
                return settings.tile_slot_page3[slot - TILE_SLOT_P3_0];
            if (slot >= TILE_SLOT_P4_0 && slot < TILE_SLOT_P5_0 + TILE_SLOT_P5_N)
                return settings.tile_slot_page45[slot - TILE_SLOT_P4_0];
            return NULL;
    }
}

const char * tile_slots_binding_raw(int slot) {
    char * f = slot_field(slot);
    return (f && f[0]) ? f : NULL;
}

/* ---- Auto-rotate (the configuration itself is in tile_rot.c) ---- */
static int slot_ok(int slot) { return slot >= 0 && slot < TILE_SLOT_COUNT; }
int tile_slots_rotating(int slot) {            /* really cycling: on, two or more members */
    return slot_ok(slot) && tile_rot_on(slot) && tile_rot_count(slot) >= 2;
}
int tile_slots_rot_seconds(int slot) { return tile_rot_secs(slot); }
int tile_slots_rot_has(int slot, const char * id) { return slot_ok(slot) && tile_rot_has(slot, id); }
int tile_slots_rot_set(int slot, const char * id, int on) { return slot_ok(slot) && tile_rot_set_member(slot, id, on); }
void tile_slots_rot_clear(int slot) { tile_rot_clear(slot); }

/* Can this member be shown right now? An app that was uninstalled, or a sensor that is no
 * longer picked, is skipped instead of showing "tap to assign" for a whole interval. */
static int rot_member_usable(const char * id) {
    if (!strcmp(id, "-") || !strncmp(id, "local:", 6)) return 1;
    if (!strcmp(id, "agenda") || !strcmp(id, "sonos") || !strcmp(id, "temperaturelogger")) return 1;   /* old aliases */
    return tile_slots_integration_by_id(id) != NULL;
}

/* Rotation clock and pause. A touch stops the rotation of every tile for ROT_PAUSE_MS, at what
 * the user was looking at: the clock is frozen at the first touch, so a content cannot slide
 * away between the press and the release (the thermostat, say). */
#define ROT_PAUSE_MS 20000
static long long g_pause_until_ms = 0, g_freeze_ms = 0;
static long long g_frame_ms = -1;                    /* when the home screen was last drawn (tile_slots_rot_frame) */
static unsigned  g_integ_gen = 1;                     /* bumped when the app registry changes */
static long long mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static int (*g_rot_hit)(int x, int y) = NULL;
void tile_slots_rot_set_hit(int (*hit)(int x, int y)) { g_rot_hit = hit; }
void tile_slots_rot_touch_at(int x, int y) {
    if (g_rot_hit && g_rot_hit(x, y)) tile_slots_rot_touch();
}
/* The clock rotation follows: the time of the last home refresh, so what a tap opens is what the
 * tile shows (the turn can change between two refreshes); the real clock when nobody draws. */
static long long rot_now_ms(void) { return g_frame_ms >= 0 ? g_frame_ms : mono_ms(); }
void tile_slots_rot_frame(void) { g_frame_ms = mono_ms(); }
void tile_slots_rot_touch(void) {
    long long now = mono_ms();
    if (now >= g_pause_until_ms) g_freeze_ms = rot_now_ms();     /* stand still on what is drawn */
    g_pause_until_ms = now + ROT_PAUSE_MS;
}
int tile_slots_rot_paused(void) { return mono_ms() < g_pause_until_ms; }

/* What the member in turn is, per tile, kept until the turn or any list changes: the tile
 * is asked several times per refresh (labels, title, a tap), so this is worked out once. */
typedef struct {
    int valid, n, pos, isnull;                        /* n = usable members, pos = the one in turn */
    long long turn;
    unsigned gen, igen;
    char id[INTEG_ID_MAX + 8];
} rot_cache_t;
static rot_cache_t g_rc[TILE_SLOT_COUNT];

/* The member whose turn it is: the clock decides (seconds / interval), so rotating tiles stay
 * in step and no timer is needed. Unusable members are skipped; none usable = the fixed binding. */
const char * tile_slots_binding(int slot) {
    if (slot_ok(slot) && tile_rot_on(slot)) {
        rot_cache_t * c = &g_rc[slot];
        long long sec = (tile_slots_rot_paused() ? g_freeze_ms : rot_now_ms()) / 1000;
        long long turn = sec / tile_rot_secs(slot);
        unsigned gen = tile_rot_generation();
        if (!(c->valid && c->turn == turn && c->gen == gen && c->igen == g_integ_gen)) {
            char id[INTEG_ID_MAX + 8];
            int n = tile_rot_count(slot), usable = 0;
            for (int i = 0; i < n; i++)
                if (tile_rot_member(slot, i, id, sizeof id) && rot_member_usable(id)) usable++;
            c->valid = 1; c->turn = turn; c->gen = gen; c->igen = g_integ_gen; c->n = usable; c->pos = -1; c->isnull = 0; c->id[0] = 0;
            if (usable > 0) {
                int want = (int)(turn % usable);
                for (int i = 0, k = 0; i < n; i++) {
                    if (!tile_rot_member(slot, i, id, sizeof id) || !rot_member_usable(id)) continue;
                    if (k++ != want) continue;
                    snprintf(c->id, sizeof c->id, "%s", id);
                    c->pos = want;
                    c->isnull = !strcmp(id, "-");     /* "-" = the tile's own content */
                    break;
                }
            }
        }
        if (c->n > 0) return c->isnull ? NULL : c->id;
    }
    return tile_slots_binding_raw(slot);
}

/* Which of the usable members is shown (0-based, -1 = none) and how many there are. */
int tile_slots_rot_pos(int slot, int * n) {
    if (n) *n = 0;
    if (!slot_ok(slot) || !tile_rot_on(slot)) return -1;
    (void)tile_slots_binding(slot);
    if (n) *n = g_rc[slot].n;
    return g_rc[slot].n > 0 ? g_rc[slot].pos : -1;
}

const integration_meta_t * tile_slots_meta_for(int slot) {
    const char * id = tile_slots_binding(slot);
    if (!id) return NULL;
    return tile_slots_integration_by_id(id);
}

void tile_slots_set(int slot, const char * integration_id) {
    char * f = slot_field(slot);
    if (!f) return;
    /* every tile_slot_* field is char[48], as tile_slot_energy */
    snprintf(f, sizeof settings.tile_slot_energy, "%s",
             integration_id ? integration_id : "");
    fprintf(stderr, "[tiles] slot %s bound to '%s'\n",
            tile_slot_label(slot), f);
}
void tile_slots_bind(int slot, const char * integration_id) {
    if (!slot_field(slot)) return;
    tile_slots_set(slot, integration_id);
    settings_save();
}

/* ===================================================================== */
/* BoxTalk notify dispatch — called from boxtalk.c when an unknown        */
/* service notify lands.                                                  */
/* ===================================================================== */
static void extract_field_value(const char * xml, const char * field,
                                char * out, size_t outsz) {
    if (!field || !field[0]) { out[0] = 0; return; }
    char open[64];
    snprintf(open, sizeof open, "<%s>", field);
    const char * p = strstr(xml, open);
    if (!p) { out[0] = 0; return; }
    p += strlen(open);
    char close[64];
    snprintf(close, sizeof close, "</%s>", field);
    const char * e = strstr(p, close);
    if (!e) { out[0] = 0; return; }
    size_t n = (size_t)(e - p);
    if (n >= outsz) n = outsz - 1;
    memcpy(out, p, n);
    out[n] = 0;
}

/* Slave bridge — replace the entire registry with a remote snapshot.
 * The slave doesn't run BoxTalk subscriptions; the master does, and
 * delivers per-integration manifest + latest_value/subtitle in every SSE
 * frame. We just copy them in. Idempotent; safe to call on each frame. */
void tile_slots_set_from_remote(int n, const integration_meta_t * src) {
    if (n < 0) n = 0;
    if (n > MAX_INSTALLED_INTEGRATIONS) n = MAX_INSTALLED_INTEGRATIONS;
    pthread_mutex_lock(&g_integ_mu);
    if (n < g_integ_count) g_integ_count = n;
    for (int i = 0; i < n; i++) g_integ[i] = src[i];
    g_integ_count = n;
    g_integ_gen++;
    pthread_mutex_unlock(&g_integ_mu);
}

/* An app's text -> what every UI font can draw: ASCII and the degree sign
 * stay, accented letters fold to their base letter (ë -> e), the rest goes.
 * The Montserrat sizes have no Latin-1 at all: a Teletekst headline with
 * "ë" showed an empty box. */
static void fold_ui(const char * in, char * out, size_t n) {
    size_t o = 0;
    const unsigned char * p = (const unsigned char *)in;
    while (*p && o + 3 < n) {
        if (*p < 0x80) { out[o++] = (char)*p++; continue; }
        if (p[0] == 0xC2 && p[1] == 0xB0) { out[o++] = (char)0xC2; out[o++] = (char)0xB0; p += 2; continue; }
        size_t l = (*p >= 0xF0) ? 4 : (*p >= 0xE0) ? 3 : (*p >= 0xC0) ? 2 : 1;
        char one[8] = "";
        size_t k = 0;
        for (; k < l && p[k]; k++) one[k] = (char)p[k];
        one[k] = 0;
        hy_fold_text(one);                     /* "" when it has no ASCII form */
        for (char * c = one; *c && o + 1 < n; c++) out[o++] = *c;
        p += k;
    }
    out[o] = 0;
}

void tile_slots_set_value(const char * integration_id, const char * val, const char * sub, const char * alert) {
    if (!integration_id || !integration_id[0]) return;
    const char * bare_id = (strncmp(integration_id, "local:", 6) == 0) ? integration_id + 6 : integration_id;
    pthread_mutex_lock(&g_integ_mu);
    for (int i = 0; i < g_integ_count; i++) {
        if (strcmp(g_integ[i].id, integration_id) == 0 || strcmp(g_integ[i].id, bare_id) == 0) {
            if (val) fold_ui(val, (char *)g_integ[i].latest_value, sizeof(g_integ[i].latest_value));
            if (sub) fold_ui(sub, (char *)g_integ[i].latest_subtitle, sizeof(g_integ[i].latest_subtitle));
            if (alert) {
                if (strcmp(alert, (char *)g_integ[i].latest_alert) != 0) {
                    if (alert[0]) notify_show("integration", g_integ[i].service_id, alert);
                    else          notify_clear("integration", g_integ[i].service_id);
                    snprintf((char *)g_integ[i].latest_alert, sizeof(g_integ[i].latest_alert), "%s", alert);
                }
            }
            g_integ[i].latest_epoch = (long)time(NULL);
            break;
        }
    }
    pthread_mutex_unlock(&g_integ_mu);
}

void tile_slots_set_title(const char * integration_id, const char * title) {
    if (!integration_id || !integration_id[0] || !title || !title[0]) return;
    const char * bare_id = (strncmp(integration_id, "local:", 6) == 0) ? integration_id + 6 : integration_id;
    pthread_mutex_lock(&g_integ_mu);
    for (int i = 0; i < g_integ_count; i++) {
        if (strcmp(g_integ[i].id, integration_id) == 0 || strcmp(g_integ[i].id, bare_id) == 0) {
            snprintf(g_integ[i].tile_title, sizeof(g_integ[i].tile_title), "%s", title);
            break;
        }
    }
    pthread_mutex_unlock(&g_integ_mu);
}

void tile_slots_on_notify(const char * service_id, const char * xml) {
    pthread_mutex_lock(&g_integ_mu);
    integration_meta_t * m = tile_slots_integration_by_service(service_id);
    if (!m) { pthread_mutex_unlock(&g_integ_mu); return; }

    /* Folded like tile_slots_set_value: the tile fonts have no accented
     * letters, which would show as boxes. */
    char buf[INTEG_VALUE_MAX];
    if (m->value_field[0]) {
        extract_field_value(xml, m->value_field, buf, sizeof buf);
        if (buf[0]) fold_ui(buf, (char *)m->latest_value, sizeof m->latest_value);
    }
    if (m->subtitle_field[0]) {
        extract_field_value(xml, m->subtitle_field, buf, sizeof buf);
        if (buf[0]) fold_ui(buf, (char *)m->latest_subtitle, sizeof m->latest_subtitle);
    }
    /* Generic alert channel: integration sets <alert_field> non-empty to raise
     * a notification, empty to clear it. Edge-triggered on a change of text so
     * we don't re-post the same alert every notify cycle. */
    if (m->alert_field[0]) {
        extract_field_value(xml, m->alert_field, buf, sizeof buf);
        if (strcmp(buf, (char *)m->latest_alert) != 0) {
            if (buf[0]) notify_show("integration", m->service_id, buf);
            else        notify_clear("integration", m->service_id);
            snprintf((char *)m->latest_alert, sizeof m->latest_alert, "%s", buf);
        }
    }
    m->latest_epoch = (long)time(NULL);
    pthread_mutex_unlock(&g_integ_mu);
}

/* ===================================================================== */
/* Init — scan + register integrations + ask boxtalk to subscribe         */
/* ===================================================================== */
/* Apps installed on this Toon itself (at start-up): a client with apps of
 * its own does not take the master's list (client_link.c). */
static int g_local_integ = 0;
int tile_slots_own_app_count(void) { return g_local_integ; }

/* (Re)scan. Runs at start-up and again from the Marketplace (also from its
 * background threads). The new list is built aside and then copied in, and
 * an app that is still installed KEEPS the value it last posted: entries are
 * matched by id, never by position (the scan order is the directory's, which
 * changes when an app is installed or removed). Before, every rescan wiped
 * all tile values until each app posted again. */
int tile_slots_init(void) {
    static integration_meta_t scan[MAX_INSTALLED_INTEGRATIONS];
    pthread_mutex_lock(&g_integ_mu);
    int n = 0;
    DIR * d = opendir(integ_root());
    if (!d) {
        fprintf(stderr, "[tiles] no %s dir — no marketplace integrations\n",
                integ_root());
    } else {
        struct dirent * e;
        while (n < MAX_INSTALLED_INTEGRATIONS && (e = readdir(d))) {
            if (e->d_name[0] == '.') continue;
            char sub[512];   /* root + "/" + a directory name (up to 255) */
            snprintf(sub, sizeof sub, "%s/%s", integ_root(), e->d_name);
            struct stat st;
            if (stat(sub, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            if (load_manifest(sub, &scan[n]) == 0) n++;
        }
        closedir(d);
    }

    for (int i = 0; i < n; i++) {
        for (int k = 0; k < g_integ_count; k++) {
            const integration_meta_t * o = &g_integ[k];
            if (strcmp(o->id, scan[i].id) != 0 || !o->latest_epoch) continue;
            memcpy((char *)scan[i].latest_value,    (const char *)o->latest_value,    sizeof o->latest_value);
            memcpy((char *)scan[i].latest_subtitle, (const char *)o->latest_subtitle, sizeof o->latest_subtitle);
            memcpy((char *)scan[i].latest_alert,    (const char *)o->latest_alert,    sizeof o->latest_alert);
            scan[i].latest_epoch = o->latest_epoch;
            break;
        }
    }

    /* The UI thread reads g_integ without the lock: never let it see a count
     * covering entries that are not filled in yet. */
    if (n < g_integ_count) g_integ_count = n;
    memcpy(g_integ, scan, (size_t)n * sizeof scan[0]);
    g_integ_count = n;
    g_integ_gen++;
    g_local_integ = n;
    pthread_mutex_unlock(&g_integ_mu);
    tile_app_rescan();                       /* their own tiles too (tile_app.h) */
    fprintf(stderr, "[tiles] %d integrations registered\n", n);
    return 0;
}

/* Called by boxtalk after the handshake / on every reconnect — the broker
 * doesn't persist subscriptions across a socket drop. */
void tile_slots_subscribe_all(void) {
    for (int i = 0; i < g_integ_count; i++) {
        if (g_integ[i].service_id[0]) {
            /* Subscribe with the FULL serviceId URN, like every built-in service
             * (boxtalk.c subscribes TemperatureSensor/BoilerInfo/… as
             * "urn:hcb-hae-com:serviceId:<name>"). The broker routes notifies by
             * exact serviceid, and providers publish the URN form
             * (urn:hcb-hae-com:serviceId:cryptoTicker), so a bare-id subscription
             * never matched -> the notify was never delivered and the tile stayed
             * empty. handle_notify still matches the manifest by stripped tail. */
            char urn[INTEG_SERVICE_MAX + 32];
            snprintf(urn, sizeof urn, "urn:hcb-hae-com:serviceId:%s",
                     g_integ[i].service_id);
            boxtalk_subscribe_service(urn);
        }
    }
}

