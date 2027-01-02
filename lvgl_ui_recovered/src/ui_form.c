/*
 * ui_form.c - the parts of a settings form (see ui_form.h and STYLEGUIDE.md section 9).
 *
 * Layout is a cursor over design px: items are placed left to right in 1..3 columns, a row is as
 * high as its tallest item. Nothing here reads a size back from LVGL (it lays out later), except
 * the height of a wrapped note, which is measured with lv_obj_update_layout() on that one label.
 */
#include "ui_form.h"
#include "display.h"
#include "theme.h"
#include "ui_lazy.h"
#include "hostparse.h"
#include "ui_page.h"      /* UI_PAGE_HEADER_FLAG: a popup keeps the page's X on top */
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

/* ---- the cursor ---- */

ui_form_t ui_form_begin(lv_obj_t * parent, int x, int y, int w) {
    ui_form_t f;
    memset(&f, 0, sizeof f);
    f.parent = parent;
    f.x = x; f.y = y; f.w = w;
    f.cols = 1;
    f.gap = UI_FORM_GAP;
    return f;
}

static void row_end(ui_form_t * f) {
    for (int i = 0; i < f->n_cards; i++)             /* blocks side by side are equally high */
        if (f->row_cards[i]) lv_obj_set_height(f->row_cards[i], SY(f->row_h));
    f->n_cards = 0;
    if (f->col > 0 || f->row_h > 0) f->y += f->row_h + f->gap;
    f->col = 0;
    f->row_h = 0;
}

void ui_form_newline(ui_form_t * f) { row_end(f); }

void ui_form_cols(ui_form_t * f, int n) {
    row_end(f);
    if (n < 1) n = 1;
    if (n > UI_FORM_MAX_COLS) n = UI_FORM_MAX_COLS;
    f->cols = n;
}

int ui_form_end(ui_form_t * f) {
    row_end(f);
    return f->y;
}

void ui_form_space(ui_form_t * f, int px) {
    row_end(f);
    f->y += px;
}

/* Take `span` columns for an item h high; gives its left edge and width. */
static void slot(ui_form_t * f, int span, int h, int * x, int * w) {
    if (span < 1) span = 1;
    if (span > f->cols) span = f->cols;
    if (f->col + span > f->cols) row_end(f);
    int cw = (f->w - (f->cols - 1) * f->gap) / f->cols;
    *x = f->x + f->col * (cw + f->gap);
    *w = span * cw + (span - 1) * f->gap;
    f->col += span;
    if (h > f->row_h) f->row_h = h;
}

static lv_obj_t * small_label(lv_obj_t * parent, const char * text, int x, int y, int w) {
    lv_obj_t * l = lv_label_create(parent);
    if (w > 0) { lv_obj_set_size(l, SX(w), SY(20)); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT); }
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(l, SF(14), 0);
    lv_label_set_text(l, text);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    return l;
}

/* ---- fields ---- */

/* lv_textarea_set_one_line() makes the field as high as its text (LV_SIZE_CONTENT), which is higher than
 * UI_FORM_FIELD_H on a Toon 1 (42 px, not 35): the layout then counted a shorter field than was drawn and the
 * bottom of a block sat right under the last field. Keep the real height, at least UI_FORM_FIELD_H, fixed, and
 * make the row as high as label + that field. Returns the field height in screen px. */
static int one_line(ui_form_t * f, lv_obj_t * ta) {
    lv_textarea_set_one_line(ta, true);
    lv_obj_update_layout(ta);
    int h = lv_obj_get_height(ta);
    if (h < SY(UI_FORM_FIELD_H)) h = SY(UI_FORM_FIELD_H);
    lv_obj_set_height(ta, h);
    int need = UI_FORM_LABEL_H + (h * DESIGN_VER + DISP_VER - 1) / DISP_VER;
    if (need > f->row_h) f->row_h = need;
    return h;
}

lv_obj_t * ui_form_field(ui_form_t * f, int span, const char * label, int max_w) {
    int x, w;
    slot(f, span, UI_FORM_LABEL_H + UI_FORM_FIELD_H, &x, &w);
    if (max_w > 0 && max_w < w) w = max_w;
    small_label(f->parent, label, x, f->y, w);
    lv_obj_t * ta = lv_textarea_create(f->parent);
    lv_obj_set_size(ta, SX(w), SY(UI_FORM_FIELD_H));
    lv_obj_align(ta, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y + UI_FORM_LABEL_H));
    one_line(f, ta);
    return ta;
}

lv_obj_t * ui_form_dropdown(ui_form_t * f, int span, const char * label, const char * options, int sel) {
    int x, w;
    slot(f, span, UI_FORM_LABEL_H + UI_FORM_FIELD_H, &x, &w);
    small_label(f->parent, label, x, f->y, w);
    lv_obj_t * dd = lv_dropdown_create(f->parent);
    lv_dropdown_set_options(dd, options);
    lv_dropdown_set_selected(dd, (uint16_t)sel);
    lv_obj_set_size(dd, SX(w), SY(UI_FORM_FIELD_H));
    lv_obj_align(dd, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y + UI_FORM_LABEL_H));
    return dd;
}

lv_obj_t * ui_form_switch(ui_form_t * f, int span, const char * label, int on, lv_event_cb_t cb, void * ud) {
    int x, w;
    slot(f, span, UI_FORM_BTN_H, &x, &w);
    lv_obj_t * card = lv_obj_create(f->parent);
    lv_obj_set_size(card, SX(w), SY(UI_FORM_BTN_H));
    lv_obj_align(card, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y));
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 12, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * l = lv_label_create(card);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_obj_set_size(l, SX(w - 100), SY(22));
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_label_set_text(l, label);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, SX(UI_FORM_PAD), 0);
    lv_obj_t * sw = lv_switch_create(card);
    if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, -SX(UI_FORM_PAD), 0);
    if (cb) lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, ud);
    return sw;
}

lv_obj_t * ui_form_slider(ui_form_t * f, int span, const char * label, int lo, int hi, int val,
                          lv_event_cb_t cb, void * ud) {
    int x, w;
    slot(f, span, UI_FORM_LABEL_H + 30, &x, &w);
    small_label(f->parent, label, x, f->y, w - 90);              /* the value has the right 90 */
    lv_obj_t * vl = lv_label_create(f->parent);
    lv_obj_set_style_text_color(vl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(vl, SF(14), 0);
    lv_label_set_text(vl, "");
    lv_obj_align(vl, LV_ALIGN_TOP_LEFT, SX(x + w - 90), SY(f->y));
    lv_obj_set_width(vl, SX(90));
    lv_obj_set_style_text_align(vl, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_t * s = lv_slider_create(f->parent);
    lv_slider_set_range(s, lo, hi);
    lv_slider_set_value(s, val, LV_ANIM_OFF);
    lv_obj_set_size(s, SX(w - 20), SY(14));
    lv_obj_align(s, LV_ALIGN_TOP_LEFT, SX(x + 10), SY(f->y + UI_FORM_LABEL_H + 8));
    lv_obj_set_user_data(s, vl);
    if (cb) lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, ud);
    return s;
}

void ui_form_slider_value(lv_obj_t * slider, const char * text) {
    lv_obj_t * vl = slider ? (lv_obj_t *)lv_obj_get_user_data(slider) : NULL;
    if (vl) ui_label_set_text(vl, text);
}

/* ---- group card ---- */

ui_form_t ui_form_group_begin(ui_form_t * f, int span, const char * heading) {
    int x, w;
    slot(f, span, 0, &x, &w);
    lv_obj_t * card = lv_obj_create(f->parent);
    lv_obj_set_size(card, SX(w), SY(60));
    lv_obj_align(card, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y));
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 12, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    if (heading && heading[0]) small_label(card, heading, UI_FORM_PAD, 10, w - 2 * UI_FORM_PAD);
    ui_form_t g = ui_form_begin(card, UI_FORM_PAD, heading && heading[0] ? 38 : UI_FORM_PAD,
                                w - 2 * UI_FORM_PAD);
    g.up = f;
    g.card = card;
    g.up_span = span;
    return g;
}

void ui_form_group_end(ui_form_t * g) {
    row_end(g);
    int h = g->y - g->gap + UI_FORM_PAD + 2;  /* last row bottom + padding (a little more than at the sides: the
                                                 eye reads a block as tight at the bottom first) */
    lv_obj_set_height(g->card, SY(h));
    if (g->up && h > g->up->row_h) g->up->row_h = h;
    if (g->up && g->up->n_cards < UI_FORM_MAX_COLS) g->up->row_cards[g->up->n_cards++] = g->card;
}

/* ---- note and buttons ---- */

lv_obj_t * ui_form_note(ui_form_t * f, const char * text) {
    int x, w;
    slot(f, f->cols, 0, &x, &w);
    lv_obj_t * l = lv_label_create(f->parent);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(l, SF(16), 0);
    lv_obj_set_width(l, SX(w));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_label_set_text(l, text);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y));
    lv_obj_update_layout(l);
    int h = (int)lv_obj_get_height(l) * DESIGN_VER / DISP_VER + 1;
    if (h > f->row_h) f->row_h = h;
    return l;
}

/* The width of a button text in design px (the theme's normal font, as a button label gets it). */
static int btn_text_w(const char * text) {
    lv_point_t sz;
    lv_txt_get_size(&sz, text ? text : "", lv_theme_get_font_normal(NULL), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return (int)sz.x * DESIGN_HOR / DISP_HOR + 1;
}

lv_obj_t * ui_form_button(lv_obj_t * parent, const char * text, int w, uint32_t col, lv_event_cb_t cb, void * ud) {
    if (w <= 0) w = 200;
    lv_obj_t * btn = lv_btn_create(parent);
    lv_obj_set_size(btn, SX(w), SY(UI_FORM_BTN_H));
    lv_obj_set_style_bg_color(btn, lv_color_hex(col ? col : UI_FORM_BTN_SEC), 0);   /* as the MQTT screen always looked */
    if (cb) lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t * l = lv_label_create(btn);
    lv_obj_set_style_text_color(l, lv_color_hex(theme_text_on(col ? col : UI_FORM_BTN_SEC)), 0);
    lv_label_set_text(l, text);
    lv_obj_update_layout(l);
    if (lv_obj_get_width(l) > SX(w - 20)) {               /* too long for the button: cut with "..." */
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_width(l, SX(w - 20));
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    }
    lv_obj_center(l);
    return btn;
}

void ui_form_button_usable(lv_obj_t * btn, int usable) {
    if (!btn || !usable == !!lv_obj_has_state(btn, LV_STATE_DISABLED)) return;      /* as it is already */
    const int light = settings.home_light_mode;
    if (usable) lv_obj_clear_state(btn, LV_STATE_DISABLED); else lv_obj_add_state(btn, LV_STATE_DISABLED);
    lv_obj_set_style_opa(btn, usable ? LV_OPA_COVER : light ? LV_OPA_50 : LV_OPA_40, 0);
    lv_obj_set_style_color_filter_opa(btn, LV_OPA_TRANSP, LV_STATE_DISABLED);        /* not LVGL's own grey over it as well */
    lv_obj_t * l = lv_obj_get_child(btn, 0);
    if (!l || !lv_obj_check_type(l, &lv_label_class)) return;
    uint32_t bg = lv_color_to32(lv_obj_get_style_bg_color(btn, 0)) & 0xffffff;
    lv_obj_set_style_text_color(l, lv_color_hex(!usable && light ? THEME_TEXT_HI : theme_text_on(bg)), 0);
}

/* "This is the choice now": the standard button's shape, outlined in green, a check mark and the text in green, nothing to
 * press (STYLEGUIDE 9.2 rule 12). Stands where the other choices have a button ("Kies dit scherm", "Toon op tegel"). */
lv_obj_t * ui_form_chosen(lv_obj_t * parent, const char * text, int w) {
    char t[96];
    snprintf(t, sizeof t, LV_SYMBOL_OK "  %s", text ? text : "");
    lv_obj_t * b = ui_form_button(parent, t, w, 0, NULL, NULL);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(UI_OK), 0);
    lv_obj_set_style_border_width(b, 2, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_t * bl = lv_obj_get_child(b, 0);
    if (bl) lv_obj_set_style_text_color(bl, lv_color_hex(UI_OK), 0);
    return b;
}

static void buttons_impl(ui_form_t * f, const ui_form_btn_t * b, int n, lv_obj_t ** out, int all_left) {
    int x, w;
    slot(f, f->cols, UI_FORM_BTN_H, &x, &w);
    int left = x;
    for (int i = 0; i < n; i++) {
        int bw = b[i].w > 0 ? b[i].w : 200;
        int last = (i == n - 1) && !all_left;
        lv_obj_t * btn = ui_form_button(f->parent, b[i].text, bw, b[i].col ? b[i].col : last ? UI_FORM_BTN_DO : UI_FORM_BTN_SEC,
                                        b[i].cb, b[i].ud);
        lv_obj_align(btn, LV_ALIGN_TOP_LEFT, SX(last ? x + w - bw : left), SY(f->y));
        if (out) out[i] = btn;
        left += bw + f->gap;
    }
}

void ui_form_buttons(ui_form_t * f, const ui_form_btn_t * b, int n, lv_obj_t ** out) {
    buttons_impl(f, b, n, out, 0);
}

void ui_form_buttons_left(ui_form_t * f, const ui_form_btn_t * b, int n, lv_obj_t ** out) {
    buttons_impl(f, b, n, out, 1);
}

/* The button row with a message line between the left buttons and the "do it" button: an error then shows
 * next to the button that caused it, and the row sits right under the blocks (no empty line kept free). */
lv_obj_t * ui_form_buttons_msg(ui_form_t * f, const ui_form_btn_t * b, int n, lv_obj_t ** out) {
    int y = f->y, x0 = f->x, x1 = f->x + f->w;
    if (f->col > 0) y += f->row_h + f->gap;               /* buttons_impl starts a new row too */
    buttons_impl(f, b, n, out, 0);
    for (int i = 0; i < n - 1; i++) x0 += (b[i].w > 0 ? b[i].w : 200) + f->gap;
    if (n > 0) x1 -= (b[n - 1].w > 0 ? b[n - 1].w : 200) + f->gap;
    lv_obj_t * l = lv_label_create(f->parent);
    lv_obj_set_width(l, SX(x1 - x0 > 40 ? x1 - x0 : 40));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(l, SF(14), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(UI_AMBER), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(l, "");
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(x0), SY(y + 6));   /* two lines fit beside a 50 px button */
    return l;
}

/* ---- address and port ---- */

#define UI_FORM_PORT_W 110
#define UI_FORM_PICK_W 46    /* the small button at the right of a field */

static lv_obj_t * pick_button(lv_obj_t * parent, const char * text, int x, int y, int w, lv_event_cb_t cb, void * ud) {
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_size(b, SX(w), SY(UI_FORM_FIELD_H));
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    lv_obj_set_style_radius(b, 6, 0);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t * l = lv_label_create(b);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    return b;
}

static void ipport_impl(ui_form_t * f, int span, const char * ip_label, const char * port_label,
                        const char * btn_text, lv_event_cb_t cb, void * ud,
                        lv_obj_t ** ip, lv_obj_t ** port, lv_obj_t ** btn) {
    int x, w;
    slot(f, span, UI_FORM_LABEL_H + UI_FORM_FIELD_H, &x, &w);
    int iw = w - UI_FORM_PORT_W - UI_FORM_GAP;
    int fw = btn_text ? iw - UI_FORM_PICK_W - 6 : iw;      /* the text field; the button sits in the rest */
    small_label(f->parent, ip_label, x, f->y, iw);
    small_label(f->parent, port_label, x + iw + UI_FORM_GAP, f->y, UI_FORM_PORT_W);
    lv_obj_t * a = lv_textarea_create(f->parent);
    lv_obj_set_size(a, SX(fw), SY(UI_FORM_FIELD_H));
    lv_obj_align(a, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y + UI_FORM_LABEL_H));
    lv_obj_t * b = lv_textarea_create(f->parent);
    lv_obj_set_size(b, SX(UI_FORM_PORT_W), SY(UI_FORM_FIELD_H));
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(x + iw + UI_FORM_GAP), SY(f->y + UI_FORM_LABEL_H));
    int fh = one_line(f, a);
    lv_textarea_set_one_line(b, true);
    lv_obj_set_height(b, fh);                                /* both fields equally high */
    if (btn_text) {
        lv_obj_t * pb = pick_button(f->parent, btn_text, x + iw - UI_FORM_PICK_W, f->y + UI_FORM_LABEL_H, UI_FORM_PICK_W, cb, ud);
        lv_obj_set_height(pb, fh);                           /* the button is as high as the field */
        if (btn) *btn = pb;
    }
    if (ip) *ip = a;
    if (port) *port = b;
}

