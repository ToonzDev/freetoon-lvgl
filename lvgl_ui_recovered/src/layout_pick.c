/* layout_pick.c: another saved layout on the screen, without a restart. See layout_pick.h. */
#include "layout_pick.h"
#include "layout_content.h"
#include "screens.h"
#include "settings.h"
#include "theme.h"
#include "i18n.h"
#include "ui_style.h"
#include "ui_form.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

void ui_refresh_home(void);              /* ui_stack.c */

/* lv_tick stands still while the main loop is busy, and a switch is one turn of it. */
static unsigned now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned)t.tv_sec * 1000u + (unsigned)(t.tv_nsec / 1000000);
}

int layout_use(const char * name) {
    unsigned t0 = now_ms();
    if (!lc_switch(name)) return 0;
    unsigned t1 = now_ms();
    ui_refresh_home();
    fprintf(stderr, "[layout] '%s' on the screen (files %u ms, tiles %u ms)\n", name[0] ? name : "(standaard)",
            t1 - t0, now_ms() - t1);
    return 1;
}

/* ---- the window "Indeling kiezen" --------------------------------------- */
#define N_MAX (LAYOUT_MAX_PRESETS + 1)
static lv_obj_t * win, * card, * item[N_MAX], * b_edit, * b_close;
static char       names[LAYOUT_MAX_PRESETS][LAYOUT_NAME_MAX];
static char       picked[LAYOUT_NAME_MAX];
static lv_timer_t * go;                  /* a layout was tapped: the switch follows */

static void on_deleted(lv_event_t * e) { /* also when the home screen goes */
    if (lv_event_get_target(e) != win) return;
    win = card = b_edit = b_close = NULL;
    memset(item, 0, sizeof item);
    if (go) { lv_timer_del(go); go = NULL; }
}
void layout_pick_close(void) { if (win) lv_obj_del(win); }

static void on_close(lv_event_t * e) { (void)e; if (!go) lv_obj_del(win); }
static void on_beside(lv_event_t * e) { if (lv_event_get_target(e) == win) on_close(e); }
static void on_edit(lv_event_t * e) {
    (void)e;
    if (go) return;
    lv_obj_del(win);
    screen_layout_editor_show();
}
static void paint(lv_obj_t * b, int on) {
    lv_obj_set_style_bg_color(b, lv_color_hex(on ? THEME_ACCENT_BLUE : THEME_BTN_BG), 0);
    lv_obj_set_style_text_color(b, lv_color_hex(on ? THEME_BG : THEME_TEXT_HI), 0);
}
static void go_tick(lv_timer_t * t) {
    (void)t;
    go = NULL;                           /* it runs once and then deletes itself */
    char nm[LAYOUT_NAME_MAX];
    snprintf(nm, sizeof nm, "%s", picked);
    if (!layout_use(nm)) layout_pick_close();
}
static void on_item(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (go) return;
    snprintf(picked, sizeof picked, "%s", i ? names[i - 1] : "");
    for (int k = 0; k < N_MAX; k++) if (item[k]) paint(item[k], k == i);   /* the answer to the tap; the switch takes a moment */
    go = lv_timer_create(go_tick, 60, NULL);
    lv_timer_set_repeat_count(go, 1);
}

static lv_obj_t * label(lv_obj_t * p, const char * txt, const lv_font_t * f, uint32_t col) {
    lv_obj_t * l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_text(l, txt);
    return l;
}

