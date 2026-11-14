/*
 * Line breaking for bs_text_draw_wrapped (text.c), with no fonts or GL:
 * greedy at spaces (and line feeds, carriage returns and tabs), at most max_lines lines no wider than `width`, and the
 * last line cut by code points and ended with "…" when the text doesn't
 * fit (or a single word is wider than a line).
 *
 * Widths come from `measure`: the advance of bytes [start, end) of the
 * string. text.c answers it from one shaping of the whole string (prefix
 * sums by cluster), so wrapping never shapes a prefix (O8).
 */
#ifndef BS_UI_TEXT_WRAP_H
#define BS_UI_TEXT_WRAP_H

#include <stdbool.h>

#define BS_WRAP_MAX_LINES 8

typedef struct bs_wrap_line {
    int start, len; /* bytes of the string */
    bool ellipsis;  /* "…" follows: the text was cut here */
} bs_wrap_line;

typedef float (*bs_wrap_measure)(void *ctx, int start, int end);

/* Breaks s (len bytes) into lines; `ellipsis_w` is the width of "…".
 * Returns how many lines (at most max_lines and BS_WRAP_MAX_LINES). */
int bs_text_wrap(const char *s, int len, float width, int max_lines, bs_wrap_measure measure, void *ctx,
                 float ellipsis_w, bs_wrap_line *out);

/* One line of text in a field (Search's query, Codex UG05): the text starts
 * at `left` and the caret, `caret_gap` after the text and `caret_w` wide,
 * always shows, so text wider than `inner_w` slides left until the caret's
 * right edge is at left + inner_w. The selection tint runs `sel_pad` beyond
 * the text on either side, cut to [left - sel_pad, left + inner_w + sel_pad].
 * The painter clips to that span too, so the slid text is cut at the left. */
typedef struct bs_field_line {
    float text_x, caret_x;
    float sel_x, sel_w;
} bs_field_line;

bs_field_line bs_field_line_fit(float left, float inner_w, float text_w, float caret_gap, float caret_w,
                                float sel_pad);

#endif
