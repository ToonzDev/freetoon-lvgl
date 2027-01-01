/*
 * clock_studio_ui.c - the Klok Studio settings (window "Klok Studio" in Settings > Apps).
 *
 * Only this file and clock_studio.c know Klok Studio. The rest of toonui calls cs_open_settings(), cs_create(),
 * cs_apply() and cs_installed() (clock_studio.h), so the code can move into a Marketplace app later.
 *
 * Layout (STYLEGUIDE section 9): in the header the tabs Thuistegel / Dimscherm (which clock is edited); at the left the
 * preview and GROOTTE EN VORM; at the right the blocks WIJZERPLAAT, KLEURTHEMA and OPTIES
 * (scrolls; OPTIES ends with the row "Titel [field] (switch)"); at the bottom Meer groottes tonen..., Eigen kleuren... and
 * Opslaan (no Terug: the X closes).
 * Changes show at once on the preview and on the real tile; nothing is stored until Opslaan. The X with
 * unsaved changes asks: "Oude klok behouden", "Verder bewerken" or "Nieuwe klok opslaan". "Eigen kleuren..." and
 * "Meer groottes tonen..." open their own windows on top of this one.
 */
#include "clock_studio.h"
#include "screens.h"
#include "settings.h"
#include "display.h"
#include "theme.h"
#include "i18n.h"
#include "layout.h"
#include "ui_form.h"
#include "ui_style.h"
#include "ui_page.h"
#include "settings_internal.h"
#include <stdio.h>
#include <string.h>

/* ---- state of the window that is open ---- */
static int         s_open = 0;                  /* the main window was opened and not closed by us yet */
static int         s_which = CS_HOME;           /* the clock that is edited */
static cs_cfg_t    s_orig[CS_NCFG];             /* what is stored: what "Oude klok behouden" goes back to */
static lv_obj_t *  s_body = NULL;               /* body of the main window */
static lv_obj_t *  s_right = NULL;              /* the scrolling column at the right */
static lv_obj_t *  s_prev = NULL;               /* the preview card */
static lv_obj_t *  s_left = NULL;               /* the block GROOTTE EN VORM under the preview */
static lv_obj_t *  s_tab[CS_NCFG];
static lv_obj_t *  s_save = NULL;
static lv_obj_t *  s_face_b[CS_FACE_COUNT];
static lv_obj_t *  s_theme_b[CS_THEME_COUNT];
static lv_obj_t *  s_ask = NULL;                /* the backdrop of the question of Terug */
static lv_timer_t * s_apply_tm = NULL;
static int         s_fw = 600;                  /* width of the form at the right, design px */
static int         s_cw = 600;                  /* width of the rows in the window Eigen kleuren */
static char        s_title_memo[24];            /* the title as it was when the title was switched off */

/* the second window: Eigen kleuren */
static lv_obj_t *  s_col_rows = NULL;
static lv_obj_t *  s_col_prev = NULL;
/* the third: the title */
static lv_obj_t *  s_tt_sw = NULL;
static lv_obj_t *  s_tt_ta = NULL;
static int         s_tt_busy = 0;               /* the text is set from code: do not read it back */

#define LEFT_W     430                          /* preview column, design px (about 340 px on a Toon 1) */
#define RIGHT_X    (4 + LEFT_W + 14)
#define COL_LEFT_W 220                          /* preview column of the window Eigen kleuren */
#define BAR_Y      (DESIGN_VER - UI_FORM_BTN_H - 10)
#define PREV_H     262                          /* the preview card; GROOTTE EN VORM sits under it */
#define LEFT_BLK_Y (70 + PREV_H + 12)

static const uint32_t SWATCHES[] = {
    0xffffff, 0x000000, 0x0f2238, 0x4aa3ff, 0xa77bff, 0xff4d4d,
    0xffc94d, 0x3ccf7a, 0xff7ad9, 0x8899aa,
};
#define N_SWATCH ((int)(sizeof SWATCHES / sizeof SWATCHES[0]))

static int cfg_same(const cs_cfg_t * a, const cs_cfg_t * b) {
    return a->face == b->face && a->theme == b->theme && a->seconds == b->seconds && a->date == b->date &&
           a->h12 == b->h12 && a->scale == b->scale && a->radius == b->radius &&
           !memcmp(a->col, b->col, sizeof a->col) && !strcmp(a->title, b->title);
}
static int dirty(void) {
    for (int i = 0; i < CS_NCFG; i++) if (!cfg_same(&g_cs_cfg[i], &s_orig[i])) return 1;
    return 0;
}
static void refresh_save(void) { if (s_save && lv_obj_is_valid(s_save)) ui_form_button_usable(s_save, dirty()); }

static void apply_now(void) { cs_apply(s_which); refresh_save(); }
/* a slider sends many events while it is dragged: rebuild the faces at most once in a while */
static void apply_tm_cb(lv_timer_t * t) { (void)t; s_apply_tm = NULL; apply_now(); }
static void apply_soon(void) { if (!s_apply_tm) { s_apply_tm = lv_timer_create(apply_tm_cb, 120, NULL); lv_timer_set_repeat_count(s_apply_tm, 1); } }

