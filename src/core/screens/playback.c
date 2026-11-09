/*
 * The playback screen: a screen (not an overlay) pushed by the Playback
 * Controller (core/playback.h) over the page Play was pressed on. The
 * session lives in the controller; this screen is its input and its part
 * of the Screen Model (model->playback). It takes every Action, presses
 * and releases (for hold-to-scrub and Shift), so nothing reaches the page,
 * the rail or the Menu beneath. What each one does (the Playback Overlay,
 * seeking, Back) is bs_playback_on_input's (playback_overlay.c).
 *
 * While a start-failure message shows, OK and Back both return to the page.
 * During the display-switch hold only Back and stop apply (ticket 10).
 */
#include "core/core_internal.h"
#include "core/playback.h"
#include "core/screens/screen.h"

static void leave(bs_core *core, bs_screen *screen)
{
    /* Popped some other way than by the controller (the core closing). */
    bs_playback_abandon(core, bs_core_playback(core));
}

static bool on_action(bs_core *core, bs_screen *screen, const bs_action_event *event)
{
    bs_playback *p = bs_core_playback(core);
    if (bs_playback_holding(p)) {
        /* The hold (ticket 10): Back or stop ends it and puts the display
         * back; nothing else applies until audio and video start. */
        if (event->phase == BS_ACTION_PRESS && (event->action == BS_ACTION_BACK || event->action == BS_ACTION_STOP))
            bs_playback_stop(core, p);
        return true;
    }
    bs_playback_on_input(core, p, event);
    return true;
}

static void build_model(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    bs_playback_build_model(bs_core_playback(core), model);
}

const bs_screen_ops bs_screen_playback = {
    .name = "playback",
    .leave = leave,
    .on_action = on_action,
    .build_model = build_model,
    .wants_releases = true,
};
