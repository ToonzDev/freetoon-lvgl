/* ui_tile_add.c - see ui_tile_add.h. */
#include "ui_tile_add.h"
#include "ui_page.h"
#include "ui_form.h"
#include "ui_style.h"
#include "tile_preview.h"
#include "tile_slots.h"
#include "tile_app.h"
#include "layout.h"
#include "display.h"
#include "theme.h"
#include "i18n.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_SPOTS 6
#define MAX_ITEMS 64
#define MAX_SIZES 13
#define TABS      5

typedef struct { int col, row, w, h; } spot_t;
typedef struct {
    int type;                    /* layout type; -1 = a Marketplace app */
    int hidden;                  /* hidden on this page now */
    char name[40];
    char app[INTEG_ID_MAX + 4];  /* the app's id, for type -1 and for the Integratie tile bound to nothing: "" */
    int grey;                    /* 0 fits the chosen place, 1 does not fit it, 2 is on the page already: shown, not to be picked */
    int nsz, w[MAX_SIZES], h[MAX_SIZES], ok[MAX_SIZES];   /* the sizes (smallest first) and whether each fits the chosen place */
    lv_obj_t * obj;              /* the tappable item */
} item_t;

static ui_tile_add_cfg_t C;
static int        g_open;
static ui_page_t  pg;
static lv_obj_t * v1, * v2;                 /* step 1 and step 2 */
static ui_tabs_t  tabs;
static int        tab_built[TABS];
static spot_t     spots[MAX_SPOTS];
static int        nspots, cur_spot;
static lv_obj_t * map1, * lbl_spot, * lbl_note;
static lv_obj_t * btn_fill, * btn_ex;     /* Vul lege plekken, Voorbeeldpagina's... (step 1) */
static lv_obj_t * btn_close1, * btn_back, * btn_add;   /* Terug (step 1), Andere tegel kiezen and Toevoegen (step 2) */
static item_t     it[MAX_ITEMS];
static int        nit;
static int        g_tab;
/* step 2 */
static lv_obj_t * map2, * lbl_size;
static lv_obj_t * size_item[MAX_SIZES];
static item_t     chosen;
static int        sel_size;
static int        g_step = 1;

/* ---- the free places --------------------------------------------------------------------------------------- */
static void compute_spots(void) {
    int tk[LAYOUT_ROWS][LAYOUT_COLS];
    memset(tk, 0, sizeof tk);
    for (int i = 0; i < C.n_tiles; i++) {
        const layout_tile_t * t = &C.tiles[i];
        if (t->page != C.page || !t->visible) continue;
        for (int r = t->row; r < t->row + t->h && r < LAYOUT_ROWS; r++)
            for (int c = t->col; c < t->col + t->w && c < LAYOUT_COLS; c++)
                if (r >= 0 && c >= 0) tk[r][c] = 1;
    }
    nspots = 0;
    while (nspots < MAX_SPOTS) {
        spot_t best = { 0, 0, 0, 0 };
        int barea = 0;
        for (int r = 0; r < LAYOUT_ROWS; r++)
            for (int c = 0; c < LAYOUT_COLS; c++) {
                if (tk[r][c]) continue;
                int maxw = LAYOUT_COLS - c;
                for (int h = 1; r + h <= LAYOUT_ROWS; h++) {
                    int run = 0;
                    while (run < maxw && !tk[r + h - 1][c + run]) run++;
                    if (run == 0) break;
                    maxw = run;
                    int area = maxw * h;
                    int sq = maxw < h ? maxw : h, bsq = best.w < best.h ? best.w : best.h;
                    if (area > barea || (area == barea && sq > bsq)) { barea = area; best = (spot_t){ c, r, maxw, h }; }
                }
            }
        if (!barea) break;
        spots[nspots++] = best;
        for (int r = best.row; r < best.row + best.h; r++)
            for (int c = best.col; c < best.col + best.w; c++) tk[r][c] = 1;
    }
    cur_spot = 0;
}

