/* tile_ext.c — a Home Assistant entity, Domoticz device or Homey device on an
 * Integratie tile. See tile_ext.h. */
#include "tile_ext.h"
#include "tile_slots.h"
#include "tile_rot.h"        /* tile_rot_has: a device that is one member of a rotation */
#include "settings.h"
#include "i18n.h"
#include "homeassistant.h"
#include "domoticz.h"
#include "homey_parse.h"     /* hy_fold_text: names -> what the UI fonts draw */
#include "homey.h"           /* Homey devices: homey_state, homey_onoff / homey_press */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(TILE_EXT_SLOTS == TILE_SLOT_COUNT, "settings.tile_slot_ext must cover every slot");

/* Copy a string into a fixed buffer. A function of its own so GCC does not guess that two
 * arrays of one struct (indexed by a variable) might overlap (-Wrestrict). */
static void __attribute__((noinline)) copy_str(char * dst, size_t n, const char * src)
{
    snprintf(dst, n, "%s", src);
}

static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static tile_ext_t g_cache[TILE_EXT_ALL];
static int        g_fetched[TILE_EXT_ALL];   /* fetched since bound (else "dirty") */

/* the settings field of an entry that is no tile slot (the Energiestroom tile's values) */
static char * extra_field(int slot, size_t * sz) {
    char * f = slot == TILE_EXT_EFLOW ? settings.eflow_ev : slot == TILE_EXT_EBAT ? settings.eflow_bat
             : slot == TILE_EXT_ESOC ? settings.eflow_soc : NULL;
    if (f && sz) *sz = sizeof settings.eflow_ev;        /* all three are char[96] */
    return f;
}

/* The device setting of a tile slot: settings.tile_slot_ext for slots 0..32, tile_slot_ext_more for the
 * dim screen's Integratie blocks 2..4 (slots 33..35), tile_slot_ext_p45 for pages 4 and 5. All are char[96]. */
static char * ext_field(int slot) {
    if (slot >= 0 && slot < 33) return settings.tile_slot_ext[slot];
    if (slot >= 33 && slot < 36) return settings.tile_slot_ext_more[slot - 33];
    if (slot >= 36 && slot < TILE_EXT_SLOTS) return settings.tile_slot_ext_p45[slot - 36];
    return NULL;
}
static void color_set(int slot, int mode);

/* the kind of a settings value by its prefix */
static int kind_of(const char * v) {
    return !strncmp(v, "ha:", 3) ? TEXT_HA : !strncmp(v, "dz:", 3) ? TEXT_DZ
         : !strncmp(v, "hy:", 3) ? TEXT_HY : TEXT_NONE;
}
static const char * kind_prefix(int kind) {
    return kind == TEXT_HA ? "ha" : kind == TEXT_DZ ? "dz" : "hy";
}

/* settings value "ha:<id>" / "dz:<idx>" / "hy:<device id>" -> kind + id */
static int parse_bind(int slot, char * id, size_t n) {
    if (slot >= TILE_EXT_SLOTS) {                /* the Energiestroom tile's values: no tile slot */
        const char * v = extra_field(slot, NULL);
        if (!v) return TEXT_NONE;
        int k = kind_of(v);
        if (k == TEXT_HY) k = TEXT_NONE;         /* its picker offers HA and Domoticz only */
        if (k && id) snprintf(id, n, "%s", v + 3);
        return k && v[3] ? k : TEXT_NONE;
    }
    if (slot < 0 || slot >= TILE_EXT_SLOTS) return TEXT_NONE;
    /* Does this tile show the device at all: as its fixed content, or as one member of its
     * rotation. Not "is it its turn now": that is the UI thread's tile_slots_binding() (not
     * thread-safe), and a rotating tile must keep being fetched and updated between its turns.
     * Runs on the HA and Domoticz threads too. */
    const char * b = tile_slots_binding_raw(slot);
    if (!(b && !strcmp(b, "local:ext")) && !tile_rot_has(slot, "local:ext")) return TEXT_NONE;
    const char * v = ext_field(slot);
    if (!v) return TEXT_NONE;
    int k = kind_of(v);
    if (k && id) snprintf(id, n, "%s", v + 3);
    return k && v[3] ? k : TEXT_NONE;
}

int tile_ext_kind(int slot) { return parse_bind(slot, NULL, 0); }

