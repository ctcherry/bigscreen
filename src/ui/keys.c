#include "ui/keys.h"

static const struct {
    SDL_Keycode key;
    bs_action action;
} key_table[] = {
    {SDLK_UP, BS_ACTION_UP},
    {SDLK_DOWN, BS_ACTION_DOWN},
    {SDLK_LEFT, BS_ACTION_LEFT},
    {SDLK_RIGHT, BS_ACTION_RIGHT},
    {SDLK_RETURN, BS_ACTION_SELECT},
    {SDLK_KP_ENTER, BS_ACTION_SELECT},
    {SDLK_SPACE, BS_ACTION_SELECT}, /* wayfinder 19; pauses in playback */
    {SDLK_ESCAPE, BS_ACTION_BACK},
    {SDLK_BACKSPACE, BS_ACTION_BACK}, /* wayfinder 19; deletes in Search */
    {SDLK_SLASH, BS_ACTION_SEARCH},
    {SDLK_M, BS_ACTION_MENU},           /* wayfinder 05: keyboard M ... */
    {SDLK_APPLICATION, BS_ACTION_MENU}, /* ... or the context-menu key */
    {SDLK_MENU, BS_ACTION_MENU},
    /* Ticket 12, for playback (wayfinder 19's defaults): */
    {SDLK_LSHIFT, BS_ACTION_FAST_MODIFIER},
    {SDLK_RSHIFT, BS_ACTION_FAST_MODIFIER},
    {SDLK_PAGEUP, BS_ACTION_PAGE_UP},
    {SDLK_PAGEDOWN, BS_ACTION_PAGE_DOWN},
    {SDLK_MEDIA_PLAY_PAUSE, BS_ACTION_PLAY_PAUSE},
    {SDLK_MEDIA_PLAY, BS_ACTION_PLAY_PAUSE},
    {SDLK_MEDIA_PAUSE, BS_ACTION_PLAY_PAUSE},
    {SDLK_MEDIA_STOP, BS_ACTION_STOP},
    {SDLK_MEDIA_FAST_FORWARD, BS_ACTION_FAST_FORWARD},
    {SDLK_MEDIA_REWIND, BS_ACTION_REWIND},
    {SDLK_MEDIA_NEXT_TRACK, BS_ACTION_NEXT_CHAPTER},
    {SDLK_MEDIA_PREVIOUS_TRACK, BS_ACTION_PREV_CHAPTER},
};

/* Keys that type in text mode: letters, digits and Space. */
static bool types_text(SDL_Keycode key)
{
    return (key >= SDLK_A && key <= SDLK_Z) || (key >= SDLK_0 && key <= SDLK_9) || key == SDLK_SPACE;
}

bool bs_key_to_action(SDL_Keycode key, bool text_mode, bs_action *out)
{
    if (text_mode && types_text(key))
        return false;
    for (size_t i = 0; i < sizeof key_table / sizeof key_table[0]; i++) {
        if (key_table[i].key == key) {
            *out = key_table[i].action;
            return true;
        }
    }
    return false;
}
