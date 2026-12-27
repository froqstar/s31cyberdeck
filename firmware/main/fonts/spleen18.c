/*******************************************************************************
 * Size: 18 px
 * Bpp: 1
 * Opts: --font sim/fonts/spleen-8x16.otf --range 0x20-0x7e --size 18 --bpp 1 --format lvgl --lv-font-name font_spleen18 --output firmware/main/fonts/spleen18.c
 ******************************************************************************/

#ifdef LV_LVGL_H_INCLUDE_SIMPLE
#include "lvgl.h"
#else
#include "lvgl/lvgl.h"
#endif

#ifndef FONT_SPLEEN18
#define FONT_SPLEEN18 1
#endif

#if FONT_SPLEEN18

/*-----------------
 *    BITMAPS
 *----------------*/

/*Store the image of the glyphs*/
static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {
    /* U+0020 " " */
    0x0,

    /* U+0021 "!" */
    0xff, 0xff, 0x3c,

    /* U+0022 "\"" */
    0xc7, 0x8f, 0x1e, 0x30,

    /* U+0023 "#" */
    0x6c, 0x6c, 0xff, 0x6c, 0x6c, 0x6c, 0x6c, 0x6c,
    0xff, 0x6c, 0x6c,

    /* U+0024 "$" */
    0x10, 0x7f, 0xd0, 0xd0, 0xd0, 0x7e, 0x12, 0x13,
    0x13, 0x13, 0x13, 0xfe, 0x10,

    /* U+0025 "%" */
    0x7, 0x8f, 0x30, 0x63, 0x6, 0x18, 0x30, 0x47,
    0x8f, 0x0,

    /* U+0026 "&" */
    0x38, 0x66, 0x66, 0x66, 0x38, 0x70, 0xd9, 0xc8,
    0xc6, 0xc6, 0x79,

    /* U+0027 "'" */
    0xff,

    /* U+0028 "(" */
    0xe, 0x20, 0x83, 0x6, 0x18, 0x30, 0x60, 0xc0,
    0x81, 0x83, 0x3, 0x1, 0xc0,

    /* U+0029 ")" */
    0xe0, 0x40, 0x40, 0x60, 0xc0, 0xc1, 0x83, 0x6,
    0x8, 0x30, 0x63, 0x1c, 0x0,

    /* U+002A "*" */
    0x63, 0x11, 0x7, 0x1, 0x8f, 0xf8, 0x60, 0xf8,
    0xc6,

    /* U+002B "+" */
    0x30, 0x63, 0xf9, 0x83, 0x0,

    /* U+002C "," */
    0x6f, 0x0,

    /* U+002D "-" */
    0xfe,

    /* U+002E "." */
    0xf0,

    /* U+002F "/" */
    0x1, 0xc0, 0x70, 0x60, 0x18, 0x6, 0x3, 0x81,
    0x0, 0xc0, 0x30, 0x18, 0x6, 0x3, 0x0, 0xc0,
    0x0,

    /* U+0030 "0" */
    0x7e, 0xc3, 0xc3, 0xc7, 0xdf, 0xfb, 0xe3, 0xc3,
    0xc3, 0xc3, 0x7e,

    /* U+0031 "1" */
    0x30, 0xe3, 0xc5, 0x83, 0x6, 0xc, 0x18, 0x30,
    0x63, 0xf8,

    /* U+0032 "2" */
    0x7e, 0x30, 0x70, 0x1c, 0x7, 0x6, 0x3, 0x81,
    0x1, 0x80, 0x60, 0x30, 0x7f, 0xfc,

    /* U+0033 "3" */
    0x7e, 0xc3, 0x3, 0x3, 0x3e, 0x2, 0x3, 0x3,
    0x3, 0xc3, 0x7e,

    /* U+0034 "4" */
    0xc0, 0xc0, 0xc6, 0xc6, 0xc6, 0xc6, 0xff, 0x6,
    0x6, 0x6, 0x6,

    /* U+0035 "5" */
    0xff, 0xc3, 0xc0, 0xc0, 0xfe, 0x2, 0x3, 0x3,
    0x3, 0xc3, 0x7e,

    /* U+0036 "6" */
    0x7e, 0xc3, 0xc0, 0xc0, 0xfe, 0xc2, 0xc3, 0xc3,
    0xc3, 0xc3, 0x7e,

    /* U+0037 "7" */
    0xff, 0xc3, 0x3, 0x3, 0x6, 0x6, 0x18, 0x30,
    0x30, 0x30, 0x30,

    /* U+0038 "8" */
    0x7e, 0xc3, 0xc3, 0xc3, 0x7e, 0x42, 0xc3, 0xc3,
    0xc3, 0xc3, 0x7e,

    /* U+0039 "9" */
    0x7e, 0xc3, 0xc3, 0xc3, 0xc3, 0x7f, 0x3, 0x3,
    0x3, 0xc3, 0x7e,

    /* U+003A ":" */
    0xf0, 0xf,

    /* U+003B ";" */
    0x6c, 0x0, 0x1b, 0xc0,

    /* U+003C "<" */
    0x6, 0x18, 0xc3, 0xc, 0x18, 0x10, 0x10, 0x30,
    0x18, 0x18,

    /* U+003D "=" */
    0xfe, 0x0, 0x7, 0xf0,

    /* U+003E ">" */
    0xc0, 0xc0, 0xc0, 0x60, 0x60, 0xc1, 0xc, 0x30,
    0xc3, 0x0,

    /* U+003F "?" */
    0x7e, 0xc3, 0x3, 0x6, 0xc, 0x30, 0x30, 0x0,
    0x0, 0x30, 0x30,

    /* U+0040 "@" */
    0x7e, 0xc1, 0xcd, 0xcd, 0xcd, 0xcd, 0xcd, 0xcf,
    0xc0, 0x7e,

    /* U+0041 "A" */
    0x7e, 0xc3, 0xc3, 0xc3, 0xff, 0xc3, 0xc3, 0xc3,
    0xc3, 0xc3, 0xc3,

    /* U+0042 "B" */
    0xfe, 0xc3, 0xc3, 0xc3, 0xfe, 0xc2, 0xc3, 0xc3,
    0xc3, 0xc3, 0xfe,

    /* U+0043 "C" */
    0x7f, 0xc0, 0xc0, 0xc0, 0xc0, 0xc0, 0xc0, 0xc0,
    0xc0, 0xc0, 0x7f,

    /* U+0044 "D" */
    0xfe, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3,
    0xc3, 0xc3, 0xfe,

    /* U+0045 "E" */
    0x7f, 0xc0, 0xc0, 0xc0, 0xfc, 0xc0, 0xc0, 0xc0,
    0xc0, 0xc0, 0x7f,

    /* U+0046 "F" */
    0x7f, 0xc0, 0xc0, 0xc0, 0xfc, 0xc0, 0xc0, 0xc0,
    0xc0, 0xc0, 0xc0,

    /* U+0047 "G" */
    0x7f, 0xc0, 0xc0, 0xc0, 0xdf, 0xc3, 0xc3, 0xc3,
    0xc3, 0xc3, 0x7f,

    /* U+0048 "H" */
    0xc3, 0xc3, 0xc3, 0xc3, 0xff, 0xc3, 0xc3, 0xc3,
    0xc3, 0xc3, 0xc3,

    /* U+0049 "I" */
    0xfe, 0x60, 0xc1, 0x83, 0x6, 0xc, 0x18, 0x30,
    0x63, 0xf8,

    /* U+004A "J" */
    0x7f, 0xc, 0xc, 0xc, 0xc, 0xc, 0xc, 0xc,
    0xc, 0xc, 0xf8,

    /* U+004B "K" */
    0xc3, 0xc3, 0xc3, 0xc6, 0xfc, 0xc4, 0xc2, 0xc3,
    0xc3, 0xc3, 0xc3,

    /* U+004C "L" */
    0xc0, 0xc0, 0xc0, 0xc0, 0xc0, 0xc0, 0xc0, 0xc0,
    0xc0, 0xc0, 0x7f,

    /* U+004D "M" */
    0xc3, 0xef, 0xff, 0xd3, 0xc3, 0xc3, 0xc3, 0xc3,
    0xc3, 0xc3, 0xc3,

    /* U+004E "N" */
    0xc3, 0xc3, 0xe3, 0xe3, 0xd3, 0xd3, 0xc3, 0xc7,
    0xc7, 0xc3, 0xc3,

    /* U+004F "O" */
    0x7e, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3,
    0xc3, 0xc3, 0x7e,

    /* U+0050 "P" */
    0xfe, 0xc3, 0xc3, 0xc3, 0xfe, 0xc0, 0xc0, 0xc0,
    0xc0, 0xc0, 0xc0,

    /* U+0051 "Q" */
    0x7e, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3,
    0xd3, 0xd3, 0x7e, 0x18, 0x6,

    /* U+0052 "R" */
    0xfe, 0xc3, 0xc3, 0xc3, 0xfe, 0xc2, 0xc3, 0xc3,
    0xc3, 0xc3, 0xc3,

    /* U+0053 "S" */
    0x7f, 0xc0, 0xc0, 0xc0, 0x7e, 0x2, 0x3, 0x3,
    0x3, 0x3, 0xfe,

    /* U+0054 "T" */
    0xff, 0x86, 0x3, 0x1, 0x80, 0xc0, 0x60, 0x30,
    0x18, 0xc, 0x6, 0x3, 0x0,

    /* U+0055 "U" */
    0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3,
    0xc3, 0xc3, 0x7f,

    /* U+0056 "V" */
    0xc5, 0x8b, 0x16, 0x2c, 0x58, 0xb1, 0x62, 0x66,
    0x70, 0x40,

    /* U+0057 "W" */
    0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xd3,
    0xff, 0xef, 0xc3,

    /* U+0058 "X" */
    0xc3, 0xc3, 0xc3, 0x66, 0x38, 0x28, 0x46, 0xc3,
    0xc3, 0xc3, 0xc3,

    /* U+0059 "Y" */
    0xc3, 0xc3, 0xc3, 0xc3, 0x7f, 0x3, 0x3, 0x3,
    0x3, 0x3, 0xfe,

    /* U+005A "Z" */
    0xff, 0xc0, 0x70, 0x1c, 0x18, 0xe, 0xc, 0x6,
    0x3, 0x0, 0xc0, 0x30, 0xf, 0xfc,

    /* U+005B "[" */
    0xfe, 0x31, 0x8c, 0x63, 0x18, 0xc6, 0x31, 0x8c,
    0x7c,

    /* U+005C "\\" */
    0xc0, 0x30, 0x6, 0x1, 0x80, 0x60, 0xc, 0x1,
    0x0, 0x38, 0xe, 0x1, 0x80, 0x60, 0x7, 0x1,
    0xc0,

    /* U+005D "]" */
    0xf8, 0xc6, 0x31, 0x8c, 0x63, 0x18, 0xc6, 0x31,
    0xfc,

    /* U+005E "^" */
    0x10, 0x61, 0xbe, 0x20,

    /* U+005F "_" */
    0xff,

    /* U+0060 "`" */
    0xc6, 0x30,

    /* U+0061 "a" */
    0x7e, 0x3, 0x7f, 0x43, 0xc3, 0xc3, 0xc3, 0x7f,

    /* U+0062 "b" */
    0xc0, 0xc0, 0xc0, 0xfe, 0xc3, 0xc3, 0xc3, 0xc3,
    0xc3, 0xc2, 0xfe,

    /* U+0063 "c" */
    0x7f, 0xc0, 0xc0, 0xc0, 0xc0, 0xc0, 0x40, 0x7f,

    /* U+0064 "d" */
    0x3, 0x3, 0x3, 0x7f, 0xc3, 0xc3, 0xc3, 0xc3,
    0xc3, 0x43, 0x7f,

    /* U+0065 "e" */
    0x7f, 0xc3, 0xc3, 0xff, 0xc0, 0xc0, 0x40, 0x7f,

    /* U+0066 "f" */
    0x3e, 0xc1, 0x83, 0xf, 0xcc, 0x18, 0x30, 0x60,
    0xc1, 0x80,

    /* U+0067 "g" */
    0x7f, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0x42, 0x7e,
    0x3, 0x3, 0xfe,

    /* U+0068 "h" */
    0xc0, 0xc0, 0xc0, 0xfe, 0xc3, 0xc3, 0xc3, 0xc3,
    0xc3, 0xc3, 0xc3,

    /* U+0069 "i" */
    0x66, 0xe, 0x66, 0x66, 0x66, 0x70,

    /* U+006A "j" */
    0x33, 0x3, 0x33, 0x33, 0x33, 0x33, 0x3e,

    /* U+006B "k" */
    0xc0, 0xc0, 0xc0, 0xc6, 0xcc, 0xf8, 0xf8, 0xc8,
    0xc4, 0xc6, 0xc3,

    /* U+006C "l" */
    0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0x70,

    /* U+006D "m" */
    0xe6, 0xdb, 0xd3, 0xd3, 0xd3, 0xc3, 0xc3, 0xc3,

    /* U+006E "n" */
    0xfe, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3,

    /* U+006F "o" */
    0x7e, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0x42, 0x7e,

    /* U+0070 "p" */
    0xfe, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc2, 0xfe,
    0xc0, 0xc0, 0xc0,

    /* U+0071 "q" */
    0x7f, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0x43, 0x7f,
    0x3, 0x3, 0x3,

    /* U+0072 "r" */
    0x7f, 0xc3, 0xc0, 0xc0, 0xc0, 0xc0, 0xc0, 0xc0,

    /* U+0073 "s" */
    0x7f, 0xc0, 0xc0, 0x7e, 0x2, 0x3, 0x3, 0xfe,

    /* U+0074 "t" */
    0x60, 0xc1, 0x87, 0xe6, 0xc, 0x18, 0x30, 0x60,
    0xc0, 0xf8,

    /* U+0075 "u" */
    0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0x7f,

    /* U+0076 "v" */
    0xc5, 0x8b, 0x16, 0x24, 0x65, 0xc, 0x8,

    /* U+0077 "w" */
    0xc3, 0xc3, 0xc3, 0xd3, 0xd3, 0xd3, 0xd3, 0x6f,

    /* U+0078 "x" */
    0xc3, 0x66, 0x38, 0x38, 0x28, 0x46, 0xc3, 0xc3,

    /* U+0079 "y" */
    0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0x7f,
    0x3, 0x3, 0xfe,

    /* U+007A "z" */
    0xff, 0x3, 0x6, 0x6, 0x38, 0x30, 0x60, 0xff,

    /* U+007B "{" */
    0xe, 0x20, 0xc1, 0x83, 0x6, 0x38, 0x70, 0x30,
    0x60, 0xc1, 0x83, 0x1, 0xc0,

    /* U+007C "|" */
    0xff, 0xff, 0xff, 0xc0,

    /* U+007D "}" */
    0xe0, 0x40, 0xc1, 0x83, 0x6, 0x3, 0x87, 0x30,
    0x60, 0xc1, 0x83, 0x1c, 0x0,

    /* U+007E "~" */
    0x63, 0xfe, 0x30
};


