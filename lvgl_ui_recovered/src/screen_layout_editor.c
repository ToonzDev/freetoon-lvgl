/*
 * screen_layout_editor.c — "Indeling" (home-tile layout) editor. Phase 2.
 *
 * Full-screen modal that edits a working copy of the grid tiles of the three
 * home pages (layout.c; "Pagina" switches page). Drag a tile to move it: instead
 * of blocking an overlapping drop, the other tiles are pushed out of the way and
 * the grid re-packs upward (layout_reflow_push; a swap with the one tile dropped
 * on as fallback) — the moved tile stays where you drop it, and the reflow is
 * previewed live while you drag (green = fits, red = no room). W-/W+/H-/H+
 * resize the selected tile (also reflowing), "Verberg" hides/shows it, and
 * "+ Tegel" opens a palette to insert a tile at a chosen size (Klein/Half/Groot/
 * Breed). Save writes the layout and restarts the
 * UI to apply; Cancel discards. 1:1 on the real screen — WYSIWYG.
 */
#include "lvgl/lvgl.h"
#include "screens.h"
#include "display.h"   /* SF()/SX()/SY() scaling for Toon 1 */
#include "layout.h"
#include "tile_rot.h"
#include "tile_slots.h"   /* TILE_SLOT_P1_N */
#include "settings.h"
#include "theme.h"
#include "i18n.h"
#include <stdio.h>
#include <stdlib.h>   /* free() for the rotation texts (the web build does not get it from lvgl.h) */
#include <string.h>
#include <stdint.h>
#include <unistd.h>

#ifdef TOON1
#  define SCR_W 800
#  define SCR_H 480
#else
#  define SCR_W 1024
#  define SCR_H 600
#endif
#define BAR_H  64
/* A thin strip on top of the toolbar holds the selection text ("Tik een tegel ...", or the
 * tile and its size), so the buttons get the whole row: on Toon 1 the text used to run
 * into Opslaan and the buttons were cut to fixed widths. */
#define HINT_H 24
/* The editor canvas is the area ABOVE the toolbar, so a cell's height is based
 * on (SCR_H - BAR_H - HINT_H): all LAYOUT_ROWS rows fit above the bar and nothing is
 * hidden behind it. Width is unaffected (the bar is full-width at the bottom).
 * Only the editor's preview scaling changes — the saved layout (grid units) and
 * the real home rendering (layout_cell_px, full-screen) are untouched. */
#define CANVAS_H (SCR_H - BAR_H - HINT_H)
#define CELL_W (SCR_W / LAYOUT_COLS)
#define CELL_H (CANVAS_H / LAYOUT_ROWS)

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
static lv_obj_t * sel_lbl;
static lv_obj_t * page_btn;        /* toolbar page-switch button (label shows current page) */
static lv_obj_t * vis_btn = NULL;  /* toolbar hide/show toggle button */
static void build_canvas_rects(void);   /* fwd */
static void on_copy_p2(lv_event_t * e);  /* fwd */

/* insert-palette size presets (grid units) */
static const struct { const char * name; const char * name_en; int w, h; } SIZES[] = {
    { "Klein\n3x2",  "Small\n3x2",  3, 2 },
    { "Half\n6x2",   "Half\n6x2",   6, 2 },
    { "Groot\n6x4",  "Large\n6x4",  6, 4 },
    { "Breed\n12x2", "Wide\n12x2", 12, 2 },
};
#define N_SIZES ((int)(sizeof SIZES / sizeof SIZES[0]))
static int        pick_w = 3, pick_h = 2;   /* currently-selected insert size */
static lv_obj_t * size_btns[N_SIZES];
static lv_obj_t * type_grid;                 /* palette's type-button container */
static lv_obj_t * preset_mgr;                /* "Indelingen" preset-manager modal */
static lv_obj_t * preset_list;               /* scrollable list inside preset_mgr */
static lv_obj_t * name_modal;                /* keyboard modal for "Opslaan als…" */
static lv_obj_t * name_ta;                   /* its text area */

/* Tile types offerable in the insert palette, per page. Page 2 only renders
 * integration slots and the rain tile (layout_type_fits_page): offering e.g.
 * the news ticker there put it on page 1, over the page-1 tiles. */
static const int PALETTE[] = {
    LT_CLOCK, LT_THERMOSTAT, LT_FORECAST, LT_RAINFALL, LT_NEWS_TICKER, LT_NEWS_SUMMARY, LT_CALENDAR,
    LT_ENERGY, LT_WATER, LT_VENT, LT_FAMILY, LT_WASTE, LT_LIGHTS, LT_SONOS, LT_SMARTPLUG,
    LT_CLOCKSTUDIO, LT_HOMEY_FLOWS, LT_THERMO_DIAL, LT_WIFIQR, LT_WEATHER_NOW, LT_RADAR, LT_CAMERA, LT_PINNED, LT_SLOT,
#ifndef TOON1
    LT_CLIMATE,     /* Toon 1 has no humidity / air-quality sensor */
#endif
};
#define N_PALETTE ((int)(sizeof PALETTE / sizeof PALETTE[0]))
static const int PALETTE_P2[] = { LT_SLOT, LT_RAINFALL };
#define N_PALETTE_P2 ((int)(sizeof PALETTE_P2 / sizeof PALETTE_P2[0]))

