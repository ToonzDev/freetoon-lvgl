/* tile_clock.c - see tile_clock.h. Moved out of screen_home.c (#104, step 2); the time scales with the tile. */
#include "tile_clock.h"
#include "layout.h"
#include "display.h"
#include "theme.h"
#include "ui_lazy.h"
#include "i18n.h"
#include <stddef.h>
#include <string.h>
#include <time.h>

static lv_obj_t * lbl_t_clock_h = NULL;
static lv_obj_t * lbl_t_clock_colon = NULL;   /* the ":" between hours and minutes (static) */
static lv_obj_t * lbl_t_clock_m = NULL;
static lv_obj_t * lbl_t_date;
static lv_obj_t * clk_row_obj = NULL;
static int clk_inner_w = 0, clk_inner_h = 0;   /* room inside the tile card (0 = not known yet) */

/* All inputs that can change the date or its layout. Keeping the whole tm
 * avoids collisions in a hand-packed integer key, especially at New Year. */
typedef struct {
    struct tm tm;
    int w, h, language, thin;
} clk_layout_key_t;
static clk_layout_key_t clk_last_key;
static int clk_key_valid = 0;
static int clk_date_mode = 0;                  /* 0 none, 1 short ("wo 30 dec"), 2 long ("Woensdag 30 december") */

/* Fonts for the time, big to small; the tile picks the biggest one that fits. The same
 * ladder as the room temperature of the thermostat tile (th_temp_ladder() in screen_home.c),
 * so the clock and the temperature next to it match: all Bold, so every size has the same
 * weight; Regular when "Dunne letters" is on (settings.dim_thin_font). */
static const lv_font_t * const CLK_BOLD[] = {
    &lv_font_montserrat_116_bold, &lv_font_montserrat_96_custom, &lv_font_montserrat_76_bold,
    &lv_font_montserrat_64_bold, &lv_font_montserrat_56_bold, &lv_font_montserrat_48_bold,
    &lv_font_montserrat_40_bold, &lv_font_montserrat_32_bold, &lv_font_montserrat_28_bold,
    &lv_font_montserrat_24_bold,
};
static const lv_font_t * const CLK_THIN[] = {
    &lv_font_montserrat_116_thin, &lv_font_montserrat_96_thin, &lv_font_montserrat_76_thin,
    &lv_font_montserrat_64_custom, &lv_font_montserrat_48, &lv_font_montserrat_36,
    &lv_font_montserrat_28, &lv_font_montserrat_24, &lv_font_montserrat_22,
    &lv_font_montserrat_20, &lv_font_montserrat_18,
};
static const lv_font_t * const * clk_fonts(int * n) {
    if (settings.dim_thin_font) { *n = (int)(sizeof CLK_THIN / sizeof CLK_THIN[0]); return CLK_THIN; }
    *n = (int)(sizeof CLK_BOLD / sizeof CLK_BOLD[0]);
    return CLK_BOLD;
}

static int clk_time_w(const lv_font_t * f) {
    /* Two fixed-width hour/minute labels and two column gaps. The colon's
     * own width is set to its glyph width in clock_relayout(). */
    return 2 * disp_width_2digits(f) + lv_font_get_glyph_width(f, ':', 0) + (DISP_VER < 600 ? 2 : 4);
}

/* LVGL measures and clips a label by the font's complete line height. Keep
 * the row and labels at that height too, otherwise the text and the date
 * overlap even when the visible digits themselves would fit. */
static int clk_time_h(const lv_font_t * f) { return lv_font_get_line_height(f); }

static int clk_txt_w(const char * t, const lv_font_t * f) {
    return (int)lv_txt_get_width(t, (uint32_t)strlen(t), f, 0, LV_TEXT_FLAG_NONE);
}

static clk_layout_key_t clk_key_make(const struct tm * tm) {
    clk_layout_key_t key;
    key.tm = *tm;
    key.w = clk_inner_w;
    key.h = clk_inner_h;
    key.language = settings.language;
    key.thin = settings.dim_thin_font;
    return key;
}

static int clk_key_equal(clk_layout_key_t a, clk_layout_key_t b) {
    return a.w == b.w && a.h == b.h && a.language == b.language && a.thin == b.thin &&
           a.tm.tm_year == b.tm.tm_year && a.tm.tm_yday == b.tm.tm_yday &&
           a.tm.tm_mon == b.tm.tm_mon && a.tm.tm_mday == b.tm.tm_mday &&
           a.tm.tm_wday == b.tm.tm_wday;
}

