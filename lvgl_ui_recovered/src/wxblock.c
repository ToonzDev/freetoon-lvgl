/* wxblock.c: the resizable weather blocks of wxblock.h. wxb_*: one forecast slot (label,
 * icon, temperature, wind) laid out to fit any size. wxn_*: the "weather now" block of the
 * dim screen and the "Weer nu" tile (big temperature, icon, a caption with the other
 * temperature ("voelt" / actual), place,
 * description). Both cache the last data and redraw only when it changed. */
#include "wxblock.h"
#include "display.h"
#include "icons.h"
#include "wxicon.h"
#include "settings.h"
#include "theme.h"
#include "ui_lazy.h"         /* ui_obj_set_style_text_color: only when it changes */
#include "screens.h"
#include "weather.h"
#include "i18n.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* Montserrat sizes that are compiled in, biggest first. Real pixel sizes
 * (not design sizes): a block is laid out in the pixels it was given. */
static const lv_font_t * wxb_font(int px) {
    if (px >= 48) return &lv_font_montserrat_48;
    if (px >= 36) return &lv_font_montserrat_36;
    if (px >= 28) return &lv_font_montserrat_28;
    if (px >= 24) return &lv_font_montserrat_24;
    if (px >= 22) return &lv_font_montserrat_22;
    if (px >= 20) return &lv_font_montserrat_20;
    if (px >= 18) return &lv_font_montserrat_18;
    if (px >= 14) return &lv_font_montserrat_14;
    return &lv_font_montserrat_12;
}
static int lh(const lv_font_t * f) { return lv_font_get_line_height(f); }
static int tw(const char * s, const lv_font_t * f) {
    lv_point_t p; lv_txt_get_size(&p, s, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_RECOLOR);
    return p.x;
}
static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }

/* A low, wide strip (at most 46 px high, 3x as wide): one row; wider than 1.3:1:
 * icon beside the text; else everything stacked. */
wxb_layout_t wxb_auto_layout(int w, int h) {
    if (h <= 46 && w >= 3 * h) return WXB_ROW;
    if (w * 10 >= h * 13)     return WXB_SIDE;
    return WXB_STACK;
}

static void on_wxb_deleted(lv_event_t * e) {
    wxb_t * b = (wxb_t *)lv_event_get_user_data(e);
    free(b);
}

static lv_obj_t * mk_label(lv_obj_t * p, int hi) {
    lv_obj_t * l = lv_label_create(p);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    lv_label_set_recolor(l, true);
    lv_obj_set_style_text_color(l, lv_color_hex(hi ? THEME_TEXT_HI : THEME_TEXT_DIM), 0);
    return l;
}