void tile_ext_bind(int slot, int kind, const char * id, const char * name) {
    if (slot < 0 || slot >= TILE_EXT_ALL) return;
    size_t fsz = sizeof settings.tile_slot_ext[0];
    char * field = slot >= TILE_EXT_SLOTS ? extra_field(slot, &fsz) : ext_field(slot);
    if (!field) return;
    pthread_mutex_lock(&g_mtx);
    memset(&g_cache[slot], 0, sizeof g_cache[slot]);
    g_fetched[slot] = 0;
    if (kind != TEXT_NONE && id && id[0]) {
        snprintf(field, fsz, "%s:%s", kind_prefix(kind), id);
        g_cache[slot].kind = kind;
        snprintf(g_cache[slot].id, sizeof g_cache[slot].id, "%s", id);
        snprintf(g_cache[slot].name, sizeof g_cache[slot].name, "%s", name ? name : "");
        hy_fold_text(g_cache[slot].name);
    } else {
        field[0] = 0;
    }
    pthread_mutex_unlock(&g_mtx);
    /* another device (or none): its colour is chosen again; saved with the binding below */
    if (slot < TILE_EXT_SLOTS && tile_ext_color_mode(slot) != TILE_EXT_COL_NONE)
        color_set(slot, TILE_EXT_COL_NONE);
    if (slot >= TILE_EXT_SLOTS) settings_save();                   /* no tile slot to bind */
    else tile_slots_bind(slot, kind != TEXT_NONE ? "local:ext" : "");   /* saves the settings */
    if (kind == TEXT_HA) ha_tiles_refresh_async();
    if (kind == TEXT_DZ) domoticz_tiles_refresh_async();
}

static int hy_state(const hy_dev_t * d);

/* Homey: a device's current state from the poller's list (name, value, on,
 * switchable into f). 1 = found. Not found: *err says whether to show "no
 * answer" (Homey off or failing, or its list has no such device) rather
 * than "..." (the first poll is still under way). */
static int hy_read(const char * id, tile_ext_t * f, int * err) {
    int found = 0;
    homey_lock();
    for (int i = 0; i < homey_state.ndev; i++) {
        const hy_dev_t * d = &homey_state.dev[i];
        if (strcmp(d->id, id)) continue;
        snprintf(f->name, sizeof f->name, "%s", d->name);
        tile_ext_homey_value(d, f->value, sizeof f->value, &f->on, &f->switchable);
        f->state = hy_state(d);
        found = 1;
        break;
    }
    int st = homey_state.status;
    homey_unlock();
    *err = !found && (!settings.enable_homey || st != HOMEY_ST_OFF);
    return found;
}

int tile_ext_get(int slot, tile_ext_t * out) {
    char id[96];
    int k = parse_bind(slot, id, sizeof id);
    if (!k) return 0;
    tile_ext_t hy;                                  /* Homey: read before taking g_mtx */
    int hy_found = 0, hy_err = 0;
    if (k == TEXT_HY) {
        memset(&hy, 0, sizeof hy);
        hy_found = hy_read(id, &hy, &hy_err);
    }
    pthread_mutex_lock(&g_mtx);
    if (g_cache[slot].kind != k || strcmp(g_cache[slot].id, id)) {   /* loaded from settings */
        memset(&g_cache[slot], 0, sizeof g_cache[slot]);
        g_cache[slot].kind = k;
        snprintf(g_cache[slot].id, sizeof g_cache[slot].id, "%s", id);
        g_fetched[slot] = 0;
    }
    if (k == TEXT_HY) {
        tile_ext_t * c = &g_cache[slot];
        if (hy_found) {
            /* Homey reports no change time: count from the first change seen */
            if (c->have && strcmp(c->value, hy.value)) c->changed = time(NULL);
            snprintf(c->name, sizeof c->name, "%s", hy.name);
            snprintf(c->value, sizeof c->value, "%s", hy.value);
            c->on = hy.on;
            c->state = hy.state;
            c->switchable = hy.switchable;
            c->have = 1;
            c->error = 0;
        } else {
            c->have = 0;
            c->error = hy_err;
            if (!c->name[0]) copy_str(c->name, sizeof c->name, "Homey");   /* not the uuid as the tile's title */
        }
    }
    *out = g_cache[slot];
    pthread_mutex_unlock(&g_mtx);
    return 1;
}

void tile_ext_describe(int slot, char * out, size_t n) {
    char id[96];
    int k = parse_bind(slot, id, sizeof id);
    if (k == TEXT_HA) snprintf(out, n, "Home Assistant: %s", id);
    else if (k == TEXT_DZ) snprintf(out, n, "Domoticz: %s %s", tr("apparaat", "device"), id);
    else if (k == TEXT_HY) {                        /* the id is a long uuid: show the name */
        tile_ext_t x;
        snprintf(out, n, "Homey: %s", tile_ext_get(slot, &x) && x.have && x.name[0] ? x.name
                                      : tr("apparaat (nog niet geladen)", "device (not loaded yet)"));
    }
    else out[0] = 0;
}

