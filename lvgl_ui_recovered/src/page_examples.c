/* page_examples.c: ready-made home pages by topic, and filling the free places. See page_examples.h. */
#include "page_examples.h"
#include "tile_slots.h"
#include "settings.h"
#include "i18n.h"
#include "camera.h"
#include "calendar.h"
#include "energy.h"
#include "homewizard.h"
#include "screen_zwave.h"
#include "tile_pinned.h"
#include "wastecollection.h"
#include "news.h"
#include <string.h>

int devices_hub_available(void);          /* screen_devices.c: any device backend configured */

static int local_on(const char * id) {
    for (int i = 0; i < tile_slots_local_count(); i++) if (!strcmp(tile_slots_local_id(i), id)) return tile_slots_local_enabled(i);
    return 0;
}

int pe_works(int type) {
    switch (type) {
    case LT_CLOCK: case LT_THERMOSTAT: case LT_THERMO_DIAL: case LT_FORECAST: case LT_RAINFALL: case LT_WEATHER_NOW:
    case LT_RADAR: case LT_ENERGY: case LT_ENERGYFLOW: case LT_CLOCKSTUDIO: return 1;
    case LT_NEWS_TICKER: case LT_NEWS_SUMMARY: return news_count() > 0;
    case LT_CALENDAR:    return calendar_configured();
    case LT_WASTE:       return waste_has_source();
    case LT_WATER:       return water_configured();
    case LT_VENT:        return local_on("local:vent");
    case LT_FAMILY:      return local_on("local:family");
    case LT_LIGHTS:      return devices_hub_available();
    case LT_SONOS:       return settings.sonos_host[0] != 0;
    case LT_SMARTPLUG:   return zwave_switch_count_cached() > 0 || homewizard_socket_count() > 0;
    case LT_HOMEY_FLOWS: return settings.enable_homey && settings.homey_host[0];
    case LT_PINNED:      return settings.enable_ha && pn_pinned_count() > 0;
    case LT_CAMERA:      return cam_configured(0);
    case LT_CAMERA2: case LT_CAMERA3: case LT_CAMERA4: return cam_configured(type - LT_CAMERA2 + 1);
#ifndef TOON1
    case LT_CLIMATE:     return 1;                /* the sensor of a Toon 2 */
#endif
    default:             return 0;                /* Integratie and WiFi-QR: a choice of the user */
    }
}

/* ---- the topics --------------------------------------------------------- */
#define CAND 6
typedef struct { signed char c, r, w, h; unsigned char t[CAND]; } place_t;
#define P_MAX 8
typedef struct {
    const char * nl, * en;
    signed char  thermo;          /* the place that becomes the thermostat when no page has one; -1: it is in there already */
    unsigned char must[2];        /* not offered without these */
    unsigned char unless;         /* not offered with this one: a fuller version of the same topic follows */
    place_t p[P_MAX];
} topic_t;

/* The top right corner has the round buttons of page 1 over it: no small clock or
 * thermostat there, and no Neerslag, whose own button is in that corner. */