/* ---- what is offered --------------------------------------------------------------------------------------- */
static int tab_of(int type) {
    switch (type) {
    case LT_CLOCK: case LT_CLOCKSTUDIO: case LT_FORECAST: case LT_WEATHER_NOW: case LT_RAINFALL: case LT_RADAR:
        return 0;
    case LT_THERMOSTAT: case LT_THERMO_DIAL: case LT_VENT: case LT_LIGHTS: case LT_SMARTPLUG: case LT_HOMEY_FLOWS:
    case LT_CAMERA: case LT_CAMERA2: case LT_CAMERA3: case LT_CAMERA4: case LT_CLIMATE:
        return 1;
    case LT_NEWS_TICKER: case LT_NEWS_SUMMARY: case LT_CALENDAR: case LT_WASTE: case LT_FAMILY: case LT_SONOS:
    case LT_WIFIQR: case LT_PINNED:
        return 2;
    case LT_ENERGY: case LT_WATER: case LT_ENERGYFLOW:
        return 3;
    default:
        return 4;   /* LT_SLOT and the apps */
    }
}

/* The sizes of a tile, smallest first: its own minimum, then steps up the ladder of widths 1 2 3 4 6 8 12 and heights 1 2 3 4 6 8 (the
 * first three or four of each, the last of them well beyond the minimum), so a wide, a tall and a big shape are all there. Every
 * size is listed; ok[] says whether it fits the chosen place (the others are shown grey). */
static void sizes_for(item_t * x) {
    static const int LW[] = { 1, 2, 3, 4, 6, 8, 12 }, LH[] = { 1, 2, 3, 4, 6, 8 };
    int mw = 2, mh = 2;
    layout_type_min(x->type < 0 ? LT_SLOT : x->type, &mw, &mh);
    if (mw < 1) mw = 1;
    if (mh < 1) mh = 1;
    x->nsz = 0;
    if (C.replace || !nspots) {                            /* the size is the tile's own, or the others make room */
        x->w[0] = C.replace ? C.cur_w : mw; x->h[0] = C.replace ? C.cur_h : mh;
        x->ok[0] = !C.replace || (C.cur_w >= mw && C.cur_h >= mh);
        x->nsz = 1;
        return;
    }
    int cw[8], ncw = 0, ch[8], nch = 0, wl[4], nw = 0, hl[3], nh = 0;
    for (unsigned k = 0; k < sizeof LW / sizeof LW[0]; k++) if (LW[k] >= mw) cw[ncw++] = LW[k];
    for (unsigned k = 0; k < sizeof LH / sizeof LH[0]; k++) if (LH[k] >= mh) ch[nch++] = LH[k];
    static const int IW[4] = { 0, 1, 2, 4 }, IH[3] = { 0, 1, 3 };
    if (ncw <= 4) for (int k = 0; k < ncw; k++) wl[nw++] = cw[k];
    else for (int k = 0; k < 4; k++) wl[nw++] = cw[IW[k]];
    if (nch <= 3) for (int k = 0; k < nch; k++) hl[nh++] = ch[k];
    else for (int k = 0; k < 3; k++) hl[nh++] = ch[IH[k]];
    for (int j = 0; j < nh; j++)
        for (int i = 0; i < nw && x->nsz < MAX_SIZES; i++) { x->w[x->nsz] = wl[i]; x->h[x->nsz] = hl[j]; x->nsz++; }
    if (x->app[0] && x->nsz < MAX_SIZES && tile_app_has(x->app)) { x->w[x->nsz] = LAYOUT_COLS; x->h[x->nsz] = LAYOUT_ROWS; x->nsz++; }   /* it can fill a page */
    for (int i = 1; i < x->nsz; i++) {                     /* smallest area first (an insertion sort: at most 12) */
        int w = x->w[i], h = x->h[i], k = i - 1;
        while (k >= 0 && x->w[k] * x->h[k] > w * h) { x->w[k + 1] = x->w[k]; x->h[k + 1] = x->h[k]; k--; }
        x->w[k + 1] = w; x->h[k + 1] = h;
    }
    for (int i = 0; i < x->nsz; i++) x->ok[i] = x->w[i] <= spots[cur_spot].w && x->h[i] <= spots[cur_spot].h;
}

static int by_name(const void * a, const void * b) {
    const item_t * x = a, * y = b;
    if ((x->grey != 0) != (y->grey != 0)) return (x->grey != 0) - (y->grey != 0);   /* what can be picked first */
    return strcasecmp(x->name, y->name);
}