static const char * face_short(int f) {
    switch (f) {
        case CS_FACE_AUTO:     return tr("Auto", "Auto");
        case CS_FACE_ANALOG:   return tr("Klassiek", "Classic");
        case CS_FACE_MINIMAL:  return tr("Minimaal", "Minimal");
        case CS_FACE_SQUARE:   return tr("Vierkant", "Square");
        case CS_FACE_LED:      return tr("LED", "LED");
        case CS_FACE_STACKED:  return tr("Gestapeld", "Stacked");
        case CS_FACE_DIGITAL:  return tr("Digitaal", "Digital");
        case CS_FACE_CALENDAR: return tr("Agenda", "Calendar");
    }
    return "?";
}
static const char * which_name(int w) { return w == CS_DIM ? tr("Dimscherm", "Dim screen") : tr("Thuistegel", "Home tile"); }

/* ---- the preview card ---- */
static lv_obj_t * make_preview(lv_obj_t * parent, int x, int y, int w, int h, int which) {
    lv_obj_t * card = lv_obj_create(parent);
    lv_obj_remove_style_all(card);
    lv_obj_set_pos(card, SX(x), SY(y));
    lv_obj_set_size(card, SX(w), SY(h));
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * cap = lv_label_create(card);
    lv_label_set_text(cap, which == CS_DIM ? tr("Voorbeeld dimscherm", "Dim screen preview") : tr("Voorbeeld thuistegel", "Home tile preview"));
    lv_obj_set_style_text_color(cap, lv_color_hex(THEME_TEXT_MUTED), 0);
    lv_obj_set_style_text_font(cap, SF(12), 0);
    lv_obj_align(cap, LV_ALIGN_TOP_MID, 0, SY(8));
    int top = SY(30), pad = SX(12);
    int aw = SX(w) - 2 * pad, ah = SY(h) - top - pad;
    /* the real size of the tile / block, scaled down to fit with the same shape */
    int px = 0, py = 0, pw = aw, ph = ah;
    if (which == CS_HOME) {
        const layout_tile_t * L = layout_find(LT_CLOCKSTUDIO);
        if (L) { layout_cell_px(L->col, L->row, L->w, L->h, &px, &py, &pw, &ph); pw -= 8; ph -= 8; }
        else   { layout_cell_px(0, 0, 3, 3, &px, &py, &pw, &ph); pw -= 8; ph -= 8; }
    } else {
        const dim_block_t * b = &g_dim_blocks[DB_CLOCKSTUDIO];
        layout_cell_px(b->col, b->row, b->w, b->h, &px, &py, &pw, &ph);
    }
    if (pw < 1) pw = 1;
    if (ph < 1) ph = 1;
    if (pw > aw) { ph = ph * aw / pw; pw = aw; }
    if (ph > ah) { pw = pw * ah / ph; ph = ah; }
    lv_obj_t * plate = lv_obj_create(card);       /* the dim screen is black: show the face on black */
    lv_obj_remove_style_all(plate);
    lv_obj_set_pos(plate, pad, top);
    lv_obj_set_size(plate, aw, ah);
    lv_obj_set_style_bg_color(plate, lv_color_hex(which == CS_DIM ? 0x000000 : THEME_BG), 0);
    lv_obj_set_style_bg_opa(plate, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(plate, 10, 0);
    lv_obj_clear_flag(plate, LV_OBJ_FLAG_SCROLLABLE);
    cs_create(plate, which, which == CS_DIM ? CS_CTX_DIM : CS_CTX_TILE, (aw - pw) / 2, (ah - ph) / 2, pw, ph);
    return card;
}

static void rebuild_preview(void) {
    if (s_prev && lv_obj_is_valid(s_prev)) lv_obj_del(s_prev);
    s_prev = make_preview(s_body, 4, 70, LEFT_W, PREV_H, s_which);
}

/* ---- the form at the right ---- */
static void on_face(lv_event_t * e) {
    g_cs_cfg[s_which].face = (int)(intptr_t)lv_event_get_user_data(e);
    for (int i = 0; i < CS_FACE_COUNT; i++)
        if (s_face_b[i]) lv_obj_set_style_bg_color(s_face_b[i], lv_color_hex(i == g_cs_cfg[s_which].face ? THEME_BTN_ACCENT : THEME_BTN_BG), 0);
    apply_now();
}

/* A theme is a whole set of colours: it also takes back the colours chosen one by one below it. With those kept,
 * the buttons did nothing visible on the dim screen (no background there: the theme shows in the accent and the
 * second hand only). The background "Tegel" stays: it follows the other home tiles. */
static void paint_themes(void) {
    for (int t = 0; t < CS_THEME_COUNT; t++) {
        lv_obj_t * b = s_theme_b[t];
        if (!b) continue;
        lv_obj_set_style_border_width(b, g_cs_cfg[s_which].theme == t ? 4 : 1, 0);
    }
}
static void on_theme(lv_event_t * e) {
    cs_cfg_t * c = &g_cs_cfg[s_which];
    c->theme = (int)(intptr_t)lv_event_get_user_data(e);
    for (int i = 0; i < CS_COL_COUNT; i++)
        if (!(i == CS_COL_BG && c->col[i] == CS_COL_TILE)) c->col[i] = -1;
    paint_themes();
    apply_now();
}

static void on_switch(lv_event_t * e) {
    int * p = (int *)lv_event_get_user_data(e);
    *p = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    apply_now();
}
static void on_scale(lv_event_t * e) {
    lv_obj_t * s = lv_event_get_target(e);
    int v = lv_slider_get_value(s);
    g_cs_cfg[s_which].scale = v;
    char b[16]; snprintf(b, sizeof b, "%d %%", v);
    ui_form_slider_value(s, b);
    apply_soon();
}
static void on_radius(lv_event_t * e) {
    lv_obj_t * s = lv_event_get_target(e);
    int v = lv_slider_get_value(s);
    g_cs_cfg[s_which].radius = v;
    char b[16]; snprintf(b, sizeof b, "%d", v);
    ui_form_slider_value(s, b);
    apply_soon();
}

static void open_colors(lv_event_t * e);

static void frame_row(lv_obj_t * row) {
    lv_obj_set_style_bg_color(row, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(row, 10, 0);
    lv_obj_set_style_border_color(row, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_pad_hor(row, SX(10), 0);
}

/* ---- the title: a row "Titel  [field]  (switch)" in OPTIES ---- */
static void on_title_text(lv_event_t * e);
static void on_title_switch(lv_event_t * e);
static void build_title_row(ui_form_t * g) {
    cs_cfg_t * c = &g_cs_cfg[s_which];
    const int H = 56;
    int x, w;
    lv_obj_t * par = ui_form_custom(g, 1, H, &x, &w);
    lv_obj_t * row = lv_obj_create(par);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, SX(w), SY(H));
    lv_obj_align(row, LV_ALIGN_TOP_LEFT, SX(x), SY(g->y));
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    frame_row(row);
    lv_obj_t * l = lv_label_create(row);
    lv_label_set_text(l, tr("Titel", "Title"));
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    s_tt_sw = lv_switch_create(row);
    if (c->title[0]) lv_obj_add_state(s_tt_sw, LV_STATE_CHECKED);
    lv_obj_align(s_tt_sw, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(s_tt_sw, on_title_switch, LV_EVENT_VALUE_CHANGED, NULL);
    s_tt_ta = lv_textarea_create(row);
    lv_textarea_set_one_line(s_tt_ta, true);
    lv_textarea_set_max_length(s_tt_ta, sizeof c->title - 1);
    lv_obj_set_size(s_tt_ta, SX(w) - SX(20) - SX(70) - SX(80), SY(UI_FORM_FIELD_H));
    lv_obj_align(s_tt_ta, LV_ALIGN_LEFT_MID, SX(70), 0);
    s_tt_busy = 1;
    lv_textarea_set_text(s_tt_ta, c->title[0] ? c->title : s_title_memo);
    s_tt_busy = 0;
    lv_textarea_set_placeholder_text(s_tt_ta, tr("Woonkamer", "Living room"));
    lv_obj_add_event_cb(s_tt_ta, on_title_text, LV_EVENT_VALUE_CHANGED, NULL);
    ui_form_enable(s_tt_ta, c->title[0] != 0);
}

/* GROOTTE EN VORM: the two sliders, under the preview (they follow the tab) */
static void build_left(void) {
    cs_cfg_t * c = &g_cs_cfg[s_which];
    lv_obj_clean(s_left);
    ui_form_t f = ui_form_begin(s_left, 0, 0, LEFT_W);
    ui_form_t g = ui_form_group_begin(&f, 1, tr("GROOTTE EN VORM", "SIZE AND SHAPE"));
    char b[16]; snprintf(b, sizeof b, "%d %%", c->scale);
    lv_obj_t * s = ui_form_slider(&g, 1, tr("Schaal", "Scale"), 65, 100, c->scale, on_scale, NULL);
    ui_form_slider_value(s, b);
    snprintf(b, sizeof b, "%d", c->radius);
    s = ui_form_slider(&g, 1, tr("Afronding", "Corners"), 0, 40, c->radius, on_radius, NULL);
    ui_form_slider_value(s, b);
    ui_form_group_end(&g);
    ui_form_end(&f);
}

static void build_form(void) {
    cs_cfg_t * c = &g_cs_cfg[s_which];
    lv_obj_clean(s_right);
    memset(s_face_b, 0, sizeof s_face_b);
    memset(s_theme_b, 0, sizeof s_theme_b);
    ui_form_t f = ui_form_begin(s_right, 0, 0, s_fw);

    /* WIJZERPLAAT: the 8 faces, 4 by 2 */
    ui_form_t gw = ui_form_group_begin(&f, 1, tr("WIJZERPLAAT", "CLOCK FACE"));
    {
        int x, w;
        lv_obj_t * par = ui_form_custom(&gw, 1, 2 * UI_FORM_BTN_H + 8, &x, &w);
        int cw = (w - 3 * 8) / 4;
        for (int i = 0; i < CS_FACE_COUNT; i++) {
            lv_obj_t * b = ui_form_button(par, "", cw, i == c->face ? THEME_BTN_ACCENT : THEME_BTN_BG, on_face, (void *)(intptr_t)i);
            lv_obj_t * bl = lv_obj_get_child(b, 0);     /* a smaller font: the narrow buttons must show the whole name */
            lv_obj_set_style_text_font(bl, SF(14), 0);
            lv_obj_set_style_pad_hor(b, 0, 0);
            lv_label_set_text(bl, face_short(i));
            lv_obj_center(bl);
            lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(x + (i % 4) * (cw + 8)), SY(gw.y + (i / 4) * (UI_FORM_BTN_H + 8)));
            s_face_b[i] = b;
        }
    }
    ui_form_group_end(&gw);

    /* KLEURTHEMA: five buttons in the colours of the theme */
    ui_form_t gt = ui_form_group_begin(&f, 1, tr("KLEURTHEMA", "COLOUR THEME"));
    {
        int x, w;
        lv_obj_t * par = ui_form_custom(&gt, 1, UI_FORM_BTN_H, &x, &w);
        int cw = (w - 4 * 8) / 5;
        for (int t = 0; t < CS_THEME_COUNT; t++) {
            lv_obj_t * b = lv_btn_create(par);
            lv_obj_set_size(b, SX(cw), SY(UI_FORM_BTN_H));
            lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(x + t * (cw + 8)), SY(gt.y));
            lv_obj_set_style_radius(b, 10, 0);
            lv_obj_set_style_shadow_width(b, 0, 0);
            lv_obj_set_style_bg_color(b, lv_color_hex(cs_theme_color(t, CS_COL_BG)), 0);
            lv_obj_set_style_border_color(b, lv_color_hex(cs_theme_color(t, CS_COL_ACCENT)), 0);
            lv_obj_add_event_cb(b, on_theme, LV_EVENT_CLICKED, (void *)(intptr_t)t);
            lv_obj_t * l = lv_label_create(b);
            lv_label_set_text(l, cs_theme_name(t));
            lv_obj_set_style_text_font(l, SF(15), 0);
            lv_obj_set_style_text_color(l, lv_color_hex(cs_theme_color(t, CS_COL_ACCENT)), 0);
            lv_obj_center(l);
            s_theme_b[t] = b;
        }
        paint_themes();
    }
    ui_form_group_end(&gt);

    /* OPTIES: three switches side by side, each with its name on one framed tile; under them the title on its own row */
    ui_form_t go = ui_form_group_begin(&f, 1, tr("OPTIES", "OPTIONS"));
    ui_form_cols(&go, 3);
    lv_obj_t * sws[3];
    sws[0] = ui_form_toggle(&go, 1, tr("Seconden", "Seconds"), c->seconds, on_switch, &c->seconds, 0);
    sws[1] = ui_form_toggle(&go, 1, tr("Datum", "Date"), c->date, on_switch, &c->date, 0);
    sws[2] = ui_form_toggle(&go, 1, tr("12-uurs", "12-hour"), c->h12, on_switch, &c->h12, 0);
    /* narrow tiles: "Seconden" gets more room than the two others, a smaller switch and text, the name on one line */
    {
        lv_obj_t * r0 = lv_obj_get_parent(sws[0]), * r2 = lv_obj_get_parent(sws[2]);
        lv_obj_update_layout(r2);
        int x0 = lv_obj_get_x(r0), x1 = lv_obj_get_x(r2) + lv_obj_get_width(r2), gap = SX(8);
        int tot = x1 - x0 - 2 * gap;
        int ws[3] = { tot * 38 / 100, tot * 31 / 100, 0 };
        ws[2] = tot - ws[0] - ws[1];
        int x = x0;
        for (int i = 0; i < 3; i++) {
            lv_obj_t * row = lv_obj_get_parent(sws[i]);
            frame_row(row);
            lv_obj_set_style_pad_hor(row, SX(8), 0);
            lv_obj_set_x(row, x);
            lv_obj_set_width(row, ws[i]);
            lv_obj_set_size(sws[i], SX(52), SY(28));
            lv_obj_align(sws[i], LV_ALIGN_RIGHT_MID, 0, 0);
            lv_obj_t * l = lv_obj_get_child(row, 0);
            lv_obj_set_style_text_font(l, SF(15), 0);
            lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
            lv_obj_set_width(l, ws[i] - SX(16) - SX(52) - SX(4));
            lv_obj_set_height(l, lv_font_get_line_height(SF(15)));
            lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
            x += ws[i] + gap;
        }
    }
    ui_form_cols(&go, 1);
    build_title_row(&go);
    ui_form_group_end(&go);
    ui_form_end(&f);
}

/* ---- the tabs in the header ---- */
static void paint_tabs(void) {
    for (int i = 0; i < CS_NCFG; i++)
        if (s_tab[i]) lv_obj_set_style_bg_color(s_tab[i], lv_color_hex(i == s_which ? THEME_BTN_ACCENT : THEME_BTN_BG), 0);
}
static void on_tab(lv_event_t * e) {
    int w = (int)(intptr_t)lv_event_get_user_data(e);
    if (w == s_which) return;
    s_which = w;
    paint_tabs();
    rebuild_preview();
    build_left();
    build_form();
    modal_attach_kb(s_right);
}

/* ---- closing: Terug, Opslaan and the question ---- */
static void finish_close(void) { s_open = 0; s_body = s_right = s_prev = s_left = s_save = s_tt_sw = s_tt_ta = s_ask = NULL; modal_close(NULL); }

static void do_save(void) {
    cs_save();
    memcpy(s_orig, g_cs_cfg, sizeof s_orig);
    refresh_save();
}
static void revert(void) {
    memcpy(g_cs_cfg, s_orig, sizeof g_cs_cfg);
    for (int i = 0; i < CS_NCFG; i++) cs_apply(i);
}
static void ask_close(void) { if (s_ask && lv_obj_is_valid(s_ask)) ui_form_popup_close(s_ask); s_ask = NULL; }
static void on_ask_keep(lv_event_t * e)  { (void)e; ask_close(); revert(); finish_close(); }
static void on_ask_more(lv_event_t * e)  { (void)e; ask_close(); }
static void on_ask_save(lv_event_t * e)  { (void)e; ask_close(); do_save(); finish_close(); }

/* 1 = the question is up (the window stays); 0 = close now. A second X while the question is up is
 * "Oude klok behouden": the X always closes. */
static int ask_before_close(void) {
    if (s_ask && lv_obj_is_valid(s_ask)) { ask_close(); revert(); return 0; }
    if (!dirty()) return 0;
    lv_obj_t * panel;
    const int PW = 780, PH = 230;
    s_ask = ui_form_popup(cur_modal, tr("Klok opslaan?", "Save the clock?"), PW, PH, &panel);
    lv_obj_t * l = lv_label_create(panel);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(16), 0);
    lv_obj_set_width(l, SX(PW - 48));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_label_set_text(l, tr("Je hebt de klok veranderd.\nWil je de nieuwe klok gebruiken, of de oude houden?",
                            "You changed the clock.\nDo you want to use the new clock, or keep the old one?"));
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(24), SY(64));
    lv_obj_t * b1 = ui_form_button(panel, tr("Oude klok behouden", "Keep the old clock"), 230, UI_FORM_BTN_SEC, on_ask_keep, NULL);
    lv_obj_align(b1, LV_ALIGN_BOTTOM_LEFT, SX(24), -SY(24));
    lv_obj_t * b2 = ui_form_button(panel, tr("Verder bewerken", "Keep editing"), 210, UI_FORM_BTN_SEC, on_ask_more, NULL);
    lv_obj_align(b2, LV_ALIGN_BOTTOM_LEFT, SX(24 + 230 + 12), -SY(24));
    lv_obj_t * b3 = ui_form_button(panel, tr("Nieuwe klok opslaan", "Save the new clock"), 270, UI_FORM_BTN_DO, on_ask_save, NULL);
    lv_obj_align(b3, LV_ALIGN_BOTTOM_RIGHT, -SX(24), -SY(24));
    return 1;
}
static void on_save(lv_event_t * e) {
    (void)e;
    if (!dirty()) return;
    do_save();
    ui_page_toast(cur_modal, tr("Klok opgeslagen", "Clock saved"));
}

