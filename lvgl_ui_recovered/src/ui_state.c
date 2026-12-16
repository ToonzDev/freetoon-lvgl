/* ui_state.c - the on / off marker, see ui_state.h. */
#include "ui_state.h"
#include "screens.h"
#include "display.h"
#include "settings.h"
#include "theme.h"
#include "i18n.h"
#include "ui_style.h"

lv_obj_t * ui_state_marker(lv_obj_t * parent, int on, lv_align_t align, lv_coord_t x_off, lv_coord_t y_off)
{
    lv_obj_t * m;
    if (on) {
        m = lv_obj_create(parent);
        lv_obj_remove_style_all(m);
        lv_obj_set_size(m, SX(12), SX(12));
        lv_obj_set_style_radius(m, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(m, lv_color_hex(UI_OK), 0);
        lv_obj_clear_flag(m, LV_OBJ_FLAG_CLICKABLE);             /* the tap goes to the parent */
    } else {
        m = lv_label_create(parent);
        lv_obj_set_style_text_font(m, UI_FONT_CAPTION, 0);
        lv_obj_set_style_text_color(m, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_label_set_text(m, tr("uit", "off"));
    }
    lv_obj_align(m, align, x_off, y_off);
    return m;
}

void ui_state_marker_retheme(lv_obj_t * m)
{
    if (!m) return;
    if (lv_obj_check_type(m, &lv_label_class)) lv_obj_set_style_text_color(m, lv_color_hex(THEME_TEXT_DIM), 0);
    else lv_obj_set_style_bg_color(m, lv_color_hex(UI_OK), 0);
}