void ui_form_ipport(ui_form_t * f, int span, const char * ip_label, const char * port_label,
                    lv_obj_t ** ip, lv_obj_t ** port) {
    ipport_impl(f, span, ip_label, port_label, NULL, NULL, NULL, ip, port, NULL);
}

void ui_form_ipport_btn(ui_form_t * f, int span, const char * ip_label, const char * port_label,
                        const char * btn_text, lv_event_cb_t cb, void * ud,
                        lv_obj_t ** ip, lv_obj_t ** port, lv_obj_t ** btn) {
    ipport_impl(f, span, ip_label, port_label, btn_text, cb, ud, ip, port, btn);
}

lv_obj_t * ui_form_field_btn(ui_form_t * f, int span, const char * label, const char * btn_text,
                             lv_event_cb_t cb, void * ud, lv_obj_t ** btn) {
    int x, w;
    slot(f, span, UI_FORM_LABEL_H + UI_FORM_FIELD_H, &x, &w);
    small_label(f->parent, label, x, f->y, w);
    lv_obj_t * ta = lv_textarea_create(f->parent);
    int bw = strlen(btn_text) > 3 ? 104 : UI_FORM_PICK_W;     /* a word ("Kiezen") needs a wider button than "..." */
    lv_obj_set_size(ta, SX(w - bw - 6), SY(UI_FORM_FIELD_H));
    lv_obj_align(ta, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y + UI_FORM_LABEL_H));
    lv_textarea_set_one_line(ta, true);
    lv_obj_t * pb = pick_button(f->parent, btn_text, x + w - bw, f->y + UI_FORM_LABEL_H, bw, cb, ud);
    lv_obj_set_height(pb, one_line(f, ta));                  /* the button is as high as the field */
    if (btn) *btn = pb;
    return ta;
}

void ui_form_hostport_split(const char * in, char * host, size_t hn, char * port, size_t pn) {
    hp_split(in, host, hn, port, pn);
}

/* ---- switch row without a card ---- */

lv_obj_t * ui_form_toggle(ui_form_t * f, int span, const char * label, int on, lv_event_cb_t cb, void * ud, int max_w) {
    int x, w;
    slot(f, span, 46, &x, &w);
    if (max_w > 0 && max_w < w) w = max_w;
    lv_obj_t * row = lv_obj_create(f->parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, SX(w), SY(46));
    lv_obj_align(row, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y));
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * l = lv_label_create(row);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_obj_set_width(l, SX(w - 90));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_label_set_text(l, label);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t * sw = lv_switch_create(row);
    if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, 0, 0);
    if (cb) lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, ud);
    return sw;
}

lv_obj_t * ui_form_toggle_sub(ui_form_t * f, int span, const char * label, const char * sub, int on,
                              lv_event_cb_t cb, void * ud) {
    const int H = 56;
    int x, w;
    slot(f, span, H, &x, &w);
    lv_obj_t * row = lv_obj_create(f->parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, SX(w), SY(H));
    lv_obj_align(row, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y));
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * txt = lv_obj_create(row);                    /* label and subtitle, one under the other */
    lv_obj_remove_style_all(txt);
    lv_obj_set_size(txt, SX(w - 90), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(txt, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(txt, SY(2), 0);
    lv_obj_clear_flag(txt, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(txt, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t * l = lv_label_create(txt);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_obj_set_width(l, SX(w - 90));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_label_set_text(l, label);
    lv_obj_t * t = lv_label_create(txt);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(t, SF(14), 0);
    lv_obj_set_width(t, SX(w - 90));
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_label_set_text(t, sub);
    lv_obj_t * sw = lv_switch_create(row);
    if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, 0, 0);
    if (cb) lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, ud);
    /* a label that wraps (a narrow display, a long translation) makes the row higher */
    lv_obj_update_layout(txt);
    int need = (int)lv_obj_get_height(txt) * DESIGN_VER / DISP_VER + 8;
    if (need > H) {
        lv_obj_set_height(row, SY(need));
        if (need > f->row_h) f->row_h = need;
    }
    return sw;
}

/* ---- address people open in a browser ---- */

static int measure_h(lv_obj_t * l) {       /* design px height of a wrapped label, after LVGL laid it out */
    lv_obj_update_layout(l);
    return (int)lv_obj_get_height(l) * DESIGN_VER / DISP_VER + 1;
}

lv_obj_t * ui_form_url(ui_form_t * f, int span, const char * caption, const char * url) {
    int x, w;
    slot(f, span, 0, &x, &w);
    int y = f->y;
    if (caption && caption[0]) {
        lv_obj_t * c = lv_label_create(f->parent);
        lv_obj_set_style_text_color(c, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(c, SF(14), 0);
        lv_obj_set_width(c, SX(w));
        lv_label_set_long_mode(c, LV_LABEL_LONG_WRAP);
        lv_label_set_text(c, caption);
        lv_obj_align(c, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
        y += measure_h(c) + 2;
    }
    lv_obj_t * u = lv_label_create(f->parent);
    lv_obj_set_style_text_color(u, lv_color_hex(THEME_ACCENT_BLUE), 0);
    lv_obj_set_style_text_font(u, SF(22), 0);
    lv_obj_set_width(u, SX(w));
    lv_label_set_long_mode(u, LV_LABEL_LONG_WRAP);
    lv_label_set_text(u, url);
    lv_obj_align(u, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    y += measure_h(u);
    if (y - f->y > f->row_h) f->row_h = y - f->y;
    return u;
}

/* The number of modules per side of a QR code of `len` bytes at error correction M (byte mode):
 * version v holds 14, 26, 42, 62, 84, 106, 122, 152, 180, 213 bytes and has 17 + 4 v modules. */
static int qr_modules(int len) {
    static const int cap[10] = { 14, 26, 42, 62, 84, 106, 122, 152, 180, 213 };
    for (int v = 0; v < 10; v++) if (len <= cap[v]) return 21 + 4 * v;
    return 0;
}

/* The white box with the QR code of `url` at (x, y) design px in `parent`; *d gets its size in design px. */
lv_obj_t * ui_form_qr(lv_obj_t * parent, int x, int y, const char * url, int * d) {
    int mods = qr_modules((int)strlen(url));
    int mod = SX(4) < 3 ? 3 : SX(4);                       /* px per module on this display (>= 3) */
    int box_px = (mods + 4) * mod;                         /* white box with a border of 2 modules */
    if (d) *d = box_px * DESIGN_VER / DISP_VER + 1;        /* the same in design px, for the layout */
    lv_obj_t * box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, box_px, box_px);
    lv_obj_set_style_bg_color(box, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(box, 4, 0);
    lv_obj_align(box, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    if (mods) {
        lv_obj_t * qr = lv_qrcode_create(box, mods * mod, lv_color_hex(0x000000), lv_color_hex(0xffffff));
        lv_obj_center(qr);
        lv_obj_clear_flag(qr, LV_OBJ_FLAG_CLICKABLE);
        lv_qrcode_update(qr, url, (uint32_t)strlen(url));
    }
    return box;
}

lv_obj_t * ui_form_url_qr(ui_form_t * f, int span, int qr_top, const char * scan_hint,
                          const char * caption, const char * url) {
    int x, w, box_d;
    int mods = qr_modules((int)strlen(url));
    int mod = SX(4) < 3 ? 3 : SX(4);
    box_d = ((mods + 4) * mod) * DESIGN_VER / DISP_VER + 1;
    slot(f, span, qr_top + box_d + 10 + 52, &x, &w);
    lv_obj_t * box = ui_form_qr(f->parent, x, f->y + qr_top, url, NULL);
    if (scan_hint && scan_hint[0]) {
        lv_obj_t * h = lv_label_create(f->parent);
        lv_obj_set_style_text_color(h, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(h, SF(16), 0);
        int hx = x + box_d + 14;
        lv_obj_set_width(h, SX(w - box_d - 14));
        lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
        lv_label_set_text(h, scan_hint);
        lv_obj_align(h, LV_ALIGN_TOP_LEFT, SX(hx), SY(f->y + qr_top + 4));
    }
    /* caption + address in one block, aligned to the bottom of the card */
    lv_obj_t * blk = lv_obj_create(f->parent);
    lv_obj_remove_style_all(blk);
    lv_obj_set_size(blk, SX(w), SY(52));
    lv_obj_align(blk, LV_ALIGN_BOTTOM_LEFT, SX(x), -SY(f->up ? UI_FORM_PAD : 0));
    lv_obj_clear_flag(blk, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t * c = lv_label_create(blk);
    lv_obj_set_style_text_color(c, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(c, SF(14), 0);
    lv_obj_set_width(c, SX(w));
    lv_label_set_long_mode(c, LV_LABEL_LONG_DOT);
    lv_label_set_text(c, caption ? caption : "");
    lv_obj_align(c, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_t * u = lv_label_create(blk);
    lv_obj_set_style_text_color(u, lv_color_hex(THEME_ACCENT_BLUE), 0);
    lv_obj_set_style_text_font(u, SF(22), 0);
    lv_obj_set_width(u, SX(w));
    lv_label_set_long_mode(u, LV_LABEL_LONG_DOT);
    lv_label_set_text(u, url);
    lv_obj_align(u, LV_ALIGN_TOP_LEFT, 0, SY(22));
    return box;
}

/* ---- numbered steps ---- */

/* A text of lines ('\n'); a line "1. ..." gets the blue numbered circle of ui_form_steps(), the others are plain
 * lines. Placed in `box` (cleaned first) from its top left, w design px wide; returns the height in design px. */
int ui_text_steps(lv_obj_t * box, int w, const char * text, int font, uint32_t color) {
    lv_obj_clean(box);
    if (!text || !text[0]) return 0;
    int y = 0;
    const char * p = text;
    while (*p) {
        const char * e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        char line[400];
        if (n >= sizeof line) n = sizeof line - 1;
        memcpy(line, p, n); line[n] = 0;
        int num = (line[0] >= '1' && line[0] <= '9' && line[1] == '.' && line[2] == ' ') ? line[0] - '0' : 0;
        const int ind = num ? 34 : 0;
        lv_obj_t * t = lv_label_create(box);
        lv_obj_set_style_text_color(t, lv_color_hex(color), 0);
        lv_obj_set_style_text_font(t, SF(font), 0);
        lv_obj_set_width(t, SX(w - ind));
        lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
        lv_label_set_text(t, num ? line + 3 : line);
        lv_obj_align(t, LV_ALIGN_TOP_LEFT, SX(ind), SY(y));
        int th = measure_h(t);
        if (num) {
            const int d = font + 6;                         /* the circle: a little taller than the text */
            lv_obj_t * b = lv_obj_create(box);
            lv_obj_remove_style_all(b);
            lv_obj_set_size(b, SX(d), SX(d));
            lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_ACCENT), 0);
            lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
            lv_obj_align(b, LV_ALIGN_TOP_LEFT, 0, SY(y) - (SX(d) - SY(font + 4)) / 2);
            lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
            lv_obj_t * nl = lv_label_create(b);
            lv_obj_set_style_text_color(nl, lv_color_hex(THEME_TEXT_HI), 0);
            lv_obj_set_style_text_font(nl, SF(font - 2), 0);
            lv_label_set_text_fmt(nl, "%d", num);
            lv_obj_center(nl);
        }
        y += th + (num ? 10 : 8);                           /* a step is a little apart from the next */
        p = e ? e + 1 : p + n;
    }
    return y;
}

void ui_form_steps(ui_form_t * f, int span, const char * const * texts, int n) {
    int x, w;
    slot(f, span, 0, &x, &w);
    int y = f->y;
    for (int i = 0; i < n; i++) {
        lv_obj_t * t = lv_label_create(f->parent);
        lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(t, SF(14), 0);
        lv_obj_set_width(t, SX(w - 32));
        lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
        lv_label_set_text(t, texts[i]);
        lv_obj_align(t, LV_ALIGN_TOP_LEFT, SX(x + 32), SY(y));
        int th = measure_h(t);
        lv_obj_t * b = lv_obj_create(f->parent);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, SX(22), SX(22));
        lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_ACCENT), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
        lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t * nl = lv_label_create(b);
        lv_obj_set_style_text_color(nl, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(nl, SF(14), 0);
        lv_label_set_text_fmt(nl, "%d", i + 1);
        lv_obj_center(nl);
        y += (th > 22 ? th : 22) + 4;
    }
    if (y - f->y > f->row_h) f->row_h = y - f->y;
}

/* ---- info row ---- */

lv_obj_t * ui_form_info(ui_form_t * f, int span, const char * label, const char * value) {
    int x, w;
    slot(f, span, UI_FORM_BTN_H, &x, &w);
    lv_obj_t * card = lv_obj_create(f->parent);
    lv_obj_set_size(card, SX(w), SY(UI_FORM_BTN_H));
    lv_obj_align(card, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y));
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 12, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * v = lv_label_create(card);
    lv_obj_set_style_text_color(v, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(v, SF(18), 0);
    lv_label_set_text(v, value);
    lv_obj_align(v, LV_ALIGN_RIGHT_MID, -SX(UI_FORM_PAD), 0);
    lv_obj_t * l = lv_label_create(card);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(16), 0);
    lv_obj_set_size(l, SX(w - 2 * UI_FORM_PAD - 140), SY(22));
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_label_set_text(l, label);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, SX(UI_FORM_PAD), 0);
    lv_obj_set_user_data(card, l);               /* for ui_form_info_set_label() */
    return v;
}

void ui_form_info_set_label(lv_obj_t * value, const char * label) {
    lv_obj_t * l = value ? (lv_obj_t *)lv_obj_get_user_data(lv_obj_get_parent(value)) : NULL;
    if (l) ui_label_set_text(l, label);
}

/* ---- mode buttons ---- */

typedef struct { int n, sel; } modes_t;

static void modes_paint(lv_obj_t * m) {
    modes_t * s = (modes_t *)lv_obj_get_user_data(m);
    if (!s) return;
    for (int i = 0; i < s->n; i++) {
        lv_obj_t * b = lv_obj_get_child(m, i);
        if (b) lv_obj_set_style_bg_color(b, lv_color_hex(i == s->sel ? THEME_BTN_ACCENT : THEME_BTN_BG), 0);
    }
}

static void modes_click(lv_event_t * e) {
    lv_obj_t * b = lv_event_get_target(e);
    lv_obj_t * m = lv_obj_get_parent(b);
    modes_t * s = (modes_t *)lv_obj_get_user_data(m);
    int i = (int)(intptr_t)lv_obj_get_user_data(b);
    if (!s || i == s->sel) return;
    s->sel = i;
    modes_paint(m);
    lv_event_send(m, LV_EVENT_VALUE_CHANGED, NULL);
}

static void modes_del(lv_event_t * e) {
    lv_obj_t * m = lv_event_get_target(e);
    modes_t * s = (modes_t *)lv_obj_get_user_data(m);
    if (s) { lv_obj_set_user_data(m, NULL); lv_mem_free(s); }
}

lv_obj_t * ui_form_modes(ui_form_t * f, const char * label, const char * const * names, int n, int sel,
                         lv_event_cb_t cb, void * ud) {
    int x, w;
    slot(f, f->cols, UI_FORM_BTN_H, &x, &w);
    if (n > 3) n = 3;
    lv_obj_t * l = lv_label_create(f->parent);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_label_set_text(l, label);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y + 12));
    const int bg = 8;
    int bw = 150;                                         /* narrower in a narrow block, so label and buttons both fit */
    if (n > 0 && (w - 110 - (n - 1) * bg) / n < bw) bw = (w - 110 - (n - 1) * bg) / n;
    lv_obj_t * m = lv_obj_create(f->parent);
    lv_obj_set_size(m, SX(n * bw + (n - 1) * bg), SY(UI_FORM_BTN_H));
    lv_obj_set_ext_click_area(m, SX(bg) / 2);                /* so a tap just above or below reaches the buttons' margin */
    lv_obj_align(m, LV_ALIGN_TOP_LEFT, SX(x + w - (n * bw + (n - 1) * bg)), SY(f->y));
    lv_obj_set_style_bg_opa(m, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(m, 0, 0);
    lv_obj_set_style_pad_all(m, 0, 0);
    lv_obj_clear_flag(m, LV_OBJ_FLAG_SCROLLABLE);
    modes_t * s = (modes_t *)lv_mem_alloc(sizeof *s);
    if (!s) return m;
    s->n = n; s->sel = (sel >= 0 && sel < n) ? sel : 0;
    lv_obj_set_user_data(m, s);
    lv_obj_add_event_cb(m, modes_del, LV_EVENT_DELETE, NULL);
    for (int i = 0; i < n; i++) {
        lv_obj_t * b = lv_btn_create(m);
        lv_obj_set_size(b, SX(bw), SY(UI_FORM_BTN_H));
        lv_obj_set_ext_click_area(b, SX(bg) / 2);           /* a near miss counts: half the gap, never the neighbour */
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(i * (bw + bg)), 0);
        lv_obj_set_user_data(b, (void *)(intptr_t)i);
        lv_obj_add_event_cb(b, modes_click, LV_EVENT_CLICKED, NULL);
        lv_obj_t * t = lv_label_create(b);
        lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
        lv_label_set_text(t, names[i]);
        lv_obj_center(t);
    }
    modes_paint(m);
    if (cb) lv_obj_add_event_cb(m, cb, LV_EVENT_VALUE_CHANGED, ud);
    return m;
}

int ui_form_modes_get(lv_obj_t * m) {
    modes_t * s = m ? (modes_t *)lv_obj_get_user_data(m) : NULL;
    return s ? s->sel : 0;
}

void ui_form_modes_set(lv_obj_t * m, int sel) {
    modes_t * s = m ? (modes_t *)lv_obj_get_user_data(m) : NULL;
    if (!s || sel < 0 || sel >= s->n) return;
    s->sel = sel;
    modes_paint(m);
}

/* None of the buttons is lit: what runs now is not one of them. A tap on any of them counts as a change; until then
 * ui_form_modes_get() returns -1. (ui_form_modes_set() ignores a -1.) */
void ui_form_modes_none(lv_obj_t * m) {
    modes_t * s = m ? (modes_t *)lv_obj_get_user_data(m) : NULL;
    if (!s) return;
    s->sel = -1;
    modes_paint(m);
}


/* ---- a choice of a few fixed values ---- */

lv_obj_t * ui_form_choice(ui_form_t * f, int span, const char * label, const char * const * names, int n, int sel,
                          lv_event_cb_t cb, void * ud) {
    const int BH = UI_FORM_BTN_H, BG = 6;                       /* the standard button height (STYLEGUIDE 9.1 rule 10) */
    const int LH = (label && label[0]) ? 24 : 0;                 /* no label: no room for one */
    int x, w;
    if (n > 8) n = 8;
    slot(f, span, LH + BH, &x, &w);
    lv_obj_t * box = lv_obj_create(f->parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, SX(w), SY(LH + BH));
    lv_obj_align(box, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y));
    lv_obj_set_ext_click_area(box, SX(BG) / 2);              /* the buttons sit at its bottom edge: their margin below */
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * l = lv_label_create(box);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(16), 0);
    lv_label_set_text(l, label);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_t * m = lv_obj_create(box);
    lv_obj_set_size(m, SX(w), SY(BH));
    lv_obj_align(m, LV_ALIGN_TOP_LEFT, 0, SY(LH));
    lv_obj_set_ext_click_area(m, SX(BG) / 2);                /* so a tap just above or below reaches the buttons' margin */
    lv_obj_set_style_bg_opa(m, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(m, 0, 0);
    lv_obj_set_style_pad_all(m, 0, 0);
    lv_obj_clear_flag(m, LV_OBJ_FLAG_SCROLLABLE);
    modes_t * s = (modes_t *)lv_mem_alloc(sizeof *s);
    if (!s) return m;
    s->n = n; s->sel = (sel >= 0 && sel < n) ? sel : -1;
    lv_obj_set_user_data(m, s);
    lv_obj_add_event_cb(m, modes_del, LV_EVENT_DELETE, NULL);
    int bw = (w - (n - 1) * BG) / (n > 0 ? n : 1);
    for (int i = 0; i < n; i++) {
        lv_obj_t * b = lv_btn_create(m);
        lv_obj_set_size(b, SX(bw), SY(BH));
        lv_obj_set_ext_click_area(b, SX(BG) / 2);           /* a near miss counts: half the gap, never the neighbour */
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(i * (bw + BG)), 0);
        lv_obj_set_style_pad_all(b, 0, 0);
        lv_obj_set_user_data(b, (void *)(intptr_t)i);
        lv_obj_add_event_cb(b, modes_click, LV_EVENT_CLICKED, NULL);
        lv_obj_t * t = lv_label_create(b);
        lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(t, SF(14), 0);
        lv_label_set_text(t, names[i]);
        lv_obj_center(t);
    }
    modes_paint(m);
    if (cb) lv_obj_add_event_cb(m, cb, LV_EVENT_VALUE_CHANGED, ud);
    return m;
}

