/*
 * Layout limits of the Error page and the Series page's Season tabs (US-19),
 * pure (no SDL or GL) so tests/ui/ checks them; the painters draw.
 */
#ifndef BS_UI_PAGE_LAYOUT_H
#define BS_UI_PAGE_LAYOUT_H

#include <stdbool.h>

/* The Error page's text: the lead sentence, then the other problems, each
 * up to `max_lines` lines `line_h` apart, `gap` between problems. Nothing
 * may reach below `bottom` (the buttons' top less their ring's reach).
 * A line on baseline b inks down to b + descent. */
typedef struct bs_error_text_layout {
    float line_h, gap, descent, bottom;
    int max_lines;
} bs_error_text_layout;

/* Whether a problem drawn from `baseline` fits whole (all its max_lines
 * lines), with room after it for the "…and N more" line when `more_follow`
 * (problems after it). When it doesn't, the page shows "…and N more" at
 * `baseline` instead (that line always fits where a problem was allowed to
 * start), so a longer lead leaves room for fewer problems. */
bool bs_error_problem_fits(const bs_error_text_layout *L, float baseline, bool more_follow);
/* The baseline after a problem of `lines` lines drawn from `baseline`. */
float bs_error_after(const bs_error_text_layout *L, float baseline, int lines);

/* The Season tabs laid out at most `max` at a time (the rest are not
 * measured or drawn): the first of the window, kept at `lo` while `anchor`
 * (the focused tab, else the selected one) is at least `margin` tabs from
 * its ends (or the window touches the list's end there), else the window
 * centred on the anchor. Always within [0, count - max] (0 when it all
 * fits). */
int bs_tab_window(int count, int anchor, int max, int margin, int lo);

#endif
