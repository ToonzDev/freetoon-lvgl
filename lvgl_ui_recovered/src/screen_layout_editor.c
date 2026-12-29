/*
 * screen_layout_editor.c — "Indeling" (home-tile layout) editor.
 *
 * A full page (ui_page overlay: title, Opslaan and the X in the header) that edits a working
 * copy of the grid tiles of the home pages (layout.c). The tabs at the bottom switch page
 * (Beginscherm, Pagina 2, Pagina 3) or go to the dim screen editor.
 *
 * Select a tile, then pick what a touch does with the Verplaats | Formaat switch in the header
 * (grey while no tile is selected):
 *   Verplaats  hold the tile, then drag it: the other tiles are pushed out of the way and the grid
 *              re-packs (layout_reflow_push); green = fits, red = no room.
 *   Formaat    a dashed outline with a + shows where the tile grows (only where the cells are free);
 *              a - inside the tile takes the edge cell back (not below the type's minimum).
 * Opslaan (grey until something changed) writes the layout and restarts the UI. The X asks what to
 * do with changes: apply them, go on editing, or keep the old layout.
 */
#include "lvgl/lvgl.h"
#include "screens.h"
#include "display.h"   /* SF()/SX()/SY() scaling for Toon 1 */
#include "camera.h"
#include "layout.h"
#include "tile_rot.h"
#include "tile_slots.h"   /* TILE_SLOT_P1_N */
#include "settings.h"
#include "theme.h"
#include "i18n.h"
#include "ui_page.h"
#include "ui_style.h"
#include "layout_edit_ui.h"
#include "layout_move.h"
#include <stdio.h>
#include <stdlib.h>   /* free() for the rotation texts (the web build does not get it from lvgl.h) */
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <math.h>
#include <unistd.h>

#ifdef TOON1
#  define SCR_W 800
#  define SCR_H 480
#else
#  define SCR_W 1024
#  define SCR_H 600
#endif
/* The grid area sits between the page header and the bottom row (tabs and buttons). Geometry is
 * set when the editor opens (ed_geometry), so it follows the header height of the device. Only the
 * editor's preview scaling changes: the saved layout (grid units) and the real home rendering are
 * untouched. */
static le_grid_t G;   /* grid origin and cell size, px */
#define g_cx0  G.x0
#define g_cy0  G.y0
#define CELL_W G.cw
#define CELL_H G.ch

static lv_obj_t * modal;
static lv_obj_t * chooser;      /* the "+ Tegel" size/type palette, when open */
static lv_obj_t * rects[LAYOUT_MAX_TILES];
static layout_t   edit;
static int        sel = -1;

/* #57: the app bound to each Integratie tile while editing, by tile index (parallel to
 * edit.tiles[], kept in step on delete / insert / copy). The home screen does not store a
 * binding on the tile: it binds by position (see ed_slot_of), so a deleted tile used to
 * shift every later binding by one. Loaded when the editor opens, written back on save. */
static char g_bind[LAYOUT_MAX_TILES][INTEG_ID_MAX + 8];
/* The same for the auto-rotate setup of each Integratie tile (tile_rot.h, as text; NULL = none):
 * it has to move with the tile too, or deleting a tile gives the next one the wrong rotation. */
static char * g_rot[LAYOUT_MAX_TILES];
static void rot_set(int i, char * blob) { free(g_rot[i]); g_rot[i] = blob; }

/* The tile_slots slot that tile i shows on the home screen, or -1. MUST match screen_home.c:
 * page 1: the k-th visible LT_SLOT -> TILE_SLOT_HOME_0 + k; page 2: the k-th visible tile of
 * any type -> TILE_SLOT_P1_0 + k; page 3: the k-th visible LT_SLOT -> TILE_SLOT_P3_0 + k. */
static int ed_slot_of(const layout_t * L, int i) {
    const layout_tile_t * t = &L->tiles[i];
    if (!t->visible) return -1;
    int k = 0;
    for (int j = 0; j < i; j++) {
        const layout_tile_t * u = &L->tiles[j];
        if (!u->visible || u->page != t->page) continue;
        if (t->page == 1 || u->type == LT_SLOT) k++;
    }
    if (t->page == 0) return t->type == LT_SLOT && k < TILE_SLOT_HOME_N ? TILE_SLOT_HOME_0 + k : -1;
    if (t->page == 1) return k < TILE_SLOT_P1_N ? TILE_SLOT_P1_0 + k : -1;
    if (t->page == 2) return t->type == LT_SLOT && k < TILE_SLOT_P3_N ? TILE_SLOT_P3_0 + k : -1;
    return -1;
}

static void bind_load(void) {
    for (int i = 0; i < LAYOUT_MAX_TILES; i++) { g_bind[i][0] = 0; rot_set(i, NULL); }
    for (int i = 0; i < edit.count; i++) {
        int sl = edit.tiles[i].type == LT_SLOT ? ed_slot_of(&edit, i) : -1;
        const char * b = sl >= 0 ? tile_slots_binding_raw(sl) : NULL;
        snprintf(g_bind[i], sizeof g_bind[i], "%s", b ? b : "");
        if (sl >= 0) g_rot[i] = tile_rot_export(sl);
    }
}

/* Write the editor's bindings to the slots the saved layout will show, and clear the slots of
 * a page that no longer have a tile. Only changed slots are written (binding page 2's first
 * slot switches auto-rotate off). */
static void bind_one(int slot, const char * want) {
    const char * cur = tile_slots_binding_raw(slot);
    if (strcmp(cur ? cur : "", want)) tile_slots_bind(slot, want);
}
static void bind_apply(const layout_t * L) {
    char used[TILE_SLOT_COUNT] = {0};
    for (int i = 0; i < L->count; i++) {
        int sl = ed_slot_of(L, i);
        if (sl < 0 || sl >= TILE_SLOT_COUNT) continue;
        used[sl] = 1;
        bind_one(sl, L->tiles[i].type == LT_SLOT ? g_bind[i] : "");
        tile_rot_import(sl, L->tiles[i].type == LT_SLOT ? g_rot[i] : NULL);   /* the rotation follows the tile */
    }
    for (int k = 0; k < TILE_SLOT_HOME_N; k++) if (!used[TILE_SLOT_HOME_0 + k]) { bind_one(TILE_SLOT_HOME_0 + k, ""); tile_slots_rot_clear(TILE_SLOT_HOME_0 + k); }
    for (int k = 0; k < TILE_SLOT_P1_N; k++)   if (!used[TILE_SLOT_P1_0 + k])   { bind_one(TILE_SLOT_P1_0 + k, "");   tile_slots_rot_clear(TILE_SLOT_P1_0 + k); }
    for (int k = 0; k < TILE_SLOT_P3_N; k++)   if (!used[TILE_SLOT_P3_0 + k])   { bind_one(TILE_SLOT_P3_0 + k, "");   tile_slots_rot_clear(TILE_SLOT_P3_0 + k); }
}

/* What the editor shows on tile i: the bound app's own name on an Integratie tile. */
static const char * tile_label(int i) {
    const layout_tile_t * t = &edit.tiles[i];
    if (t->type == LT_SLOT && g_bind[i][0]) {
        const integration_meta_t * m = tile_slots_integration_by_id(g_bind[i]);
        if (m) return tile_slots_integration_name(m);
        for (int k = 0; k < tile_slots_local_count(); k++)
            if (!strcmp(tile_slots_local_id(k), g_bind[i])) return tile_slots_local_label(k);
    }
    return layout_type_name(t->type);
}
static int        replace_idx = -1;
static int        edit_page = 0;   /* which page the editor is currently editing */
#define MODE_MOVE   LE_MODE_MOVE
#define MODE_RESIZE LE_MODE_RESIZE
static int        ed_mode = MODE_RESIZE;   /* what a touch on the selected tile does */
static ui_page_t  pg;                      /* the page frame (modal is pg.root) */
static lv_obj_t * save_btn;                /* header Opslaan: grey until something changed */
static lv_obj_t * del_btn;                 /* header trash can: grey while no tile is selected */
static lv_obj_t * type_btn;                /* header "Type wijzigen": the selected tile becomes another type */
static lv_obj_t * mode_btn[2];             /* the Verplaats | Formaat switch */
static lv_obj_t * tab_btn[LAYOUT_PAGES + 1]; /* bottom tabs: the pages, then Dimscherm */
static lv_obj_t * fx;                      /* transparent layer: dashed outlines and the move icon */
static lv_obj_t * ctl_obj[40];             /* + / - / trash buttons of the selected tile */
static int        n_ctl;
static lv_obj_t * close_modal;             /* "Sluiten zonder toepassen?" */
static int        have_copy;               /* `edit` is a working copy that outlives the page: it stays while the dim editor is open */
static void show_impl(int keep);   /* fwd */
static void build_canvas_rects(void);   /* fwd */
static void on_copy_p2(lv_event_t * e);  /* fwd */
static void ed_msg(const char * text);   /* fwd: one line under the title */

