/*
 * The size of a title drawn as styled text in the information area
 * (info_area.c, US-6). A title that fits at the full size takes it. A long
 * one takes whichever is larger: one line at the largest of
 * BS_TITLE_FIT_STEPS fixed sizes that fits, or two lines at the two-line
 * size. The steps run from the two-line size (the first) up to just under
 * the full size, evenly, so a screen draws its titles at no more than
 * BS_TITLE_FIT_STEPS + 1 sizes and browsing does not keep making font
 * faces (text.c makes one per weight and pixel size).
 *
 * Pure (no SDL or GL), so tests/ui/ can check it.
 */
#ifndef BS_UI_TITLE_FIT_H
#define BS_UI_TITLE_FIT_H

#define BS_TITLE_FIT_STEPS 8
#define BS_TITLE_FIT_MARGIN 0.99f /* a step fits a hair under the width, against rounding */

typedef struct bs_title_fit {
    float size;
    int lines; /* 1 or 2 */
} bs_title_fit;

/* A title `tw` wide at size `full`, in a line `w` wide, with `two` the
 * size at which two lines fit (at most `full`). */
bs_title_fit bs_title_fit_for(float w, float full, float two, float tw);

/* Step k (0 <= k < BS_TITLE_FIT_STEPS): two + (full - two) * k / steps. */
float bs_title_fit_step(float full, float two, int k);

#endif