static const topic_t TOPICS[] = {
    { "Ochtend", "Morning", 3, { 0 }, 0, {
        { 0, 0,  4, 3, { LT_CLOCK } },
        { 4, 0,  4, 3, { LT_WEATHER_NOW } },
        { 8, 0,  4, 3, { LT_WASTE, LT_FAMILY, LT_ENERGY } },
        { 0, 3,  4, 3, { LT_CALENDAR, LT_NEWS_SUMMARY, LT_THERMOSTAT } },
        { 4, 3,  8, 3, { LT_RAINFALL } },
        { 0, 6, 12, 2, { LT_FORECAST } } } },
    { "Weer", "Weather", 2, { 0 }, 0, {
        { 6, 0,  6, 5, { LT_RADAR } },
        { 0, 0,  6, 3, { LT_RAINFALL } },
        { 0, 3,  3, 2, { LT_WEATHER_NOW } },
        { 3, 3,  3, 2, { LT_CLOCK } },
        { 0, 5, 12, 3, { LT_FORECAST } } } },
    { "Energie", "Energy", 3, { 0 }, 0, {
        { 0, 0,  6, 5, { LT_ENERGYFLOW } },
        { 6, 0,  6, 3, { LT_ENERGY } },
        { 6, 3,  3, 3, { LT_WATER, LT_WEATHER_NOW } },
        { 9, 3,  3, 3, { LT_SMARTPLUG, LT_THERMOSTAT, LT_CLIMATE } },
        { 0, 5,  6, 3, { LT_FORECAST } },
        { 6, 6,  6, 2, { LT_CLOCK } } } },
    { "Huis", "Home", -1, { 0 }, 0, {
        { 0, 0,  6, 5, { LT_THERMO_DIAL } },
        { 6, 0,  6, 3, { LT_LIGHTS, LT_PINNED, LT_ENERGY } },
        { 6, 3,  3, 3, { LT_VENT, LT_CLIMATE, LT_WEATHER_NOW } },
        { 9, 3,  3, 3, { LT_FAMILY, LT_CLIMATE, LT_SONOS, LT_WASTE, LT_WATER, LT_ENERGY } },
        { 0, 5,  6, 3, { LT_CALENDAR, LT_RAINFALL } },
        { 6, 6,  6, 2, { LT_CLOCK } } } },
    { "Camera's", "Cameras", 2, { LT_CAMERA }, LT_CAMERA2, {
        { 0, 0,  8, 6, { LT_CAMERA } },
        { 8, 0,  4, 3, { LT_CLOCK } },
        { 8, 3,  4, 3, { LT_LIGHTS, LT_FAMILY, LT_WEATHER_NOW } },
        { 0, 6, 12, 2, { LT_FORECAST } } } },
    { "Camera's", "Cameras", 3, { LT_CAMERA, LT_CAMERA2 }, LT_CAMERA3, {
        { 0, 0,  6, 5, { LT_CAMERA } },
        { 6, 0,  6, 5, { LT_CAMERA2 } },
        { 0, 5,  4, 3, { LT_CLOCK } },
        { 4, 5,  4, 3, { LT_LIGHTS, LT_FAMILY, LT_ENERGY } },
        { 8, 5,  4, 3, { LT_WEATHER_NOW } } } },
    { "Camera's", "Cameras", 3, { LT_CAMERA, LT_CAMERA3 }, 0, {
        { 0, 0,  6, 4, { LT_CAMERA } },
        { 6, 0,  6, 4, { LT_CAMERA2, LT_CLOCK } },
        { 0, 4,  6, 4, { LT_CAMERA3 } },
        { 6, 4,  6, 4, { LT_CAMERA4, LT_CLOCK, LT_FORECAST } } } },
    { "Rust", "Calm", -1, { 0 }, 0, {
        { 0, 0,  5, 5, { LT_THERMO_DIAL } },
        { 5, 0,  7, 5, { LT_CLOCK } },
        { 0, 5, 12, 3, { LT_FORECAST } } } },
};
int pe_count(void) { return (int)(sizeof TOPICS / sizeof TOPICS[0]); }
const char * pe_name(int t) { return t >= 0 && t < pe_count() ? tr(TOPICS[t].nl, TOPICS[t].en) : ""; }

/* ---- rules -------------------------------------------------------------- */
static int is_thermo(int t) { return t == LT_THERMOSTAT || t == LT_THERMO_DIAL; }
static int is_clock(int t)  { return t == LT_CLOCK || t == LT_CLOCKSTUDIO; }
/* On the page already, or something that shows the same. */
static int there(const layout_tile_t * t, int n, int page, int type) {
    for (int i = 0; i < n; i++) {
        if (t[i].page != page || !t[i].visible) continue;
        if (t[i].type == type || (is_thermo(type) && is_thermo(t[i].type)) || (is_clock(type) && is_clock(t[i].type))) return 1;
    }
    return 0;
}
static int fits(int type, int w, int h) {
    int mw, mh;
    layout_type_min(type, &mw, &mh);
    return mw > 0 && w >= mw && h >= mh;
}
/* What can stand anywhere, the most useful first; for a place whose own tiles have nothing to show, and for gaps. */
static const unsigned char ANY[] = {
    LT_CLOCK, LT_WEATHER_NOW, LT_CALENDAR, LT_ENERGY, LT_WASTE, LT_RAINFALL, LT_FORECAST, LT_LIGHTS, LT_NEWS_SUMMARY, LT_WATER, LT_VENT,
    LT_FAMILY, LT_CLIMATE, LT_PINNED, LT_SMARTPLUG, LT_SONOS, LT_HOMEY_FLOWS, LT_RADAR, LT_THERMOSTAT, LT_ENERGYFLOW, LT_NEWS_TICKER,
};
static layout_tile_t mk(int type, int page, int c, int r, int w, int h) {
    return (layout_tile_t){ .type = type, .page = page, .col = c, .row = r, .w = w, .h = h, .visible = 1, .slot = -1 };
}

int pe_make(int topic, int page, int need_thermostat, layout_tile_t * out, int max) {
    if (topic < 0 || topic >= pe_count()) return 0;
    const topic_t * T = &TOPICS[topic];
    for (int i = 0; i < 2; i++) if (T->must[i] && !pe_works(T->must[i])) return 0;
    if (T->unless && pe_works(T->unless)) return 0;
    int n = 0;
    for (int i = 0; i < P_MAX && T->p[i].w; i++) {
        const place_t * p = &T->p[i];
        int type = need_thermostat && i == T->thermo ? LT_THERMOSTAT : LT_NONE;
        for (int k = 0; k < CAND && !type && p->t[k]; k++) {
            if (pe_works(p->t[k]) && fits(p->t[k], p->w, p->h) && !there(out, n, page, p->t[k])) type = p->t[k];
        }
        for (unsigned k = 0; k < sizeof ANY && !type; k++) {
            int later = 0;                       /* it is the first choice of a place further on */
            for (int j = i + 1; j < P_MAX && T->p[j].w; j++) later |= T->p[j].t[0] == ANY[k];
            if (!later && pe_works(ANY[k]) && fits(ANY[k], p->w, p->h) && !there(out, n, page, ANY[k])) type = ANY[k];
        }
        if (type && n < max) out[n++] = mk(type, page, p->c, p->r, p->w, p->h);
    }
    return n;
}

