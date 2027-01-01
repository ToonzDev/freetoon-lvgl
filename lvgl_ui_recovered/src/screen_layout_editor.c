/*
 * screen_layout_editor.c — "Indeling" (home-tile layout) editor.
 *
 * A full page (ui_page overlay: title, Opslaan and the X in the header) that edits a working
 * copy of the grid tiles of the home pages (layout.c). The tabs at the bottom switch page
 * (1..5) or go to the dim screen editor.
 *
 * Select a tile, then pick what you do with it with the Verplaats | Formaat | Inhoud switch in the header
 * (the first two are grey while no tile is selected):
 *   Verplaats  hold the tile, then drag it: the other tiles are pushed out of the way and the grid
 *              re-packs (layout_reflow_push); green = fits, red = no room.
 *   Formaat    a dashed outline with a + shows where the tile grows (only where the cells are free);
 *              a - inside the tile takes the edge cell back (not below the type's minimum).
 *   Inhoud     the grid makes room for a panel with what the tile shows: one thing or several in turn, its app,
 *              its device and colour, or another type of tile (tile_content.c).
 * Opslaan (grey until something changed) writes everything; the UI restarts only when more than the content
 * of tiles changed. The X asks what to
 * do with changes: apply them, go on editing, or keep the old layout.
 */
#include "lvgl/lvgl.h"
#include "screens.h"
#include "display.h"   /* SF()/SX()/SY() scaling for Toon 1 */
#include "camera.h"
#include "layout.h"
#include "tile_rot.h"
#include "tile_ext.h"
#include "tile_slots.h"
#include "layout_content.h"
#include "layout_pick.h"
#include "settings.h"
#include "theme.h"
#include "i18n.h"
#include "ui_page.h"
#include "ui_tile_add.h"
#include "ui_style.h"
#include "layout_edit_ui.h"
#include "layout_move.h"
#include "page_examples.h"
#include "ui_form.h"
#include "ui_page_examples.h"
#include <stdio.h>
#include <stdlib.h>   /* free() for the rotation texts */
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
static lv_obj_t * rects[LAYOUT_MAX_TILES];
static layout_t   edit;
static int        have_copy;       /* `edit` is a working copy that outlives the page: it stays while the dim editor is open */
static int        sel = -1;

/* #57: what each Integratie tile shows while editing, by tile index (g_lc.tile, parallel to edit.tiles[], kept in step
 * on delete / insert / copy). The home screen does not store it on the tile: it goes by position (layout_tile_slot), so
 * a deleted tile used to shift every later one by one. Loaded when the editor opens, written back on save. */
static lc_t g_lc;
static lc_t * g_base_lc;           /* what g_lc started from; NULL = what the slots show */
static layout_t base;              /* the layout the editor started from: what "changed" is measured against */
static int  other_tiles;           /* the home screen does not show `base` (yet): saving a change restarts */
static char edit_name[LAYOUT_NAME_MAX];   /* the saved layout that Opslaan writes, and puts on the home screen */

/* The slot of tile i on the home screen (-1: a tile with fixed content, or hidden). The place of an Integratie tile among
 * the tiles of its page decides, so it can change when a tile goes. */
static int ed_slot_of(const layout_t * L, int i) { return i >= 0 && i < L->count ? layout_tile_slot(L, i) : -1; }
/* The content of tile i in the working copy; NULL when it is fixed. */
static tc_t * ct_of(int i) {
    int sl = ed_slot_of(&edit, i);
    return sl < 0 ? NULL : sl < 4 ? &g_lc.own[sl] : &g_lc.tile[i];
}

static void base_lc_set(int on) {                    /* on: the working copy of now is the start */
    if (g_base_lc) { lc_clear(g_base_lc); free(g_base_lc); g_base_lc = NULL; }
    if (on && (g_base_lc = calloc(1, sizeof *g_base_lc))) lc_copy(g_base_lc, &g_lc);
}
static int ct_changed(void) {                        /* only asked while the tiles themselves are as they were */
    return (g_base_lc ? !lc_same(&g_lc, g_base_lc, &edit) : !lc_same_slots(&g_lc, &edit)) || tc_hue_changed();
}
/* The editor has another saved layout than the one in use: Opslaan puts it on the home screen. */
static int switching(void) { return have_copy && strcmp(edit_name, settings.active_layout) != 0; }

/* What the editor shows on tile i: what it shows on the home screen, or its type. */
static const char * tile_label(int i) {
    tc_t * c = ct_of(i);
    const char * l = c ? tc_label(c) : "";
    return l[0] ? l : layout_type_name(edit.tiles[i].type);
}
static void rect_name(int i) {
    tc_t * c = ct_of(i);
    le_rect_name(rects[i], tile_label(i), !c, c && tc_rotating(c));
}
static int        edit_page = 0;   /* which page the editor is currently editing */
#define MODE_MOVE   LE_MODE_MOVE
#define MODE_RESIZE LE_MODE_RESIZE
static ui_page_t  pg;                      /* the page frame (modal is pg.root) */
static lv_obj_t * save_btn;                /* header Opslaan: grey until something changed */
static lv_obj_t * del_btn;                 /* header trash can: grey while no tile is selected */
static lv_obj_t * mode_btn[LE_MODES];      /* the Verplaats | Formaat | Inhoud switch */
static lv_obj_t * panel;                   /* Inhoud: what the selected tile shows; NULL in the other modes */
static lv_obj_t * tab_btn[LE_TABS];        /* bottom tabs: the pages, then Dimscherm */
static lv_obj_t * fx;                      /* transparent layer: dashed outlines and the move icon */
static lv_obj_t * ctl_obj[40];             /* + / - / trash buttons of the selected tile */
static int        n_ctl;
static lv_obj_t * close_modal;             /* "Sluiten zonder toepassen?" or "Standaard terugzetten?" */
static int reset_ask;                      /* it is the second one */
static void show_impl(int keep);   /* fwd */
static void build_canvas_rects(void);   /* fwd */
static void on_copy_p2(lv_event_t * e);  /* fwd */
static void ed_msg(const char * text);   /* fwd: one line under the title */

