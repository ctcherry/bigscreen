/*
 * Series: a placeholder until its ticket lands. It is a registered screen with
 * a heading and nothing to focus, so Left and Back reach the rail; the real
 * screen replaces this file wholesale.
 */
#include "core/screens/screen.h"

static void build_model(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    bs_model_add_section(model, BS_SECTION_ROW, "Series", 0);
}

const bs_screen_ops bs_screen_series_grid = {
    .name = "series_grid",
    .build_model = build_model,
};
