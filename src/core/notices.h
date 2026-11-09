/*
 * Notices (spec module 11): problems that don't stop browsing. A Notice has
 * a key (its cause, e.g. "source:radarr") and one sentence.
 *
 *   - Raising a key the first time shows an 8 s toast and adds the Notice to
 *     the list behind the rail's "N notices" entry. Raising it again with
 *     the same sentence changes nothing (so a repeating failure doesn't
 *     re-toast); with a new sentence, the cause changed: the Notice is
 *     updated, shown again and un-dismissed.
 *   - A Notice clears itself when its cause clears: whoever raised it
 *     clears the same key.
 *   - Dismiss (a Menu row on the Notices page) hides one from the list and
 *     the rail count until its cause changes, that is until it is cleared
 *     and raised again, or raised with a different sentence.
 *   - Toasts are shown one at a time, 8 s each, and are held while a
 *     playback session is on: one that was showing, or raised meanwhile,
 *     appears for its full 8 s once the session ends.
 *   - Nothing is persisted.
 *
 * Time is the Clock port's monotonic ms, passed in; this module has no
 * ports. The core owns one and exposes it to the rest of the core as
 * bs_core_notice_raise / bs_core_notice_clear (core_internal.h).
 */
#ifndef BS_NOTICES_H
#define BS_NOTICES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct bs_notices bs_notices;

bs_notices *bs_notices_new(void);
void bs_notices_free(bs_notices *n);

/* Each returns true when what the Household sees may have changed. */
bool bs_notices_raise(bs_notices *n, const char *key, const char *sentence);
bool bs_notices_clear(bs_notices *n, const char *key);
bool bs_notices_dismiss(bs_notices *n, const char *key);

/* The listed (not dismissed) Notices, oldest first. */
size_t bs_notices_count(const bs_notices *n);
const char *bs_notices_key_at(const bs_notices *n, size_t index);
const char *bs_notices_sentence_at(const bs_notices *n, size_t index);
/* The sentence of an active Notice (dismissed or not), or NULL. */
const char *bs_notices_sentence(const bs_notices *n, const char *key);

/* Brings the toast up to date at `now_ms`: ends one that ran its 8 s, starts
 * the next waiting one unless `hold` (a playback session is on), and hides
 * one that is showing while `hold`. True when the toast changed. */
bool bs_notices_sync(bs_notices *n, int64_t now_ms, bool hold);
/* The sentence on the toast now, or NULL. */
const char *bs_notices_toast(const bs_notices *n);
/* When the showing toast ends (monotonic ms), or -1. */
int64_t bs_notices_next_deadline_ms(const bs_notices *n);

#endif