static lv_obj_t * preset_mgr;                /* "Indelingen" preset-manager modal */
static lv_obj_t * preset_list;               /* scrollable list inside preset_mgr */
static lv_obj_t * name_modal;                /* keyboard modal for "Opslaan als…" */
static lv_obj_t * name_ta;                   /* its text area */

/* The tile types to choose from, the same on every page. */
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

static void place_rect(int i);
static void create_rect(int i);
static void update_sel_label(void);
static void panel_update(void);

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
static void set_mode(int m);      /* fwd */
/* ---- looks of a tile --------------------------------------------------- */
enum { RS_NORMAL = 0, RS_SELECTED, RS_LIFTED };
static void rect_style(int i, int st) { le_rect_style(rects[i], st); }

static void undo_hide(void);
static void select_tile(int i) {
    undo_hide();
    sel = i;
    for (int k = 0; k < edit.count; k++) rect_style(k, k == i ? RS_SELECTED : RS_NORMAL);
    update_sel_label();
    panel_update();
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
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, 2, 0);
    rect_name(i);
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
    if (sel < 0 || sel >= edit.count || le_mode != MODE_MOVE || !rects[sel]) return;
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
    if (sel < 0 || sel >= edit.count || !rects[sel] || le_mode == LE_MODE_CONTENT) {
        for (int k = 0; k < edit.count; k++)
            if (rects[k] && lv_obj_get_child(rects[k], 0)) lv_obj_align(lv_obj_get_child(rects[k], 0), LV_ALIGN_TOP_LEFT, 2, 0);
        return;
    }
    const layout_tile_t * t = &edit.tiles[sel];
    const int tx = g_cx0 + t->col * CELL_W + 3, ty = g_cy0 + t->row * CELL_H + 3;
    const int tw = t->w * CELL_W - 6, th = t->h * CELL_H - 6;
    int cx, cy;
    if (le_mode == MODE_RESIZE) {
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
        if (l) lv_obj_align(l, LV_ALIGN_TOP_LEFT, (k == sel && le_mode == MODE_RESIZE && th < 2 * CELL_H && shrink_ok(D_LEFT)) ? le_ctl_d() + 8 : 2, 0);
    }
}

/* The dashed outline of every growth the selected tile can make (Formaat), or of every place it can go
 * (Verplaats; the part inside the tile itself is left out). */
