#include "ui/help_layout.h"

float bs_help_column_w(void) { return (BS_CONTENT_RIGHT - BS_CONTENT_LEFT - BS_HELP_COLUMN_GAP) / 2; }

static float group_bottom(float heading_y, size_t rows)
{
    return heading_y + BS_HELP_HEADING_GAP + (float)rows * BS_HELP_ROW_H;
}

float bs_help_app_heading_y(size_t playback_rows)
{
    return group_bottom(BS_HELP_COLUMNS_Y, playback_rows) + BS_HELP_GROUP_GAP + BS_HELP_HEADING_SIZE;
}

float bs_help_rows_bottom(size_t navigation_rows, size_t playback_rows, size_t app_rows)
{
    float left = group_bottom(BS_HELP_COLUMNS_Y, navigation_rows);
    float right = group_bottom(bs_help_app_heading_y(playback_rows), app_rows);
    return left > right ? left : right;
}

bs_help_version_place bs_help_version_place_for(float width, float footer_w)
{
    bs_help_version_place p;
    p.x = BS_CONTENT_RIGHT - width;
    p.baseline = BS_HELP_FOOTER_Y;
    float top = p.baseline - BS_HELP_VERSION_SIZE * BS_HELP_INK_ASCENT;
    p.rect = (bs_rect){p.x, top, width, BS_HELP_VERSION_SIZE * (BS_HELP_INK_ASCENT + BS_HELP_INK_DESCENT)};
    p.fits = p.x - (BS_CONTENT_LEFT + footer_w) >= BS_HELP_VERSION_GAP;
    return p;
}
