#ifndef DISPLAY_H
#define DISPLAY_H

#include "lvgl/lvgl.h"

/*
 * Per-target display geometry.
 *
 * The whole UI was authored at 1024x600 (Toon 2's panel) with absolute
 * coordinates. Toon 1 has an 800x480 panel and a soft-float ARMv5 CPU, so it
 * builds with -DTOON1 (see the Makefile TARGET=toon1 variant).
 *
 * Rather than re-author every screen up front, TOON1 keeps the same design
 * space and exposes SX()/SY()/SUNI() helpers that map a 1024x600 coordinate
 * onto the active panel. New / ported layout code should use these so it fits
 * both panels; the existing screens still carry raw 1024x600 coordinates and
 * get hand-tuned for 800x480 once there's hardware to verify against. On a
 * Toon 2 build the macros are the identity, so nothing changes there.
 */

#define DESIGN_HOR 1024
#define DESIGN_VER 600

#ifdef TOON1
  #define DISP_HOR 800
  #define DISP_VER 480
#else
  #define DISP_HOR DESIGN_HOR
  #define DISP_VER DESIGN_VER
#endif

/* The radar map on the rain screen (screen_forecast.c): a box of
 * RADAR_BOX_W x RADAR_BOX_H with a 1 px border, the picture inside it
 * RADAR_W x RADAR_H. weather.c fetches the radar at exactly that size, so it
 * is never scaled. Taller than wide: the rain screen has room below the map
 * (Toon 1: 340 x 364; the strip of days sits 10 px under it). */
#define RADAR_BOX_W  ((DISP_VER < 600) ? 340 : 430)
#define RADAR_BOX_H  ((DISP_VER < 600) ? 364 : 446)
#define RADAR_W      (RADAR_BOX_W - 2)
#define RADAR_H      (RADAR_BOX_H - 2)
/* Frames asked from Buienradar, 10 minutes apart: RADAR_HISTORY before now,
 * then the frame for the current time and the forecast after it (together
 * RADAR_FORECAST). The radar slider always shows RADAR_FRAMES places.
 * Buienradar's limits (checked 7 Dec 2026): history is cut at 36 frames
 * (6 hours back), the forecast at 18 frames (the current time and up to
 * 2 h 50 ahead). We take 2 back and all 18 = 20 frames: memory on a Toon 1
 * (245 KB a frame). The frame for the current time is frame number
 * RADAR_HISTORY (counted from 0): "now" for a still picture. */
#define RADAR_HISTORY  2
#define RADAR_FORECAST 18
#define RADAR_FRAMES   (RADAR_HISTORY + RADAR_FORECAST)
/* A still picture needs the history frames and the one for the current time:
 * the still GIF (weather.c, forecast=1) has this many frames. More frames:
 * a full GIF, with a forecast to play. */
#define RADAR_STILL_FRAMES (RADAR_HISTORY + 1)

/* A label whose text is cut with "..." on purpose, because the whole text is one tap away (the one line of an app in
 * the Marktplaats list, the whole text is in Info...). The layout checker (ui_check.c) does not report such a label as
 * TRUNC. Not for a text that should fit. */
#define UI_CUT_OK_FLAG LV_OBJ_FLAG_USER_3

/* Map a design-space X/Y onto the active panel (identity on Toon 2). */
#define SX(x)   ((lv_coord_t)(((int)(x) * DISP_HOR) / DESIGN_HOR))
#define SY(y)   ((lv_coord_t)(((int)(y) * DISP_VER) / DESIGN_VER))
/* Uniform scale for square things (icons, radii, fonts): use the X ratio,
 * which matches on Toon 2 and is the gentler axis on Toon 1's 800x480. */
#define SUNI(v) ((lv_coord_t)(((int)(v) * DISP_HOR) / DESIGN_HOR))

/*
 * Text scaling. Montserrat is a compiled bitmap font (no runtime scaling), so
 * we map a DESIGN-space font height onto the nearest ENABLED Montserrat after
 * scaling by the panel ratio. Enabled sizes (lv_conf.h): 12,14,16,18,20,22,24,
 * 28,36,48, plus the custom 64/76/96 px readout fonts below.
 *
 * On Toon 2 the ratio is 1:1, so a design size lands back on the identical
 * font (every design size used in the UI is itself an enabled size) — Toon 2
 * therefore renders byte-for-byte unchanged. On Toon 1 the text shrinks with
 * the layout instead of staying full-size and crowding the smaller panel.
 *
 * Use SF(px) wherever a literal &lv_font_montserrat_<px> would have gone.
 * The 64/96 readout fonts ship as custom glyph subsets (digits/°), declared here.
 * They (and the 76 px Bold) fall back to Montserrat 48 for any other glyph, so
 * a unit or status text on a big readout ("266 W", "P1 offline") still renders
 * — smaller — instead of as a tofu box.
 */
LV_FONT_DECLARE(lv_font_montserrat_64_custom)
LV_FONT_DECLARE(lv_font_montserrat_76_bold)
LV_FONT_DECLARE(lv_font_montserrat_96_custom)
/* Thin (Montserrat Regular) twins of the 96/76 px Bold readout fonts, same
 * glyph range — used by the dim screen when settings.dim_thin_font is on. */
