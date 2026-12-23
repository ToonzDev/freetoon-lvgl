/* ui_state.c - the on / off marker, see ui_state.h. */
#include "ui_state.h"
#include "screens.h"
#include "display.h"
#include "settings.h"
#include "theme.h"
#include "i18n.h"
#include "ui_style.h"

/* A word, not a dot: "aan" (green) and "uit" (dim) read the same way, and a word needs no legend. */
static uint32_t marker_colour(int st) {
    return st == UI_STATE_WARN ? UI_AMBER : st == UI_STATE_BAD ? UI_BAD : st ? UI_OK : THEME_TEXT_DIM;
}

lv_obj_t * ui_state_marker(lv_obj_t * parent, int on, lv_align_t align, lv_coord_t x_off, lv_coord_t y_off)
{
    lv_obj_t * m = lv_label_create(parent);
    lv_obj_set_style_text_font(m, UI_FONT_CAPTION, 0);
    lv_obj_set_style_text_color(m, lv_color_hex(marker_colour(on)), 0);
    lv_label_set_text(m, on ? tr("aan", "on") : tr("uit", "off"));
    lv_obj_set_user_data(m, (void *)(intptr_t)(on ? 1 : 0));      /* for the retheme */
    lv_obj_align(m, align, x_off, y_off);
    return m;                                                    /* labels are not clickable: the tap goes to the parent */
}

lv_obj_t * ui_state_marker_text(lv_obj_t * parent, int state, const char * text, lv_align_t align, lv_coord_t x_off, lv_coord_t y_off)
{
    lv_obj_t * m = ui_state_marker(parent, state, align, x_off, y_off);
    lv_label_set_text(m, text);
    lv_obj_set_user_data(m, (void *)(intptr_t)state);
    lv_obj_align(m, align, x_off, y_off);
    return m;
}

void ui_state_marker_set(lv_obj_t * m, int state, const char * text)
{
    if (!m) return;
    lv_label_set_text(m, text);
    lv_obj_set_user_data(m, (void *)(intptr_t)state);
    lv_obj_set_style_text_color(m, lv_color_hex(marker_colour(state)), 0);
}

void ui_state_marker_retheme(lv_obj_t * m)
{
    if (!m) return;
    lv_obj_set_style_text_color(m, lv_color_hex(marker_colour((int)(intptr_t)lv_obj_get_user_data(m))), 0);
}
