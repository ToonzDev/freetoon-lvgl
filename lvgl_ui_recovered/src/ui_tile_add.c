/* ui_tile_add.c - see ui_tile_add.h. */
#include "ui_tile_add.h"
#include "ui_page.h"
#include "ui_form.h"
#include "ui_style.h"
#include "tile_preview.h"
#include "tile_slots.h"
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
#define MAX_SIZES 4
#define TABS      5

typedef struct { int col, row, w, h; } spot_t;
typedef struct {
    int type;                    /* layout type; -1 = a Marketplace app */
    int hidden;                  /* hidden on this page now */
    char name[40];
    char app[INTEG_ID_MAX + 4];  /* the app's id, for type -1 and for the Integratie tile bound to nothing: "" */
    int nsz, w[MAX_SIZES], h[MAX_SIZES];   /* the sizes that fit the chosen place; [0] is the smallest */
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
    case LT_CAMERA: case LT_CLIMATE:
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

/* The sizes `type` can get on the chosen place, smallest first: its own minimum, then the sizes the old window had. */
static void sizes_for(item_t * x) {
    static const int pre[][2] = { { 3, 2 }, { 6, 2 }, { 6, 4 }, { 12, 2 } };
    int mw = 2, mh = 2;
    layout_type_min(x->type < 0 ? LT_SLOT : x->type, &mw, &mh);
    if (mw < 1) mw = 1;
    if (mh < 1) mh = 1;
    x->nsz = 0;
    if (C.replace) { x->w[0] = C.cur_w; x->h[0] = C.cur_h; x->nsz = 1; return; }
    int maxw = nspots ? spots[cur_spot].w : mw, maxh = nspots ? spots[cur_spot].h : mh;
    x->w[0] = mw; x->h[0] = mh; x->nsz = 1;
    if (!nspots) return;                                   /* no free place: the smallest size, the others move */
    for (unsigned k = 0; k < sizeof pre / sizeof pre[0] && x->nsz < MAX_SIZES; k++) {
        int w = pre[k][0], h = pre[k][1];
        if (w < mw || h < mh || (w == mw && h == mh) || w > maxw || h > maxh) continue;
        x->w[x->nsz] = w; x->h[x->nsz] = h; x->nsz++;
    }
}

static int fits_place(int type) {
    int mw = 2, mh = 2;
    layout_type_min(type, &mw, &mh);
    if (C.replace) return C.cur_w >= mw && C.cur_h >= mh;
    if (!nspots) return 1;                                 /* the others will move for it */
    return spots[cur_spot].w >= mw && spots[cur_spot].h >= mh;
}

static int by_name(const void * a, const void * b) {
    return strcasecmp(((const item_t *)a)->name, ((const item_t *)b)->name);
}

static void collect(int tab) {
    nit = 0;
    for (int p = 0; p < C.n_palette && nit < MAX_ITEMS; p++) {
        int type = C.palette[p];
        if (tab_of(type) != tab) continue;
        int o = C.offer ? C.offer(type, C.ud) : 1;
        if (!o) continue;
        if (type == LT_SLOT && !C.slot_ok) continue;
        if (!fits_place(type)) continue;
        item_t * x = &it[nit++];
        memset(x, 0, sizeof *x);
        x->type = type; x->hidden = (o == 2);
        snprintf(x->name, sizeof x->name, "%s", layout_type_name(type));
        sizes_for(x);
    }
    if (tab != 4) { qsort(it, (size_t)nit, sizeof it[0], by_name); return; }
    /* Apps: the Integratie tile first, then every installed Marketplace app by name, as a tile bound to it */
    if (C.slot_ok && fits_place(LT_SLOT)) {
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
        }
    }
}

