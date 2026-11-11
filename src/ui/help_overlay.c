#include "ui/help_overlay.h"

#include <stdio.h>
#include <stdlib.h>

#include "ui/accent.h"
#include "ui/gfx.h"
#include "ui/grid_layout.h"

#define DIM_ALPHA 0.97f
#define TITLE_SIZE 64.0f
#define TITLE_Y 150.0f
#define NOTE_SIZE 30.0f
#define NOTE_Y 206.0f
#define COLUMNS_Y 290.0f  /* the first group heading's baseline */
#define COLUMN_GAP 100.0f
#define HEADING_SIZE 34.0f
#define HEADING_GAP 30.0f /* heading baseline to the first row's top */
#define GROUP_GAP 44.0f   /* between groups in a column */
#define ROW_H 58.0f
#define LABEL_SIZE 32.0f
#define KEYS_X 350.0f     /* keycaps start this far into a column */
#define CAP_H 44.0f
#define CAP_PAD 16.0f
#define CAP_GAP 10.0f
#define CAP_SIZE 26.0f
#define FOOTER_SIZE 28.0f
#define FOOTER_Y (BS_CANVAS_H - BS_SAFE_Y - 30.0f)

static float cap_w(bs_text *text, const char *s) { return bs_text_width(text, BS_FONT_MEDIUM, CAP_SIZE, s) + 2 * CAP_PAD; }

static void draw_cap(bs_text *text, float x, float top, float w, const char *s, bool dim)
{
    bs_gfx_rrect((bs_rect){x, top, w, CAP_H}, 10, (bs_color){0.22f, 0.22f, 0.25f, 1}, (bs_color){0.15f, 0.15f, 0.17f, 1});
    bs_text_draw(text, BS_FONT_MEDIUM, CAP_SIZE, x + CAP_PAD, top + CAP_H / 2 + CAP_SIZE * 0.36f, s,
                 dim ? BS_COLOR_TEXT_DIM : BS_COLOR_TEXT);
}

/* A row's keycaps from x, as many as fit before `right`, then "+N". */
static void draw_keys(bs_text *text, const bs_model_help_row *row, float x, float top, float right)
{
    if (row->key_count == 0) {
        bs_text_draw(text, BS_FONT_REGULAR, LABEL_SIZE, x, top + CAP_H / 2 + LABEL_SIZE * 0.36f, "No key",
                     BS_COLOR_TEXT_DIM);
        return;
    }
    size_t shown = 0;
    float cx = x;
    for (size_t i = 0; i < row->key_count; i++) {
        float w = cap_w(text, row->keys[i]);
        bool last = i + 1 == row->key_count && row->more == 0;
        /* room for this one, and for a "+N" after it unless it is the last */
        float need = w + (last ? 0 : CAP_GAP + cap_w(text, "+9"));
        if (cx + need > right && !(last && cx + w <= right))
            break;
        draw_cap(text, cx, top, w, row->keys[i], false);
        cx += w + CAP_GAP;
        shown++;
    }
    size_t rest = row->key_count - shown + row->more;
    if (rest) {
        char more[24];
        snprintf(more, sizeof more, "+%zu", rest);
        draw_cap(text, cx, top, cap_w(text, more), more, true);
    }
}

/* A group at (x, baseline of its heading); returns the y below it. */
static float draw_group(bs_text *text, const bs_model_help_section *g, float x, float y, float w)
{
    bs_color heading = g->current ? bs_accent() : BS_COLOR_TEXT_DIM;
    bs_text_draw(text, BS_FONT_SEMIBOLD, HEADING_SIZE, x, y, g->title, heading);
    if (g->current)
        bs_gfx_rrect((bs_rect){x, y + 12, w, 3}, 1.5f, bs_accent_tint(0.6f), bs_accent_tint(0.6f));
    float top = y + HEADING_GAP;
    for (size_t i = 0; i < g->row_count; i++) {
        const bs_model_help_row *row = &g->rows[i];
        float cap_top = top + (ROW_H - CAP_H) / 2;
        bs_text_draw(text, BS_FONT_MEDIUM, LABEL_SIZE, x, cap_top + CAP_H / 2 + LABEL_SIZE * 0.36f, row->label,
                     BS_COLOR_TEXT);
        draw_keys(text, row, x + KEYS_X, cap_top, x + w);
        top += ROW_H;
    }
    return top;
}

void bs_help_overlay_draw(bs_text *text, const bs_screen_model *model)
{
    const bs_model_help *h = &model->help;
    if (!h->active)
        return;
    /* Over everything, the window's edges included (rrect bleeds). */
    bs_gfx_rrect((bs_rect){0, 0, BS_CANVAS_W, BS_CANVAS_H}, 0, (bs_color){0.02f, 0.02f, 0.025f, DIM_ALPHA},
                 (bs_color){0.02f, 0.02f, 0.025f, DIM_ALPHA});
    float left = BS_CONTENT_LEFT;
    float width = BS_CONTENT_RIGHT - BS_CONTENT_LEFT;
    float col_w = (width - COLUMN_GAP) / 2;
    if (h->title)
        bs_text_draw(text, BS_FONT_SEMIBOLD, TITLE_SIZE, left, TITLE_Y, h->title, BS_COLOR_TEXT);
    if (h->note)
        bs_text_draw_wrapped(text, BS_FONT_MEDIUM, NOTE_SIZE, left, NOTE_Y, width, NOTE_SIZE * 1.3f, 1,
                             BS_ALIGN_LEFT, h->note, BS_COLOR_TEXT_DIM);
    draw_group(text, &h->groups[BS_HELP_NAVIGATION], left, COLUMNS_Y, col_w);
    float right_x = left + col_w + COLUMN_GAP;
    float y = draw_group(text, &h->groups[BS_HELP_PLAYBACK], right_x, COLUMNS_Y, col_w);
    draw_group(text, &h->groups[BS_HELP_APP], right_x, y + GROUP_GAP + HEADING_SIZE, col_w);
    if (h->footer)
        bs_text_draw_wrapped(text, BS_FONT_REGULAR, FOOTER_SIZE, left, FOOTER_Y, width, FOOTER_SIZE * 1.3f, 1,
                             BS_ALIGN_LEFT, h->footer, BS_COLOR_TEXT_DIM);
}