/* ---- "Meer groottes tonen...": a window with the clock at every size a tile can have ---- */
static void on_sizes_back(lv_event_t * e) { (void)e; modal_close(NULL); }
static void open_sizes(lv_event_t * e) {
    (void)e;
    static const int SZ[6][2] = { {3, 3}, {4, 3}, {6, 3}, {2, 2}, {3, 2}, {4, 2} };   /* columns, rows; two rows of three */
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Alle groottes", "All sizes"), 0);
    modal_set_subtitle(which_name(s_which));
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    const int scale = 80;                                  /* percent of the real size */
    int x = SX(4), y = SY(78), rowh = 0;
    for (int i = 0; i < 6; i++) {
        int px, py, pw, ph;
        layout_cell_px(0, 0, SZ[i][0], SZ[i][1], &px, &py, &pw, &ph);
        pw = (pw - 8) * scale / 100; ph = (ph - 8) * scale / 100;
        if (i == 3) { x = SX(4); y += rowh + SY(26); rowh = 0; }
        lv_obj_t * cap = lv_label_create(p);
        char b[16]; snprintf(b, sizeof b, "%dx%d", SZ[i][0], SZ[i][1]);
        lv_label_set_text(cap, b);
        lv_obj_set_style_text_color(cap, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(cap, SF(14), 0);
        lv_obj_set_pos(cap, x, y);
        lv_obj_t * plate = lv_obj_create(p);
        lv_obj_remove_style_all(plate);
        lv_obj_set_pos(plate, x, y + SY(24));
        lv_obj_set_size(plate, pw, ph);
        lv_obj_set_style_bg_color(plate, lv_color_hex(s_which == CS_DIM ? 0x000000 : THEME_BG), 0);
        lv_obj_set_style_bg_opa(plate, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(plate, 8, 0);
        lv_obj_clear_flag(plate, LV_OBJ_FLAG_SCROLLABLE);
        cs_create(plate, s_which, s_which == CS_DIM ? CS_CTX_DIM : CS_CTX_TILE, 0, 0, pw, ph);
        x += pw + SX(16);
        if (ph + SY(24) > rowh) rowh = ph + SY(24);
    }
    lv_obj_t * back = ui_form_button(p, tr("Terug", "Back"), 150, UI_FORM_BTN_SEC, on_sizes_back, NULL);
    lv_obj_set_pos(back, SX(4), SY(BAR_Y));
}

/* ======================================================================== */
/* Eigen kleuren                                                            */
/* ======================================================================== */
static void colors_build(void);
static void colors_build_cb(void * p) { (void)p; if (s_col_rows && lv_obj_is_valid(s_col_rows)) colors_build(); }   /* after the tap that got us here is over */
static void on_color(lv_event_t * e) {
    intptr_t ud = (intptr_t)lv_event_get_user_data(e);
    int slot = (int)(ud >> 8), idx = (int)(ud & 0xff);
    g_cs_cfg[s_which].col[slot] = (idx == 0xff) ? -1 : (idx == 0xfe) ? CS_COL_TILE : (int)SWATCHES[idx];
    cs_apply(s_which);
    refresh_save();
    lv_async_call(colors_build_cb, NULL);
}
static void on_colors_reset(lv_event_t * e) {
    (void)e;
    cs_cfg_t * c = &g_cs_cfg[s_which];
    for (int i = 0; i < CS_COL_COUNT; i++) if (!(i == CS_COL_BG && c->col[i] == CS_COL_TILE)) c->col[i] = -1;
    cs_apply(s_which);
    refresh_save();
    colors_build();
}
static void on_colors_back(lv_event_t * e) { (void)e; refresh_save(); modal_close(NULL); }

static void colors_build(void) {
    cs_cfg_t * c = &g_cs_cfg[s_which];
    lv_obj_clean(s_col_rows);
    static const int SLOTS[CS_COL_COUNT] = { CS_COL_BG, CS_COL_FG, CS_COL_ACCENT, CS_COL_HOUR, CS_COL_MIN, CS_COL_SEC };
    const char * names[CS_COL_COUNT] = { tr("Achtergrond", "Background"), tr("Cijfers", "Digits"), tr("Accent", "Accent"),
                                         tr("Uurwijzer", "Hour hand"), tr("Minutenwijzer", "Minute hand"), tr("Secondewijzer", "Second hand") };
    const int rw = s_cw;                        /* design px of the rows */
    const int lab_w = 170, btn_w = 84, gap = 6;
    int sw = (rw - lab_w - btn_w * 2 - gap * (N_SWATCH + 2)) / N_SWATCH;
    if (sw > 40) sw = 40;
    for (int i = 0; i < CS_COL_COUNT; i++) {
        int slot = SLOTS[i], y = i * 62;
        lv_obj_t * l = lv_label_create(s_col_rows);
        lv_label_set_text(l, names[i]);
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(l, SF(16), 0);
        lv_obj_align(l, LV_ALIGN_TOP_LEFT, 0, SY(y + 14));
        int x = lab_w;
        lv_obj_t * th = lv_btn_create(s_col_rows);
        lv_obj_set_size(th, SX(btn_w), SY(46));
        lv_obj_align(th, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
        lv_obj_set_style_radius(th, 10, 0);
        lv_obj_set_style_shadow_width(th, 0, 0);
        lv_obj_set_style_bg_color(th, lv_color_hex(c->col[slot] == -1 ? THEME_BTN_ACCENT : THEME_BTN_BG), 0);
        lv_obj_add_event_cb(th, on_color, LV_EVENT_CLICKED, (void *)(intptr_t)((slot << 8) | 0xff));
        lv_obj_t * tl = lv_label_create(th);
        lv_label_set_text(tl, tr("Thema", "Theme"));
        lv_obj_set_style_text_font(tl, SF(14), 0);
        lv_obj_center(tl);
        x += btn_w + gap;
        if (slot == CS_COL_BG && s_which == CS_HOME) {          /* "Tegel": as the other tiles */
            lv_obj_t * tb = lv_btn_create(s_col_rows);
            lv_obj_set_size(tb, SX(btn_w), SY(46));
            lv_obj_align(tb, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
            lv_obj_set_style_radius(tb, 10, 0);
            lv_obj_set_style_shadow_width(tb, 0, 0);
            lv_obj_set_style_bg_color(tb, lv_color_hex(settings.home_light_mode ? 0xffffff : 0x1a2a44), 0);
            lv_obj_set_style_border_color(tb, lv_color_hex(THEME_ACCENT_BLUE), 0);
            lv_obj_set_style_border_width(tb, c->col[slot] == CS_COL_TILE ? 3 : 1, 0);
            lv_obj_add_event_cb(tb, on_color, LV_EVENT_CLICKED, (void *)(intptr_t)((slot << 8) | 0xfe));
            lv_obj_t * tbl = lv_label_create(tb);
            lv_label_set_text(tbl, tr("Tegel", "Tile"));
            lv_obj_set_style_text_font(tbl, SF(14), 0);
            lv_obj_set_style_text_color(tbl, lv_color_hex(settings.home_light_mode ? 0x1c2430 : 0xe6eef7), 0);
            lv_obj_center(tbl);
        }
        x += btn_w + gap;
        for (int k = 0; k < N_SWATCH; k++) {
            lv_obj_t * b = lv_btn_create(s_col_rows);
            lv_obj_set_size(b, SX(sw), SX(sw));
            lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(x + k * (sw + gap)), SY(y) + (SY(46) - SX(sw)) / 2);
            lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(b, lv_color_hex(SWATCHES[k]), 0);
            lv_obj_set_style_shadow_width(b, 0, 0);
            int sel = (c->col[slot] == (int)SWATCHES[k]);
            lv_obj_set_style_border_color(b, lv_color_hex(SWATCHES[k] == 0xffffff ? THEME_ACCENT_BLUE : 0xffffff), 0);
            lv_obj_set_style_border_width(b, sel ? 3 : 1, 0);
            lv_obj_set_style_border_opa(b, sel ? LV_OPA_COVER : LV_OPA_40, 0);
            lv_obj_add_event_cb(b, on_color, LV_EVENT_CLICKED, (void *)(intptr_t)((slot << 8) | k));
        }
    }
}

static void open_colors(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Eigen kleuren", "Own colours"), 0);
    modal_set_subtitle(which_name(s_which));
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    const int W = modal_form_w();
    s_col_prev = make_preview(p, 4, 70, COL_LEFT_W, BAR_Y - 10 - UI_FORM_BTN_H - 8 - 70, s_which);
    lv_obj_t * rb = ui_form_button(p, tr("Alles op thema", "All on theme"), COL_LEFT_W, UI_FORM_BTN_SEC, on_colors_reset, NULL);
    lv_obj_set_pos(rb, SX(4), SY(BAR_Y - 10 - UI_FORM_BTN_H));
    s_col_rows = lv_obj_create(p);
    lv_obj_remove_style_all(s_col_rows);
    const int rx = 4 + COL_LEFT_W + 14;
    lv_obj_set_pos(s_col_rows, SX(rx), SY(76));
    lv_obj_set_size(s_col_rows, SX(W - rx + 4), SY(6 * 62));
    lv_obj_clear_flag(s_col_rows, LV_OBJ_FLAG_SCROLLABLE);
    s_cw = W - rx + 4;
    colors_build();
    lv_obj_t * back = ui_form_button(p, tr("Terug", "Back"), 150, UI_FORM_BTN_SEC, on_colors_back, NULL);
    lv_obj_set_pos(back, SX(4), SY(BAR_Y));
}

/* ---- the title row ---- */
static void on_title_text(lv_event_t * e) {
    lv_obj_t * ta = lv_event_get_target(e);
    cs_cfg_t * c = &g_cs_cfg[s_which];
    if (s_tt_busy || !s_tt_sw || !lv_obj_has_state(s_tt_sw, LV_STATE_CHECKED)) return;
    const char * src = lv_textarea_get_text(ta);
    size_t o = 0;
    for (const char * p = src; *p && o + 1 < sizeof c->title; p++)
        if ((unsigned char)*p >= 0x20) c->title[o++] = *p;     /* no newlines: one cfg line */
    c->title[o] = 0;
    snprintf(s_title_memo, sizeof s_title_memo, "%s", c->title);
    apply_soon();
}
/* Off: no title above the clock (the text is kept for when it is switched on again). On: the kept text, or an example. */
static void on_title_switch(lv_event_t * e) {
    cs_cfg_t * c = &g_cs_cfg[s_which];
    int on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    if (on) {
        if (!s_title_memo[0]) snprintf(s_title_memo, sizeof s_title_memo, "%s", tr("Woonkamer", "Living room"));
        snprintf(c->title, sizeof c->title, "%s", s_title_memo);
        if (s_tt_ta) { s_tt_busy = 1; lv_textarea_set_text(s_tt_ta, c->title); s_tt_busy = 0; }
    } else {
        if (c->title[0]) snprintf(s_title_memo, sizeof s_title_memo, "%s", c->title);
        c->title[0] = 0;
    }
    ui_form_enable(s_tt_ta, on);
    apply_now();
}
/* ======================================================================== */
/* The window                                                               */
/* ======================================================================== */
void cs_open_settings(int which) {
    cs_ensure_loaded();
    if (s_open) { s_open = 0; screen_settings_close_modals(); }
    s_open = 1;
    s_which = (which == CS_DIM) ? CS_DIM : CS_HOME;
    memcpy(s_orig, g_cs_cfg, sizeof s_orig);
    s_ask = NULL; s_apply_tm = NULL;

    g_modal_wide = 1;
    s_body = modal_open(tr("Klok Studio", "Clock Studio"), 0);
    modal_set_subtitle(tr("Wijzerplaat, kleuren en titel", "Clock face, colours and title"));
    modal_set_close_ask(ask_before_close);
    lv_obj_clear_flag(s_body, LV_OBJ_FLAG_SCROLLABLE);
    const int W = modal_form_w();

    /* the tabs: the button nearest the X first */
    s_tab[CS_DIM]  = modal_add_button_ex(which_name(CS_DIM),  on_tab, (void *)(intptr_t)CS_DIM,  UI_PAGE_BTN_NEUTRAL, 150);
    s_tab[CS_HOME] = modal_add_button_ex(which_name(CS_HOME), on_tab, (void *)(intptr_t)CS_HOME, UI_PAGE_BTN_NEUTRAL, 150);
    paint_tabs();

    rebuild_preview();
    s_left = lv_obj_create(s_body);
    lv_obj_remove_style_all(s_left);
    lv_obj_set_pos(s_left, SX(4), SY(LEFT_BLK_Y));
    lv_obj_set_size(s_left, SX(LEFT_W), SY(BAR_Y - 10 - LEFT_BLK_Y));
    lv_obj_clear_flag(s_left, LV_OBJ_FLAG_SCROLLABLE);
    build_left();

    s_fw = W - RIGHT_X + 4 - 10;
    s_right = lv_obj_create(s_body);
    lv_obj_remove_style_all(s_right);
    lv_obj_set_pos(s_right, SX(RIGHT_X), SY(70));
    lv_obj_set_size(s_right, SX(s_fw + 10), SY(BAR_Y - 6 - 70));
    lv_obj_add_flag(s_right, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_right, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_right, LV_SCROLLBAR_MODE_AUTO);
    build_form();

    /* no Terug: the X closes (and asks first when something changed) */
    lv_obj_t * more = ui_form_button(s_body, tr("Meer groottes tonen...", "Show more sizes..."), 320, UI_FORM_BTN_SEC, open_sizes, NULL);
    lv_obj_set_pos(more, SX(4), SY(BAR_Y));
    lv_obj_t * own = ui_form_button(s_body, tr("Eigen kleuren...", "Own colours..."), 256, UI_FORM_BTN_SEC, open_colors, NULL);
    lv_obj_set_pos(own, SX(4 + 320 + 14), SY(BAR_Y));
    s_save = ui_form_button(s_body, tr("Opslaan", "Save"), 200, UI_FORM_BTN_DO, on_save, NULL);
    lv_obj_set_pos(s_save, SX(4 + W - 200), SY(BAR_Y));
    refresh_save();
}

/* The window is closed from outside (dim, back to home): keep what was changed, as before. */
void cs_close_settings(void) {
    if (!s_open) return;
    s_open = 0;
    if (dirty()) cs_save();
}

#ifdef SIM
void cs_sim_open(const char * what) {
    char w[24];
    snprintf(w, sizeof w, "%s", what);
    size_t n = strlen(w);
    int dim = n >= 3 && !strcmp(w + n - 3, "dim");
    if (dim) w[n - 3] = 0;
    cs_open_settings(dim ? CS_DIM : CS_HOME);
    cs_cfg_t * c = &g_cs_cfg[s_which];
    if (!strcmp(w, "kleuren"))        open_colors(NULL);
    else if (!strcmp(w, "titel"))     {                   /* title on, the keyboard up for the field */
        snprintf(c->title, sizeof c->title, "Woonkamer");
        cs_apply(s_which); rebuild_preview(); build_form(); modal_attach_kb(s_right);
        if (s_tt_ta) lv_event_send(s_tt_ta, LV_EVENT_FOCUSED, NULL);
    }
    else if (!strcmp(w, "groottes"))  open_sizes(NULL);
    else if (!strcmp(w, "vraag"))     { c->face = (c->face + 1) % CS_FACE_COUNT; cs_apply(s_which); refresh_save(); ask_before_close(); }
}
#endif
