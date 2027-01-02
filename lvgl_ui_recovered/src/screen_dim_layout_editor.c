/*
 * screen_dim_layout_editor.c — "Dim indeling" editor.
 *
 * The same page as the home layout editor (screen_layout_editor.c, shared parts in
 * layout_edit_ui.c), for the blocks of the dim/ambient screen (DB_* in layout.h: thermostat readout,
 * weather, forecast strip, waste, Life360, ventilation, clock, date, energy, gas, agenda, an app, ...)
 * on the same LAYOUT_COLS×LAYOUT_ROWS grid. It edits a copy (edit_dim); Opslaan writes g_dim_blocks
 * and restarts the UI to apply (not when only what the Integratie blocks show was changed).
 *
 * - Verplaats | Formaat | Inhoud switch in the header: the places a block can go, + / - to grow into free
 *   cells / give an edge cell back, or the panel with what an Integratie block shows (tile_content.c).
 * - The trash can hides the selected block; "+ Blok" brings a hidden block back.
 * - Opslaan is grey until something changed; the X asks what to do with changes.
 * - The tabs at the bottom go to the home pages.
 */
#include "lvgl/lvgl.h"
#include "screens.h"
#include "display.h"   /* SF()/SX()/SY() */
#include "layout.h"
#include "settings.h"
#include "theme.h"
#include "i18n.h"
#include "tile_slots.h"
#include "tile_content.h"
#include "tile_app.h"
#include "ui_page.h"
#include "ui_style.h"
#include "layout_edit_ui.h"
#include "layout_move.h"
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#ifdef TOON1
#  define SCR_W 800
#  define SCR_H 480
#else
#  define SCR_W 1024
#  define SCR_H 600
#endif
#define DIM_MIN_W 2
#define DIM_MIN_H 2

static le_grid_t G;   /* grid origin and cell size, px */
#define CELL_W G.cw
#define CELL_H G.ch

static lv_obj_t * modal = NULL;            /* the page root (pg.root) */
static ui_page_t  pg;
static lv_obj_t * chooser_modal = NULL;    /* "+ Blok" */
static lv_obj_t * close_modal = NULL;      /* "Sluiten zonder toepassen?" */
static lv_obj_t * reset_modal = NULL;      /* "Standaard indeling?" */
static lv_obj_t * rects[DB_COUNT];
static dim_block_t edit_dim[DB_COUNT];
static int sel = -1;
static dim_block_t hole;                   /* the place of the block that was hidden last; visible = 0: none */
static int hole_of;                        /* which block that was */
static int have_copy;                      /* edit_dim is a working copy that outlives the page: it stays while the home editor is open */
static void show_impl(int keep);           /* fwd */
static lv_obj_t * save_btn, * del_btn;     /* header: Opslaan, trash can */
static lv_obj_t * add_btn, * reset_btn;             /* bottom row: + Tegel, Gebruik standaard */
static lv_obj_t * mode_btn[LE_MODES];
static lv_obj_t * panel;                   /* Inhoud: what the selected block shows; NULL in the other modes */
static lv_obj_t * tab_btn[LE_TABS];
static lv_obj_t * fx;                      /* transparent layer: dashed outlines and the move icon */
static lv_obj_t * ctl_obj[40];             /* + and - buttons of the selected block */
static int        n_ctl;

static tc_t g_ct[TILE_SLOT_DIM_N];         /* what the Integratie blocks show, in the working copy (tile_content.h) */

static void place_rect(int i);
static void create_rect(int i);
static void build_canvas_rects(void);
static void update_sel_label(void);
static void close_chooser(void);
static void open_add_modal(lv_event_t * e);
static void ctl_clear(void);
static void panel_update(void);

/* The blocks with a bar: lying or standing (dim_bars_vertical). */
static int is_bar(int idx) {
    return idx == DB_ENERGY || idx == DB_GAS || idx == DB_SOLAR || idx == DB_EDAY || idx == DB_SDAY || idx == DB_WATER;
}
/* Smallest size of a block. */
static void block_min(int idx, int * mw, int * mh) {
    int energy = is_bar(idx);
    *mh = (idx == DB_DATE || energy) ? 1 : DIM_MIN_H;
    *mw = (energy && settings.dim_bars_vertical) ? 1 : DIM_MIN_W;
}

static int dim_diff(void) {
    for (int i = 0; i < DB_COUNT; i++) {
        const dim_block_t * a = &edit_dim[i], * b = &g_dim_blocks[i];
        if (a->col != b->col || a->row != b->row || a->w != b->w || a->h != b->h || a->visible != b->visible) return 1;
    }
    return 0;
}

static int ct_changed(void) {
    for (int k = 0; k < TILE_SLOT_DIM_N; k++) if (!tc_same(&g_ct[k], tile_slot_dim_k(k))) return 1;
    return 0;
}
int screen_dim_layout_editor_changed(void) { return have_copy && (dim_diff() || ct_changed()); }
int screen_dim_layout_editor_restarts(void) { return have_copy && dim_diff(); }
/* Something changed in this editor or in the home editor (they are one editing session). */
static int any_changed(void) { return screen_dim_layout_editor_changed() || screen_layout_editor_changed(); }