int tile_ext_next(int kind, int * it, char * id, size_t n, int only_dirty) {
    for (int s = *it < 0 ? 0 : *it; s < TILE_EXT_ALL; s++) {
        char v[96];
        if (parse_bind(s, v, sizeof v) != kind) continue;
        if (only_dirty) {
            pthread_mutex_lock(&g_mtx);
            int f = g_fetched[s] && g_cache[s].kind == kind && !strcmp(g_cache[s].id, v);
            pthread_mutex_unlock(&g_mtx);
            if (f) continue;
        }
        snprintf(id, n, "%s", v);
        *it = s + 1;
        return s;
    }
    *it = TILE_EXT_ALL;
    return -1;
}

int tile_ext_wants_ha(const char * entity_id) {
    for (int s = 0; s < TILE_EXT_ALL; s++) {
        char v[96];
        if (parse_bind(s, v, sizeof v) == TEXT_HA && !strcmp(v, entity_id)) return 1;
    }
    return 0;
}

/* ---- small JSON reads (first occurrence; "key" : "value", spaces allowed) */
static int jget(const char * j, const char * end, const char * key, char * out, size_t n) {
    char pat[48];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    out[0] = 0;
    for (const char * p = j; p && (p = strstr(p, pat)) != NULL && (!end || p < end); p += strlen(pat)) {
        const char * q = p + strlen(pat);
        while (*q == ' ') q++;
        if (*q != ':') continue;
        q++;
        while (*q == ' ') q++;
        size_t o = 0;
        if (*q == '"') {
            q++;
            while (*q && *q != '"' && (!end || q < end) && o + 1 < n) {
                if (*q == '\\' && q[1]) q++;            /* \" \\ \/ : keep the char */
                out[o++] = *q++;
            }
        } else {                                        /* number / true / null */
            while (*q && !strchr(",}] \r\n", *q) && o + 1 < n) out[o++] = *q++;
        }
        out[o] = 0;
        return o > 0;
    }
    return 0;
}

/* Unit -> UI fonts: keep the degree sign, ³ ² µ as 3 2 u, drop other non-ASCII. */
static void fold_unit(const char * in, char * out, size_t n) {
    size_t o = 0;
    for (const unsigned char * p = (const unsigned char *)in; *p && o + 3 < n; p++) {
        if (*p < 0x80) { out[o++] = (char)*p; continue; }
        if (p[0] == 0xC2 && p[1] == 0xB0) { out[o++] = (char)0xC2; out[o++] = (char)0xB0; p++; continue; }
        if (p[0] == 0xC2 && p[1] == 0xB3) { out[o++] = '3'; p++; continue; }
        if (p[0] == 0xC2 && p[1] == 0xB2) { out[o++] = '2'; p++; continue; }
        if (p[0] == 0xC2 && p[1] == 0xB5) { out[o++] = 'u'; p++; continue; }
        while ((p[1] & 0xC0) == 0x80) p++;              /* skip the rest of that char */
    }
    out[o] = 0;
}

/* "21.4300003" -> "21.43": at most 2 decimals, no trailing zeros added. */
static void fmt_number(const char * s, char * out, size_t n) {
    char * e;
    double v = strtod(s, &e);
    if (e == s || *e) { snprintf(out, n, "%s", s); return; }
    const char * dot = strchr(s, '.');
    int dec = dot ? (int)strlen(dot + 1) : 0;
    if (dec <= 2) { snprintf(out, n, "%s", s); return; }
    snprintf(out, n, "%.2f", v);
    char * d = strchr(out, '.');
    if (d) {
        char * z = out + strlen(out) - 1;
        while (z > d && *z == '0') *z-- = 0;
        if (z == d) *z = 0;
    }
}

/* "2026-11-27T14:05:01.123456+00:00" -> epoch */
static time_t parse_iso(const char * s) {
    int Y, M, D, h, m, sec;
    if (sscanf(s, "%d-%d-%dT%d:%d:%d", &Y, &M, &D, &h, &m, &sec) != 6) return 0;
    struct tm tm = { 0 };
    tm.tm_year = Y - 1900; tm.tm_mon = M - 1; tm.tm_mday = D;
    tm.tm_hour = h; tm.tm_min = m; tm.tm_sec = sec;
    time_t t = timegm(&tm);
    const char * z = s + 19;
    while (*z == '.' || (*z >= '0' && *z <= '9')) z++;
    if (*z == '+' || *z == '-') {
        int oh = 0, om = 0;
        sscanf(z + 1, "%d:%d", &oh, &om);
        long off = (oh * 60L + om) * 60L;
        t -= (*z == '+') ? off : -off;
    }
    return t;
}