/* insert-palette size presets (grid units) */
/* 0 x 0 = "Passend": every type is offered and gets its own size at a free spot (do_insert_fit). */
static const struct { const char * name; const char * name_en; int w, h; } SIZES[] = {
    { "Passend\nautomatisch", "Fit\nautomatic", 0, 0 },
    { "Klein\n3x2",  "Small\n3x2",  3, 2 },
    { "Half\n6x2",   "Half\n6x2",   6, 2 },
    { "Groot\n6x4",  "Large\n6x4",  6, 4 },
    { "Breed\n12x2", "Wide\n12x2", 12, 2 },
};
#define N_SIZES ((int)(sizeof SIZES / sizeof SIZES[0]))
static int        pick_w = 0, pick_h = 0;   /* currently-selected insert size (0 x 0: Passend) */
static lv_obj_t * size_btns[N_SIZES];
static lv_obj_t * type_grid;                 /* palette's type-button container */
static lv_obj_t * preset_mgr;                /* "Indelingen" preset-manager modal */
static lv_obj_t * preset_list;               /* scrollable list inside preset_mgr */
static lv_obj_t * name_modal;                /* keyboard modal for "Opslaan als…" */
static lv_obj_t * name_ta;                   /* its text area */

/* Tile types offerable in the insert palette, per page. Pages 2 and 3 only render
 * integration slots, the rain tile, Energiestroom and the cameras (layout_type_fits_page):
 * offering e.g. the news ticker there put it on page 1, over the page-1 tiles. */
static const int PALETTE[] = {
    LT_CLOCK, LT_THERMOSTAT, LT_FORECAST, LT_RAINFALL, LT_NEWS_TICKER, LT_NEWS_SUMMARY, LT_CALENDAR,
    LT_ENERGY, LT_WATER, LT_VENT, LT_FAMILY, LT_WASTE, LT_LIGHTS, LT_SONOS, LT_SMARTPLUG,
    LT_CLOCKSTUDIO, LT_HOMEY_FLOWS, LT_THERMO_DIAL, LT_WIFIQR, LT_WEATHER_NOW, LT_RADAR, LT_CAMERA, LT_PINNED, LT_ENERGYFLOW, LT_SLOT,
    LT_CAMERA2, LT_CAMERA3, LT_CAMERA4,
#ifndef TOON1
    LT_CLIMATE,     /* Toon 1 has no humidity / air-quality sensor */
#endif
};
#define N_PALETTE ((int)(sizeof PALETTE / sizeof PALETTE[0]))
static const int PALETTE_P2[] = { LT_SLOT, LT_RAINFALL, LT_ENERGYFLOW, LT_CAMERA, LT_CAMERA2, LT_CAMERA3, LT_CAMERA4 };
#define N_PALETTE_P2 ((int)(sizeof PALETTE_P2 / sizeof PALETTE_P2[0]))

static const uint32_t TYPE_COL[LT_COUNT] = {
    [LT_CLOCK]=0x2a4466, [LT_THERMOSTAT]=0x335577, [LT_FORECAST]=0x4488aa, [LT_RAINFALL]=0x3a77aa, [LT_NEWS_TICKER]=0x666688,
    [LT_NEWS_SUMMARY]=0x6666aa, [LT_CALENDAR]=0x4477cc, [LT_ENERGY]=0xaa77ff,
    [LT_WATER]=0x44aaff, [LT_VENT]=0x66bbdd, [LT_FAMILY]=0xff8866,
    [LT_WASTE]=0x88dd66, [LT_LIGHTS]=UI_TILE_LIGHTS, [LT_SLOT]=0x778899,
    [LT_SONOS]=0x2077a0, [LT_SMARTPLUG]=0x3fbf7f, [LT_CLIMATE]=0x4fb3a9, [LT_CLOCKSTUDIO]=0x5577cc,
    [LT_HOMEY_FLOWS]=UI_TILE_FLOWS, [LT_THERMO_DIAL]=0x3b6fb0, [LT_WIFIQR]=0x2f8f6f, [LT_RADAR]=0x3a77aa, [LT_CAMERA]=0x7a5c9e,
    [LT_CAMERA2]=0x7a5c9e, [LT_CAMERA3]=0x7a5c9e, [LT_CAMERA4]=0x7a5c9e,
    [LT_WEATHER_NOW]=0x4488aa, [LT_PINNED]=0x4a6fa5, [LT_ENERGYFLOW]=0xc9a227,
};

static void place_rect(int i);
static void create_rect(int i);
static void update_sel_label(void);

/* True if grid rect (c,r,w,h) overlaps any OTHER visible tile on edit_page.
 * Still used by the "find a free hole" / un-hide paths. */
static int would_overlap(int idx, int c, int r, int w, int h) {
    for (int j = 0; j < edit.count; j++) {
        if (j == idx) continue;
        layout_tile_t * t = &edit.tiles[j];
        if (t->page != edit_page || !t->visible) continue;
        if (c < t->col + t->w && t->col < c + w &&
            r < t->row + t->h && t->row < r + h) return 1;
    }
    return 0;
}

/* First free top-left cell that fits a w*h tile (excluding tile idx, -1=none). */
static int find_free_cell(int idx, int w, int h, int * oc, int * orow) {
    for (int r = 0; r <= LAYOUT_ROWS - h; r++)
        for (int c = 0; c <= LAYOUT_COLS - w; c++)
            if (!would_overlap(idx, c, r, w, h)) { *oc = c; *orow = r; return 1; }
    return 0;
}

static void delete_tile(int i);   /* fwd */
/* ---- looks of a tile --------------------------------------------------- */
enum { RS_NORMAL = 0, RS_SELECTED, RS_LIFTED };
static void rect_style(int i, int st) { le_rect_style(rects[i], st); }

static void select_tile(int i) {
    sel = i;
    for (int k = 0; k < edit.count; k++) rect_style(k, k == i ? RS_SELECTED : RS_NORMAL);
    update_sel_label();
}

/* A touch on a tile selects it. Moving goes with the dashed tiles (see ctl_rebuild), not with dragging. */
static void rect_event(lv_event_t * e) {
    if (lv_event_get_code(e) != LV_EVENT_PRESSED) return;
    int i = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target(e));
    if (sel != i) select_tile(i);
}

static void place_rect(int i) {
    layout_tile_t * t = &edit.tiles[i];
    lv_obj_t * r = rects[i];
    if (!r) return;
    lv_obj_set_pos(r, g_cx0 + t->col * CELL_W + 3, g_cy0 + t->row * CELL_H + 3);
    lv_obj_set_size(r, t->w * CELL_W - 6, t->h * CELL_H - 6);
}

/* Build the rect for tile i (visible tiles on edit_page only): a card with the tile's name. */
static void create_rect(int i) {
    layout_tile_t * t = &edit.tiles[i];
    if (t->page != edit_page || !t->visible) { rects[i] = NULL; return; }
    lv_obj_t * r = lv_obj_create(modal);
    rects[i] = r;
    lv_obj_set_user_data(r, (void *)(intptr_t)i);
    lv_obj_set_style_radius(r, LE_TILE_R, 0);
    lv_obj_set_style_pad_all(r, 4, 0);
    lv_obj_set_style_shadow_width(r, 0, 0);
    /* SCROLL_CHAIN off too: without it, dragging a tile is forwarded as a scroll
     * gesture up to the scrollable screen behind the editor. */
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(r, rect_event, LV_EVENT_ALL, NULL);
    lv_obj_t * l = lv_label_create(r);
    lv_label_set_text(l, tile_label(i));
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, UI_FONT_BODY, 0);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, 2, 0);
    rect_style(i, i == sel ? RS_SELECTED : RS_NORMAL);
    place_rect(i);
}

/* ---- Formaat and Verplaats: the buttons and dashed tiles of the selected tile ----- */
#define D_RIGHT  LE_D_RIGHT
#define D_LEFT   LE_D_LEFT
#define D_BOTTOM LE_D_BOTTOM
#define D_TOP    LE_D_TOP
enum { ACT_GROW = 0, ACT_SHRINK = 4, ACT_STEP = 8, ACT_JUMP = 16 };   /* + D_xxx (ACT_STEP + LM_xxx) or the jump number */

static int cells_free(int col, int row, int w, int h) {
    if (col < 0 || row < 0 || col + w > LAYOUT_COLS || row + h > LAYOUT_ROWS) return 0;
    return !would_overlap(sel, col, row, w, h);
}
/* The strip of cells that tile `sel` takes when it grows in direction d is free and on the grid. */
static int grow_ok(int d) {
    if (sel < 0 || sel >= edit.count) return 0;
    const layout_tile_t * t = &edit.tiles[sel];
    switch (d) {
    case D_RIGHT:  return cells_free(t->col + t->w, t->row, 1, t->h);
    case D_LEFT:   return cells_free(t->col - 1, t->row, 1, t->h);
    case D_BOTTOM: return cells_free(t->col, t->row + t->h, t->w, 1);
    default:       return cells_free(t->col, t->row - 1, t->w, 1);
    }
}
/* The tile may lose its edge row or column when it stays at least the minimum of its type. */
static int shrink_ok(int d) {
    if (sel < 0 || sel >= edit.count) return 0;
    const layout_tile_t * t = &edit.tiles[sel];
    int mw, mh; layout_type_min(t->type, &mw, &mh);
    if (mw < 1) mw = 1;
    if (mh < 1) mh = 1;
    return (d == D_RIGHT || d == D_LEFT) ? t->w > mw : t->h > mh;
}

/* Verplaats: the places the selected tile can go (layout_move.c): a step in each free direction, and a
 * jump to every free region it cannot walk to. Filled by move_options(), used by the buttons and the
 * dashed tiles. */
