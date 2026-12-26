#ifndef TOON_THEME_H
#define TOON_THEME_H

#include <stdint.h>
#include "settings.h"
#include "ui_style.h"

/* Colour themes for every screen (settings.ui_theme, chosen in Settings → Weergave → Scherm,
 * settings_display.c).
 *
 *   UI_THEME_BLUE      the classic FreeToon dark blue (default)
 *   UI_THEME_LIGHT     light tiles (settings.home_light_mode == 1)
 *   UI_THEME_DARK      graphite on near-black: calm at night, most contrast
 *   UI_THEME_COLORFUL  deep purple background, every home tile in its own colour
 *
 * Code that only knows light/dark keeps reading settings.home_light_mode (1 only for
 * Licht), so the three dark themes share those values and only differ in the
 * THEME_* tokens below. The tokens are a table lookup: cheaper than the old
 * ternaries and the same call sites. */

enum {
    UI_THEME_BLUE     = 0,
    UI_THEME_LIGHT    = 1,
    UI_THEME_DARK     = 2,
    UI_THEME_COLORFUL = 3,
    UI_THEME_COUNT    = 4
};

typedef struct {
    uint32_t bg, card_bg, row_bg, row_bg_alt, btn_bg, btn_accent;
    uint32_t text_hi, text_dim, text_muted, border, warn_orange, accent_blue, off;
} theme_palette_t;

static const theme_palette_t THEME_PALETTES[UI_THEME_COUNT] = {
    /* Blauw: unchanged from before the theme choice */
    { 0x0f1a2a, 0x1a2a44, 0x1f3050, 0x152033, 0x223344, 0x335577,
      0xffffff, 0x88aabb, 0x556677, 0x335577, 0xffcc44, 0x44aaff, 0x3a4658 },
    /* Licht: unchanged */
    { 0xe4eaf2, 0xffffff, 0xf0f4f8, 0xe8eef5, 0xd0d8e2, 0xccdaea,
      0x1e2838, 0x687c94, 0x8898aa, 0xc8d4e2, 0xd97706, 0x1d4ed8, 0xd0d8e2 },
    /* Donker: neutral graphite, no blue cast, bright accent */
    { 0x08090b, 0x17181c, 0x1f2025, 0x131418, 0x26282e, 0x3b3f4a,
      0xf4f5f7, 0x9da1ab, 0x5e626c, 0x30333a, 0xffb340, 0x3d9bff, 0x34363d },
    /* Kleurrijk: deep indigo base, lilac text, pink accent */
    { 0x150f33, 0x2a1f5c, 0x31246a, 0x221a4c, 0x3a2b78, 0x7a45e0,
      0xffffff, 0xd2c4ff, 0x8a7cc0, 0x5b48b0, 0xffc53d, 0xff5fb0, 0x3d3270 },
};

static inline int theme_index(void) {
    if (settings.home_light_mode) return UI_THEME_LIGHT;     /* plugins may still flip only this */
    int t = settings.ui_theme;
    return (t == UI_THEME_DARK || t == UI_THEME_COLORFUL) ? t : UI_THEME_BLUE;
}
static inline const theme_palette_t * theme_pal(void) { return &THEME_PALETTES[theme_index()]; }
static inline int theme_is_colorful(void) { return theme_index() == UI_THEME_COLORFUL; }

/* Key for screens that cache themselves (scr_light_mode == THEME_KEY): changes
 * on every theme switch, not only on light/dark. */
#define THEME_KEY         (theme_index())

#define THEME_BG          (theme_pal()->bg)
#define THEME_CARD_BG     (theme_pal()->card_bg)
#define THEME_ROW_BG      (theme_pal()->row_bg)
#define THEME_ROW_BG_ALT  (theme_pal()->row_bg_alt)
#define THEME_BTN_BG      (theme_pal()->btn_bg)
#define THEME_BTN_ACCENT  (theme_pal()->btn_accent)
#define THEME_TEXT_HI     (theme_pal()->text_hi)
#define THEME_TEXT_DIM    (theme_pal()->text_dim)
#define THEME_TEXT_MUTED  (theme_pal()->text_muted)
#define THEME_BORDER      (theme_pal()->border)
#define THEME_WARN_ORANGE (theme_pal()->warn_orange)
#define THEME_ACCENT_BLUE (theme_pal()->accent_blue)
#define THEME_OFF         (theme_pal()->off)

/* a*(1-t) + b*t per channel, t in 0..255 */
static inline uint32_t theme_mix(uint32_t a, uint32_t b, unsigned t) {
    uint32_t r = (((a >> 16) & 0xff) * (255 - t) + ((b >> 16) & 0xff) * t) / 255;
    uint32_t g = (((a >>  8) & 0xff) * (255 - t) + ((b >>  8) & 0xff) * t) / 255;
    uint32_t bl = (( a        & 0xff) * (255 - t) + ( b        & 0xff) * t) / 255;
    return (r << 16) | (g << 8) | bl;
}

/* A colour the user picked (settings.temp_color, wx_temp_color: 0 = standard, else 0x1000000 | RGB),
 * or the standard one. */
static inline uint32_t theme_pick(int chosen, uint32_t standard) {
    return chosen ? (uint32_t)chosen & 0xffffffu : standard;
}

/* Text on a button with a fixed colour (such as UI_FORM_BTN_SEC): the theme's own text colour, except
 * that the light theme's dark text on a dark button becomes white (it could not be read on the
 * dark-blue helper buttons). The dark themes are left as they were. */
static inline unsigned theme_luma(uint32_t c) {
    return (((c >> 16) & 0xff) * 299 + ((c >> 8) & 0xff) * 587 + (c & 0xff) * 114) / 1000;
}
static inline uint32_t theme_text_on(uint32_t bg) {
    return (theme_luma(THEME_TEXT_HI) < 128 && theme_luma(bg) < 128) ? 0xffffff : THEME_TEXT_HI;
}

/* Kleurrijk: a home tile is filled with its own accent colour, darkened enough for
 * white text (top) and a little deeper at the bottom (vertical gradient); it is
 * mixed towards 0x150f33, the Kleurrijk background. The other themes return
 * the plain card colour for both. */
static inline uint32_t theme_tile_bg(uint32_t accent) {
    return theme_is_colorful() ? theme_mix(accent, 0x150f33, 95) : THEME_CARD_BG;
}
static inline uint32_t theme_tile_bg_bottom(uint32_t accent) {
    return theme_is_colorful() ? theme_mix(accent, 0x150f33, 160) : THEME_CARD_BG;
}
/* Tile title: the accent, lightened, in Kleurrijk; the normal dim text elsewhere. */
static inline uint32_t theme_tile_title(uint32_t accent) {
    return theme_is_colorful() ? theme_mix(accent, 0xffffff, 190) : THEME_TEXT_DIM;
}

#endif /* TOON_THEME_H */