wxb_t * wxb_create(lv_obj_t * parent, int x, int y, int w, int h,
                   wxb_layout_t layout, unsigned flags) {
    wxb_t * b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->w = w; b->h = h; b->layout = layout; b->flags = flags;
    b->root = lv_obj_create(parent);
    lv_obj_set_size(b->root, w, h);
    lv_obj_set_pos(b->root, x, y);
    lv_obj_set_style_pad_all(b->root, 0, 0);
    lv_obj_set_style_border_width(b->root, 0, 0);
    lv_obj_clear_flag(b->root, LV_OBJ_FLAG_SCROLLABLE);
    if (flags & WXB_CARD) {
        lv_obj_set_style_bg_color(b->root, lv_color_hex(THEME_CARD_BG), 0);
        lv_obj_set_style_bg_opa(b->root, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(b->root, imax(6, imin(w, h) / 9), 0);
        lv_obj_set_style_bg_color(b->root, lv_color_hex(settings.home_light_mode ? 0xccdae8 : 0x223348), LV_STATE_PRESSED);
    } else {
        lv_obj_set_style_bg_opa(b->root, LV_OPA_TRANSP, 0);
        lv_obj_set_style_radius(b->root, 0, 0);
    }
    b->lbl_label = mk_label(b->root, 1);
    b->lbl_temp  = mk_label(b->root, 1);
    lv_obj_set_style_text_color(b->lbl_temp, lv_color_hex((flags & WXB_DIM) ? 0xffffff : THEME_WARN_ORANGE), 0);
    if (flags & WXB_DIM) lv_obj_set_style_text_color(b->lbl_label, lv_color_hex(0xcccccc), 0);
    b->lbl_wind  = mk_label(b->root, 0);
    b->ico = wxicon_create(b->root);
    b->img_arrow = lv_img_create(b->root);
    lv_img_set_src(b->img_arrow, &icon_wind_arrow);
    lv_obj_set_style_img_recolor(b->img_arrow, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_img_recolor_opa(b->img_arrow, 255, 0);
    if (flags & WXB_BUBBLE) lv_obj_add_flag(b->root, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_event_cb(b->root, on_wxb_deleted, LV_EVENT_DELETE, b);
    return b;
}

/* Put an image (scaled to sz x sz px) with its centre at (cx, cy) in root. */
static void put_img(lv_obj_t * img, const lv_img_dsc_t * src, int sz, int cx, int cy, int w, int h) {
    int sw = src->header.w, sh = src->header.h;
    lv_img_set_src(img, src);
    lv_img_set_pivot(img, sw / 2, sh / 2);
    lv_img_set_zoom(img, (uint16_t)imax(16, sz * 256 / imax(sw, sh)));
    lv_obj_align(img, LV_ALIGN_CENTER, cx - w / 2, cy - h / 2);
}

static void put_label(lv_obj_t * l, const lv_font_t * f, const char * txt, int x, int y, int w, lv_text_align_t al) {
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_align(l, al, 0);
    lv_label_set_text(l, txt);
    lv_obj_set_width(l, w);
    lv_obj_set_pos(l, x, y);
}


/* The weather icon (wxicon.c): cloud, sun / moon behind it, drops / bolt / flakes in front. */
static void put_icon(wxb_t * b, const wxb_data_t * d, int sz, int cx, int cy) {
    unsigned fl = 0;
    if ((b->flags & WXB_LIGHT) && settings.home_light_mode) fl |= WXI_LIGHT;
    if (b->flags & WXB_ICON_DIM) fl |= WXI_SOFT;
    wxicon_set(b->ico, d->icon, sz, cx, cy, b->w, b->h, fl);
}

typedef struct {
    char  temp[40], wind_full[24], wind_mid[20], wind_short[16], label[16], fit_label[16], fit_temp[24];
    int   show_wind, arrow_ang;
} txt_t;

static void make_txt(const wxb_t * b, const wxb_data_t * d, txt_t * t) {
    snprintf(t->label, sizeof t->label, "%s", d->label);
    if (d->temp <= WXB_NO_TEMP + 1) t->temp[0] = 0;
    else if (d->temp2 > WXB_NO_TEMP + 1) snprintf(t->temp, sizeof t->temp, "%.0f\xc2\xb0#8a94a3 /%.0f\xc2\xb0#", d->temp, d->temp2);
    else snprintf(t->temp, sizeof t->temp, "%.0f\xc2\xb0", d->temp);
    /* The font is chosen from these stand-ins, not from the actual text, so every block of a row
     * ends up with the same font ("00:00" and "mm 00-0" are about as wide as the widest labels). */
    snprintf(t->fit_label, sizeof t->fit_label, "%s", strlen(d->label) >= 6 ? "mm 00-0" : strchr(d->label, ':') ? "00:00" : d->label);
    if (d->temp <= WXB_NO_TEMP + 1) t->fit_temp[0] = 0;
    else snprintf(t->fit_temp, sizeof t->fit_temp, "%s", d->temp2 > WXB_NO_TEMP + 1 ? "-00\xc2\xb0/-00\xc2\xb0" : "-00\xc2\xb0");
    t->arrow_ang = wind_dir_angle(d->wind_dir);
    t->show_wind = !(b->flags & WXB_NO_WIND) && (d->wind_bft >= 0 || t->arrow_ang >= 0);
    if (d->wind_bft >= 0) {
        if (d->wind_dir[0]) snprintf(t->wind_full, sizeof t->wind_full, "%s %d Bft", d->wind_dir, d->wind_bft);
        else snprintf(t->wind_full, sizeof t->wind_full, "%d Bft", d->wind_bft);
        snprintf(t->wind_short, sizeof t->wind_short, "%d Bft", d->wind_bft);
        if (d->wind_dir[0]) snprintf(t->wind_mid, sizeof t->wind_mid, "%s %d", d->wind_dir, d->wind_bft);
        else snprintf(t->wind_mid, sizeof t->wind_mid, "%d", d->wind_bft);
    } else { t->wind_full[0] = t->wind_short[0] = t->wind_mid[0] = 0; }
}

/* the wind group: [arrow][gap][text]; returns its width. text may be "" */
static int wind_width(const char * txt, const lv_font_t * f, int asz) {
    return asz + (txt[0] ? 4 + tw(txt, f) : 0);
}

static void place_wind(wxb_t * b, const txt_t * t, const char * txt, const lv_font_t * f, int asz,
                       int x, int y_mid) {
    /* arrow: its centre at x + asz/2 */
    lv_obj_clear_flag(b->img_arrow, LV_OBJ_FLAG_HIDDEN);
    if (t->arrow_ang >= 0) {
        lv_img_set_angle(b->img_arrow, t->arrow_ang);
        put_img(b->img_arrow, &icon_wind_arrow, asz, x + asz / 2, y_mid, b->w, b->h);
    } else lv_obj_add_flag(b->img_arrow, LV_OBJ_FLAG_HIDDEN);
    if (txt[0]) {
        lv_obj_clear_flag(b->lbl_wind, LV_OBJ_FLAG_HIDDEN);
        int ax = (t->arrow_ang >= 0) ? asz + 4 : 0;
        put_label(b->lbl_wind, f, txt, x + ax, y_mid - lh(f) / 2, tw(txt, f) + 2, LV_TEXT_ALIGN_LEFT);
    } else lv_obj_add_flag(b->lbl_wind, LV_OBJ_FLAG_HIDDEN);
}

static void hide_wind(wxb_t * b) {
    lv_obj_add_flag(b->img_arrow, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(b->lbl_wind, LV_OBJ_FLAG_HIDDEN);
}

static const int FS[] = { 28, 24, 22, 20, 18, 14, 12 };
#define NFS ((int)(sizeof FS / sizeof FS[0]))

static void layout_stack(wxb_t * b, const wxb_data_t * d, const txt_t * t) {
    int pad = imax(3, imin(b->w, b->h) / 16), gap = 2;
    int iw = b->w - 2 * pad, ih = b->h - 2 * pad;
    int best = -1, best_wind = 0, icon_avail = 0;
    const lv_font_t * fl = NULL, * ft = NULL, * fw = NULL;
    for (int pass = 0; pass < 2 && best < 0; pass++) {
        int wind = t->show_wind && pass == 0;
        for (int i = 0; i < NFS; i++) {
            int px = FS[i];
            const lv_font_t * a = wxb_font(px - ((b->flags & WXB_BIG_TEMP) ? 4 : 0));   /* label */
            const lv_font_t * c = wxb_font(px);                                           /* temp */
            const lv_font_t * w = wxb_font(imax(12, px - 6));                             /* wind */
            if (tw(t->fit_label, a) > iw || tw(t->fit_temp, c) > iw) continue;
            int need = lh(a) + (t->temp[0] ? lh(c) + gap : 0) + (wind ? lh(w) + gap : 0) + gap;
            int avail = ih - need;
            int min_icon = (px <= 14) ? 26 : 32;
            if (avail < min_icon) continue;
            best = i; best_wind = wind; icon_avail = avail; fl = a; ft = c; fw = w;
            break;
        }
    }
    if (best < 0) {                     /* very small: smallest fonts, no wind */
        fl = ft = wxb_font(12); fw = fl; best_wind = 0;
        icon_avail = imax(16, ih - lh(fl) - (t->temp[0] ? lh(ft) + gap : 0) - gap);
    }
    int isz = imin(imin(icon_avail, iw), 80);
    int y = pad;
    int wind_h = best_wind ? lh(fw) + gap : 0;
    /* spread the leftover space evenly around the icon */
    int used = lh(fl) + (t->temp[0] ? lh(ft) + gap : 0) + wind_h + isz + gap;
    int extra = ih - used; if (extra < 0) extra = 0;
    y += extra / 2;
    put_label(b->lbl_label, fl, t->label, pad, y, iw, LV_TEXT_ALIGN_CENTER);
    y += lh(fl) + gap;
    int tempy = -1, icony;
    if (b->flags & WXB_TEMP_FIRST) {
        if (t->temp[0]) { tempy = y; y += lh(ft) + gap; }
        icony = y; y += isz;
    } else {
        icony = y; y += isz + gap;
        if (t->temp[0]) { tempy = y; y += lh(ft); }
    }
    if (tempy >= 0) { put_label(b->lbl_temp, ft, t->temp, pad, tempy, iw, LV_TEXT_ALIGN_CENTER); lv_obj_clear_flag(b->lbl_temp, LV_OBJ_FLAG_HIDDEN); }
    else lv_obj_add_flag(b->lbl_temp, LV_OBJ_FLAG_HIDDEN);
    put_icon(b, d, isz, b->w / 2, icony + isz / 2);
    if (best_wind) {
        y += gap;
        int asz = imin(lh(fw) + 4, 24);
        const char * txt = t->wind_full;
        if (wind_width(txt, fw, asz) > iw) txt = t->wind_mid;
        if (wind_width(txt, fw, asz) > iw) txt = t->wind_short;
        if (wind_width(txt, fw, asz) > iw) txt = "";
        int gw = wind_width(txt, fw, asz) - ((t->arrow_ang < 0 && txt[0]) ? asz + 4 : 0);
        place_wind(b, t, txt, fw, asz, (b->w - gw) / 2, y + lh(fw) / 2);
    } else hide_wind(b);
}

static void layout_side(wxb_t * b, const wxb_data_t * d, const txt_t * t) {
    int pad = imax(3, imin(b->w, b->h) / 12), gap = 2;
    int small = (b->flags & WXB_SMALL_ICON) != 0;
    if (small) pad = 2;
    int ih = b->h - 2 * pad;
    int isz = imin(imin(ih, (b->w - 2 * pad) * 42 / 100), 80);
    if (small && isz > 40) isz = 40;
    int ig = small ? 4 : imax(4, pad);                 /* gap between the icon and the text */
    int x0 = pad + isz + ig;
    int cw = b->w - pad - x0;
    const lv_font_t * fl = NULL, * ft = NULL, * fw = NULL;
    int wind = t->show_wind, ok = 0;
    if (b->force_ft) { ft = b->force_ft; fl = b->force_fl; fw = fl; wind = 0; ok = 1; }   /* the caller (dim strip) chose the fonts for all columns */
    for (int pass = 0; pass < 2 && !ok; pass++) {
        wind = t->show_wind && pass == 0;
        for (int i = 0; i < NFS && !ok; i++) {
            int px = FS[i];
            int tp = (b->flags & WXB_BIG_TEMP) ? px + 4 : px;
            if (b->flags & WXB_DIM) {      /* dim screen: design sizes, scaled to the panel like the rest of the dim UI */
                ft = SF(tp); fl = SF(imax(12, px - 4)); fw = SF(imax(12, px - 6));
            } else {
                ft = wxb_font(tp); fl = wxb_font(imax(12, px - 4)); fw = wxb_font(imax(12, px - 6));
            }
            if (tw(t->fit_temp, ft) > cw || tw(t->fit_label, fl) > cw) continue;
            int need = lh(fl) + (t->temp[0] ? lh(ft) + gap : 0) + (wind ? lh(fw) + gap : 0);
            if (need <= ih) ok = 1;
        }
    }
    if (!ok) { fl = ft = fw = wxb_font(12); wind = 0; }
    int need = lh(fl) + (t->temp[0] ? lh(ft) + gap : 0) + (wind ? lh(fw) + gap : 0);
    int y = pad + imax(0, (ih - need) / 2);
    /* centre the group [icon][text] in the block */
    int textw = imax(tw(t->label, fl), t->temp[0] ? tw(t->temp, ft) : 0);
    if (wind) textw = imax(textw, wind_width(t->wind_short, fw, imin(lh(fw) + 4, 22)));
    int group = isz + ig + textw;
    int shift = (b->w - 2 * pad - group) / 2;
    if (shift > 0) { x0 += shift; }
    cw = b->w - pad - x0;
    put_icon(b, d, isz, x0 - ig - isz / 2, b->h / 2);
    put_label(b->lbl_label, fl, t->label, x0, y, cw, LV_TEXT_ALIGN_LEFT);
    y += lh(fl) + gap;
    if (t->temp[0]) { put_label(b->lbl_temp, ft, t->temp, x0, y, cw, LV_TEXT_ALIGN_LEFT); lv_obj_clear_flag(b->lbl_temp, LV_OBJ_FLAG_HIDDEN); y += lh(ft) + gap; }
    else lv_obj_add_flag(b->lbl_temp, LV_OBJ_FLAG_HIDDEN);
    if (wind) {
        int asz = imin(lh(fw) + 4, 22);
        const char * txt = t->wind_full;
        if (wind_width(txt, fw, asz) > cw) txt = t->wind_mid;
        if (wind_width(txt, fw, asz) > cw) txt = t->wind_short;
        if (wind_width(txt, fw, asz) > cw) txt = "";
        place_wind(b, t, txt, fw, asz, x0, y + lh(fw) / 2);
    } else hide_wind(b);
}

static void layout_row(wxb_t * b, const wxb_data_t * d, const txt_t * t) {
    int pad = imax(2, b->h / 8), gap = imax(6, b->h / 4);
    int ih = b->h - 2 * pad;
    const lv_font_t * f = wxb_font(ih * 3 / 4);
    const lv_font_t * fw = wxb_font(imax(12, lh(f) * 3 / 4));
    int x = pad + 2, mid = b->h / 2;
    int lw = tw(t->label, f);
    put_label(b->lbl_label, f, t->label, x, mid - lh(f) / 2, lw + 2, LV_TEXT_ALIGN_LEFT);
    x += lw + gap;
    int isz = imin(ih, 80);
    put_icon(b, d, isz, x + isz / 2, mid);
    x += isz + gap;
    if (t->temp[0]) {
        int ttw = tw(t->temp, f);
        put_label(b->lbl_temp, f, t->temp, x, mid - lh(f) / 2, ttw + 2, LV_TEXT_ALIGN_LEFT);
        lv_obj_clear_flag(b->lbl_temp, LV_OBJ_FLAG_HIDDEN);
        x += ttw + gap;
    } else lv_obj_add_flag(b->lbl_temp, LV_OBJ_FLAG_HIDDEN);
    if (t->show_wind) {
        int asz = imin(lh(fw) + 4, 24);
        const char * txt = t->wind_full;
        if (x + wind_width(txt, fw, asz) > b->w - pad) txt = t->wind_mid;
        if (x + wind_width(txt, fw, asz) > b->w - pad) txt = t->wind_short;
        if (x + wind_width(txt, fw, asz) > b->w - pad) txt = "";
        if (x + wind_width(txt, fw, asz) <= b->w - pad) { place_wind(b, t, txt, fw, asz, x, mid); return; }
    }
    hide_wind(b);
}

void wxb_set(wxb_t * b, const wxb_data_t * d) {
    if (!b || !d) return;
    if (b->has_last && !memcmp(&b->last, d, sizeof *d)) return;   /* nothing changed: no redraw */
    b->last = *d; b->has_last = 1;
    txt_t t;
    make_txt(b, d, &t);
    if (!d->icon[0] && !d->label[0] && d->temp <= WXB_NO_TEMP + 1) {     /* empty slot */
        wxicon_hide(b->ico);
        lv_obj_add_flag(b->lbl_label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(b->lbl_temp, LV_OBJ_FLAG_HIDDEN);
        hide_wind(b);
        return;
    }
    lv_obj_clear_flag(b->lbl_label, LV_OBJ_FLAG_HIDDEN);
    wxb_layout_t l = b->layout == WXB_AUTO ? wxb_auto_layout(b->w, b->h) : b->layout;
    switch (l) {
        case WXB_SIDE: layout_side(b, d, &t); break;
        case WXB_ROW:  layout_row(b, d, &t);  break;
        default:       layout_stack(b, d, &t); break;
    }
}


/* ===================== wxnow ===================== */

struct wxn {
    lv_obj_t * root, * lbl_temp, * lbl_other, * lbl_desc, * lbl_place;
    wxicon_t * ico;
    int w, h;
    unsigned flags;
    wxn_data_t last;
    int has_last;
    const lv_font_t * big_seen;       /* dim_big_font() the geometry was made for */
    /* geometry */
    const lv_font_t * f, * f_cap, * f_desc, * f_place;
    int lh, cap_h, ip, arr;           /* arr: 0 row, caption under icon; 1 row, caption under temp; 2 column */
    int avail, show_desc, place_h, gap;
    int cap_w_max;
    int forced;                       /* wxn_pick() found no arrangement that fits and took the last one anyway */
};

lv_obj_t * wxn_obj(wxn_t * b) { return b ? b->root : NULL; }

static void on_wxn_deleted(lv_event_t * e) { free(lv_event_get_user_data(e)); }

/* Pick the font, the arrangement and the icon size for `avail` px of height. strict: the icon must stay
 * big enough (the place line is reserved below it), no best-effort fallback. Returns 1 when something fit. */
static int wxn_pick(wxn_t * b, int avail, int strict) {
    int dim = (b->flags & WXN_DIM) != 0;
    b->forced = 0;
    const lv_font_t * list[5]; int n = 0;
    if (dim) list[n++] = dim_big_font();
    list[n++] = SF(64); list[n++] = SF(48); list[n++] = SF(36); list[n++] = SF(28);
    int below = (b->flags & WXN_ICON_BELOW) != 0;
    int w = b->w;
    for (int i = 0; i < n; i++) {
        const lv_font_t * c = list[i];
        int l = lh(c), wneg = tw("-18\xc2\xb0", c);
        int last = (i == n - 1) && !strict;
        /* icon under the temperature */
        int ipc = avail - l - 4 - (dim ? 0 : b->cap_h);
        if (dim && i == 0) ipc = ipc * 100 / 115;   /* account for 15% wxicon sprite overhang */
        if (ipc > 80) ipc = 80;
        int min_ipc = (dim && i == 0) ? 22 : (strict ? 36 : 28);
        if (below && wneg <= w && (ipc >= min_ipc || last)) {
            b->f = c; b->lh = l; b->ip = ipc < 22 ? 22 : ipc; b->arr = 2; return 1;
        }
        /* icon beside the temperature: on dim screens with the clock font (i == 0), allow a smaller
         * side-by-side icon when vertical space is too tight to stack below (e.g. 3x2 grid tile). */
        if (strict && below && !(dim && i == 0)) continue;
        int ip = (dim && below) ? 40 : (l * 9 / 10);
        if (ip > 80) ip = 80;
        int ipb = ip > avail ? avail : ip;
        if (ip + b->cap_h > avail) ip = avail - b->cap_h;
        int cap_w = b->cap_w_max;
        if (dim && below && i == 0 && wneg + b->gap + cap_w > w) {
            const lv_font_t * fs = SF(16);
            int sw = tw(tr("voelt -18\xc2\xb0", "actual -18\xc2\xb0"), fs);
            if (wneg + b->gap + (ip > sw ? ip : sw) <= w) {
                b->f_cap = fs; b->cap_h = lh(fs); b->cap_w_max = sw;
                cap_w = sw;
            }
        }
        int icw = ip > cap_w ? ip : cap_w;
        if (l <= avail && ip >= 28 && wneg + b->gap + icw <= w) { b->f = c; b->lh = l; b->ip = ip; b->arr = 0; return 1; }
        int tcw = wneg > b->cap_w_max ? wneg : b->cap_w_max;
        if (l + b->cap_h <= avail && ipb >= 24 && tcw + b->gap + ipb <= w) { b->f = c; b->lh = l; b->ip = ipb; b->arr = 1; return 1; }
        if (!below && ipc >= 40 && wneg <= w) { b->f = c; b->lh = l; b->ip = ipc; b->arr = 2; return 1; }
        if (last) { b->f = c; b->lh = l; b->ip = ip < 24 ? 24 : ip; b->arr = 0; b->forced = 1; return 1; }
    }
    return 0;
}

static void wxn_geom(wxn_t * b) {
    int dim = (b->flags & WXN_DIM) != 0;
    b->big_seen = dim ? dim_big_font() : NULL;
    b->f_cap = dim ? SF(22) : SF(16);
    b->f_desc = SF(16);
    b->f_place = SF(18);
    b->cap_h = lh(b->f_cap);
    b->gap = SX(10);
    b->cap_w_max = tw(tr("voelt -18\xc2\xb0", "actual -18\xc2\xb0"), b->f_cap);
    int avail = b->h;
    b->show_desc = (b->flags & WXN_DESC) && avail >= SY(110);
    if (b->show_desc) avail -= lh(b->f_desc) + 2;
    b->avail = avail;
    b->place_h = 0;
    if ((b->flags & WXN_PLACE) && (!dim || settings.show_dim_place)) {
        /* room for the place line under the icon (the icon is drawn a bit bigger than its box): only when
         * the icon can stay big enough; a smaller font for the temperature is tried first. */
        int ph = lh(b->f_place) + 2;
        if (wxn_pick(b, avail - ph - 8, 1)) { b->place_h = ph; return; }
    }
    wxn_pick(b, avail, 0);
    /* a narrow tile (2 columns on a Toon 1): nothing fit with the "voelt 18°" caption in its font; a smaller caption does */
    static const int SMALL_CAP[2] = { 14, 12 };
    for (int k = 0; !dim && b->forced && k < 2; k++) {
        b->f_cap = SF(SMALL_CAP[k]);
        b->cap_h = lh(b->f_cap);
        b->cap_w_max = tw(tr("voelt -18\xc2\xb0", "actual -18\xc2\xb0"), b->f_cap);
        wxn_pick(b, avail, 0);
    }
}

wxn_t * wxn_create(lv_obj_t * parent, int x, int y, int w, int h, unsigned flags) {
    wxn_t * b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->w = w; b->h = h; b->flags = flags;
    int dim = (flags & WXN_DIM) != 0;
    b->root = lv_obj_create(parent);
    lv_obj_remove_style_all(b->root);
    lv_obj_set_size(b->root, w, h);
    lv_obj_set_pos(b->root, x, y);
    lv_obj_clear_flag(b->root, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    if (flags & WXN_BUBBLE) lv_obj_add_flag(b->root, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_event_cb(b->root, on_wxn_deleted, LV_EVENT_DELETE, b);
    b->lbl_temp  = mk_label(b->root, 1);
    b->lbl_other = mk_label(b->root, 0);
    b->lbl_desc  = mk_label(b->root, 0);
    b->lbl_place = mk_label(b->root, 0);
    lv_obj_set_style_text_color(b->lbl_temp, lv_color_hex(dim ? 0xffffff : THEME_TEXT_HI), 0);
    lv_obj_set_style_text_color(b->lbl_other, lv_color_hex(dim ? 0xbbbbbb : THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_color(b->lbl_place, lv_color_hex(dim ? 0x999999 : THEME_TEXT_DIM), 0);
    b->ico = wxicon_create(b->root);
    wxn_geom(b);
    return b;
}

void wxn_set(wxn_t * b, const wxn_data_t * d) {
    if (!b || !d) return;
    int dim = (b->flags & WXN_DIM) != 0;
    /* Uiterlijk > Kleur temperatuur, before the "nothing changed" return (lazy: only when it changed) */
    ui_obj_set_style_text_color(b->lbl_temp, lv_color_hex(theme_pick(settings.wx_temp_color, dim ? 0xffffff : THEME_TEXT_HI)), 0);
    int refont = dim && b->big_seen != dim_big_font();      /* thin / bold font setting changed */
    if (refont) { wxn_geom(b); b->has_last = 0; }
    if (b->has_last && !memcmp(&b->last, d, sizeof *d)) return;
    b->last = *d; b->has_last = 1;
    lv_obj_set_style_text_font(b->lbl_temp, b->f, 0);
    lv_obj_set_style_text_font(b->lbl_other, b->f_cap, 0);
    lv_obj_set_style_text_font(b->lbl_desc, b->f_desc, 0);
    lv_obj_set_style_text_font(b->lbl_place, b->f_place, 0);
    int w = b->w;
    if (!d->valid) {
        put_label(b->lbl_temp, b->f, "--", (w - tw("--", b->f)) / 2, dim ? 0 : (b->avail - b->lh) / 2, tw("--", b->f) + 2, LV_TEXT_ALIGN_LEFT);
        lv_obj_clear_flag(b->lbl_temp, LV_OBJ_FLAG_HIDDEN);
        wxicon_hide(b->ico);
        lv_obj_add_flag(b->lbl_other, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(b->lbl_desc, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(b->lbl_place, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    int ip = b->ip, lhh = b->lh, ch = b->cap_h, gap = b->gap;
    int capw = d->other[0] ? tw(d->other, b->f_cap) : 0;
    int max_t;
    if (b->arr == 2) max_t = w;
    else if (b->arr == 0) max_t = w - gap - (ip > b->cap_w_max ? ip : b->cap_w_max);
    else max_t = w - gap - ip;
    lv_obj_set_style_text_font(b->lbl_temp, b->f, 0);
    lv_label_set_text(b->lbl_temp, "");
    dim_set_outside_temp(b->lbl_temp, d->temp, (lv_coord_t)max_t);
    const char * ts = lv_label_get_text(b->lbl_temp);
    int tww = tw(ts, b->f);
    /* vertical block */
    int blk;
    if (b->arr == 2) blk = lhh + 4 + ip + (dim ? 0 : ch);
    else if (b->arr == 1) blk = (lhh + ch > ip) ? lhh + ch : ip;
    else blk = (lhh > ip + ch) ? lhh : ip + ch;
    int ytop = dim ? 0 : (b->avail - blk) / 2;
    if (ytop < 0) ytop = 0;
    int icx, icy, tx, ty, cx = 0, cy = 0;
    int cap_under_icon = 0, cap_under_temp = 0, cap_beside = 0;
    if (b->arr == 0) {
        int icw = ip > capw ? ip : capw;
        int G = tww + gap + icw, x0 = (w - G) / 2;
        icx = x0 + icw / 2; icy = ytop + ip / 2;           /* icon on the left, like before */
        tx = x0 + icw + gap; ty = ytop + (blk - lhh) / 2;
        cx = icx - capw / 2; cy = ytop + ip; cap_under_icon = 1;
    } else if (b->arr == 1) {
        int tcw = tww > capw ? tww : capw;
        int G = tcw + gap + ip, x0 = (w - G) / 2;
        icx = x0 + ip / 2; icy = ytop + blk / 2;
        tx = x0 + ip + gap + (tcw - tww) / 2; ty = ytop + (blk - (lhh + ch)) / 2;
        cx = x0 + ip + gap + (tcw - capw) / 2; cy = ty + lhh; cap_under_temp = 1;
    } else {
        tx = (b->flags & WXN_RIGHT) ? w - tww : (w - tww) / 2; ty = ytop;
        int mid = tx + tww / 2;                       /* the icon group is centred under the temperature */
        if (dim) {
            int gw = ip + (capw ? 6 + capw : 0);
            /* classic dim (WXN_RIGHT): the icon centred under the temperature, the
             * caption to its right; custom dim: icon + caption centred together */
            int gx = (b->flags & WXN_RIGHT) ? mid - ip / 2 : mid - gw / 2;
            if (gx + gw > w - 6) gx = w - 6 - gw;      /* keep the caption inside the block */
            if (gx < 0) gx = 0;
            icx = gx + ip / 2; icy = ytop + lhh + 4 + ip / 2;
            cx = gx + ip + 6; cy = icy - ch / 2; cap_beside = 1;
        } else {
            icx = mid; icy = ytop + lhh + 4 + ip / 2;
            cx = mid - capw / 2; cy = ytop + lhh + 4 + ip; cap_under_icon = 1;
        }
    }
    put_label(b->lbl_temp, b->f, ts, tx, ty, tww + 2, LV_TEXT_ALIGN_LEFT);
    lv_obj_clear_flag(b->lbl_temp, LV_OBJ_FLAG_HIDDEN);
    wxicon_set(b->ico, d->icon, ip, icx, icy, w, b->h, ((b->flags & WXN_LIGHT) && settings.home_light_mode) ? WXI_LIGHT : 0);
    (void)cap_under_icon; (void)cap_under_temp; (void)cap_beside;
    if (capw) {
        put_label(b->lbl_other, b->f_cap, d->other, cx, cy, capw + 2, LV_TEXT_ALIGN_LEFT);
        lv_obj_clear_flag(b->lbl_other, LV_OBJ_FLAG_HIDDEN);
    } else lv_obj_add_flag(b->lbl_other, LV_OBJ_FLAG_HIDDEN);
    /* place: under the block, only when it fits */
    if (b->place_h && d->place[0]) {
        int pw = w - 8, px = 4;
        if (b->arr == 2 && (b->flags & WXN_RIGHT)) { int mid2 = icx; pw = 2 * imin(mid2, w - mid2) - 4; if (pw < SX(120)) pw = imin(w - 8, SX(120)); px = mid2 - pw / 2; if (px < 0) px = 0; if (px + pw > w) px = w - pw; }
        put_label(b->lbl_place, b->f_place, d->place, px, ytop + blk + 2 + ip * 7 / 100, pw, LV_TEXT_ALIGN_CENTER);
        lv_label_set_long_mode(b->lbl_place, LV_LABEL_LONG_DOT);
        lv_obj_clear_flag(b->lbl_place, LV_OBJ_FLAG_HIDDEN);
    } else lv_obj_add_flag(b->lbl_place, LV_OBJ_FLAG_HIDDEN);
    if (b->show_desc && d->desc[0]) {
        put_label(b->lbl_desc, b->f_desc, d->desc, 0, b->h - lh(b->f_desc) - 1, w, LV_TEXT_ALIGN_CENTER);
        lv_label_set_long_mode(b->lbl_desc, LV_LABEL_LONG_DOT);
        lv_obj_clear_flag(b->lbl_desc, LV_OBJ_FLAG_HIDDEN);
    } else lv_obj_add_flag(b->lbl_desc, LV_OBJ_FLAG_HIDDEN);
}
