/*
 * layout.c — persisted, grid-based home-tile layout model (Phase 0).
 *
 * Pure data + persistence + grid→pixel math. screen_home.c renders from
 * g_layout (Phase 1); the "Indeling" editor mutates + saves it (Phase 2).
 */
#define _GNU_SOURCE
#include "data_dir.h"
#include "layout.h"
#include "i18n.h"
#include "tile_slots.h"   /* TILE_SLOT_* ids for layout_tile_slot() */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <unistd.h>

#ifdef TOON1
#  define SCREEN_W 800
#  define SCREEN_H 480
#else
#  define SCREEN_W 1024
#  define SCREEN_H 600
#endif

/* Data dir holding the layout files. Overridable via $TOONUI_DATA_DIR so the
 * headless sim (and tests) can read/write layouts outside /mnt/data. */
static const char * layout_dir(void) {
    const char * d = getenv("TOONUI_DATA_DIR");
    if (d && *d) return d;
    return data_dir_default();
}

#define LAYOUT_PREFIX "toonui_layout"   /* default: toonui_layout.cfg; named: …_<name>.cfg */

/* Copy `name` into `out` keeping only filename-safe chars (alnum/-/_), spaces
 * folded to '_'. Empty/oversized → empty (= the default preset). */
static void sanitize_name(const char * name, char * out, int outsz) {
    int o = 0;
    if (name)
        for (const char * p = name; *p && o < outsz - 1; p++) {
            char c = *p;
            if (c == ' ') c = '_';
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '-' || c == '_')
                out[o++] = c;
        }
    out[o] = 0;
}

/* Build the file path for preset `name` ("" = default). Returns `buf`. */
static const char * layout_path(const char * name, char * buf, int bufsz) {
    char safe[LAYOUT_NAME_MAX];
    sanitize_name(name, safe, sizeof safe);
    if (safe[0])
        snprintf(buf, bufsz, "%s/%s_%s.cfg", layout_dir(), LAYOUT_PREFIX, safe);
    else
        snprintf(buf, bufsz, "%s/%s.cfg", layout_dir(), LAYOUT_PREFIX);
    return buf;
}

layout_t g_layout = {0};

/* Built-in default — mirrors the current hardcoded home arrangement closely
 * enough to be a sane starting point; the editor lets the user refine it.
 * Page 0: clock over the thermostat (left), calendar, waste + vent, the
 * energy / family / water column (right), news ticker + forecast across the
 * bottom. Page 1 (the swipe page): four assignable slots. */
static const layout_tile_t DEFAULTS[] = {
    /* type,           page, col, row, w, h, vis, slot */
    { LT_CLOCK,         0,   0,  0,  4, 2, 1, -1 },
    { LT_THERMOSTAT,    0,   0,  2,  4, 3, 1, -1 },
    { LT_CALENDAR,      0,   4,  0,  3, 5, 1, -1 },
    { LT_WASTE,         0,   7,  0,  2, 3, 1, -1 },
    { LT_VENT,          0,   7,  3,  2, 3, 1, -1 },
    { LT_ENERGY,        0,   9,  0,  3, 2, 1, -1 },
    { LT_FAMILY,        0,   9,  2,  3, 2, 1, -1 },
    { LT_WATER,         0,   9,  4,  3, 2, 1, -1 },
    /* news ticker is row 5; forecast is a 2-row bar across the bottom (rows 6-7). */
    { LT_NEWS_TICKER,   0,   0,  5,  7, 1, 1, -1 },
    { LT_FORECAST,      0,   0,  6, 12, 2, 1, -1 },
    { LT_SLOT,          1,   0,  0,  6, 4, 1,  4 },   /* TILE_SLOT_P1_0 */
    { LT_SLOT,          1,   6,  0,  6, 4, 1,  5 },
    { LT_SLOT,          1,   0,  4,  6, 4, 1,  6 },
    { LT_SLOT,          1,   6,  4,  6, 4, 1,  7 },
};

void layout_migrate_legacy(int calendar_on, int have_pins) {
    layout_reset_default();
    int ci = -1;
    for (int i = 0; i < g_layout.count; i++)
        if (g_layout.tiles[i].type == LT_CALENDAR && g_layout.tiles[i].page == 0) ci = i;
    if (ci < 0) return;
    layout_tile_t * cal = &g_layout.tiles[ci];
    if (!calendar_on && have_pins) {
        cal->type = LT_PINNED;                          /* the whole middle column */
    } else if (!calendar_on) {
        for (int i = ci; i + 1 < g_layout.count; i++) g_layout.tiles[i] = g_layout.tiles[i + 1];
        g_layout.count--;                               /* empty, as the old layout was there */
    } else if (have_pins && g_layout.count < LAYOUT_MAX_TILES) {
        layout_tile_t p = *cal;
        cal->h = 3;
        p.type = LT_PINNED; p.row = cal->row + 3; p.h = 2;
        g_layout.tiles[g_layout.count++] = p;
    }
}

