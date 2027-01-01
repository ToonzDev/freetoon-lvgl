/* layout_edit_ui.c: the parts the two layout editors share. See layout_edit_ui.h. */
#include "layout_edit_ui.h"
#include "ui_page.h"
#include "display.h"
#include "layout.h"
#include "settings.h"
#include "theme.h"
#include "i18n.h"
#include "ui_style.h"
#include <math.h>
#include <string.h>

#define MODE_X 345   /* design px: left edge of the Verplaats | Formaat | Inhoud switch in the header */
#define MODE_W 370
#define PANEL_W 390  /* design px: the panel of Inhoud */

int le_mode = LE_MODE_RESIZE;

void le_grid_init(le_grid_t * g, const ui_page_t * pg) {
    g->x0 = LE_EDGE_X;
    g->y0 = lv_obj_get_height(pg->header) + 2;
    g->cw = (DISP_HOR - 2 * LE_EDGE_X - (le_mode == LE_MODE_CONTENT ? SX(PANEL_W) + SX(10) : 0)) / LAYOUT_COLS;
    g->ch = (DISP_VER - g->y0 - LE_BOT_H - 4) / LAYOUT_ROWS;
}

lv_obj_t * le_panel_create(const ui_page_t * pg, const le_grid_t * g) {
    lv_obj_t * p = lv_obj_create(pg->root);
    lv_obj_set_size(p, SX(PANEL_W), g->ch * LAYOUT_ROWS - 6);
    lv_obj_set_pos(p, DISP_HOR - LE_EDGE_X - SX(PANEL_W), g->y0 + 3);
    lv_obj_set_style_radius(p, 14, 0);
    lv_obj_set_style_bg_color(p, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(p, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_shadow_width(p, 0, 0);
    return p;
}

/* ---- header ------------------------------------------------------------ */
void le_mode_build(ui_page_t * pg, lv_obj_t * btn[LE_MODES], lv_event_cb_t cb) {
    const int h = DISP_VER < 600 ? 46 : 50;
    lv_obj_t * c = lv_obj_create(pg->header);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, SX(MODE_W), h);
    lv_obj_set_pos(c, SX(MODE_X), SY(12));
    lv_obj_set_style_bg_color(c, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, 12, 0);
    lv_obj_set_style_pad_all(c, 4, 0);
    lv_obj_set_style_pad_column(c, 0, 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    int wl[LE_MODES], room = SX(MODE_W) - 8;
    for (int m = 0; m < LE_MODES; m++) {
        lv_obj_t * b = lv_btn_create(c);
        btn[m] = b;
        lv_obj_set_height(b, h - 8);
        lv_obj_set_style_radius(b, 9, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_pad_all(b, 0, 0);
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)m);
        lv_obj_t * l = lv_label_create(b);
        lv_label_set_text(l, m == LE_MODE_MOVE ? tr("Verplaats", "Move") : m == LE_MODE_RESIZE ? tr("Formaat", "Size") : tr("Inhoud", "Content"));
        lv_obj_set_style_text_font(l, UI_FONT_LABEL, 0);
        lv_obj_center(l);
        wl[m] = lv_txt_get_width(lv_label_get_text(l), (uint32_t)strlen(lv_label_get_text(l)), UI_FONT_LABEL, 0, LV_TEXT_FLAG_NONE);
        room -= wl[m];
    }
    for (int m = 0; m < LE_MODES; m++) lv_obj_set_width(btn[m], wl[m] + room / LE_MODES);   /* as much room around each word, whatever its length */
}

lv_obj_t * le_banner(lv_obj_t * parent, const char * text) {
    lv_obj_t * b = lv_obj_create(parent);
    lv_obj_set_size(b, LV_SIZE_CONTENT, 36);
    lv_obj_set_style_pad_hor(b, 18, 0);
    lv_obj_set_style_pad_ver(b, 0, 0);
    lv_obj_set_style_radius(b, 18, 0);
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_ACCENT), 0);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, UI_FONT_BODY, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(l);
    lv_obj_update_layout(b);
    lv_obj_align(b, LV_ALIGN_TOP_MID, 0, DISP_VER - LE_BOT_H - 36 - 12);
    return b;
}