#define MV_MAX_JUMPS 8
static lm_step_t mv_step[4], mv_jump[MV_MAX_JUMPS];
static int mv_ns, mv_nj;
static void move_options(void) {
    mv_ns = mv_nj = 0;
    if (sel < 0 || sel >= edit.count || ed_mode != MODE_MOVE || !rects[sel]) return;
    lm_rect_t o[LAYOUT_MAX_TILES]; int n = 0;
    for (int k = 0; k < edit.count; k++) {
        const layout_tile_t * t = &edit.tiles[k];
        if (k == sel || !t->visible || t->page != edit_page) continue;
        o[n++] = (lm_rect_t){ t->col, t->row, t->w, t->h };
    }
    const layout_tile_t * s = &edit.tiles[sel];
    lm_rect_t self = { s->col, s->row, s->w, s->h };
    mv_ns = lm_steps(o, n, &self, mv_step);
    mv_nj = lm_jumps(o, n, &self, mv_jump, MV_MAX_JUMPS);
}

static void on_ctl(lv_event_t * e) {
    int a = (int)(intptr_t)lv_event_get_user_data(e);
    if (sel < 0 || sel >= edit.count) return;
    layout_tile_t * t = &edit.tiles[sel];
    if (a >= ACT_JUMP) {
        int k = a - ACT_JUMP;
        if (k < 0 || k >= mv_nj) return;
        t->col = mv_jump[k].col; t->row = mv_jump[k].row;
    } else if (a >= ACT_STEP) {
        int d = a - ACT_STEP, k = 0;
        while (k < mv_ns && mv_step[k].dir != d) k++;
        if (k == mv_ns) return;
        t->col = mv_step[k].col; t->row = mv_step[k].row;
    } else if (a >= ACT_GROW && a < ACT_SHRINK) {
        if (!grow_ok(a)) return;
        if (a == D_RIGHT) t->w++;
        else if (a == D_LEFT) { t->col--; t->w++; }
        else if (a == D_BOTTOM) t->h++;
        else { t->row--; t->h++; }
    } else {
        int d = a - ACT_SHRINK;
        if (!shrink_ok(d)) return;
        if (d == D_RIGHT) t->w--;
        else if (d == D_LEFT) { t->col++; t->w--; }
        else if (d == D_BOTTOM) t->h--;
        else { t->row++; t->h--; }
    }
    place_rect(sel);
    update_sel_label();
}

static void ctl_clear(void) {
    for (int i = 0; i < n_ctl; i++) if (ctl_obj[i]) lv_obj_del(ctl_obj[i]);
    n_ctl = 0;
}
static void ctl_push(lv_obj_t * o) {
    if (n_ctl < (int)(sizeof ctl_obj / sizeof ctl_obj[0])) ctl_obj[n_ctl++] = o; else lv_obj_del(o);
}
static void ctl_add(int cx, int cy, int plus, int act) {
    ctl_push(le_round_btn(modal, cx, cy, plus, on_ctl, (void *)(intptr_t)act));
}
/* A touch target over x,y,w,h with a blue icon in the middle. */
static void ctl_target(int x, int y, int w, int h, const char * symbol, int act) {
    ctl_push(le_target(modal, x, y, w, h, on_ctl, (void *)(intptr_t)act));
    ctl_push(le_round_icon(modal, x + w / 2, y + h / 2, symbol, NULL, NULL));
}

/* The buttons of the selected tile.
 * Formaat: a + in every free neighbour strip and a - inside the tile at every edge that can move in.
 * Verplaats: an arrow in the cell of every step, a place icon on every jump tile; or a note when there is
 * nowhere to go. */
static void ctl_rebuild(void) {
    ctl_clear();
    move_options();
    if (sel < 0 || sel >= edit.count || !rects[sel]) {
        for (int k = 0; k < edit.count; k++)
            if (rects[k] && lv_obj_get_child(rects[k], 0)) lv_obj_align(lv_obj_get_child(rects[k], 0), LV_ALIGN_TOP_LEFT, 2, 0);
        return;
    }
    const layout_tile_t * t = &edit.tiles[sel];
    const int tx = g_cx0 + t->col * CELL_W + 3, ty = g_cy0 + t->row * CELL_H + 3;
    const int tw = t->w * CELL_W - 6, th = t->h * CELL_H - 6;
    int cx, cy;
    if (ed_mode == MODE_RESIZE) {
        for (int d = 0; d < 4; d++) {
            if (grow_ok(d))   { le_plus_pos(&G, d, tx, ty, tw, th, &cx, &cy); ctl_add(cx, cy, 1, ACT_GROW + d); }
        }
        for (int d = 0; d < 4; d++) {
            if (shrink_ok(d)) { le_minus_pos(d, tx, ty, tw, th, &cx, &cy);    ctl_add(cx, cy, 0, ACT_SHRINK + d); }
        }
    } else {
        for (int i = 0; i < mv_ns; i++) {              /* the cell the tile moves into is the touch target */
            int d = mv_step[i].dir;
            int x = tx - 3, y = ty - 3, w = tw + 6, h = th + 6;   /* the tile's own cells */
            const char * sym;
            if (d == LM_RIGHT)       { x += w;        w = CELL_W; sym = LV_SYMBOL_RIGHT; }
            else if (d == LM_LEFT)   { x -= CELL_W;   w = CELL_W; sym = LV_SYMBOL_LEFT; }
            else if (d == LM_BOTTOM) { y += h;        h = CELL_H; sym = LV_SYMBOL_DOWN; }
            else                     { y -= CELL_H;   h = CELL_H; sym = LV_SYMBOL_UP; }
            ctl_target(x, y, w, h, sym, ACT_STEP + d);
        }
        for (int k = 0; k < mv_nj; k++)                 /* a jump tile is the whole tile at the new place */
            ctl_target(g_cx0 + mv_jump[k].col * CELL_W + 3, g_cy0 + mv_jump[k].row * CELL_H + 3, tw, th, LV_SYMBOL_DOWNLOAD, ACT_JUMP + k);
        if (mv_ns + mv_nj == 0)
            ctl_push(le_banner(modal, tr("Verklein of verwijder eerst een tegel om ruimte te maken",
                                         "Make a tile smaller or delete one to make room")));
    }
    /* a thin tile (one row) has no room for its name next to a - at the left edge */
    for (int k = 0; k < edit.count; k++) {
        if (!rects[k]) continue;
        lv_obj_t * l = lv_obj_get_child(rects[k], 0);
        if (l) lv_obj_align(l, LV_ALIGN_TOP_LEFT, (k == sel && ed_mode == MODE_RESIZE && th < 2 * CELL_H && shrink_ok(D_LEFT)) ? le_ctl_d() + 8 : 2, 0);
    }
}

/* The dashed outline of every growth the selected tile can make (Formaat), or of every place it can go
 * (Verplaats; the part inside the tile itself is left out). */
static void fx_draw(lv_event_t * e) {
    lv_draw_ctx_t * dc = lv_event_get_draw_ctx(e);
    if (sel < 0 || sel >= edit.count || !rects[sel]) return;
    const layout_tile_t * t = &edit.tiles[sel];
    float X = g_cx0 + t->col * CELL_W + 3, Y = g_cy0 + t->row * CELL_H + 3;
    float W = t->w * CELL_W - 6, H = t->h * CELL_H - 6;
    if (ed_mode == MODE_RESIZE) {
        for (int d = 0; d < 4; d++) if (grow_ok(d)) le_draw_grow_outline(dc, &G, d, X, Y, W, H);
    } else {
        lv_area_t hide = { (lv_coord_t)X, (lv_coord_t)Y, (lv_coord_t)(X + W), (lv_coord_t)(Y + H) };
        for (int i = 0; i < mv_ns; i++)
            le_draw_dashed_rect(dc, g_cx0 + mv_step[i].col * CELL_W + 3, g_cy0 + mv_step[i].row * CELL_H + 3, W, H, &hide);
        for (int k = 0; k < mv_nj; k++)
            le_draw_dashed_rect(dc, g_cx0 + mv_jump[k].col * CELL_W + 3, g_cy0 + mv_jump[k].row * CELL_H + 3, W, H, NULL);
    }
}

/* ---- insert palette ("+ Tegel") --------------------------------------- */

/* Insert a tile of `type` at the picked size: drop it in the first free hole;
 * if the grid is full, place it top-left and push the rest down (re-pack). */