static void fx_draw(lv_event_t * e) {
    lv_draw_ctx_t * dc = lv_event_get_draw_ctx(e);
    if (sel < 0 || sel >= edit.count || !rects[sel] || le_mode == LE_MODE_CONTENT) return;
    const layout_tile_t * t = &edit.tiles[sel];
    float X = g_cx0 + t->col * CELL_W + 3, Y = g_cy0 + t->row * CELL_H + 3;
    float W = t->w * CELL_W - 6, H = t->h * CELL_H - 6;
    if (le_mode == MODE_RESIZE) {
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

/* The place the "Tegel toevoegen" window chose (-1: the first free one). */
static int ins_pc = -1, ins_pr = -1;
static int pick_cell(int idx, int w, int h, int * c, int * r) {
    if (ins_pc >= 0 && ins_pr >= 0 && ins_pc + w <= LAYOUT_COLS && ins_pr + h <= LAYOUT_ROWS &&
        !would_overlap(idx, ins_pc, ins_pr, w, h)) { *c = ins_pc; *r = ins_pr; return 1; }
    return find_free_cell(idx, w, h, c, r);
}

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
            if (pick_cell(k, w, h, &c, &r)) {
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
    tc_clear(&g_lc.tile[i]);                        /* a new tile: no app (le_pick sets one) */
    if (pick_cell(-1, w, h, &c, &r)) {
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

/* The "Tegel toevoegen" window (ui_tile_add.c). It asks whether a type may be offered and calls le_pick() once.
 * `ud` is the index of the tile whose type is being changed, plus 1 (0: a new tile). */
static int slots_state(int skip, int * here, int * max) {
    int n = 0;                                         /* on page 2 every tile takes a slot (layout_tile_slot) */
    for (int k = 0; k < edit.count; k++)
        if ((edit.tiles[k].type == LT_SLOT || edit_page == 1) && edit.tiles[k].visible && edit.tiles[k].page == edit_page && k != skip) n++;
    int m = tile_slot_page_n(edit_page);
    if (here) *here = n;
    if (max) *max = m;
    return n < m;
}

static int le_offer(int type, void * ud) {
    int skip = (int)(intptr_t)ud - 1;
    int on_page = 0, hidden_on_page = 0;               /* every type but the slot: once per page */
    for (int k = 0; k < edit.count; k++) {
        if (k == skip || edit.tiles[k].type != type || edit.tiles[k].page != edit_page) continue;
        if (edit.tiles[k].visible) on_page = 1;
        else hidden_on_page = 1;
    }
    if (on_page && type != LT_SLOT) return 3;                          /* shown grey: it is there already */
    {
        int cam = cam_of_tile(type);                 /* camera 2..4: the ones in use, and the next one */
        if (cam > 0 && !cam_configured(cam) && !cam_configured(cam - 1)) return 0;
    }
    if (type == LT_SLOT && !slots_state(skip, NULL, NULL)) return 0;   /* page 1: 4, the others 12 each */
    if (hidden_on_page && edit_page == 1 && !slots_state(skip, NULL, NULL)) return 0;   /* it would take the slot of a later Integratie tile */
    return hidden_on_page ? 2 : 1;
}

static void le_pick(int type, int w, int h, int col, int row, const char * app, void * ud) {
    int rep = (int)(intptr_t)ud - 1;
    if (rep >= 0 && rep < edit.count) {                 /* "Type wijzigen": the selected tile becomes this type */
        edit.tiles[rep].type = type;
        tc_clear(&g_lc.tile[rep]);                           /* an empty Integratie tile, or no slot at all */
        if (app) snprintf(g_lc.tile[rep].bind, sizeof g_lc.tile[rep].bind, "%s", app);
        build_canvas_rects();
        select_tile(rep);
        return;
    }
    select_tile(-1);                                    /* after the insert, the selection is the new tile */
    ins_pc = col; ins_pr = row;
    do_insert(type, w, h);
    ins_pc = ins_pr = -1;
    if (app && sel >= 0 && sel < edit.count && edit.tiles[sel].type == LT_SLOT) {
        int i = sel;
        snprintf(g_lc.tile[i].bind, sizeof g_lc.tile[i].bind, "%s", app);
        build_canvas_rects();                           /* the label shows the app now */
        select_tile(i);
    }
    /* an Integratie tile with nothing on it yet: that is the next thing to choose */
    else if (type == LT_SLOT && sel >= 0 && edit.tiles[sel].type == LT_SLOT) set_mode(LE_MODE_CONTENT);
}

static void on_add(lv_event_t * e);   /* fwd */
/* "Andere tegel" in the panel: the list of types for the selected tile, at its size (an Integratie tile on page 2
 * can become Energiestroom). */
static int g_change_idx = -1;
static void on_change_type(void * ud) {
    (void)ud;
    if (sel < 0 || sel >= edit.count || ui_tile_add_is_open()) return;
    g_change_idx = sel;
    on_add(NULL);
}

static void set_edit_page(int p);
/* ---- example pages and filling the free places (page_examples.c) ----
 * Both change the working copy only, and one tap takes it back. */
static layout_t   undo_l;
static lc_t *     undo_lc;                   /* NULL = nothing to take back */
static lv_obj_t * undo_btn, * ex_btn;        /* over the grid: "Ongedaan maken", and on an empty page "Voorbeeldpagina's..." */
static void undo_hide(void) {
    if (undo_btn) { lv_obj_del(undo_btn); undo_btn = NULL; }
    if (undo_lc) { lc_clear(undo_lc); free(undo_lc); undo_lc = NULL; }
}
static void on_undo(lv_event_t * e) {
    (void)e;
    if (!undo_lc || close_modal) return;
    edit = undo_l;
    lc_copy(&g_lc, undo_lc);
    undo_hide();
    set_edit_page(edit_page);
}
/* Put the n tiles of `t` on the page; clear: instead of what is there. */
static void page_put(const layout_tile_t * t, int n, int clear, const char * msg) {
    undo_hide();
    undo_l = edit;
    undo_lc = calloc(1, sizeof *undo_lc);
    if (!undo_lc) return;
    lc_copy(undo_lc, &g_lc);
    lc_t * keep = undo_lc;
    undo_lc = NULL;                          /* not thrown away by what follows */
    int k = 0;
    for (int i = 0; i < edit.count; i++) {
        if (clear && edit.tiles[i].page == edit_page) continue;
        if (k != i) { edit.tiles[k] = edit.tiles[i]; tc_move(&g_lc.tile[k], &g_lc.tile[i]); }
        k++;
    }
    edit.count = k;
    for (int i = k; i < LAYOUT_MAX_TILES; i++) tc_clear(&g_lc.tile[i]);
    for (int i = 0; i < n && edit.count < LAYOUT_MAX_TILES; i++) {
        edit.tiles[edit.count] = t[i];
        edit.tiles[edit.count++].page = edit_page;
    }
    set_edit_page(edit_page);
    ed_msg(msg);
    undo_lc = keep;
    undo_btn = ui_form_button(modal, tr("Ongedaan maken", "Undo"), 220, UI_FORM_BTN_SEC, on_undo, NULL);
    lv_obj_update_layout(undo_btn);
    lv_obj_align(undo_btn, LV_ALIGN_TOP_MID, 0, DISP_VER - LE_BOT_H - lv_obj_get_height(undo_btn) - 8);
}
static int other_thermostat(void) {          /* on a page that is not the one being edited */
    for (int i = 0; i < edit.count; i++) {
        const layout_tile_t * t = &edit.tiles[i];
        if (t->visible && t->page != edit_page && (t->type == LT_THERMOSTAT || t->type == LT_THERMO_DIAL)) return 1;
    }
    return 0;
}
static void on_example(int topic) {
    layout_tile_t t[12];
    int n = pe_make(topic, edit_page, !other_thermostat(), t, 12);
    if (!n || !modal) return;
    char m[80];
    snprintf(m, sizeof m, tr("Voorbeeld: %s", "Example: %s"), pe_name(topic));
    page_put(t, n, 1, m);
}
static void examples_open(void) { ui_page_examples_open(edit_page, !other_thermostat(), on_example); }
static void on_examples_btn(lv_event_t * e) { (void)e; if (!close_modal) examples_open(); }
static void fill_page(void) {
    layout_tile_t t[LAYOUT_MAX_TILES];
    unsigned shown = 0;
    for (int i = 0; i < edit.count; i++)
        if (edit.tiles[i].type == LT_SLOT && edit.tiles[i].visible && edit.tiles[i].page == edit_page) shown |= 1u << pe_type_of(g_lc.tile[i].bind);
    int n = pe_fill(&edit, edit_page, shown, t, LAYOUT_MAX_TILES);
    if (!n) { ed_msg(tr("Geen tegel die hier nog past", "No tile that fits here")); return; }
    char m[80];
    snprintf(m, sizeof m, n == 1 ? tr("%d tegel erbij", "%d tile added") : tr("%d tegels erbij", "%d tiles added"), n);
    page_put(t, n, 0, m);
}
/* An empty page: the way to an example in the middle of it. */
static void ex_btn_update(void) {
    int n = 0;
    for (int i = 0; i < edit.count; i++) n += edit.tiles[i].visible && edit.tiles[i].page == edit_page;
    if (n && ex_btn) { lv_obj_del(ex_btn); ex_btn = NULL; }
    if (!n && !ex_btn && pg.content) {
        ex_btn = ui_form_button(pg.content, tr("Voorbeeldpagina's...", "Example pages..."), 300, UI_FORM_BTN_SEC, on_examples_btn, NULL);
        lv_obj_align(ex_btn, LV_ALIGN_TOP_MID, 0, (DISP_VER - LE_BOT_H) / 2 - 40);
    }
}

static void on_add(lv_event_t * e) {
    (void)e;
    if (ui_tile_add_is_open()) return;
    int rep = g_change_idx;
    g_change_idx = -1;
    if (rep < 0 && edit.count >= LAYOUT_MAX_TILES) { ed_msg(tr("Maximum bereikt", "Maximum reached")); return; }
    ui_tile_add_cfg_t cfg = {
        .page = edit_page, .replace = rep >= 0,
        .cur_w = rep >= 0 ? edit.tiles[rep].w : 0, .cur_h = rep >= 0 ? edit.tiles[rep].h : 0,
        .tiles = edit.tiles, .n_tiles = edit.count, .palette = PALETTE, .n_palette = N_PALETTE,
        .offer = le_offer, .slot_ok = slots_state(rep, NULL, NULL),
        .pick = le_pick, .ud = (void *)(intptr_t)(rep + 1),
        .fill = fill_page, .examples = examples_open,
    };
    undo_hide();
    ui_tile_add_open(&cfg);
}

/* Remove tile `i` entirely (not just hide it): frees its grid cell AND its type,
 * so a smaller tile of any type can be added in its place. Keeps the parallel
 * edit.tiles[]/rects[] arrays in sync by compacting both. */
static void delete_tile(int i) {
    if (i < 0 || i >= edit.count) return;
    if (rects[i]) { lv_obj_del(rects[i]); rects[i] = NULL; }
    for (int k = i; k < edit.count - 1; k++) {
        edit.tiles[k] = edit.tiles[k + 1];
        tc_move(&g_lc.tile[k], &g_lc.tile[k + 1]);                       /* the app, its device and its rotation move with the tile */
        rects[k] = rects[k + 1];
        if (rects[k]) lv_obj_set_user_data(rects[k], (void *)(intptr_t)k);  /* fix stored index */
    }
    edit.count--;
    rects[edit.count] = NULL;
    tc_clear(&g_lc.tile[edit.count]);
    sel = -1;
    for (int k = 0; k < edit.count; k++) rect_name(k);
    update_sel_label();
    panel_update();
    ex_btn_update();
}

static void restart_now(void) { ui_request_restart(); }   /* after the note "Indeling wordt toegepast" is up */

static void on_reset_do(lv_event_t * e) {
    (void)e;
    /* Recover a messy layout straight from the GUI: restore the built-in default
     * AND apply it. Just resetting the working copy (the old behaviour) left a
     * bad SAVED layout active on home unless the user also remembered to Opslaan,
     * so a wedged layout looked unfixable (BUG 6). Persist defaults to the active
     * preset, switch home back to the stock (non-custom) arrangement, and restart
     * so home boots clean — the same apply path on_save uses. */
    screen_dim_layout_editor_commit();            /* one editing session: the dim edits go along */
    if (switching()) { lc_store_active(); lc_to_slots(&g_lc, &edit); }
    layout_reset_default();                       /* g_layout = built-in default; what the tiles show stays */
    snprintf(settings.active_layout, sizeof settings.active_layout, "%s", edit_name);
    lc_store_active();                            /* persist defaults to the edited preset */
    settings_save();
    fprintf(stderr, "[layout] reset to default — restarting UI\n");
    le_apply_then(modal, tr("Indeling wordt toegepast", "Applying the layout"), restart_now);   /* ui_launcher.sh respawns; home is clean */
}

/* "Standaard terugzetten" in the window Opgeslagen indelingen: it writes over the layout at once, so it asks first. */
static void on_close_continue(lv_event_t * e);
static void on_reset(lv_event_t * e) {
    (void)e;
    if (close_modal || !modal) return;
    char t[300];
    snprintf(t, sizeof t, screen_dim_layout_editor_changed()
                 ? tr("De tegels van '%s' gaan op alle pagina's terug naar de standaard. Andere opgeslagen indelingen blijven. Je wijzigingen op het dimscherm worden toegepast. Het scherm start opnieuw.",
                      "The tiles of '%s' go back to the default on all pages. Other saved layouts stay. Your dim screen changes are applied. The screen restarts.")
                 : tr("De tegels van '%s' gaan op alle pagina's terug naar de standaard. Andere opgeslagen indelingen en het dimscherm blijven. Het scherm start opnieuw.",
                      "The tiles of '%s' go back to the default on all pages. Other saved layouts and the dim screen stay. The screen restarts."),
             edit_name[0] ? edit_name : tr("Standaard", "Default"));
    reset_ask = 1;
    close_modal = le_popup(modal, tr("Standaard terugzetten?", "Reset to default?"), t,
                           tr("Annuleer", "Cancel"), on_close_continue,
                           tr("Standaard terugzetten", "Reset to default"), on_reset_do, NULL, NULL);
}

/* ---- preset manager ("Indelingen") ------------------------------------ */
static char g_preset_names[LAYOUT_MAX_PRESETS][LAYOUT_NAME_MAX];  /* row idx → name */
static int  g_preset_count;
static void preset_mgr_refresh(void);
static int home_diff(void);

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
    if (strcmp(nm, settings.active_layout)) {      /* the name of the layout in use: that is Opslaan, nothing is written yet */
        if (!lc_write(nm, &edit, &g_lc)) return;
        if (home_diff()) other_tiles = 1;
        base = edit;                    /* the edits are safe in the new file; Opslaan puts it on the home screen */
        base_lc_set(1);
    }
    snprintf(edit_name, sizeof edit_name, "%s", nm);
    name_close();
    preset_mgr_refresh();
    update_sel_label();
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
    lv_obj_update_layout(name_ta);
    int by = 40 + lv_obj_get_height(name_ta) + 10;       /* under the field, which has the same height on both Toons */
    lv_obj_set_size(ok, SX(160), 44);
    lv_obj_align(ok, LV_ALIGN_TOP_RIGHT, -6, by);
    lv_obj_set_style_bg_color(ok, lv_color_hex(0x2e6e3a), 0);
    lv_obj_add_event_cb(ok, on_name_ok, LV_EVENT_CLICKED, NULL);
    lv_obj_t * okl = lv_label_create(ok); lv_label_set_text(okl, tr("Opslaan", "Save")); lv_obj_center(okl);

    lv_obj_t * ca = lv_btn_create(card);
    lv_obj_set_size(ca, SX(160), 44);
    lv_obj_align(ca, LV_ALIGN_TOP_LEFT, 6, by);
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

/* "Bewerk": load the preset, with what its tiles show, into the editor's working copy. Opslaan writes it and puts it on
 * the home screen; until then nothing changes, also not which layout is in use. */
static void on_preset_load(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);     /* -1 = Standaard */
    const char * name = (idx < 0) ? "" : g_preset_names[idx];
    preset_mgr_close();
    if (!strcmp(name, settings.active_layout)) { show_impl(0); return; }   /* the one in use: as it is now */
    lc_read(name, &edit, &g_lc);
    base = edit;
    base_lc_set(1);
    tc_hue_load();
    snprintf(edit_name, sizeof edit_name, "%s", name);
    other_tiles = 1;
    have_copy = 1;
    show_impl(1);                     /* the editor again, on the loaded layout */
}
/* "Gebruik": this layout on the home screen, right now, without Opslaan. The home screen is built again and shown. Only
 * when blocks of the dim screen moved as well (one editing session: the dim edits go along) the UI restarts. */
static char use_name[LAYOUT_NAME_MAX];
static void use_now(void) {
    int restart = screen_dim_layout_editor_restarts();
    screen_dim_layout_editor_commit();
    if (restart) {
        if (!lc_switch(use_name)) settings_save();
        fprintf(stderr, "[layout] '%s' on the home screen, and another dim screen: restarting the UI\n", use_name[0] ? use_name : "(standaard)");
        ui_request_restart();
        return;
    }
    screen_layout_editor_close();
    screen_dim_layout_editor_close();
    screen_settings_close_modals();
    if (!ui_is_dimmed()) ui_go_home();
    layout_use(use_name);
}
static void on_preset_apply(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);     /* -1 = Standaard */
    snprintf(use_name, sizeof use_name, "%s", idx < 0 ? "" : g_preset_names[idx]);
    le_apply_then(modal, tr("Indeling wordt toegepast", "Applying the layout"), use_now);
}
static void on_preset_delete(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= g_preset_count || !strcmp(settings.active_layout, g_preset_names[idx])) return;   /* not the one in use */
    layout_delete_preset(g_preset_names[idx]);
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
 * Gebruik (show on home now), Bewerk (edit), Verwijder (delete, named only). */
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

    row_btn(btns, tr("Gebruik", "Use"), 0x2e6e3a, on_preset_apply, idx, 130);  /* show on home now */
    row_btn(btns, tr("Bewerk", "Edit"),      0x2a4060, on_preset_load,  idx, 88);   /* edit in editor   */
    if (deletable && !active)           /* the one in use stays: first show another one */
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
    undo_hide();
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
    lv_label_set_text(title, tr("Gebruik = alle pagina's nu tonen, Bewerk = aanpassen", "Use = show all its pages now, Edit = change"));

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
    lv_obj_set_width(rs, 210); lv_obj_set_height(rs, 44);
    lv_obj_set_style_bg_color(rs, lv_color_hex(0x665522), 0);
    lv_obj_add_event_cb(rs, on_reset, LV_EVENT_CLICKED, NULL);
    lv_obj_t * rsl = lv_label_create(rs); lv_label_set_text(rsl, tr("Standaard terugzetten", "Reset to default")); lv_obj_center(rsl);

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
    if (edit.count != base.count) return 1;
    for (int i = 0; i < edit.count; i++) {
        const layout_tile_t * a = &edit.tiles[i], * b = &base.tiles[i];
        if (a->type != b->type || a->page != b->page || a->col != b->col || a->row != b->row ||
            a->w != b->w || a->h != b->h || a->visible != b->visible || a->slot != b->slot) return 1;
    }
    return 0;
}

int screen_layout_editor_changed(void) { return have_copy && (home_diff() || ct_changed()); }
int screen_layout_editor_restarts(void) { return switching() || (screen_layout_editor_changed() && (home_diff() || other_tiles)); }
/* There is something to save: a change, or another layout that is not on the home screen yet. */
int screen_layout_editor_can_save(void) { return switching() || screen_layout_editor_changed() || screen_dim_layout_editor_changed(); }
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
    ui_tile_add_close();
    ui_page_examples_close();
    undo_hide();
    if (modal) { lv_obj_del(modal); modal = NULL; }
    ex_btn = NULL;
    for (int i = 0; i < LAYOUT_MAX_TILES; i++) rects[i] = NULL;
    preset_mgr = preset_list = NULL;
    name_modal = name_ta = NULL;
    close_modal = NULL; fx = NULL; save_btn = NULL; del_btn = NULL; panel = NULL;
    memset(mode_btn, 0, sizeof mode_btn);
    for (int i = 0; i < LE_TABS; i++) tab_btn[i] = NULL;
    n_ctl = 0;
    memset(&pg, 0, sizeof pg);
    sel = -1;
}
/* Close for good: the working copies of this editor and of the dim editor are dropped. */
static void on_cancel(lv_event_t * e) {
    (void)e;
    destroy_ui();
    screen_layout_editor_discard();
    screen_dim_layout_editor_discard();
}
void screen_layout_editor_close(void) { on_cancel(NULL); }
void screen_layout_editor_discard(void) { have_copy = 0; base_lc_set(0); }
void screen_layout_editor_commit(void) {
    if (!have_copy) return;
    if (switching()) lc_store_active();          /* the one that goes keeps what its tiles show now */
    g_layout = edit;
    lc_to_slots(&g_lc, &edit);                   /* what the tiles show onto their slots */
    tc_hue_apply();
    snprintf(settings.active_layout, sizeof settings.active_layout, "%s", edit_name);
    lc_store_active();
    settings_save();
}
/* Opslaan of either editor: they are one session, so both are saved. Only what tiles show: the home screen and the dim
 * screen follow by themselves, the editor just closes. More than that: the UI restarts (ui_launcher.sh respawns it, the
 * same clean path as the "Restart UI" tile), which takes a few seconds on the Toon: first a note with a spinner, so the
 * touch is answered at once, then the real work. */
