/* ui_page_examples.c: the window "Voorbeeldpagina's". See ui_page_examples.h. */
#include "ui_page_examples.h"
#include "page_examples.h"
#include "tile_preview.h"
#include "ui_page.h"
#include "ui_form.h"
#include "ui_style.h"
#include "display.h"
#include "theme.h"
#include "i18n.h"
#include <string.h>

#define CARDS 6
static ui_page_t pg;
static lv_obj_t * card[CARDS];
static int        topic_of[CARDS], n_cards;
static void    (* on_pick)(int topic);

static void on_deleted(lv_event_t * e) {
    (void)e;
    tile_thumb_cancel_all();
    tile_thumb_cache_clear();
    memset(&pg, 0, sizeof pg);
    memset(card, 0, sizeof card);
    n_cards = 0;
}
void ui_page_examples_close(void) { if (pg.root) lv_obj_del(pg.root); }
static void on_back(lv_event_t * e) { (void)e; ui_page_examples_close(); }
static void on_card(lv_event_t * e) {
    int t = (int)(intptr_t)lv_event_get_user_data(e);
    void (*cb)(int) = on_pick;
    ui_page_examples_close();
    if (cb) cb(t);
}

lv_obj_t * ui_page_examples_open(int page, int need_thermostat, void (*pick)(int topic)) {
    if (pg.root) return NULL;
    on_pick = pick;
    pg = ui_page_create(tr("Voorbeeldpagina's", "Example pages"), UI_PAGE_OVERLAY);
    lv_obj_add_event_cb(pg.root, on_deleted, LV_EVENT_DELETE, NULL);

    /* three beside each other, two rows; the picture has the shape of the screen */
    const int gap = SX(14), pad = 6, x0 = SX(16), y0 = SY(76);
    const int cw = (DISP_HOR - 2 * x0 - 2 * gap) / 3, lh = lv_font_get_line_height(UI_FONT_LABEL);
    const int ch = (DISP_VER - y0 - SY(76) - SY(10)) / 2;
    int zoom = (cw - 2 * pad) * 256 / DISP_HOR, zv = (ch - lh - 3 * pad) * 256 / DISP_VER;
    if (zv < zoom) zoom = zv;
    const int mw = DISP_HOR * zoom / 256, mh = DISP_VER * zoom / 256;
    for (int t = 0; t < pe_count() && n_cards < CARDS; t++) {
        layout_tile_t tl[12];
        int n = pe_make(t, page, need_thermostat, tl, 12);
        if (!n) continue;
        lv_obj_t * b = card[n_cards] = lv_btn_create(pg.root);
        lv_obj_set_size(b, cw, ch);
        lv_obj_set_pos(b, x0 + (n_cards % 3) * (cw + gap), y0 + (n_cards / 3) * (ch + SY(10)));
        lv_obj_set_style_pad_all(b, 0, 0);
        lv_obj_set_style_radius(b, 12, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(THEME_CARD_BG), 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_ACCENT), LV_STATE_PRESSED);
        lv_obj_set_style_border_color(b, lv_color_hex(THEME_BORDER), 0);
        lv_obj_set_style_border_width(b, 1, 0);
        lv_obj_add_event_cb(b, on_card, LV_EVENT_CLICKED, (void *)(intptr_t)t);
        topic_of[n_cards++] = t;
        lv_obj_t * l = lv_label_create(b);
        lv_obj_set_style_text_font(l, UI_FONT_LABEL, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
        lv_label_set_text(l, pe_name(t));
        lv_obj_align(l, LV_ALIGN_TOP_MID, 0, pad);
        lv_obj_t * m = lv_obj_create(b);
        lv_obj_remove_style_all(m);
        lv_obj_set_size(m, mw, mh);
        lv_obj_align(m, LV_ALIGN_BOTTOM_MID, 0, -pad);
        lv_obj_set_style_bg_color(m, lv_color_hex(THEME_BG), 0);
        lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(m, 4, 0);
        lv_obj_clear_flag(m, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        for (int i = 0; i < n; i++) {
            int x, y, w, h;
            layout_cell_px(tl[i].col, tl[i].row, tl[i].w, tl[i].h, &x, &y, &w, &h);
            lv_obj_set_pos(tile_thumb_create(m, tl[i].type, tl[i].w, tl[i].h, zoom, NULL), x * zoom / 256, y * zoom / 256);
        }
    }
    lv_obj_t * bk = ui_form_button(pg.root, tr("Terug", "Back"), 160, 0, on_back, NULL);
    lv_obj_align(bk, LV_ALIGN_BOTTOM_LEFT, SX(16), -SY(12));
    lv_obj_t * n = lv_label_create(pg.root);
    lv_obj_set_style_text_font(n, UI_FONT_BODY, 0);
    lv_obj_set_style_text_color(n, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_label_set_text(n, tr("Tik op een voorbeeld. Daarna pas je het zelf aan; Opslaan zet het op het scherm.",
                            "Tap an example. Change it as you like after that; Save puts it on the screen."));
    lv_obj_align(n, LV_ALIGN_BOTTOM_LEFT, SX(196), -SY(12) - (SY(UI_FORM_BTN_H) - lv_font_get_line_height(UI_FONT_BODY)) / 2);
    ui_page_raise_header(pg.root);
    return pg.root;
}
#ifdef SIM
int ui_page_examples_sim_count(void) { return pg.root ? n_cards : -1; }
lv_obj_t * ui_page_examples_sim_card(int i, int * topic) {
    if (i < 0 || i >= n_cards) return NULL;
    if (topic) *topic = topic_of[i];
    return card[i];
}
#endif