/* ---- a slider with fixed stops ---- */

#define STOPS_MAX 16
typedef struct { int n; const char * const * texts; lv_obj_t * val; lv_obj_t * tick[STOPS_MAX]; } stops_t;

/* the look of the ticks: 0 = dots on the track, 1 = short ticks under it, 2 = lines through it */
#ifndef UI_STOPS_TICK
#define UI_STOPS_TICK 0
#endif
static int stops_style(void) {
#ifdef SIM
    const char * v = getenv("SIM_TICK");
    if (v && v[0] >= '0' && v[0] <= '2') return v[0] - '0';
#endif
    return UI_STOPS_TICK;
}

/* Ticks left of the knob are light (on the filled part), those right of it dim; the one under the knob is hidden. */
static void stops_paint(lv_obj_t * s) {
    stops_t * st = (stops_t *)lv_obj_get_user_data(s);
    if (!st) return;
    int v = lv_slider_get_value(s);
    for (int i = 0; i < st->n && i < STOPS_MAX; i++) {
        lv_obj_t * t = st->tick[i];
        if (!t) continue;
        if (i == v) { lv_obj_add_flag(t, LV_OBJ_FLAG_HIDDEN); continue; }
        lv_obj_clear_flag(t, LV_OBJ_FLAG_HIDDEN);
        if (i < v) { lv_obj_set_style_bg_color(t, lv_color_hex(0xffffff), 0); lv_obj_set_style_bg_opa(t, LV_OPA_70, 0); }
        else       { lv_obj_set_style_bg_color(t, lv_color_hex(THEME_TEXT_DIM), 0); lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0); }
    }
}

static void stops_changed(lv_event_t * e) {
    lv_obj_t * s = lv_event_get_target(e);
    stops_t * st = (stops_t *)lv_obj_get_user_data(s);
    int i = lv_slider_get_value(s);
    if (st && st->val && i >= 0 && i < st->n) ui_label_set_text(st->val, st->texts[i]);
    stops_paint(s);
}

static void stops_del(lv_event_t * e) {
    lv_obj_t * s = lv_event_get_target(e);
    stops_t * st = (stops_t *)lv_obj_get_user_data(s);
    if (st) { lv_obj_set_user_data(s, NULL); lv_mem_free(st); }
}

lv_obj_t * ui_form_stops(ui_form_t * f, int span, const char * label, const char * const * texts, int n, int sel,
                         lv_event_cb_t cb, void * ud) {
    int x, w;
    if (n < 2) n = 2;
    if (n > STOPS_MAX) n = STOPS_MAX;
    const int style = stops_style();
    const int track_y = UI_FORM_LABEL_H + 8;                 /* top of the track, design px; it is 14 high */
    slot(f, span, UI_FORM_LABEL_H + (style == 1 ? 44 : 34), &x, &w);
    lv_obj_t * box = lv_obj_create(f->parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, SX(w), SY(UI_FORM_LABEL_H + (style == 1 ? 44 : 34)));
    lv_obj_align(box, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y));
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * l = lv_label_create(box);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(16), 0);
    lv_label_set_text(l, label);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_t * vl = lv_label_create(box);
    lv_obj_set_style_text_color(vl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(vl, SF(14), 0);
    lv_obj_set_width(vl, SX(120));
    lv_obj_set_style_text_align(vl, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(vl, LV_ALIGN_TOP_RIGHT, 0, SY(2));
    const int sx = 16, sw = w - 32;                 /* room for the knob, which sticks out half its width at both ends */
    lv_obj_t * s = lv_slider_create(box);
    lv_slider_set_range(s, 0, n - 1);
    if (sel < 0) sel = 0;
    if (sel > n - 1) sel = n - 1;
    lv_slider_set_value(s, sel, LV_ANIM_OFF);
    lv_obj_set_size(s, SX(sw), SY(14));
    lv_obj_align(s, LV_ALIGN_TOP_LEFT, SX(sx), SY(track_y));
    stops_t * st = (stops_t *)lv_mem_alloc(sizeof *st);
    if (!st) { if (cb) lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, ud); return s; }
    memset(st, 0, sizeof *st);
    st->n = n; st->texts = texts; st->val = vl;
    lv_obj_set_user_data(s, st);
    lv_obj_add_event_cb(s, stops_del, LV_EVENT_DELETE, NULL);
    lv_obj_add_event_cb(s, stops_changed, LV_EVENT_VALUE_CHANGED, NULL);
    ui_label_set_text(vl, texts[sel]);
    /* a tick at every allowed value, above the slider; the one under the knob is hidden */
    for (int i = 0; i < n; i++) {
        if (style == 0 && (i == 0 || i == n - 1)) continue;    /* the two ends of the track mark themselves: a dot there sits half on the rounded end */
        lv_obj_t * t = lv_obj_create(box);
        lv_obj_remove_style_all(t);
        int cx = SX(sx) + SX(sw) * i / (n - 1);                /* centre of this stop */
        int tw, th, ty;
        if (style == 0)      { tw = th = SX(6); ty = SY(track_y + 7) - th / 2; }          /* a dot on the track */
        else if (style == 1) { tw = 2; th = SY(6); ty = SY(track_y + 24); }              /* a short tick under it */
        else                 { tw = 2; th = SY(22); ty = SY(track_y + 7) - th / 2; }     /* a line through it */
        lv_obj_set_size(t, tw, th);
        lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
        if (style == 0) lv_obj_set_style_radius(t, LV_RADIUS_CIRCLE, 0);
        lv_obj_clear_flag(t, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_align(t, LV_ALIGN_TOP_LEFT, cx - tw / 2, ty);
        st->tick[i] = t;
    }
    stops_paint(s);
    if (cb) lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, ud);
    return s;
}

void ui_form_stops_ends(lv_obj_t * s, const char * left, const char * right) {
    lv_obj_t * box = s ? lv_obj_get_parent(s) : NULL;
    if (!box) return;
    for (int i = 0; i < 2; i++) {                    /* the empty label and value text of the slider would only lie under the captions */
        lv_obj_t * o = lv_obj_get_child(box, i);
        if (o && lv_obj_check_type(o, &lv_label_class) && !lv_label_get_text(o)[0]) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
    const char * txt[2] = { left, right };
    for (int i = 0; i < 2; i++) {
        if (!txt[i] || !txt[i][0]) continue;
        lv_obj_t * l = lv_label_create(box);
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(l, SF(14), 0);
        lv_label_set_text(l, txt[i]);
        lv_obj_align(l, i ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_TOP_LEFT, 0, SY(2));
    }
}

/* ---- a row with a label and a small button ---- */

lv_obj_t * ui_form_row_button(ui_form_t * f, int span, const char * label, const char * btn_text,
                              lv_event_cb_t cb, void * ud) {
    int x, w;
    slot(f, span, 46, &x, &w);
    lv_obj_t * l = lv_label_create(f->parent);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_obj_set_width(l, SX(w - 170));
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_label_set_text(l, label);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y + 12));
    lv_obj_t * b = lv_btn_create(f->parent);
    lv_obj_set_size(b, SX(150), SY(40));
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(x + w - 150), SY(f->y + 3));
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t * t = lv_label_create(b);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_text(t, btn_text);
    lv_obj_center(t);
    return b;
}

lv_obj_t * ui_form_custom(ui_form_t * f, int span, int h, int * x, int * w) {
    int xx, ww;
    slot(f, span, h, &xx, &ww);
    if (x) *x = xx;
    if (w) *w = ww;
    return f->parent;
}

/* ---- check lines ---- */

/* A transparent box with n rows; row i is a small round dot (child 2i) and a text label (child 2i+1). The
 * state of a row is kept in the dot's user data. */
lv_obj_t * ui_form_checks(ui_form_t * f, int span, int n) {
    if (n < 1) n = 1;
    if (n > UI_CHECKS_MAX) n = UI_CHECKS_MAX;
    int x, w;
    slot(f, span, n * UI_CHECKS_ROW_H, &x, &w);
    lv_obj_t * box = lv_obj_create(f->parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, SX(w), SY(n * UI_CHECKS_ROW_H));
    lv_obj_align(box, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y));
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    const int d = 12;
    for (int i = 0; i < n; i++) {
        lv_obj_t * dot = lv_obj_create(box);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, SX(d), SX(d));                 /* round: the same px both ways */
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_align(dot, LV_ALIGN_TOP_LEFT, 0, SY(i * UI_CHECKS_ROW_H + (UI_CHECKS_ROW_H - 2) / 2) - SX(d) / 2);
        lv_obj_set_user_data(dot, (void *)(intptr_t)UI_CHECK_HIDE);
        lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
        lv_obj_t * l = lv_label_create(box);
        lv_obj_set_style_text_font(l, SF(16), 0);
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_width(l, SX(w) - SX(d + 10));
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_label_set_text(l, "");
        lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(d + 10), SY(i * UI_CHECKS_ROW_H + 2));
        lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
    }
    return box;
}

