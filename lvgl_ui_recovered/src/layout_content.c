/* layout_content.c: a layout file with what its tiles show. See layout_content.h. UI thread only. */
#include "layout_content.h"
#include "settings.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void lc_clear(lc_t * c) {
    for (int i = 0; i < LAYOUT_MAX_TILES; i++) tc_clear(&c->tile[i]);
    for (int k = 0; k < 4; k++) { tc_clear(&c->own[k]); tc_clear(&c->place[k]); }
}
void lc_copy(lc_t * to, const lc_t * from) {
    for (int i = 0; i < LAYOUT_MAX_TILES; i++) tc_copy(&to->tile[i], &from->tile[i]);
    for (int k = 0; k < 4; k++) { tc_copy(&to->own[k], &from->own[k]); tc_copy(&to->place[k], &from->place[k]); }
}

/* Page 2 without tiles shows its four fixed places. */
static int page2_empty(const layout_t * L) {
    for (int i = 0; i < L->count; i++) if (L->tiles[i].visible && L->tiles[i].page == 1) return 0;
    return 1;
}
/* The slot of an Integratie tile; -1: another tile, a hidden one, or more than the page can have. */
static int slot_of(const layout_t * L, int i) { return L->tiles[i].type == LT_SLOT ? layout_tile_slot(L, i) : -1; }

void lc_from_slots(lc_t * c, const layout_t * L) {
    lc_clear(c);
    for (int i = 0; i < L->count; i++) { int sl = slot_of(L, i); if (sl >= 0) tc_load(&c->tile[i], sl); }
    for (int k = 0; k < 4; k++) { tc_load(&c->own[k], k); tc_load(&c->place[k], TILE_SLOT_P1_0 + k); }
}

int lc_same_slots(const lc_t * c, const layout_t * L) {
    for (int i = 0; i < L->count; i++) { int sl = slot_of(L, i); if (sl >= 0 && !tc_same(&c->tile[i], sl)) return 0; }
    for (int k = 0; k < 4; k++) if (!tc_same(&c->own[k], k)) return 0;
    return 1;
}
int lc_same(const lc_t * a, const lc_t * b, const layout_t * L) {
    for (int i = 0; i < L->count; i++) if (L->tiles[i].type == LT_SLOT && !tc_equal(&a->tile[i], &b->tile[i])) return 0;
    for (int k = 0; k < 4; k++) if (!tc_equal(&a->own[k], &b->own[k])) return 0;
    return 1;
}

void lc_to_slots(const lc_t * c, const layout_t * L) {
    static const tc_t none;
    char used[TILE_SLOT_COUNT] = {0};
    int ask = 0;
    for (int i = 0; i < L->count; i++) {
        int sl = slot_of(L, i);
        if (sl < 0 || sl >= TILE_SLOT_COUNT) continue;
        used[sl] = 1;
        ask |= tc_apply(&c->tile[i], sl);
    }
    for (int k = 0; k < 4; k++) ask |= tc_apply(&c->own[k], k);
    if (page2_empty(L))
        for (int k = 0; k < 4; k++) { used[TILE_SLOT_P1_0 + k] = 1; ask |= tc_apply(&c->place[k], TILE_SLOT_P1_0 + k); }
    for (int p = 0; p < LAYOUT_PAGES; p++)
        for (int k = 0; k < tile_slot_page_n(p); k++)
            if (!used[tile_slot_page_first(p) + k]) tc_apply(&none, tile_slot_page_first(p) + k);
    tc_ask(ask);
}

/* ---- the file ---------------------------------------------------------- */
typedef struct { lc_t * raw; int tile; tc_t * slot; int known; } rd_t;

static void rot_add(tc_t * c, const char * line) {
    size_t a = c->rot ? strlen(c->rot) : 0, b = strlen(line);
    char * n = realloc(c->rot, a + b + 2);
    if (!n) return;
    memcpy(n + a, line, b);
    strcpy(n + a + b, "\n");
    c->rot = n;
}

