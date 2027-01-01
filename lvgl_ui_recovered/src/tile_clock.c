/* tile_clock.c - see tile_clock.h. Moved unchanged out of screen_home.c (#104, step 2). */
#include "tile_clock.h"
#include "layout.h"
#include "display.h"
#include "theme.h"
#include "ui_lazy.h"
#include "i18n.h"
#include <stddef.h>
#include <time.h>

static lv_obj_t * lbl_t_clock_h = NULL;
static lv_obj_t * lbl_t_clock_colon = NULL;   /* the ":" between hours and minutes (static) */
static lv_obj_t * lbl_t_clock_m = NULL;
static lv_obj_t * lbl_t_date;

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

static void clock_fill(lv_obj_t * tile_clock) {
    /* Clock row: Hours : Minutes centered horizontally */
    lv_obj_t * clk_row = lv_obj_create(tile_clock);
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
    lv_obj_set_size(tile_clock, 330, 140);
    lv_obj_set_pos(tile_clock, 20, 20);
    const layout_tile_t * Lc = layout_find(LT_CLOCK);
    if (Lc && Lc->visible) {
        int x, y, w, h;
        layout_cell_px(Lc->col, Lc->row, Lc->w, Lc->h, &x, &y, &w, &h);
        x += 4; y += 4; w -= 8; h -= 8;     /* inter-tile margin */
        lv_obj_set_pos(tile_clock, x, y);
        lv_obj_set_size(tile_clock, w, h);
    } else {
        /* hidden, or not in the layout at all (e.g. replaced by a Klok
         * Studio tile): don't leave it at its fixed default spot */
        ui_obj_add_flag(tile_clock, LV_OBJ_FLAG_HIDDEN);
    }
    clock_card_style(tile_clock);
    clock_fill(tile_clock);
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
        char dt[48];
        i18n_date_short(dt, sizeof(dt), &tm);   /* localised — strftime is C-locale (always English) */
        ui_label_set_text(lbl_t_date, dt);
    }
}

/* A preview of the tile for the "Tegel toevoegen" window (tile_preview.c): the card at w x h px with the time and the
 * date; leaves the home tile's labels alone. */
lv_obj_t * ck_tile_preview(lv_obj_t * parent, int w, int h) {
    lv_obj_t * s_h = lbl_t_clock_h, * s_colon = lbl_t_clock_colon, * s_m = lbl_t_clock_m, * s_date = lbl_t_date;
    lv_obj_t * card = lv_obj_create(parent);
    lv_obj_set_size(card, w, h);
    clock_card_style(card);
    clock_fill(card);
    ck_tile_update();
    lbl_t_clock_h = s_h; lbl_t_clock_colon = s_colon; lbl_t_clock_m = s_m; lbl_t_date = s_date;
    return card;
}

void ck_tile_forget(void) {
    lbl_t_clock_h = NULL;
    lbl_t_clock_colon = NULL;
    lbl_t_clock_m = NULL;
    lbl_t_date = NULL;
}