/* ---- closing ----------------------------------------------------------------------------------------------- */
static void on_root_deleted(lv_event_t * e) {
    (void)e;
    tile_thumb_cancel_all();
    tile_thumb_cache_clear();
    g_open = 0;
    pg.root = NULL;
    v1 = v2 = map1 = map2 = lbl_spot = lbl_note = lbl_size = btn_close1 = btn_back = btn_add = NULL;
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
    if (x.nsz <= 1) finish(&x, x.w[0], x.h[0]);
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
        label(page, tr("Geen tegels die hier passen.", "No tiles fit here."), 16, THEME_TEXT_DIM, 4, 8, 0);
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
        const int stack = a->nsz > 1 ? SX(6) : 0;
        int iw = tw + stack; if (iw < SX(132)) iw = SX(132);
        const int capH = lv_font_get_line_height(SF(14)) * 2 + lv_font_get_line_height(SF(12)) + 6;
        const int ih = th + stack + capH;
        if (x + iw > PW && x > 0) { x = 0; y += rowh + gap; rowh = 0; }
        lv_obj_t * o = lv_obj_create(page);
        lv_obj_remove_style_all(o);
        lv_obj_set_pos(o, x, y);
        lv_obj_set_size(o, iw, ih);
        lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLL_CHAIN);
        lv_obj_add_event_cb(o, on_item, LV_EVENT_CLICKED, (void *)(intptr_t)i);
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
        char s[48];
        if (a->hidden) snprintf(s, sizeof s, "%s", tr("(verborgen)", "(hidden)"));
        else if (a->nsz > 1) snprintf(s, sizeof s, tr("%dx%d tot %dx%d", "%dx%d to %dx%d"), a->w[0], a->h[0], a->w[a->nsz - 1], a->h[a->nsz - 1]);
        else snprintf(s, sizeof s, "%dx%d", a->w[0], a->h[0]);
        lv_obj_t * z = label(o, s, 12, a->nsz > 1 ? THEME_ACCENT_BLUE : THEME_TEXT_DIM, 0, th + stack + 4 + lv_font_get_line_height(SF(14)) * 2, iw);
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
    if (i < 0 || i >= chosen.nsz) return;
    sel_size = i;
    for (int k = 0; k < chosen.nsz; k++)
        if (size_item[k]) lv_obj_set_style_border_width(size_item[k], k == i ? 3 : 0, 0);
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
    sel_size = 0;
    for (int k = 0; k < chosen.nsz; k++) if (chosen.w[k] >= 3 && chosen.h[k] >= 2) { sel_size = k; break; }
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
    const int zoom = tile_thumb_zoom(40), gap = SX(16), PW = (int)lv_obj_get_width(area);
    int x0 = 0, y0 = 0, rowh = 0;
    memset(size_item, 0, sizeof size_item);
    for (int k = 0; k < chosen.nsz; k++) {
        int tw, th;
        tile_thumb_px(chosen.w[k], chosen.h[k], zoom, &tw, &th);
        const int pad = 4, capH = lv_font_get_line_height(SF(14)) + 6;
        int iw = tw + 2 * pad, ih = th + 2 * pad + capH;
        if (x0 + iw > PW && x0 > 0) { x0 = 0; y0 += rowh + gap; rowh = 0; }
        lv_obj_t * o = lv_obj_create(area);
        lv_obj_remove_style_all(o);
        lv_obj_set_pos(o, x0, y0);
        lv_obj_set_size(o, iw, ih);
        lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLL_CHAIN);
        lv_obj_set_style_border_color(o, lv_color_hex(THEME_ACCENT_BLUE), 0);
        lv_obj_set_style_border_width(o, k == sel_size ? 3 : 0, 0);
        lv_obj_set_style_radius(o, 10, 0);
        lv_obj_add_event_cb(o, on_size, LV_EVENT_CLICKED, (void *)(intptr_t)k);
        size_item[k] = o;
        lv_obj_t * th_o = tile_thumb_create(o, chosen.type, chosen.w[k], chosen.h[k], zoom, chosen.type < 0 ? chosen.name : NULL);
        lv_obj_set_pos(th_o, pad, pad);
        char s[16];
        snprintf(s, sizeof s, "%dx%d", chosen.w[k], chosen.h[k]);
        lv_obj_t * z = label(o, s, 14, THEME_TEXT_HI, 0, th + 2 * pad + 2, iw);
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
        label(v1, tr("Kies het nieuwe type", "Pick the new type"), 18, THEME_TEXT_HI, SX(16), SY(84), 0);
    } else {
        label(v1, tr("1  Kies een plek", "1  Pick a place"), 18, THEME_TEXT_HI, SX(16), SY(84), 0);
        map1 = box(v1, SX(16), SY(112), SX(260), SY(156), THEME_BG, LV_OPA_COVER, THEME_BORDER, 1, 6);
        lbl_spot = label(v1, "", 14, THEME_TEXT_HI, SX(16), SY(280), SX(260));
        lbl_note = label(v1, "", 12, THEME_TEXT_DIM, SX(16), SY(310), SX(260));
        map_fill(map1, 1, 0, 0);
        spot_text();
        label(v1, tr("2  Kies een tegel", "2  Pick a tile"), 18, THEME_TEXT_HI, SX(tx), SY(84), 0);
    }
    ui_tabs_create(&tabs, v1, tx, 106, tw, 600 - 106 - UI_TABS_OVER - 76, names, TABS);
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
int ui_tile_add_sim_spots(int * w0, int * h0) {
    if (nspots) { if (w0) *w0 = spots[0].w; if (h0) *h0 = spots[0].h; }
    return nspots;
}
int ui_tile_add_sim_items(void) { return g_open ? nit : 0; }
lv_obj_t * ui_tile_add_sim_item(int i) { return (g_open && i >= 0 && i < nit) ? it[i].obj : NULL; }
int ui_tile_add_sim_item_type(int i) { return (i >= 0 && i < nit) ? it[i].type : -2; }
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
