/*******************************************************************************
 * Size: 12 px
 * Bpp: 4
 * Opts: --bpp 4 --size 12 --font Montserrat-Medium-tnum.ttf -r 0x20,0x2D,0x30-0x3A --format lvgl --no-compress --no-prefilter --lv-font-name lv_font_montserrat_12_tnum -o lv_font_montserrat_12_tnum.c
 * Montserrat-Medium-tnum.ttf = lvgl/scripts/built_in_font/Montserrat-Medium.ttf with
 * tabular digits (scripts/font_tabular_digits.py); lv_font_conv 1.5.3. Fallback set by hand.
 ******************************************************************************/

#ifdef LV_LVGL_H_INCLUDE_SIMPLE
#include "lvgl.h"
#else
#include "lvgl/lvgl.h"
#endif

#ifndef LV_FONT_MONTSERRAT_12_TNUM
#define LV_FONT_MONTSERRAT_12_TNUM 1
#endif

#if LV_FONT_MONTSERRAT_12_TNUM

/*-----------------
 *    BITMAPS
 *----------------*/

/*Store the image of the glyphs*/
static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {
    /* U+0020 " " */

    /* U+002D "-" */
    0x4f, 0xfd, 0x2, 0x22,

    /* U+0030 "0" */
    0x0, 0x7e, 0xfb, 0x10, 0x7, 0xe5, 0x4b, 0xd0,
    0xe, 0x50, 0x0, 0xe5, 0x2f, 0x0, 0x0, 0xa9,
    0x3f, 0x0, 0x0, 0x8a, 0x2f, 0x0, 0x0, 0xa9,
    0xe, 0x50, 0x0, 0xe5, 0x7, 0xe5, 0x4b, 0xd0,
    0x0, 0x7e, 0xfb, 0x10,

    /* U+0031 "1" */
    0x2f, 0xff, 0x20, 0x0, 0x23, 0xf2, 0x0, 0x0,
    0x1f, 0x20, 0x0, 0x1, 0xf2, 0x0, 0x0, 0x1f,
    0x20, 0x0, 0x1, 0xf2, 0x0, 0x0, 0x1f, 0x20,
    0x0, 0x23, 0xf3, 0x20, 0x4f, 0xff, 0xff, 0x10,

    /* U+0032 "2" */
    0x4, 0xcf, 0xea, 0x10, 0x1e, 0x73, 0x4d, 0xa0,
    0x0, 0x0, 0x5, 0xd0, 0x0, 0x0, 0x8, 0xb0,
    0x0, 0x0, 0x4e, 0x20, 0x0, 0x4, 0xe4, 0x0,
    0x0, 0x5e, 0x30, 0x0, 0x5, 0xf5, 0x22, 0x20,
    0xe, 0xff, 0xff, 0xf4,

    /* U+0033 "3" */
    0xf, 0xff, 0xff, 0xe0, 0x2, 0x22, 0x3e, 0x60,
    0x0, 0x0, 0xb9, 0x0, 0x0, 0x8, 0xd1, 0x0,
    0x0, 0x9, 0xdf, 0x60, 0x0, 0x0, 0x4, 0xf1,
    0x0, 0x0, 0x0, 0xf3, 0x1d, 0x73, 0x3a, 0xe0,
    0x6, 0xcf, 0xfb, 0x20,

    /* U+0034 "4" */
    0x0, 0x0, 0xd7, 0x0, 0x0, 0x7, 0xd0, 0x0,
    0x0, 0x1f, 0x30, 0x0, 0x0, 0xb9, 0x0, 0x0,
    0x4, 0xe1, 0xf, 0x10, 0xd, 0x60, 0xf, 0x10,
    0x5f, 0xff, 0xff, 0xfa, 0x2, 0x22, 0x2f, 0x31,
    0x0, 0x0, 0xf, 0x10,

    /* U+0035 "5" */
    0x3, 0xff, 0xff, 0xc0, 0x5, 0xd2, 0x22, 0x10,
    0x6, 0xb0, 0x0, 0x0, 0x8, 0xff, 0xda, 0x20,
    0x1, 0x22, 0x4b, 0xd0, 0x0, 0x0, 0x0, 0xf3,
    0x0, 0x0, 0x0, 0xf3, 0x1e, 0x83, 0x3a, 0xd0,
    0x5, 0xcf, 0xfb, 0x20,

    /* U+0036 "6" */
    0x0, 0x2a, 0xef, 0xb0, 0x2, 0xe8, 0x32, 0x40,
    0xb, 0x70, 0x0, 0x0, 0xf, 0x5b, 0xec, 0x50,
    0x1f, 0xe5, 0x27, 0xf3, 0xf, 0x80, 0x0, 0xa9,
    0xd, 0x80, 0x0, 0xa8, 0x5, 0xf5, 0x15, 0xf3,
    0x0, 0x6d, 0xfd, 0x50,

    /* U+0037 "7" */
    0x2f, 0xff, 0xff, 0xf9, 0x2f, 0x22, 0x22, 0xe5,
    0x1b, 0x0, 0x5, 0xe0, 0x0, 0x0, 0xd, 0x70,
    0x0, 0x0, 0x4e, 0x0, 0x0, 0x0, 0xb8, 0x0,
    0x0, 0x2, 0xf1, 0x0, 0x0, 0xa, 0x90, 0x0,
    0x0, 0x1f, 0x20, 0x0,

    /* U+0038 "8" */
    0x1, 0xae, 0xfc, 0x40, 0xb, 0xb2, 0x16, 0xf2,
    0xf, 0x30, 0x0, 0xd5, 0xb, 0xa1, 0x5, 0xf2,
    0x3, 0xff, 0xff, 0x90, 0x1e, 0x71, 0x4, 0xe6,
    0x4f, 0x0, 0x0, 0x9a, 0x1f, 0x82, 0x15, 0xe6,
    0x3, 0xbf, 0xfd, 0x70,

    /* U+0039 "9" */
    0x2, 0xbf, 0xea, 0x10, 0xe, 0x91, 0x2a, 0xb0,
    0x2f, 0x0, 0x1, 0xf3, 0xf, 0x70, 0x8, 0xf6,
    0x4, 0xef, 0xfa, 0xb7, 0x0, 0x1, 0x0, 0xd6,
    0x0, 0x0, 0x3, 0xf1, 0x4, 0x42, 0x6e, 0x80,
    0x7, 0xef, 0xd6, 0x0,

    /* U+003A ":" */
    0x4e, 0x2, 0xa0, 0x0, 0x0, 0x0, 0x0, 0x2,
    0xa0, 0x4d, 0x0
};