static const uint32_t TYPE_COL[LT_COUNT] = {
    [LT_CLOCK]=0x2a4466, [LT_THERMOSTAT]=0x335577, [LT_FORECAST]=0x4488aa, [LT_RAINFALL]=0x3a77aa, [LT_NEWS_TICKER]=0x666688,
    [LT_NEWS_SUMMARY]=0x6666aa, [LT_CALENDAR]=0x4477cc, [LT_ENERGY]=0xaa77ff,
    [LT_WATER]=0x44aaff, [LT_VENT]=0x66bbdd, [LT_FAMILY]=0xff8866,
    [LT_WASTE]=0x88dd66, [LT_LIGHTS]=UI_TILE_LIGHTS, [LT_SLOT]=0x778899,
    [LT_SONOS]=0x2077a0, [LT_SMARTPLUG]=0x3fbf7f, [LT_CLIMATE]=0x4fb3a9, [LT_CLOCKSTUDIO]=0x5577cc,
    [LT_HOMEY_FLOWS]=UI_TILE_FLOWS, [LT_THERMO_DIAL]=0x3b6fb0, [LT_WIFIQR]=0x2f8f6f, [LT_RADAR]=0x3a77aa, [LT_CAMERA]=0x7a5c9e,
    [LT_WEATHER_NOW]=0x4488aa, [LT_PINNED]=0x4a6fa5,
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

/* Grid cell the rect's current pixel position rounds to, clamped on-screen. */
static void snap_cell(int i, int * out_col, int * out_row) {
    lv_obj_t * r = rects[i];
    int w = edit.tiles[i].w, h = edit.tiles[i].h;
    int col = (lv_obj_get_x(r) + CELL_W / 2) / CELL_W;
    int row = (lv_obj_get_y(r) + CELL_H / 2) / CELL_H;
    if (col < 0) col = 0;
    if (row < 0) row = 0;
    if (col + w > LAYOUT_COLS) col = LAYOUT_COLS - w;
    if (row + h > LAYOUT_ROWS) row = LAYOUT_ROWS - h;
    *out_col = col; *out_row = row;
}

/* Try moving tile i to (col,row) and re-pack the rest into `out`.
 * Returns 1 if the whole arrangement fits the grid. */
static int trial_move(int i, int col, int row, layout_t * out) {
    *out = edit;
    out->tiles[i].col = col;
    out->tiles[i].row = row;
    if (layout_reflow_push(out, i)) return 1;

    /* Swap fallback: If straight push/firstfit failed (e.g. tightly packed grid),
     * see if we can cleanly swap `i` with the single tile it was dropped onto. */
    int orig_col = edit.tiles[i].col;
    int orig_row = edit.tiles[i].row;
    int orig_w = edit.tiles[i].w;
    int orig_h = edit.tiles[i].h;
    int pg = edit.tiles[i].page;

    int clash_idx = -1, clash_count = 0;
    for (int k = 0; k < edit.count; k++) {
        if (k == i) continue;
        const layout_tile_t * t = &edit.tiles[k];
        if (t->page != pg || !t->visible) continue;
        if (col < t->col + t->w && t->col < col + orig_w &&
            row < t->row + t->h && t->row < row + orig_h) {
            clash_idx = k;
            clash_count++;
        }
    }
    if (clash_count == 1 && clash_idx >= 0) {
        layout_t sw = edit;
        sw.tiles[i].col = col;
        sw.tiles[i].row = row;
        sw.tiles[clash_idx].col = orig_col;
        sw.tiles[clash_idx].row = orig_row;
        /* Verify that neither tile clashes with any other tile on the page */
        int ok = 1;
        for (int k = 0; k < sw.count && ok; k++) {
            if (!sw.tiles[k].visible || sw.tiles[k].page != pg) continue;
            for (int j = k + 1; j < sw.count && ok; j++) {
                if (!sw.tiles[j].visible || sw.tiles[j].page != pg) continue;
                const layout_tile_t * a = &sw.tiles[k];
                const layout_tile_t * b = &sw.tiles[j];
                if (a->col < b->col + b->w && b->col < a->col + a->w &&
                    a->row < b->row + b->h && b->row < a->row + a->h) {
                    ok = 0;
                }
            }
        }
        if (ok) {
            *out = sw;
            return 1;
        }
    }
    return 0;
}

/* Position every rect EXCEPT `except` from layout `src` (used for live preview
 * of where the other tiles re-pack to while dragging). */
static void preview_others(const layout_t * src, int except) {
    for (int k = 0; k < edit.count; k++) {
        if (k == except || !rects[k]) continue;
        const layout_tile_t * t = &src->tiles[k];
        lv_obj_set_pos(rects[k], t->col * CELL_W + 4, t->row * CELL_H + 4);
    }
}

static void select_tile(int i) {
    sel = i;
    for (int k = 0; k < edit.count; k++) {
        if (!rects[k]) continue;
        lv_obj_set_style_border_width(rects[k], k == i ? 4 : 0, 0);
        lv_obj_set_style_border_color(rects[k], lv_color_hex(0xffffff), 0);
    }
    update_sel_label();
}

static int drag_last_col = -1, drag_last_row = -1;
static layout_t drag_preview;
static int       drag_preview_ok;
static int       long_pressed;            /* held long enough on this press */
static int       drag_moved;              /* finger moved → it's a drag, never a delete */
static int       press_x0, press_y0;      /* rect pixel pos when the press started */
static void show_delete_confirm(int i);   /* fwd */

static void rect_event(lv_event_t * e) {
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t * r = lv_event_get_target(e);
    int i = (int)(intptr_t)lv_obj_get_user_data(r);
    if (code == LV_EVENT_PRESSED) {
        select_tile(i);
        drag_last_col = drag_last_row = -1;
        long_pressed = drag_moved = 0;
        press_x0 = lv_obj_get_x(r); press_y0 = lv_obj_get_y(r);
    } else if (code == LV_EVENT_LONG_PRESSED) {
        /* Just mark it. The delete is offered on RELEASE and only if the tile was
         * NOT dragged, so a long-press-then-drag stays a drag, never a delete. */
        long_pressed = 1;
    } else if (code == LV_EVENT_PRESSING) {
        lv_indev_t * in = lv_indev_get_act();
        lv_point_t v; lv_indev_get_vect(in, &v);
        lv_obj_set_pos(r, lv_obj_get_x(r) + v.x, lv_obj_get_y(r) + v.y);
        int dx = lv_obj_get_x(r) - press_x0, dy = lv_obj_get_y(r) - press_y0;
        if (dx < 0) dx = -dx;
        if (dy < 0) dy = -dy;
        if (dx > 10 || dy > 10) drag_moved = 1;   /* moved enough → it's a drag */
        if (!drag_moved) return;                  /* still a tap: don't preview/re-pack */
        /* Re-evaluate only when the snap target cell changes — cheap + smooth. */
        int col, row; snap_cell(i, &col, &row);
        if (col != drag_last_col || row != drag_last_row) {
            drag_last_col = col; drag_last_row = row;
            drag_preview_ok = trial_move(i, col, row, &drag_preview);
            lv_obj_set_style_border_width(r, 4, 0);
            lv_obj_set_style_border_color(r,
                lv_color_hex(drag_preview_ok ? 0x33dd66 : 0xdd4444), 0);
            /* Live re-pack the other tiles (or snap them back if it won't fit). */
            preview_others(drag_preview_ok ? &drag_preview : &edit, i);
        }
    } else if (code == LV_EVENT_RELEASED) {
        if (long_pressed && !drag_moved) {   /* held in place, no drag → confirm delete */
            for (int k = 0; k < edit.count; k++) if (rects[k]) place_rect(k);
            select_tile(i);
            show_delete_confirm(i);
            drag_last_col = drag_last_row = -1;
            return;
        }
        if (!drag_moved) {                   /* a plain tap → just select, no move */
            place_rect(i);                   /* undo any sub-threshold jitter */
            select_tile(i);                  /* selection persists for the W+/H+ buttons */
            drag_last_col = drag_last_row = -1;
            return;
        }
        int col, row; snap_cell(i, &col, &row);
        layout_t res;
        if (trial_move(i, col, row, &res)) edit = res;   /* commit re-packed layout */
        /* else: edit untouched → everything snaps back to where it was */
        for (int k = 0; k < edit.count; k++) if (rects[k]) place_rect(k);
        select_tile(i);
        drag_last_col = drag_last_row = -1;
    } else if (code == LV_EVENT_PRESS_LOST) {
        /* touch interrupted mid-press: restore tiles + keep the selection, so we
         * never leave a stuck green-border / half-dragged state. */
        for (int k = 0; k < edit.count; k++) if (rects[k]) place_rect(k);
        select_tile(i);
        drag_last_col = drag_last_row = -1;
    }
}

static void place_rect(int i) {
    layout_tile_t * t = &edit.tiles[i];
    lv_obj_t * r = rects[i];
    if (!r) return;
    lv_obj_set_pos(r, t->col * CELL_W + 4, t->row * CELL_H + 4);
    lv_obj_set_size(r, t->w * CELL_W - 8, t->h * CELL_H - 8);
    lv_obj_set_style_bg_opa(r, t->visible ? LV_OPA_COVER : 60, 0);
}

/* Build the draggable rect for tile i (visible tiles on edit_page only). */
static void create_rect(int i) {
    layout_tile_t * t = &edit.tiles[i];
    if (t->page != edit_page || !t->visible) { rects[i] = NULL; return; }
    lv_obj_t * r = lv_obj_create(modal);
    rects[i] = r;
    lv_obj_set_user_data(r, (void *)(intptr_t)i);
    lv_obj_set_style_bg_color(r, lv_color_hex(TYPE_COL[t->type % LT_COUNT]), 0);
    lv_obj_set_style_radius(r, 10, 0);
    lv_obj_set_style_pad_all(r, 4, 0);
    /* SCROLL_CHAIN off too: without it, dragging a tile is forwarded as a scroll
     * gesture up to the scrollable home screen behind the modal, so the whole
     * screen scrolls along with the drag. */
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(r, rect_event, LV_EVENT_ALL, NULL);
    lv_obj_t * l = lv_label_create(r);
    lv_label_set_text(l, tile_label(i));
    lv_obj_set_style_text_color(l, lv_color_hex(0x0a121e), 0);
    lv_obj_set_style_text_font(l, SF(14), 0);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, 2, 2);
    place_rect(i);
}