LV_FONT_DECLARE(lv_font_montserrat_96_thin)
LV_FONT_DECLARE(lv_font_montserrat_76_thin)
/* 116 px Bold/Regular, same glyph range: the indoor temperature of a 6x3 or
 * 6x4 thermostat block on the Toon 2 dim screen. */
LV_FONT_DECLARE(lv_font_montserrat_116_bold)
LV_FONT_DECLARE(lv_font_montserrat_116_thin)
/* Bold digits at smaller sizes, same glyph range as the 76/96/116 px readout fonts:
 * the room temperature of the thermostat tiles, so it matches the dim screen. */
LV_FONT_DECLARE(lv_font_montserrat_24_bold)
LV_FONT_DECLARE(lv_font_montserrat_28_bold)
LV_FONT_DECLARE(lv_font_montserrat_32_bold)
LV_FONT_DECLARE(lv_font_montserrat_40_bold)
LV_FONT_DECLARE(lv_font_montserrat_48_bold)
LV_FONT_DECLARE(lv_font_montserrat_56_bold)
LV_FONT_DECLARE(lv_font_montserrat_64_bold)
/* only the degree sign and the C: the small unit next to the dim temperature */
LV_FONT_DECLARE(lv_font_montserrat_56_unit)
/* 12/16/18 px Montserrat with equally wide digits (tabular figures): times in a
 * column line up. Only space, '-', 0-9 and ':'; other characters fall back to
 * the normal font of that size. Made with scripts/font_tabular_digits.py. */
LV_FONT_DECLARE(lv_font_montserrat_12_tnum)
LV_FONT_DECLARE(lv_font_montserrat_16_tnum)
LV_FONT_DECLARE(lv_font_montserrat_18_tnum)
/* The tabular twin of a Montserrat font (12, 16, 18 px), else the font itself. */
static inline const lv_font_t * disp_font_tnum(const lv_font_t * f) {
    if (f == &lv_font_montserrat_12) return &lv_font_montserrat_12_tnum;
    if (f == &lv_font_montserrat_16) return &lv_font_montserrat_16_tnum;
    if (f == &lv_font_montserrat_18) return &lv_font_montserrat_18_tnum;
    return f;
}
LV_FONT_DECLARE(lv_font_montserrat_72_unit)
/* 16 and 18 px Montserrat Bold (ASCII, degree, superscript 3, bullet, euro and the Western accents as in lvgl-0008): the **bold** title of a point in the
 * release notes. Made with lv_font_conv 1.5.2 from Montserrat-Bold.ttf (OFL). */
LV_FONT_DECLARE(lv_font_montserrat_16_bold)
LV_FONT_DECLARE(lv_font_montserrat_18_bold)
/* The bold twin of a 16 or 18 px Montserrat font, else the font itself. */
static inline const lv_font_t * disp_font_bold(const lv_font_t * f) {
    if (f == &lv_font_montserrat_16) return &lv_font_montserrat_16_bold;
    if (f == &lv_font_montserrat_18) return &lv_font_montserrat_18_bold;
    return f;
}
static inline const lv_font_t * disp_font(int design_px) {
    int px = (design_px * DISP_HOR) / DESIGN_HOR;
    if (px >= 80) return &lv_font_montserrat_96_custom;
    /* SF(96) on Toon 1 (75 px): the 96 px readout font is Montserrat Bold,
     * so its scaled stand-in must be Bold too — the regular 64 px font made
     * the Toon 1 dim clock/temperature visibly thinner than on Toon 2. */
    if (px >= 70) return &lv_font_montserrat_76_bold;
    if (px >= 56) return &lv_font_montserrat_64_custom;
    if (px >= 42) return &lv_font_montserrat_48;
    if (px >= 32) return &lv_font_montserrat_36;
    if (px >= 26) return &lv_font_montserrat_28;
    if (px >= 23) return &lv_font_montserrat_24;
    if (px >= 21) return &lv_font_montserrat_22;
    if (px >= 19) return &lv_font_montserrat_20;
    if (px >= 16) return &lv_font_montserrat_18;
    /* Toon 1 (scaled panel): a 12/14/16/18 ladder, so body text stays readable
     * (14 px) and labels get their own step (16 px). Design sizes 13..15 -> 14,
     * 16..20 -> 16, 21..24 -> 18; 11..12 stay 12. Toon 2 (1:1) is unchanged. */
    if (DISP_HOR < DESIGN_HOR) {
        if (px >= 12) return &lv_font_montserrat_16;
        if (px >= 10) return &lv_font_montserrat_14;
    }
    if (px >= 13) return &lv_font_montserrat_14;
    return &lv_font_montserrat_12;
}
#define SF(px) disp_font(px)

/* Width of the widest two-digit number "00".."99" in font f. Montserrat digits
 * are not all the same width ("4" is wider than "8"), so a fixed-width clock
 * label sized for "88" cut off "48" by a pixel or two. */
static inline int disp_width_2digits(const lv_font_t * f) {
    int wmax = 0;
    char t[3] = { 0, 0, 0 };
    for (int a = 0; a <= 9; a++)
        for (int b = 0; b <= 9; b++) {
            t[0] = (char)('0' + a); t[1] = (char)('0' + b);
            int wv = lv_txt_get_width(t, 2, f, 0, LV_TEXT_FLAG_NONE);
            if (wv > wmax) wmax = wv;
        }
    return wmax;
}

#endif /* DISPLAY_H */