static void do_insert(int type, int w, int h) {
    if (w > LAYOUT_COLS) w = LAYOUT_COLS;
    if (h > LAYOUT_ROWS) h = LAYOUT_ROWS;

    /* If this tile type already exists on this page as hidden, resurrect it! */
    for (int k = 0; k < edit.count; k++) {
        if (edit.tiles[k].page == edit_page && edit.tiles[k].type == type && !edit.tiles[k].visible) {
            int c, r;
            layout_t s = edit;
            s.tiles[k].w = w;
            s.tiles[k].h = h;
            s.tiles[k].visible = 1;
            if (find_free_cell(k, w, h, &c, &r)) {
                s.tiles[k].col = c;
                s.tiles[k].row = r;
            } else {
                s.tiles[k].col = 0;
                s.tiles[k].row = 0;
                if (!layout_reflow_push(&s, k)) {
                    ed_msg(tr("Geen ruimte - kies een kleinere grootte of verberg iets", "No room - pick smaller size or hide something"));
                    return;
                }
            }
            edit = s;
            build_canvas_rects();
            select_tile(k);
            return;
        }
    }

    if (edit.count >= LAYOUT_MAX_TILES) { ed_msg(tr("Maximum bereikt", "Maximum reached")); return; }
    int i = edit.count;
    int c, r;
    g_bind[i][0] = 0;                          /* a new tile: no app (on_app_pick sets one) */
    rot_set(i, NULL);
    if (find_free_cell(-1, w, h, &c, &r)) {
        edit.tiles[i] = (layout_tile_t){ .type = type, .page = edit_page, .col = c, .row = r,
                                         .w = w, .h = h, .visible = 1, .slot = -1 };
        edit.count++;
    } else {
        layout_t s = edit;
        s.tiles[i] = (layout_tile_t){ .type = type, .page = edit_page, .col = 0, .row = 0,
                                      .w = w, .h = h, .visible = 1, .slot = -1 };
        s.count++;
        if (!layout_reflow_push(&s, i)) {
            ed_msg(tr("Geen ruimte - kies een kleinere tegel of verberg er een", "No room - pick a smaller tile or hide one"));
            return;
        }
        edit = s;
    }
    build_canvas_rects();
    select_tile(i);
}

/* "Passend": the usual size (3x2) or what the type needs if that is more (Energiestroom 3x3,
 * Weer 4x2), at the first free place. No free place that size: the type's smallest size.
 * Not even that: as a fixed size, the other tiles move up for it (or "no room"). */
static void do_insert_fit(int type) {
    int mw, mh, c, r;
    layout_type_min(type, &mw, &mh);
    if (mw < 1) mw = 1;
    if (mh < 1) mh = 1;
    int w = mw > 3 ? mw : 3, h = mh > 2 ? mh : 2;
    if (find_free_cell(-1, w, h, &c, &r)) { do_insert(type, w, h); return; }
    do_insert(type, mw, mh);
}

static void close_chooser(void) {
    replace_idx = -1;
    if (chooser) { lv_obj_del(chooser); chooser = NULL; type_grid = NULL; }
}

static void on_type_pick(lv_event_t * e);   /* fwd */
static void on_app_pick(lv_event_t * e);    /* fwd */
static char g_pick_ids[MAX_INSTALLED_INTEGRATIONS][INTEG_ID_MAX + 8];   /* the app buttons' ids */
static int  g_pick_n;

/* (Re)fill the palette's type list with the types that aren't already placed
 * AND whose content fits the currently-picked size (pick_w x pick_h). */
static void populate_types(void) {
    if (!type_grid) return;
    lv_obj_clean(type_grid);
    int added = 0;
    int cur_w = (replace_idx >= 0) ? edit.tiles[replace_idx].w : pick_w;
    int cur_h = (replace_idx >= 0) ? edit.tiles[replace_idx].h : pick_h;
    const int * pal = edit_page >= 1 ? PALETTE_P2 : PALETTE;
    int npal = edit_page >= 1 ? N_PALETTE_P2 : N_PALETTE;
    int slots_here = 0;                      /* visible slot tiles on this page */
    for (int k = 0; k < edit.count; k++)
        if (edit.tiles[k].type == LT_SLOT && edit.tiles[k].visible &&
            edit.tiles[k].page == edit_page && k != replace_idx) slots_here++;
    int slots_max = edit_page == 0 ? TILE_SLOT_HOME_N : edit_page == 1 ? TILE_SLOT_P1_N : TILE_SLOT_P3_N;
    /* A-Z by the name shown (in the current language), so a type such as
     * "Thermostaat (rond)" is found next to "Thermostaat" instead of far down
     * an unsorted list that needs scrolling. */
    int sorted[N_PALETTE];
    for (int p = 0; p < npal; p++) {
        int k = p;
        while (k > 0 && strcasecmp(layout_type_name(sorted[k - 1]), layout_type_name(pal[p])) > 0) {
            sorted[k] = sorted[k - 1];
            k--;
        }
        sorted[k] = pal[p];
    }
    for (int p = 0; p < npal; p++) {
        int type = sorted[p];
        int visible_any = 0;       /* every type but the slot is ONE object on the home screen */
        int hidden_on_page = 0;
        for (int k = 0; k < edit.count; k++) {
            if (replace_idx >= 0 && k == replace_idx) continue;
            if (edit.tiles[k].type != type) continue;
            if (edit.tiles[k].visible) visible_any = 1;
            else if (edit.tiles[k].page == edit_page) hidden_on_page = 1;
        }
        if (visible_any && type != LT_SLOT) continue;
        int cam = cam_of_tile(type);         /* camera 2..4: the ones in use, and the next one */
#ifndef WASM_BUILD                       /* the browser does not know the camera settings: it offers all four */
        if (cam > 0 && !cam_configured(cam) && !cam_configured(cam - 1)) continue;
#endif
        if (type == LT_SLOT && slots_here >= slots_max) continue;   /* home 4, pages 2 and 3 12 each */

        int mw, mh; layout_type_min(type, &mw, &mh);
        if (cur_w && (cur_w < mw || cur_h < mh)) continue;   /* too small for this content (Passend: every type) */
        lv_obj_t * b = lv_btn_create(type_grid);
        lv_obj_set_size(b, SCR_W * 72 / 100 / 3 - 18, 52);
        lv_obj_set_style_bg_color(b, lv_color_hex(TYPE_COL[type % LT_COUNT]), 0);
        lv_obj_add_event_cb(b, on_type_pick, LV_EVENT_CLICKED, (void *)(intptr_t)type);
        lv_obj_t * l = lv_label_create(b);
        if (hidden_on_page) {
            lv_label_set_text_fmt(l, "%s  %s", layout_type_name(type), tr("(verborgen)", "(hidden)"));
        } else {
            lv_label_set_text(l, layout_type_name(type));
        }
        lv_obj_set_style_text_color(l, lv_color_hex(0x0a121e), 0);
        lv_obj_center(l);
        added++;
    }
    /* #57: the installed Marketplace apps, by name, as a ready-bound Integratie tile, wherever
     * an Integratie tile may be added (room for another slot on this page, size fits). */
    g_pick_n = 0;
    int slot_ok = slots_here < slots_max;
    for (int p = 0; p < npal && slot_ok; p++) if (pal[p] == LT_SLOT) slot_ok = 2;
    int smw, smh; layout_type_min(LT_SLOT, &smw, &smh);
    if (slot_ok == 2 && (!cur_w || (cur_w >= smw && cur_h >= smh))) {
        int order[MAX_INSTALLED_INTEGRATIONS];
        int ni = tile_slots_integration_sorted(order, MAX_INSTALLED_INTEGRATIONS);
        for (int k = 0; k < ni && g_pick_n < MAX_INSTALLED_INTEGRATIONS; k++) {
            const integration_meta_t * m = tile_slots_integration_at(order[k]);
            if (!m || !m->id[0]) continue;
            if (g_pick_n == 0) {
                /* The apps as a group of their own under the A-Z types, with a heading
                 * on a line of its own (full width breaks the wrapping row). */
                lv_obj_t * h = lv_label_create(type_grid);
                lv_obj_set_width(h, LV_PCT(100));
                lv_label_set_text(h, tr("Marketplace-apps", "Marketplace apps"));
                lv_obj_set_style_text_color(h, lv_color_hex(0xccddee), 0);
                lv_obj_set_style_pad_top(h, added ? 8 : 0, 0);
            }
            snprintf(g_pick_ids[g_pick_n], sizeof g_pick_ids[0], "%s", m->id);
            lv_obj_t * b = lv_btn_create(type_grid);
            lv_obj_set_size(b, SCR_W * 72 / 100 / 3 - 18, 52);
            lv_obj_set_style_bg_color(b, lv_color_hex(TYPE_COL[LT_SLOT]), 0);
            lv_obj_add_event_cb(b, on_app_pick, LV_EVENT_CLICKED, (void *)(intptr_t)g_pick_n);
            lv_obj_t * l = lv_label_create(b);
            lv_label_set_text(l, tile_slots_integration_name(m));
            lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
            lv_obj_set_width(l, SCR_W * 72 / 100 / 3 - 30);
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_set_style_text_color(l, lv_color_hex(0x0a121e), 0);
            lv_obj_center(l);
            g_pick_n++;
            added++;
        }
    }
    if (!added) {
        lv_obj_t * l = lv_label_create(type_grid);
        lv_label_set_text(l, tr("Geen types passen in deze grootte", "No types fit this size"));
        lv_obj_set_style_text_color(l, lv_color_hex(0xccddee), 0);
    }
}

static void on_size_pick(lv_event_t * e) {
    int s = (int)(intptr_t)lv_event_get_user_data(e);
    pick_w = SIZES[s].w; pick_h = SIZES[s].h;
    for (int k = 0; k < N_SIZES; k++)
        lv_obj_set_style_border_width(size_btns[k], k == s ? 3 : 0, 0);
    populate_types();   /* the eligible type list depends on the picked size */
}
static void on_type_pick(lv_event_t * e) {
    int type = (int)(intptr_t)lv_event_get_user_data(e);
    if (replace_idx >= 0 && replace_idx < edit.count) {
        int i = replace_idx;
        close_chooser();
        edit.tiles[i].type = type;
        g_bind[i][0] = 0;                      /* an empty Integratie tile, or no slot at all */
        rot_set(i, NULL);
        build_canvas_rects();
        select_tile(i);
        return;
    }
    close_chooser();
    if (!pick_w) do_insert_fit(type); else do_insert(type, pick_w, pick_h);
}
/* #57: an app from "+ Tegel": an Integratie tile already bound to it (or, when changing the
 * type of the selected tile, that tile becomes one). */