/*---------------------
 *  GLYPH DESCRIPTION
 *--------------------*/

static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {
    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0} /* id = 0 reserved */,
    {.bitmap_index = 0, .adv_w = 144, .box_w = 1, .box_h = 1, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 1, .adv_w = 144, .box_w = 2, .box_h = 11, .ofs_x = 3, .ofs_y = 0},
    {.bitmap_index = 4, .adv_w = 144, .box_w = 7, .box_h = 4, .ofs_x = 1, .ofs_y = 8},
    {.bitmap_index = 8, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 19, .adv_w = 144, .box_w = 8, .box_h = 13, .ofs_x = 0, .ofs_y = -1},
    {.bitmap_index = 32, .adv_w = 144, .box_w = 7, .box_h = 11, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 42, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 53, .adv_w = 144, .box_w = 2, .box_h = 4, .ofs_x = 3, .ofs_y = 8},
    {.bitmap_index = 54, .adv_w = 144, .box_w = 7, .box_h = 14, .ofs_x = 1, .ofs_y = -1},
    {.bitmap_index = 67, .adv_w = 144, .box_w = 7, .box_h = 14, .ofs_x = 1, .ofs_y = -1},
    {.bitmap_index = 80, .adv_w = 144, .box_w = 9, .box_h = 8, .ofs_x = 0, .ofs_y = 2},
    {.bitmap_index = 89, .adv_w = 144, .box_w = 7, .box_h = 5, .ofs_x = 1, .ofs_y = 3},
    {.bitmap_index = 94, .adv_w = 144, .box_w = 3, .box_h = 3, .ofs_x = 2, .ofs_y = -1},
    {.bitmap_index = 96, .adv_w = 144, .box_w = 7, .box_h = 1, .ofs_x = 1, .ofs_y = 5},
    {.bitmap_index = 97, .adv_w = 144, .box_w = 2, .box_h = 2, .ofs_x = 3, .ofs_y = 0},
    {.bitmap_index = 98, .adv_w = 144, .box_w = 10, .box_h = 13, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 115, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 126, .adv_w = 144, .box_w = 7, .box_h = 11, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 136, .adv_w = 144, .box_w = 10, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 150, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 161, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 172, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 183, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 194, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 205, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 216, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 227, .adv_w = 144, .box_w = 2, .box_h = 8, .ofs_x = 3, .ofs_y = 0},
    {.bitmap_index = 229, .adv_w = 144, .box_w = 3, .box_h = 9, .ofs_x = 2, .ofs_y = -1},
    {.bitmap_index = 233, .adv_w = 144, .box_w = 7, .box_h = 11, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 243, .adv_w = 144, .box_w = 7, .box_h = 4, .ofs_x = 1, .ofs_y = 4},
    {.bitmap_index = 247, .adv_w = 144, .box_w = 7, .box_h = 11, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 257, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 268, .adv_w = 144, .box_w = 8, .box_h = 10, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 278, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 289, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 300, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 311, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 322, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 333, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 344, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 355, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 366, .adv_w = 144, .box_w = 7, .box_h = 11, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 376, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 387, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 398, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 409, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 420, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 431, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 442, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 453, .adv_w = 144, .box_w = 8, .box_h = 13, .ofs_x = 0, .ofs_y = -2},
    {.bitmap_index = 466, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 477, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 488, .adv_w = 144, .box_w = 9, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 501, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 512, .adv_w = 144, .box_w = 7, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 522, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 533, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 544, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 555, .adv_w = 144, .box_w = 10, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 569, .adv_w = 144, .box_w = 5, .box_h = 14, .ofs_x = 2, .ofs_y = -1},
    {.bitmap_index = 578, .adv_w = 144, .box_w = 10, .box_h = 13, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 595, .adv_w = 144, .box_w = 5, .box_h = 14, .ofs_x = 1, .ofs_y = -1},
    {.bitmap_index = 604, .adv_w = 144, .box_w = 7, .box_h = 4, .ofs_x = 0, .ofs_y = 8},
    {.bitmap_index = 608, .adv_w = 144, .box_w = 8, .box_h = 1, .ofs_x = 0, .ofs_y = -3},
    {.bitmap_index = 609, .adv_w = 144, .box_w = 4, .box_h = 3, .ofs_x = 2, .ofs_y = 9},
    {.bitmap_index = 611, .adv_w = 144, .box_w = 8, .box_h = 8, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 619, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 630, .adv_w = 144, .box_w = 8, .box_h = 8, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 638, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 649, .adv_w = 144, .box_w = 8, .box_h = 8, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 657, .adv_w = 144, .box_w = 7, .box_h = 11, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 667, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = -3},
    {.bitmap_index = 678, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 689, .adv_w = 144, .box_w = 4, .box_h = 11, .ofs_x = 2, .ofs_y = 0},
    {.bitmap_index = 695, .adv_w = 144, .box_w = 4, .box_h = 14, .ofs_x = 1, .ofs_y = -3},
    {.bitmap_index = 702, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 713, .adv_w = 144, .box_w = 4, .box_h = 11, .ofs_x = 2, .ofs_y = 0},
    {.bitmap_index = 719, .adv_w = 144, .box_w = 8, .box_h = 8, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 727, .adv_w = 144, .box_w = 8, .box_h = 8, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 735, .adv_w = 144, .box_w = 8, .box_h = 8, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 743, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = -3},
    {.bitmap_index = 754, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = -3},
    {.bitmap_index = 765, .adv_w = 144, .box_w = 8, .box_h = 8, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 773, .adv_w = 144, .box_w = 8, .box_h = 8, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 781, .adv_w = 144, .box_w = 7, .box_h = 11, .ofs_x = 1, .ofs_y = 0},
    {.bitmap_index = 791, .adv_w = 144, .box_w = 8, .box_h = 8, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 799, .adv_w = 144, .box_w = 7, .box_h = 8, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 806, .adv_w = 144, .box_w = 8, .box_h = 8, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 814, .adv_w = 144, .box_w = 8, .box_h = 8, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 822, .adv_w = 144, .box_w = 8, .box_h = 11, .ofs_x = 0, .ofs_y = -3},
    {.bitmap_index = 833, .adv_w = 144, .box_w = 8, .box_h = 8, .ofs_x = 0, .ofs_y = 0},
    {.bitmap_index = 841, .adv_w = 144, .box_w = 7, .box_h = 14, .ofs_x = 1, .ofs_y = -1},
    {.bitmap_index = 854, .adv_w = 144, .box_w = 2, .box_h = 13, .ofs_x = 3, .ofs_y = -1},
    {.bitmap_index = 858, .adv_w = 144, .box_w = 7, .box_h = 14, .ofs_x = 1, .ofs_y = -1},
    {.bitmap_index = 871, .adv_w = 144, .box_w = 7, .box_h = 3, .ofs_x = 1, .ofs_y = 3}
};