void layout_pick_open(lv_obj_t * home) {
    if (win || !home) return;
    int n = 1 + layout_list_presets(names, LAYOUT_MAX_PRESETS);

    win = lv_obj_create(home);
    lv_obj_remove_style_all(win);
    lv_obj_set_size(win, DISP_HOR, DISP_VER);
    lv_obj_set_style_bg_color(win, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(win, LV_OPA_60, 0);
    lv_obj_add_flag(win, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(win, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_GESTURE_BUBBLE);   /* no swipe to another page under it */
    lv_obj_add_event_cb(win, on_deleted, LV_EVENT_DELETE, NULL);
    lv_obj_add_event_cb(win, on_beside, LV_EVENT_CLICKED, NULL);

    int cols = n > 6 ? 3 : 2, rows = (n + cols - 1) / cols, w = cols == 3 ? SX(860) : SX(700);
    int inner = w - 2 * SP_XL, bh = LV_MAX(SY(60), 48), bw = (inner - (cols - 1) * SP_M) / cols;
    card = lv_obj_create(win);
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_outline_color(card, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_outline_width(card, 2, 0);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * t = label(card, n > 1 ? tr("Indeling kiezen", "Choose a layout") : tr("Nog geen andere indeling", "No other layout yet"), UI_FONT_TITLE, THEME_TEXT_HI);
    lv_obj_set_pos(t, SP_XL, SP_L);
    int y = SP_L + lv_font_get_line_height(UI_FONT_TITLE) + SP_L;
    if (n > 1) {
        for (int i = 0; i < n; i++) {
            const char * nm = i ? names[i - 1] : "";
            int on = !strcmp(nm, settings.active_layout);
            lv_obj_t * b = item[i] = lv_btn_create(card);
            lv_obj_set_size(b, bw, bh);
            lv_obj_set_pos(b, SP_XL + (i % cols) * (bw + SP_M), y + (i / cols) * (bh + SP_M));
            lv_obj_set_style_radius(b, 12, 0);
            lv_obj_set_style_shadow_width(b, 0, 0);
            lv_obj_add_event_cb(b, on_item, LV_EVENT_CLICKED, (void *)(intptr_t)i);
            lv_obj_t * l = lv_label_create(b);
            lv_obj_set_style_text_font(l, UI_FONT_LABEL, 0);
            lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
            lv_obj_set_width(l, bw - 2 * SP_M);
            lv_obj_set_height(l, lv_font_get_line_height(UI_FONT_LABEL));
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
            if (on) lv_label_set_text_fmt(l, LV_SYMBOL_OK " %s", i ? nm : tr("Standaard", "Default"));
            else    lv_label_set_text(l, i ? nm : tr("Standaard", "Default"));
            lv_obj_center(l);
            paint(b, on);
        }
        y += rows * (bh + SP_M) - SP_M;
    } else {
        lv_obj_t * l = label(card, tr("Zo maak je er een: open de Tegelindeling, tik op Opgeslagen indelingen en dan op Opslaan als nieuwe. Daarna wissel je hier met één tik.",
                                      "To make one: open the tile layout, tap Saved layouts and then Save as new. After that one tap here switches."), UI_FONT_LABEL, THEME_TEXT_DIM);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(l, inner);
        lv_obj_set_pos(l, SP_XL, y);
        lv_obj_update_layout(l);
        y += lv_obj_get_height(l);
    }
    y += SP_XL;
    b_edit = ui_form_button(card, tr("Tegelindeling...", "Tile layout..."), 240, UI_FORM_BTN_SEC, on_edit, NULL);
    b_close = ui_form_button(card, tr("Sluiten", "Close"), 200, UI_FORM_BTN_SEC, on_close, NULL);
    lv_obj_set_size(card, w, y + lv_obj_get_style_height(b_close, 0) + SP_L);
    lv_obj_align(b_edit, LV_ALIGN_BOTTOM_LEFT, SP_XL, -SP_L);
    lv_obj_align(b_close, LV_ALIGN_BOTTOM_RIGHT, -SP_XL, -SP_L);
    lv_obj_center(card);
}

#ifdef SIM
lv_obj_t * layout_pick_sim_obj(int which) {
    return which == -1 ? card : which == -2 ? b_edit : which == -3 ? b_close : which >= 0 && which < N_MAX ? item[which] : NULL;
}
#endif