static void collect(int tab) {
    nit = 0;
    for (int p = 0; p < C.n_palette && nit < MAX_ITEMS; p++) {
        int type = C.palette[p];
        if (tab_of(type) != tab) continue;
        int o = C.offer ? C.offer(type, C.ud) : 1;
        if (!o) continue;
        if (type == LT_SLOT && !C.slot_ok) continue;
        item_t * x = &it[nit++];
        memset(x, 0, sizeof *x);
        x->type = type; x->hidden = (o == 2);
        snprintf(x->name, sizeof x->name, "%s", layout_type_name(type));
        sizes_for(x);
        x->grey = o == 3 ? 2 : !x->ok[0];
    }
    /* Apps: the Integratie tile first, then every installed Marketplace app by name, as a tile bound to it */
    int apps_from = nit;
    if (tab == 4 && C.slot_ok) {
        int order[MAX_INSTALLED_INTEGRATIONS];
        int ni = tile_slots_integration_sorted(order, MAX_INSTALLED_INTEGRATIONS);
        for (int k = 0; k < ni && nit < MAX_ITEMS; k++) {
            const integration_meta_t * m = tile_slots_integration_at(order[k]);
            if (!m || !m->id[0]) continue;
            item_t * x = &it[nit++];
            memset(x, 0, sizeof *x);
            x->type = -1;
            snprintf(x->name, sizeof x->name, "%s", tile_slots_integration_name(m));
            snprintf(x->app, sizeof x->app, "%s", m->id);
            sizes_for(x);
            x->grey = !x->ok[0];
        }
    }
    qsort(it, (size_t)apps_from, sizeof it[0], by_name);
    if (nit > apps_from) qsort(it + apps_from, (size_t)(nit - apps_from), sizeof it[0], by_name);
}

/* ---- closing ----------------------------------------------------------------------------------------------- */
static void on_root_deleted(lv_event_t * e) {
    (void)e;
    tile_thumb_cancel_all();
    tile_thumb_cache_clear();
    g_open = 0;
    pg.root = NULL;
    v1 = v2 = map1 = map2 = lbl_spot = lbl_note = lbl_size = btn_close1 = btn_back = btn_add = btn_fill = btn_ex = NULL;
    memset(size_item, 0, sizeof size_item);
    nit = 0;
}

void ui_tile_add_close(void) {
    if (g_open && pg.root) lv_obj_del(pg.root);
}
int ui_tile_add_is_open(void) { return g_open; }

static void finish(const item_t * x, int w, int h) {
    int col = -1, row = -1;
    if (!C.replace && nspots) { col = spots[cur_spot].col; row = spots[cur_spot].row; }
    int type = x->type < 0 ? LT_SLOT : x->type;
    char app[INTEG_ID_MAX + 4];
    snprintf(app, sizeof app, "%s", x->app);
    void (*cb)(int, int, int, int, int, const char *, void *) = C.pick;
    void * ud = C.ud;
    ui_tile_add_close();
    if (cb) cb(type, w, h, col, row, app[0] ? app : NULL, ud);
}

/* ---- the map ----------------------------------------------------------------------------------------------- */
static lv_obj_t * box(lv_obj_t * parent, int x, int y, int w, int h, uint32_t fill, int opa, uint32_t line, int lw, int r) {
    lv_obj_t * o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(o, lv_color_hex(fill), 0);
    lv_obj_set_style_bg_opa(o, (lv_opa_t)opa, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(line), 0);
    lv_obj_set_style_border_width(o, lw, 0);
    lv_obj_set_style_radius(o, r, 0);
    return o;
}

static lv_obj_t * label(lv_obj_t * parent, const char * text, int px, uint32_t col, int x, int y, int w) {
    lv_obj_t * l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, SF(px), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    if (w) { lv_obj_set_width(l, w); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); }
    lv_label_set_text(l, text);
    lv_obj_set_pos(l, x, y);
    return l;
}

static void on_spot(lv_event_t * e);
static void tab_fill(int tab);

/* The page as a small map: the tiles that stand there, the free places (outlined, the chosen one lit) and, in step 2,
 * the new tile at the top left of the chosen place. */
