/*
 * Text: HarfBuzz shaping over FreeType faces of the shipped font (Inter,
 * assets/fonts/), drawn from one R8 glyph atlas on the GPU.
 *
 * Sizes and positions are canvas units; glyphs are rasterised at
 * size x view scale so they are crisp at 1080p and 4K alike. The atlas is a
 * cache: when it fills up it is cleared and refilled from what is drawn next.
 *
 * Main thread only, with the GL context current.
 */
#ifndef BS_UI_TEXT_H
#define BS_UI_TEXT_H

#include <stdbool.h>

#include "ui/gfx.h"

typedef enum bs_font_weight {
    BS_FONT_REGULAR,
    BS_FONT_MEDIUM,
    BS_FONT_SEMIBOLD,
    BS_FONT_WEIGHT_COUNT
} bs_font_weight;

typedef enum bs_text_align {
    BS_ALIGN_LEFT,
    BS_ALIGN_CENTER,
} bs_text_align;

typedef struct bs_text bs_text;

/* Loads the font files from font_dir. NULL + *error naming the missing
 * file on failure. */
bs_text *bs_text_create(const char *font_dir, char **error);
void bs_text_destroy(bs_text *text);

/* Advance width in canvas units at the current view scale. */
float bs_text_width(bs_text *text, bs_font_weight weight, float size, const char *s);
/* One line, left edge x, on the baseline. */
void bs_text_draw(bs_text *text, bs_font_weight weight, float size, float x, float baseline, const char *s,
                  bs_color color);
/* Wraps at spaces into at most max_lines lines no wider than `width`, the
 * first baseline at `baseline`; the last line ends in "…" if the text
 * doesn't fit. Returns the number of lines drawn. */
int bs_text_draw_wrapped(bs_text *text, bs_font_weight weight, float size, float x, float baseline, float width,
                         float line_height, int max_lines, bs_text_align align, const char *s, bs_color color);

#endif