/* A line of the file that is not a tile; `tile` = the tile line before it, -1 = none or a bad one. */
static void on_line(void * ud, int tile, const char * line) {
    rd_t * r = ud;
    if (!strncmp(line, "content=", 8)) { r->known = atoi(line + 8) > 0; return; }
    if (tile != r->tile) { r->tile = tile; r->slot = NULL; }
    if (!strncmp(line, "slot=", 5)) {
        char * end; long k = strtol(line + 5, &end, 10);
        static tc_t bad;                             /* what follows a wrong number goes nowhere */
        tc_clear(&bad);
        r->slot = end == line + 5 || k < 0 || k > 7 ? &bad : k < 4 ? &r->raw->own[k] : &r->raw->place[k - 4];
        return;
    }
    tc_t * c = r->slot ? r->slot : tile >= 0 && tile < LAYOUT_MAX_TILES ? &r->raw->tile[tile] : NULL;
    if (!c || strncmp(line, "c.", 2)) return;
    line += 2;
    if      (!strncmp(line, "bind=", 5))  snprintf(c->bind, sizeof c->bind, "%s", line + 5);
    else if (!strncmp(line, "ext=", 4))   snprintf(c->ext, sizeof c->ext, "%s", line + 4);
    else if (!strncmp(line, "name=", 5))  snprintf(c->name, sizeof c->name, "%s", line + 5);
    else if (!strncmp(line, "color=", 6)) c->color = atoi(line + 6);
    else if (!strncmp(line, "rot.", 4) && strchr(line, '=')) rot_add(c, line + 4);
}

/* An app that went while this layout was not in use. Built-in content and sensors have a ':' in their id; a rotation
 * skips what is not there by itself. */
static void drop_gone(tc_t * c) {
    if (c->bind[0] && !strchr(c->bind, ':') && !tile_slots_integration_by_id(c->bind)) c->bind[0] = 0;
}

int lc_read(const char * name, layout_t * L, lc_t * c) {
    int from[LAYOUT_MAX_TILES];
    rd_t r = { .raw = calloc(1, sizeof *r.raw), .tile = -1 };
    int ok = layout_read(name, L, from, r.raw ? on_line : NULL, &r);
    if (!ok || !r.known || !r.raw) {
        lc_from_slots(c, L);
    } else {
        lc_clear(c);
        for (int i = 0; i < L->count; i++)
            if (L->tiles[i].type == LT_SLOT && from[i] >= 0) { tc_move(&c->tile[i], &r.raw->tile[from[i]]); drop_gone(&c->tile[i]); }
        for (int k = 0; k < 4; k++) {
            tc_move(&c->own[k], &r.raw->own[k]);     drop_gone(&c->own[k]);
            tc_move(&c->place[k], &r.raw->place[k]); drop_gone(&c->place[k]);
        }
    }
    if (r.raw) { lc_clear(r.raw); free(r.raw); }
    return ok && r.known;
}

static void put(FILE * f, const tc_t * c) {
    if (c->bind[0]) fprintf(f, "c.bind=%s\n", c->bind);
    if (c->ext[0])  fprintf(f, "c.ext=%s\n", c->ext);
    if (c->ext[0] && c->name[0]) fprintf(f, "c.name=%s\n", c->name);
    if (c->color)   fprintf(f, "c.color=%d\n", c->color);
    for (const char * p = c->rot; p && *p; ) {
        size_t n = strcspn(p, "\n");
        if (n) fprintf(f, "c.rot.%.*s\n", (int)n, p);
        p += n + (p[n] == '\n');
    }
}
typedef struct { const layout_t * L; const lc_t * c; } wr_t;
/* After tile i's line; i = -1: before the first tile, i = -2: after the last. */
static void put_after(FILE * f, int i, void * ud) {
    const wr_t * w = ud;
    if (i == -1) fprintf(f, "content=1\n");
    else if (i >= 0) { if (w->L->tiles[i].type == LT_SLOT) put(f, &w->c->tile[i]); }
    else {
        for (int k = 0; k < 4; k++) { fprintf(f, "slot=%d\n", k); put(f, &w->c->own[k]); }
        if (page2_empty(w->L)) for (int k = 0; k < 4; k++) { fprintf(f, "slot=%d\n", 4 + k); put(f, &w->c->place[k]); }
    }
}
int lc_write(const char * name, const layout_t * L, const lc_t * c) {
    wr_t w = { L, c };
    return layout_write(name, L, put_after, &w);
}

void lc_store_active(void) {
    lc_t * c = calloc(1, sizeof *c);
    if (!c) return;
    lc_from_slots(c, &g_layout);
    lc_write(settings.active_layout, &g_layout, c);
    lc_clear(c);
    free(c);
}

int lc_switch(const char * name) {
    if (!strcmp(name, settings.active_layout)) return 0;
    lc_t * c = calloc(1, sizeof *c);
    layout_t * L = malloc(sizeof *L);
    if (c && L) {
        lc_store_active();
        int known = lc_read(name, L, c);
        g_layout = *L;
        if (known) lc_to_slots(c, L);              /* a file from before: the places show what they show now */
        snprintf(settings.active_layout, sizeof settings.active_layout, "%s", name);
        settings_save();
        lc_clear(c);
    }
    free(c);
    free(L);
    return 1;
}