static void select_block(int i) {
    sel = i;
    for (int k = 0; k < DB_COUNT; k++) if (rects[k]) le_rect_style(rects[k], k == i ? 1 : 0);
    update_sel_label();
    panel_update();
}

static int would_overlap(int idx, int c, int r, int w, int h) {
    for (int k = 0; k < DB_COUNT; k++) {
        if (k == idx || !edit_dim[k].visible) continue;
        const dim_block_t * b = &edit_dim[k];
        if (c < b->col + b->w && b->col < c + w &&
            r < b->row + b->h && b->row < r + h) return 1;
    }
    return 0;
}

static int find_free_cell(int idx, int w, int h, int * oc, int * orow) {
    for (int r = 0; r <= LAYOUT_ROWS - h; r++) {
        for (int c = 0; c <= LAYOUT_COLS - w; c++) {
            if (!would_overlap(idx, c, r, w, h)) {
                *oc = c; *orow = r;
                return 1;
            }
        }
    }
    return 0;
}

/* A touch on a block selects it. Moving goes with the dashed tiles (see ctl_rebuild), not with dragging. */
static void rect_event(lv_event_t * e) {
    if (lv_event_get_code(e) != LV_EVENT_PRESSED) return;
    int i = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target(e));
    if (sel != i) select_block(i);
}

/* What block i is called: an Integratie block by what it shows, once that is chosen. */
static void rect_name(int i) {
    int k = dim_integ_index(i);
    const char * l = k >= 0 ? tc_label(&g_ct[k]) : "";
    le_rect_name(rects[i], l[0] ? l : dim_block_name(i), k < 0, 0);
    if (k >= 0 && !l[0]) {                        /* nothing yet: say so, under the name */
        lv_obj_t * t = lv_label_create(rects[i]);
        lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
        lv_label_set_text(t, tr("Nog niets gekozen", "Nothing chosen yet"));
        lv_obj_set_width(t, LV_PCT(100));
        lv_obj_set_style_text_font(t, UI_FONT_CAPTION, 0);
        lv_obj_set_style_text_color(t, lv_color_hex(UI_AMBER), 0);
        lv_obj_align(t, LV_ALIGN_TOP_LEFT, 2, lv_font_get_line_height(UI_FONT_BODY) + 2);
    }
}

static void place_rect(int i) {
    dim_block_t * b = &edit_dim[i];
    lv_obj_t * r = rects[i];
    if (!r || !b->visible) return;
    lv_obj_set_pos(r, G.x0 + b->col * CELL_W + 3, G.y0 + b->row * CELL_H + 3);
    lv_obj_set_size(r, b->w * CELL_W - 6, b->h * CELL_H - 6);
}

static void create_rect(int i) {
    if (!edit_dim[i].visible) {
        rects[i] = NULL;
        return;
    }
    lv_obj_t * r = lv_obj_create(modal);
    rects[i] = r;
    lv_obj_set_user_data(r, (void *)(intptr_t)i);
    lv_obj_set_style_radius(r, LE_TILE_R, 0);
    lv_obj_set_style_pad_all(r, 4, 0);
    lv_obj_set_style_shadow_width(r, 0, 0);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(r, rect_event, LV_EVENT_ALL, NULL);

    lv_obj_t * l = lv_label_create(r);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, 2, 0);
    rect_name(i);
    le_rect_style(r, i == sel ? 1 : 0);
    place_rect(i);
}

static void build_canvas_rects(void) {
    for (int i = 0; i < DB_COUNT; i++) {
        if (rects[i]) {
            lv_obj_del(rects[i]);
            rects[i] = NULL;
        }
    }
    for (int i = 0; i < DB_COUNT; i++) create_rect(i);
    if (fx) lv_obj_move_foreground(fx);
}

/* ---- Formaat and Verplaats: the buttons and dashed tiles of the selected block ----- */
enum { ACT_GROW = 0, ACT_SHRINK = 4, ACT_STEP = 8, ACT_JUMP = 16 };   /* + LE_D_xxx (ACT_STEP + LM_xxx) or the jump number */

static int cells_free(int col, int row, int w, int h) {
    if (col < 0 || row < 0 || col + w > LAYOUT_COLS || row + h > LAYOUT_ROWS) return 0;
    return !would_overlap(sel, col, row, w, h);
}
static int grow_ok(int d) {
    if (sel < 0 || sel >= DB_COUNT || !edit_dim[sel].visible) return 0;
    const dim_block_t * b = &edit_dim[sel];
    switch (d) {
    case LE_D_RIGHT:  return cells_free(b->col + b->w, b->row, 1, b->h);
    case LE_D_LEFT:   return cells_free(b->col - 1, b->row, 1, b->h);
    case LE_D_BOTTOM: return cells_free(b->col, b->row + b->h, b->w, 1);
    default:          return cells_free(b->col, b->row - 1, b->w, 1);
    }
}
static int shrink_ok(int d) {
    if (sel < 0 || sel >= DB_COUNT || !edit_dim[sel].visible) return 0;
    int mw, mh; block_min(sel, &mw, &mh);
    return (d == LE_D_RIGHT || d == LE_D_LEFT) ? edit_dim[sel].w > mw : edit_dim[sel].h > mh;
}