void tile_ext_apply_ha(const char * entity_id, const char * json, int ok) {
    char state[64] = "", fname[64] = "", unit[24] = "", lc[40] = "", dclass[24] = "";
    if (ok && json) {
        jget(json, NULL, "state", state, sizeof state);
        jget(json, NULL, "friendly_name", fname, sizeof fname);
        jget(json, NULL, "unit_of_measurement", unit, sizeof unit);
        jget(json, NULL, "last_changed", lc, sizeof lc);
        jget(json, NULL, "device_class", dclass, sizeof dclass);
    }
    char dom[24];
    snprintf(dom, sizeof dom, "%.*s", (int)strcspn(entity_id, "."), entity_id);
    int sw = !strcmp(dom, "switch") || !strcmp(dom, "light") || !strcmp(dom, "input_boolean");
    int onoff = sw || !strcmp(dom, "binary_sensor");

    char val[64] = "";
    if (!state[0]) snprintf(val, sizeof val, "--");
    else if (!strcmp(state, "unavailable")) snprintf(val, sizeof val, "%s", tr("n.b.", "n/a"));
    else if (!strcmp(state, "unknown")) snprintf(val, sizeof val, "--");
    else if (onoff && (!strcmp(state, "on") || !strcmp(state, "off"))) {
        int on = !strcmp(state, "on");
        int opening = !strcmp(dclass, "door") || !strcmp(dclass, "window") ||
                      !strcmp(dclass, "opening") || !strcmp(dclass, "garage_door");
        snprintf(val, sizeof val, "%s", opening ? (on ? tr("Open", "Open") : tr("Dicht", "Closed"))
                                                : (on ? tr("Aan", "On") : tr("Uit", "Off")));
    } else {
        char num[48], u[24];
        fmt_number(state, num, sizeof num);
        hy_fold_text(num);
        fold_unit(unit, u, sizeof u);
        if (u[0]) snprintf(val, sizeof val, "%s %s", num, u);
        else snprintf(val, sizeof val, "%s", num);
    }
    hy_fold_text(fname);
    time_t ch = lc[0] ? parse_iso(lc) : 0;
    /* on / off for the colour: switches, lights, binary sensors; covers (a garage door) open /
     * closed; a lock unlocked / locked. Anything else (a number, a mode) has none. */
    int st = -1;
    if (onoff && (!strcmp(state, "on") || !strcmp(state, "off"))) st = !strcmp(state, "on");
    else if (!strcmp(dom, "cover") && (!strcmp(state, "open") || !strcmp(state, "opening"))) st = 1;
    else if (!strcmp(dom, "cover") && (!strcmp(state, "closed") || !strcmp(state, "closing"))) st = 0;
    else if (!strcmp(dom, "lock") && (!strcmp(state, "unlocked") || !strcmp(state, "open"))) st = 1;
    else if (!strcmp(dom, "lock") && !strcmp(state, "locked")) st = 0;

    pthread_mutex_lock(&g_mtx);
    for (int s = 0; s < TILE_EXT_ALL; s++) {
        char v[96];
        if (parse_bind(s, v, sizeof v) != TEXT_HA || strcmp(v, entity_id)) continue;
        tile_ext_t * c = &g_cache[s];
        c->kind = TEXT_HA;
        snprintf(c->id, sizeof c->id, "%s", entity_id);
        g_fetched[s] = 1;
        c->error = !ok || !state[0];
        if (c->error) continue;
        snprintf(c->value, sizeof c->value, "%s", val);
        if (fname[0]) snprintf(c->name, sizeof c->name, "%s", fname);
        if (ch) c->changed = ch;
        c->switchable = sw;
        c->on = !strcmp(state, "on");
        c->state = st;
        c->have = 1;
    }
    pthread_mutex_unlock(&g_mtx);
}

/* Domoticz LevelNames: "Off|Laag|Midden|Hoog" (older versions) or the same
 * base64-encoded (newer). dz_level_names() splits it into names[] and returns
 * the count; b64val() is its base64 digit decoder. */
