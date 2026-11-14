/*
 * The keys overlay (Windows ticket 36): the model's `help` part, drawn over
 * everything (the screen, the rail, an overlay, a film) on a strong dim.
 * Two columns between BS_CONTENT_LEFT and BS_CONTENT_RIGHT: navigation on
 * the left, playback and the app on the right, the current group's heading
 * in the accent. Each row is a label and its keys as keycaps; keycaps that
 * don't fit the row end in "+N". The model's build line (ticket 164) sits
 * small and dim in the bottom right corner, on the footer's baseline
 * (help_layout.h). The renderer calls it only while the model says it
 * is up, so it costs nothing while closed.
 */
#ifndef BS_UI_HELP_OVERLAY_H
#define BS_UI_HELP_OVERLAY_H

#include "core/screen_model.h"
#include "ui/text.h"

void bs_help_overlay_draw(bs_text *text, const bs_screen_model *model);

#endif
