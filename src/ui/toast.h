/*
 * The Notice toast: chrome in the top-right corner (an amber dot and the
 * sentence, one or two lines), drawn over the screen like the rail. It can't
 * be focused. The core decides when it shows (8 s, never during playback:
 * the model's notices.toast is NULL then); the renderer only draws it.
 */
#ifndef BS_UI_TOAST_H
#define BS_UI_TOAST_H

#include "core/screen_model.h"
#include "ui/text.h"

void bs_toast_draw(bs_text *text, const bs_screen_model *model);

#endif