static void set_default(layout_t * L) {
    L->count = (int)(sizeof DEFAULTS / sizeof DEFAULTS[0]);
    if (L->count > LAYOUT_MAX_TILES) L->count = LAYOUT_MAX_TILES;
    memcpy(L->tiles, DEFAULTS, L->count * sizeof(layout_tile_t));
}
void layout_reset_default(void) { set_default(&g_layout); }

/* Files from before the five pages have no "pages=" line. Pages 2 and 3 showed only these kinds then, and each
 * kind stood on one page: other lines in such a file were never on the screen, so they do not come up now. */
static int was_on_page(int type, int page) {
    return page == 0 || ((page == 1 || page == 2) &&
           (type == LT_SLOT || type == LT_RAINFALL || type == LT_ENERGYFLOW || type == LT_CAMERA || (type >= LT_CAMERA2 && type <= LT_CAMERA4)));
}

int layout_read(const char * name, layout_t * L, int * from, void (*other)(void * ud, int tile, const char * line), void * ud) {
    int own_from[LAYOUT_MAX_TILES], last = -1, old = 1;
    if (!from) from = own_from;
    for (int i = 0; i < LAYOUT_MAX_TILES; i++) from[i] = -1;
    char path[256];
    FILE * f = fopen(layout_path(name, path, sizeof path), "r");
    if (!f) { set_default(L); return 0; }
    L->count = 0;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (strncmp(line, "pages=", 6) == 0) { old = 0; continue; }
        if (strncmp(line, "tile=", 5) != 0) { if (other) other(ud, last, line); continue; }
        layout_tile_t t = { .slot = -1 };
        int got = sscanf(line + 5, "%d,%d,%d,%d,%d,%d,%d,%d",
                         &t.type, &t.page, &t.col, &t.row, &t.w, &t.h, &t.visible, &t.slot);
        last = -1;
        if (got >= 7 && t.type > LT_NONE && t.type < LT_COUNT && L->count < LAYOUT_MAX_TILES) {
            last = from[L->count] = L->count;
            L->tiles[L->count++] = t;
        }
    }
    fclose(f);
    if (L->count == 0) { set_default(L); return 0; }   /* empty/garbled: the default */

    /* Drop tiles on a page that does not exist, and a second VISIBLE tile of the same type on
     * the same page (slots excepted): a type is one object on the home screen, which moves to
     * the page on show. */
    {
        int w = 0;
        for (int i = 0; i < L->count; i++) {
            const layout_tile_t * t = &L->tiles[i];
            if (t->page < 0 || t->page >= LAYOUT_PAGES || (old && !was_on_page(t->type, t->page))) {
                fprintf(stderr, "[layout] dropped '%s' on page %d: not on that page\n",
                        layout_type_name(t->type), t->page + 1);
                continue;
            }
            int dup = 0;
            if (t->type != LT_SLOT && t->visible)
                for (int k = 0; k < w && !dup; k++)
                    dup = L->tiles[k].type == t->type && L->tiles[k].visible && (old || L->tiles[k].page == t->page);
            if (dup) {
                fprintf(stderr, "[layout] dropped second '%s' on page %d: once per page\n",
                        layout_type_name(t->type), t->page + 1);
                continue;
            }
            from[w] = from[i];
            L->tiles[w++] = L->tiles[i];
        }
        L->count = w;
    }

    /* Migrate older saved layouts where the forecast tile was 1 row tall: its
     * weather icons can't be SW-zoomed, so a 1-row "Weer" tile overlaps its own
     * time/temp/wind (very visible on Toon 1). Heal to the 2-row minimum, pulling
     * the row up if growing it would run off the bottom of the grid. */
    for (int i = 0; i < L->count; i++) {
        layout_tile_t * t = &L->tiles[i];
        if (t->type == LT_FORECAST && t->h < 2) {
            t->h = 2;
            if (t->row + t->h > LAYOUT_ROWS) t->row = LAYOUT_ROWS - t->h;
            if (t->row < 0) t->row = 0;
        }
        /* Also heal older layouts where thermostat was 6 rows tall and overlapped
         * the ticker at row 5, which breaks all reflow/drag repositioning. */
        if (t->type == LT_THERMOSTAT && t->page == 0 && t->row == 0 && t->h > 5) {
            t->h = 5;
        }
    }

    /* Migrate older layouts without LT_CLOCK: split the oversized thermostat
     * (0,0, 7x5) into a clock tile (0,0, 4x2) and a compact thermostat (0,2, 4x3),
     * and fill the newly freed space (4,0, 3x5) with the calendar tile. */
    int has_clock = 0;
    int thermo_idx = -1;
    for (int i = 0; i < L->count; i++) {
        if (L->tiles[i].type == LT_CLOCK) has_clock = 1;
        if (L->tiles[i].type == LT_THERMOSTAT && L->tiles[i].page == 0) thermo_idx = i;
    }
    if (!has_clock && thermo_idx >= 0 && L->count < LAYOUT_MAX_TILES) {
        layout_tile_t * th = &L->tiles[thermo_idx];
        if (th->col == 0 && th->row == 0 && th->w >= 5 && th->h >= 4) {
            th->row = 2;
            th->w = 4;
            th->h = 3;
            layout_tile_t clk = {
                .type = LT_CLOCK,
                .page = 0,
                .col = 0,
                .row = 0,
                .w = 4,
                .h = 2,
                .visible = 1,
                .slot = -1
            };
            from[L->count] = -1;
            L->tiles[L->count++] = clk;
        }
    }
    return 1;
}