static void clock_card_style(lv_obj_t * tile_clock) {
    ui_obj_set_style_bg_color(tile_clock, lv_color_hex(theme_tile_bg(0x5b6cff)), 0);
    if (theme_is_colorful()) {   /* clock: indigo in Kleurrijk */
        lv_obj_set_style_bg_grad_color(tile_clock, lv_color_hex(theme_tile_bg_bottom(0x5b6cff)), 0);
        lv_obj_set_style_bg_grad_dir(tile_clock, LV_GRAD_DIR_VER, 0);
    }
    ui_obj_set_style_border_width(tile_clock, 0, 0);
    lv_obj_set_style_radius(tile_clock, 18, 0);
    lv_obj_set_style_pad_all(tile_clock, 8, 0);
    ui_obj_clear_flag(tile_clock, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(tile_clock, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(tile_clock, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(tile_clock, (DISP_VER < 600 ? 2 : 4), 0);
}

/* Choose the time font and the date text for the tile. A line for the date under the time is
 * kept free first, so a wide tile does not pick a time so tall that the date no longer fits.
 * That line is only kept when the date fits the width (written out "Woensdag 30 december",
 * else short "wo 30 dec"); if neither does, the time gets the whole height. Then the biggest
 * font whose time fits the width and the height that is left. */
static void clock_relayout(const struct tm * tm) {
    if (!lbl_t_clock_h || !lbl_t_date || clk_inner_w <= 0) return;
    const lv_font_t * df = SF(22);
    int gap = (DISP_VER < 600 ? 2 : 4);
    int dh = lv_font_get_line_height(df);
    char lg[48], sh[48];
    i18n_date_long(lg, sizeof(lg), tm);
    i18n_date_short(sh, sizeof(sh), tm);
    int want = clk_txt_w(lg, df) <= clk_inner_w ? 2 : clk_txt_w(sh, df) <= clk_inner_w ? 1 : 0;
    int time_h = want ? clk_inner_h - gap - dh : clk_inner_h;
    int nf;
    const lv_font_t * const * fonts = clk_fonts(&nf);
    int best = nf - 1;
    for (int i = 0; i < nf; i++) {
        if (clk_time_w(fonts[i]) <= clk_inner_w && clk_time_h(fonts[i]) <= time_h) { best = i; break; }
    }
    const lv_font_t * f = fonts[best];
    /* even the smallest time may leave no line for the date on a very low tile */
    clk_date_mode = (want && clk_inner_h - clk_time_h(f) - gap >= dh) ? want : 0;
    ui_obj_set_style_text_font(lbl_t_clock_h, f, 0);
    ui_obj_set_style_text_font(lbl_t_clock_colon, f, 0);
    ui_obj_set_style_text_font(lbl_t_clock_m, f, 0);
    int wd = disp_width_2digits(f);
    lv_obj_set_width(lbl_t_clock_h, wd);
    lv_obj_set_width(lbl_t_clock_m, wd);
    /* Keep the row and all three labels at the same full line height. */
    int dgh = clk_time_h(f);
    lv_label_set_long_mode(lbl_t_clock_colon, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(lbl_t_clock_colon, lv_font_get_glyph_width(f, ':', 0));
    lv_obj_set_height(lbl_t_clock_h, dgh);
    lv_obj_set_height(lbl_t_clock_colon, dgh);
    lv_obj_set_height(lbl_t_clock_m, dgh);
    if (clk_row_obj) lv_obj_set_height(clk_row_obj, dgh);
    lv_obj_set_width(lbl_t_date, clk_inner_w);
    lv_label_set_long_mode(lbl_t_date, LV_LABEL_LONG_CLIP);
    if (clk_date_mode) ui_obj_clear_flag(lbl_t_date, LV_OBJ_FLAG_HIDDEN);
    else ui_obj_add_flag(lbl_t_date, LV_OBJ_FLAG_HIDDEN);
    ui_label_set_text(lbl_t_date, clk_date_mode == 2 ? lg : clk_date_mode == 1 ? sh : "");
}

static void clock_fill(lv_obj_t * tile_clock) {
    /* Clock row: Hours : Minutes centered horizontally */
    lv_obj_t * clk_row = lv_obj_create(tile_clock);
    clk_row_obj = clk_row;
    lv_obj_set_size(clk_row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    ui_obj_set_style_bg_opa(clk_row, LV_OPA_TRANSP, 0);
    ui_obj_set_style_border_width(clk_row, 0, 0);
    lv_obj_set_style_pad_all(clk_row, 0, 0);
    lv_obj_set_style_pad_column(clk_row, (DISP_VER < 600 ? 1 : 2), 0);
    ui_obj_clear_flag(clk_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(clk_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(clk_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    const lv_font_t * font_clock = SF(64);

    lbl_t_clock_h = lv_label_create(clk_row);
    ui_obj_set_style_text_color(lbl_t_clock_h, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_t_clock_h, font_clock, 0);
    ui_label_set_text(lbl_t_clock_h, "--");

    lbl_t_clock_colon = lv_label_create(clk_row);
    ui_obj_set_style_text_color(lbl_t_clock_colon, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_t_clock_colon, font_clock, 0);
    ui_label_set_text(lbl_t_clock_colon, ":");

    lbl_t_clock_m = lv_label_create(clk_row);
    ui_obj_set_style_text_color(lbl_t_clock_m, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_t_clock_m, font_clock, 0);
    ui_label_set_text(lbl_t_clock_m, "--");

    /* The colon is the centre of the clock: hours and minutes get the same
     * fixed width (the widest two digits), the hours right-aligned and the minutes left-aligned
     * against it. Before, the row was centred as a whole, so 11:11 and 20:00
     * put the colon in different places. */
    {
        int wd = disp_width_2digits(font_clock);   /* widest "00".."99", not "88" */
        lv_label_set_long_mode(lbl_t_clock_h, LV_LABEL_LONG_CLIP);
        lv_label_set_long_mode(lbl_t_clock_m, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(lbl_t_clock_h, wd);
        lv_obj_set_width(lbl_t_clock_m, wd);
        lv_obj_set_style_text_align(lbl_t_clock_h, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_style_text_align(lbl_t_clock_m, LV_TEXT_ALIGN_LEFT, 0);
    }

    /* Date label centered horizontally */
    lbl_t_date = lv_label_create(tile_clock);
    ui_obj_set_style_text_color(lbl_t_date, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_t_date, SF(22), 0);
    lv_obj_set_style_text_align(lbl_t_date, LV_TEXT_ALIGN_CENTER, 0);
    ui_label_set_text(lbl_t_date, "");
}

lv_obj_t * ck_tile_build(lv_obj_t * parent) {
    /* --- Clock / Date tile (LT_CLOCK) --- */
    lv_obj_t * tile_clock = lv_obj_create(parent);
    int tile_w = 330, tile_h = 140;
    lv_obj_set_size(tile_clock, tile_w, tile_h);
    lv_obj_set_pos(tile_clock, 20, 20);
    const layout_tile_t * Lc = layout_find(LT_CLOCK);
    if (Lc && Lc->visible) {
        int x, y, w, h;
        layout_cell_px(Lc->col, Lc->row, Lc->w, Lc->h, &x, &y, &w, &h);
        x += 4; y += 4; w -= 8; h -= 8;     /* inter-tile margin */
        lv_obj_set_pos(tile_clock, x, y);
        lv_obj_set_size(tile_clock, w, h);
        tile_w = w; tile_h = h;
    } else {
        /* hidden, or not in the layout at all (e.g. replaced by a Klok
         * Studio tile): don't leave it at its fixed default spot */
        ui_obj_add_flag(tile_clock, LV_OBJ_FLAG_HIDDEN);
    }
    clock_card_style(tile_clock);
    clock_fill(tile_clock);
    clk_inner_w = tile_w - 16;    /* the card has 8 px padding all round */
    clk_inner_h = tile_h - 16;
    clk_key_valid = 0;
    clk_date_mode = 0;
    return tile_clock;
}

void ck_tile_update(void) {
    /* Clock on clock tile */
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (lbl_t_clock_h && lbl_t_clock_m) {
        char ch[8], cm[8];
        strftime(ch, sizeof(ch), "%H", &tm);
        strftime(cm, sizeof(cm), "%M", &tm);
        ui_label_set_text(lbl_t_clock_h, ch);
        ui_label_set_text(lbl_t_clock_m, cm);
    }
    if (lbl_t_date) {
        /* Redo the layout only when the date, language, or tile size changes.
         * The date is localised here: strftime is C-locale, always English. */
        clk_layout_key_t key = clk_key_make(&tm);
        if (!clk_key_valid || !clk_key_equal(key, clk_last_key)) {
            clk_last_key = key;
            clk_key_valid = 1;
            clock_relayout(&tm);
        }
    }
}

/* A preview of the tile for the "Tegel toevoegen" window (tile_preview.c): the card at w x h px with the time and the
 * date; leaves the home tile's labels alone. */
lv_obj_t * ck_tile_preview(lv_obj_t * parent, int w, int h) {
    lv_obj_t * s_h = lbl_t_clock_h, * s_colon = lbl_t_clock_colon, * s_m = lbl_t_clock_m, * s_date = lbl_t_date;
    lv_obj_t * s_row = clk_row_obj;
    int s_w = clk_inner_w, s_ih = clk_inner_h, s_mode = clk_date_mode, s_key_valid = clk_key_valid;
    clk_layout_key_t s_key = clk_last_key;
    lv_obj_t * card = lv_obj_create(parent);
    lv_obj_set_size(card, w, h);
    clock_card_style(card);
    clock_fill(card);
    clk_inner_w = w - 16; clk_inner_h = h - 16; clk_key_valid = 0;
    ck_tile_update();
    lbl_t_clock_h = s_h; lbl_t_clock_colon = s_colon; lbl_t_clock_m = s_m; lbl_t_date = s_date;
    clk_row_obj = s_row; clk_inner_w = s_w; clk_inner_h = s_ih; clk_last_key = s_key;
    clk_key_valid = s_key_valid; clk_date_mode = s_mode;
    return card;
}

void ck_tile_forget(void) {
    lbl_t_clock_h = NULL;
    lbl_t_clock_colon = NULL;
    lbl_t_clock_m = NULL;
    lbl_t_date = NULL;
    clk_row_obj = NULL;
    clk_inner_w = clk_inner_h = 0;
    clk_key_valid = 0;
    clk_date_mode = 0;
}