static void on_app_pick(lv_event_t * e) {
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    if (k < 0 || k >= g_pick_n) return;
    char id[INTEG_ID_MAX + 8];
    snprintf(id, sizeof id, "%s", g_pick_ids[k]);
    if (replace_idx >= 0 && replace_idx < edit.count) {
        int i = replace_idx;
        close_chooser();
        edit.tiles[i].type = LT_SLOT;
        snprintf(g_bind[i], sizeof g_bind[i], "%s", id);
        build_canvas_rects();
        select_tile(i);
        return;
    }
    close_chooser();
    select_tile(-1);                           /* after the insert, the selection is the new tile */
    if (!pick_w) do_insert_fit(LT_SLOT); else do_insert(LT_SLOT, pick_w, pick_h);
    if (sel >= 0 && sel < edit.count && edit.tiles[sel].type == LT_SLOT) {
        int i = sel;
        snprintf(g_bind[i], sizeof g_bind[i], "%s", id);
        build_canvas_rects();                  /* the label shows the app now */
        select_tile(i);
    }
}
static void on_chooser_close(lv_event_t * e) { (void)e; close_chooser(); }

static void on_add(lv_event_t * e);   /* fwd */
/* "Type wijzigen": the list of types for the selected tile, at its size (an Integratie tile on page 2
 * can become Energiestroom). The button was lost with the editor rework (#108); the list and its
 * handling (replace_idx) were still there. */
static void on_change_type(lv_event_t * e) {
    (void)e;
    if (sel < 0 || sel >= edit.count || chooser) return;
    replace_idx = sel;
    on_add(NULL);
}

static void on_add(lv_event_t * e) {
    (void)e;
    if (chooser) return;
    if (replace_idx < 0 && edit.count >= LAYOUT_MAX_TILES) { ed_msg(tr("Maximum bereikt", "Maximum reached")); return; }

    chooser = lv_obj_create(modal);
    lv_obj_set_size(chooser, SCR_W * 72 / 100, SCR_H * 84 / 100);
    lv_obj_center(chooser);
    lv_obj_set_style_bg_color(chooser, lv_color_hex(0x16263a), 0);
    lv_obj_set_style_border_color(chooser, lv_color_hex(0x33506e), 0);
    lv_obj_set_style_border_width(chooser, 2, 0);
    lv_obj_set_style_radius(chooser, 12, 0);
    lv_obj_set_style_pad_all(chooser, 12, 0);
    lv_obj_set_flex_flow(chooser, LV_FLEX_FLOW_COLUMN);

    lv_obj_t * title = lv_label_create(chooser);
    if (replace_idx >= 0)
        lv_label_set_text(title, tr("Kies nieuw type voor de geselecteerde tegel", "Pick new type for selected tile"));
    else
        lv_label_set_text(title, tr("Tegel toevoegen  -  kies een type", "Add tile  -  pick a type"));
    lv_obj_set_style_text_color(title, lv_color_hex(0xeaf2ff), 0);
    lv_obj_set_style_text_font(title, SF(14), 0);

    /* size row (only when adding, not when replacing type) */
    if (replace_idx < 0) {
        pick_w = 0; pick_h = 0;                 /* Passend */
        lv_obj_t * srow = lv_obj_create(chooser);
        lv_obj_set_width(srow, LV_PCT(100));
        lv_obj_set_height(srow, 70);
        lv_obj_set_style_bg_opa(srow, 0, 0);
        lv_obj_set_style_border_width(srow, 0, 0);
        lv_obj_set_style_pad_all(srow, 2, 0);
        lv_obj_clear_flag(srow, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_flow(srow, LV_FLEX_FLOW_ROW);
        for (int s = 0; s < N_SIZES; s++) {
            lv_obj_t * b = lv_btn_create(srow);
            size_btns[s] = b;
            lv_obj_set_flex_grow(b, 1);
            lv_obj_set_height(b, 58);
            lv_obj_set_style_bg_color(b, lv_color_hex(0x2a4060), 0);
            lv_obj_set_style_border_color(b, lv_color_hex(0xffffff), 0);
            lv_obj_set_style_border_width(b, (SIZES[s].w == pick_w && SIZES[s].h == pick_h) ? 3 : 0, 0);
            lv_obj_add_event_cb(b, on_size_pick, LV_EVENT_CLICKED, (void *)(intptr_t)s);
            lv_obj_t * l = lv_label_create(b);
            lv_label_set_text(l, tr(SIZES[s].name, SIZES[s].name_en));
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_center(l);
        }
    }

    /* type grid (wraps; scrolls if it overflows) — filled by populate_types(),
     * which re-runs whenever the picked size changes. */
    type_grid = lv_obj_create(chooser);
    lv_obj_set_width(type_grid, LV_PCT(100));
    lv_obj_set_flex_grow(type_grid, 1);
    lv_obj_set_style_bg_opa(type_grid, 0, 0);
    lv_obj_set_style_border_width(type_grid, 0, 0);
    lv_obj_set_style_pad_all(type_grid, 2, 0);
    lv_obj_set_flex_flow(type_grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_scrollbar_mode(type_grid, LV_SCROLLBAR_MODE_AUTO); /* a bar whenever the list is longer than the window */
    lv_obj_set_scroll_dir(type_grid, LV_DIR_VER);                 /* up and down only: no empty sideways bar */
    populate_types();

    lv_obj_t * close = lv_btn_create(chooser);
    lv_obj_set_width(close, LV_PCT(100));
    lv_obj_set_height(close, 46);
    lv_obj_set_style_bg_color(close, lv_color_hex(0x444444), 0);
    lv_obj_add_event_cb(close, on_chooser_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t * cl = lv_label_create(close);
    lv_label_set_text(cl, tr("Annuleer", "Cancel"));
    lv_obj_center(cl);
}

/* Remove tile `i` entirely (not just hide it): frees its grid cell AND its type,
 * so a smaller tile of any type can be added in its place. Keeps the parallel
 * edit.tiles[]/rects[] arrays in sync by compacting both. */
static void delete_tile(int i) {
    if (i < 0 || i >= edit.count) return;
    if (rects[i]) { lv_obj_del(rects[i]); rects[i] = NULL; }
    rot_set(i, NULL);
    for (int k = i; k < edit.count - 1; k++) {
        edit.tiles[k] = edit.tiles[k + 1];
        memcpy(g_bind[k], g_bind[k + 1], sizeof g_bind[k]);    /* the app moves with its tile */
        g_rot[k] = g_rot[k + 1];                               /* and so does its rotation */
        rects[k] = rects[k + 1];
        if (rects[k]) lv_obj_set_user_data(rects[k], (void *)(intptr_t)k);  /* fix stored index */
    }
    edit.count--;
    rects[edit.count] = NULL;
    g_rot[edit.count] = NULL;                  /* (moved down, not freed) */
    sel = -1;
    update_sel_label();
}

static void restart_now(void) { ui_request_restart(); }   /* after the note "Indeling wordt toegepast" is up */

static void on_reset(lv_event_t * e) {
    (void)e;
    /* Recover a messy layout straight from the GUI: restore the built-in default
     * AND apply it. Just resetting the working copy (the old behaviour) left a
     * bad SAVED layout active on home unless the user also remembered to Opslaan,
     * so a wedged layout looked unfixable (BUG 6). Persist defaults to the active
     * preset, switch home back to the stock (non-custom) arrangement, and restart
     * so home boots clean — the same apply path on_save uses. */
    screen_dim_layout_editor_commit();            /* one editing session: the dim edits go along */
    layout_reset_default();                       /* g_layout = built-in default */
    layout_save_named(settings.active_layout);    /* persist defaults to active preset */
    settings_save();
    fprintf(stderr, "[layout] reset to default — restarting UI\n");
    le_apply_then(modal, tr("Indeling wordt toegepast", "Applying the layout"), restart_now);   /* ui_launcher.sh respawns; home is clean */
}

/* ---- preset manager ("Indelingen") ------------------------------------ */
static char g_preset_names[LAYOUT_MAX_PRESETS][LAYOUT_NAME_MAX];  /* row idx → name */
static int  g_preset_count;
static void preset_mgr_refresh(void);

/* Mirror layout.c's filename sanitiser so active_layout matches on-disk names
 * (alnum/-/_ kept, spaces→'_'); used when storing the active preset name. */
static void name_sanitize(const char * in, char * out, int outsz) {
    int o = 0;
    if (in)
        for (const char * p = in; *p && o < outsz - 1; p++) {
            char c = *p; if (c == ' ') c = '_';
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '-' || c == '_') out[o++] = c;
        }
    out[o] = 0;
}

static void name_close(void) { if (name_modal) { lv_obj_del(name_modal); name_modal = NULL; name_ta = NULL; } }
static void on_name_cancel(lv_event_t * e) { (void)e; name_close(); }
static void on_name_ok(lv_event_t * e) {
    (void)e;
    char nm[LAYOUT_NAME_MAX] = "";
    if (name_ta) name_sanitize(lv_textarea_get_text(name_ta), nm, sizeof nm);
    if (!nm[0]) return;                 /* need a usable name */
    g_layout = edit;
    bind_apply(&edit);                  /* becomes the active layout: its tiles' apps too */
    layout_save_named(nm);
    snprintf(settings.active_layout, sizeof settings.active_layout, "%s", nm);
    settings_save();
    name_close();
    preset_mgr_refresh();
}
static void open_name_modal(lv_event_t * e) {
    (void)e;
    if (name_modal) return;
    name_modal = lv_obj_create(modal);
    lv_obj_set_size(name_modal, SCR_W, SCR_H);
    lv_obj_set_pos(name_modal, 0, 0);
    lv_obj_set_style_bg_color(name_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(name_modal, LV_OPA_70, 0);
    lv_obj_set_style_border_width(name_modal, 0, 0);
    lv_obj_clear_flag(name_modal, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * card = lv_obj_create(name_modal);
    lv_obj_set_size(card, SCR_W * 70 / 100, SCR_H - 60);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(card, settings.home_light_mode ? 1 : 0, 0);
    lv_obj_set_style_radius(card, 12, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * t = lv_label_create(card);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(18), 0);
    lv_label_set_text(t, tr("Naam van de indeling", "Layout name"));
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 6, 6);

    name_ta = lv_textarea_create(card);
    lv_textarea_set_one_line(name_ta, true);
    lv_textarea_set_placeholder_text(name_ta, tr("bv. Dag, Nacht, Gasten", "e.g. Day, Night, Guests"));
    lv_obj_set_width(name_ta, SCR_W * 70 / 100 - 40);
    lv_obj_align(name_ta, LV_ALIGN_TOP_MID, 0, 40);

    lv_obj_t * ok = lv_btn_create(card);
    lv_obj_set_size(ok, SX(130), SY(42));
    lv_obj_align(ok, LV_ALIGN_TOP_RIGHT, SX(-6), SY(90));
    lv_obj_set_style_bg_color(ok, lv_color_hex(0x2e6e3a), 0);
    lv_obj_add_event_cb(ok, on_name_ok, LV_EVENT_CLICKED, NULL);
    lv_obj_t * okl = lv_label_create(ok); lv_label_set_text(okl, tr("Opslaan", "Save")); lv_obj_center(okl);

    lv_obj_t * ca = lv_btn_create(card);
    lv_obj_set_size(ca, SX(130), SY(42));
    lv_obj_align(ca, LV_ALIGN_TOP_LEFT, SX(6), SY(90));
    lv_obj_set_style_bg_color(ca, lv_color_hex(0x444444), 0);
    lv_obj_add_event_cb(ca, on_name_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_t * cal = lv_label_create(ca); lv_label_set_text(cal, tr("Annuleer", "Cancel")); lv_obj_center(cal);

    lv_obj_t * kb = lv_keyboard_create(card);
    lv_obj_set_size(kb, SCR_W * 70 / 100 - 20, SCR_H / 2 - 30);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_keyboard_set_textarea(kb, name_ta);
}

static void preset_mgr_close(void) {
    if (preset_mgr) { lv_obj_del(preset_mgr); preset_mgr = NULL; preset_list = NULL; }
}
static void on_preset_close(lv_event_t * e) { (void)e; preset_mgr_close(); }
static void on_save_as(lv_event_t * e) { open_name_modal(e); }

/* "Bewerk" — load the preset into the editor's working copy to change it.
 * Sets it as the active (Opslaan target) but does NOT apply to home yet. */
static void on_preset_load(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);     /* -1 = Standaard */
    const char * name = (idx < 0) ? "" : g_preset_names[idx];
    snprintf(settings.active_layout, sizeof settings.active_layout, "%s", name);
    layout_load_named(name);          /* → g_layout */
    preset_mgr_close();
    show_impl(0);                     /* re-open the editor on the loaded layout */
}
/* "Startscherm" — make this preset the one shown on home, right now: persist it
 * as the active layout, enable custom layout, and restart so home boots from it.
 * No edit/save round-trip. */
static void on_preset_apply(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);     /* -1 = Standaard */
    screen_dim_layout_editor_commit();  /* one editing session: the dim edits go along */
    const char * name = (idx < 0) ? "" : g_preset_names[idx];
    snprintf(settings.active_layout, sizeof settings.active_layout, "%s", name);
    settings_save();
    fprintf(stderr, "[layout] preset '%s' set as home — restarting UI\n",
            name[0] ? name : "(standaard)");
    le_apply_then(modal, tr("Indeling wordt toegepast", "Applying the layout"), restart_now);   /* ui_launcher.sh respawns; home loads this preset */
}
static void on_preset_delete(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= g_preset_count) return;
    layout_delete_preset(g_preset_names[idx]);
    if (strcmp(settings.active_layout, g_preset_names[idx]) == 0)
        settings.active_layout[0] = 0;   /* deleted the active one → back to default */
    preset_mgr_refresh();
}

static void row_btn(lv_obj_t * parent, const char * txt, uint32_t col,
                    lv_event_cb_t cb, int idx, int w) {
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_size(b, w, 40);
    lv_obj_set_style_bg_color(b, lv_color_hex(col), 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)idx);
    lv_obj_t * l = lv_label_create(b); lv_label_set_text(l, txt); lv_obj_center(l);
}