static int b64val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}
static int dz_level_names(const char * in, char names[][24], int max) {
    char plain[400];
    if (strchr(in, '|')) {
        snprintf(plain, sizeof plain, "%s", in);
    } else {                                        /* base64 */
        size_t o = 0; int acc = 0, bits = 0;
        for (const char * p = in; *p && o + 1 < sizeof plain; p++) {
            int v = b64val(*p);
            if (v < 0) continue;                    /* '=' padding, stray chars */
            acc = (acc << 6) | v; bits += 6;
            if (bits >= 8) { bits -= 8; plain[o++] = (char)((acc >> bits) & 0xFF); }
        }
        plain[o] = 0;
        if (!strchr(plain, '|')) return 0;
    }
    int n = 0;
    for (char * s = plain; n < max; ) {
        char * bar = strchr(s, '|');
        if (bar) *bar = 0;
        snprintf(names[n], 24, "%.23s", s);
        hy_fold_text(names[n]);
        n++;
        if (!bar) break;
        s = bar + 1;
    }
    return n;
}

void tile_ext_apply_dz(int idx, const char * obj, const char * end, int ok) {
    char name[64] = "", data[64] = "", stype[32] = "", status[40] = "", lu[32] = "", usage[40] = "";
    char lnames[400] = "", lvl[16] = "", offh[8] = "";
    char levels[TILE_EXT_LEVELS][24];
    int nlev = 0, level = 0;
    if (ok && obj) {
        jget(obj, end, "Name", name, sizeof name);
        jget(obj, end, "Data", data, sizeof data);
        jget(obj, end, "Usage", usage, sizeof usage);
        /* P1 / counters: Data is "1234;567;..." - the current usage reads better */
        if (strchr(data, ';') && usage[0]) snprintf(data, sizeof data, "%s", usage);
        jget(obj, end, "SwitchType", stype, sizeof stype);
        jget(obj, end, "Status", status, sizeof status);
        jget(obj, end, "LastUpdate", lu, sizeof lu);
        jget(obj, end, "LevelNames", lnames, sizeof lnames);
        jget(obj, end, "Level", lvl, sizeof lvl);
        jget(obj, end, "LevelOffHidden", offh, sizeof offh);
    }
    int sw = !strcmp(stype, "On/Off") || !strcmp(stype, "Dimmer");
    int sel = !strcmp(stype, "Selector");
    if (sel) {
        nlev = dz_level_names(lnames, levels, TILE_EXT_LEVELS);
        level = atoi(lvl);
        if (nlev < 2) sel = 0;                       /* no usable names: show it as before */
    }
    char val[64] = "";
    int on = 0;
    if (sel) {
        int i = level / 10;                          /* Domoticz selector levels are 0, 10, 20, ... */
        if (i >= 0 && i < nlev) snprintf(val, sizeof val, "%s", levels[i]);
        else snprintf(val, sizeof val, "%s", status);
        on = level > 0;
    } else if (sw) {
        on = status[0] && strcmp(status, "Off") != 0;
        if (!strcmp(status, "On") || !strcmp(status, "Off")) snprintf(val, sizeof val, "%s", on ? tr("Aan", "On") : tr("Uit", "Off"));
        else snprintf(val, sizeof val, "%s", status);        /* "Set Level: 40 %" */
    } else {
        /* "21.5 C" / "21.5 C, 58 %": Domoticz writes Celsius as a bare C */
        size_t o = 0;
        for (const char * p = data; *p && o + 4 < sizeof val; p++) {
            if (*p == ' ' && p[1] == 'C' && (p[2] == 0 || p[2] == ',')) {
                val[o++] = ' '; val[o++] = (char)0xC2; val[o++] = (char)0xB0; val[o++] = 'C'; p++;
                continue;
            }
            val[o++] = *p;
        }
        val[o] = 0;
    }
    hy_fold_text(name);
    /* on / off for the colour: switches and selectors as above; contacts, doors, locks, blinds
     * and motion sensors by their Status. A sensor with a number has none. */
    int st = -1;
    if (sel || sw) st = on;
    else if (!strcmp(status, "On") || !strcmp(status, "Open") || !strcmp(status, "Unlocked")) st = 1;
    else if (!strcmp(status, "Off") || !strcmp(status, "Closed") || !strcmp(status, "Locked")) st = 0;
    time_t ch = 0;
    int Y, M, D, h, m, sec;
    if (sscanf(lu, "%d-%d-%d %d:%d:%d", &Y, &M, &D, &h, &m, &sec) == 6) {   /* Domoticz: local time */
        struct tm tm = { 0 };
        tm.tm_year = Y - 1900; tm.tm_mon = M - 1; tm.tm_mday = D;
        tm.tm_hour = h; tm.tm_min = m; tm.tm_sec = sec; tm.tm_isdst = -1;
        ch = mktime(&tm);
    }
    char want[16];
    snprintf(want, sizeof want, "%d", idx);
    pthread_mutex_lock(&g_mtx);
    for (int s = 0; s < TILE_EXT_ALL; s++) {
        char v[96];
        if (parse_bind(s, v, sizeof v) != TEXT_DZ || strcmp(v, want)) continue;
        tile_ext_t * c = &g_cache[s];
        c->kind = TEXT_DZ;
        snprintf(c->id, sizeof c->id, "%s", want);
        g_fetched[s] = 1;
        c->error = !ok || !name[0];
        if (c->error) continue;
        snprintf(c->value, sizeof c->value, "%s", val[0] ? val : "--");
        snprintf(c->name, sizeof c->name, "%s", name);
        if (ch > 0) c->changed = ch;
        c->switchable = sw || sel;
        c->on = on;
        c->state = st;
        c->selector = sel;
        c->level = level;
        c->nlevels = sel ? nlev : 0;
        c->off_hidden = sel && (!strcmp(offh, "true") || !strcmp(offh, "1"));
        for (int k = 0; k < c->nlevels; k++) snprintf(c->levels[k], sizeof c->levels[k], "%.23s", levels[k]);
        c->have = 1;
    }
    pthread_mutex_unlock(&g_mtx);
}

