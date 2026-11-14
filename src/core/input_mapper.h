/*
 * The Input Mapper (spec module 3): raw device events in, Actions out.
 *
 * Keyboards and remotes arrive as raw keys (SDL's key name plus the Linux
 * kernel code); the pad (ticket 23) arrives as held Actions. The mapper owns
 * the bindings ([keys] over the defaults of wayfinder ticket 19), bigscreen's
 * own repeat (OS repeat is ignored upstream) and the long-press on select.
 * It has no ports: time and the screen context are passed in, and Actions
 * come back through an emit callback. The core owns one (core.c).
 *
 * Repeat: a held direction or page_* key emits PRESS, then REPEAT after
 * BS_REPEAT_DELAY_MS, at BS_REPEAT_RATE_HZ, or BS_REPEAT_FAST_RATE_HZ once
 * held BS_REPEAT_FAST_AFTER_MS when `fast_repeat` (a grid or Episode list is
 * showing). Long-press: a keyboard or remote select is delayed to its
 * release (PRESS then RELEASE) if held under BS_LONG_PRESS_MS; at that
 * mark menu fires at once (PRESS, RELEASE) and the release does nothing.
 * A held search (the pad's View) does the same with show_help (ticket 36).
 *
 * Search's field (Windows ticket 54): in text mode the keyboard's
 * Backspace is not Back but a text edit (bs_input_text_edit: "\b", OS
 * repeat included, so a held Backspace deletes at the OS rate), and a
 * select from the keyboard's Enter (Return, Keypad Enter) carries
 * `from_enter`, which Search reads to go to its results. Every other OS
 * repeat is dropped here: the mapper's own repeat drives held keys.
 *
 * Symbols on a shifted key (Windows ticket 36): SDL 3.4 names a key by its
 * unshifted keycode, so Shift+/ arrives as "/" (search). The platform also
 * passes the key with its modifiers applied (`typed`, "?"), and a binding
 * of that name wins, except in text mode, where it is a typed character.
 */
#ifndef BS_INPUT_MAPPER_H
#define BS_INPUT_MAPPER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/action.h"
#include "core/config.h"
#include "core/startup.h"

/* One key edge from a device. */
typedef struct bs_raw_key {
    const char *name; /* SDL_GetKeyName: "Return", "AC Back", "" when SDL has none */
    int kernel_code;  /* Linux KEY_*; 0 = unknown */
    bool down;
    /* Appended by Windows ticket 36: the name of what the key gives with
     * Shift or AltGr held ("?" for Shift+/ on US layouts, Shift+ß on
     * German ones); NULL with neither held, or when it's the same key. */
    const char *typed;
    /* Appended by Windows ticket 54: an OS repeat of a key held down. The
     * mapper ignores it, except for a text edit (bs_input_text_edit). */
    bool repeat;
} bs_raw_key;

/* Whether SDL knows a key name (SDL_GetKeyFromName != SDLK_UNKNOWN); the
 * binary supplies it, tests fake it. Unset: every name is accepted. */
typedef bool (*bs_key_name_known_fn)(const char *name);
void bs_input_set_key_name_known(bs_key_name_known_fn fn);
bs_key_name_known_fn bs_input_key_name_known(void);

/* The [keys] rules, as a pure check over the config: a BS_CHECK_WARN item
 * for each entry that is skipped (unknown Action or key name), a
 * BS_CHECK_FAIL for each blocking problem (the same key under two Actions;
 * select, back or a direction left with no key). `known` NULL = the hook
 * above. Items are keyed "keys.<action>". */
void bs_input_check_keys(const bs_config *config, bs_key_name_known_fn known, bs_check_report *report);

typedef struct bs_input_mapper bs_input_mapper;

typedef struct bs_input_context {
    bool text_mode;   /* the model's wants_text: letters, digits and Space type */
    bool error_page;  /* Enter, Escape and the arrows always map */
    bool fast_repeat; /* a grid or Episode list is the content screen */
} bs_input_context;

typedef void (*bs_input_emit_fn)(void *user, const bs_action_event *event);

/* `config` NULL = the defaults alone. Skipped [keys] entries are added to
 * `problems` (if non-NULL) as BS_CHECK_WARN. */