void layout_load_named(const char * name) { layout_read(name, &g_layout, NULL, NULL, NULL); }

/* A file is written beside the old one and then takes its name: a power cut halfway leaves the old one. */
static FILE * file_begin(const char * path, char * tmp, size_t n) {
    snprintf(tmp, n, "%s.new", path);
    return fopen(tmp, "w");
}
static int file_end(FILE * f, const char * tmp, const char * path) {
    int ok = fflush(f) == 0 && !ferror(f) && fsync(fileno(f)) == 0;
    if (fclose(f) != 0) ok = 0;
    if (ok && rename(tmp, path) == 0) return 1;
    remove(tmp);
    fprintf(stderr, "[layout] %s not written\n", path);
    return 0;
}

int layout_write(const char * name, const layout_t * L, void (*after)(FILE * f, int tile, void * ud), void * ud) {
    char path[256], tmp[264];
    FILE * f = file_begin(layout_path(name, path, sizeof path), tmp, sizeof tmp);
    if (!f) return 0;
    fprintf(f, "pages=%d\n", LAYOUT_PAGES);            /* first: see layout_read() */
    if (after) after(f, -1, ud);
    for (int i = 0; i < L->count; i++) {
        const layout_tile_t * t = &L->tiles[i];
        fprintf(f, "tile=%d,%d,%d,%d,%d,%d,%d,%d\n",
                t->type, t->page, t->col, t->row, t->w, t->h, t->visible, t->slot);
        if (after) after(f, i, ud);
    }
    if (after) after(f, -2, ud);
    return file_end(f, tmp, path);
}
void layout_save_named(const char * name) { layout_write(name, &g_layout, NULL, NULL); }

static int by_name(const void * a, const void * b) { return strcasecmp(a, b); }
int layout_list_presets(char out[][LAYOUT_NAME_MAX], int max) {
    DIR * d = opendir(layout_dir());
    if (!d) return 0;
    const char * pre = LAYOUT_PREFIX "_";          /* "toonui_layout_" */
    size_t prelen = strlen(pre);
    int n = 0;
    struct dirent * e;
    while ((e = readdir(d)) && n < max) {
        const char * fn = e->d_name;
        size_t len = strlen(fn);
        if (strncmp(fn, pre, prelen) != 0) continue;          /* must be a NAMED preset */
        if (len < prelen + 4 || strcmp(fn + len - 4, ".cfg") != 0) continue;
        int nlen = (int)(len - prelen - 4);                   /* strip prefix + ".cfg" */
        if (nlen <= 0 || nlen >= LAYOUT_NAME_MAX) continue;
        memcpy(out[n], fn + prelen, nlen);
        out[n][nlen] = 0;
        n++;
    }
    closedir(d);
    qsort(out, (size_t)n, sizeof out[0], by_name);
    return n;
}

