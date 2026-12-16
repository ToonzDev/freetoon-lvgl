/*
 * wxblock: one reusable, resizable weather block
 *   (day or time / weather icon / temperature / wind arrow + Bft).
 *
 * You give it a size (w x h) and a layout; it picks the fonts, the icon size
 * and the wind text so that nothing overlaps. If the block is too small for
 * the wind info it leaves the wind out instead of drawing it over the rest.
 *
 *   wxb_t * b = wxb_create(parent, x, y, w, h, WXB_AUTO, WXB_CARD);
 *   wxb_data_t d = { .label = "16:00", .temp = 26, .temp2 = WXB_NO_TEMP,
 *                    .icon = "a", .wind_dir = "ZO", .wind_bft = 2 };
 *   wxb_set(b, &d);
 *
 * Layouts: WXB_STACK (label, icon, temp, wind below each other),
 *          WXB_SIDE (icon left, text right), WXB_ROW (all on one line),
 *          WXB_AUTO (picks one from the w:h ratio).
 */
#ifndef WXBLOCK_H
#define WXBLOCK_H

#include "lvgl/lvgl.h"
#include "wxicon.h"

typedef enum { WXB_AUTO = 0, WXB_STACK, WXB_SIDE, WXB_ROW } wxb_layout_t;

#define WXB_CARD       0x01   /* rounded card background, tap highlight */
#define WXB_TEMP_FIRST 0x02   /* STACK: label, temp, icon, wind (default: label, icon, temp, wind) */
#define WXB_NO_WIND    0x04   /* never show wind */
#define WXB_ICON_DIM   0x08   /* lighter icon tint (dim screen look) */
#define WXB_BIG_TEMP   0x10   /* SIDE/STACK: give the temperature the biggest font */
#define WXB_LIGHT      0x20   /* follow the home screen light mode for the icon colours */
#define WXB_BUBBLE     0x40   /* pass taps on to the parent (a block inside a tappable tile) */
#define WXB_SMALL_ICON 0x100  /* never draw the icon bigger than ~44 px (dim strip) */
#define WXB_DIM        0x200  /* dim screen colours: grey label, white temperature */
#define WXB_TWOTONE    0x80   /* partly cloudy / thunder / night: white cloud + small sun, moon or bolt on top */

#define WXB_NO_TEMP (-1000.0f)


typedef struct {
    char  label[16];     /* "Nu", "16:00", "vr" */
    float temp;          /* degrees C; WXB_NO_TEMP = none */
    float temp2;         /* optional second temperature (night); WXB_NO_TEMP = none */
    char  icon[8];       /* buienradar letter code ("a", "aa" = night, ...) */
    char  wind_dir[6];   /* "ZO", "" = no direction */
    int   wind_bft;      /* Beaufort; < 0 = no wind info */
} wxb_data_t;

typedef struct wxb {
    lv_obj_t * root;
    wxicon_t * ico;
    lv_obj_t * lbl_label, * lbl_temp, * img_arrow, * lbl_wind;
    int w, h;
    wxb_layout_t layout;      /* as asked (may be AUTO) */
    unsigned flags;
    wxb_data_t last;
    int has_last;
    const lv_font_t * force_ft, * force_fl;   /* optional: fixed fonts for the SIDE layout */
} wxb_t;

wxb_t * wxb_create(lv_obj_t * parent, int x, int y, int w, int h,
                   wxb_layout_t layout, unsigned flags);
void    wxb_set(wxb_t * b, const wxb_data_t * d);
/* The layout that WXB_AUTO resolves to for a size. */
wxb_layout_t wxb_auto_layout(int w, int h);


/*
 * wxnow: the "weather now" block: big outside temperature, weather icon, the
 * other temperature ("voelt 3 deg") and optionally the description and the
 * place. Used by the home "Weer nu" tile and the dim screen weather block.
 * It picks the biggest font that fits w x h and puts the icon next to the
 * temperature (wide) or under it (tall / WXN_ICON_BELOW).
 */
#define WXN_DIM        0x01   /* dim screen: big dim font, white text, top aligned */
#define WXN_ICON_BELOW 0x02   /* prefer the icon under the temperature */
#define WXN_DESC       0x04   /* description line at the bottom, if there is room */
#define WXN_PLACE      0x08   /* place line under the icon, if there is room */
#define WXN_LIGHT      0x10   /* follow the home screen light mode */
#define WXN_BUBBLE     0x20   /* pass taps on to the parent (as WXB_BUBBLE) */
#define WXN_RIGHT      0x40   /* temperature right aligned in the block, icon centred under it */

typedef struct {
    int   valid;          /* 0 = no data: shows "--" and nothing else */
    float temp;
    char  icon[8];
    char  other[24];      /* "voelt 3\xc2\xb0" or "" */
    char  desc[80];
    char  place[48];
} wxn_data_t;

typedef struct wxn wxn_t;
wxn_t * wxn_create(lv_obj_t * parent, int x, int y, int w, int h, unsigned flags);
void    wxn_set(wxn_t * b, const wxn_data_t * d);
lv_obj_t * wxn_obj(wxn_t * b);

#endif
