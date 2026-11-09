/* One enum value per registered screen (screen_list.h), shared by the
 * screen registry and the Screen Model's stack entries. */
#ifndef BS_SCREEN_KIND_H
#define BS_SCREEN_KIND_H

typedef enum bs_screen_kind {
#define BS_SCREEN(name) BS_SCREEN_##name,
#include "core/screens/screen_list.h"
#undef BS_SCREEN
    BS_SCREEN_KIND_COUNT
} bs_screen_kind;

#endif
