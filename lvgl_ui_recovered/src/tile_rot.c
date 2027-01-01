/* tile_rot.c - per-tile auto-rotate configuration; see tile_rot.h for the file format and
 * the rules that keep it growable (sparse, unbounded, unknown keys preserved). */
#include "tile_rot.h"
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <pthread.h>

typedef struct { char * k; char * v; } kv_t;
typedef struct { int idx; char * id; } mem_t;
typedef struct {
    int     slot, on, secs;          /* secs 0 = never set */
    mem_t * m;  int nm, mcap;        /* members, sorted by idx */
    kv_t  * x;  int nx, xcap;        /* fields this version does not know, kept verbatim */
} ent_t;

static ent_t * g_e;  static int g_n, g_cap;
static kv_t  * g_x;  static int g_nx, g_xcap;     /* unknown top-level keys */
static int     g_version;
static unsigned g_gen = 1;                   /* bumped on every change: a cached answer is then stale */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
#define LOCK()   pthread_mutex_lock(&mu)
#define UNLOCK() pthread_mutex_unlock(&mu)

static char * dup_str(const char * s) {
    size_t n = strlen(s) + 1;
    char * p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}
static int id_ok(const char * id) {
    size_t n = strlen(id);
    if (n == 0 || n > 255) return 0;
    for (const unsigned char * p = (const unsigned char *)id; *p; p++)
        if (*p < 0x20 || *p == 0x7f) return 0;
    return 1;
}
static int clamp_secs(int v) { return v < TILE_ROT_SECS_MIN ? TILE_ROT_SECS_MIN : (v > TILE_ROT_SECS_MAX ? TILE_ROT_SECS_MAX : v); }

static void kv_set(kv_t ** a, int * n, int * cap, const char * k, const char * v) {
    for (int i = 0; i < *n; i++)
        if (!strcmp((*a)[i].k, k)) { char * nv = dup_str(v); if (nv) { free((*a)[i].v); (*a)[i].v = nv; } return; }
    if (*n >= 256) return;                                   /* a runaway file cannot grow without end */
    if (*n >= *cap) {
        int nc = *cap ? *cap * 2 : 4;
        kv_t * p = realloc(*a, (size_t)nc * sizeof **a);
        if (!p) return;
        *a = p; *cap = nc;
    }
    (*a)[*n].k = dup_str(k); (*a)[*n].v = dup_str(v);
    if (!(*a)[*n].k || !(*a)[*n].v) { free((*a)[*n].k); free((*a)[*n].v); return; }
    (*n)++;
}
static void kv_free(kv_t * a, int n) {
    for (int i = 0; i < n; i++) { free(a[i].k); free(a[i].v); }
    free(a);
}
static void ent_free(ent_t * e) {
    for (int i = 0; i < e->nm; i++) free(e->m[i].id);
    free(e->m);
    kv_free(e->x, e->nx);
    memset(e, 0, sizeof *e);
}

static ent_t * find(int slot) {
    for (int i = 0; i < g_n; i++) if (g_e[i].slot == slot) return &g_e[i];
    return NULL;
}
static ent_t * get(int slot) {                 /* find or create */
    ent_t * e = find(slot);
    if (e) return e;
    if (slot < 0 || slot > TILE_ROT_SCRATCH) return NULL;
    if (g_n >= g_cap) {
        int nc = g_cap ? g_cap * 2 : 8;
        ent_t * p = realloc(g_e, (size_t)nc * sizeof *g_e);
        if (!p) return NULL;
        g_e = p; g_cap = nc;
    }
    e = &g_e[g_n++];
    memset(e, 0, sizeof *e);
    e->slot = slot;
    return e;
}
static void drop(ent_t * e) {                  /* remove an entry from the table */
    int i = (int)(e - g_e);
    ent_free(e);
    memmove(&g_e[i], &g_e[i + 1], (size_t)(g_n - i - 1) * sizeof *g_e);
    g_n--;
}
static void prune(ent_t * e) {                 /* an entry that says nothing is not kept */
    if (e && !e->on && !e->secs && !e->nm && !e->nx) drop(e);
}

static int mem_find(const ent_t * e, const char * id) {
    for (int i = 0; i < e->nm; i++) if (!strcmp(e->m[i].id, id)) return i;
    return -1;
}
/* Insert a member with file index idx (keeps the list sorted by idx; a repeated id or idx is dropped). */
static int mem_add(ent_t * e, int idx, const char * id) {
    if (!id_ok(id) || e->nm >= TILE_ROT_MEMBERS_MAX || mem_find(e, id) >= 0) return 0;
    for (int i = 0; i < e->nm; i++) if (e->m[i].idx == idx) return 0;
    if (e->nm >= e->mcap) {
        int nc = e->mcap ? e->mcap * 2 : 4;
        mem_t * p = realloc(e->m, (size_t)nc * sizeof *e->m);
        if (!p) return 0;
        e->m = p; e->mcap = nc;
    }
    char * d = dup_str(id);
    if (!d) return 0;
    int at = e->nm;
    while (at > 0 && e->m[at - 1].idx > idx) { e->m[at] = e->m[at - 1]; at--; }
    e->m[at].idx = idx; e->m[at].id = d;
    e->nm++;
    return 1;
}