void ui_form_check_set(lv_obj_t * checks, int i, int state, const char * text) {
    if (!checks || i < 0 || (uint32_t)(2 * i + 1) >= lv_obj_get_child_cnt(checks)) return;
    lv_obj_t * dot = lv_obj_get_child(checks, 2 * i), * l = lv_obj_get_child(checks, 2 * i + 1);
    lv_obj_set_user_data(dot, (void *)(intptr_t)state);
    if (state == UI_CHECK_HIDE) {
        lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    uint32_t c = state == UI_CHECK_OK ? UI_OK : state == UI_CHECK_WARN ? UI_AMBER :
                 state == UI_CHECK_BAD ? UI_BAD : THEME_TEXT_DIM;
    lv_obj_set_style_bg_color(dot, lv_color_hex(c), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(state == UI_CHECK_WAIT ? THEME_TEXT_DIM : THEME_TEXT_HI), 0);
    ui_label_set_text(l, text ? text : "");
    lv_obj_clear_flag(dot, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(l, LV_OBJ_FLAG_HIDDEN);
}

int ui_form_check_get(lv_obj_t * checks, int i) {
    if (!checks || i < 0 || (uint32_t)(2 * i + 1) >= lv_obj_get_child_cnt(checks)) return UI_CHECK_HIDE;
    return (int)(intptr_t)lv_obj_get_user_data(lv_obj_get_child(checks, 2 * i));
}

const char * ui_form_check_text(lv_obj_t * checks, int i) {
    if (ui_form_check_get(checks, i) == UI_CHECK_HIDE) return "";
    return lv_label_get_text(lv_obj_get_child(checks, 2 * i + 1));
}

/* ---- a block heading with a small button ---- */

ui_form_t ui_form_group_begin_btn(ui_form_t * f, int span, const char * heading, const char * btn_text,
                                  lv_event_cb_t cb, void * ud, lv_obj_t ** btn) {
    ui_form_t g = ui_form_group_begin(f, span, heading);
    lv_obj_t * hl = lv_obj_get_child(g.card, 0);                 /* the heading: leave the right 138 to the button */
    if (hl && lv_obj_check_type(hl, &lv_label_class)) {
        lv_obj_update_layout(hl);                                /* a fresh label has no width yet: it would go to 0 ("...") */
        lv_obj_set_width(hl, lv_obj_get_width(hl) - SX(138));
    }
    lv_obj_t * b = lv_btn_create(g.card);
    lv_obj_set_size(b, SX(130), SY(28));
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -SX(UI_FORM_PAD), SY(4));
    lv_obj_set_style_pad_all(b, 0, 0);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t * t = lv_label_create(b);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(14), 0);
    lv_label_set_text(t, btn_text);
    lv_obj_center(t);
    if (btn) *btn = b;
    return g;
}

/* A text that fits w_px in font f, cut with "..." when it is too wide. LVGL's own DOT mode wraps at "." and "/" first, so an
 * address was cut after its first piece ("feeds.nos..."): cut it ourselves and use a label that does not wrap. */
void ui_text_fit(const lv_font_t * f, int w_px, const char * in, char * out, size_t n) {
    if (!n) return;
    snprintf(out, n, "%s", in ? in : "");
    if (lv_txt_get_width(out, (uint32_t)strlen(out), f, 0, LV_TEXT_FLAG_NONE) <= w_px) return;
    size_t len = strlen(out);
    while (len > 0) {
        len--;
        while (len > 0 && ((unsigned char)out[len] & 0xC0) == 0x80) len--;      /* back to the start of a UTF-8 letter */
        if (len + 4 >= n) continue;
        memcpy(out + len, "...", 4);
        if (lv_txt_get_width(out, (uint32_t)strlen(out), f, 0, LV_TEXT_FLAG_NONE) <= w_px) return;
        out[len] = 0;
    }
    snprintf(out, n, "...");
}

/* ---- a list of rows with a colour bar, a name and two buttons ---- */

#define LIST_ROW_H (UI_FORM_BTN_H + 10)   /* a standard button with 5 px above and below (STYLEGUIDE 9.2 rule 6) */
#define LIST_BTN_W 50     /* the pencil and the bin: square icon buttons */
#define LIST_BTN_H UI_FORM_BTN_H
typedef struct {
    lv_event_cb_t edit, del, sw;
    char edit_text[24], empty_text[64];
    int n, w;                 /* rows so far, width in design px */
    lv_obj_t * empty;         /* the "nothing yet" text while there are no rows */
} list_t;

static void list_free(lv_event_t * e) {
    lv_obj_t * l = lv_event_get_target(e);
    list_t * s = (list_t *)lv_obj_get_user_data(l);
    if (s) { lv_obj_set_user_data(l, NULL); lv_mem_free(s); }
}

void ui_form_list_clear(lv_obj_t * l) {
    list_t * s = l ? (list_t *)lv_obj_get_user_data(l) : NULL;
    if (!s) return;
    lv_obj_clean(l);
    s->n = 0;
    s->empty = lv_label_create(l);
    lv_obj_set_style_text_color(s->empty, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(s->empty, SF(14), 0);
    lv_label_set_text(s->empty, s->empty_text);
    lv_obj_center(s->empty);
}

lv_obj_t * ui_form_list(ui_form_t * f, int span, int rows, const char * empty_text, const char * edit_text,
                        lv_event_cb_t edit_cb, lv_event_cb_t del_cb) {
    int x, w;
    if (rows < 1) rows = 1;
    slot(f, span, rows * LIST_ROW_H + 8, &x, &w);
    lv_obj_t * l = lv_obj_create(f->parent);
    lv_obj_set_size(l, SX(w), SY(rows * LIST_ROW_H + 8));
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y));
    lv_obj_set_style_bg_color(l, lv_color_hex(THEME_BG), 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(l, 0, 0);
    lv_obj_set_style_radius(l, 8, 0);
    lv_obj_set_style_pad_all(l, 0, 0);
    lv_obj_add_flag(l, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(l, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(l, LV_SCROLLBAR_MODE_AUTO);
    list_t * s = (list_t *)lv_mem_alloc(sizeof *s);
    if (!s) return l;
    memset(s, 0, sizeof *s);
    s->edit = edit_cb; s->del = del_cb; s->w = w;
    snprintf(s->edit_text, sizeof s->edit_text, "%s", edit_text ? edit_text : "");
    snprintf(s->empty_text, sizeof s->empty_text, "%s", empty_text ? empty_text : "");
    lv_obj_set_user_data(l, s);
    lv_obj_add_event_cb(l, list_free, LV_EVENT_DELETE, NULL);
    ui_form_list_clear(l);
    return l;
}

static void list_add_row(lv_obj_t * l, uint32_t color, const char * text, const char * tag, int id, int sw_state) {
    list_t * s = l ? (list_t *)lv_obj_get_user_data(l) : NULL;
    if (!s) return;
    if (s->empty) { lv_obj_del(s->empty); s->empty = NULL; }
    lv_obj_t * row = lv_obj_create(l);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, SX(s->w), SY(LIST_ROW_H));
    lv_obj_set_pos(row, 0, SY(4 + s->n * LIST_ROW_H));
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    if (s->n > 0) {                                         /* a thin line between rows */
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_TOP, 0);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_border_color(row, lv_color_hex(THEME_BORDER), 0);
    }
    int nobar = color == UI_FORM_LIST_NOBAR;                /* things without a colour (meters, sockets) */
    lv_obj_t * bar = lv_obj_create(row);                    /* the calendar's colour; an empty frame = no colour */
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, SX(8), SY(30));
    lv_obj_align(bar, LV_ALIGN_TOP_LEFT, SX(10), SY((LIST_ROW_H - 30) / 2));
    lv_obj_set_style_radius(bar, 3, 0);
    if (nobar) {
        lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);
    } else if (color) {
        lv_obj_set_style_bg_color(bar, lv_color_hex(color), 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    } else {
        lv_obj_set_style_border_width(bar, 1, 0);
        lv_obj_set_style_border_color(bar, lv_color_hex(THEME_TEXT_DIM), 0);
    }
    int pencil = !s->edit_text[0];                          /* no text: a pencil icon, much narrower */
    int editw = pencil ? LIST_BTN_W : 112;
    int binx = s->w - 8 - LIST_BTN_W, editx = binx - 8 - editw;
    int tagw = (tag && tag[0]) ? 36 : 0;
    const int swW = 52, swH = 28;
    int swx = editx - 12 - swW;                              /* the switch of a row that has one */
    int tx = (sw_state >= 0 ? swx : editx) - 8 - tagw;
    int tx0 = nobar ? 14 : 28;
    char main_txt[96]; const char * second = NULL;          /* "Wasmachine\t192.168.1.50": a grey second column */
    snprintf(main_txt, sizeof main_txt, "%s", text ? text : "");
    char * tab = strchr(main_txt, '\t');
    if (tab) { *tab = 0; second = text + (tab - main_txt) + 1; }
    int tw = second ? (tx - tx0) / 2 - 8 : tx - tx0;
    lv_obj_t * t = lv_label_create(row);
    const int lh = lv_font_get_line_height(SF(16));        /* exactly one line high: higher, LVGL's DOT mode wraps and cuts the text early */
    lv_obj_set_size(t, SX(tw), lh);
    lv_label_set_long_mode(t, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_color(t, lv_color_hex(sw_state == 0 ? THEME_TEXT_DIM : THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(16), 0);
    char fit1[96];
    ui_text_fit(SF(16), SX(tw), main_txt, fit1, sizeof fit1);
    lv_label_set_text(t, fit1);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, SX(tx0), (SY(LIST_ROW_H) - lh) / 2);
    if (second) {
        lv_obj_t * t2 = lv_label_create(row);
        lv_obj_set_size(t2, SX(tw), lh);
        lv_label_set_long_mode(t2, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_color(t2, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(t2, SF(16), 0);
        char fit2[96];
        ui_text_fit(SF(16), SX(tw), second, fit2, sizeof fit2);
        lv_label_set_text(t2, fit2);
        lv_obj_align(t2, LV_ALIGN_TOP_LEFT, SX(tx0 + tw + 16), (SY(LIST_ROW_H) - lh) / 2);
    }
    if (tagw) {
        lv_obj_t * c = lv_obj_create(row);
        lv_obj_remove_style_all(c);
        lv_obj_set_size(c, SX(30), SY(18));
        lv_obj_align(c, LV_ALIGN_TOP_LEFT, SX(editx - 8 - 30), SY((LIST_ROW_H - 18) / 2));
        lv_obj_set_style_radius(c, 4, 0);
        lv_obj_set_style_bg_color(c, lv_color_hex(THEME_BTN_BG), 0);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        lv_obj_t * ct = lv_label_create(c);
        lv_obj_set_style_text_color(ct, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(ct, SF(12), 0);
        lv_label_set_text(ct, tag);
        lv_obj_center(ct);
    }
    if (sw_state >= 0) {
        lv_obj_t * sw = lv_switch_create(row);
        lv_obj_set_size(sw, SX(swW), SY(swH));
        lv_obj_align(sw, LV_ALIGN_TOP_LEFT, SX(swx), SY((LIST_ROW_H - swH) / 2));
        if (sw_state) lv_obj_add_state(sw, LV_STATE_CHECKED);
        if (s->sw) lv_obj_add_event_cb(sw, s->sw, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)id);
    }
    lv_obj_t * eb = lv_btn_create(row);
    lv_obj_set_size(eb, SX(editw), SY(LIST_BTN_H));
    lv_obj_align(eb, LV_ALIGN_TOP_LEFT, SX(editx), SY(5));
    lv_obj_set_style_pad_all(eb, 0, 0);
    lv_obj_set_style_bg_color(eb, lv_color_hex(UI_FORM_BTN_SEC), 0);
    if (s->edit) lv_obj_add_event_cb(eb, s->edit, LV_EVENT_CLICKED, (void *)(intptr_t)id);
    lv_obj_t * et = lv_label_create(eb);
    lv_obj_set_style_text_color(et, lv_color_hex(theme_text_on(UI_FORM_BTN_SEC)), 0);
    lv_obj_set_style_text_font(et, SF(pencil ? 18 : 14), 0);
    lv_label_set_text(et, pencil ? LV_SYMBOL_EDIT : s->edit_text);
    lv_obj_center(et);
    lv_obj_t * db = lv_btn_create(row);
    lv_obj_set_size(db, SX(LIST_BTN_W), SY(LIST_BTN_H));
    lv_obj_align(db, LV_ALIGN_TOP_LEFT, SX(binx), SY(5));
    lv_obj_set_style_pad_all(db, 0, 0);
    lv_obj_set_style_bg_color(db, lv_color_hex(UI_BAD_BG), 0);
    if (s->del) lv_obj_add_event_cb(db, s->del, LV_EVENT_CLICKED, (void *)(intptr_t)id);
    lv_obj_t * dt = lv_label_create(db);
    lv_obj_set_style_text_color(dt, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(dt, SF(18), 0);
    lv_label_set_text(dt, LV_SYMBOL_TRASH);
    lv_obj_center(dt);
    s->n++;
}

void ui_form_list_add(lv_obj_t * l, uint32_t color, const char * text, const char * tag, int id) {
    list_add_row(l, color, text, tag, id, -1);
}
void ui_form_list_add_sw(lv_obj_t * l, const char * text, int on, int id) {
    list_add_row(l, UI_FORM_LIST_NOBAR, text, NULL, id, on ? 1 : 0);
}
void ui_form_list_on_switch(lv_obj_t * l, lv_event_cb_t cb) {
    list_t * s = l ? (list_t *)lv_obj_get_user_data(l) : NULL;
    if (s) s->sw = cb;
}

/* A free place of a list with a fixed number of places (STYLEGUIDE 9.5): an outlined row; the first free one says what
 * belongs there (hint) and has the green add button at its right (btn_text, cb). */
lv_obj_t * ui_form_list_add_slot(lv_obj_t * l, const char * hint, const char * btn_text, lv_event_cb_t cb, void * ud) {
    list_t * s = l ? (list_t *)lv_obj_get_user_data(l) : NULL;
    if (!s) return NULL;
    if (s->empty) { lv_obj_del(s->empty); s->empty = NULL; }
    lv_obj_t * row = lv_obj_create(l);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, SX(s->w - 8), SY(LIST_ROW_H - 6));
    lv_obj_set_pos(row, SX(4), SY(4 + s->n * LIST_ROW_H + 3));
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(row, 8, 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_border_color(row, lv_color_hex(THEME_BORDER), 0);
    lv_obj_t * b = NULL;
    int bw = 0;
    if (btn_text && btn_text[0]) {
        bw = btn_text_w(btn_text) + 40;
        if (bw < 200) bw = 200;
        b = ui_form_button(row, btn_text, bw, UI_FORM_BTN_DO, cb, ud);
        lv_obj_set_height(b, SY(LIST_BTN_H));
        lv_obj_align(b, LV_ALIGN_RIGHT_MID, -SX(1), 0);
    }
    if (hint && hint[0]) {
        lv_obj_t * t = lv_label_create(row);
        lv_obj_set_width(t, SX(s->w - 8 - 24 - (bw ? bw + 12 : 0)));
        lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(t, SF(16), 0);
        lv_label_set_text(t, hint);
        lv_obj_align(t, LV_ALIGN_LEFT_MID, SX(10), 0);
    }
    s->n++;
    return b;
}

/* A dashed outline: four dashed lines on the edge of the object. */
static void slot_dash_draw(lv_event_t * e) {
    lv_draw_ctx_t * dc = lv_event_get_draw_ctx(e);
    lv_obj_t * o = lv_event_get_target(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_hex(THEME_TEXT_DIM); d.width = 1; d.opa = LV_OPA_COVER; d.dash_width = 6; d.dash_gap = 4;
    lv_point_t p[4] = { { a.x1, a.y1 }, { a.x2, a.y1 }, { a.x2, a.y2 }, { a.x1, a.y2 } };
    for (int i = 0; i < 4; i++) lv_draw_line(dc, &d, &p[i], &p[(i + 1) % 4]);
}

/* A row with a dashed outline as an item of the form (STYLEGUIDE 9.5): it stays in view under a list that scrolls. */
lv_obj_t * ui_form_slot_row(ui_form_t * f, int span, const char * hint, const char * btn_text, lv_event_cb_t cb, void * ud) {
    int x, w;
    slot(f, span, LIST_ROW_H, &x, &w);
    lv_obj_t * row = lv_obj_create(f->parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, SX(w), SY(LIST_ROW_H));
    lv_obj_align(row, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y));
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(row, 8, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(THEME_BG), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_50, 0);
    lv_obj_add_event_cb(row, slot_dash_draw, LV_EVENT_DRAW_POST, NULL);
    lv_obj_t * b = NULL;
    int bw = 0;
    if (btn_text && btn_text[0]) {
        bw = btn_text_w(btn_text) + 40;
        if (bw < 200) bw = 200;
        b = ui_form_button(row, btn_text, bw, UI_FORM_BTN_DO, cb, ud);
        lv_obj_align(b, LV_ALIGN_RIGHT_MID, -SX(8), 0);
    }
    if (hint && hint[0]) {
        lv_obj_t * t = lv_label_create(row);
        lv_obj_set_width(t, SX(w - 24 - (bw ? bw + 12 : 0)));
        lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(t, SF(16), 0);
        lv_label_set_text(t, hint);
        lv_obj_align(t, LV_ALIGN_LEFT_MID, SX(12), 0);
    }
    return b;
}

/* The row of ui_form_slot_row() when the list is full: the hint in amber, the add button greyed (it stays, so the user sees why). */
void ui_form_slot_row_full(lv_obj_t * add_btn) {
    lv_obj_t * row = add_btn ? lv_obj_get_parent(add_btn) : NULL;
    if (!row) return;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(row); i++) {
        lv_obj_t * o = lv_obj_get_child(row, i);
        if (lv_obj_check_type(o, &lv_label_class)) lv_obj_set_style_text_color(o, lv_color_hex(UI_AMBER), 0);
    }
    ui_form_button_usable(add_btn, 0);
}

/* ---- a colour choice: swatches, Automatisch and Geen ---- */

#define COLORS_PER_ROW 8
#define COLORS_SW_H 38
#define COLORS_GAP 8        /* between swatches: STYLEGUIDE section 3, at least 8 between targets */
#define COLORS_PITCH (COLORS_SW_H + COLORS_GAP)
#define COLORS_BTN_GAP 12   /* swatches to the Automatisch / Geen buttons (was 6: they sat on the colours) */
#define COLORS_BTN_H 34

static void colors_paint(lv_obj_t * m) {
    modes_t * s = (modes_t *)lv_obj_get_user_data(m);
    if (!s) return;
    for (int i = 0; i < s->n; i++) {
        lv_obj_t * b = lv_obj_get_child(m, i);
        if (!b) continue;
        lv_obj_set_style_border_width(b, i == s->sel ? 3 : 0, 0);
        lv_obj_set_style_border_color(b, lv_color_hex(THEME_TEXT_HI), 0);
    }
    for (int k = 0; k < 2; k++) {                           /* Automatisch (-1), Geen (-2) */
        lv_obj_t * b = lv_obj_get_child(m, s->n + k);
        if (b) lv_obj_set_style_bg_color(b, lv_color_hex(s->sel == -1 - k ? THEME_BTN_ACCENT : THEME_BTN_BG), 0);
    }
}

static void colors_click(lv_event_t * e) {
    lv_obj_t * b = lv_event_get_target(e);
    lv_obj_t * m = lv_obj_get_parent(b);
    modes_t * s = (modes_t *)lv_obj_get_user_data(m);
    int v = (int)(intptr_t)lv_obj_get_user_data(b);
    if (!s || v == s->sel) return;
    s->sel = v;
    colors_paint(m);
    lv_event_send(m, LV_EVENT_VALUE_CHANGED, NULL);
}

lv_obj_t * ui_form_colors(ui_form_t * f, int span, const uint32_t * pal, int n, int sel,
                          const char * auto_text, const char * none_text, lv_event_cb_t cb, void * ud) {
    int x, w;
    if (n > 16) n = 16;
    int rows = (n + COLORS_PER_ROW - 1) / COLORS_PER_ROW;
    int h = rows * COLORS_PITCH - COLORS_GAP + COLORS_BTN_GAP + COLORS_BTN_H;
    slot(f, span, h, &x, &w);
    lv_obj_t * m = lv_obj_create(f->parent);
    lv_obj_remove_style_all(m);
    lv_obj_set_size(m, SX(w), SY(h));
    lv_obj_align(m, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y));
    lv_obj_clear_flag(m, LV_OBJ_FLAG_SCROLLABLE);
    modes_t * s = (modes_t *)lv_mem_alloc(sizeof *s);
    if (!s) return m;
    s->n = n; s->sel = (sel >= -2 && sel < n) ? sel : -1;
    lv_obj_set_user_data(m, s);
    lv_obj_add_event_cb(m, modes_del, LV_EVENT_DELETE, NULL);
    const int g = COLORS_GAP;
    int sw = (w - (COLORS_PER_ROW - 1) * g) / COLORS_PER_ROW;
    for (int i = 0; i < n; i++) {
        lv_obj_t * b = lv_btn_create(m);
        lv_obj_set_size(b, SX(sw), SY(COLORS_SW_H));
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX((i % COLORS_PER_ROW) * (sw + g)), SY((i / COLORS_PER_ROW) * COLORS_PITCH));
        lv_obj_set_style_pad_all(b, 0, 0);
        lv_obj_set_style_radius(b, 8, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(pal[i]), 0);
        lv_obj_set_user_data(b, (void *)(intptr_t)i);
        lv_obj_add_event_cb(b, colors_click, LV_EVENT_CLICKED, NULL);
    }
    const char * txt[2] = { auto_text, none_text };
    const int bw[2] = { 150, 100 };
    for (int k = 0; k < 2; k++) {
        lv_obj_t * b = lv_btn_create(m);
        lv_obj_set_size(b, SX(bw[k]), SY(COLORS_BTN_H));
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(k ? bw[0] + g : 0), SY(rows * COLORS_PITCH - COLORS_GAP + COLORS_BTN_GAP));
        lv_obj_set_style_pad_all(b, 0, 0);
        lv_obj_set_user_data(b, (void *)(intptr_t)(-1 - k));
        lv_obj_add_event_cb(b, colors_click, LV_EVENT_CLICKED, NULL);
        lv_obj_t * t = lv_label_create(b);
        lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(t, SF(14), 0);
        lv_label_set_text(t, txt[k]);
        lv_obj_center(t);
    }
    colors_paint(m);
    if (cb) lv_obj_add_event_cb(m, cb, LV_EVENT_VALUE_CHANGED, ud);
    return m;
}