void layout_delete_preset(const char * name) {
    char safe[LAYOUT_NAME_MAX];
    sanitize_name(name, safe, sizeof safe);
    if (!safe[0]) return;                  /* never delete the default file this way */
    char path[256];
    remove(layout_path(name, path, sizeof path));
}

void layout_cell_px(int col, int row, int w, int h,
                    int * x, int * y, int * pw, int * ph) {
    /* Round so the right/bottom edges land exactly on the screen border
     * instead of accumulating per-cell rounding gaps. */
    int x0 = col * SCREEN_W / LAYOUT_COLS;
    int y0 = row * SCREEN_H / LAYOUT_ROWS;
    int x1 = (col + w) * SCREEN_W / LAYOUT_COLS;
    int y1 = (row + h) * SCREEN_H / LAYOUT_ROWS;
    if (x)  *x  = x0;
    if (y)  *y  = y0;
    if (pw) *pw = x1 - x0;
    if (ph) *ph = y1 - y0;
}

static int g_page;                     /* the home page on show, or the one a tile is being built on */
void layout_set_page(int page) { g_page = page; }

/* The tile that places `type` on the home screen: the one on the page of layout_set_page() first, then any visible one (a hidden duplicate earlier in the list used to win and
 * hide the tile). */
const layout_tile_t * layout_find(int type) {
    const layout_tile_t * hidden = NULL, * other = NULL;
    for (int i = 0; i < g_layout.count; i++) {
        const layout_tile_t * t = &g_layout.tiles[i];
        if (t->type != type) continue;
        if (t->visible && t->page == g_page) return t;
        if (t->visible && !other) other = t;
        if (!hidden) hidden = t;
    }
    return other ? other : hidden;
}

/* Grid-rect intersection (half-open cells). */
static int rect_hits(int c, int r, int w, int h, const layout_tile_t * t) {
    return c < t->col + t->w && t->col < c + w &&
           r < t->row + t->h && t->row < r + h;
}

/* Strategy 1 — straight push-down: shove colliding tiles down their own column,
 * then gravity-compact up. Tidy + minimal disruption, but can't move tiles
 * sideways, so it FAILS when the moved tile needs space that's only free in
 * another column (e.g. dragging a big block across a packed grid). */
static int reflow_pushdown(layout_t * L, int moved) {
    /* Order the OTHER visible tiles of its page top-to-bottom (then left-to-right):
     * we settle them in that order so higher tiles keep priority and lower ones
     * are the ones that get shoved down. */
    int pg = L->tiles[moved].page;     /* reflow only within the moved tile's page */
    int idx[LAYOUT_MAX_TILES], n = 0;
    for (int i = 0; i < L->count; i++) {
        if (i == moved) continue;
        const layout_tile_t * t = &L->tiles[i];
        if (t->page != pg || !t->visible) continue;
        idx[n++] = i;
    }
    for (int a = 0; a < n; a++)
        for (int b = a + 1; b < n; b++) {
            const layout_tile_t * ta = &L->tiles[idx[a]];
            const layout_tile_t * tb = &L->tiles[idx[b]];
            if (tb->row < ta->row || (tb->row == ta->row && tb->col < ta->col)) {
                int tmp = idx[a]; idx[a] = idx[b]; idx[b] = tmp;
            }
        }

    /* Push phase: place `moved` first (pinned), then drop each remaining tile in
     * its own column, sliding it down past anything already placed. */
    int placed[LAYOUT_MAX_TILES], pn = 0;
    placed[pn++] = moved;
    for (int k = 0; k < n; k++) {
        layout_tile_t * t = &L->tiles[idx[k]];
        int r = t->row;
        for (;;) {
            int hit = 0;
            for (int p = 0; p < pn && !hit; p++)
                hit = rect_hits(t->col, r, t->w, t->h, &L->tiles[placed[p]]);
            if (!hit) break;
            if (++r + t->h > LAYOUT_ROWS) return 0;   /* ran off the grid */
        }
        t->row = r;
        placed[pn++] = idx[k];
    }

    /* Gravity phase: pull each tile up as far as it can go (moved stays pinned —
     * it isn't in idx). Top-down order means the tile above is already settled. */
    for (int k = 0; k < n; k++) {
        layout_tile_t * t = &L->tiles[idx[k]];
        while (t->row > 0) {
            int rr = t->row - 1, hit = 0;
            for (int j = 0; j < L->count && !hit; j++) {
                if (j == idx[k]) continue;
                const layout_tile_t * o = &L->tiles[j];
                if (o->page != pg || !o->visible) continue;
                hit = rect_hits(t->col, rr, t->w, t->h, o);
            }
            if (hit) break;
            t->row = rr;
        }
    }
    return 1;
}

