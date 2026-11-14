/* Whether the window can be seen; see visibility.h. */
#include "ui/visibility.h"

void bs_visibility_event(bs_visibility *v, bool shows) { v->event_hidden = !shows; }

bool bs_visibility_hidden(const bs_visibility *v) { return v->event_hidden || v->minimized || v->display_off; }

bool bs_visibility_display_state_off(uint32_t state) { return state == 0; }

const char *bs_visibility_why(const bs_visibility *v)
{
    if (v->display_off)
        return "the display is off";
    if (v->minimized)
        return "the window is minimised";
    return "the window is hidden";
}