lv_obj_t * le_header_icon(ui_page_t * pg, int slot, const char * symbol, lv_event_cb_t cb) {
    const int h = DISP_VER < 600 ? 46 : 50, w = h + 6;
    lv_obj_t * b = lv_btn_create(pg->header);
    lv_obj_set_size(b, w, h);
    lv_obj_set_pos(b, SX(MODE_X) + SX(MODE_W) + 8 + slot * (w + 8), SY(12));
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, symbol);
    lv_obj_set_style_text_font(l, UI_FONT_LABEL, 0);
    lv_obj_center(l);
    return b;
}

void le_mode_style(lv_obj_t * btn[LE_MODES], int selected) {
    for (int m = 0; m < LE_MODES; m++) {
        lv_obj_t * b = btn[m];
        if (!b) continue;
        lv_obj_t * l = lv_obj_get_child(b, 0);
        int can = selected || m == LE_MODE_CONTENT || le_mode == LE_MODE_CONTENT;   /* from Inhoud you can always go back */
        int on = can && m == le_mode;
        lv_obj_set_style_bg_color(b, lv_color_hex(THEME_ACCENT_BLUE), 0);
        lv_obj_set_style_bg_opa(b, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(!can ? THEME_TEXT_MUTED : on ? THEME_BG : THEME_TEXT_HI), 0);
        if (can) lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE); else lv_obj_clear_flag(b, LV_OBJ_FLAG_CLICKABLE);
    }
}

const char * le_hint(int selected, int mode, int no_room) {
    if (!selected) return tr("Tik een tegel om te selecteren", "Tap a tile to select it");
    if (mode == LE_MODE_CONTENT) return tr("Kies rechts wat de tegel toont", "Choose on the right what it shows");
    if (mode == LE_MODE_MOVE)
        return no_room ? tr("Geen vrije plek voor deze tegel", "No free place for this tile")
                       : tr("Tik een stippel-tegel om te verplaatsen", "Tap a dashed tile to move");
    return tr("Kies + of - om de grootte te wijzigen", "Tap + or - to change the size");
}

void le_set_subtitle(ui_page_t * pg, const char * text) {
    ui_page_set_subtitle(pg, text);
    if (pg->subtitle) lv_obj_set_width(pg->subtitle, SX(MODE_X) - SX(24) - SX(8));
}

void le_save_style(lv_obj_t * btn, int changed) {
    if (!btn) return;
    lv_obj_t * l = lv_obj_get_child(btn, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(changed ? THEME_BTN_ACCENT : THEME_BTN_BG), 0);
    if (l) lv_obj_set_style_text_color(l, lv_color_hex(changed ? THEME_TEXT_HI : THEME_TEXT_MUTED), 0);
    if (changed) lv_obj_clear_state(btn, LV_STATE_DISABLED); else lv_obj_add_state(btn, LV_STATE_DISABLED);
}

void le_icon_style(lv_obj_t * btn, int enabled, uint32_t on_color) {
    if (!btn) return;
    lv_obj_t * l = lv_obj_get_child(btn, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(THEME_BTN_BG), 0);
    if (l) lv_obj_set_style_text_color(l, lv_color_hex(enabled ? on_color : THEME_TEXT_MUTED), 0);
    if (enabled) lv_obj_clear_state(btn, LV_STATE_DISABLED); else lv_obj_add_state(btn, LV_STATE_DISABLED);
}

/* ---- bottom row -------------------------------------------------------- */
lv_obj_t * le_bottom_row(lv_obj_t * parent) {
    lv_obj_t * row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, DISP_HOR - 2 * LE_EDGE_X, 48);
    lv_obj_set_pos(row, LE_EDGE_X, DISP_VER - LE_BOT_H);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 6, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    return row;
}

lv_obj_t * le_bot_btn(lv_obj_t * row, const char * txt, lv_event_cb_t cb, void * ud) {
    lv_obj_t * b = lv_btn_create(row);
    lv_obj_set_size(b, LV_SIZE_CONTENT, 48);
    lv_obj_set_style_pad_hor(b, 12, 0);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, UI_FONT_LABEL, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(l);
    return b;
}