/* Strategy 2 — fill-any-hole re-pack: pin `moved`, keep every other tile that
 * doesn't clash with it where it is, and drop the displaced ones into the first
 * free cell anywhere (reading order). This relocates tiles sideways into the
 * space the moved tile vacated, so dragging a big block across a packed grid
 * rearranges instead of being rejected. Used only when push-down can't cope. */
static int reflow_firstfit(layout_t * L, int moved) {
    char occ[LAYOUT_ROWS][LAYOUT_COLS];
    memset(occ, 0, sizeof occ);
    layout_tile_t * m = &L->tiles[moved];
    int pg = m->page;                  /* re-pack only within the moved tile's page */
    if (m->col < 0 || m->row < 0 ||
        m->col + m->w > LAYOUT_COLS || m->row + m->h > LAYOUT_ROWS) return 0;
    for (int r = m->row; r < m->row + m->h; r++)
        for (int c = m->col; c < m->col + m->w; c++) occ[r][c] = 1;

    /* keep non-clashing tiles in place; collect the rest as displaced */
    int disp[LAYOUT_MAX_TILES], dn = 0;
    for (int i = 0; i < L->count; i++) {
        if (i == moved) continue;
        layout_tile_t * t = &L->tiles[i];
        if (t->page != pg || !t->visible) continue;
        int hit = 0;
        for (int r = t->row; r < t->row + t->h && !hit; r++)
            for (int c = t->col; c < t->col + t->w; c++) if (occ[r][c]) { hit = 1; break; }
        if (hit) disp[dn++] = i;
        else for (int r = t->row; r < t->row + t->h; r++)
                 for (int c = t->col; c < t->col + t->w; c++) occ[r][c] = 1;
    }
    /* settle displaced in reading order for a stable result */
    for (int a = 0; a < dn; a++)
        for (int b = a + 1; b < dn; b++) {
            const layout_tile_t * ta = &L->tiles[disp[a]];
            const layout_tile_t * tb = &L->tiles[disp[b]];
            if (tb->row < ta->row || (tb->row == ta->row && tb->col < ta->col)) {
                int tmp = disp[a]; disp[a] = disp[b]; disp[b] = tmp;
            }
        }
    for (int k = 0; k < dn; k++) {
        layout_tile_t * t = &L->tiles[disp[k]];
        int placed = 0;
        for (int r = 0; r <= LAYOUT_ROWS - t->h && !placed; r++)
            for (int c = 0; c <= LAYOUT_COLS - t->w && !placed; c++) {
                int free = 1;
                for (int rr = r; rr < r + t->h && free; rr++)
                    for (int cc = c; cc < c + t->w; cc++) if (occ[rr][cc]) { free = 0; break; }
                if (free) {
                    t->col = c; t->row = r;
                    for (int rr = r; rr < r + t->h; rr++)
                        for (int cc = c; cc < c + t->w; cc++) occ[rr][cc] = 1;
                    placed = 1;
                }
            }
        if (!placed) return 0;          /* genuinely no room left */
    }
    return 1;
}

int layout_reflow_push(layout_t * L, int moved) {
    /* Prefer the tidy push-down; fall back to fill-any-hole when it can't fit
     * (big block / packed grid). Each works on a copy so a failed attempt never
     * leaves L half-rearranged. */
    layout_t a = *L;
    if (reflow_pushdown(&a, moved)) { *L = a; return 1; }
    layout_t b = *L;
    if (reflow_firstfit(&b, moved)) { *L = b; return 1; }
    return 0;
}