/*---------------------
 *  CHARACTER MAPPING
 *--------------------*/



/*Collect the unicode lists and glyph_id offsets*/
static const lv_font_fmt_txt_cmap_t cmaps[] =
{
    {
        .range_start = 32, .range_length = 95, .glyph_id_start = 1,
        .unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY
    }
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
    .kern_dsc = NULL,
    .kern_scale = 0,
    .cmap_num = 1,
    .bpp = 1,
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
const lv_font_t font_spleen18 = {
#else
lv_font_t font_spleen18 = {
#endif
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,    /*Function pointer to get glyph's data*/
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,    /*Function pointer to get glyph's bitmap*/
    .line_height = 16,          /*The maximum line height required by the font*/
    .base_line = 3,             /*Baseline measured from the bottom of the line*/
#if !(LVGL_VERSION_MAJOR == 6 && LVGL_VERSION_MINOR == 0)
    .subpx = LV_FONT_SUBPX_NONE,
#endif
#if LV_VERSION_CHECK(7, 4, 0) || LVGL_VERSION_MAJOR >= 8
    .underline_position = -1,
    .underline_thickness = 1,
#endif
    .dsc = &font_dsc,          /*The custom font data. Will be accessed by `get_glyph_bitmap/dsc` */
#if LV_VERSION_CHECK(8, 2, 0) || LVGL_VERSION_MAJOR >= 9
    .fallback = NULL,
#endif
    .user_data = NULL,
};



#endif /*#if FONT_SPLEEN18*/

