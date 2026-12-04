#include "wxicon.h"
#include "icons.h"
#include <stdlib.h>
#include <string.h>

#include "wxl_data.h"

typedef struct { int used; int layer; uint32_t dark, light; } part_t;
typedef struct { part_t p[3]; } kind_t;             /* p[0] = back, p[1] = main, p[2] = front */

static part_t P(int layer, uint32_t dark, uint32_t light) {
    part_t p = { 1, layer, dark, light };
    return p;
}

static void on_deleted(lv_event_t * e) { free(lv_event_get_user_data(e)); }

wxicon_t * wxicon_create(lv_obj_t * parent) {
    wxicon_t * w = calloc(1, sizeof *w);
    if (!w) return NULL;
    for (int i = 0; i < 3; i++) {
        w->l[i] = lv_img_create(parent);
        lv_obj_set_style_img_recolor_opa(w->l[i], 255, 0);
        lv_obj_clear_flag(w->l[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(w->l[i], LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_add_event_cb(w->l[0], on_deleted, LV_EVENT_DELETE, w);
    return w;
}

void wxicon_hide(wxicon_t * w) {
    if (!w) return;
    for (int i = 0; i < 3; i++) lv_obj_add_flag(w->l[i], LV_OBJ_FLAG_HIDDEN);
}

static uint32_t mix(uint32_t c, int pct) {           /* c moved pct % towards white */
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    r += (255 - r) * pct / 100; g += (255 - g) * pct / 100; b += (255 - b) * pct / 100;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static kind_t pick(const char * l, int moon_layer) {
    kind_t k;
    memset(&k, 0, sizeof k);
    int night = l[0] && l[1] == l[0];
    switch (l[0]) {
        case 'a':
            k.p[1] = night ? P(moon_layer, 0xf3e6b0, 0xc9a227) : P(WL_SUN, 0xffd24a, 0xf59e0b);
            break;
        case 'b': case 'j': case 'o': case 'r':             /* partly cloudy: the sun / moon peeks out from behind the cloud */
            k.p[0] = night ? P(WL_MOON_PC, 0xf3e6b0, 0xc9a227) : P(WL_SUN_PC, 0xffd24a, 0xf59e0b);
            k.p[1] = P(WL_CLOUD_PC, 0xf4f7fb, 0x8d9bb3);
            break;
        case 'd': case 'n':
            k.p[1] = P(WL_FOG, 0x9aa6b3, 0x8a96a6);
            break;
        case 'f': case 'k': case 'm':
            k.p[1] = P(WL_CLOUD_R, 0xc9d4e3, 0x7b8ba3);
            k.p[2] = P(WL_DROPS_L, 0x6aa8ff, 0x3b82f6);
            break;
        case 'h': case 'l': case 'q':
            k.p[1] = P(WL_CLOUD_R, 0x93a5bd, 0x64748b);
            k.p[2] = P(WL_DROPS_H, 0x3a78d6, 0x2563eb);
            break;
        case 'g': case 's':                                 /* thunder: the bolt hangs under the cloud */
            k.p[1] = P(WL_CLOUD_T, 0x8795a8, 0x64748b);
            k.p[2] = P(WL_BOLT, 0xffc22e, 0xf59e0b);
            break;
        case 'i': case 't': case 'u': case 'v': case 'w':   /* snow: white flakes on a grey cloud */
            k.p[1] = P(WL_CLOUD_R, 0xffffff, 0xe6ebf2);
            k.p[2] = P(WL_FLAKES, 0xffffff, 0xa9bbd0);
            break;
        default:                                            /* c, p and anything unknown: a plain cloud */
            k.p[1] = P(WL_CLOUD, 0xdfe6ef, 0x7b8ba3);
            break;
    }
    return k;
}

void wxicon_set(wxicon_t * w, const char * letter, int sz, int cx, int cy, int pw, int ph, unsigned flags) {
    if (!w) return;
    if (!letter || !letter[0]) { wxicon_hide(w); return; }
    kind_t k = pick(letter, moon_phase_slot());        /* the moon phases are the first 8 layers, new .. waning crescent */
    int use_lg = sz > 44;
    const lv_img_dsc_t * const * set = use_lg ? WXL_L : WXL_S;
    int nat = use_lg ? 92 : 46;        /* the layers are drawn 15 % larger than the size they are shown at */
    int dsg = use_lg ? 80 : 40;
    for (int i = 0; i < 3; i++) {
        lv_obj_t * o = w->l[i];
        if (!k.p[i].used) { lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); continue; }
        uint32_t c = (flags & WXI_LIGHT) ? k.p[i].light : k.p[i].dark;
        if (flags & WXI_SOFT) c = mix(c, 35);
        lv_img_set_src(o, set[k.p[i].layer]);
        lv_img_set_pivot(o, nat / 2, nat / 2);
        lv_img_set_zoom(o, (uint16_t)(sz * 256 / dsg));
        lv_obj_set_style_img_recolor(o, lv_color_hex(c), 0);
        lv_obj_align(o, LV_ALIGN_CENTER, cx - pw / 2, cy - ph / 2);
        lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}

const lv_img_dsc_t * wxicon_flat_sun(void)   { return &wxl_flat_sun; }
const lv_img_dsc_t * wxicon_flat_cloud(void) { return &wxl_flat_cloud; }
