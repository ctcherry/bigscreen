/*
 * The information area as drawn (visual reference A-movie-detail; Home's
 * and the Series page's take the same parts): the clearlogo, or the title
 * as styled text when there's none (the text also stands in until the logo
 * is on the GPU, then the logo fades in over BS_ART_FADE_MS); one details
 * line ("2001 · 2h 2m · R · ★ 8.3", or "2025 · 3 Seasons · TV-14 · ★ 8.1"
 * for a Series), the Follow State tag when there is one; and the overview.
 *
 * Painters own the layout around it and pass where it goes. Reads only
 * bs_model_info.
 */
#ifndef BS_UI_INFO_AREA_H
#define BS_UI_INFO_AREA_H

#include "core/screen_model.h"
#include "ui/screens/painter.h"

typedef struct bs_info_layout {
    float x;             /* left edge */
    float logo_bottom;   /* the logo (or title) sits on this line */
    float logo_max_w, logo_max_h;
    float width;         /* details and overview wrap at this width */
    int overview_lines;  /* at most; the last ends in "…" if cut */
    /* Appended by ticket 15: scales the type and spacing (Home's smaller
     * information area); 0 = 1. */
    float scale;
    /* Appended by Media Facts: draw the file's badges after the details
     * line and its details line below it (the Movie page); the overview
     * moves down by BS_INFO_MEDIA_LINE. Search and Home leave it off, so
     * info_extent.h's numbers hold for them. */
    bool media;
} bs_info_layout;

#define BS_INFO_MEDIA_LINE 50.0f /* the details baseline to the media line's, at scale 1 */

/* Media Facts' badges as quiet filled pills from `x` on `baseline`, at
 * `size` type; returns the x after the last (x when there are none). */
float bs_media_badges_draw(const bs_model_info *info, bs_paint_ctx *ctx, float x, float baseline, float size);

/* Returns the canvas y just below what it drew (the overview's last line).
 * *fade_end is raised to the end of a logo fade still running. */
float bs_info_area_draw(const bs_model_info *info, const bs_info_layout *layout, bs_paint_ctx *ctx,
                        double *fade_end);

/* "2001 · 2h 2m · R · ★ 8.3", leaving out what's unknown; "" if nothing. */
void bs_info_details_line(const bs_model_info *info, char *buf, size_t size);

#endif
