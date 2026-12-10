#ifndef UI_STYLE_H
#define UI_STYLE_H

/* UI tokens (docs/ui-polish/STYLEGUIDE.md). New code uses these instead of raw numbers and
 * raw colours. Colours that depend on light/dark mode read settings.home_light_mode when
 * evaluated, like theme.h (so include "settings.h" first; theme.h does).
 * Header-only: no pixel and no behaviour change by itself. */

#include "settings.h"
#include "display.h"

/* Spacing scale in design pixels (1024x600): scaled to the device. Use only these. */
#define SP_XS  SX(4)    /* inside a chip, between icon and text */
#define SP_S   SX(8)    /* between buttons, list gap */
#define SP_M   SX(12)   /* card padding, side margin */
#define SP_L   SX(16)   /* between groups */
#define SP_XL  SX(24)   /* title indent, between sections */

/* Corner radius, design pixels. */
#define RAD_CARD  SX(12)   /* cards, buttons, close button */
#define RAD_CHIP  SX(8)    /* chips, small buttons */

/* Type roles: design size, mapped to the real font by SF(). */
#define UI_FONT_CAPTION   SF(12)
#define UI_FONT_BODY      SF(14)
#define UI_FONT_LABEL     SF(18)
#define UI_FONT_TITLE     SF(22)
#define UI_FONT_HEADLINE  SF(28)

/* Status colours (dark twin first reads as the muted fill, light twin as the strong one).
 * UI_OK / UI_BAD / UI_AMBER: bright, for text and icons.
 * UI_OK_BG / UI_BAD_BG: darker, for filled buttons and pills.
 * UI_OFFLINE: grey for unreachable devices. */
#define UI_OK       (settings.home_light_mode ? 0x16a34a : 0x36c46b)
#define UI_BAD      (settings.home_light_mode ? 0xdc2626 : 0xd4574f)
#define UI_AMBER    (settings.home_light_mode ? 0xd97706 : 0xd9a23a)
#define UI_OK_BG    (settings.home_light_mode ? 0x16a34a : 0x2e6e3a)
#define UI_BAD_BG   (settings.home_light_mode ? 0xdc2626 : 0x6e3a3a)
#define UI_OFFLINE  (settings.home_light_mode ? 0x94a3b8 : 0x6e6e6e)
#define UI_AMBER_BG (settings.home_light_mode ? 0xd97706 : 0x6a5424)   /* busy button */

/* Tile accents: the same colour on the home tile, in the layout editor and on the tile's page. */
#define UI_TILE_LIGHTS  0xddaa44   /* Verlichting */
#define UI_TILE_FLOWS   0xc062d8   /* Homey flows */
/* The hot-water tap and the radiator flame/burner red (not mode dependent). */
#define UI_FLAME        0xff5544

#endif /* UI_STYLE_H */