/* Verplaats: the places the selected block can go (layout_move.c), see screen_layout_editor.c. */
#define MV_MAX_JUMPS 8
static lm_step_t mv_step[4], mv_jump[MV_MAX_JUMPS];
static int mv_ns, mv_nj;
static void move_options(void) {
    mv_ns = mv_nj = 0;
    if (sel < 0 || sel >= DB_COUNT || !edit_dim[sel].visible || le_mode != LE_MODE_MOVE || !rects[sel]) return;
    lm_rect_t o[DB_COUNT]; int n = 0;
    for (int k = 0; k < DB_COUNT; k++) {
        if (k == sel || !edit_dim[k].visible) continue;
        o[n++] = (lm_rect_t){ edit_dim[k].col, edit_dim[k].row, edit_dim[k].w, edit_dim[k].h };
    }
    const dim_block_t * s = &edit_dim[sel];
    lm_rect_t self = { s->col, s->row, s->w, s->h };
    mv_ns = lm_steps(o, n, &self, mv_step);
    mv_nj = lm_jumps(o, n, &self, mv_jump, MV_MAX_JUMPS);
}

static void on_ctl(lv_event_t * e) {
    int a = (int)(intptr_t)lv_event_get_user_data(e);
    if (sel < 0 || sel >= DB_COUNT || !edit_dim[sel].visible) return;
    dim_block_t * b = &edit_dim[sel];
    if (a >= ACT_JUMP) {
        int k = a - ACT_JUMP;
        if (k < 0 || k >= mv_nj) return;
        b->col = mv_jump[k].col; b->row = mv_jump[k].row;
    } else if (a >= ACT_STEP) {
        int d = a - ACT_STEP, k = 0;
        while (k < mv_ns && mv_step[k].dir != d) k++;
        if (k == mv_ns) return;
        b->col = mv_step[k].col; b->row = mv_step[k].row;
    } else if (a >= ACT_GROW && a < ACT_SHRINK) {
        if (!grow_ok(a)) return;
        if (a == LE_D_RIGHT) b->w++;
        else if (a == LE_D_LEFT) { b->col--; b->w++; }
        else if (a == LE_D_BOTTOM) b->h++;
        else { b->row--; b->h++; }
    } else {
        int d = a - ACT_SHRINK;
        if (!shrink_ok(d)) return;
        if (d == LE_D_RIGHT) b->w--;
        else if (d == LE_D_LEFT) { b->col++; b->w--; }
        else if (d == LE_D_BOTTOM) b->h--;
        else { b->row++; b->h--; }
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
static void ctl_target(int x, int y, int w, int h, const char * symbol, int act) {
    ctl_push(le_target(modal, x, y, w, h, on_ctl, (void *)(intptr_t)act));
    ctl_push(le_round_icon(modal, x + w / 2, y + h / 2, symbol, NULL, NULL));
}
static void ctl_rebuild(void) {
    ctl_clear();
    move_options();
    if (sel < 0 || sel >= DB_COUNT || !rects[sel] || le_mode == LE_MODE_CONTENT) {
        for (int k = 0; k < DB_COUNT; k++)
            if (rects[k] && lv_obj_get_child(rects[k], 0)) lv_obj_align(lv_obj_get_child(rects[k], 0), LV_ALIGN_TOP_LEFT, 2, 0);
        return;
    }
    const dim_block_t * b = &edit_dim[sel];
    const int tx = G.x0 + b->col * CELL_W + 3, ty = G.y0 + b->row * CELL_H + 3;
    const int tw = b->w * CELL_W - 6, th = b->h * CELL_H - 6;
    int cx, cy;
    if (le_mode == LE_MODE_RESIZE) {
        for (int d = 0; d < 4; d++)
            if (grow_ok(d))   { le_plus_pos(&G, d, tx, ty, tw, th, &cx, &cy); ctl_add(cx, cy, 1, ACT_GROW + d); }
        for (int d = 0; d < 4; d++)
            if (shrink_ok(d)) { le_minus_pos(d, tx, ty, tw, th, &cx, &cy);    ctl_add(cx, cy, 0, ACT_SHRINK + d); }
    } else {
        for (int i = 0; i < mv_ns; i++) {
            int d = mv_step[i].dir;
            int x = tx - 3, y = ty - 3, w = tw + 6, h = th + 6;
            const char * sym;
            if (d == LM_RIGHT)       { x += w;        w = CELL_W; sym = LV_SYMBOL_RIGHT; }
            else if (d == LM_LEFT)   { x -= CELL_W;   w = CELL_W; sym = LV_SYMBOL_LEFT; }
            else if (d == LM_BOTTOM) { y += h;        h = CELL_H; sym = LV_SYMBOL_DOWN; }
            else                     { y -= CELL_H;   h = CELL_H; sym = LV_SYMBOL_UP; }
            ctl_target(x, y, w, h, sym, ACT_STEP + d);
        }
        for (int k = 0; k < mv_nj; k++)
            ctl_target(G.x0 + mv_jump[k].col * CELL_W + 3, G.y0 + mv_jump[k].row * CELL_H + 3, tw, th, LV_SYMBOL_DOWNLOAD, ACT_JUMP + k);
        if (mv_ns + mv_nj == 0)
            ctl_push(le_banner(modal, tr("Verklein of verberg eerst een blok om ruimte te maken",
                                         "Make a block smaller or hide one to make room")));
    }
    /* a thin block (one row) has no room for its name next to a - at the left edge */
    for (int k = 0; k < DB_COUNT; k++) {
        if (!rects[k]) continue;
        lv_obj_t * l = lv_obj_get_child(rects[k], 0);
        if (l) lv_obj_align(l, LV_ALIGN_TOP_LEFT, (k == sel && le_mode == LE_MODE_RESIZE && th < 2 * CELL_H && shrink_ok(LE_D_LEFT)) ? le_ctl_d() + 8 : 2, 0);
    }
}

static void fx_draw(lv_event_t * e) {
    lv_draw_ctx_t * dc = lv_event_get_draw_ctx(e);
    if (sel < 0 || sel >= DB_COUNT || !rects[sel] || le_mode == LE_MODE_CONTENT) return;
    const dim_block_t * b = &edit_dim[sel];
    float X = G.x0 + b->col * CELL_W + 3, Y = G.y0 + b->row * CELL_H + 3;
    float W = b->w * CELL_W - 6, H = b->h * CELL_H - 6;
    if (le_mode == LE_MODE_RESIZE) {
        for (int d = 0; d < 4; d++) if (grow_ok(d)) le_draw_grow_outline(dc, &G, d, X, Y, W, H);
    } else {
        lv_area_t hide = { (lv_coord_t)X, (lv_coord_t)Y, (lv_coord_t)(X + W), (lv_coord_t)(Y + H) };
        for (int i = 0; i < mv_ns; i++)
            le_draw_dashed_rect(dc, G.x0 + mv_step[i].col * CELL_W + 3, G.y0 + mv_step[i].row * CELL_H + 3, W, H, &hide);
        for (int k = 0; k < mv_nj; k++)
            le_draw_dashed_rect(dc, G.x0 + mv_jump[k].col * CELL_W + 3, G.y0 + mv_jump[k].row * CELL_H + 3, W, H, NULL);
    }
}

/* ---- header buttons ----------------------------------------------------- */
/* Trash can: hides the selected block (it comes back with "+ Blok"). */
static void on_hide_sel(lv_event_t * e) {
    (void)e;
    if (sel < 0 || sel >= DB_COUNT || !edit_dim[sel].visible) return;
    int i = sel;
    hole = edit_dim[i]; hole_of = i;             /* "+ Tegel" looks here first */
    edit_dim[i].visible = 0;
    if (rects[i]) { lv_obj_del(rects[i]); rects[i] = NULL; }
    sel = -1;
    update_sel_label();
    panel_update();
}
/* ---- Inhoud: the panel of the selected block ---- */
static void on_content(void * ud) {
    (void)ud;
    if (sel >= 0 && sel < DB_COUNT && rects[sel]) rect_name(sel);
    le_save_style(save_btn, screen_layout_editor_can_save());
}
static void panel_update(void) {
    if (!panel) return;
    tc_panel_t p = { .changed = on_content, .kind = TC_DIM };
    if (sel < 0 || sel >= DB_COUNT || !edit_dim[sel].visible) {
        p.note = tr("Tik op een Integratie-blok om te kiezen wat het laat zien. De andere blokken hebben een vaste inhoud.",
                    "Tap an Integratie block to choose what it shows. The other blocks have fixed content.");
    } else {
        int k = dim_integ_index(sel);
        p.title = dim_block_name(sel);
        if (k >= 0) p.c = &g_ct[k];
        else p.note = tr("Dit blok heeft een vaste inhoud.", "This block has fixed content.");
    }
    tc_panel_show(panel, &p);
}
static void set_mode(int m) {
    if (m == le_mode || !modal) return;
    int was = le_mode;
    le_mode = m;
    if (was == LE_MODE_CONTENT || m == LE_MODE_CONTENT) {
        if (panel) { lv_obj_del(panel); panel = NULL; }
        le_grid_init(&G, &pg);
        if (m == LE_MODE_CONTENT) panel = le_panel_create(&pg, &G);
        lv_obj_invalidate(pg.content);
        build_canvas_rects();
    }
    update_sel_label();
    panel_update();
}
static void on_mode(lv_event_t * e) {
    if (!close_modal && !reset_modal) set_mode((int)(intptr_t)lv_event_get_user_data(e));
}

static void update_sel_label(void) {
    if (!modal) return;
    int have = sel >= 0 && sel < DB_COUNT && edit_dim[sel].visible;
    ctl_rebuild();                               /* first: it works out where the block can go */
    le_set_subtitle(&pg, le_hint(have, le_mode, have && le_mode == LE_MODE_MOVE && mv_ns + mv_nj == 0));
    le_mode_style(mode_btn, have);
    le_save_style(save_btn, screen_layout_editor_can_save());
    le_icon_style(del_btn, have, UI_BAD);
    le_tabs_style(tab_btn, LE_TABS - 1);
    if (fx) lv_obj_invalidate(fx);
}

/* ---- "+ Blok": bring a hidden block back --------------------------------- */
static void close_chooser(void) {
    if (chooser_modal) {
        lv_obj_del(chooser_modal);
        chooser_modal = NULL;
    }
}

static void on_chooser_close(lv_event_t * e) {
    (void)e;
    close_chooser();
}

/* Where block idx can go: w x h or the largest smaller size that fits, not under min_w x min_h; first where the block was that
 * was hidden last. The same block, or a bar for a bar, gets exactly that place. 0: no room. */
static int find_room(int idx, int w, int h, int min_w, int min_h, dim_block_t * o) {
    if (w < min_w) w = min_w;
    if (h < min_h) h = min_h;
    if (hole.visible && (hole_of == idx || (is_bar(hole_of) && is_bar(idx))) && hole.w >= min_w && hole.h >= min_h &&
        !would_overlap(idx, hole.col, hole.row, hole.w, hole.h)) { *o = hole; return 1; }
    o->visible = 1;
    for (int size = w * h; size >= min_w * min_h; size--)
        for (int hh = h; hh >= min_h; hh--) {
            int ww = size / hh;
            if (size % hh || ww < min_w || ww > w) continue;
            o->w = ww; o->h = hh;
            if (hole.visible && ww <= hole.w && hh <= hole.h && !would_overlap(idx, hole.col, hole.row, ww, hh)) {
                o->col = hole.col; o->row = hole.row;
                return 1;
            }
            if (find_free_cell(idx, ww, hh, &o->col, &o->row)) return 1;
        }
    return 0;
}
static void no_room(void) {                      /* nothing is placed: never on top of another block */
    close_chooser();
    le_set_subtitle(&pg, tr("Geen ruimte: verberg eerst een tegel", "No room: hide a tile first"));
}
static void restore_block(int idx, const dim_block_t * at) {
    edit_dim[idx] = *at;
    close_chooser();
    build_canvas_rects();
    select_block(idx);
    if (dim_integ_index(idx) >= 0 && !g_ct[dim_integ_index(idx)].bind[0]) set_mode(LE_MODE_CONTENT);   /* the next thing to choose */
}

static void on_restore_block(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= DB_COUNT) return;
    int min_w, min_h; block_min(idx, &min_w, &min_h);
    int standing = is_bar(idx) && settings.dim_bars_vertical;
    dim_block_t at;
    if (find_room(idx, standing ? 1 : 3, standing ? 4 : 2, min_w, min_h, &at)) restore_block(idx, &at);
    else no_room();
}

/* An app that draws its own block (tile_app.h): the first Integratie block that is not placed, with this app. */
static int free_integ(void) {
    for (int k = 0; k < TILE_SLOT_DIM_N; k++) if (!edit_dim[dim_integ_block(k)].visible) return k;
    return -1;
}
static void on_add_app(lv_event_t * e) {
    const integration_meta_t * m = tile_slots_integration_at((int)(intptr_t)lv_event_get_user_data(e));
    int k = free_integ(), w = DIM_MIN_W, h = DIM_MIN_H;
    if (!m || k < 0 || !tile_app_dim_size(m->id, &w, &h)) { close_chooser(); return; }
    if (w < DIM_MIN_W) w = DIM_MIN_W;
    if (h < DIM_MIN_H) h = DIM_MIN_H;
    dim_block_t at;
    if (!find_room(dim_integ_block(k), w < 4 ? 4 : w, h < 3 ? 3 : h, w, h, &at)) { no_room(); return; }
    tc_clear(&g_ct[k]);
    snprintf(g_ct[k].bind, sizeof g_ct[k].bind, "%s", m->id);
    restore_block(dim_integ_block(k), &at);
}

static void open_add_modal(lv_event_t * e) {
    (void)e;
    close_chooser();

    chooser_modal = lv_obj_create(modal);
    lv_obj_set_size(chooser_modal, SCR_W, SCR_H);
    lv_obj_set_pos(chooser_modal, 0, 0);
    lv_obj_set_style_bg_color(chooser_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(chooser_modal, LV_OPA_60, 0);
    lv_obj_set_style_border_width(chooser_modal, 0, 0);
    lv_obj_set_style_radius(chooser_modal, 0, 0);
    lv_obj_clear_flag(chooser_modal, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * card = lv_obj_create(chooser_modal);
    lv_obj_set_size(card, SX(560), SY(420));
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_pad_all(card, SX(20), 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * title = lv_label_create(card);
    lv_obj_set_style_text_color(title, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(title, SF(20), 0);
    lv_label_set_text(title, tr("Tegel toevoegen", "Add tile"));
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t * b_close = lv_btn_create(card);
    lv_obj_set_size(b_close, SX(64), SY(40));
    lv_obj_align(b_close, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(b_close, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(b_close, 8, 0);
    lv_obj_add_event_cb(b_close, on_chooser_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t * cl = lv_label_create(b_close);
    lv_label_set_text(cl, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_color(cl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(cl, SF(16), 0);
    lv_obj_center(cl);

    /* Grid of hidden blocks */
    lv_obj_t * grid = lv_obj_create(card);
    lv_obj_set_size(grid, SX(520), SY(320));
    lv_obj_align(grid, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_opa(grid, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(grid, 0, 0);
    lv_obj_set_style_pad_all(grid, 4, 0);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_add_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(grid, LV_SCROLLBAR_MODE_AUTO); /* a bar whenever the list is longer than the window */
    lv_obj_set_scroll_dir(grid, LV_DIR_VER);                 /* up and down only: no empty sideways bar */

    /* A-Z by the name shown, as in the home editor's "+ Tegel" list. */
    int sorted[DB_COUNT];
    for (int i = 0; i < DB_COUNT; i++) {
        int k = i;
        while (k > 0 && strcasecmp(dim_block_name(sorted[k - 1]), dim_block_name(i)) > 0) {
            sorted[k] = sorted[k - 1];
            k--;
        }
        sorted[k] = i;
    }
    int hidden_count = 0, integ_offered = 0;
    for (int s = 0; s < DB_COUNT; s++) {
        int i = sorted[s];
#ifdef TOON1
        if (i == DB_CLIMATE) continue;     /* Toon 1 has no humidity / air sensor */
#endif
        if (edit_dim[i].visible) continue;
        if (i == DB_PRICES && !settings.dyn_elec) continue;     /* one price all day: nothing to show */
        /* the Integratie blocks: only the first one that is not placed ("Integratie", "Integratie 2", ...
         * sort in that order), so the list offers one more until all four are on the screen */
        if (dim_integ_index(i) >= 0) {
            if (integ_offered) continue;
            integ_offered = 1;
        }
        hidden_count++;
        lv_obj_t * btn = lv_btn_create(grid);
        lv_obj_set_size(btn, SX(160), SY(52));
        lv_obj_set_style_bg_color(btn, lv_color_hex(THEME_BTN_BG), 0);
        lv_obj_set_style_radius(btn, 10, 0);
        lv_obj_add_event_cb(btn, on_restore_block, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t * bl = lv_label_create(btn);
        lv_label_set_text(bl, dim_block_name(i));
        lv_obj_set_style_text_color(bl, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(bl, SF(15), 0);
        lv_obj_set_style_text_align(bl, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(bl, LV_LABEL_LONG_WRAP);        /* "Thermostat (round)" on a Toon 1: two lines */
        lv_obj_set_width(bl, SX(152));
        lv_obj_center(bl);
    }

    /* the apps with a block of their own, in the colour of the apps */
    int order[MAX_INSTALLED_INTEGRATIONS], ni = free_integ() < 0 ? 0 : tile_slots_integration_sorted(order, MAX_INSTALLED_INTEGRATIONS);
    for (int s = 0, w, h; s < ni; s++) {
        const integration_meta_t * m = tile_slots_integration_at(order[s]);
        if (!m || !tile_app_has(m->id) || !tile_app_dim_size(m->id, &w, &h)) continue;
        int there = 0;
        for (int k = 0; k < TILE_SLOT_DIM_N; k++) there |= edit_dim[dim_integ_block(k)].visible && !strcmp(g_ct[k].bind, m->id);
        if (there) continue;
        hidden_count++;
        lv_obj_t * btn = lv_btn_create(grid);
        lv_obj_set_size(btn, SX(160), SY(52));
        lv_obj_set_style_bg_color(btn, lv_color_hex(THEME_BTN_BG), 0);
        lv_obj_set_style_radius(btn, 10, 0);
        lv_obj_add_event_cb(btn, on_add_app, LV_EVENT_CLICKED, (void *)(intptr_t)order[s]);
        lv_obj_t * bl = lv_label_create(btn);
        lv_label_set_text(bl, tile_slots_integration_name(m));
        lv_obj_set_style_text_color(bl, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(bl, SF(15), 0);
        lv_obj_set_style_text_align(bl, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(bl, LV_LABEL_LONG_DOT);
        lv_obj_set_width(bl, SX(152));
        lv_obj_update_layout(bl);
        lv_coord_t two = 2 * lv_font_get_line_height(SF(15));       /* a long name: two lines, then "..." */
        if (lv_obj_get_height(bl) > two) lv_obj_set_height(bl, two);
        lv_obj_center(bl);
    }

    if (hidden_count == 0) {
        lv_obj_t * empty = lv_label_create(grid);
        lv_label_set_text(empty, tr("Alle blokken worden al getoond.", "All blocks are already shown."));
        lv_obj_set_style_text_color(empty, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(empty, SF(16), 0);
    }
}

/* ---- save, close, tabs --------------------------------------------------- */
static void destroy_ui(void) {
    close_chooser();
    if (modal) { lv_obj_del(modal); modal = NULL; }
    for (int i = 0; i < DB_COUNT; i++) rects[i] = NULL;
    close_modal = reset_modal = NULL; fx = NULL;
    save_btn = del_btn = add_btn = reset_btn = panel = NULL;
    memset(mode_btn, 0, sizeof mode_btn);
    for (int i = 0; i < LE_TABS; i++) tab_btn[i] = NULL;
    n_ctl = 0;
    memset(&pg, 0, sizeof pg);
    sel = -1;
}
/* Close for good: the working copies of this editor and of the home editor are dropped. */
static void on_cancel(lv_event_t * e) {
    (void)e;
    destroy_ui();
    have_copy = 0;
    screen_layout_editor_discard();
}
void screen_dim_layout_editor_close(void) { on_cancel(NULL); }
void screen_dim_layout_editor_discard(void) { have_copy = 0; }
void screen_dim_layout_editor_commit(void) {
    if (!have_copy) return;
    int blocks = dim_diff(), ask = 0, content = ct_changed();
    for (int k = 0; k < TILE_SLOT_DIM_N; k++) ask |= tc_apply(&g_ct[k], tile_slot_dim_k(k));
    if (content) settings_save();
    tc_ask(ask);
    if (!blocks) return;
    for (int i = 0; i < DB_COUNT; i++) g_dim_blocks[i] = edit_dim[i];
    dim_layout_save();
}

/* Opslaan: both editors are one session (screen_layout_editor.c). */
static void on_save(lv_event_t * e) { (void)e; screen_layout_editor_save_all(modal); }

/* The close popup: the X (or a home tab) with unsaved changes. */
static void on_close_apply(lv_event_t * e) { (void)e; on_save(NULL); }
static void on_close_continue(lv_event_t * e) { (void)e; if (close_modal) { lv_obj_del(close_modal); close_modal = NULL; } }
static void on_close_keep_old(lv_event_t * e) {
    (void)e;
    on_cancel(NULL);                             /* the working copies are dropped, nothing is saved */
}
static void show_close_popup(void) {
    if (close_modal || reset_modal || !modal) return;
    close_modal = le_popup(modal, tr("Sluiten zonder toepassen?", "Close without applying?"),
                           tr("Je wijzigingen gaan verloren. De oude indeling blijft.", "Your changes are lost. The old layout stays."),
                           tr("Wijzigingen toepassen", "Apply changes"), on_close_apply,
                           tr("Verder bewerken", "Keep editing"), on_close_continue,
                           tr("Behoud oude indeling", "Keep old layout"), on_close_keep_old);
}
static int on_page_close(void * ud) {
    (void)ud;
    if (reset_modal) { lv_obj_del(reset_modal); reset_modal = NULL; }   /* the X is no answer to that question: unsaved changes are asked about */
    if (close_modal) { on_cancel(NULL); return 1; }   /* a second X while the question is up closes (STYLEGUIDE 9.5) */
    if (!any_changed()) { on_cancel(NULL); return 1; }
    show_close_popup();
    return 1;
}

static void on_tab(lv_event_t * e) {
    int t = (int)(intptr_t)lv_event_get_user_data(e);
    if (close_modal || reset_modal || t >= LAYOUT_PAGES) return;
    destroy_ui();                                /* the edits stay: the home editor is part of the same session */
    screen_layout_editor_switch(t);
}

/* "Gebruik standaard": put the default dim layout back (restarts the UI, behind the note "Indeling wordt toegepast"). */
static void restart_now(void) { ui_request_restart(); }
static void on_reset_do(lv_event_t * e) {
    (void)e;
    /* one editing session: the home pages' unsaved edits go along, they are not lost in the restart */
    if (screen_layout_editor_changed()) screen_layout_editor_commit();
    dim_layout_reset_default();
    dim_layout_save();
    fprintf(stderr, "[dim-layout] reset to the default layout — restarting UI\n");
    le_apply_then(modal, tr("Indeling wordt toegepast", "Applying the layout"), restart_now);
}
static void on_reset_no(lv_event_t * e) { (void)e; if (reset_modal) { lv_obj_del(reset_modal); reset_modal = NULL; } }
static void on_reset(lv_event_t * e) {
    (void)e;
    if (close_modal || reset_modal || !modal) return;
    reset_modal = le_popup(modal, tr("Standaard dim-indeling?", "Default dim layout?"),
                           screen_layout_editor_changed()
                               ? tr("De dim-indeling wordt teruggezet, je wijzigingen op het hoofdscherm worden toegepast en de app start opnieuw.",
                                    "The dim layout is reset, your home screen changes are applied and the app restarts.")
                               : tr("De dim-indeling wordt teruggezet en de app start opnieuw.", "The dim layout is reset and the app restarts."),
                           tr("Annuleer", "Cancel"), on_reset_no,
                           tr("Standaard terugzetten", "Reset to default"), on_reset_do, NULL, NULL);
}

static void dots_draw(lv_event_t * e) { le_draw_dots(lv_event_get_draw_ctx(e), &G); }
static void on_bg_click(lv_event_t * e) { (void)e; if (sel >= 0 && !close_modal && !reset_modal) select_block(-1); }

lv_obj_t * screen_dim_layout_editor_create(void) {
    lv_obj_t * scr = lv_obj_create(NULL);
    lv_scr_load(scr);
    screen_dim_layout_editor_show();
    return scr;
}

void screen_dim_layout_editor_show(void) {
    screen_layout_editor_discard();              /* a new session */
    show_impl(0);
}
/* In Inhoud, with the Integratie block of this slot selected. */
void screen_dim_layout_editor_show_slot(int slot) {
    screen_dim_layout_editor_show();
    set_mode(LE_MODE_CONTENT);
    int k = tile_slot_dim_index(slot);
    if (k >= 0 && edit_dim[dim_integ_block(k)].visible) select_block(dim_integ_block(k));
}
/* From the home editor's Dimscherm tab: open with the edits made so far. */
void screen_dim_layout_editor_switch(void) { show_impl(1); }

static void show_impl(int keep) {
    if (modal) lv_obj_del(modal);
    modal = NULL; chooser_modal = NULL; close_modal = NULL; reset_modal = NULL; fx = NULL; sel = -1;
    save_btn = del_btn = add_btn = reset_btn = panel = NULL; n_ctl = 0;
    memset(mode_btn, 0, sizeof mode_btn);
    for (int i = 0; i < LE_TABS; i++) tab_btn[i] = NULL;
    for (int i = 0; i < DB_COUNT; i++) rects[i] = NULL;
    if (!(keep && have_copy)) {
        for (int i = 0; i < DB_COUNT; i++) edit_dim[i] = g_dim_blocks[i];
        for (int k = 0; k < TILE_SLOT_DIM_N; k++) tc_load(&g_ct[k], tile_slot_dim_k(k));
        have_copy = 1;
        hole.visible = 0;
        if (!keep && le_mode == LE_MODE_CONTENT) le_mode = LE_MODE_RESIZE;
    }

    /* The page frame: title, subtitle, Opslaan and the X, on the display's top layer. */
    pg = ui_page_create(tr("Dim indeling", "Dim layout"), UI_PAGE_OVERLAY);
    modal = pg.root;
    ui_page_set_on_close(&pg, on_page_close, NULL);
    save_btn = ui_page_add_button_ex(&pg, tr("Opslaan", "Save"), on_save, NULL, UI_PAGE_BTN_ACCENT, 0);
    le_mode_build(&pg, mode_btn, on_mode);
    del_btn = le_header_icon(&pg, 0, LV_SYMBOL_TRASH, on_hide_sel);
    le_grid_init(&G, &pg);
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

    lv_obj_t * row = le_bottom_row(modal);
    le_tabs_build(row, tab_btn, on_tab);
    add_btn = le_bot_btn(row, tr("+ Tegel", "+ Tile"), open_add_modal, NULL);
    lv_obj_t * rs = reset_btn = le_bot_btn(row, tr("Gebruik standaard", "Use default"), on_reset, NULL);
    lv_obj_set_flex_grow(rs, 1);
    update_sel_label();
    panel_update();
}

#ifdef SIM
/* ---- test hooks for the sim self-test (sim.c, `layouttest`) ----------------------------------------- */
int screen_dim_layout_editor_sim_geo(int * x0, int * y0, int * cw, int * ch) {
    if (!modal) return 0;
    *x0 = G.x0; *y0 = G.y0; *cw = G.cw; *ch = G.ch;
    return 1;
}
/* 0 Verplaats, 1 Formaat, -1 Inhoud, -2 its panel, 2 trash, 3 Opslaan, 4..6 and 7 the tabs of pages 1..3 and Dimscherm, -4 and -5 those of pages 4 and 5, 8 X, 9 the close popup, 11 + Tegel,
 * 12 Gebruik standaard, 13 the reset popup, 14 the first button of the + Tegel list, 20+i the rect of block i */
lv_obj_t * screen_dim_layout_editor_sim_obj(int which) {
    if (!modal) return NULL;
    if (which >= 20) return which - 20 < DB_COUNT ? rects[which - 20] : NULL;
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
    case 11: return add_btn;
    case 12: return reset_btn;
    case 13: return reset_modal;
    case 14: {
        lv_obj_t * card = chooser_modal ? lv_obj_get_child(chooser_modal, 0) : NULL;
        lv_obj_t * grid = card ? lv_obj_get_child(card, 2) : NULL;
        return grid ? lv_obj_get_child(grid, 0) : NULL;
    }
    }
    return NULL;
}
lv_obj_t * screen_dim_layout_editor_sim_popup_btn(int i) {
    lv_obj_t * m = close_modal ? close_modal : reset_modal;
    if (!m) return NULL;
    lv_obj_t * card = lv_obj_get_child(m, 0);
    lv_obj_t * row = card ? lv_obj_get_child(card, 2) : NULL;
    return row ? lv_obj_get_child(row, i) : NULL;
}
const char * screen_dim_layout_editor_sim_subtitle(void) { return modal && pg.subtitle ? lv_label_get_text(pg.subtitle) : ""; }
int screen_dim_layout_editor_sim_block(int i, int * col, int * row, int * w, int * h) {   /* 1 = visible */
    if (!modal || i < 0 || i >= DB_COUNT) return -1;
    *col = edit_dim[i].col; *row = edit_dim[i].row; *w = edit_dim[i].w; *h = edit_dim[i].h;
    return edit_dim[i].visible;
}
/* For the simulator: open the "+ Tegel" list of the open dim editor. */
void screen_dim_layout_editor_sim_add(void) { if (modal) open_add_modal(NULL); }
#endif