void layout_type_min(int type, int * min_w, int * min_h) {
    /* {min_w, min_h} in grid cells. Height is the meaningful constraint: data
     * tiles that stack several rows of info need >=3 rows, so they can't be
     * dropped into a 2-row "Half"/"Breed" tile; ticker is a single-line strip;
     * the forecast needs 2 rows (see its case). Tweak freely — purely a UI
     * guard, not persisted (layout_load_named heals a saved 1-row forecast). */
    int w = 2, h = 2;
    switch (type) {
        case LT_CLOCK:        w = 3; h = 2; break;
        case LT_THERMOSTAT:   w = 3; h = 2; break;
        case LT_FORECAST:     w = 4; h = 2; break;  /* needs 2 rows: the weather
                                                       icons can't be zoomed by the
                                                       SW renderer, so a 1-row tile
                                                       overlaps icon+time+temp+wind
                                                       (esp. on Toon 1's 480-px panel). */
        case LT_NEWS_TICKER:  w = 4; h = 1; break;
        case LT_NEWS_SUMMARY: w = 3; h = 2; break;
        case LT_CALENDAR:     w = 2; h = 2; break;
        case LT_ENERGY:       w = 2; h = 2; break;
        case LT_WATER:        w = 2; h = 2; break;
        case LT_VENT:         w = 2; h = 2; break;
        case LT_FAMILY:       w = 2; h = 1; break;
        case LT_WASTE:        w = 2; h = 1; break;
        case LT_LIGHTS:       w = 2; h = 2; break;
        case LT_SLOT:         w = 2; h = 2; break;
        case LT_SONOS:        w = 2; h = 2; break;
        case LT_RAINFALL:     w = 3; h = 2; break;
        case LT_SMARTPLUG:    w = 2; h = 2; break;
        case LT_CLIMATE:      w = 2; h = 2; break;
        case LT_CLOCKSTUDIO:  w = 2; h = 2; break;
        case LT_HOMEY_FLOWS:  w = 2; h = 1; break;
        case LT_THERMO_DIAL:  w = 2; h = 2; break;
        case LT_WIFIQR:       w = 2; h = 2; break;
        case LT_WEATHER_NOW:  w = 2; h = 2; break;
        case LT_RADAR:        w = 2; h = 2; break;
        case LT_CAMERA: case LT_CAMERA2: case LT_CAMERA3: case LT_CAMERA4: w = 2; h = 1; break;
        case LT_PINNED:       w = 3; h = 2; break;
        case LT_ENERGYFLOW:   w = 3; h = 3; break;   /* room for "1,2 kW" in the circles */
        default:              w = 0; h = 0; break;
    }
    if (min_w) *min_w = w;
    if (min_h) *min_h = h;
}

const char * layout_type_name(int type) {
    switch (type) {
        case LT_CLOCK:       return tr("Klok / Datum", "Clock / Date");
        case LT_THERMOSTAT:  return tr("Thermostaat", "Thermostat");
        case LT_FORECAST:    return tr("Weer", "Weather");
        case LT_NEWS_TICKER: return tr("Nieuws (ticker)", "News (ticker)");
        case LT_NEWS_SUMMARY:return tr("Nieuws (overzicht)", "News (summary)");
        case LT_CALENDAR:    return tr("Agenda", "Calendar");
        case LT_ENERGY:      return tr("Energie", "Energy");
        case LT_WATER:       return "Water";
        case LT_VENT:        return tr("Ventilatie", "Ventilation");
        case LT_FAMILY:      return tr("Familie", "Family");
        case LT_WASTE:       return tr("Afval", "Waste");
        case LT_LIGHTS:      return tr("Lampen en scenes", "Lights and scenes");   /* lamps, plugs, flows and scenes (was "Verlichting", then "Apparaten") */
        case LT_SLOT:        return tr("Integratie", "Integration");
        case LT_SONOS:       return "Sonos";
        case LT_RAINFALL:    return tr("Neerslag", "Precipitation");
        case LT_SMARTPLUG:   return tr("Slimme stekker", "Smart plug");
        case LT_CLIMATE:     return tr("Binnenklimaat", "Indoor climate");
        case LT_CLOCKSTUDIO: return tr("Klok Studio", "Clock Studio");
        case LT_HOMEY_FLOWS: return "Homey flows";
        case LT_THERMO_DIAL: return tr("Thermostaat (rond)", "Thermostat (round)");
        case LT_WIFIQR:      return "WiFi QR";
        case LT_WEATHER_NOW: return tr("Weer nu", "Weather now");
        case LT_RADAR:       return "Radar";
        case LT_CAMERA:      return "Camera";
        case LT_CAMERA2:     return "Camera 2";
        case LT_CAMERA3:     return "Camera 3";
        case LT_CAMERA4:     return "Camera 4";
        case LT_PINNED:      return tr("HA-favorieten", "HA favourites");   /* was "Vastgepind" */
        case LT_ENERGYFLOW:  return tr("Energiestroom", "Energy flow");
        default:             return "?";
    }
}

/* ===== DIM-screen block layout =============================================
 * Fixed block set (indexed by dim_block_id_t), each a cell on the same grid as
 * the home tiles. No reflow/insert/delete — just position/size/visibility per
 * known block. Defaults reproduce the built-in dim arrangement. */