static void update_sel_label(void) {
    if (!sel_lbl) return;
    if (vis_btn) {
        lv_obj_t * l = lv_obj_get_child(vis_btn, 0);
        if (l) lv_label_set_text(l, tr("Verberg", "Hide"));
    }
    if (sel < 0) { lv_label_set_text(sel_lbl, tr("Tik een tegel om te selecteren", "Tap a tile to select")); return; }
    layout_tile_t * t = &edit.tiles[sel];
    lv_label_set_text_fmt(sel_lbl, "%s  %dx%d", tile_label(sel), t->w, t->h);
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
                    lv_label_set_text(sel_lbl, tr("Geen ruimte - kies een kleinere grootte of verberg iets", "No room - pick smaller size or hide something"));
                    return;
                }
            }
            edit = s;
            build_canvas_rects();
            select_tile(k);
            return;
        }
    }

    if (edit.count >= LAYOUT_MAX_TILES) { lv_label_set_text(sel_lbl, tr("Maximum bereikt", "Maximum reached")); return; }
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
            lv_label_set_text(sel_lbl, tr("Geen ruimte - kies een kleinere tegel of verberg er een", "No room - pick a smaller tile or hide one"));
            return;
        }
        edit = s;
    }
    build_canvas_rects();
    select_tile(i);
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
    for (int p = 0; p < npal; p++) {
        int type = pal[p];
        int visible_any = 0;       /* every type but the slot is ONE object on the home screen */
        int hidden_on_page = 0;
        for (int k = 0; k < edit.count; k++) {
            if (replace_idx >= 0 && k == replace_idx) continue;
            if (edit.tiles[k].type != type) continue;
            if (edit.tiles[k].visible) visible_any = 1;
            else if (edit.tiles[k].page == edit_page) hidden_on_page = 1;
        }
        if (visible_any && type != LT_SLOT) continue;
        if (type == LT_SLOT && slots_here >= slots_max) continue;   /* home 4, pages 2 and 3 12 each */

        int mw, mh; layout_type_min(type, &mw, &mh);
        if (cur_w < mw || cur_h < mh) continue;   /* too small for this content */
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
    if (slot_ok == 2 && cur_w >= smw && cur_h >= smh) {
        int order[MAX_INSTALLED_INTEGRATIONS];
        int ni = tile_slots_integration_sorted(order, MAX_INSTALLED_INTEGRATIONS);
        for (int k = 0; k < ni && g_pick_n < MAX_INSTALLED_INTEGRATIONS; k++) {
            const integration_meta_t * m = tile_slots_integration_at(order[k]);
            if (!m || !m->id[0]) continue;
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
    do_insert(type, pick_w, pick_h);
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
    do_insert(LT_SLOT, pick_w, pick_h);
    if (sel >= 0 && sel < edit.count && edit.tiles[sel].type == LT_SLOT) {
        int i = sel;
        snprintf(g_bind[i], sizeof g_bind[i], "%s", id);
        build_canvas_rects();                  /* the label shows the app now */
        select_tile(i);
    }
}
static void on_chooser_close(lv_event_t * e) { (void)e; close_chooser(); }

static void on_add(lv_event_t * e) {
    (void)e;
    if (chooser) return;
    if (replace_idx < 0 && edit.count >= LAYOUT_MAX_TILES) { lv_label_set_text(sel_lbl, tr("Maximum bereikt", "Maximum reached")); return; }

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
        lv_label_set_text(title, tr("Tegel toevoegen  -  kies grootte, dan type", "Add tile  -  pick size, then type"));
    lv_obj_set_style_text_color(title, lv_color_hex(0xeaf2ff), 0);
    lv_obj_set_style_text_font(title, SF(14), 0);

    /* size row (only when adding, not when replacing type) */
    if (replace_idx < 0) {
        pick_w = 3; pick_h = 2;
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

/* ---- toolbar actions -------------------------------------------------- */
static void on_resize(lv_event_t * e) {
    if (sel < 0) return;
    int d = (int)(intptr_t)lv_event_get_user_data(e);   /* 0:w- 1:w+ 2:h- 3:h+ */
    layout_tile_t * t = &edit.tiles[sel];
    int w = t->w, h = t->h, col = t->col, row = t->row;
    int mw, mh; layout_type_min(t->type, &mw, &mh);
    if (mw < 1) mw = 1;
    if (mh < 1) mh = 1;
    if (d == 0 && w > mw) w--;                       /* W-: shrink from the right */
    if (d == 1) {                                    /* W+: grow right, or left if at the edge */
        if (col + w < LAYOUT_COLS) w++;
        else if (col > 0) { col--; w++; }            /* right edge → extend leftward instead */
    }
    if (d == 2 && h > mh) h--;                        /* H- */
    if (d == 3) {                                    /* H+: grow down, or up if at the edge */
        if (row + h < LAYOUT_ROWS) h++;
        else if (row > 0) { row--; h++; }
    }
    if (w == t->w && h == t->h && col == t->col && row == t->row) {
        lv_label_set_text(sel_lbl, tr("Kan niet verder - min. grootte of schermrand bereikt", "Can't go further - min. size or screen edge reached"));
        return;
    }
    /* Re-pack the rest around the new size; revert if it can't be made to fit. */
    layout_t s = edit;
    s.tiles[sel].w = w; s.tiles[sel].h = h; s.tiles[sel].col = col; s.tiles[sel].row = row;
    if (layout_reflow_push(&s, sel)) {
        edit = s;
        for (int k = 0; k < edit.count; k++) if (rects[k]) place_rect(k);
        select_tile(sel);   /* keep the selection visible on the resized tile */
    } else {
        /* Fallback: if growing right/down failed to fit, try extending left/up if there is room */
        int alt_ok = 0;
        if (d == 1 && t->col > 0) {
            s = edit;
            s.tiles[sel].col = t->col - 1; s.tiles[sel].w = t->w + 1;
            s.tiles[sel].row = t->row;     s.tiles[sel].h = t->h;
            if (layout_reflow_push(&s, sel)) alt_ok = 1;
        } else if (d == 3 && t->row > 0) {
            s = edit;
            s.tiles[sel].row = t->row - 1; s.tiles[sel].h = t->h + 1;
            s.tiles[sel].col = t->col;     s.tiles[sel].w = t->w;
            if (layout_reflow_push(&s, sel)) alt_ok = 1;
        }
        if (alt_ok) {
            edit = s;
            for (int k = 0; k < edit.count; k++) if (rects[k]) place_rect(k);
            select_tile(sel);
        } else {
            lv_label_set_text(sel_lbl, tr("Kan niet verder - geen ruimte om te vergroten", "Can't go further - no room to enlarge"));
        }
    }
    update_sel_label();
}
static void on_toggle_vis(lv_event_t * e) {
    (void)e;
    if (sel < 0 || sel >= edit.count) return;
    layout_tile_t * t = &edit.tiles[sel];
    t->visible = 0;
    if (rects[sel]) {
        lv_obj_del(rects[sel]);
        rects[sel] = NULL;
    }
    sel = -1;
    update_sel_label();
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

/* Confirm dialog (also opened by a long-press on a tile). */
static int        confirm_idx = -1;
static lv_obj_t * confirm_modal;
static void confirm_close(void) { if (confirm_modal) { lv_obj_del(confirm_modal); confirm_modal = NULL; } confirm_idx = -1; }
static void on_confirm_cancel(lv_event_t * e) { (void)e; confirm_close(); }
static void on_confirm_ok(lv_event_t * e) { (void)e; int i = confirm_idx; confirm_close(); delete_tile(i); }
static void on_confirm_replace(lv_event_t * e) { (void)e; int i = confirm_idx; confirm_close(); replace_idx = i; on_add(NULL); }

static void show_delete_confirm(int i) {
    if (confirm_modal || i < 0 || i >= edit.count) return;
    confirm_idx = i;
    confirm_modal = lv_obj_create(modal);          /* full-screen input-capturing backdrop */
    lv_obj_set_size(confirm_modal, SCR_W, SCR_H);
    lv_obj_set_pos(confirm_modal, 0, 0);
    lv_obj_set_style_bg_color(confirm_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(confirm_modal, LV_OPA_60, 0);
    lv_obj_set_style_border_width(confirm_modal, 0, 0);
    lv_obj_clear_flag(confirm_modal, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_CHAIN);

    lv_obj_t * card = lv_obj_create(confirm_modal);
    lv_obj_set_size(card, SCR_W * 62 / 100, 180);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_radius(card, 12, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * t = lv_label_create(card);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(18), 0);
    lv_label_set_text_fmt(t, tr("%s aanpassen of verwijderen?", "Change or delete %s?"), tile_label(i));
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 16);

    lv_obj_t * ca = lv_btn_create(card);
    lv_obj_set_size(ca, SX(130), SY(50));
    lv_obj_align(ca, LV_ALIGN_BOTTOM_LEFT, SX(10), SY(-14));
    lv_obj_set_style_bg_color(ca, lv_color_hex(0x444444), 0);
    lv_obj_add_event_cb(ca, on_confirm_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_t * cal = lv_label_create(ca); lv_label_set_text(cal, tr("Annuleer", "Cancel")); lv_obj_center(cal);

    lv_obj_t * rep = lv_btn_create(card);
    lv_obj_set_size(rep, SX(170), SY(50));
    lv_obj_align(rep, LV_ALIGN_BOTTOM_MID, 0, SY(-14));
    lv_obj_set_style_bg_color(rep, lv_color_hex(0x2a5070), 0);
    lv_obj_add_event_cb(rep, on_confirm_replace, LV_EVENT_CLICKED, NULL);
    lv_obj_t * repl = lv_label_create(rep); lv_label_set_text(repl, tr("Vervang type", "Change type")); lv_obj_center(repl);

    lv_obj_t * del = lv_btn_create(card);
    lv_obj_set_size(del, SX(130), SY(50));
    lv_obj_align(del, LV_ALIGN_BOTTOM_RIGHT, SX(-10), SY(-14));
    lv_obj_set_style_bg_color(del, lv_color_hex(0x6e2e2e), 0);
    lv_obj_add_event_cb(del, on_confirm_ok, LV_EVENT_CLICKED, NULL);
    lv_obj_t * dl = lv_label_create(del); lv_label_set_text(dl, tr("Verwijder", "Delete")); lv_obj_center(dl);
}

/* Toolbar "Verwijder" — routes through the same confirm dialog as the long-press. */
static void on_delete_tile(lv_event_t * e) {
    (void)e;
    if (sel < 0) { lv_label_set_text(sel_lbl, tr("Tik eerst een tegel", "Tap a tile first")); return; }
    show_delete_confirm(sel);
}
static void on_reset(lv_event_t * e) {
    (void)e;
    /* Recover a messy layout straight from the GUI: restore the built-in default
     * AND apply it. Just resetting the working copy (the old behaviour) left a
     * bad SAVED layout active on home unless the user also remembered to Opslaan,
     * so a wedged layout looked unfixable (BUG 6). Persist defaults to the active
     * preset, switch home back to the stock (non-custom) arrangement, and restart
     * so home boots clean — the same apply path on_save uses. */
    layout_reset_default();                       /* g_layout = built-in default */
    layout_save_named(settings.active_layout);    /* persist defaults to active preset */
    settings_save();
    fprintf(stderr, "[layout] reset to default — restarting UI\n");
    ui_request_restart();                          /* ui_launcher.sh respawns; home is clean */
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
    screen_layout_editor_show();      /* re-open the editor on the loaded layout */
}
/* "Startscherm" — make this preset the one shown on home, right now: persist it
 * as the active layout, enable custom layout, and restart so home boots from it.
 * No edit/save round-trip. */
static void on_preset_apply(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);     /* -1 = Standaard */
    const char * name = (idx < 0) ? "" : g_preset_names[idx];
    snprintf(settings.active_layout, sizeof settings.active_layout, "%s", name);
    settings_save();
    fprintf(stderr, "[layout] preset '%s' set as home — restarting UI\n",
            name[0] ? name : "(standaard)");
    ui_request_restart();              /* ui_launcher.sh respawns; home loads this preset */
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
        row_btn(btns, tr("Verwijder", "Delete"), 0x6e2e2e, on_preset_delete, idx, 96);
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
static void on_cancel(lv_event_t * e) {
    (void)e;
    /* Close the editor and return to the screen underneath (Settings). Deleting
     * `modal` also frees any open sub-modals (they're its children); NULL their
     * static handles too so a stale non-NULL pointer can't block a later re-open
     * or get dereferenced after free. */
    close_chooser();
    if (modal) { lv_obj_del(modal); modal = NULL; }
    for (int i = 0; i < LAYOUT_MAX_TILES; i++) rects[i] = NULL;
    for (int i = 0; i < N_SIZES; i++) size_btns[i] = NULL;
    chooser = type_grid = NULL;
    preset_mgr = preset_list = NULL;
    name_modal = name_ta = NULL;
    confirm_modal = NULL; confirm_idx = -1;
    sel = -1;
    sel_lbl = NULL;
    page_btn = NULL;
    vis_btn = NULL;
}
void screen_layout_editor_close(void) { on_cancel(NULL); }
static void on_save(lv_event_t * e) {
    (void)e;
    g_layout = edit;
    bind_apply(&edit);                           /* the tiles' apps onto the slots they will show */
    layout_save_named(settings.active_layout);   /* save to the ACTIVE preset */
    settings_save();
    /* Apply by restarting the UI (ui_launcher.sh respawns us) — same clean path
     * the "Restart UI" tile uses; the new layout is read on boot. */
    fprintf(stderr, "[layout] saved preset '%s' — restarting UI to apply\n",
            settings.active_layout[0] ? settings.active_layout : "(standaard)");
    ui_request_restart();
}

/* A toolbar button: as wide as its text (at least min_w), in the bar's flex row. */
static lv_obj_t * tb_btn(lv_obj_t * bar, int min_w, const char * txt,
                         lv_event_cb_t cb, void * ud, uint32_t col) {
    lv_obj_t * b = lv_btn_create(bar);
    lv_obj_set_size(b, LV_SIZE_CONTENT, SY(BAR_H - 14));
    lv_obj_set_style_min_width(b, min_w, 0);
    lv_obj_set_style_pad_hor(b, SX(10), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(col), 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, txt);
#ifdef TOON1
    /* Ten buttons and Opslaan on 800 px: a smaller label keeps them on one row. */
    lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
#endif
    lv_obj_center(l);
    return b;
}

/* (Re)build the draggable rects for the tiles on the current edit_page. */
static void build_canvas_rects(void) {
    for (int i = 0; i < LAYOUT_MAX_TILES; i++)
        if (rects[i]) { lv_obj_del(rects[i]); rects[i] = NULL; }
    for (int i = 0; i < edit.count; i++) { rects[i] = NULL; create_rect(i); }
}

/* Show page `p` (0..2) in the editor: button label, canvas, hint. */
static void set_edit_page(int p) {
    edit_page = (p >= 0 && p < LAYOUT_PAGES) ? p : 0;
    sel = -1;
    if (page_btn) lv_label_set_text_fmt(lv_obj_get_child(page_btn, 0), tr("Pagina %d", "Page %d"), edit_page + 1);
    build_canvas_rects();
    if (sel_lbl) lv_label_set_text_fmt(sel_lbl, tr("Pagina %d - tik een tegel om te selecteren", "Page %d - tap a tile to select"), edit_page + 1);
}
/* Toolbar "Pagina" — cycle page 1 -> 2 -> 3 -> 1 (0..2 internally). */
static void on_page_toggle(lv_event_t * e) {
    (void)e;
    set_edit_page((edit_page + 1) % LAYOUT_PAGES);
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
    edit_page = 1;
    if (page_btn) lv_label_set_text(lv_obj_get_child(page_btn, 0), tr("Pagina 2", "Page 2"));
    build_canvas_rects();
    if (sel_lbl) lv_label_set_text(sel_lbl, tr("Pagina 2 - gekopieerd; sleep + wijs integraties toe", "Page 2 - copied; drag + assign integrations"));
}

/* Create-style wrapper so the headless sim (render_one expects a screen) can
 * render the editor. Unused on device. */
lv_obj_t * screen_layout_editor_create(void) {
    lv_obj_t * scr = lv_obj_create(NULL);
    lv_scr_load(scr);
    screen_layout_editor_show();
    return scr;
}

void screen_layout_editor_show(void) {
    if (modal) lv_obj_del(modal);
    modal = NULL; chooser = NULL; type_grid = NULL; sel = -1;
    for (int i = 0; i < LAYOUT_MAX_TILES; i++) rects[i] = NULL;
    for (int i = 0; i < N_SIZES; i++) size_btns[i] = NULL;
    preset_mgr = NULL; preset_list = NULL; name_modal = NULL; name_ta = NULL;
    confirm_modal = NULL; confirm_idx = -1; long_pressed = drag_moved = 0;
    edit_page = 0; page_btn = NULL; vis_btn = NULL; sel_lbl = NULL;
    drag_last_col = drag_last_row = -1;
    /* Working copy; ensure we have something to edit. */
    if (g_layout.count == 0) layout_reset_default();
    edit = g_layout;
    bind_load();

    /* Build on the display's top layer, NOT lv_scr_act(): the editor is opened
     * from the Settings page, which is scrollable — adding the modal to a
     * scrolled screen placed it at the scrolled content origin, pushing the
     * whole editor (incl. the bottom toolbar) up into the middle of the screen.
     * The top layer is a fixed full-screen overlay unaffected by any scroll. */
    modal = lv_obj_create(lv_layer_top());
    lv_obj_set_size(modal, SCR_W, SCR_H);
    lv_obj_set_pos(modal, 0, 0);
    lv_obj_set_style_bg_color(modal, lv_color_hex(THEME_BG), 0);
    lv_obj_set_style_bg_opa(modal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(modal, 0, 0);
    lv_obj_set_style_radius(modal, 0, 0);
    lv_obj_set_style_pad_all(modal, 0, 0);
    lv_obj_clear_flag(modal, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_CHAIN);

    /* Faint grid backdrop so the snap cells are visible while dragging. Created
     * before the tiles (lower z) and non-interactive so it never eats drags. */
    for (int c = 1; c < LAYOUT_COLS; c++) {
        lv_obj_t * ln = lv_obj_create(modal);
        lv_obj_remove_style_all(ln);
        lv_obj_set_size(ln, 1, CANVAS_H);
        lv_obj_set_pos(ln, c * CELL_W, 0);
        lv_obj_set_style_bg_color(ln, lv_color_hex(THEME_BORDER), 0);
        lv_obj_set_style_bg_opa(ln, LV_OPA_50, 0);
        lv_obj_clear_flag(ln, LV_OBJ_FLAG_CLICKABLE);
    }
    for (int r = 1; r < LAYOUT_ROWS; r++) {
        lv_obj_t * ln = lv_obj_create(modal);
        lv_obj_remove_style_all(ln);
        lv_obj_set_size(ln, SCR_W, 1);
        lv_obj_set_pos(ln, 0, r * CELL_H);
        lv_obj_set_style_bg_color(ln, lv_color_hex(THEME_BORDER), 0);
        lv_obj_set_style_bg_opa(ln, LV_OPA_50, 0);
        lv_obj_clear_flag(ln, LV_OBJ_FLAG_CLICKABLE);
    }

    /* One draggable rect per tile on the current edit page. */
    build_canvas_rects();

    /* Bottom toolbar: the selection text on a strip at the top, the buttons in one row below
     * it (as wide as their text, left to right), Opslaan at the right end. */
    lv_obj_t * bar = lv_obj_create(modal);
    lv_obj_set_size(bar, SCR_W, BAR_H + HINT_H);
    lv_obj_set_pos(bar, 0, SCR_H - BAR_H - HINT_H);
    lv_obj_set_style_bg_color(bar, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(bar, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(bar, settings.home_light_mode ? 1 : 0, 0);
    lv_obj_set_style_radius(bar, 0, 0);
    lv_obj_set_style_pad_all(bar, 0, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    sel_lbl = lv_label_create(bar);
    lv_obj_set_style_text_color(sel_lbl, lv_color_hex(THEME_TEXT_HI), 0);   /* was a fixed light blue, unreadable in light mode */
    lv_obj_set_style_text_font(sel_lbl, SF(14), 0);
    lv_label_set_long_mode(sel_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(sel_lbl, SCR_W - SX(24));
    lv_obj_set_pos(sel_lbl, SX(12), (HINT_H - lv_font_get_line_height(SF(14))) / 2 + 2);

    lv_obj_t * row = lv_obj_create(bar);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, SCR_W, BAR_H);
    lv_obj_set_pos(row, 0, HINT_H);
    lv_obj_set_style_pad_hor(row, SX(8), 0);
    lv_obj_set_style_pad_column(row, SX(6), 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    tb_btn(row, SX(56), tr("Sluit", "Close"),      on_cancel,       NULL, 0x444444);
    page_btn = tb_btn(row, SX(70), tr("Pagina 1", "Page 1"), on_page_toggle, NULL, 0x4a3a6a);
    tb_btn(row, SX(40), "W-", on_resize, (void *)(intptr_t)0, 0x2a4060);
    tb_btn(row, SX(40), "W+", on_resize, (void *)(intptr_t)1, 0x2a4060);
    tb_btn(row, SX(40), "H-", on_resize, (void *)(intptr_t)2, 0x2a4060);
    tb_btn(row, SX(40), "H+", on_resize, (void *)(intptr_t)3, 0x2a4060);
    tb_btn(row, SX(70), tr("Verberg", "Hide"),    on_toggle_vis,   NULL, 0x553355);
    tb_btn(row, SX(70), tr("Verwijder", "Delete"),  on_delete_tile,  NULL, 0x6e2e2e);
    tb_btn(row, SX(64), tr("+ Tegel", "+ Tile"),    on_add,          NULL, 0x2e5e6e);
    tb_btn(row, SX(80), tr("Indelingen", "Layouts"), open_preset_mgr, NULL, 0x2e4e6e);

    lv_obj_t * gap = lv_obj_create(row);   /* pushes Opslaan to the right end */
    lv_obj_remove_style_all(gap);
    lv_obj_set_height(gap, 1);
    lv_obj_set_flex_grow(gap, 1);
    tb_btn(row, SX(80), tr("Opslaan", "Save"), on_save, NULL, 0x2e6e3a);
    update_sel_label();
}

/* Open the editor directly on home page `page` (0..2): the edit icon on the
 * home screen's pages 2 and 3. */
void screen_layout_editor_show_page(int page) {
    screen_layout_editor_show();
    if (page > 0) set_edit_page(page);
}