/* One preset row: name (+ ✓ if it's the active/home one) and the three actions —
 * Startscherm (show on home now), Bewerk (edit), Verwijder (delete, named only). */
static void preset_row(const char * name, int idx, int deletable) {
    lv_obj_t * row = lv_obj_create(preset_list);
    lv_obj_set_size(row, LV_PCT(100), 52);
    lv_obj_set_style_bg_opa(row, 0, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_pad_all(row, 4, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    int active = (strcmp(settings.active_layout, idx < 0 ? "" : name) == 0);
    lv_obj_t * l = lv_label_create(row);
    lv_obj_set_style_text_color(l, lv_color_hex(active ? 0x66dd88 : 0xccddee), 0);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_label_set_text_fmt(l, "%s%s", active ? LV_SYMBOL_OK " " : "",
                          (idx < 0) ? tr("Standaard", "Default") : name);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 4, 0);

    /* right-aligned button cluster (flex so widths/gaps just work) */
    lv_obj_t * btns = lv_obj_create(row);
    lv_obj_set_size(btns, LV_SIZE_CONTENT, 44);
    lv_obj_align(btns, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_bg_opa(btns, 0, 0);
    lv_obj_set_style_border_width(btns, 0, 0);
    lv_obj_set_style_pad_all(btns, 0, 0);
    lv_obj_set_style_pad_column(btns, 6, 0);
    lv_obj_clear_flag(btns, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(btns, LV_FLEX_FLOW_ROW);

    row_btn(btns, tr("Startscherm", "Home"), 0x2e6e3a, on_preset_apply, idx, 130);  /* show on home now */
    row_btn(btns, tr("Bewerk", "Edit"),      0x2a4060, on_preset_load,  idx, 88);   /* edit in editor   */
    if (deletable)
        row_btn(btns, tr("Verwijderen", "Remove"), 0x6e2e2e, on_preset_delete, idx, 120);
}

static void preset_mgr_refresh(void) {
    if (!preset_list) return;
    lv_obj_clean(preset_list);
    preset_row("", -1, 0);            /* the built-in default file */
    g_preset_count = layout_list_presets(g_preset_names, LAYOUT_MAX_PRESETS);
    for (int i = 0; i < g_preset_count; i++) preset_row(g_preset_names[i], i, 1);
}

static void open_preset_mgr(lv_event_t * e) {
    (void)e;
    if (preset_mgr) return;
    preset_mgr = lv_obj_create(modal);
    lv_obj_set_size(preset_mgr, SCR_W * 76 / 100, SCR_H * 84 / 100);
    lv_obj_center(preset_mgr);
    lv_obj_set_style_bg_color(preset_mgr, lv_color_hex(0x16263a), 0);
    lv_obj_set_style_border_color(preset_mgr, lv_color_hex(0x33506e), 0);
    lv_obj_set_style_border_width(preset_mgr, 2, 0);
    lv_obj_set_style_radius(preset_mgr, 12, 0);
    lv_obj_set_style_pad_all(preset_mgr, 12, 0);
    lv_obj_set_flex_flow(preset_mgr, LV_FLEX_FLOW_COLUMN);

    lv_obj_t * title = lv_label_create(preset_mgr);
    lv_obj_set_style_text_color(title, lv_color_hex(0xeaf2ff), 0);
    lv_obj_set_style_text_font(title, SF(18), 0);
    lv_label_set_text(title, tr("Indelingen  -  Startscherm = tonen op home, Bewerk = aanpassen", "Layouts  -  Home = show on home, Edit = change"));

    preset_list = lv_obj_create(preset_mgr);
    lv_obj_set_width(preset_list, LV_PCT(100));
    lv_obj_set_flex_grow(preset_list, 1);
    lv_obj_set_style_bg_opa(preset_list, 0, 0);
    lv_obj_set_style_border_width(preset_list, 0, 0);
    lv_obj_set_style_pad_all(preset_list, 2, 0);
    lv_obj_set_flex_flow(preset_list, LV_FLEX_FLOW_COLUMN);
    preset_mgr_refresh();

    /* Layout actions: copy page-0 shape onto page 2, and reset to default. */
    lv_obj_t * actions = lv_obj_create(preset_mgr);
    lv_obj_set_width(actions, LV_PCT(100));
    lv_obj_set_height(actions, 50);
    lv_obj_set_style_bg_opa(actions, 0, 0);
    lv_obj_set_style_border_width(actions, 0, 0);
    lv_obj_set_style_pad_all(actions, 2, 0);
    lv_obj_clear_flag(actions, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(actions, 6, 0);

    lv_obj_t * cp = lv_btn_create(actions);
    lv_obj_set_flex_grow(cp, 1); lv_obj_set_height(cp, 44);
    lv_obj_set_style_bg_color(cp, lv_color_hex(0x2e4e6e), 0);
    lv_obj_add_event_cb(cp, on_copy_p2, LV_EVENT_CLICKED, NULL);
    lv_obj_t * cpl = lv_label_create(cp); lv_label_set_text(cpl, tr("Kopieer pagina 1 -> 2", "Copy page 1 -> 2")); lv_obj_center(cpl);

    lv_obj_t * rs = lv_btn_create(actions);
    lv_obj_set_width(rs, 150); lv_obj_set_height(rs, 44);
    lv_obj_set_style_bg_color(rs, lv_color_hex(0x665522), 0);
    lv_obj_add_event_cb(rs, on_reset, LV_EVENT_CLICKED, NULL);
    lv_obj_t * rsl = lv_label_create(rs); lv_label_set_text(rsl, tr("Standaard", "Default")); lv_obj_center(rsl);

    lv_obj_t * footer = lv_obj_create(preset_mgr);
    lv_obj_set_width(footer, LV_PCT(100));
    lv_obj_set_height(footer, 50);
    lv_obj_set_style_bg_opa(footer, 0, 0);
    lv_obj_set_style_border_width(footer, 0, 0);
    lv_obj_set_style_pad_all(footer, 2, 0);
    lv_obj_clear_flag(footer, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(footer, LV_FLEX_FLOW_ROW);

    lv_obj_t * saveas = lv_btn_create(footer);
    lv_obj_set_flex_grow(saveas, 1); lv_obj_set_height(saveas, 44);
    lv_obj_set_style_bg_color(saveas, lv_color_hex(0x2e6e3a), 0);
    lv_obj_add_event_cb(saveas, on_save_as, LV_EVENT_CLICKED, NULL);
    lv_obj_t * sl = lv_label_create(saveas); lv_label_set_text(sl, tr("Opslaan als nieuwe...", "Save as new...")); lv_obj_center(sl);

    lv_obj_t * cl = lv_btn_create(footer);
    lv_obj_set_width(cl, 120); lv_obj_set_height(cl, 44);
    lv_obj_set_style_bg_color(cl, lv_color_hex(0x444444), 0);
    lv_obj_add_event_cb(cl, on_preset_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t * cll = lv_label_create(cl); lv_label_set_text(cll, tr("Sluit", "Close")); lv_obj_center(cll);
}
/* ---- page frame: header switch, tabs, close popup ---------------------- */

/* True when the working copy differs from the layout that is in use. */
static int home_diff(void) {
    if (edit.count != g_layout.count) return 1;
    for (int i = 0; i < edit.count; i++) {
        const layout_tile_t * a = &edit.tiles[i], * b = &g_layout.tiles[i];
        if (a->type != b->type || a->page != b->page || a->col != b->col || a->row != b->row ||
            a->w != b->w || a->h != b->h || a->visible != b->visible || a->slot != b->slot) return 1;
    }
    return 0;
}

int screen_layout_editor_changed(void) { return have_copy && home_diff(); }
/* Something changed in this editor or in the dim editor (they are one editing session). */
static int any_changed(void) { return screen_layout_editor_changed() || screen_dim_layout_editor_changed(); }

static void ed_msg(const char * text) {
    if (!modal) return;
    le_set_subtitle(&pg, text);
}

static void destroy_ui(void) {
    /* Close the editor and return to the screen underneath. Deleting `modal` also frees every
     * open sub-modal and button (they are its children); NULL the static handles too so a stale
     * pointer can't block a later re-open or get dereferenced after free. */
    close_chooser();
    if (modal) { lv_obj_del(modal); modal = NULL; }
    for (int i = 0; i < LAYOUT_MAX_TILES; i++) rects[i] = NULL;
    for (int i = 0; i < N_SIZES; i++) size_btns[i] = NULL;
    chooser = type_grid = NULL;
    preset_mgr = preset_list = NULL;
    name_modal = name_ta = NULL;
    close_modal = NULL; fx = NULL; save_btn = NULL; del_btn = NULL; type_btn = NULL;
    mode_btn[0] = mode_btn[1] = NULL;
    for (int i = 0; i < LE_TABS; i++) tab_btn[i] = NULL;
    n_ctl = 0;
    memset(&pg, 0, sizeof pg);
    sel = -1;
}
/* Close for good: the working copies of this editor and of the dim editor are dropped. */
static void on_cancel(lv_event_t * e) {
    (void)e;
    destroy_ui();
    have_copy = 0;
    screen_dim_layout_editor_discard();
}
void screen_layout_editor_close(void) { on_cancel(NULL); }
void screen_layout_editor_discard(void) { have_copy = 0; }
void screen_layout_editor_commit(void) {
    if (!have_copy) return;
    g_layout = edit;
    bind_apply(&edit);                           /* the tiles' apps onto the slots they will show */
    layout_save_named(settings.active_layout);   /* save to the ACTIVE preset */
    settings_save();
}
/* Opslaan saves both layouts and restarts the UI, which takes a few seconds on the Toon: first a note
 * with a spinner ("Indeling wordt toegepast"), so the touch is answered at once, then the real work. */
static void save_now(void) {
    screen_layout_editor_commit();
    screen_dim_layout_editor_commit();           /* one session: the dim layout goes along */
    /* Apply by restarting the UI (ui_launcher.sh respawns us) — same clean path
     * the "Restart UI" tile uses; the new layout is read on boot. */
    fprintf(stderr, "[layout] saved preset '%s' — restarting UI to apply\n",
            settings.active_layout[0] ? settings.active_layout : "(standaard)");
    ui_request_restart();
}
static void on_save(lv_event_t * e) {
    (void)e;
    le_apply_then(modal, tr("Indeling wordt toegepast", "Applying the layout"), save_now);
}

/* The close popup: the X (or the Dimscherm tab) with unsaved changes. */
static void close_popup_del(void) { if (close_modal) { lv_obj_del(close_modal); close_modal = NULL; } }
static void on_close_apply(lv_event_t * e) { (void)e; on_save(NULL); }
static void on_close_continue(lv_event_t * e) { (void)e; close_popup_del(); }
static void on_close_keep_old(lv_event_t * e) {
    (void)e;
    on_cancel(NULL);                             /* the working copies are dropped, nothing is saved */
}
static void show_close_popup(void) {
    if (close_modal || !modal) return;
    close_modal = le_popup(modal, tr("Sluiten zonder toepassen?", "Close without applying?"),
                           tr("Je wijzigingen gaan verloren. De oude indeling blijft.", "Your changes are lost. The old layout stays."),
                           tr("Wijzigingen toepassen", "Apply changes"), on_close_apply,
                           tr("Verder bewerken", "Keep editing"), on_close_continue,
                           tr("Behoud oude indeling", "Keep old layout"), on_close_keep_old);
}
/* The X of the page: close at once when nothing changed, else ask. */
static int on_page_close(void * ud) {
    (void)ud;
    if (close_modal) { on_cancel(NULL); return 1; }   /* a second X while the question is up closes: "Behoud oude indeling" (STYLEGUIDE 9.5) */
    if (!any_changed()) { on_cancel(NULL); return 1; }
    show_close_popup();
    return 1;
}

/* Header trash can: removes the selected tile (grey while no tile is selected). */
static void on_delete_sel(lv_event_t * e) { (void)e; if (sel >= 0) delete_tile(sel); }

/* Verplaats | Formaat (header) */
static void on_mode(lv_event_t * e) {
    int m = (int)(intptr_t)lv_event_get_user_data(e);
    if (sel < 0 || m == ed_mode) return;
    ed_mode = m;
    update_sel_label();
}

/* Bottom row: tabs (pages, then the dim screen), + Tegel, saved layouts */
static void set_edit_page(int p);
static void on_tab(lv_event_t * e) {
    int t = (int)(intptr_t)lv_event_get_user_data(e);
    if (close_modal) return;
    if (t < LAYOUT_PAGES) { if (t != edit_page) set_edit_page(t); return; }
    destroy_ui();                                /* the edits stay: the dim editor is part of the same session */
    screen_dim_layout_editor_switch();
}
static void bot_build(void) {
    lv_obj_t * row = le_bottom_row(modal);
    le_tabs_build(row, tab_btn, on_tab);
    le_bot_btn(row, tr("+ Tegel", "+ Tile"), on_add, NULL);
    lv_obj_t * pr = le_bot_btn(row, tr("Opgeslagen indelingen", "Saved layouts"), open_preset_mgr, NULL);
    lv_obj_set_flex_grow(pr, 1);
}

/* Grid dots, drawn on the page body (no objects). */
static void dots_draw(lv_event_t * e) { le_draw_dots(lv_event_get_draw_ctx(e), &G); }
static void on_bg_click(lv_event_t * e) { (void)e; if (sel >= 0 && !close_modal) select_tile(-1); }

/* Everything that depends on the selection, the mode and the changes: the line under the title,
 * the switch, Opslaan, the trash can, the tabs and the + / - buttons of the selected tile. */
static void update_sel_label(void) {
    if (!modal) return;
    ctl_rebuild();                               /* first: it works out where the tile can go */
    ed_msg(le_hint(sel >= 0, ed_mode, sel >= 0 && ed_mode == MODE_MOVE && mv_ns + mv_nj == 0));
    le_mode_style(mode_btn, sel >= 0, ed_mode);
    le_save_style(save_btn, any_changed());
    le_icon_style(del_btn, sel >= 0, UI_BAD);
    le_header_app_style(type_btn, sel >= 0);
    le_tabs_style(tab_btn, edit_page);
    if (fx) lv_obj_invalidate(fx);
}

/* (Re)build the tile rects for the tiles on the current edit_page. */
static void build_canvas_rects(void) {
    for (int i = 0; i < LAYOUT_MAX_TILES; i++)
        if (rects[i]) { lv_obj_del(rects[i]); rects[i] = NULL; }
    for (int i = 0; i < edit.count; i++) { rects[i] = NULL; create_rect(i); }
    if (fx) lv_obj_move_foreground(fx);
}

/* Show page `p` (0..2) in the editor. */
static void set_edit_page(int p) {
    edit_page = (p >= 0 && p < LAYOUT_PAGES) ? p : 0;
    sel = -1;
    build_canvas_rects();
    update_sel_label();
}

/* Copy the SHAPE of page-0's visible tiles onto page 1 as generic slots (no
 * integrations) — replaces any existing page-1 tiles. The user then assigns an
 * integration per slot. */
static void copy_page0_to_page1(void) {
    int w = 0;                                   /* drop existing page-1 tiles */
    for (int i = 0; i < edit.count; i++)
        if (edit.tiles[i].page != 1) { memcpy(g_bind[w], g_bind[i], sizeof g_bind[w]); g_rot[w] = g_rot[i]; edit.tiles[w++] = edit.tiles[i]; }
        else { free(g_rot[i]); g_rot[i] = NULL; }
    edit.count = w;
    for (int i = w; i < LAYOUT_MAX_TILES; i++) { g_bind[i][0] = 0; g_rot[i] = NULL; }   /* the copies start empty */
    int base = edit.count;
    for (int i = 0; i < base && edit.count < LAYOUT_MAX_TILES; i++) {
        layout_tile_t * s = &edit.tiles[i];
        if (s->page != 0 || !s->visible) continue;
        layout_tile_t t = *s;
        t.page = 1; t.type = LT_SLOT; t.slot = -1; t.visible = 1;
        edit.tiles[edit.count++] = t;
    }
}

/* "Kopieer pagina 1 -> 2": seed page 2 from page 1's shape, then switch to it. */
static void on_copy_p2(lv_event_t * e) {
    (void)e;
    copy_page0_to_page1();
    preset_mgr_close();
    set_edit_page(1);
    ed_msg(tr("Pagina 2 - gekopieerd; wijs integraties toe", "Page 2 - copied; assign integrations"));
}

/* Create-style wrapper so the headless sim (render_one expects a screen) can
 * render the editor. Unused on device. */
lv_obj_t * screen_layout_editor_create(void) {
    lv_obj_t * scr = lv_obj_create(NULL);
    lv_scr_load(scr);
    screen_layout_editor_show();
    return scr;
}

static void show_impl(int keep) {
    if (modal) lv_obj_del(modal);
    modal = NULL; chooser = NULL; type_grid = NULL; sel = -1;
    for (int i = 0; i < LAYOUT_MAX_TILES; i++) rects[i] = NULL;
    for (int i = 0; i < N_SIZES; i++) size_btns[i] = NULL;
    preset_mgr = NULL; preset_list = NULL; name_modal = NULL; name_ta = NULL;
    close_modal = NULL; fx = NULL; save_btn = NULL; del_btn = NULL; type_btn = NULL; n_ctl = 0;
    mode_btn[0] = mode_btn[1] = NULL;
    for (int i = 0; i < LAYOUT_PAGES + 1; i++) tab_btn[i] = NULL;
    edit_page = 0; replace_idx = -1;
    /* Working copy; ensure we have something to edit. */
    if (!(keep && have_copy)) {
        if (g_layout.count == 0) layout_reset_default();
        edit = g_layout;
        bind_load();
        have_copy = 1;
    }

    /* The page frame: title, subtitle, Opslaan and the X. It sits on the display's top layer, so a
     * scrolled screen underneath cannot move it. */
    pg = ui_page_create(tr("Indeling", "Layout"), UI_PAGE_OVERLAY);
    modal = pg.root;
    ui_page_set_on_close(&pg, on_page_close, NULL);
    save_btn = ui_page_add_button_ex(&pg, tr("Opslaan", "Save"), on_save, NULL, UI_PAGE_BTN_ACCENT, 0);
    le_mode_build(&pg, mode_btn, on_mode);
    del_btn = le_header_icon(&pg, 0, LV_SYMBOL_TRASH, on_delete_sel);
    type_btn = le_header_app(&pg, 1, tr("Type", "Type"), tr("wijzigen", "change"), on_change_type);   /* short: the button is narrow on a Toon 1 */
    le_grid_init(&G, &pg);      /* the area between the header and the bottom row */
    lv_obj_add_event_cb(pg.content, dots_draw, LV_EVENT_DRAW_MAIN_END, NULL);
    lv_obj_add_event_cb(pg.content, on_bg_click, LV_EVENT_CLICKED, NULL);

    fx = lv_obj_create(modal);                   /* dashed outlines and the move icon */
    lv_obj_remove_style_all(fx);
    lv_obj_set_size(fx, SCR_W, SCR_H);
    lv_obj_set_pos(fx, 0, 0);
    lv_obj_clear_flag(fx, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(fx, fx_draw, LV_EVENT_DRAW_POST, NULL);

    build_canvas_rects();
    bot_build();
    update_sel_label();
}

/* Open the editor directly on home page `page` (0..2): the edit icon on the
 * home screen's pages 2 and 3. */
void screen_layout_editor_show_page(int page) {
    screen_dim_layout_editor_discard();          /* a new session */
    show_impl(0);
    if (page > 0) set_edit_page(page);
}
void screen_layout_editor_show(void) {
    screen_dim_layout_editor_discard();          /* a new session */
    show_impl(0);
}
/* From the dim editor's tabs: open on home page `page`, with the edits made so far. */
void screen_layout_editor_switch(int page) {
    show_impl(1);
    if (page > 0) set_edit_page(page);
}

#ifdef SIM
/* ---- test hooks for the sim self-test (sim.c, `layouttest`) ----------------------------------------- */
int screen_layout_editor_sim_geo(int * x0, int * y0, int * cw, int * ch) {
    if (!modal) return 0;
    *x0 = G.x0; *y0 = G.y0; *cw = G.cw; *ch = G.ch;
    return 1;
}
/* 0 Verplaats, 1 Formaat, 2 trash, 3 Opslaan, 4..7 tabs, 8 X, 9 the close popup, 10+i the rect of tile i */
lv_obj_t * screen_layout_editor_sim_obj(int which) {
    if (!modal) return NULL;
    if (which >= 10) return which - 10 < LAYOUT_MAX_TILES ? rects[which - 10] : NULL;
    switch (which) {
    case 0: case 1: return mode_btn[which];
    case 2: return del_btn;
    case 3: return save_btn;
    case 4: case 5: case 6: case 7: return tab_btn[which - 4];
    case 8: return pg.close;
    case 9: return close_modal;
    }
    return NULL;
}
lv_obj_t * screen_layout_editor_sim_popup_btn(int i) {
    if (!close_modal) return NULL;
    lv_obj_t * card = lv_obj_get_child(close_modal, 0);
    lv_obj_t * row = card ? lv_obj_get_child(card, 2) : NULL;
    return row ? lv_obj_get_child(row, i) : NULL;
}
const char * screen_layout_editor_sim_subtitle(void) { return modal && pg.subtitle ? lv_label_get_text(pg.subtitle) : ""; }
int screen_layout_editor_sim_tile(int i, int * col, int * row, int * w, int * h) {
    if (!modal || i < 0 || i >= edit.count) return 0;
    *col = edit.tiles[i].col; *row = edit.tiles[i].row; *w = edit.tiles[i].w; *h = edit.tiles[i].h;
    return 1;
}
int screen_layout_editor_sim_count(void) { return modal ? edit.count : -1; }
int screen_layout_editor_sim_page(void) { return modal ? edit_page : -1; }
/* For the simulator: "Type wijzigen" for the selected tile, and a tile's type. */
void screen_layout_editor_sim_change_type(void) { on_change_type(NULL); }
int screen_layout_editor_sim_type(int i) { return modal && i >= 0 && i < edit.count ? edit.tiles[i].type : -1; }
/* For the simulator: open the "+ Tegel" list of the open editor. */
void screen_layout_editor_sim_add(void) { if (modal) on_add(NULL); }
/* For the simulator: pick a type in the open "+ Tegel" list (as a tap on its button). */
void screen_layout_editor_sim_pick(int type) {
    if (!chooser) return;
    lv_event_t e;
    lv_memset_00(&e, sizeof e);
    e.user_data = (void *)(intptr_t)type;
    on_type_pick(&e);
}
#endif