void tile_ext_set_level(int slot, int level) {
    if (slot < 0 || slot >= TILE_EXT_SLOTS) return;
    tile_ext_t c;
    if (!tile_ext_get(slot, &c) || c.kind != TEXT_DZ || !c.selector) return;
    domoticz_set_selector_async(atoi(c.id), level);
    /* show the chosen level at once; the next Domoticz value confirms it */
    pthread_mutex_lock(&g_mtx);
    tile_ext_t * g = &g_cache[slot];
    if (g->kind == TEXT_DZ && !strcmp(g->id, c.id) && g->selector) {
        g->level = level;
        g->on = level > 0;
        g->state = g->on;
        int i = level / 10;
        if (i >= 0 && i < g->nlevels) copy_str(g->value, sizeof g->value, g->levels[i]);
        g->changed = time(NULL);
    }
    pthread_mutex_unlock(&g_mtx);
}

int tile_ext_tap(int slot) {
    tile_ext_t c;
    if (!tile_ext_get(slot, &c)) return 0;
    if (!c.switchable || !c.have) return 1;         /* a sensor: a tap does nothing */
    if (c.kind == TEXT_DZ && c.selector) return 2;   /* the caller shows the levels */
    if (c.kind == TEXT_HY) {
        /* homey_* update homey_state at once; the next tile_ext_get shows it.
         * A scene / button has no onoff: homey_onoff refuses, press it. */
        if (homey_onoff(c.id, !c.on) != 0) homey_press(c.id);
        return 1;
    }
    if (c.kind == TEXT_HA) ha_entity_toggle_async(c.id);
    else if (c.kind == TEXT_DZ) domoticz_switch_async(atoi(c.id), "Toggle");
    /* show the new state at once; the backend's next value confirms it */
    pthread_mutex_lock(&g_mtx);
    tile_ext_t * g = &g_cache[slot];
    if (g->kind == c.kind && !strcmp(g->id, c.id) && (!strcmp(g->value, tr("Aan", "On")) || !strcmp(g->value, tr("Uit", "Off")))) {
        g->on = !g->on;
        if (g->state >= 0) g->state = g->on;
        snprintf(g->value, sizeof g->value, "%s", g->on ? tr("Aan", "On") : tr("Uit", "Off"));
        g->changed = time(NULL);
    }
    pthread_mutex_unlock(&g_mtx);
    return 1;
}

void tile_ext_age(time_t changed, char * out, size_t n) {
    out[0] = 0;
    if (changed <= 0) return;
    long d = (long)(time(NULL) - changed);
    if (d < 0) d = 0;
    if (d < 60) snprintf(out, n, "%s", tr("zojuist", "just now"));
    else if (d < 3600) snprintf(out, n, tr("%ld min geleden", "%ld min ago"), d / 60);
    else if (d < 24 * 3600) snprintf(out, n, tr("%ld uur geleden", "%ld h ago"), d / 3600);
    else snprintf(out, n, tr("%ld dagen geleden", "%ld days ago"), d / 86400);
}

