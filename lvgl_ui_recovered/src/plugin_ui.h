/*
 * plugin_ui.h - the page header of ui_page.c for marketplace plugins.
 *
 * Header-only on purpose: a plugin compiles this into itself and needs nothing
 * from toonui beyond LVGL and ui_pop(), so it keeps loading on FreeToon
 * versions that have no ui_page. The numbers are ui_page.c's (keep them in
 * step, docs/ui-polish/STYLEGUIDE.md section 2):
 *
 *   +----------------------------------------------------------+
 *   | Title                   [text] [icon] [icon]       [ X ]  |
 *   +----------------------------------------------------------+
 *
 *   - X: always top right, 12 px from the edge and the top (scaled), 70x50 on
 *     Toon 2, 60x46 on Toon 1, radius 12, the symbol at 22 px, a larger touch area;
 *   - header buttons left of it, 8 px apart, the same height: an icon button as
 *     wide as the X, a text button at least 120 px;
 *   - the title 24 px from the left, centred on the button row.
 *
 *   plugin_hdr_t h;
 *   plugin_close_button(scr, on_close, &h);           // the X; h tracks the row
 *   plugin_header_add(scr, &h, LV_SYMBOL_SETTINGS, on_cfg, NULL);
 *   lv_obj_set_pos(title, PLUGIN_TITLE_X, plugin_title_y(title_font));
 *   content starts at plugin_content_y().
 */
#ifndef FREETOON_PLUGIN_UI_H
#define FREETOON_PLUGIN_UI_H

#include "lvgl/lvgl.h"
#include "display.h"
#include "theme.h"
#include <string.h>

#define PLUGIN_EDGE_GAP   12    /* X to the screen edge and to the top (design px) */
#define PLUGIN_BTN_GAP    8     /* between header buttons (design px) */
#define PLUGIN_TITLE_X    24    /* the title's left edge (px) */
#define PLUGIN_BTN_MIN_W  120   /* a text button in the header is at least this wide (design px) */

typedef struct {
    lv_coord_t left_x;          /* left edge of the leftmost header button */
} plugin_hdr_t;

static inline lv_coord_t plugin_btn_h(void) { return (LV_VER_RES < 600) ? 46 : 50; }
static inline lv_coord_t plugin_x_w(void)   { return (LV_VER_RES < 600) ? 60 : 70; }
static inline lv_coord_t plugin_row_top(void) { return SY(PLUGIN_EDGE_GAP); }

/* first y below the header row (8 px of air under the buttons) */
static inline lv_coord_t plugin_content_y(void) { return plugin_row_top() + plugin_btn_h() + SY(8); }

/* y of a one-line title in font f, centred on the button row */
static inline lv_coord_t plugin_title_y(const lv_font_t * f) {
    return plugin_row_top() + (plugin_btn_h() - lv_font_get_line_height(f)) / 2;
}

static inline void plugin__btn_style(lv_obj_t * b) {
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
}

/* The X at the top right; cb closes the page (ui_pop(), after the plugin's own
 * clean-up if it has any). Starts the header row in h. */
static inline lv_obj_t * plugin_close_button(lv_obj_t * parent, lv_event_cb_t cb, plugin_hdr_t * h) {
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_size(b, plugin_x_w(), plugin_btn_h());
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -SX(PLUGIN_EDGE_GAP), plugin_row_top());
    plugin__btn_style(b);
    lv_obj_set_ext_click_area(b, 25);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(22), 0);
    lv_obj_center(l);
    if (h) h->left_x = LV_HOR_RES - SX(PLUGIN_EDGE_GAP) - plugin_x_w();
    return b;
}

/* 1 when the text is a single LVGL symbol (an icon button) */
static inline int plugin__is_symbol(const char * t) {
    return t && (unsigned char)t[0] == 0xEF && t[1] && t[2] && !t[3];
}

/* A header button left of the X and of the buttons added before it. An icon
 * (one LV_SYMBOL_...) gets the X's width, a text at least PLUGIN_BTN_MIN_W.
 * Returns the button; its label is child 0. */
static inline lv_obj_t * plugin_header_add(lv_obj_t * parent, plugin_hdr_t * h, const char * text,
                                           lv_event_cb_t cb, void * ud) {
    lv_obj_t * b = lv_btn_create(parent);
    plugin__btn_style(b);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_coord_t w;
    if (plugin__is_symbol(text)) {
        lv_obj_set_style_text_font(l, SF(22), 0);
        w = plugin_x_w();
    } else {
        lv_obj_set_style_text_font(l, SF(18), 0);
        w = lv_txt_get_width(text, (uint32_t)strlen(text), SF(18), 0, LV_TEXT_FLAG_NONE) + 2 * SX(16);
        if (w < SX(PLUGIN_BTN_MIN_W)) w = SX(PLUGIN_BTN_MIN_W);
    }
    lv_obj_set_size(b, w, plugin_btn_h());
    lv_obj_center(l);
    h->left_x -= SX(PLUGIN_BTN_GAP) + w;
    lv_obj_set_pos(b, h->left_x, plugin_row_top());
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

#endif
