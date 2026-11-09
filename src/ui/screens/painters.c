/* The painter table, keyed by bs_screen_kind from the core's screen list. */
#include "ui/screens/painter.h"

#include <stddef.h>

static const bs_painter *const painters[BS_SCREEN_KIND_COUNT] = {
#define BS_SCREEN(name) [BS_SCREEN_##name] = &bs_painter_##name,
#include "core/screens/screen_list.h"
#undef BS_SCREEN
};

const bs_painter *bs_painter_for(bs_screen_kind kind)
{
    return (unsigned)kind < BS_SCREEN_KIND_COUNT ? painters[kind] : NULL;
}