/* ---- Homey: one short value per device, by what matters most for it */
static int hy_bool(const hy_dev_t * d, const char * cap) {    /* -1 unknown, 0, 1 */
    const hy_cap_t * c = hy_dev_cap(d, cap);
    return (c && (c->type == HY_V_BOOL || c->type == HY_V_NUM)) ? (c->num != 0) : -1;
}
static int hy_num(const hy_dev_t * d, const char * cap, double * v) {
    const hy_cap_t * c = hy_dev_cap(d, cap);
    if (!c || c->type != HY_V_NUM) return 0;
    *v = c->num;
    return 1;
}

void tile_ext_homey_value(const void * dev, char * out, size_t n, int * on, int * sw) {
    const hy_dev_t * d = dev;
    int b, is_on = 0, can = 0;
    double v, h;
    const hy_cap_t * ws = hy_dev_cap(d, "windowcoverings_state");
    if (!d->available) snprintf(out, n, "%s", tr("n.b.", "n/a"));
    else if ((b = hy_bool(d, "onoff")) >= 0) {
        is_on = b;
        can = homey_switchable(d);
        if (b && hy_num(d, "dim", &v)) snprintf(out, n, "%s %d%%", tr("Aan", "On"), (int)(v * 100 + 0.5));
        else snprintf(out, n, "%s", b ? tr("Aan", "On") : tr("Uit", "Off"));
    }
    else if (ws && ws->type == HY_V_STR)
        snprintf(out, n, "%s", !strcmp(ws->str, "up") ? tr("Open", "Open") : !strcmp(ws->str, "down") ? tr("Dicht", "Closed")
                             : !strcmp(ws->str, "idle") ? tr("Gestopt", "Stopped") : ws->str);
    else if (hy_num(d, "windowcoverings_set", &v)) snprintf(out, n, "%d%%", (int)(v * 100 + 0.5));
    else if ((b = hy_bool(d, "locked")) >= 0) snprintf(out, n, "%s", b ? tr("Op slot", "Locked") : tr("Niet op slot", "Unlocked"));
    else if ((b = hy_bool(d, "alarm_smoke")) == 1) snprintf(out, n, "%s", tr("ROOK", "SMOKE"));
    else if ((b = hy_bool(d, "alarm_water")) == 1) snprintf(out, n, "%s", tr("LEKKAGE", "LEAK"));
    else if (hy_num(d, "measure_temperature", &v)) {
        if (hy_num(d, "measure_humidity", &h)) snprintf(out, n, "%.1f \xc2\xb0" "C, %.0f %%", v, h);
        else snprintf(out, n, "%.1f \xc2\xb0" "C", v);
    }
    else if (hy_num(d, "measure_power", &v)) snprintf(out, n, "%.0f W", v);
    else if (hy_num(d, "measure_humidity", &v)) snprintf(out, n, "%.0f %%", v);
    else if ((b = hy_bool(d, "alarm_contact")) >= 0) snprintf(out, n, "%s", b ? tr("Open", "Open") : tr("Dicht", "Closed"));
    else if ((b = hy_bool(d, "alarm_motion")) >= 0) snprintf(out, n, "%s", b ? tr("Beweging", "Motion") : tr("Geen beweging", "No motion"));
    else if ((b = hy_bool(d, "alarm_presence")) >= 0) snprintf(out, n, "%s", b ? tr("Aanwezig", "Present") : tr("Afwezig", "Away"));
    else if (hy_num(d, "target_temperature", &v)) snprintf(out, n, "%.1f \xc2\xb0" "C", v);
    else if (hy_num(d, "meter_power", &v)) snprintf(out, n, "%.1f kWh", v);
    else if (hy_num(d, "meter_gas", &v)) snprintf(out, n, "%.2f m3", v);
    else if (hy_num(d, "measure_luminance", &v)) snprintf(out, n, "%.0f lx", v);
    else if (hy_num(d, "measure_battery", &v)) snprintf(out, n, "%.0f %%", v);
    else if (hy_dev_cap(d, "play_scene") || hy_dev_cap(d, "button")) {
        snprintf(out, n, "%s", hy_dev_cap(d, "play_scene") ? tr("Scene", "Scene") : tr("Knop", "Button"));
        can = !homey_read_only(d);
    }
    else snprintf(out, n, "--");
    if (on) *on = is_on;
    if (sw) *sw = can;
}

/* Homey: on / off for the colour, by the same capability tile_ext_homey_value shows (so the
 * colour always matches the text): onoff, a cover, a lock (unlocked = on), smoke / water alarm,
 * contact (open = on), motion, presence. A temperature or power value has none (-1). */