static void map_fill(lv_obj_t * m, int clickable, int pw, int ph) {
    lv_obj_clean(m);
    lv_obj_update_layout(m);
    int W = (int)lv_obj_get_width(m), H = (int)lv_obj_get_height(m);
    const int cw = W / LAYOUT_COLS, ch = H / LAYOUT_ROWS;
    for (int i = 0; i < C.n_tiles; i++) {
        const layout_tile_t * t = &C.tiles[i];
        if (t->page != C.page || !t->visible) continue;
        box(m, t->col * cw + 1, t->row * ch + 1, t->w * cw - 2, t->h * ch - 2, THEME_ROW_BG_ALT, LV_OPA_COVER, THEME_BORDER, 1, 3);
    }
    for (int i = 0; i < nspots; i++) {
        const spot_t * s = &spots[i];
        int on = (i == cur_spot);
        lv_obj_t * b = box(m, s->col * cw + 1, s->row * ch + 1, s->w * cw - 2, s->h * ch - 2,
                           theme_mix(THEME_CARD_BG, THEME_ACCENT_BLUE, 90), on ? LV_OPA_COVER : LV_OPA_TRANSP, THEME_ACCENT_BLUE, on ? 2 : 1, 3);
        if (clickable) {
            lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_ext_click_area(b, 4);
            lv_obj_add_event_cb(b, on_spot, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        }
        if (s->w * cw >= 30) {
            char t[16];
            snprintf(t, sizeof t, "%dx%d", s->w, s->h);
            lv_obj_t * l = label(b, t, 12, on ? THEME_TEXT_HI : THEME_TEXT_DIM, 0, 0, 0);
            lv_obj_center(l);
            lv_obj_clear_flag(l, LV_OBJ_FLAG_CLICKABLE);
        }
    }
    if (pw > 0 && nspots) {
        const spot_t * s = &spots[cur_spot];
        box(m, s->col * cw + 1, s->row * ch + 1, pw * cw - 2, ph * ch - 2, THEME_BTN_ACCENT, LV_OPA_COVER, THEME_ACCENT_BLUE, 2, 3);
    }
}

static void spot_text(void) {
    if (!lbl_spot) return;
    char b[64];
    if (nspots) snprintf(b, sizeof b, tr("Plek: %d breed, %d hoog", "Place: %d wide, %d high"), spots[cur_spot].w, spots[cur_spot].h);
    else        snprintf(b, sizeof b, "%s", tr("Geen vrije plek", "No free place"));
    lv_label_set_text(lbl_spot, b);
    if (lbl_note)
        lv_label_set_text(lbl_note, nspots > 1 ? tr("Kies een plek om te zien welke tegels erin passen.", "Pick a place to see which tiles fit.")
                                    : nspots == 1 ? tr("Alle tegels die hier passen staan in de lijst.", "Every tile that fits here is in the list.")
                                    : tr("De andere tegels schuiven op om ruimte te maken.", "The other tiles move to make room."));
}

static void on_spot(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= nspots || i == cur_spot) return;
    cur_spot = i;
    tile_thumb_cancel_all();
    map_fill(map1, 1, 0, 0);
    spot_text();
    memset(tab_built, 0, sizeof tab_built);
    tab_fill(tabs.sel);
}

/* ---- step 1: the tiles of one tab ----------------------------------------------------------------------------- */
static void open_step2(const item_t * x);

static void on_item(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= nit) return;
    item_t x = it[i];
    int nfit = 0;
    for (int k = 0; k < x.nsz; k++) nfit += x.ok[k];
    if (x.grey) return;
    if (nfit <= 1) { for (int k = 0; k < x.nsz; k++) if (x.ok[k]) { finish(&x, x.w[k], x.h[k]); return; } }
    else open_step2(&x);
}

