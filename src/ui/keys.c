#include "ui/keys.h"

#include <string.h>

/* SDL3's event.key.raw is the platform's code: evdev on Wayland, evdev+8 on
 * X11, the Windows scan code on Windows (kept as it is: scancode:N there
 * means that number). 0 when SDL has none. */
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

/* What the key gives with Shift or AltGr held, by the real layout: SDL 3.4
 * puts the unshifted keycode in key events (SDL_GetKeyFromScancode with
 * key_event true ignores the modifiers), so Shift+/ is "/" there; asked
 * with key_event false it applies them from the keymap ("?" on US and UK,
 * Shift+ß on German, Shift+, on French). NULL when that's the same key. */
static const char *typed_name(const SDL_KeyboardEvent *e)
{
    if (!(e->mod & (SDL_KMOD_SHIFT | SDL_KMOD_MODE)) || e->scancode == SDL_SCANCODE_UNKNOWN)
        return NULL;
    SDL_Keycode typed = SDL_GetKeyFromScancode(e->scancode, e->mod, false);
    if (typed == SDLK_UNKNOWN || typed == e->key || (typed & (SDLK_SCANCODE_MASK | SDLK_EXTENDED_MASK)))
        return NULL;
    const char *name = SDL_GetKeyName(typed);
    return name && name[0] ? name : NULL;
}

bs_raw_key bs_keys_raw(const SDL_KeyboardEvent *e)
{
    const char *name = e->key != SDLK_UNKNOWN ? SDL_GetKeyName(e->key) : "";
    return (bs_raw_key){
        .name = name ? name : "", .kernel_code = kernel_code(e), .down = e->down, .typed = typed_name(e), .repeat = e->repeat};
}

bool bs_keys_name_known(const char *name) { return SDL_GetKeyFromName(name) != SDLK_UNKNOWN; }

const char *bs_keys_code_kind(void)
{
    const char *driver = SDL_GetCurrentVideoDriver();
    return driver && strcmp(driver, "windows") == 0 ? "Windows scan code" : "kernel code";
}