static int hy_state(const hy_dev_t * d) {
    int b;
    double v;
    if (!d->available) return -1;
    if ((b = hy_bool(d, "onoff")) >= 0) return b;
    const hy_cap_t * ws = hy_dev_cap(d, "windowcoverings_state");
    if (ws && ws->type == HY_V_STR)
        return !strcmp(ws->str, "up") ? 1 : !strcmp(ws->str, "down") ? 0 : -1;
    if (hy_num(d, "windowcoverings_set", &v)) return v > 0.01;
    if ((b = hy_bool(d, "locked")) >= 0) return !b;
    if (hy_bool(d, "alarm_smoke") == 1 || hy_bool(d, "alarm_water") == 1) return 1;
    if (hy_num(d, "measure_temperature", &v) || hy_num(d, "measure_power", &v) ||
        hy_num(d, "measure_humidity", &v)) return -1;
    if ((b = hy_bool(d, "alarm_contact")) >= 0) return b;
    if ((b = hy_bool(d, "alarm_motion")) >= 0) return b;
    if ((b = hy_bool(d, "alarm_presence")) >= 0) return b;
    return -1;
}

/* ---- colour by state: a digit per tile slot, in settings.tile_ext_color (slots 0..32) or, for the
 * dim screen's Integratie blocks 2..4 (slots 33..35), in tile_ext_color_dim; pages 4 and 5: tile_ext_color_p45 */
static char * color_str(int slot, int * idx, int * cap) {
    if (slot >= 0 && slot < 33) { *idx = slot; *cap = (int)sizeof settings.tile_ext_color - 1; return settings.tile_ext_color; }
    if (slot >= 36 && slot < TILE_EXT_SLOTS) { *idx = slot - 36; *cap = (int)sizeof settings.tile_ext_color_p45 - 1; return settings.tile_ext_color_p45; }
    if (slot >= 33 && slot < 36) { *idx = slot - 33; *cap = (int)sizeof settings.tile_ext_color_dim - 1; return settings.tile_ext_color_dim; }
    return NULL;
}

int tile_ext_color_mode(int slot) {
    int i, cap;
    const char * s = color_str(slot, &i, &cap);
    if (!s || i >= (int)strlen(s)) return TILE_EXT_COL_NONE;
    return s[i] == '1' ? TILE_EXT_COL_ON_RED : s[i] == '2' ? TILE_EXT_COL_ON_GREEN : TILE_EXT_COL_NONE;
}

/* Set without saving (tile_ext_bind saves with the binding). */
static void color_set(int slot, int mode) {
    int i, cap;
    char * s = color_str(slot, &i, &cap);
    if (!s || i >= cap) return;
    size_t n = strlen(s);
    while ((int)n <= i) s[n++] = '0';               /* pad the slots before it */
    s[n] = 0;
    s[i] = mode == TILE_EXT_COL_ON_RED ? '1' : mode == TILE_EXT_COL_ON_GREEN ? '2' : '0';
    while (n > 0 && s[n - 1] == '0') s[--n] = 0;    /* no colour anywhere: "" */
}

void tile_ext_set_color_mode(int slot, int mode) {
    color_set(slot, mode);
    settings_save();
}

void tile_ext_raw(int slot, char * out, size_t n, int * color) {
    const char * f = ext_field(slot);
    snprintf(out, n, "%s", f ? f : "");
    *color = tile_ext_color_mode(slot);
}

void tile_ext_raw_set(int slot, const char * v, int color) {
    char * f = ext_field(slot);
    if (!f) return;
    if (strcmp(f, v)) {
        pthread_mutex_lock(&g_mtx);
        memset(&g_cache[slot], 0, sizeof g_cache[slot]);
        g_fetched[slot] = 0;
        snprintf(f, sizeof settings.tile_slot_ext[0], "%s", v);
        pthread_mutex_unlock(&g_mtx);
    }
    if (tile_ext_color_mode(slot) != color) color_set(slot, color);
}

/* Red and green that read on the dark tiles and on the black dim screen without glaring. */
#define COL_RED   0xff3344      /* as the dim screen's too-low CH pressure */
#define COL_GREEN 0x4cd26a
int tile_ext_state_rgb(int slot, const tile_ext_t * x, unsigned int * rgb) {
    int m = tile_ext_color_mode(slot);
    if (m == TILE_EXT_COL_NONE || !x || !x->have || x->error || x->state < 0) return 0;
    int red = (m == TILE_EXT_COL_ON_RED) ? x->state : !x->state;
    *rgb = red ? COL_RED : COL_GREEN;
    return 1;
}

int * tile_ext_dim_only_on(int slot) {
    int k = tile_slot_dim_index(slot);
    if (k < 0) return NULL;
    return k == 0 ? &settings.dim_integ_only_on : &settings.dim_integ_only_on_more[k - 1];
}