/* One field of one tile, as in a config line: on, secs, m<i>, or something unknown. */
static int all_digits(const char * s) {          /* (no strspn: a new libc import on the Toon 1) */
    for (; *s; s++) if (!isdigit((unsigned char)*s)) return 0;
    return 1;
}
static void field_apply(ent_t * e, const char * f, const char * v) {
    if (!strcmp(f, "on")) e->on = atoi(v) ? 1 : 0;
    else if (!strcmp(f, "secs")) e->secs = clamp_secs(atoi(v));
    else if (f[0] == 'm' && isdigit((unsigned char)f[1]) && all_digits(f + 1) && strlen(f) < 9)
        mem_add(e, atoi(f + 1), v);
    else kv_set(&e->x, &e->nx, &e->xcap, f, v);
}

void tile_rot_reset(void) {
    LOCK(); g_gen++;
    for (int i = 0; i < g_n; i++) ent_free(&g_e[i]);
    g_n = 0;
    kv_free(g_x, g_nx); g_x = NULL; g_nx = g_xcap = 0;
    g_version = 0;
    UNLOCK();
}

int tile_rot_kv(const char * key, const char * v) {
    if (!key || !key[0] || !v) return 0;
    int used = 1;
    LOCK(); g_gen++;
    if (isdigit((unsigned char)key[0])) {
        char * end;
        long slot = strtol(key, &end, 10);
        if (*end == '_' && end[1] && slot >= 0 && slot <= TILE_ROT_SLOT_MAX) {
            ent_t * e = get((int)slot);
            if (e) { field_apply(e, end + 1, v); prune(e); }
        } else used = 0;
    } else if (!strcmp(key, "version")) g_version = atoi(v);
    else kv_set(&g_x, &g_nx, &g_xcap, key, v);
    UNLOCK();
    return used;
}

static int ent_cmp(const void * a, const void * b) { return ((const ent_t *)a)->slot - ((const ent_t *)b)->slot; }

void tile_rot_write(FILE * f) {
    LOCK();
    fprintf(f, "tile_rot_version=%d\n", g_version);
    if (g_n > 1) qsort(g_e, (size_t)g_n, sizeof *g_e, ent_cmp);   /* (qsort(NULL, 0) is undefined: gcc -O2 on x86 crashed on it) */
    for (int i = 0; i < g_n; i++) {
        const ent_t * e = &g_e[i];
        if (e->slot == TILE_ROT_SCRATCH) continue;
        fprintf(f, "tile_rot_%d_on=%d\n", e->slot, e->on);
        if (e->secs) fprintf(f, "tile_rot_%d_secs=%d\n", e->slot, e->secs);
        for (int k = 0; k < e->nm; k++) fprintf(f, "tile_rot_%d_m%d=%s\n", e->slot, k, e->m[k].id);   /* renumbered: no gaps */
        for (int k = 0; k < e->nx; k++) fprintf(f, "tile_rot_%d_%s=%s\n", e->slot, e->x[k].k, e->x[k].v);
    }
    for (int k = 0; k < g_nx; k++) fprintf(f, "tile_rot_%s=%s\n", g_x[k].k, g_x[k].v);
    UNLOCK();
}

int  tile_rot_version(void) { LOCK(); int v = g_version; UNLOCK(); return v; }
void tile_rot_set_version(int v) { LOCK(); g_version = v; UNLOCK(); }

