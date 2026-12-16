/* Waste collection icon: a filled bin with the waste type's symbol on it, two images from
 * wasteicon_data.h (made by gen_waste_icons.py), recoloured per type and per light/dark mode. */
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
    /* Sharp icons: every size in WI_SIZES is drawn on its own pixel grid, so take the largest one
     * that fits and show it 1:1, centred in the square. Zooming (the old 40 / 80 px artwork) made
     * the thin lines fuzzy. Only an icon smaller than the smallest size is scaled down. */
    int s = 0;
    for (int i = 1; i < WI_NSIZES; i++) if (WI_SIZES[i] <= sz) s = i;
    int native = WI_SIZES[s];
    int zoom = sz < native ? sz * 256 / native : 256;
    int shown = sz < native ? sz : native;
    int off = (sz - shown) / 2;                         /* centre a smaller native icon */
    const lv_img_dsc_t * src[2] = { WI_BIN[s][k], WI_SYM[s][k] };
    /* the pictures are cut to their shapes: where each one sits in the native square */
    const signed char * xy[2] = { WI_BIN_XY[s][k], WI_SYM_XY[s][k] };
    /* the filled bin is the same quiet grey for every type (dark grey on black, chosen 15 Dec 2026;
     * a light grey on a white screen, so it stays behind the picture); the type has its own colour */
    unsigned col[2] = { light ? 0xc4c9d0 : 0x5b636d, waste_kind_colour(k, light) };
    /* Called on every tile refresh: set only what changed (ui_lazy.h), or the idle home
     * redraws the icons each tick. lv_img_set_zoom and lv_obj_set_pos skip equal values. */
    if (lv_obj_get_width(icon) != sz) lv_obj_set_size(icon, sz, sz);
    for (int i = 0; i < 2; i++) {
        lv_obj_t * im = lv_obj_get_child(icon, i);
        if (lv_img_get_src(im) != src[i]) lv_img_set_src(im, src[i]);
        lv_img_set_zoom(im, (uint16_t)zoom);
        lv_obj_set_pos(im, off + xy[i][0] * shown / native, off + xy[i][1] * shown / native);
        ui_obj_set_style_img_recolor(im, lv_color_hex(col[i]), 0);
        ui_obj_set_style_img_recolor_opa(im, 255, 0);
        ui_obj_set_style_img_opa(im, (lv_opa_t)dim, 0);
    }
}