static void tab_fill(int tab) {
    if (tab < 0 || tab >= TABS || tab_built[tab]) return;
    tab_built[tab] = 1;
    lv_obj_t * page = tabs.page[tab];
    lv_obj_clean(page);
    collect(tab);
    lv_obj_add_flag(page, LV_OBJ_FLAG_SCROLLABLE);          /* a safety: a tab with more rows than room scrolls */
    lv_obj_set_scroll_dir(page, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(page, LV_SCROLLBAR_MODE_AUTO);
    if (!nit) {
        label(page, tr("Geen tegels in deze tab.", "No tiles in this tab."), 16, THEME_TEXT_DIM, 4, 8, 0);
        return;
    }
    const int zoom = tile_thumb_zoom(65);
    lv_obj_update_layout(page);
    const int gap = SX(12), PW = (int)lv_obj_get_width(page);
    int x = 0, y = 0, rowh = 0;
    for (int i = 0; i < nit; i++) {
        item_t * a = &it[i];
        int tw, th;
        tile_thumb_px(a->w[0], a->h[0], zoom, &tw, &th);
        int nfit = 0;
        for (int k = 0; k < a->nsz; k++) nfit += a->ok[k];
        const int stack = nfit > 1 ? SX(6) : 0;
        int iw = tw + stack; if (iw < SX(132)) iw = SX(132);
        const int capH = lv_font_get_line_height(SF(14)) * 2 + lv_font_get_line_height(SF(12)) + 6;
        const int ih = th + stack + capH;
        if (x + iw > PW && x > 0) { x = 0; y += rowh + gap; rowh = 0; }
        lv_obj_t * o = lv_obj_create(page);
        lv_obj_remove_style_all(o);
        lv_obj_set_pos(o, x, y);
        lv_obj_set_size(o, iw, ih);
        lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
        if (!a->grey) {
            lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLL_CHAIN);
            lv_obj_add_event_cb(o, on_item, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        } else {
            lv_obj_set_style_opa(o, LV_OPA_60, 0);               /* it exists, but it cannot be picked here */
        }
        a->obj = o;
        const int ox = (iw - tw - stack) / 2;
        if (stack) {   /* cards behind: this tile has more sizes */
            box(o, ox + stack, 0, tw, th, THEME_ROW_BG_ALT, LV_OPA_COVER, THEME_BORDER, 1, 8);
            box(o, ox + stack / 2, stack / 2, tw, th, THEME_ROW_BG, LV_OPA_COVER, THEME_BORDER, 1, 8);
        }
        lv_obj_t * t = tile_thumb_create(o, a->type, a->w[0], a->h[0], zoom, a->type < 0 ? a->name : NULL);
        lv_obj_set_pos(t, ox, stack);
        lv_obj_t * n = label(o, a->name, 14, THEME_TEXT_HI, 0, th + stack + 4, iw);
        lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
        lv_obj_set_height(n, lv_font_get_line_height(SF(14)) * 2);
        char s[56];
        int lo = -1, hi = -1;
        for (int k = 0; k < a->nsz; k++) if (a->ok[k]) { if (lo < 0) lo = k; hi = k; }
        if (a->grey == 2) snprintf(s, sizeof s, "%s", tr("staat al op de pagina", "already on the page"));
        else if (a->grey) snprintf(s, sizeof s, tr("past niet (nodig %dx%d)", "does not fit (needs %dx%d)"), a->w[0], a->h[0]);
        else if (a->hidden) snprintf(s, sizeof s, "%s", tr("(verborgen)", "(hidden)"));
        else if (hi > lo) snprintf(s, sizeof s, tr("%dx%d tot %dx%d", "%dx%d to %dx%d"), a->w[lo], a->h[lo], a->w[hi], a->h[hi]);
        else snprintf(s, sizeof s, "%dx%d", a->w[0], a->h[0]);
        lv_obj_t * z = label(o, s, 12, a->grey ? THEME_WARN_ORANGE : hi > lo ? THEME_ACCENT_BLUE : THEME_TEXT_DIM, 0, th + stack + 4 + lv_font_get_line_height(SF(14)) * 2, iw);
        lv_obj_set_style_text_align(z, LV_TEXT_ALIGN_CENTER, 0);
        x += iw + gap; if (ih > rowh) rowh = ih;
    }
}

static void on_tab(lv_event_t * e) {
    (void)e;
    if (tabs.sel == g_tab) return;
    tile_thumb_cancel_all();            /* the pictures of the tab that is gone are not needed any more */
    lv_obj_clean(tabs.page[g_tab]);     /* and it is rebuilt when it is shown again (finished pictures are in the cache) */
    tab_built[g_tab] = 0;
    g_tab = tabs.sel;
    tab_fill(g_tab);
}

/* ---- step 2: the sizes of one tile ---------------------------------------------------------------------------- */
static void size_text(void) {
    if (!lbl_size) return;
    char b[64];
    snprintf(b, sizeof b, tr("Grootte: %d breed, %d hoog", "Size: %d wide, %d high"), chosen.w[sel_size], chosen.h[sel_size]);
    lv_label_set_text(lbl_size, b);
    if (map2) map_fill(map2, 0, chosen.w[sel_size], chosen.h[sel_size]);
}

static void on_size(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= chosen.nsz || !chosen.ok[i]) return;
    sel_size = i;
    for (int k = 0; k < chosen.nsz; k++)
        if (size_item[k]) lv_obj_set_style_border_opa(size_item[k], k == i ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    size_text();
}

static void on_add_btn(lv_event_t * e) {
    (void)e;
    finish(&chosen, chosen.w[sel_size], chosen.h[sel_size]);
}

static void show_step(int n);

static void on_back2(lv_event_t * e) {
    (void)e;
    tile_thumb_cancel_all();
    show_step(1);
    tab_built[tabs.sel] = 0;            /* pictures that were not finished are made again */
    tab_fill(tabs.sel);
}

static void open_step2(const item_t * x) {
    chosen = *x;
    chosen.obj = NULL;
    /* the usual size first: 3x2, or what the type needs if that is more */
    sel_size = -1;
    for (int k = 0; k < chosen.nsz; k++) if (chosen.ok[k] && chosen.w[k] >= 3 && chosen.h[k] >= 2) { sel_size = k; break; }
    for (int k = 0; sel_size < 0 && k < chosen.nsz; k++) if (chosen.ok[k]) sel_size = k;
    if (sel_size < 0) sel_size = 0;
    tile_thumb_cancel_all();
    lv_obj_clean(v2);
    char t[80];
    snprintf(t, sizeof t, "%s: %s", tr("Tegel toevoegen", "Add tile"), chosen.name);
    ui_page_set_title(&pg, t);

    label(v2, tr("Plek", "Place"), 18, THEME_TEXT_HI, SX(16), SY(84), 0);
    map2 = box(v2, SX(16), SY(112), SX(260), SY(156), THEME_BG, LV_OPA_COVER, THEME_BORDER, 1, 6);
    lbl_size = label(v2, "", 14, THEME_TEXT_HI, SX(16), SY(280), SX(260));
    label(v2, tr("Kies de grootte", "Pick a size"), 18, THEME_TEXT_HI, SX(300), SY(84), 0);
    lv_obj_t * area = lv_obj_create(v2);
    lv_obj_remove_style_all(area);
    lv_obj_set_pos(area, SX(300), SY(120));
    lv_obj_set_size(area, SX(708), SY(600 - 120 - 80));
    lv_obj_update_layout(area);
    lv_obj_add_flag(area, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(area, LV_DIR_VER);
    const int gap = SX(12), PW = (int)lv_obj_get_width(area);
    const int boxw = SX(110), boxh = SY(72);                 /* every size is drawn to fit this box: the shape is what you compare */
    int x0 = 0, y0 = 0, rowh = 0;
    memset(size_item, 0, sizeof size_item);
    for (int k = 0; k < chosen.nsz; k++) {
        int pw, ph, tw, th;
        tile_preview_px(chosen.w[k], chosen.h[k], &pw, &ph);
        int zoom = boxw * 256 / pw < boxh * 256 / ph ? boxw * 256 / pw : boxh * 256 / ph;
        if (zoom > 256) zoom = 256;
        if (zoom < 8) zoom = 8;
        tile_thumb_px(chosen.w[k], chosen.h[k], zoom, &tw, &th);
        const int bw = 3;                                     /* the frame of the chosen size; always there (see-through), so nothing moves */
        const int pad = 4, capH = lv_font_get_line_height(SF(14)) + 6;
        int iw = tw + 2 * (pad + bw), ih = th + 2 * (pad + bw) + capH;
        if (x0 + iw > PW && x0 > 0) { x0 = 0; y0 += rowh + gap; rowh = 0; }
        lv_obj_t * o = lv_obj_create(area);
        lv_obj_remove_style_all(o);
        lv_obj_set_pos(o, x0, y0);
        lv_obj_set_size(o, iw, ih);
        lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_border_color(o, lv_color_hex(THEME_ACCENT_BLUE), 0);
        lv_obj_set_style_border_width(o, bw, 0);
        lv_obj_set_style_border_opa(o, k == sel_size ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_radius(o, 10, 0);
        if (chosen.ok[k]) {
            lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLL_CHAIN);
            lv_obj_add_event_cb(o, on_size, LV_EVENT_CLICKED, (void *)(intptr_t)k);
        } else {
            lv_obj_set_style_opa(o, LV_OPA_60, 0);               /* a size that does not fit the place: shown, grey */
        }
        size_item[k] = o;
        lv_obj_t * th_o = tile_thumb_create(o, chosen.type, chosen.w[k], chosen.h[k], zoom, chosen.type < 0 ? chosen.name : NULL);
        lv_obj_set_pos(th_o, pad, pad);
        char s[24];
        snprintf(s, sizeof s, "%dx%d", chosen.w[k], chosen.h[k]);
        lv_obj_t * z = label(o, s, 14, chosen.ok[k] ? THEME_TEXT_HI : THEME_WARN_ORANGE, 0, th + 2 * pad, tw + 2 * pad);
        lv_obj_set_style_text_align(z, LV_TEXT_ALIGN_CENTER, 0);
        x0 += iw + gap; if (ih > rowh) rowh = ih;
    }
    label(v2, tr("Later aanpassen kan ook met de knoppen in de indeling.", "You can change it later with the buttons in the layout."),
          12, THEME_TEXT_DIM, SX(300), SY(600 - 80 - 4), SX(708));

    char other[48];
    snprintf(other, sizeof other, "%s  %s", LV_SYMBOL_LEFT, tr("Andere tegel kiezen", "Other tile"));
    lv_obj_t * b = ui_form_button(v2, other, 260, 0, on_back2, NULL);
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, SX(16), -SY(12));
    btn_back = b;
    lv_obj_t * a = ui_form_button(v2, tr("Toevoegen", "Add"), 200, UI_FORM_BTN_DO, on_add_btn, NULL);
    lv_obj_align(a, LV_ALIGN_BOTTOM_RIGHT, -SX(16), -SY(12));
    btn_add = a;
    size_text();
    show_step(2);
    ui_page_raise_header(pg.root);
}

static void on_back1(lv_event_t * e) { (void)e; ui_tile_add_close(); }

static void show_step(int n) {
    g_step = n;
    if (v1) { if (n == 1) lv_obj_clear_flag(v1, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(v1, LV_OBJ_FLAG_HIDDEN); }
    if (v2) { if (n == 2) lv_obj_clear_flag(v2, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(v2, LV_OBJ_FLAG_HIDDEN); }
    if (n == 1) ui_page_set_title(&pg, C.replace ? tr("Type wijzigen", "Change type") : tr("Tegel toevoegen", "Add tile"));
}

static void on_fill(lv_event_t * e)     { (void)e; void (*f)(void) = C.fill;     ui_tile_add_close(); if (f) f(); }
static void on_examples(lv_event_t * e) { (void)e; void (*f)(void) = C.examples; ui_tile_add_close(); if (f) f(); }

/* ---- opening ------------------------------------------------------------------------------------------------ */
static lv_obj_t * layer(lv_obj_t * parent) {
    lv_obj_t * o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, 0, 0);
    lv_obj_set_size(o, DISP_HOR, DISP_VER);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return o;
}

lv_obj_t * ui_tile_add_open(const ui_tile_add_cfg_t * cfg) {
    if (g_open || !cfg) return NULL;
    C = *cfg;
    g_open = 1;
    pg = ui_page_create(C.replace ? tr("Type wijzigen", "Change type") : tr("Tegel toevoegen", "Add tile"), UI_PAGE_OVERLAY);
    lv_obj_add_event_cb(pg.root, on_root_deleted, LV_EVENT_DELETE, NULL);
    memset(tab_built, 0, sizeof tab_built);
    nspots = 0; cur_spot = 0; g_step = 1; g_tab = 0;
    if (!C.replace) compute_spots();
    v1 = layer(pg.root);
    v2 = layer(pg.root);
    lv_obj_add_flag(v2, LV_OBJ_FLAG_HIDDEN);

    const char * names[TABS] = { tr("Tijd en weer", "Time & weather"), tr("Huis", "Home"), tr("Info", "Info"),
                                 tr("Energie", "Energy"), tr("Apps", "Apps") };
    int tx = 300, tw = 708;
    if (C.replace) {
        tx = 16; tw = 992;
    } else {
        map1 = box(v1, SX(16), SY(84), SX(260), SY(156), THEME_BG, LV_OPA_COVER, THEME_BORDER, 1, 6);
        lbl_spot = label(v1, "", 14, THEME_TEXT_HI, SX(16), SY(252), SX(260));
        lbl_note = label(v1, "", 12, THEME_TEXT_DIM, SX(16), SY(282), SX(260));
        map_fill(map1, 1, 0, 0);
        spot_text();
        if (C.fill && nspots) lv_obj_set_pos(btn_fill = ui_form_button(v1, tr("Vul lege plekken", "Fill free places"), 260, UI_FORM_BTN_SEC, on_fill, NULL), SX(16), SY(352));
        if (C.examples) lv_obj_set_pos(btn_ex = ui_form_button(v1, tr("Voorbeeldpagina's...", "Example pages..."), 260, UI_FORM_BTN_SEC, on_examples, NULL), SX(16), SY(416));
    }
    ui_tabs_create(&tabs, v1, tx, 80, tw, 600 - 80 - UI_TABS_OVER - 76, names, TABS);   /* straight under the header: no captions above the map and the tabs */
    for (int i = 0; i < TABS; i++) lv_obj_add_event_cb(lv_obj_get_child(tabs.bar, i), on_tab, LV_EVENT_CLICKED, NULL);
    /* start on the first tab that has something to offer */
    int first = 0;
    for (int t = 0; t < TABS; t++) { collect(t); if (nit) { first = t; break; } }
    g_tab = first;
    ui_tabs_select(&tabs, first);
    tab_fill(first);

    lv_obj_t * b = ui_form_button(v1, tr("Terug", "Back"), 160, 0, on_back1, NULL);
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, SX(16), -SY(12));
    btn_close1 = b;
    ui_page_raise_header(pg.root);
    return pg.root;
}

#ifdef SIM
lv_obj_t * ui_tile_add_sim_extra(int which) { return which ? btn_ex : btn_fill; }
int ui_tile_add_sim_spots(int * w0, int * h0) {
    if (nspots) { if (w0) *w0 = spots[0].w; if (h0) *h0 = spots[0].h; }
    return nspots;
}
int ui_tile_add_sim_items(void) { return g_open ? nit : 0; }
lv_obj_t * ui_tile_add_sim_item(int i) { return (g_open && i >= 0 && i < nit) ? it[i].obj : NULL; }
int ui_tile_add_sim_item_type(int i) { return (i >= 0 && i < nit) ? it[i].type : -2; }
int ui_tile_add_sim_item_grey(int i) { return (i >= 0 && i < nit) ? it[i].grey : -1; }
int ui_tile_add_sim_sizes(int * fitting) {
    int n = 0;
    if (fitting) { *fitting = 0; for (int k = 0; k < chosen.nsz; k++) *fitting += chosen.ok[k]; }
    n = chosen.nsz;
    return g_step == 2 ? n : 0;
}
void ui_tile_add_sim_tab(int i) {
    if (!g_open || i < 0 || i >= TABS) return;
    ui_tabs_select(&tabs, i);
    on_tab(NULL);
}
int ui_tile_add_pending_sim(void) { return tile_thumb_pending(); }
int ui_tile_add_sim_step(void) { return g_step; }
lv_obj_t * ui_tile_add_sim_back(void) { return g_step == 2 ? btn_back : btn_close1; }
lv_obj_t * ui_tile_add_sim_add(void) { return btn_add; }
#endif