static void save_restart(void) {
    screen_layout_editor_commit();
    screen_dim_layout_editor_commit();
    fprintf(stderr, "[layout] saved preset '%s' — restarting UI to apply\n",
            settings.active_layout[0] ? settings.active_layout : "(standaard)");
    ui_request_restart();
}
static void save_close(void * ud) {
    (void)ud;
    screen_layout_editor_commit();
    screen_dim_layout_editor_commit();
    fprintf(stderr, "[layout] saved what the tiles show\n");
    screen_layout_editor_close();                /* either one is open; both drop their copy */
    screen_dim_layout_editor_close();
}
void screen_layout_editor_save_all(lv_obj_t * over) {
    if (screen_layout_editor_restarts() || screen_dim_layout_editor_restarts())
        le_apply_then(over, tr("Indeling wordt toegepast", "Applying the layout"), save_restart);
    else lv_async_call(save_close, NULL);        /* the button that was tapped goes with the editor */
}
static void on_save(lv_event_t * e) { (void)e; screen_layout_editor_save_all(modal); }
/* The screen dims or goes back to home: an editor nothing was changed in closes, one with changes stays. */
void screen_layout_editor_close_unchanged(void) {
    if (!have_copy || any_changed() || le_applying()) return;
    screen_layout_editor_close();
    screen_dim_layout_editor_close();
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
    reset_ask = 0;
    close_modal = le_popup(modal, tr("Sluiten zonder toepassen?", "Close without applying?"),
                           tr("Je wijzigingen gaan verloren. De oude indeling blijft.", "Your changes are lost. The old layout stays."),
                           tr("Wijzigingen toepassen", "Apply changes"), on_close_apply,
                           tr("Verder bewerken", "Keep editing"), on_close_continue,
                           tr("Behoud oude indeling", "Keep old layout"), on_close_keep_old);
}
/* The X of the page: close at once when nothing changed, else ask. */
static int on_page_close(void * ud) {
    (void)ud;
    if (close_modal && reset_ask) close_popup_del();  /* the X is no answer to that question: go on as without it, unsaved changes are asked about */
    if (close_modal) { on_cancel(NULL); return 1; }   /* a second X while the question is up closes: "Behoud oude indeling" (STYLEGUIDE 9.5) */
    if (!any_changed()) { on_cancel(NULL); return 1; }
    show_close_popup();
    return 1;
}

