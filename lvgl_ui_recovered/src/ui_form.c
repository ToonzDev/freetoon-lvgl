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
#include <string.h>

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

lv_obj_t * ui_form_field(ui_form_t * f, int span, const char * label, int max_w) {
    int x, w;
    slot(f, span, UI_FORM_LABEL_H + UI_FORM_FIELD_H, &x, &w);
    if (max_w > 0 && max_w < w) w = max_w;
    small_label(f->parent, label, x, f->y, w);
    lv_obj_t * ta = lv_textarea_create(f->parent);
    lv_obj_set_size(ta, SX(w), SY(UI_FORM_FIELD_H));
    lv_obj_align(ta, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y + UI_FORM_LABEL_H));
    lv_textarea_set_one_line(ta, true);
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
    lv_obj_set_width(l, SX(w - 100));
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
    small_label(f->parent, label, x, f->y, w);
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
    int h = g->y - g->gap + UI_FORM_PAD;     /* last row bottom + padding */
    lv_obj_set_height(g->card, SY(h));
    if (g->up && h > g->up->row_h) g->up->row_h = h;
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

void ui_form_buttons(ui_form_t * f, const ui_form_btn_t * b, int n, lv_obj_t ** out) {
    int x, w;
    slot(f, f->cols, UI_FORM_BTN_H, &x, &w);
    int left = x;
    for (int i = 0; i < n; i++) {
        int bw = b[i].w > 0 ? b[i].w : 200;
        int last = (i == n - 1);
        lv_obj_t * btn = lv_btn_create(f->parent);
        lv_obj_set_size(btn, SX(bw), SY(UI_FORM_BTN_H));
        lv_obj_align(btn, LV_ALIGN_TOP_LEFT, SX(last ? x + w - bw : left), SY(f->y));
        lv_obj_set_style_bg_color(btn, lv_color_hex(last ? UI_FORM_BTN_DO : UI_FORM_BTN_SEC), 0);   /* as the MQTT screen always looked */
        if (b[i].cb) lv_obj_add_event_cb(btn, b[i].cb, LV_EVENT_CLICKED, b[i].ud);
        lv_obj_t * l = lv_label_create(btn);
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
        lv_label_set_text(l, b[i].text);
        lv_obj_center(l);
        if (out) out[i] = btn;
        left += bw + f->gap;
    }
}

/* ---- tabs ---- */

#define TAB_BAR_H 40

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
    lv_obj_align(t->bar, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    lv_obj_set_style_bg_opa(t->bar, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(t->bar, 0, 0);
    lv_obj_set_style_pad_all(t->bar, 0, 0);
    lv_obj_clear_flag(t->bar, LV_OBJ_FLAG_SCROLLABLE);
    int gap = 8;
    int bw = (w - (n - 1) * gap) / (n ? n : 1);
    for (int i = 0; i < n; i++) {
        lv_obj_t * b = lv_btn_create(t->bar);
        lv_obj_set_size(b, SX(bw), SY(TAB_BAR_H));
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
}

/* ---- gallery (sim only) ---- */
#ifdef SIM
#include "i18n.h"
static ui_tabs_t g_gal_tabs;

void ui_form_gallery(lv_obj_t * body) {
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
        { tr("Testen", "Test"), 160, NULL, NULL },
        { tr("Ontdekken", "Discover"), 160, NULL, NULL },
        { tr("Toepassen", "Apply"), 200, NULL, NULL },
    };
    ui_form_buttons(&f, bt, 3, NULL);

    static const char * names[3];
    names[0] = tr("Eerste", "First"); names[1] = tr("Tweede", "Second"); names[2] = tr("Derde", "Third");
    int y = ui_form_end(&f);
    ui_tabs_create(&g_gal_tabs, body, 4, y, 772, 150, names, 3);
    ui_form_t p0 = ui_form_begin(g_gal_tabs.page[0], 0, 0, 772);
    ui_form_cols(&p0, 2);
    ui_form_field(&p0, 1, tr("Veld op tab 1", "Field on tab 1"), 0);
    ui_form_field(&p0, 1, tr("Nog een veld", "Another field"), 0);
    ui_form_t p1 = ui_form_begin(g_gal_tabs.page[1], 0, 0, 772);
    ui_form_note(&p1, tr("Tab twee: alleen tekst.", "Tab two: text only."));
}
#endif