void le_tabs_build(lv_obj_t * row, lv_obj_t * tab[LE_TABS], lv_event_cb_t cb) {
    const char * names[LE_TABS] = {
        tr("Pagina 1", "Page 1"), "2", "3", "4", "5", tr("Dimscherm", "Dim screen") };   /* short: two more buttons stand in this row */
    _Static_assert(LE_TABS == LAYOUT_PAGES + 1, "a tab for every home page and one for the dim screen");
    for (int i = 0; i < LE_TABS; i++) {
        tab[i] = le_bot_btn(row, names[i], cb, (void *)(intptr_t)i);
        lv_obj_set_style_min_width(tab[i], 48, 0);
    }
}

void le_tabs_style(lv_obj_t * tab[LE_TABS], int active) {
    for (int i = 0; i < LE_TABS; i++) {
        if (!tab[i]) continue;
        int on = i == active;
        lv_obj_set_style_bg_color(tab[i], lv_color_hex(on ? THEME_ACCENT_BLUE : THEME_BTN_BG), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(tab[i], 0), lv_color_hex(on ? THEME_BG : THEME_TEXT_HI), 0);
    }
}

/* ---- tiles and their buttons ------------------------------------------- */
void le_rect_style(lv_obj_t * r, int state) {
    if (!r) return;
    lv_obj_set_style_bg_color(r, lv_color_hex(state == 2 ? THEME_ROW_BG : THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(r, lv_color_hex(state == 0 ? THEME_BORDER : THEME_ACCENT_BLUE), 0);
    lv_obj_set_style_border_width(r, state == 0 ? 1 : 3, 0);
}

void le_rect_name(lv_obj_t * r, const char * name, int fixed, int rotating) {
    lv_obj_t * l = r ? lv_obj_get_child(r, 0) : NULL;
    if (!l) return;
    int content = le_mode == LE_MODE_CONTENT;
    lv_label_set_text(l, name);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_font(l, content ? UI_FONT_CAPTION : UI_FONT_BODY, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(content && fixed ? THEME_TEXT_DIM : THEME_TEXT_HI), 0);
    while (lv_obj_get_child_cnt(r) > 1) lv_obj_del(lv_obj_get_child(r, 1));
    for (int k = 0; rotating && k < 3; k++) {
        lv_obj_t * d = lv_obj_create(r);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, 6, 6);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(d, lv_color_hex(k ? THEME_TEXT_MUTED : THEME_TEXT_HI), 0);
        lv_obj_clear_flag(d, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(d, LV_ALIGN_BOTTOM_LEFT, 2 + k * 11, -2);
    }
}

int le_ctl_d(void) { return DISP_VER < 600 ? 30 : 34; }

lv_obj_t * le_round_btn(lv_obj_t * parent, int cx, int cy, int plus, lv_event_cb_t cb, void * ud) {
    const int d = le_ctl_d();
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_size(b, d, d);
    lv_obj_set_pos(b, cx - d / 2, cy - d / 2);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(plus ? THEME_ACCENT_BLUE : THEME_BTN_BG), 0);
    lv_obj_set_style_border_color(b, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(b, plus ? 0 : 2, 0);
    lv_obj_set_ext_click_area(b, 8);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, plus ? LV_SYMBOL_PLUS : LV_SYMBOL_MINUS);
    lv_obj_set_style_text_font(l, UI_FONT_BODY, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(plus ? THEME_BG : THEME_TEXT_HI), 0);
    lv_obj_center(l);
    return b;
}

lv_obj_t * le_round_icon(lv_obj_t * parent, int cx, int cy, const char * symbol, lv_event_cb_t cb, void * ud) {
    const int d = le_ctl_d();
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_size(b, d, d);
    lv_obj_set_pos(b, cx - d / 2, cy - d / 2);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_ACCENT_BLUE), 0);
    if (cb) { lv_obj_set_ext_click_area(b, 8); lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud); }
    else lv_obj_clear_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, symbol);
    lv_obj_set_style_text_font(l, UI_FONT_BODY, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_BG), 0);
    lv_obj_center(l);
    return b;
}

