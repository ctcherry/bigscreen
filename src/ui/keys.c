#include "ui/keys.h"

#include <string.h>

/* SDL3's event.key.raw is the platform's code: evdev on Wayland, evdev+8 on
 * X11. 0 when SDL has none. */
static int kernel_code(const SDL_KeyboardEvent *e)
{
    if (e->raw == 0)
        return 0;
    const char *driver = SDL_GetCurrentVideoDriver();
    int raw = (int)e->raw;
    if (driver && strcmp(driver, "x11") == 0)
        return raw > 8 ? raw - 8 : 0;
    return raw;
}

bs_raw_key bs_keys_raw(const SDL_KeyboardEvent *e)
{
    const char *name = e->key != SDLK_UNKNOWN ? SDL_GetKeyName(e->key) : "";
    return (bs_raw_key){.name = name ? name : "", .kernel_code = kernel_code(e), .down = e->down};
}

bool bs_keys_name_known(const char *name) { return SDL_GetKeyFromName(name) != SDLK_UNKNOWN; }