/*---------------------
 *  GLYPH DESCRIPTION
 *--------------------*/

static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {
    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0} /* id = 0 reserved */,
    {.bitmap_index = 0, .adv_w = 52, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 0, .adv_w = 74, .box_w = 4, .box_h = 2, .ofs_x = 0, .ofs_y = 2},
    {.bitmap_index = 4, .adv_w = 134, .box_w = 8, .box_h = 9, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 40, .adv_w = 134, .box_w = 7, .box_h = 9, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 72, .adv_w = 134, .box_w = 8, .box_h = 9, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 108, .adv_w = 134, .box_w = 8, .box_h = 9, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 144, .adv_w = 134, .box_w = 8, .box_h = 9, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 180, .adv_w = 134, .box_w = 8, .box_h = 9, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 216, .adv_w = 134, .box_w = 8, .box_h = 9, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 252, .adv_w = 134, .box_w = 8, .box_h = 9, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 288, .adv_w = 134, .box_w = 8, .box_h = 9, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 324, .adv_w = 134, .box_w = 8, .box_h = 9, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 360, .adv_w = 44, .box_w = 3, .box_h = 7, .ofs_x = 0, .ofs_y = 0}
};

/*---------------------
 *  CHARACTER MAPPING
 *--------------------*/

static const uint16_t unicode_list_0[] = {
    0x0, 0xd
};

/*Collect the unicode lists and glyph_id offsets*/
static const lv_font_fmt_txt_cmap_t cmaps[] =
{
    {
        .range_start = 32, .range_length = 14, .glyph_id_start = 1,
        .unicode_list = unicode_list_0, .glyph_id_ofs_list = NULL, .list_length = 2, .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY
    },
    {
        .range_start = 48, .range_length = 11, .glyph_id_start = 3,
        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY
    }
};

/*-----------------
 *    KERNING
 *----------------*/


/*Pair left and right glyphs for kerning*/
static const uint8_t kern_pair_glyph_ids[] =
{
    2, 2
};

/* Kerning between the respective left and right glyphs
 * 4.4 format which needs to scaled with `kern_scale`*/
static const int8_t kern_pair_values[] =
{
    1
};

/*Collect the kern pair's data in one place*/
static const lv_font_fmt_txt_kern_pair_t kern_pairs =
{
    .glyph_ids = kern_pair_glyph_ids,
    .values = kern_pair_values,
    .pair_cnt = 1,
    .glyph_ids_size = 0
};

/*--------------------
 *  ALL CUSTOM DATA
 *--------------------*/

#if LVGL_VERSION_MAJOR == 8
/*Store all the custom data of the font*/
static  lv_font_fmt_txt_glyph_cache_t cache;
#endif

#if LVGL_VERSION_MAJOR >= 8
static const lv_font_fmt_txt_dsc_t font_dsc = {
#else
static lv_font_fmt_txt_dsc_t font_dsc = {
#endif
    .glyph_bitmap = glyph_bitmap,
    .glyph_dsc = glyph_dsc,
    .cmaps = cmaps,
    .kern_dsc = &kern_pairs,
    .kern_scale = 16,
    .cmap_num = 2,
    .bpp = 4,
    .kern_classes = 0,
    .bitmap_format = 0,
#if LVGL_VERSION_MAJOR == 8
    .cache = &cache
#endif
};



/*-----------------
 *  PUBLIC FONT
 *----------------*/

/*Initialize a public general font descriptor*/
#if LVGL_VERSION_MAJOR >= 8
const lv_font_t lv_font_montserrat_12_tnum = {
#else
lv_font_t lv_font_montserrat_12_tnum = {
#endif
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,    /*Function pointer to get glyph's data*/
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,    /*Function pointer to get glyph's bitmap*/
    .line_height = 15,         /* set by hand to lv_font_montserrat_12's: only digits are in this */
    .base_line = 3,            /* subset, so lv_font_conv gave 9 / 0 and the rows did not match */
#if !(LVGL_VERSION_MAJOR == 6 && LVGL_VERSION_MINOR == 0)
    .subpx = LV_FONT_SUBPX_NONE,
#endif
#if LV_VERSION_CHECK(7, 4, 0) || LVGL_VERSION_MAJOR >= 8
    .underline_position = -1,
    .underline_thickness = 1,
#endif
    .dsc = &font_dsc,          /*The custom font data. Will be accessed by `get_glyph_bitmap/dsc` */
#if LV_VERSION_CHECK(8, 2, 0) || LVGL_VERSION_MAJOR >= 9
    .fallback = &lv_font_montserrat_12,      /* everything that is not a digit, ':', '-' or space */
#endif
    .user_data = NULL,
};



#endif /*#if LV_FONT_MONTSERRAT_12_TNUM*/