lv_obj_t * le_target(lv_obj_t * parent, int x, int y, int w, int h, lv_event_cb_t cb, void * ud) {
    lv_obj_t * t = lv_obj_create(parent);
    lv_obj_remove_style_all(t);
    lv_obj_set_size(t, w, h);
    lv_obj_set_pos(t, x, y);
    lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(t, cb, LV_EVENT_CLICKED, ud);
    return t;
}

void le_plus_pos(const le_grid_t * g, int dir, int tx, int ty, int tw, int th, int * cx, int * cy) {
    switch (dir) {
    case LE_D_RIGHT:  *cx = tx + tw + g->cw / 2 - 3; *cy = ty + th / 2; break;
    case LE_D_LEFT:   *cx = tx - g->cw / 2 + 3;      *cy = ty + th / 2; break;
    case LE_D_BOTTOM: *cx = tx + tw / 2; *cy = ty + th + g->ch / 2 - 3; break;
    default:          *cx = tx + tw / 2; *cy = ty - g->ch / 2 + 3;      break;
    }
}

void le_minus_pos(int dir, int tx, int ty, int tw, int th, int * cx, int * cy) {
    const int inset = le_ctl_d() / 2 + 4;
    switch (dir) {
    case LE_D_RIGHT:  *cx = tx + tw - inset; *cy = ty + th / 2; break;
    case LE_D_LEFT:   *cx = tx + inset;      *cy = ty + th / 2; break;
    case LE_D_BOTTOM: *cx = tx + tw / 2; *cy = ty + th - inset; break;
    default:          *cx = tx + tw / 2; *cy = ty + inset;      break;
    }
}

/* ---- drawing ----------------------------------------------------------- */
void le_draw_dots(lv_draw_ctx_t * dc, const le_grid_t * g) {
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(THEME_BORDER);
    d.bg_opa = LV_OPA_COVER;
    d.radius = LV_RADIUS_CIRCLE;
    for (int c = 0; c <= LAYOUT_COLS; c++)
        for (int r = 0; r <= LAYOUT_ROWS; r++) {
            int x = g->x0 + c * g->cw, y = g->y0 + r * g->ch;
            lv_area_t a = { x - 1, y - 1, x + 1, y + 1 };
            lv_draw_rect(dc, &d, &a);
        }
}

static void fx_line(lv_draw_ctx_t * dc, lv_point_t a, lv_point_t b, int w) {
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_hex(THEME_ACCENT_BLUE); d.width = (lv_coord_t)w; d.opa = LV_OPA_COVER;
    d.round_start = 1; d.round_end = 1;
    lv_draw_line(dc, &d, &a, &b);
}
#define FX_MAXPTS 40
/* Walk the polyline in steps of 2 px and draw 6 on, 4 off. A piece whose end lies inside `hide` is skipped. */
static void fx_dashed(lv_draw_ctx_t * dc, const float (*pt)[2], int n, const lv_area_t * hide) {
    float acc = 0;
    lv_point_t last = { (lv_coord_t)pt[0][0], (lv_coord_t)pt[0][1] };
    for (int i = 1; i < n; i++) {
        float x0 = pt[i - 1][0], y0 = pt[i - 1][1], x1 = pt[i][0], y1 = pt[i][1];
        /* the outline is straight lines and short arcs: the sum of the two distances is close enough as a length
         * (and keeps sqrtf and fmodf out of the device's libm imports, see the abi baseline) */
        float len = fabsf(x1 - x0) + fabsf(y1 - y0);
        int steps = (int)(len / 2.0f) + 1;
        for (int s = 1; s <= steps; s++) {
            float f = (float)s / steps;
            lv_point_t cur = { (lv_coord_t)(x0 + (x1 - x0) * f + 0.5f), (lv_coord_t)(y0 + (y1 - y0) * f + 0.5f) };
            int inside = hide && cur.x > hide->x1 + 1 && cur.x < hide->x2 - 1 && cur.y > hide->y1 + 1 && cur.y < hide->y2 - 1;
            if (!inside && ((int)acc % 10) < 6) fx_line(dc, last, cur, 2);
            acc += len / steps;
            last = cur;
        }
    }
}
static int fx_arc(float (*pt)[2], int n, float cx, float cy, float a0, float a1) {
    for (int k = 0; k <= 6 && n < FX_MAXPTS; k++) {
        float a = (a0 + (a1 - a0) * k / 6.0f) * 3.14159265f / 180.0f;
        pt[n][0] = cx + LE_TILE_R * cosf(a); pt[n][1] = cy + LE_TILE_R * sinf(a); n++;
    }
    return n;
}
static int fx_pt(float (*pt)[2], int n, float x, float y) { if (n < FX_MAXPTS) { pt[n][0] = x; pt[n][1] = y; n++; } return n; }

