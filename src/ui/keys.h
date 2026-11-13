/*
 * The platform's half of the Input Mapper (core/input_mapper.h): turning an
 * SDL key event into the raw key the core maps. SDL's key name comes from
 * SDL_GetKeyName; the kernel code from SDL3's event.key.raw, converted per
 * backend (Wayland already sends evdev codes, X11 adds 8). On Windows
 * event.key.raw is the Windows scan code, not an evdev code, so there a
 * `scancode:N` binding means that number (bigscreen keys shows it).
 */
#ifndef BS_UI_KEYS_H
#define BS_UI_KEYS_H

#include <SDL3/SDL.h>
#include <stdbool.h>

#include "core/input_mapper.h"

/* The raw key for an SDL key event, with `typed` (ticket 36) when Shift or
 * AltGr makes it another character. The names are SDL's persistent
 * strings. */
bs_raw_key bs_keys_raw(const SDL_KeyboardEvent *e);

/* Whether SDL knows a key name (for [keys] validation; needs no video). */
bool bs_keys_name_known(const char *name);

/* What the code bs_keys_raw gives is, for `bigscreen keys`: "kernel code"
 * (evdev), or "Windows scan code" under SDL's Windows driver. */
const char *bs_keys_code_kind(void);

#endif