/* Header trash can: removes the selected tile (grey while no tile is selected). */
static void on_delete_sel(lv_event_t * e) { (void)e; if (sel >= 0) delete_tile(sel); }

/* ---- Inhoud: the panel of the selected tile ---- */
static void on_content(void * ud) {              /* something was chosen: the tiles that show it, and Opslaan */
    (void)ud;
    for (int i = 0; i < edit.count; i++) if (rects[i]) rect_name(i);
    le_save_style(save_btn, screen_layout_editor_can_save());
}
static void panel_update(void) {
    if (!panel) return;
    tc_panel_t p = { .changed = on_content, .other = on_change_type };
    if (sel < 0 || sel >= edit.count) {
        p.note = tr("Tik op een tegel om te kiezen wat hij laat zien.", "Tap a tile to choose what it shows.");
    } else {
        int sl = ed_slot_of(&edit, sel), n = 0;
        p.title = layout_type_name(edit.tiles[sel].type);
        p.c = ct_of(sel);
        p.kind = tc_kind(sl);
        for (int i = 0; i < edit.count; i++) if (edit.tiles[i].visible && edit.tiles[i].type == edit.tiles[sel].type) n++;
        if (!p.c) p.note = tr("Deze tegel heeft een vaste inhoud.", "This tile has fixed content.");
        else if (sl < 4 && n > 1) p.note = tr("Geldt voor deze tegel op elke pagina.", "Applies to this tile on every page.");
    }
    tc_panel_show(panel, &p);
}