/* The outline of the tile (X,Y,W,H) after it grows one cell in direction dir. It starts at the corners
 * of the tile and has the same round corners, so it reads as the new tile. */
void le_draw_grow_outline(lv_draw_ctx_t * dc, const le_grid_t * g, int dir, float X, float Y, float W, float H) {
    float pt[FX_MAXPTS][2]; int n = 0; const float r = LE_TILE_R, cw = g->cw, ch = g->ch;
    if (dir == LE_D_RIGHT) {
        n = fx_pt(pt, n, X + W - r, Y); n = fx_pt(pt, n, X + W + cw - r, Y);
        n = fx_arc(pt, n, X + W + cw - r, Y + r, -90, 0); n = fx_pt(pt, n, X + W + cw, Y + H - r);
        n = fx_arc(pt, n, X + W + cw - r, Y + H - r, 0, 90); n = fx_pt(pt, n, X + W - r, Y + H);
    } else if (dir == LE_D_LEFT) {
        n = fx_pt(pt, n, X + r, Y); n = fx_pt(pt, n, X - cw + r, Y);
        n = fx_arc(pt, n, X - cw + r, Y + r, -90, -180); n = fx_pt(pt, n, X - cw, Y + H - r);
        n = fx_arc(pt, n, X - cw + r, Y + H - r, 180, 90); n = fx_pt(pt, n, X + r, Y + H);
    } else if (dir == LE_D_BOTTOM) {
        n = fx_pt(pt, n, X, Y + H - r); n = fx_pt(pt, n, X, Y + H + ch - r);
        n = fx_arc(pt, n, X + r, Y + H + ch - r, 180, 90); n = fx_pt(pt, n, X + W - r, Y + H + ch);
        n = fx_arc(pt, n, X + W - r, Y + H + ch - r, 90, 0); n = fx_pt(pt, n, X + W, Y + H - r);
    } else {
        n = fx_pt(pt, n, X, Y + r); n = fx_pt(pt, n, X, Y - ch + r);
        n = fx_arc(pt, n, X + r, Y - ch + r, 180, 270); n = fx_pt(pt, n, X + W - r, Y - ch);
        n = fx_arc(pt, n, X + W - r, Y - ch + r, 270, 360); n = fx_pt(pt, n, X + W, Y + r);
    }
    fx_dashed(dc, (const float (*)[2])pt, n, NULL);
}

void le_draw_dashed_rect(lv_draw_ctx_t * dc, float X, float Y, float W, float H, const lv_area_t * hide) {
    float pt[FX_MAXPTS][2]; int n = 0; const float r = LE_TILE_R;
    n = fx_pt(pt, n, X + r, Y); n = fx_pt(pt, n, X + W - r, Y);
    n = fx_arc(pt, n, X + W - r, Y + r, -90, 0);   n = fx_pt(pt, n, X + W, Y + H - r);
    n = fx_arc(pt, n, X + W - r, Y + H - r, 0, 90); n = fx_pt(pt, n, X + r, Y + H);
    n = fx_arc(pt, n, X + r, Y + H - r, 90, 180);   n = fx_pt(pt, n, X, Y + r);
    n = fx_arc(pt, n, X + r, Y + r, 180, 270);      n = fx_pt(pt, n, X + r, Y);
    fx_dashed(dc, (const float (*)[2])pt, n, hide);
}