bs_input_mapper *bs_input_mapper_new(const bs_config *config, bs_key_name_known_fn known,
                                     bs_check_report *problems);
void bs_input_mapper_free(bs_input_mapper *m);

/* What a key maps to now (no state); false for none. For `bigscreen keys`. */
bool bs_input_mapper_lookup(const bs_input_mapper *m, const char *name, int kernel_code, bs_action *out);
/* The keys bound to `action` now, configured ones first, each as SDL names
 * it ("Return" for "enter"; "?", "F1") or "scancode:N": up to `max` into
 * `out` (valid while the mapper lives; the rest are not stored), and the
 * number bound, which may exceed `max`. For the keys
 * overlay (ticket 36). */
size_t bs_input_mapper_keys_for(const bs_input_mapper *m, bs_action action, const char **out, size_t max);
/* The [keys] line `bigscreen keys` suggests for a key (Codex UX8):
 * `action = ["<name>"]`, the name as a TOML basic string, or
 * `action = ["scancode:N"]` when `by_code` or the name is empty. Free it. */
char *bs_keys_suggestion(const char *action, const char *name, int code, bool by_code);

/* The text a key edits in text mode instead of acting, or NULL: "\b" for
 * the keyboard's Backspace held down (a press or an OS repeat). The caller
 * types it (bs_core_on_text) and doesn't pass the key on; its release may
 * still go to bs_input_mapper_on_key. */
const char *bs_input_text_edit(const bs_raw_key *key, const bs_input_context *ctx);

/* An OS repeat (`key->repeat`) is ignored. A release matches its key's
 * press by name when its kernel code differs (SDL's made-up release on
 * losing the keyboard has none), and a press of a key the mapper still
 * holds is a new press: its release was lost (Windows ticket 56). */
void bs_input_mapper_on_key(bs_input_mapper *m, const bs_raw_key *key, int64_t now_ms, const bs_input_context *ctx,
                            bs_input_emit_fn emit, void *user);
/* A held Action from a source with no key name (a pad's d-pad or stick,
 * `source` any stable string): PRESS now, REPEAT while held, RELEASE on up.
 * No long-press, except search (the pad's View): PRESS and RELEASE on a
 * short release, show_help when held to BS_LONG_PRESS_MS. */
void bs_input_mapper_on_held(bs_input_mapper *m, const char *source, bs_action action, bool down, int64_t now_ms,
                             bs_input_emit_fn emit, void *user);
/* bs_input_mapper_on_held's down for a hold whose sender lets it go by
 * watching the model between ticks (the bench's guarded holds, ticket
 * 235): at most one REPEAT a tick, so a stall's catch-up can't carry focus
 * past where the sender would let go. Repeats missed in a stall are
 * dropped, the next one due a period from now. No long-press; released
 * with bs_input_mapper_on_held(..., false). */
void bs_input_mapper_on_held_watched(bs_input_mapper *m, const char *source, bs_action action, int64_t now_ms,
                                     bs_input_emit_fn emit, void *user);
/* The window lost the keyboard: every held key is let go of. A repeating
 * key emits its RELEASE; a select waiting for its release is dropped
 * without firing its tap or its long-press Menu (a remote key with no
 * SDL name, whose made-up release can't be matched, would otherwise fire
 * the Menu 500 ms later; CS-15). The pad's held buttons are not keys and
 * stay. */
void bs_input_mapper_release_keys(bs_input_mapper *m, bs_input_emit_fn emit, void *user);
/* What the last key down came to, for the log: "pressed", "waits for its
 * release (long-press)", "an OS repeat, ignored", "typed", "not bound"...
 * `*action` is set when it mapped to one. */
const char *bs_input_mapper_last_key(const bs_input_mapper *m, bs_action *action);
/* Emits whatever repeat or long-press is due at `now_ms`. */
void bs_input_mapper_tick(bs_input_mapper *m, int64_t now_ms, const bs_input_context *ctx, bs_input_emit_fn emit,
                          void *user);
/* Monotonic ms of the next repeat or long-press, or -1. */
int64_t bs_input_mapper_next_deadline_ms(const bs_input_mapper *m);

#endif
