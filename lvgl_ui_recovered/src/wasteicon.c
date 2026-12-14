#include "wasteicon.h"
#include "wasteicon_data.h"
#include "settings.h"
#include "ui_lazy.h"

lv_obj_t * wasteicon_create(lv_obj_t * parent, int sz) {
    lv_obj_t * o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, sz, sz);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < 2; i++) {                       /* 0 = bin, 1 = symbol */
        lv_obj_t * im = lv_img_create(o);
        lv_obj_clear_flag(im, LV_OBJ_FLAG_CLICKABLE);
        lv_img_set_pivot(im, 0, 0);
        lv_obj_set_pos(im, 0, 0);
    }
    return o;
}

void wasteicon_set(lv_obj_t * icon, const char * label, int sz, unsigned dim) {
    wasteicon_set_on(icon, label, sz, dim, settings.home_light_mode);
}

void wasteicon_set_on(lv_obj_t * icon, const char * label, int sz, unsigned dim, int light) {
    if (!icon || lv_obj_get_child_cnt(icon) < 2 || sz <= 0) return;
    waste_kind_t k = waste_kind_for_label(label);
    int big = sz > 56;                                  /* the 80 px artwork above 56 px */
    int native = big ? 80 : 40;
    const lv_img_dsc_t * src[2] = { (big ? WI_BIN_L : WI_BIN_S)[k], (big ? WI_SYM_L : WI_SYM_S)[k] };
    /* the pictures are cut to their shapes: where each one sits in the square */
    const signed char * xy[2] = { (big ? WI_BIN_L_XY : WI_BIN_S_XY)[k], (big ? WI_SYM_L_XY : WI_SYM_S_XY)[k] };
    unsigned col[2] = { light ? 0x6b727c : 0x8a929c, waste_kind_colour(k, light) };
    /* Called on every tile refresh: set only what changed (ui_lazy.h), or the idle home
     * redraws the icons each tick. lv_img_set_zoom and lv_obj_set_pos skip equal values. */
    if (lv_obj_get_width(icon) != sz) lv_obj_set_size(icon, sz, sz);
    for (int i = 0; i < 2; i++) {
        lv_obj_t * im = lv_obj_get_child(icon, i);
        if (lv_img_get_src(im) != src[i]) lv_img_set_src(im, src[i]);
        lv_img_set_zoom(im, (uint16_t)(sz * 256 / native));
        lv_obj_set_pos(im, xy[i][0] * sz / native, xy[i][1] * sz / native);
        ui_obj_set_style_img_recolor(im, lv_color_hex(col[i]), 0);
        ui_obj_set_style_img_recolor_opa(im, 255, 0);
        ui_obj_set_style_img_opa(im, (lv_opa_t)dim, 0);
    }
}