int tile_rot_on(int slot) {
    LOCK(); const ent_t * e = find(slot); int r = e && e->on && e->nm > 0; UNLOCK(); return r;
}
int tile_rot_is_on_flag(int slot) {
    LOCK(); const ent_t * e = find(slot); int r = e && e->on; UNLOCK(); return r;
}
void tile_rot_set_on(int slot, int on) {
    LOCK(); g_gen++;
    ent_t * e = on ? get(slot) : find(slot);
    if (e) { e->on = on ? 1 : 0; prune(e); }
    UNLOCK();
}
int tile_rot_secs(int slot) {
    LOCK(); const ent_t * e = find(slot); int r = (e && e->secs) ? e->secs : TILE_ROT_SECS_DEFAULT; UNLOCK(); return r;
}
void tile_rot_set_secs(int slot, int secs) {
    LOCK(); g_gen++;
    ent_t * e = get(slot);
    if (e) e->secs = clamp_secs(secs);
    UNLOCK();
}
int tile_rot_count(int slot) {
    LOCK(); const ent_t * e = find(slot); int r = e ? e->nm : 0; UNLOCK(); return r;
}
int tile_rot_member(int slot, int n, char * out, size_t sz) {
    int r = 0;
    LOCK();
    const ent_t * e = find(slot);
    if (e && n >= 0 && n < e->nm && sz) { snprintf(out, sz, "%s", e->m[n].id); r = 1; }
    UNLOCK();
    return r;
}
int tile_rot_has(int slot, const char * id) {
    int r = 0;
    LOCK(); const ent_t * e = find(slot); if (e && id) r = mem_find(e, id) >= 0; UNLOCK();
    return r;
}
int tile_rot_set_member(int slot, const char * id, int on) {
    if (!id || !id_ok(id)) return 0;
    int r = 1;
    LOCK();
    g_gen++;
    ent_t * e = on ? get(slot) : find(slot);
    if (e) {
        int at = mem_find(e, id);
        if (on && at < 0) r = mem_add(e, e->nm ? e->m[e->nm - 1].idx + 1 : 0, id);
        else if (!on && at >= 0) {
            free(e->m[at].id);
            memmove(&e->m[at], &e->m[at + 1], (size_t)(e->nm - at - 1) * sizeof *e->m);
            e->nm--;
        }
        prune(e);
    } else if (on) r = 0;
    UNLOCK();
    return r;
}
void tile_rot_clear(int slot) {
    LOCK(); g_gen++; ent_t * e = find(slot); if (e) drop(e); UNLOCK();
}

char * tile_rot_export(int slot) {
    char * out = NULL;
    LOCK();
    const ent_t * e = find(slot);
    if (e) {
        size_t cap = 64;
        for (int i = 0; i < e->nm; i++) cap += strlen(e->m[i].id) + 16;
        for (int i = 0; i < e->nx; i++) cap += strlen(e->x[i].k) + strlen(e->x[i].v) + 4;
        out = malloc(cap);
        if (out) {
            size_t o = (size_t)snprintf(out, cap, "on=%d\n", e->on);
            if (e->secs) o += (size_t)snprintf(out + o, cap - o, "secs=%d\n", e->secs);
            for (int i = 0; i < e->nm; i++) o += (size_t)snprintf(out + o, cap - o, "m%d=%s\n", i, e->m[i].id);
            for (int i = 0; i < e->nx; i++) o += (size_t)snprintf(out + o, cap - o, "%s=%s\n", e->x[i].k, e->x[i].v);
        }
    }
    UNLOCK();
    return out;
}
void tile_rot_import(int slot, const char * blob) {
    LOCK(); g_gen++;
    ent_t * old = find(slot);
    if (old) drop(old);
    if (blob && *blob) {
        ent_t * e = get(slot);
        char * copy = e ? dup_str(blob) : NULL;
        for (char * line = copy, * nx; line && *line; line = nx) {
            nx = strchr(line, '\n');
            if (nx) *nx++ = 0;
            char * eq = strchr(line, '=');
            if (eq) { *eq = 0; field_apply(e, line, eq + 1); }
            if (!nx) break;
        }
        free(copy);
        if (e) prune(e);
    }
    UNLOCK();
}

void tile_rot_members_csv(int slot, char * out, size_t sz) {
    size_t o = 0;
    if (!sz) return;
    out[0] = 0;
    LOCK();
    const ent_t * e = find(slot);
    for (int i = 0; e && i < e->nm; i++) {
        int n = snprintf(out + o, sz - o, "%s%s", o ? "," : "", e->m[i].id);
        if (n < 0 || o + (size_t)n >= sz) { out[o] = 0; break; }     /* does not fit: stop at the last whole id */
        o += (size_t)n;
    }
    UNLOCK();
}
void tile_rot_set_members_csv(int slot, const char * csv) {
    if (!csv) return;
    char * copy = dup_str(csv);
    if (!copy) return;
    LOCK();
    g_gen++;
    ent_t * e = get(slot);
    if (e) {
        for (int i = 0; i < e->nm; i++) free(e->m[i].id);
        e->nm = 0;
        int idx = 0;
        /* Split on ',' by hand: strtok() keeps one hidden state for the whole program (calendar.c
         * and plugs.c use it on their own threads), and strtok_r is not in the Toon 1 ABI baseline. */
        for (char * tok = copy; tok; ) {
            char * comma = strchr(tok, ',');
            if (comma) *comma = 0;
            while (*tok == ' ') tok++;
            size_t l = strlen(tok);
            while (l && tok[l - 1] == ' ') tok[--l] = 0;
            if (*tok && mem_add(e, idx, tok)) idx++;
            tok = comma ? comma + 1 : NULL;
        }
        prune(e);
    }
    UNLOCK();
    free(copy);
}

unsigned tile_rot_generation(void) { LOCK(); unsigned g = g_gen; UNLOCK(); return g; }