/* Verplaats | Formaat | Inhoud (header). In Inhoud the grid is smaller, with the panel beside it. */
static void set_mode(int m) {
    if (m == le_mode || !modal) return;
    int was = le_mode;
    le_mode = m;
    if (was == LE_MODE_CONTENT || m == LE_MODE_CONTENT) {
        if (panel) { lv_obj_del(panel); panel = NULL; }
        le_grid_init(&G, &pg);
        if (m == LE_MODE_CONTENT) panel = le_panel_create(&pg, &G);
        lv_obj_invalidate(pg.content);           /* the dots of the grid */
        build_canvas_rects();
    }
    update_sel_label();
    panel_update();
}
static void on_mode(lv_event_t * e) {
    if (!close_modal) set_mode((int)(intptr_t)lv_event_get_user_data(e));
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
    ed_msg(le_hint(sel >= 0, le_mode, sel >= 0 && le_mode == MODE_MOVE && mv_ns + mv_nj == 0));
    le_mode_style(mode_btn, sel >= 0);
    le_save_style(save_btn, screen_layout_editor_can_save());
    le_icon_style(del_btn, sel >= 0, UI_BAD);
    le_tabs_style(tab_btn, edit_page);
    if (fx) lv_obj_invalidate(fx);
}

/* (Re)build the tile rects for the tiles on the current edit_page. */
static void build_canvas_rects(void) {
    for (int i = 0; i < LAYOUT_MAX_TILES; i++)
        if (rects[i]) { lv_obj_del(rects[i]); rects[i] = NULL; }
    for (int i = 0; i < edit.count; i++) { rects[i] = NULL; create_rect(i); }
    if (fx) lv_obj_move_foreground(fx);
    ex_btn_update();
}

