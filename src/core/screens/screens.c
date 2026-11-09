/* The screen registry; see screen.h. Nothing to edit here when adding a
 * screen: the list comes from screen_list.h. */
#include "core/screens/screen.h"

#include <stddef.h>

#define BS_SCREEN(name) extern const bs_screen_ops bs_screen_##name;
#include "core/screens/screen_list.h"
#undef BS_SCREEN

const bs_screen_ops *const bs_screen_table[] = {
#define BS_SCREEN(name) [BS_SCREEN_##name] = &bs_screen_##name,
#include "core/screens/screen_list.h"
#undef BS_SCREEN
    [BS_SCREEN_KIND_COUNT] = NULL,
};
