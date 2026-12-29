/* tile_sonos.c - see tile_sonos.h. Moved unchanged out of screen_home.c (#104, step 2). */
#include "tile_sonos.h"
#include "home_internal.h"   /* fit_font */
#include "display.h"
#include "theme.h"
#include "ui_lazy.h"
#include "tile_slots.h"
#include "plugin_loader.h"
#include "i18n.h"
#include <stddef.h>

static lv_obj_t * lbl_lt_sonos_main = NULL;
static lv_obj_t * lbl_lt_sonos_sub = NULL;

void so_tile_tap(lv_event_t * e) {
    (void)e;
    const integration_meta_t * m = tile_slots_integration_by_id("sonos");
    if (m) plugin_screen_open(m);
}

void so_tile_build(lv_obj_t * tile) {
    lv_obj_update_layout(tile);
    int ch = lv_obj_get_content_height(tile);
    lbl_lt_sonos_main = lv_label_create(tile);
    ui_obj_set_style_text_color(lbl_lt_sonos_main, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_lt_sonos_main, SF(22), 0);
    lv_label_set_long_mode(lbl_lt_sonos_main, LV_LABEL_LONG_DOT);
    lv_obj_set_width(lbl_lt_sonos_main, LV_PCT(90));
    int mh = lv_font_get_line_height(SF(22));
    lv_obj_set_height(lbl_lt_sonos_main, mh);          /* one line: a long text is cut with "...", not wrapped */
    /* centred a little above the middle, but never up into the title (it is at y 14, one line of SF(18)) */
    int under_title = 14 + lv_font_get_line_height(SF(18)) + 2 + mh / 2 - ch / 2;
    ui_obj_align(lbl_lt_sonos_main, LV_ALIGN_CENTER, 0, under_title > -8 ? under_title : -8);
    ui_label_set_text(lbl_lt_sonos_main, "Sonos...");

    lbl_lt_sonos_sub = lv_label_create(tile);
    ui_obj_set_style_text_color(lbl_lt_sonos_sub, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_lt_sonos_sub, SF(16), 0);
    lv_label_set_long_mode(lbl_lt_sonos_sub, LV_LABEL_LONG_DOT);
    lv_obj_set_width(lbl_lt_sonos_sub, LV_PCT(90));
    ui_obj_align(lbl_lt_sonos_sub, LV_ALIGN_BOTTOM_MID, 0, -8);
    ui_label_set_text(lbl_lt_sonos_sub, "");
}

/* The main line in the largest font in which it fits the tile (a long text is cut with "..." only below the smallest). */
static void so_main_set(const char * txt) {
    fit_font_sf(lbl_lt_sonos_main, txt, lv_obj_get_width(lbl_lt_sonos_main), 22);
    ui_label_set_text(lbl_lt_sonos_main, txt);
}

void so_tile_update(void) {
    if (!lbl_lt_sonos_main) return;
    const integration_meta_t * m = tile_slots_integration_by_id("sonos");
    if (m) {
        const char * v = (const char *)m->latest_value;
        const char * s = (const char *)m->latest_subtitle;
        so_main_set(v && v[0] ? v : "Sonos...");
        if (s && s[0]) ui_label_set_text(lbl_lt_sonos_sub, s);
        else           ui_label_set_text(lbl_lt_sonos_sub, "");
    } else {
        so_main_set(tr("Geen Sonos", "No Sonos"));
        ui_label_set_text(lbl_lt_sonos_sub, "");
    }
}

/* A preview of the tile for the "Tegel toevoegen" window (tile_preview.c); leaves the home tile's widgets alone. */
void so_tile_preview(lv_obj_t * t) {
    lv_obj_t * s_main = lbl_lt_sonos_main, * s_sub = lbl_lt_sonos_sub;
    so_tile_build(t);
    lv_obj_update_layout(t);                   /* the label widths are known before the text is fitted */
    so_tile_update();
    lbl_lt_sonos_main = s_main; lbl_lt_sonos_sub = s_sub;
}

void so_tile_forget(void) {
    lbl_lt_sonos_main = NULL;
    lbl_lt_sonos_sub = NULL;
}