/* Show page `p` in the editor. */
static void set_edit_page(int p) {
    undo_hide();
    edit_page = (p >= 0 && p < LAYOUT_PAGES) ? p : 0;
    sel = -1;
    build_canvas_rects();
    update_sel_label();
    panel_update();
}

/* Page 2 becomes a copy of page 1: the same tiles, at the same places, showing the same. */
static void copy_page0_to_page1(void) {
    int w = 0;                                   /* drop the tiles of page 2 */
    for (int i = 0; i < edit.count; i++) {
        if (edit.tiles[i].page == 1) { tc_clear(&g_lc.tile[i]); continue; }
        if (w != i) { tc_move(&g_lc.tile[w], &g_lc.tile[i]); edit.tiles[w] = edit.tiles[i]; }
        w++;
    }
    int n = edit.count = w;
    for (int slots = 1; slots >= 0; slots--)     /* the Integratie tiles first: on page 2 only the first 12 tiles can be one */
        for (int i = 0; i < n && edit.count < LAYOUT_MAX_TILES; i++) {
            const layout_tile_t * s = &edit.tiles[i];
            if (s->page != 0 || !s->visible || (s->type == LT_SLOT) != slots) continue;
            tc_copy(&g_lc.tile[edit.count], &g_lc.tile[i]);
            edit.tiles[edit.count] = *s;
            edit.tiles[edit.count].page = 1;
            edit.tiles[edit.count++].slot = -1;
        }
}

/* "Kopieer pagina 1 -> 2", then show page 2. */
static void on_copy_p2(lv_event_t * e) {
    (void)e;
    copy_page0_to_page1();
    preset_mgr_close();
    set_edit_page(1);
    ed_msg(tr("Pagina 2 is nu een kopie van pagina 1", "Page 2 is a copy of page 1 now"));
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
    undo_hide();
    if (modal) lv_obj_del(modal);
    modal = NULL; ex_btn = NULL; sel = -1;
    for (int i = 0; i < LAYOUT_MAX_TILES; i++) rects[i] = NULL;
    preset_mgr = NULL; preset_list = NULL; name_modal = NULL; name_ta = NULL;
    close_modal = NULL; fx = NULL; save_btn = NULL; del_btn = NULL; panel = NULL; n_ctl = 0;
    memset(mode_btn, 0, sizeof mode_btn);
    for (int i = 0; i < LE_TABS; i++) tab_btn[i] = NULL;
    edit_page = 0; g_change_idx = -1;
    /* Working copy; ensure we have something to edit. */
    if (!(keep && have_copy)) {
        if (g_layout.count == 0) layout_reset_default();
        base = edit = g_layout;
        lc_from_slots(&g_lc, &edit);
        tc_hue_load();
        base_lc_set(0);
        other_tiles = 0;
        snprintf(edit_name, sizeof edit_name, "%s", settings.active_layout);
        have_copy = 1;
        if (le_mode == LE_MODE_CONTENT) le_mode = LE_MODE_RESIZE;
    }

    /* The page frame: title, subtitle, Opslaan and the X. It sits on the display's top layer, so a
     * scrolled screen underneath cannot move it. */
    pg = ui_page_create(tr("Indeling", "Layout"), UI_PAGE_OVERLAY);
    modal = pg.root;
    ui_page_set_on_close(&pg, on_page_close, NULL);
    save_btn = ui_page_add_button_ex(&pg, tr("Opslaan", "Save"), on_save, NULL, UI_PAGE_BTN_ACCENT, 0);
    le_mode_build(&pg, mode_btn, on_mode);
    del_btn = le_header_icon(&pg, 0, LV_SYMBOL_TRASH, on_delete_sel);
    le_grid_init(&G, &pg);      /* the area between the header and the bottom row */
    if (le_mode == LE_MODE_CONTENT) panel = le_panel_create(&pg, &G);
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
    panel_update();
}