/* ---- applying -------------------------------------------------------------- */
static void (*g_apply)(void);
static int g_applying;
static void apply_tick(lv_timer_t * t) {
    (void)t;
    void (*f)(void) = g_apply;
    g_apply = NULL;
    if (f) f();                                /* saves and restarts the UI: does not come back on the Toon */
    g_applying = 0;
}
int le_applying(void) { return g_applying; }
void le_apply_then(lv_obj_t * parent, const char * text, void (*apply)(void)) {
    if (g_applying || !parent || !apply) return;
    g_applying = 1;
    lv_obj_t * back = lv_obj_create(parent);     /* full-screen backdrop that catches every touch */
    lv_obj_set_size(back, DISP_HOR, DISP_VER);
    lv_obj_set_pos(back, 0, 0);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(back, LV_OPA_60, 0);
    lv_obj_set_style_border_width(back, 0, 0);
    lv_obj_set_style_radius(back, 0, 0);
    lv_obj_clear_flag(back, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_CHAIN);

    lv_obj_t * card = lv_obj_create(back);
    lv_obj_set_size(card, DISP_HOR * 62 / 100, 150);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_pad_all(card, 24, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * sp = lv_spinner_create(card, 1000, 60);
    lv_obj_set_size(sp, 56, 56);
    lv_obj_align(sp, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_arc_width(sp, 6, LV_PART_MAIN);
    lv_obj_set_style_arc_width(sp, 6, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(sp, lv_color_hex(THEME_BTN_BG), LV_PART_MAIN);
    lv_obj_set_style_arc_color(sp, lv_color_hex(THEME_ACCENT_BLUE), LV_PART_INDICATOR);
    lv_obj_t * t = lv_label_create(card);
    lv_label_set_text(t, text);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(t, DISP_HOR * 62 / 100 - 48 - 56 - 20);
    lv_obj_set_style_text_font(t, UI_FONT_TITLE, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 76, 0);

    g_apply = apply;
    lv_timer_t * tm = lv_timer_create(apply_tick, 150, NULL);   /* let the note be drawn first */
    lv_timer_set_repeat_count(tm, 1);
}

/* ---- popup ------------------------------------------------------------- */
static void popup_btn(lv_obj_t * row, const char * txt, lv_event_cb_t cb, int primary) {
    lv_obj_t * b = lv_btn_create(row);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_height(b, 48);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(primary ? THEME_ACCENT_BLUE : THEME_BTN_BG), 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(l, UI_FONT_LABEL, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(primary ? THEME_BG : THEME_TEXT_HI), 0);
    lv_obj_center(l);
}

lv_obj_t * le_popup(lv_obj_t * parent, const char * title, const char * body,
                    const char * l0, lv_event_cb_t c0, const char * l1, lv_event_cb_t c1,
                    const char * l2, lv_event_cb_t c2) {
    lv_obj_t * back = lv_obj_create(parent);     /* full-screen backdrop that catches every touch */
    lv_obj_set_size(back, DISP_HOR, DISP_VER);
    lv_obj_set_pos(back, 0, 0);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(back, LV_OPA_60, 0);
    lv_obj_set_style_border_width(back, 0, 0);
    lv_obj_set_style_radius(back, 0, 0);
    lv_obj_clear_flag(back, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_CHAIN);
    ui_page_raise_header(parent);                /* the X of the editor stays on top: a second X closes (STYLEGUIDE 9.5) */

    lv_obj_t * card = lv_obj_create(back);
    lv_obj_set_size(card, DISP_HOR * 82 / 100, 190);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_pad_all(card, 24, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * t = lv_label_create(card);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_font(t, UI_FONT_TITLE, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_t * b = lv_label_create(card);
    lv_label_set_text(b, body);
    lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);   /* two lines fit between the title and the buttons */
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_style_text_font(b, UI_FONT_BODY, 0);
    lv_obj_set_style_text_color(b, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, 0, 42);
    lv_obj_update_layout(card);
    int extra = lv_obj_get_height(b) - 2 * lv_font_get_line_height(UI_FONT_BODY);
    if (extra > 0) { lv_obj_set_height(card, 190 + extra); lv_obj_center(card); }   /* a longer text */

    lv_obj_t * row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), 48);
    lv_obj_align(row, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 8, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    const char * lab[3] = { l0, l1, l2 };
    lv_event_cb_t cb[3] = { c0, c1, c2 };
    int last = 2;
    while (last > 0 && !lab[last]) last--;
    for (int i = 0; i < 3; i++) if (lab[i]) popup_btn(row, lab[i], cb[i], i == last);
    return back;
}