/* ---- the free places ---------------------------------------------------- */
typedef struct { int c, r, w, h; } rect_t;
/* The largest free rectangle; ties: the top one, then the left one. 0 = none of at least 2x1. */
static int largest(const unsigned char g[LAYOUT_ROWS][LAYOUT_COLS], rect_t * best) {
    int area = 0;
    for (int r = 0; r < LAYOUT_ROWS; r++)
        for (int c = 0; c < LAYOUT_COLS; c++) {
            int w = LAYOUT_COLS - c;
            for (int h = 1; r + h <= LAYOUT_ROWS; h++) {
                int k = 0;
                while (k < w && !g[r + h - 1][c + k]) k++;
                w = k;
                if (w < 2) break;
                if (w * h > area) { area = w * h; *best = (rect_t){ c, r, w, h }; }
            }
        }
    return area > 0;
}
/* A strip that is as wide as the page reads well; the other tiles get at most half of it. */
static int max_w(int type) {
    return type == LT_FORECAST || type == LT_NEWS_TICKER || type == LT_RAINFALL ? LAYOUT_COLS : 6;
}
/* How well `type` goes with what is on the page: the number of tiles of its best topic that are there. */
static int suits(const layout_tile_t * t, int n, int page, int type) {
    int best = 0;
    for (int k = 0; k < pe_count(); k++) {
        int in = 0, same = 0;
        for (int i = 0; i < P_MAX && TOPICS[k].p[i].w; i++)
            for (int j = 0; j < CAND && TOPICS[k].p[i].t[j]; j++) {
                in |= TOPICS[k].p[i].t[j] == type;
                if (!j) same += there(t, n, page, TOPICS[k].p[i].t[0]);
            }
        if (in && same > best) best = same;
    }
    return best;
}

_Static_assert(LT_COUNT <= 32, "the kinds no longer fit in the bits of `shown`");
int pe_type_of(const char * b) {
    static const struct { const char * id; int type; } T[] = {
        { "local:clock", LT_CLOCK }, { "local:agenda", LT_CALENDAR }, { "local:waste", LT_WASTE }, { "local:energy", LT_ENERGY },
        { "local:water", LT_WATER }, { "local:vent", LT_VENT }, { "local:family", LT_FAMILY }, { "local:weathernow", LT_WEATHER_NOW },
    };
    for (unsigned i = 0; b && i < sizeof T / sizeof T[0]; i++) if (!strcmp(T[i].id, b)) return T[i].type;
    return LT_NONE;
}

int pe_fill(const layout_t * L, int page, unsigned shown, layout_tile_t * out, int max) {
    layout_t all = *L;
    unsigned char g[LAYOUT_ROWS][LAYOUT_COLS] = {{0}};
    int added = 0, on_page = 0;
    for (int i = 0; i < L->count; i++) {
        const layout_tile_t * t = &L->tiles[i];
        if (t->page != page || !t->visible) continue;
        on_page++;
        for (int r = t->row; r < t->row + t->h; r++)
            for (int c = t->col; c < t->col + t->w; c++)
                if (r >= 0 && r < LAYOUT_ROWS && c >= 0 && c < LAYOUT_COLS) g[r][c] = 1;
    }
    if (max > LAYOUT_MAX_TILES - L->count) max = LAYOUT_MAX_TILES - L->count;
    if (page == 1 && max > TILE_SLOT_P1_N - on_page) max = TILE_SLOT_P1_N - on_page;   /* every tile of page 2 takes one of its slots */
    rect_t f;
    while (added < max && largest(g, &f)) {
        int type = LT_NONE, score = -1;
        for (unsigned k = 0; k < sizeof ANY; k++) {
            int s;
            if ((shown >> ANY[k] & 1) || !pe_works(ANY[k]) || !fits(ANY[k], f.w, f.h) || there(all.tiles, all.count, page, ANY[k])) continue;
            s = suits(all.tiles, all.count, page, ANY[k]);
            if (s > score) { score = s; type = ANY[k]; }
        }
        int w = f.w, h = f.h;
        if (type) {
            /* a big hole is for more than one tile; no rest of one cell, which nothing fits in */
            if (w > max_w(type)) w = w - max_w(type) >= 2 ? max_w(type) : w - 2;
            else if (w == 6 && h >= 3 && w * h > 18 && type != LT_ENERGYFLOW && type != LT_RADAR) h = h - 3 >= 2 ? 3 : h;
            if (h > 5) h = h - 4 >= 2 ? 4 : 5;
            if (!fits(type, w, h)) { w = f.w; h = f.h; }
            out[added] = mk(type, page, f.c, f.r, w, h);
            all.tiles[all.count++] = out[added++];
        }
        for (int r = f.r; r < f.r + h; r++) memset(&g[r][f.c], 1, (size_t)w);      /* also when nothing fits: not looked at again */
    }
    return added;
}