/* Open the editor directly on home page `page`: the pencil on the home screen's
 * pages after page 1. */
void screen_layout_editor_show_page(int page) {
    screen_dim_layout_editor_discard();          /* a new session */
    show_impl(0);
    if (page > 0) set_edit_page(page);
}
void screen_layout_editor_show(void) {
    screen_dim_layout_editor_discard();          /* a new session */
    show_impl(0);
}
/* In Inhoud, with the tile of this slot selected: the one on the page that is on show first. */
void screen_layout_editor_show_slot(int slot) {
    if (tile_slot_dim_index(slot) >= 0) { screen_dim_layout_editor_show_slot(slot); return; }
    int now = screen_home_page(), at = -1, n2 = 0;
    screen_layout_editor_show_page(now);
    for (int i = 0; i < edit.count; i++) {
        if (edit.tiles[i].visible && edit.tiles[i].page == 1) n2++;
        if (ed_slot_of(&edit, i) == slot && (at < 0 || edit.tiles[i].page == now)) at = i;
    }
    if (at < 0 && !n2 && slot >= TILE_SLOT_P1_0 && slot < TILE_SLOT_P1_0 + 4 && edit.count + 4 <= LAYOUT_MAX_TILES) {
        /* page 2 without tiles: its four fixed places become real tiles, so that they can be edited */
        for (int k = 0; k < 4; k++) {
            edit.tiles[edit.count] = (layout_tile_t){ .type = LT_SLOT, .page = 1, .col = (k % 2) * 6, .row = (k / 2) * 4, .w = 6, .h = 4, .visible = 1, .slot = -1 };
            tc_load(&g_lc.tile[edit.count++], TILE_SLOT_P1_0 + k);
        }
        base = edit;
        other_tiles = 1;
        at = edit.count - 4 + slot - TILE_SLOT_P1_0;
    }
    set_mode(LE_MODE_CONTENT);
    if (at < 0) return;
    if (edit.tiles[at].page != edit_page) set_edit_page(edit.tiles[at].page);
    select_tile(at);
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
/* 0 Verplaats, 1 Formaat, -1 Inhoud, -2 its panel, 2 trash, 3 Opslaan, 4..6 and 7 the tabs of pages 1..3 and Dimscherm, -4 and -5 those of pages 4 and 5, 8 X, 9 the close popup, 10+i the rect of tile i */
lv_obj_t * screen_layout_editor_sim_obj(int which) {
    if (!modal) return NULL;
    if (which >= 10) return which - 10 < LAYOUT_MAX_TILES ? rects[which - 10] : NULL;
    switch (which) {
    case 0: case 1: return mode_btn[which];
    case -1: return mode_btn[LE_MODE_CONTENT];
    case -2: return panel;
    case 2: return del_btn;
    case 3: return save_btn;
    case 4: case 5: case 6: return tab_btn[which - 4];
    case 7: return tab_btn[LE_TABS - 1];
    case -4: case -5: return tab_btn[-which - 1];
    case 8: return pg.close;
    case 9: return close_modal;
    case -7: return undo_btn;
    case -8: return ex_btn;
    case -6: return name_modal ? lv_obj_get_child(name_modal, 0) : NULL;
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
/* For the simulator: "Andere tegel" for the selected tile, and a tile's type. */
void screen_layout_editor_sim_change_type(void) { on_change_type(NULL); }
void screen_layout_editor_sim_copy(void) { if (modal) on_copy_p2(NULL); }   /* "Kopieer pagina 1 -> 2" */
void screen_layout_editor_sim_preset(int what, const char * name) {
    if (!modal) return;
    open_preset_mgr(NULL);
    if (what == 2) {
        open_name_modal(NULL);
        lv_textarea_set_text(name_ta, name);
        on_name_ok(NULL);
        preset_mgr_close();
        return;
    }
    if (what == 4) { open_name_modal(NULL); return; }    /* the window for the name stays open */
    if (what == 3) { on_reset(NULL); return; }           /* the window stays open under the question */
    int idx = -1;
    for (int i = 0; i < g_preset_count; i++) if (!strcmp(g_preset_names[i], name)) idx = i;
    lv_obj_t * row = lv_obj_get_child(preset_list, idx + 1), * btns = lv_obj_get_child(row, 1);   /* name, then Gebruik, Bewerk, Verwijderen */
    lv_obj_t * b = lv_obj_get_child(btns, what == 5 ? 0 : what == 0 ? 1 : 2);
    if (b) lv_event_send(b, LV_EVENT_CLICKED, NULL);
    if (what != 5) preset_mgr_close();
}
int screen_layout_editor_sim_type(int i) { return modal && i >= 0 && i < edit.count ? edit.tiles[i].type : -1; }
/* For the simulator: open the "+ Tegel" list of the open editor. */
void screen_layout_editor_sim_add(void) { if (modal) on_add(NULL); }
/* For the simulator: pick a type in the open "+ Tegel" list (as a tap on its button). */
void screen_layout_editor_sim_pick(int type) {
    if (!ui_tile_add_is_open()) return;
    for (int tab = 0; tab < 5; tab++) {                  /* find the tile in the tabs, tap it and, when it has more sizes, Toevoegen */
        ui_tile_add_sim_tab(tab);
        for (int i = 0; i < ui_tile_add_sim_items(); i++) {
            if (ui_tile_add_sim_item_type(i) != type) continue;
            lv_event_send(ui_tile_add_sim_item(i), LV_EVENT_CLICKED, NULL);
            if (ui_tile_add_is_open() && ui_tile_add_sim_step() == 2) lv_event_send(ui_tile_add_sim_add(), LV_EVENT_CLICKED, NULL);
            return;
        }
    }
}
#endif