dim_block_t g_dim_blocks[DB_COUNT];

/* col,row,w,h,visible — indexed by dim_block_id_t (designated initializers,
 * so the order of the lines below is free):
 * THERMO (centre, under the clock), WEATHER (top-right), FORECAST (bottom strip),
 * WASTE (top-left), FAMILY (right, under weather), VENT (left of centre),
 * CLOCK (centre-top), DATE (under clock). */
static const dim_block_t DIM_DEFAULTS[DB_COUNT] = {
    /* col,row,w,h,vis. Same arrangement as the former fixed dim screen: weather
     * top-right, clock and date centred in the middle, the indoor temperature
     * under them with the vent block to its left, the five-day forecast across
     * the bottom and the usage bars (gas left, power right) just above it.
     * Non-overlapping so the editor + render agree. */
    [DB_WASTE]    = { 0, 0, 3, 3, 1 },
    [DB_WEATHER]  = { 8, 0, 4, 3, 1 },
    [DB_VENT]     = { 2, 3, 2, 2, 1 },
    [DB_THERMO]   = { 4, 4, 4, 2, 1 },   /* w4 centred on col6 = screen centre, so the
                                            indoor temp lines up under the clock */
    [DB_FAMILY]   = { 8, 3, 4, 1, 1 },
    [DB_FORECAST] = { 0, 6, 12, 2, 1 },
    [DB_ENERGY]   = { 9, 5, 3, 1, 1 },
    [DB_GAS]      = { 0, 5, 3, 1, 1 },
    [DB_CLOCK]    = { 4, 1, 4, 2, 1 },   /* large time clock */
    [DB_DATE]     = { 4, 3, 4, 1, 1 },   /* date line below clock */
    [DB_AGENDA]   = { 0, 4, 3, 2, 0 },   /* agenda upcoming events (default hidden) */
    [DB_RAINFALL] = { 0, 6, 4, 2, 0 },   /* buienradar 3h rain graph (default hidden) */
    [DB_SOLAR]    = { 9, 5, 3, 1, 0 },   /* solar production (default hidden) */
    [DB_EDAY]     = { 9, 4, 3, 1, 1 },   /* electricity day total */
    [DB_CLOCKSTUDIO] = { 0, 0, 3, 3, 0 },  /* Klok Studio (default hidden) */
    [DB_CLIMATE]  = { 0, 4, 3, 2, 0 },   /* Binnenklimaat (default hidden) */
    [DB_BOILER]   = { 0, 4, 3, 2, 0 },   /* Ketel: flow/return/pressure (default hidden) */
    [DB_INTEG]    = { 0, 4, 3, 2, 0 },   /* Integratie: an app's value (default hidden) */
    [DB_DIAL]     = { 0, 3, 3, 3, 0 },   /* Thermostaat (rond): square, read-only (default hidden) */
    [DB_RADAR]    = { 0, 3, 3, 3, 0 },   /* Radar: Buienradar map (default hidden) */
    [DB_INTEG2]   = { 0, 4, 3, 2, 0 },   /* Integratie 2..4 (default hidden) */
    [DB_INTEG3]   = { 0, 4, 3, 2, 0 },
    [DB_INTEG4]   = { 0, 4, 3, 2, 0 },
    [DB_SDAY]     = { 9, 5, 3, 1, 0 },   /* solar day total (default hidden) */
    [DB_WATER]    = { 0, 5, 3, 1, 0 },   /* water day total (default hidden) */
    [DB_PRICES]   = { 0, 4, 4, 2, 0 },   /* Stroomprijs (default hidden) */
};

void dim_layout_reset_default(void) {
    memcpy(g_dim_blocks, DIM_DEFAULTS, sizeof g_dim_blocks);
}

static const char * dim_layout_file(char * buf, int bufsz) {
    snprintf(buf, bufsz, "%s/toonui_dim_layout.cfg", layout_dir());
    return buf;
}