int ui_form_colors_get(lv_obj_t * m) {
    modes_t * s = m ? (modes_t *)lv_obj_get_user_data(m) : NULL;
    return s ? s->sel : -1;
}

void ui_form_colors_set(lv_obj_t * m, int sel) {
    modes_t * s = m ? (modes_t *)lv_obj_get_user_data(m) : NULL;
    if (!s || sel < -2 || sel >= s->n) return;
    s->sel = sel;
    colors_paint(m);
}

/* ---- a card that shows the current choice and opens a screen to change it ---- */

typedef struct { lv_obj_t * name, * sub, * badge, * badge_lbl; lv_coord_t w; } cardpick_t;

static void cardpick_free(lv_event_t * e) {
    lv_obj_t * c = lv_event_get_target(e);
    cardpick_t * s = (cardpick_t *)lv_obj_get_user_data(c);
    if (s) { lv_obj_set_user_data(c, NULL); lv_mem_free(s); }
}

void ui_form_card_pick_set(lv_obj_t * card, const char * name, const char * sub, const char * badge) {
    cardpick_t * s = card ? (cardpick_t *)lv_obj_get_user_data(card) : NULL;
    if (!s) return;
    lv_coord_t x = SX(12);
    if (badge && badge[0]) {
        lv_label_set_text(s->badge_lbl, badge);
        lv_point_t sz;
        lv_txt_get_size(&sz, badge, SF(12), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        lv_obj_set_size(s->badge, sz.x + SX(14), SY(20));
        lv_obj_align(s->badge, LV_ALIGN_TOP_LEFT, x, SY(8));
        lv_obj_clear_flag(s->badge, LV_OBJ_FLAG_HIDDEN);
        x += sz.x + SX(14) + SX(8);
    } else lv_obj_add_flag(s->badge, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s->name, name ? name : "");
    lv_label_set_text(s->sub, sub ? sub : "");
    if (sub && sub[0]) lv_obj_clear_flag(s->sub, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s->sub, LV_OBJ_FLAG_HIDDEN);
    lv_coord_t w = s->w - x - SX(132);                            /* the rest up to the button */
    lv_obj_set_size(s->name, w, SY(22));                          /* one line each, cut with "..." */
    lv_obj_set_size(s->sub, w, SY(16));
    lv_obj_align(s->name, LV_ALIGN_TOP_LEFT, x, SY(sub && sub[0] ? 5 : 14));   /* one line: in the middle */
    lv_obj_align(s->sub, LV_ALIGN_TOP_LEFT, x, SY(28));
}

lv_obj_t * ui_form_card_pick(ui_form_t * f, int span, const char * label, const char * name, const char * sub,
                             const char * badge, const char * btn_text, lv_event_cb_t cb, void * ud) {
    const int CH = 50;
    int x, w;
    slot(f, span, UI_FORM_LABEL_H + CH, &x, &w);
    small_label(f->parent, label, x, f->y, w);
    lv_obj_t * c = lv_obj_create(f->parent);
    lv_obj_set_size(c, SX(w), SY(CH));
    lv_obj_align(c, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y + UI_FORM_LABEL_H));
    lv_obj_set_style_bg_color(c, lv_color_hex(THEME_BG), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(c, 0, 0);
    lv_obj_set_style_radius(c, 8, 0);
    lv_obj_set_style_pad_all(c, 0, 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    cardpick_t * s = (cardpick_t *)lv_mem_alloc(sizeof *s);
    if (!s) return c;
    s->w = SX(w);
    s->badge = lv_obj_create(c);
    lv_obj_remove_style_all(s->badge);
    lv_obj_set_style_radius(s->badge, 5, 0);
    lv_obj_set_style_bg_color(s->badge, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_bg_opa(s->badge, LV_OPA_COVER, 0);
    s->badge_lbl = lv_label_create(s->badge);
    lv_obj_set_style_text_color(s->badge_lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(s->badge_lbl, SF(12), 0);
    lv_obj_center(s->badge_lbl);
    s->name = lv_label_create(c);
    lv_obj_set_style_text_color(s->name, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(s->name, SF(16), 0);
    lv_label_set_long_mode(s->name, LV_LABEL_LONG_DOT);
    s->sub = lv_label_create(c);
    lv_obj_set_style_text_color(s->sub, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(s->sub, SF(12), 0);
    lv_label_set_long_mode(s->sub, LV_LABEL_LONG_DOT);
    lv_obj_set_user_data(c, s);
    lv_obj_add_event_cb(c, cardpick_free, LV_EVENT_DELETE, NULL);
    lv_obj_t * b = lv_btn_create(c);                          /* "Wijzigen" with a pencil: it opens a screen */
    lv_obj_set_size(b, SX(120), SY(36));
    lv_obj_align(b, LV_ALIGN_RIGHT_MID, -SX(8), 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(UI_FORM_BTN_SEC), 0);
    lv_obj_t * bl = lv_label_create(b);
    lv_obj_set_style_text_color(bl, lv_color_hex(theme_text_on(UI_FORM_BTN_SEC)), 0);
    lv_obj_set_style_text_font(bl, SF(14), 0);
    lv_label_set_text_fmt(bl, LV_SYMBOL_EDIT " %s", btn_text);
    lv_obj_center(bl);
    if (cb) {
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);              /* a tap anywhere on the card works too */
        lv_obj_add_event_cb(c, cb, LV_EVENT_CLICKED, ud);
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    }
    ui_form_card_pick_set(c, name, sub, badge);
    return c;
}

/* ---- a list of options to pick one from (a full-screen chooser), with an index of letters ---- */

#define PICK_ROW_H 46
#define PICK_ROW_SUB_H 60
#define PICK_ROWS_MAX 128
#define PICK_INDEX_W 48        /* the letter buttons at the right */
typedef struct { int y; int id; char ch; unsigned char pinned; } pickrow_t;
static char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
typedef struct {
    lv_event_cb_t cb; char empty[64]; int n, y, w;
    lv_obj_t * empty_lbl, * index;
    pickrow_t rows[PICK_ROWS_MAX];
} picklist_t;

static void picklist_free(lv_event_t * e) {
    lv_obj_t * l = lv_event_get_target(e);
    picklist_t * s = (picklist_t *)lv_obj_get_user_data(l);
    if (s) { lv_obj_set_user_data(l, NULL); lv_mem_free(s); }
}

void ui_form_picklist_clear(lv_obj_t * l) {
    picklist_t * s = l ? (picklist_t *)lv_obj_get_user_data(l) : NULL;
    if (!s) return;
    lv_obj_clean(l);
    s->n = 0; s->y = 4;
    s->empty_lbl = lv_label_create(l);
    lv_obj_set_style_text_color(s->empty_lbl, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(s->empty_lbl, SF(14), 0);
    lv_label_set_text(s->empty_lbl, s->empty);
    lv_obj_align(s->empty_lbl, LV_ALIGN_TOP_MID, 0, SY(20));
    lv_obj_scroll_to_y(l, 0, LV_ANIM_OFF);
}

/* Scroll to the first row whose first letter is from..to (not a pinned row); with none there, to the next row after
 * the group, else the last one. Returns that row's id, or -1 for an empty list. */
int ui_form_picklist_jump(lv_obj_t * l, char from, char to) {
    picklist_t * s = l ? (picklist_t *)lv_obj_get_user_data(l) : NULL;
    if (!s || s->n == 0) return -1;
    int at = -1, after = -1;
    for (int i = 0; i < s->n; i++) {
        if (s->rows[i].pinned) continue;
        char c = s->rows[i].ch;
        if (c >= from && c <= to) { at = i; break; }
        if (c > to && after < 0) after = i;
    }
    if (at < 0) at = after;
    if (at < 0) at = s->n - 1;
    lv_obj_scroll_to_y(l, SY(s->rows[at].y - 4), LV_ANIM_ON);
    return s->rows[at].id;
}

static void index_click(lv_event_t * e) {
    lv_obj_t * b = lv_event_get_target(e);
    lv_obj_t * l = (lv_obj_t *)lv_event_get_user_data(e);
    intptr_t v = (intptr_t)lv_obj_get_user_data(b);
    ui_form_picklist_jump(l, (char)(v >> 8), (char)(v & 0xff));
}

lv_obj_t * ui_form_picklist(ui_form_t * f, int span, int h, const char * empty_text, lv_event_cb_t cb, const char * letters) {
    int x, w;
    slot(f, span, h, &x, &w);
    int lw = letters ? w - PICK_INDEX_W - 8 : w;
    lv_obj_t * l = lv_obj_create(f->parent);
    lv_obj_set_size(l, SX(lw), SY(h));
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y));
    lv_obj_set_style_bg_color(l, lv_color_hex(THEME_BG), 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(l, 0, 0);
    lv_obj_set_style_radius(l, 8, 0);
    lv_obj_set_style_pad_all(l, 0, 0);
    lv_obj_add_flag(l, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(l, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(l, LV_SCROLLBAR_MODE_AUTO);
    picklist_t * s = (picklist_t *)lv_mem_alloc(sizeof *s);
    if (!s) return l;
    memset(s, 0, sizeof *s);
    s->cb = cb; s->w = lw;
    snprintf(s->empty, sizeof s->empty, "%s", empty_text ? empty_text : "");
    lv_obj_set_user_data(l, s);
    lv_obj_add_event_cb(l, picklist_free, LV_EVENT_DELETE, NULL);
    if (letters && letters[0]) {                                 /* "A|B-C|D-G": one button each, a tap jumps there */
        char buf[80];
        snprintf(buf, sizeof buf, "%s", letters);
        int n = 1;
        for (const char * p = buf; *p; p++) if (*p == '|') n++;
        lv_obj_t * ix = lv_obj_create(f->parent);
        lv_obj_remove_style_all(ix);
        lv_obj_set_size(ix, SX(PICK_INDEX_W), SY(h));
        lv_obj_align(ix, LV_ALIGN_TOP_LEFT, SX(x + w - PICK_INDEX_W), SY(f->y));
        lv_obj_clear_flag(ix, LV_OBJ_FLAG_SCROLLABLE);
        s->index = ix;
        int bh = (h - (n - 1) * 4) / n, k = 0;
        char * save = NULL;
        for (char * g = strtok_r(buf, "|", &save); g; g = strtok_r(NULL, "|", &save), k++) {
            size_t gl = strlen(g);
            lv_obj_t * b = lv_btn_create(ix);
            lv_obj_set_size(b, SX(PICK_INDEX_W), SY(bh));
            lv_obj_align(b, LV_ALIGN_TOP_LEFT, 0, SY(k * (bh + 4)));
            lv_obj_set_style_pad_all(b, 0, 0);
            lv_obj_set_style_radius(b, 6, 0);
            lv_obj_set_style_bg_color(b, lv_color_hex(UI_FORM_BTN_SEC), 0);
            char lo = lc(g[0]), hi = lc(g[gl - 1]);
            lv_obj_set_user_data(b, (void *)(intptr_t)(((int)(unsigned char)lo << 8) | (unsigned char)hi));
            lv_obj_add_event_cb(b, index_click, LV_EVENT_CLICKED, l);
            lv_obj_t * t = lv_label_create(b);
            lv_obj_set_style_text_color(t, lv_color_hex(theme_text_on(UI_FORM_BTN_SEC)), 0);
            lv_obj_set_style_text_font(t, SF(12), 0);
            lv_label_set_text(t, g);
            lv_obj_center(t);
        }
    }
    ui_form_picklist_clear(l);
    return l;
}

/* Show or hide the list together with its letter buttons. */
void ui_form_picklist_show(lv_obj_t * l, int show) {
    picklist_t * s = l ? (picklist_t *)lv_obj_get_user_data(l) : NULL;
    if (!s) return;
    if (show) lv_obj_clear_flag(l, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
    if (s->index) { if (show) lv_obj_clear_flag(s->index, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s->index, LV_OBJ_FLAG_HIDDEN); }
}

void ui_form_picklist_add(lv_obj_t * l, const char * text, const char * sub, const char * tag, int selected, int pinned, int id) {
    picklist_t * s = l ? (picklist_t *)lv_obj_get_user_data(l) : NULL;
    if (!s) return;
    if (s->empty_lbl) { lv_obj_del(s->empty_lbl); s->empty_lbl = NULL; }
    int rh = (sub && sub[0]) ? PICK_ROW_SUB_H : PICK_ROW_H;
    if (s->n < PICK_ROWS_MAX) {
        pickrow_t * r = &s->rows[s->n];
        r->y = s->y; r->id = id; r->pinned = (unsigned char)pinned;
        r->ch = lc(text && text[0] ? text[0] : ' ');
    }
    lv_obj_t * row = lv_obj_create(l);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, SX(s->w - 12), SY(rh));
    lv_obj_set_pos(row, SX(6), SY(s->y));
    lv_obj_set_style_radius(row, 8, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_bg_opa(row, selected ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    if (s->cb) lv_obj_add_event_cb(row, s->cb, LV_EVENT_CLICKED, (void *)(intptr_t)id);
    int right = s->w - 12 - 10;                                    /* design px, from the row's left edge */
    if (selected) {
        lv_obj_t * ck = lv_label_create(row);
        lv_obj_set_style_text_color(ck, lv_color_hex(UI_OK), 0);
        lv_label_set_text(ck, LV_SYMBOL_OK);
        lv_obj_align(ck, LV_ALIGN_TOP_LEFT, SX(right - 18), SY((rh - 20) / 2));
        right -= 28;
    }
    int tagw = 0;
    if (tag && tag[0]) {
        lv_point_t sz;
        lv_txt_get_size(&sz, tag, SF(12), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        tagw = sz.x * DESIGN_HOR / DISP_HOR + 16;
        lv_obj_t * c = lv_obj_create(row);
        lv_obj_remove_style_all(c);
        lv_obj_set_size(c, SX(tagw), SY(20));
        lv_obj_align(c, LV_ALIGN_TOP_LEFT, SX(right - tagw), SY((rh - 20) / 2));
        lv_obj_set_style_radius(c, 5, 0);
        lv_obj_set_style_bg_color(c, lv_color_hex(THEME_BTN_BG), 0);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        lv_obj_clear_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t * ct = lv_label_create(c);
        lv_obj_set_style_text_color(ct, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(ct, SF(12), 0);
        lv_label_set_text(ct, tag);
        lv_obj_center(ct);
    }
    int tw = right - tagw - 8 - 12;
    lv_obj_t * t = lv_label_create(row);
    lv_obj_set_size(t, SX(tw), SY(22));
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(16), 0);
    lv_label_set_text(t, text ? text : "");
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, SX(12), SY(sub && sub[0] ? 8 : (rh - 22) / 2));
    if (sub && sub[0]) {
        lv_obj_t * st = lv_label_create(row);
        lv_obj_set_size(st, SX(tw), SY(16));
        lv_label_set_long_mode(st, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_color(st, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(st, SF(12), 0);
        lv_label_set_text(st, sub);
        lv_obj_align(st, LV_ALIGN_TOP_LEFT, SX(12), SY(32));
    }
    s->y += rh + 2;
    s->n++;
}

int ui_form_picklist_count(lv_obj_t * l) {
    picklist_t * s = l ? (picklist_t *)lv_obj_get_user_data(l) : NULL;
    return s ? s->n : 0;
}

/* ---- a number with - and + buttons ---- */

typedef struct { int lo, hi, val, wrap, step, tenths; char fmt[24]; lv_obj_t * lbl; } stepper_t;

static void stepper_free(lv_event_t * e) {
    lv_obj_t * c = lv_event_get_target(e);
    stepper_t * s = (stepper_t *)lv_obj_get_user_data(c);
    if (s) { lv_obj_set_user_data(c, NULL); lv_mem_free(s); }
}

static void stepper_show(stepper_t * s) {
    char b[32];
    if (s->tenths) {
        /* a value below zero: "-1.5"; a format that starts with "+" gets a plus for a value above zero ("+1.0", never "+0.0") */
        const char * fm = s->fmt;
        const char * sg = s->val < 0 ? "-" : "";
        if (fm[0] == '+') { fm++; if (s->val > 0) sg = "+"; }
        int a = s->val < 0 ? -s->val : s->val;
        char t[24];
        snprintf(t, sizeof t, fm, a / 10, a % 10);
        snprintf(b, sizeof b, "%s%s", sg, t);
    } else         snprintf(b, sizeof b, s->fmt, s->val);
    lv_label_set_text(s->lbl, b);
}

void ui_form_stepper_set(lv_obj_t * c, int v) {
    stepper_t * s = c ? (stepper_t *)lv_obj_get_user_data(c) : NULL;
    if (!s) return;
    s->val = v < s->lo ? s->lo : v > s->hi ? s->hi : v;
    stepper_show(s);
}

int ui_form_stepper_get(lv_obj_t * c) {
    stepper_t * s = c ? (stepper_t *)lv_obj_get_user_data(c) : NULL;
    return s ? s->val : 0;
}

/* One step (delta +1 or -1), as a tap on - or +; sends LV_EVENT_VALUE_CHANGED when the value changed. */
void ui_form_stepper_step(lv_obj_t * c, int delta) {
    stepper_t * s = c ? (stepper_t *)lv_obj_get_user_data(c) : NULL;
    if (!s) return;
    int v = s->val + delta * (s->step > 0 ? s->step : 1);
    if (v > s->hi) v = s->wrap ? s->lo : s->hi;
    if (v < s->lo) v = s->wrap ? s->hi : s->lo;
    if (v == s->val) return;
    s->val = v;
    stepper_show(s);
    lv_event_send(c, LV_EVENT_VALUE_CHANGED, NULL);
}

static void stepper_btn(lv_event_t * e) {                 /* a tap, and every repeat while the button is held */
    lv_obj_t * b = lv_event_get_target(e);
    lv_obj_t * c = lv_obj_get_parent(b);
    ui_form_stepper_step(c, (int)(intptr_t)lv_obj_get_user_data(b));
}


/* Steps of more than 1 and a value in tenths: the value is stored as an integer (200 = 20.0); fmt gets the whole part and
 * the tenth ("%d.%d \xc2\xb0C"; below zero a minus is put in front, a format that starts with a plus ("+%d.%d") shows a plus above zero). A tap changes the value by `step` (5 = half a degree). */
void ui_form_stepper_cfg(lv_obj_t * c, int step, int tenths) {
    stepper_t * s = c ? (stepper_t *)lv_obj_get_user_data(c) : NULL;
    if (!s) return;
    s->step = step > 0 ? step : 1;
    s->tenths = tenths ? 1 : 0;
    stepper_show(s);
}

lv_obj_t * ui_form_stepper_big(ui_form_t * f, int span, const char * label, int lo, int hi, int val, int wrap,
                               const char * fmt, lv_event_cb_t cb, void * ud);
static lv_obj_t * stepper_make(ui_form_t * f, int span, const char * label, int lo, int hi, int val, int wrap,
                               const char * fmt, lv_event_cb_t cb, void * ud, int big) {
    const int BH = big ? UI_FORM_STEPPER_BIG_H : 44;
    const int LH = label && label[0] ? UI_FORM_LABEL_H : 0;      /* no label: the control stands alone in a block */
    int x, w;
    slot(f, span, LH + BH, &x, &w);
    lv_obj_t * c = lv_obj_create(f->parent);                  /* label and the three parts: ui_form_enable(c) dims all */
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, SX(w), SY(LH + BH));
    lv_obj_align(c, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y));
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    if (LH) small_label(c, label, 0, 0, w);
    stepper_t * s = (stepper_t *)lv_mem_alloc(sizeof *s);
    if (!s) return c;
    memset(s, 0, sizeof *s);
    s->step = 1;
    s->lo = lo; s->hi = hi; s->wrap = wrap;
    snprintf(s->fmt, sizeof s->fmt, "%s", fmt && fmt[0] ? fmt : "%d");
    lv_obj_set_user_data(c, s);
    lv_obj_add_event_cb(c, stepper_free, LV_EVENT_DELETE, NULL);
    const int BW = big ? UI_FORM_STEPPER_BIG_H + 20 : 60, G = 8;
    int VW = w - 2 * BW - 2 * G;                                  /* the value fills the column */
    if (VW < 100) VW = 100;
    for (int k = 0; k < 2; k++) {                              /* k 0 = minus, 1 = plus */
        lv_obj_t * b = lv_btn_create(c);
        lv_obj_set_size(b, SX(BW), SY(BH));
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(k ? BW + G + VW + G : 0), SY(LH));
        lv_obj_set_style_pad_all(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(UI_FORM_BTN_SEC), 0);
        lv_obj_set_user_data(b, (void *)(intptr_t)(k ? 1 : -1));
        lv_obj_add_event_cb(b, stepper_btn, LV_EVENT_SHORT_CLICKED, NULL);
        lv_obj_add_event_cb(b, stepper_btn, LV_EVENT_LONG_PRESSED_REPEAT, NULL);
        lv_obj_t * t = lv_label_create(b);
        lv_obj_set_style_text_color(t, lv_color_hex(theme_text_on(UI_FORM_BTN_SEC)), 0);
        lv_obj_set_style_text_font(t, SF(big ? 28 : 22), 0);
        lv_label_set_text(t, k ? "+" : "-");
        lv_obj_center(t);
    }
    lv_obj_t * vb = lv_obj_create(c);                          /* the value, like a field */
    lv_obj_set_size(vb, SX(VW), SY(BH));
    lv_obj_align(vb, LV_ALIGN_TOP_LEFT, SX(BW + G), SY(LH));
    lv_obj_set_style_bg_color(vb, lv_color_hex(0xf0f0f5), 0);
    lv_obj_set_style_bg_opa(vb, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(vb, 0, 0);
    lv_obj_set_style_radius(vb, 8, 0);
    lv_obj_set_style_pad_all(vb, 0, 0);
    lv_obj_clear_flag(vb, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    s->lbl = lv_label_create(vb);
    lv_obj_set_style_text_color(s->lbl, lv_color_hex(0x282832), 0);
    lv_obj_set_style_text_font(s->lbl, SF(big ? 28 : 22), 0);
    lv_obj_center(s->lbl);
    ui_form_stepper_set(c, val);
    if (cb) lv_obj_add_event_cb(c, cb, LV_EVENT_VALUE_CHANGED, ud);
    return c;
}
lv_obj_t * ui_form_stepper(ui_form_t * f, int span, const char * label, int lo, int hi, int val, int wrap,
                           const char * fmt, lv_event_cb_t cb, void * ud) {
    return stepper_make(f, span, label, lo, hi, val, wrap, fmt, cb, ud, 0);
}
lv_obj_t * ui_form_stepper_big(ui_form_t * f, int span, const char * label, int lo, int hi, int val, int wrap,
                               const char * fmt, lv_event_cb_t cb, void * ud) {
    return stepper_make(f, span, label, lo, hi, val, wrap, fmt, cb, ud, 1);
}

/* ---- confirm dialog ---- */

/* A yes handler may close the whole window too (Verwijderen in Agenda aanpassen, Sluiten zonder toevoegen). LVGL
 * runs async calls newest first, so the window's delete ran before the popup's and the popup was then freed twice
 * (found by sim `closetest` under ASan). Delete the popup only when it still exists. */
static void dlg_del_if_alive(void * bd) { if (lv_obj_is_valid((lv_obj_t *)bd)) lv_obj_del((lv_obj_t *)bd); }
static void dlg_close(lv_event_t * e) {
    lv_obj_t * bd = lv_obj_get_parent(lv_obj_get_parent(lv_event_get_target(e)));
    lv_obj_add_flag(bd, LV_OBJ_FLAG_HIDDEN);    /* gone at once; deleted after the click */
    lv_async_call(dlg_del_if_alive, bd);
}

/* The frame of a confirm dialog: the backdrop that keeps taps from the window below, the card (dw x dh design px),
 * its title, and the two buttons ("stay" at the left, "do it" at the right). The caller puts the text in between. */
static lv_obj_t * dialog_frame(lv_obj_t * parent, const char * title, int dw, int dh, lv_obj_t ** dlg_out) {
    lv_obj_t * bd = lv_obj_create(parent);
    lv_obj_remove_style_all(bd);
    lv_obj_set_size(bd, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(bd, 0, 0);
    lv_obj_set_style_bg_color(bd, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(bd, LV_OPA_60, 0);
    lv_obj_clear_flag(bd, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(bd, LV_OBJ_FLAG_CLICKABLE);          /* taps must not reach the window below */
    ui_page_raise_header(parent);                        /* ... but the X of the page still closes it */
    lv_obj_t * dlg = lv_obj_create(bd);
    lv_obj_set_size(dlg, SX(dw), SY(dh));
    lv_obj_center(dlg);
    lv_obj_set_style_bg_color(dlg, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_border_color(dlg, lv_color_hex(THEME_ACCENT_BLUE), 0);
    lv_obj_set_style_border_width(dlg, 2, 0);
    lv_obj_set_style_radius(dlg, 14, 0);
    lv_obj_set_style_pad_all(dlg, 0, 0);
    lv_obj_clear_flag(dlg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * t = lv_label_create(dlg);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(22), 0);
    lv_label_set_text(t, title);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, SX(24), SY(20));
    *dlg_out = dlg;
    return bd;
}
/* The two buttons, added last (the stay button is the second to last child of the card, the "do it" button the last). */
static void dialog_buttons(lv_obj_t * dlg, int dw, const char * no_text, const char * yes_text, uint32_t yes_col,
                           lv_event_cb_t yes_cb, void * ud) {
    /* Two standard buttons, 270 each (600 wide card). A longer text makes its button wider while both still fit (the
     * other one keeps what it needs); when even that is too little, the text is cut with "..." (ui_form_button). */
    if (!yes_text) return;               /* a message while the screen is busy: no buttons */
    const int avail = dw - 60;
    int wn = 270, wy = 270;
    int nn = no_text ? btn_text_w(no_text) + 40 : 0, ny = btn_text_w(yes_text) + 40;
    if ((nn > 270 || ny > 270) && nn + ny <= avail) {
        int rest = (avail - nn - ny) / 2;
        wn = nn + rest; wy = ny + rest;
    }
    if (no_text) {
        lv_obj_t * bn = ui_form_button(dlg, no_text, wn, UI_FORM_BTN_SEC, dlg_close, NULL);   /* the "stay" button is a helper button */
        lv_obj_align(bn, LV_ALIGN_BOTTOM_LEFT, SX(24), -SY(20));
    }
    lv_obj_t * by = ui_form_button(dlg, yes_text, wy, yes_col ? yes_col : UI_FORM_BTN_DO, dlg_close, NULL);
    lv_obj_align(by, LV_ALIGN_BOTTOM_RIGHT, -SX(24), -SY(20));
    if (yes_cb) lv_obj_add_event_cb(by, yes_cb, LV_EVENT_CLICKED, ud);
}

/* An empty popup of the same look as ui_form_dialog(): the caller adds its own content and buttons to *panel. */
lv_obj_t * ui_form_popup(lv_obj_t * parent, const char * title, int w, int h, lv_obj_t ** panel) {
    lv_obj_t * dlg;
    lv_obj_t * bd = dialog_frame(parent, title, w, h, &dlg);
    if (panel) *panel = dlg;
    return bd;
}
void ui_form_popup_close(lv_obj_t * backdrop) {
    if (!backdrop || !lv_obj_is_valid(backdrop)) return;
    lv_obj_add_flag(backdrop, LV_OBJ_FLAG_HIDDEN);
    lv_async_call(dlg_del_if_alive, backdrop);
}

lv_obj_t * ui_form_dialog(lv_obj_t * parent, const char * title, const char * body,
                          const char * no_text, const char * yes_text, uint32_t yes_col,
                          lv_event_cb_t yes_cb, void * ud) {
    lv_obj_t * dlg;
    lv_obj_t * bd = dialog_frame(parent, title, 600, 320, &dlg);
    lv_obj_t * b = lv_label_create(dlg);
    lv_obj_set_style_text_color(b, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(b, SF(16), 0);
    lv_obj_set_width(b, SX(552));
    lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
    lv_label_set_text(b, body);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(24), SY(64));
    dialog_buttons(dlg, 600, no_text, yes_text, yes_col, yes_cb, ud);
    return bd;
}

/* A confirm dialog that explains choices: each term (a word in the accent colour) stands in a column at the left,
 * its explanation at the right, wrapped under itself (a hanging indent); `closing` is the last paragraph. 700 x 330. */
lv_obj_t * ui_form_dialog_terms(lv_obj_t * parent, const char * title, const char * const * terms,
                                const char * const * texts, int n, const char * closing,
                                const char * no_text, const char * yes_text, uint32_t yes_col,
                                lv_event_cb_t yes_cb, void * ud) {
    lv_obj_t * dlg;
    lv_obj_t * bd = dialog_frame(parent, title, 700, 330, &dlg);
    const int TERM_W = 150, TX = 24, TW = 700 - 2 * TX - TERM_W;
    int y = 64;
    for (int i = 0; i < n; i++) {
        lv_obj_t * tl = lv_label_create(dlg);
        lv_obj_set_style_text_color(tl, lv_color_hex(THEME_ACCENT_BLUE), 0);
        lv_obj_set_style_text_font(tl, SF(16), 0);
        lv_label_set_text(tl, terms[i]);
        lv_obj_align(tl, LV_ALIGN_TOP_LEFT, SX(TX), SY(y));
        lv_obj_t * xl = lv_label_create(dlg);
        lv_obj_set_style_text_color(xl, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(xl, SF(16), 0);
        lv_obj_set_width(xl, SX(TW));
        lv_label_set_long_mode(xl, LV_LABEL_LONG_WRAP);
        lv_label_set_text(xl, texts[i]);
        lv_obj_align(xl, LV_ALIGN_TOP_LEFT, SX(TX + TERM_W), SY(y));
        lv_obj_update_layout(xl);
        y += (int)lv_obj_get_height(xl) * DESIGN_VER / DISP_VER + 8;
    }
    if (closing && closing[0]) {
        lv_obj_t * cl = lv_label_create(dlg);
        lv_obj_set_style_text_color(cl, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(cl, SF(16), 0);
        lv_obj_set_width(cl, SX(700 - 2 * TX));
        lv_label_set_long_mode(cl, LV_LABEL_LONG_WRAP);
        lv_label_set_text(cl, closing);
        lv_obj_align(cl, LV_ALIGN_TOP_LEFT, SX(TX), SY(y + 10));
    }
    dialog_buttons(dlg, 700, no_text, yes_text, yes_col, yes_cb, ud);
    return bd;
}

/* A question with one field (rename, a meter reading): the card sits at the top, under the header of the window,
 * so the keyboard fits below it on a Toon 1 too (the Z-Wave rename window). */
static void prompt_close(lv_event_t * e) {
    lv_obj_t * bd = (lv_obj_t *)lv_event_get_user_data(e);
    lv_obj_add_flag(bd, LV_OBJ_FLAG_HIDDEN);
    lv_async_call(dlg_del_if_alive, bd);
}
static lv_obj_t * prompt_btn(lv_obj_t * card, const char * text, uint32_t col, lv_align_t al, int w) {
    lv_obj_t * b = ui_form_button(card, text, w, col, NULL, NULL);   /* the standard button (STYLEGUIDE 9.2) */
    lv_obj_align(b, al, 0, 0);
    return b;
}
lv_obj_t * ui_form_prompt(lv_obj_t * parent, const char * title, const char * sub, const char * value,
                          const char * no_text, const char * yes_text, lv_event_cb_t yes_cb, void * ud, lv_obj_t ** ta_out) {
    lv_obj_t * bd = lv_obj_create(parent);
    lv_obj_remove_style_all(bd);
    lv_obj_set_size(bd, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(bd, 0, 0);
    lv_obj_set_style_bg_color(bd, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(bd, LV_OPA_70, 0);
    lv_obj_clear_flag(bd, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(bd, LV_OBJ_FLAG_CLICKABLE);          /* taps must not reach the window below */
    ui_page_raise_header(parent);                        /* ... but the X of the window still closes it */
    int has_sub = sub && sub[0];
    int W = 640, H = has_sub ? 204 : 182;
    lv_obj_t * card = lv_obj_create(bd);
    lv_obj_set_size(card, SX(W), SY(H));
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, SY(68));      /* under the header, above the keyboard */
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_pad_all(card, SX(16), 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t * t = lv_label_create(card);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(22), 0);
    lv_obj_set_width(t, SX(W - 32));
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_label_set_text(t, title ? title : "");
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
    int y = 36;
    if (has_sub) {
        lv_obj_t * s = lv_label_create(card);
        lv_obj_set_style_text_color(s, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(s, SF(14), 0);
        lv_obj_set_width(s, SX(W - 32));
        lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
        lv_label_set_text(s, sub);
        lv_obj_align(s, LV_ALIGN_TOP_LEFT, 0, SY(y));
        y += 22;
    }
    lv_obj_t * ta = lv_textarea_create(card);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_text(ta, value ? value : "");
    lv_obj_set_size(ta, SX(W - 32), SY(UI_FORM_FIELD_H));
    lv_obj_align(ta, LV_ALIGN_TOP_LEFT, 0, SY(y));
    int bw = (W - 32 - 16) / 2;
    lv_obj_t * bn = prompt_btn(card, no_text, UI_FORM_BTN_SEC, LV_ALIGN_BOTTOM_LEFT, bw);
    lv_obj_add_event_cb(bn, prompt_close, LV_EVENT_CLICKED, bd);
    lv_obj_t * by = prompt_btn(card, yes_text, UI_FORM_BTN_DO, LV_ALIGN_BOTTOM_RIGHT, bw);
    if (yes_cb) lv_obj_add_event_cb(by, yes_cb, LV_EVENT_CLICKED, ud);   /* first: the field is still there */
    lv_obj_add_event_cb(by, prompt_close, LV_EVENT_CLICKED, bd);
    if (ta_out) *ta_out = ta;
    if (ui_form_kb_hook) ui_form_kb_hook(card);          /* the field opens the keyboard (set by the Settings screen) */
    return bd;
}
void (*ui_form_kb_hook)(lv_obj_t * tree) = NULL;

/* ---- enable / dim ---- */

/* Dimming a block must not restyle every button, switch and slider in it: each of those has a theme transition
 * for its disabled look, and many of them animating at once flickers. So a block is dimmed the way ui_page gates a
 * window: one opacity on the block and an invisible object over it that swallows the taps. Only the block itself
 * gets LV_STATE_DISABLED (a plain block has no transitions; a single button or field fades as it always did).
 * ui_form_is_off() says whether a control is inside a dimmed block. */
static const char s_blocker_tag = 0;

static lv_obj_t * find_blocker(lv_obj_t * o) {
    for (int i = (int)lv_obj_get_child_cnt(o) - 1; i >= 0; i--) {
        lv_obj_t * c = lv_obj_get_child(o, i);
        if (lv_obj_get_user_data(c) == (void *)&s_blocker_tag) return c;
    }
    return NULL;
}

void ui_form_enable(lv_obj_t * obj, int enable) {
    if (!obj) return;
    lv_obj_t * b = find_blocker(obj);
    if (enable) {
        if (!b && !lv_obj_has_state(obj, LV_STATE_DISABLED)) return;       /* nothing to undo */
        if (b) lv_obj_del(b);
        lv_obj_clear_state(obj, LV_STATE_DISABLED);
        lv_obj_set_style_opa(obj, LV_OPA_COVER, 0);
        return;
    }
    if (!b) {
        b = lv_obj_create(obj);
        lv_obj_remove_style_all(b);
        lv_obj_set_user_data(b, (void *)&s_blocker_tag);
        lv_obj_add_flag(b, LV_OBJ_FLAG_FLOATING | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(b, LV_PCT(100), LV_PCT(100));
        lv_obj_set_pos(b, 0, 0);
    }
    lv_obj_move_foreground(b);
    lv_obj_add_state(obj, LV_STATE_DISABLED);
    lv_obj_set_style_opa(obj, LV_OPA_40, 0);
}

int ui_form_is_off(lv_obj_t * o) {
    for (int depth = 0; o && depth < 8; depth++, o = lv_obj_get_parent(o))
        if (find_blocker(o)) return 1;
    return 0;
}

/* ---- tabs ---- */

#define TAB_BAR_H UI_TABS_BAR_H   /* the standard height (STYLEGUIDE 9.2 rule 6) */

static void tab_click(lv_event_t * e) {
    ui_tabs_t * t = (ui_tabs_t *)lv_event_get_user_data(e);
    int i = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target(e));
    ui_tabs_select(t, i);
}

void ui_tabs_create(ui_tabs_t * t, lv_obj_t * parent, int x, int y, int w, int h,
                    const char * const * names, int n) {
    memset(t, 0, sizeof *t);
    if (n > UI_TABS_MAX) n = UI_TABS_MAX;
    t->n = n; t->y = y; t->h = h;
    t->bar = lv_obj_create(parent);
    lv_obj_set_size(t->bar, SX(w), SY(TAB_BAR_H));
    lv_obj_set_ext_click_area(t->bar, SX(8) / 2);            /* so a tap just above or below reaches the tabs' margin */
    lv_obj_align(t->bar, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    lv_obj_set_style_bg_opa(t->bar, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(t->bar, 0, 0);
    lv_obj_set_style_pad_all(t->bar, 0, 0);
    lv_obj_clear_flag(t->bar, LV_OBJ_FLAG_SCROLLABLE);
    int gap = 8;
    int bw = (w - (n - 1) * gap) / (n ? n : 1);
    if (n > UI_TABS_FIT) {
        bw = (w - 6 * gap) * 2 / 13;                         /* six and a half */
        lv_obj_add_flag(t->bar, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(t->bar, LV_DIR_HOR);
        lv_obj_set_scrollbar_mode(t->bar, LV_SCROLLBAR_MODE_OFF);
    }
    for (int i = 0; i < n; i++) {
        lv_obj_t * b = lv_btn_create(t->bar);
        lv_obj_set_size(b, SX(bw), SY(TAB_BAR_H));
        lv_obj_set_ext_click_area(b, SX(gap) / 2);          /* a near miss counts: half the gap, never the neighbour */
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(i * (bw + gap)), 0);
        lv_obj_set_user_data(b, (void *)(intptr_t)i);
        lv_obj_add_event_cb(b, tab_click, LV_EVENT_CLICKED, t);
        lv_obj_t * l = lv_label_create(b);
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_width(l, SX(bw - 12));
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_text(l, names[i]);
        lv_obj_center(l);
        t->page[i] = lv_obj_create(parent);
        lv_obj_set_size(t->page[i], SX(w), SY(h));
        lv_obj_align(t->page[i], LV_ALIGN_TOP_LEFT, SX(x), SY(y + TAB_BAR_H + 10));
        lv_obj_set_style_bg_opa(t->page[i], LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(t->page[i], 0, 0);
        lv_obj_set_style_pad_all(t->page[i], 0, 0);
        lv_obj_clear_flag(t->page[i], LV_OBJ_FLAG_SCROLLABLE);
    }
    ui_tabs_select(t, 0);
}

void ui_text_known(char * s, const lv_font_t * f) {
    unsigned char * r = (unsigned char *)s, * w = r;                /* a replacement is never longer than what it replaces */
    while (*r) {
        int n = *r < 0x80 ? 1 : (*r & 0xE0) == 0xC0 ? 2 : (*r & 0xF0) == 0xE0 ? 3 : (*r & 0xF8) == 0xF0 ? 4 : 0;
        uint32_t c = n == 1 ? *r : n == 2 ? *r & 0x1Fu : n == 3 ? *r & 0x0Fu : *r & 0x07u;
        for (int i = 1; i < n; i++) {
            if ((r[i] & 0xC0) != 0x80) { n = 0; break; }             /* cut off or not UTF-8 (also the end of the text) */
            c = (c << 6) | (r[i] & 0x3Fu);
        }
        if (n == 0) { *w++ = '?'; r++; continue; }
        if (n == 1) { *w++ = (*r == '\n' || *r >= 0x20) ? *r : ' '; r++; continue; }
        lv_font_glyph_dsc_t g;
        if (lv_font_get_glyph_dsc(f, &g, c, 0)) { for (int i = 0; i < n; i++) *w++ = *r++; continue; }
        const char * to = "?";
        if (c >= 0x2010 && c <= 0x2015) to = "-";
        else if (c == 0x2212) to = "-";
        else if (c == 0x2192) to = "->";
        else if (c == 0x2190) to = "<-";
        else if (c == 0x2026) to = "...";
        else if (c == 0x2018 || c == 0x2019) to = "'";
        else if (c >= 0x201C && c <= 0x201E) to = "\"";
        else if (c == 0x2022 || c == 0xD7) to = c == 0xD7 ? "x" : "-";
        else if (c == 0xA0) to = " ";
        else if (c == 0xFE0F || c == 0x200D || c == 0xFEFF) to = "";    /* joiners and marks that show nothing */
        while (*to) *w++ = (unsigned char)*to++;
        r += n;
    }
    *w = 0;
}

void ui_tabs_select(ui_tabs_t * t, int i) {
    if (!t || t->n == 0) return;
    if (i < 0 || i >= t->n) i = 0;
    t->sel = i;
    for (int k = 0; k < t->n; k++) {
        lv_obj_t * b = lv_obj_get_child(t->bar, k);
        if (b) lv_obj_set_style_bg_color(b, lv_color_hex(k == i ? THEME_BTN_ACCENT : THEME_BTN_BG), 0);
        if (k == i) lv_obj_clear_flag(t->page[k], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(t->page[k], LV_OBJ_FLAG_HIDDEN);
    }
    if (t->n > UI_TABS_FIT) {                                    /* in the middle, so the tabs at both sides can be reached */
        lv_obj_t * b = lv_obj_get_child(t->bar, i);
        lv_obj_update_layout(t->bar);
        lv_coord_t x = (lv_coord_t)(lv_obj_get_x(b) + lv_obj_get_width(b) / 2 - lv_obj_get_width(t->bar) / 2);
        lv_coord_t max = (lv_coord_t)(lv_obj_get_scroll_left(t->bar) + lv_obj_get_scroll_right(t->bar));
        lv_obj_scroll_to_x(t->bar, LV_CLAMP(0, x, max), LV_ANIM_OFF);
    }
}

/* ---- gallery (sim only) ---- */
#ifdef SIM
#include "i18n.h"
static ui_tabs_t g_gal_tabs;
static lv_obj_t * g_gal_win = NULL;
static void gal_prompt_open(lv_event_t * e) {
    (void)e;
    if (g_gal_win && lv_obj_is_valid(g_gal_win))
        ui_form_prompt(g_gal_win, tr("Wasmachine hernoemen", "Rename Wasmachine"), NULL, "Wasmachine",
                       tr("Behoud Wasmachine", "Keep Wasmachine"), tr("Bewaar nieuwe naam", "Save new name"), NULL, NULL, NULL);
}
static lv_obj_t * gal_terms_make(void) {
    const char * gal_terms[2] = { "OpenTherm", tr("Aan/Uit", "On/Off") };
    const char * tx[2] = { tr("de Toon vraagt de ketel om een temperatuur en leest zijn status.", "the Toon asks the boiler for a temperature and reads its state."),
                           tr("de Toon schakelt de ketel alleen Aan/Uit. Kies dit als je ketel geen OpenTherm heeft.", "the Toon only switches the boiler on and off. Pick this if your boiler has no OpenTherm.") };
    if (!g_gal_win || !lv_obj_is_valid(g_gal_win)) return NULL;
    return ui_form_dialog_terms(g_gal_win, tr("Ketel aansturen met Aan/Uit?", "Drive the boiler with On/Off?"), gal_terms, tx, 2,
                                tr("Werkt de verwarming hierna niet meer goed, zet de instelling dan terug op OpenTherm.", "If the heating does not work well after this, set it back to OpenTherm."),
                                tr("Behoud OpenTherm", "Keep OpenTherm"), tr("Gebruik Aan/Uit", "Use On/Off"), UI_BAD_BG, NULL, NULL);
}
static void gal_terms_open(lv_event_t * e) { (void)e; gal_terms_make(); }
lv_obj_t * ui_form_gallery_terms(void) { return gal_terms_make(); }
lv_obj_t * ui_form_gallery_prompt(void) {
    if (!g_gal_win || !lv_obj_is_valid(g_gal_win)) return NULL;
    return ui_form_prompt(g_gal_win, tr("Wasmachine hernoemen", "Rename Wasmachine"), NULL, "Wasmachine",
                          tr("Behoud Wasmachine", "Keep Wasmachine"), tr("Bewaar nieuwe naam", "Save new name"), NULL, NULL, NULL);
}

void ui_form_gallery(lv_obj_t * body) {
    g_gal_win = lv_obj_get_parent(body);
    ui_form_t f = ui_form_begin(body, 4, 70, 772);
    ui_form_cols(&f, 2);
    ui_form_t a = ui_form_group_begin(&f, 1, tr("GROEP A", "GROUP A"));
    lv_textarea_set_text(ui_form_field(&a, 1, tr("Host", "Host"), 0), "192.168.1.10");
    lv_textarea_set_text(ui_form_field(&a, 1, tr("Poort", "Port"), 120), "1883");
    ui_form_group_end(&a);
    ui_form_t b = ui_form_group_begin(&f, 1, tr("GROEP B (OPTIONEEL)", "GROUP B (OPTIONAL)"));
    ui_form_field(&b, 1, tr("Gebruiker", "User"), 0);
    lv_obj_t * pw = ui_form_field(&b, 1, tr("Wachtwoord", "Password"), 0);
    lv_textarea_set_password_mode(pw, true);
    ui_form_group_end(&b);

    ui_form_cols(&f, 3);
    ui_form_field(&f, 1, tr("Een van drie", "One of three"), 0);
    ui_form_dropdown(&f, 1, tr("Keuze", "Choice"), "A\nB\nC", 1);
    ui_form_field(&f, 1, tr("Een heel lang label dat afgekapt moet worden", "A very long label that must be cut"), 0);

    ui_form_cols(&f, 2);
    ui_form_switch(&f, 1, tr("Een schakelaar", "A switch"), 1, NULL, NULL);
    lv_obj_t * s = ui_form_slider(&f, 1, tr("Helderheid", "Brightness"), 0, 100, 40, NULL, NULL);
    ui_form_slider_value(s, "40 %");

    ui_form_cols(&f, 1);
    ui_form_note(&f, tr("Hulptekst over de volle breedte van het formulier; hij breekt af op de breedte en schuift de rijen eronder omlaag.",
                        "Help text over the full width of the form; it wraps at the width and pushes the rows below it down."));
    ui_form_btn_t bt[3] = {
        { tr("Testen", "Test"), 160, NULL, NULL, 0 },
        { tr("Ontdekken", "Discover"), 160, NULL, NULL, 0 },
        { tr("Toepassen", "Apply"), 200, NULL, NULL, 0 },
    };
    ui_form_buttons(&f, bt, 3, NULL);
    {   /* the standard button on its own (ui_form_button), here with a text too long for it: cut with "..." */
        int cx, cw;
        lv_obj_t * cp = ui_form_custom(&f, 1, UI_FORM_BTN_H, &cx, &cw);
        lv_obj_t * sb = ui_form_button(cp, tr("Losse knop met een te lange tekst", "A single button with a text that is too long"),
                                       220, 0, NULL, NULL);
        lv_obj_align(sb, LV_ALIGN_TOP_LEFT, SX(cx), SY(f.y));
        lv_obj_t * ch = ui_form_chosen(cp, tr("Op de tegel", "On the tile"), 220);   /* "this is the choice now" */
        lv_obj_align(ch, LV_ALIGN_TOP_LEFT, SX(cx + 220 + 12), SY(f.y));
    }

    static const char * names[4];
    names[0] = tr("Eerste", "First"); names[1] = tr("Tweede", "Second"); names[2] = tr("Derde", "Third");
    names[3] = tr("Kaart en stappen", "Card and steps");
    int y = ui_form_end(&f);
    names[2] = tr("Lijst en kleur", "List and colour");
    ui_tabs_create(&g_gal_tabs, body, 4, y, 772, 1300, names, 4);   /* the gallery scrolls: room for the longest tab */
    ui_form_t p0 = ui_form_begin(g_gal_tabs.page[0], 0, 0, 772);
    ui_form_cols(&p0, 2);
    ui_form_field(&p0, 1, tr("Veld op tab 1", "Field on tab 1"), 0);
    ui_form_field(&p0, 1, tr("Nog een veld", "Another field"), 0);
    ui_form_t p1 = ui_form_begin(g_gal_tabs.page[1], 0, 0, 772);
    ui_form_cols(&p1, 2);
    ui_form_stepper(&p1, 1, tr("Uur (na 23:00 komt 00:00)", "Hour (23:00 is followed by 00:00)"), 0, 23, 18, 1, "%02d:00", NULL, NULL);
    lv_obj_t * st = ui_form_stepper(&p1, 1, tr("Temperatuur (stappen van 0,5)", "Temperature (steps of 0.5)"), 50, 300, 205, 0, "%d.%d \xc2\xb0""C", NULL, NULL);
    ui_form_stepper_cfg(st, 5, 1);
    /* check lines: a test in plain words, one dot per line */
    ui_form_cols(&p1, 1);
    ui_form_t ck = ui_form_group_begin(&p1, 1, tr("CONTROLE", "CHECK"));
    lv_obj_t * chk = ui_form_checks(&ck, 1, 4);
    ui_form_check_set(chk, 0, UI_CHECK_OK,   tr("Kastje antwoordt", "The box answers"));
    ui_form_check_set(chk, 1, UI_CHECK_WARN, tr("Nog niet gecontroleerd", "Not checked yet"));
    ui_form_check_set(chk, 2, UI_CHECK_BAD,  tr("Geen antwoord van het kastje", "No answer from the box"));
    ui_form_check_set(chk, 3, UI_CHECK_WAIT, tr("Controleren...", "Checking..."));
    ui_form_group_end(&ck);
    /* a list without colour bars with a word on the edit button and a grey second column; a question with a field */
    ui_form_t q1 = ui_form_group_begin(&p1, 1, tr("LIJST ZONDER KLEUR", "LIST WITHOUT COLOUR"));
    lv_obj_t * nl = ui_form_list(&q1, 1, 3, tr("Nog niets", "Nothing yet"), tr("Hernoem", "Rename"), NULL, NULL);
    ui_form_list_add(nl, UI_FORM_LIST_NOBAR, "Wasmachine\t192.168.1.50", NULL, 0);
    ui_form_list_add_slot(nl, tr("Een vrije plek", "A free place"), tr("Toevoegen", "Add"), NULL, NULL);
    ui_form_list_add_slot(nl, NULL, NULL, NULL, NULL);
    ui_form_group_end(&q1);
    /* a list with a switch per row, a dashed add row under it that stays in view, a slider with only its two ends named */
    ui_form_t q3 = ui_form_group_begin(&p1, 1, tr("LIJST MET SCHAKELAAR", "LIST WITH SWITCH"));
    lv_obj_t * sl3 = ui_form_list(&q3, 1, 2, tr("Nog niets", "Nothing yet"), NULL, NULL, NULL);
    ui_form_list_on_switch(sl3, NULL);
    ui_form_list_add_sw(sl3, "NOS Nieuws\tfeeds.nos.nl/nosnieuwsalgemeen", 1, 0);
    ui_form_list_add_sw(sl3, "Tweakers\tfeeds.feedburner.com/tweakers/nieuws", 0, 1);
    ui_form_slot_row(&q3, 1, tr("Een andere RSS-feed", "Another RSS feed"), tr("Feed toevoegen...", "Add feed..."), NULL, NULL);
    ui_form_slot_row_full(ui_form_slot_row(&q3, 1, tr("Lijst vol (12 van 12). Verwijder een feed.", "List full (12 of 12). Remove a feed."),
                                           tr("Feed toevoegen...", "Add feed..."), NULL, NULL));
    ui_form_group_end(&q3);
    static const char * const gal_none[3] = { "", "", "" };
    ui_form_t q4 = ui_form_group_begin(&p1, 1, tr("SLIDER MET TWEE EINDEN", "SLIDER WITH TWO ENDS"));
    lv_obj_t * sl4 = ui_form_stops(&q4, 1, "", gal_none, 3, 1, NULL, NULL);
    ui_form_stops_ends(sl4, tr("Langzaam", "Slow"), tr("Snel", "Fast"));
    ui_form_group_end(&q4);
    ui_form_t q2 = ui_form_group_begin(&p1, 1, tr("VRAAG MET EEN VELD", "QUESTION WITH A FIELD"));
    ui_form_note(&q2, tr("Hernoemen of een meterstand: het veld staat bovenaan, het toetsenbord past eronder.",
                         "Rename or a meter reading: the field is at the top, the keyboard fits below."));
    ui_form_btn_t qb[1] = { { tr("Vraag openen...", "Open question..."), 220, gal_prompt_open, NULL, UI_FORM_BTN_SEC } };
    ui_form_buttons_left(&q2, qb, 1, NULL);
    ui_form_group_end(&q2);
    /* the list of things the user manages, the colour choice, a block heading with a button, a field with a word on its button */
    static const uint32_t pal[16] = { 0x4a90d9, 0x2fb37a, 0xe0a030, 0xd9534f, 0x9b6ad6, 0x20b2c8, 0xe0709a, 0x8a9aa8,
                                      0x1e6bff, 0x00d24f, 0xffe100, 0xff1f1f, 0xb000ff, 0x00e1ff, 0xff7a00, 0xffffff };
    ui_form_t p2 = ui_form_begin(g_gal_tabs.page[2], 0, 0, 772);
    ui_form_cols(&p2, 2);
    ui_form_t la = ui_form_group_begin_btn(&p2, 1, tr("LIJST", "LIST"), tr("Een knop", "A button"), NULL, NULL, NULL);
    lv_obj_t * l = ui_form_list(&la, 1, 3, tr("Nog niets", "Nothing yet"), NULL, NULL, NULL);
    ui_form_list_add(l, pal[0], tr("Gezin", "Family"), "HA", 0);
    ui_form_list_add(l, pal[1], tr("Werk", "Work"), NULL, 1);
    ui_form_list_add(l, 0, tr("Zonder kleur", "No colour"), NULL, 2);
    ui_form_group_end(&la);
    ui_form_t lb = ui_form_group_begin(&p2, 1, tr("KLEUR", "COLOUR"));
    ui_form_colors(&lb, 1, pal, 16, 2, tr("Automatisch", "Automatic"), tr("Geen", "None"), NULL, NULL);
    ui_form_group_end(&lb);
    ui_form_cols(&p2, 1);
    ui_form_field_btn(&p2, 1, tr("Veld met een woord op de knop", "Field with a word on its button"), tr("Kiezen", "Pick"),
                      NULL, NULL, NULL);
    ui_form_btn_t mb[2] = { { tr("Terug", "Back"), 160, NULL, NULL, 0 }, { tr("Toevoegen", "Add"), 180, NULL, NULL, 0 } };
    lv_obj_t * ml = ui_form_buttons_msg(&p2, mb, 2, NULL);   /* the button row with a message between */
    lv_label_set_text(ml, tr("Dat is geen geldige link.", "That is not a valid link."));
    /* the card that opens a chooser, the list to pick from, the wheel */
    ui_form_t p3 = ui_form_begin(g_gal_tabs.page[3], 0, 0, 772);
    ui_form_cols(&p3, 2);
    ui_form_t ca = ui_form_group_begin(&p3, 1, tr("KAART", "CARD"));
    ui_form_card_pick(&ca, 1, tr("Afvalverwerker", "Waste collector"), "mijnafvalwijzer.nl", tr("Postcode en huisnummer", "Postcode and house number"),
                      NULL, tr("Wijzigen", "Change"), NULL, NULL);
    ui_form_card_pick(&ca, 1, tr("Met een label", "With a badge"), tr("Eigen kalender-link", "Own calendar link"),
                      tr("iCal / ICS-link", "iCal / ICS link"), "ICS", tr("Wijzigen", "Change"), NULL, NULL);
    ui_form_group_end(&ca);
    ui_form_t cb = ui_form_group_begin(&p3, 1, tr("MIN EN PLUS", "MINUS AND PLUS"));
    ui_form_stepper(&cb, 1, tr("Tot hoe laat", "Until what time"), 0, 23, 18, 1, "%02d:00", NULL, NULL);
    lv_obj_t * bs = ui_form_stepper_big(&cb, 1, tr("Groot, in tienden (correctie)", "Big, in tenths (correction)"), -60, 60, 10, 0, "+%d.%d\xc2\xb0", NULL, NULL);
    ui_form_stepper_cfg(bs, 1, 1);
    ui_form_btn_t tb[1] = { { tr("Uitleg-popup...", "Explaining popup..."), 220, gal_terms_open, NULL, UI_FORM_BTN_SEC } };
    ui_form_buttons_left(&cb, tb, 1, NULL);
    ui_form_group_end(&cb);
    ui_form_cols(&p3, 1);
    ui_form_t cl = ui_form_group_begin(&p3, 1, tr("KEUZELIJST", "PICK LIST"));
    lv_obj_t * pl = ui_form_picklist(&cl, 1, 150, tr("Niets gevonden", "Nothing found"), NULL, "A|B-C|D-G|H-L|M-P|R-S|T-Z");
    ui_form_picklist_add(pl, "overige gemeentes", tr("Werkt voor de meeste gemeentes", "Works for most municipalities"), tr("Postcode", "Postcode"), 1, 1, 0);
    ui_form_picklist_add(pl, "almere.nl", NULL, tr("Postcode", "Postcode"), 0, 0, 1);
    ui_form_picklist_add(pl, "prezero.nl", NULL, tr("Kalendernummer", "Calendar number"), 0, 0, 2);
    ui_form_group_end(&cl);
}

void ui_form_gallery_tab(int i) { ui_tabs_select(&g_gal_tabs, i); }
#endif
