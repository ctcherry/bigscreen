/*
 * A minimal keyboard -> Action table so the app can be driven: arrows,
 * Return/keypad Enter/Space, Escape, M, and for playback Shift, PageUp/
 * PageDown and the media keys. The loop sends a key's press and its
 * release (playback scrubs on hold). The Input Mapper (ticket 22) replaces
 * it with [keys] bindings, remotes and repeat.
 */
#ifndef BS_UI_KEYS_H
#define BS_UI_KEYS_H

#include <SDL3/SDL.h>
#include <stdbool.h>

#include "core/action.h"

/* false for a key with no Action. */
bool bs_key_to_action(SDL_Keycode key, bs_action *out);

#endif