void dim_layout_load(void) {
    dim_layout_reset_default();                 /* seed; lines below override by id */
    char path[256];
    FILE * f = fopen(dim_layout_file(path, sizeof path), "r");
    if (!f) return;                             /* no file: the default layout, every block as it has it */
    int seen[DB_COUNT] = {0};
    char line[128];
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "dim=", 4) != 0) continue;
        int id, c, r, w, h, v;
        if (sscanf(line + 4, "%d,%d,%d,%d,%d,%d", &id, &c, &r, &w, &h, &v) == 6
                && id >= 0 && id < DB_COUNT) {
            /* Clamp to the grid so a hand-edited/garbled file can't place a block
             * off-screen. */
            if (w < 1) w = 1;
            if (w > LAYOUT_COLS) w = LAYOUT_COLS;
            if (h < 1) h = 1;
            if (h > LAYOUT_ROWS) h = LAYOUT_ROWS;
            if (c < 0) c = 0;
            if (c + w > LAYOUT_COLS) c = LAYOUT_COLS - w;
            if (r < 0) r = 0;
            if (r + h > LAYOUT_ROWS) r = LAYOUT_ROWS - h;
            g_dim_blocks[id] = (dim_block_t){ c, r, w, h, v ? 1 : 0 };
            seen[id] = 1;
        }
    }
    fclose(f);
    /* A block without a line was added after this file was saved (e.g. "Stroom dag" for a
     * layout from before 2026-11-16): the user never placed it, so it stays hidden instead
     * of appearing on top of their own blocks. */
    for (int id = 0; id < DB_COUNT; id++) if (!seen[id]) g_dim_blocks[id].visible = 0;
}

void dim_layout_save(void) {
    char path[256], tmp[264];
    FILE * f = file_begin(dim_layout_file(path, sizeof path), tmp, sizeof tmp);
    if (!f) return;
    for (int id = 0; id < DB_COUNT; id++) {
        const dim_block_t * b = &g_dim_blocks[id];
        fprintf(f, "dim=%d,%d,%d,%d,%d,%d\n", id, b->col, b->row, b->w, b->h, b->visible);
    }
    file_end(f, tmp, path);
}

const char * dim_block_name(int id) {
    switch (id) {
        case DB_THERMO:   return tr("Thermostaat", "Thermostat");
        case DB_WEATHER:  return tr("Weer nu", "Weather now");
        case DB_FORECAST: return tr("Weer strip", "Weather strip");
        case DB_WASTE:    return tr("Afval", "Waste");
        case DB_FAMILY:   return tr("Familie", "Family");
        case DB_VENT:     return tr("Ventilatie", "Ventilation");
        case DB_ENERGY:   return tr("Stroom", "Power");
        case DB_GAS:      return "Gas";
        case DB_CLOCK:    return tr("Klok", "Clock");
        case DB_DATE:     return tr("Datum", "Date");
        case DB_AGENDA:   return tr("Agenda", "Calendar");
        case DB_RAINFALL: return tr("Neerslag", "Precipitation");
        case DB_SOLAR:    return tr("Zon", "Solar");
        case DB_EDAY:     return tr("Stroom dag", "Power today");
        case DB_CLOCKSTUDIO: return tr("Klok Studio", "Clock Studio");
        case DB_CLIMATE:  return tr("Binnenklimaat", "Indoor climate");
        case DB_BOILER:   return tr("Ketel", "Boiler");
        case DB_INTEG:    return tr("Integratie", "Integration");
        case DB_INTEG2:   return tr("Integratie 2", "Integration 2");
        case DB_INTEG3:   return tr("Integratie 3", "Integration 3");
        case DB_INTEG4:   return tr("Integratie 4", "Integration 4");
        case DB_DIAL:     return tr("Thermostaat (rond)", "Thermostat (round)");
        case DB_RADAR:    return "Radar";
        case DB_SDAY:     return tr("Zon vandaag", "Solar today");
        case DB_WATER:    return tr("Water vandaag", "Water today");
        case DB_PRICES:   return tr("Stroomprijs", "Power price");
    }
    return "?";
}

int layout_tile_slot(const layout_t * L, int i) {
    if (!L || i < 0 || i >= L->count) return -1;
    const layout_tile_t * t = &L->tiles[i];
    if (!t->visible) return -1;
    switch (t->type) {
        case LT_ENERGY: return TILE_SLOT_ENERGY;
        case LT_FAMILY: return TILE_SLOT_FAMILY;
        case LT_VENT:   return TILE_SLOT_VENT;
        case LT_WATER:  return TILE_SLOT_WATER;
        default: break;
    }
    if (t->type != LT_SLOT) return -1;
    int k = 0;
    for (int j = 0; j < i; j++) {
        const layout_tile_t * u = &L->tiles[j];
        if (!u->visible || u->page != t->page) continue;
        if (t->page == 1 || u->type == LT_SLOT) k++;
    }
    return k < tile_slot_page_n(t->page) ? tile_slot_page_first(t->page) + k : -1;
}
