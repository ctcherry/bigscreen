/*
 * The generated title card: what stands in for a poster when Radarr has
 * none. A dark vertical gradient with the title (wrapped, centred) and the
 * year, in the shipped Inter SemiBold, drawn with FreeType. Thread-safe
 * (one shared face behind a lock); call from worker threads.
 */
#ifndef BS_PLATFORM_ART_TITLECARD_H
#define BS_PLATFORM_ART_TITLECARD_H

#include <stdbool.h>

#include "platform/art_image.h"

/* An RGB card w x h. `font_path` is a TTF; without a usable font the card
 * is the gradient alone. `year` 0 = none. */
bs_image bs_title_card(const char *font_path, const char *title, int year, int w, int h);
/* Frees the shared face (at exit). */
void bs_title_card_shutdown(void);

#endif
