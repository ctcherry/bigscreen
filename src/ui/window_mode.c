/* Fullscreen or a normal window; see window_mode.h. */
#include "ui/window_mode.h"

void bs_window_mode_init(bs_window_mode *m, bool fullscreen)
{
    *m = (bs_window_mode){.fullscreen = fullscreen,
                          .reasserted_ms = -1,
                          .checks = {-1, -1, -1},
                          .late_check_ms = BS_WINDOW_MODE_LATE_CHECK_MS};
}

void bs_window_mode_set_relock(bs_window_mode *m, double longest_relock_ms)
{
    m->late_check_ms =
        longest_relock_ms <= 0 ? BS_WINDOW_MODE_LATE_CHECK_MS : longest_relock_ms + BS_WINDOW_MODE_LATE_MARGIN_MS;
}

/* On top exactly while fullscreen and focused: what to ask to get there. */
static unsigned topmost_ops(bs_window_mode *m)
{
    bool want = m->fullscreen && m->focused;
    if (want == m->topmost)
        return 0;
    m->topmost = want;
    return want ? BS_WM_TOPMOST : BS_WM_NOT_TOPMOST;
}

unsigned bs_window_mode_toggle(bs_window_mode *m, bool text_input)
{
    if (text_input)
        return 0;
    m->fullscreen = !m->fullscreen;
    m->reasserted_ms = -1;
    m->checks[0] = m->checks[1] = m->checks[2] = -1;
    /* Off the top before leaving; on top before entering, so SDL's enter
     * already places it there. */
    unsigned ops = topmost_ops(m);
    return ops | (m->fullscreen ? BS_WM_ENTER : BS_WM_LEAVE) | BS_WM_RAISE;
}

unsigned bs_window_mode_focus(bs_window_mode *m, bool focused)
{
    m->focused = focused;
    return topmost_ops(m);
}

unsigned bs_window_mode_left(bs_window_mode *m, bool still, double now)
{
    if (!m->fullscreen || still)
        return 0; /* asked for, or already undone by a toggle */
    if (m->reasserted_ms >= 0 && now - m->reasserted_ms < BS_WINDOW_MODE_FIGHT_MS) {
        /* Put back once and left again at once: the window manager (or
         * the user through it) wants a window. Follow. */
        m->fullscreen = false;
        m->reasserted_ms = -1;
        return topmost_ops(m);
    }
    m->reasserted_ms = now;
    return BS_WM_ENTER | topmost_ops(m);
}

unsigned bs_window_mode_entered(bs_window_mode *m)
{
    if (m->fullscreen)
        return 0;
    m->fullscreen = true;
    return topmost_ops(m);
}

void bs_window_mode_display_changed(bs_window_mode *m, double now)
{
    if (!m->fullscreen)
        return;
    /* At once, a little later, and once more after the TV and AVR have
     * re-locked (several seconds after the switch returns). */
    m->checks[0] = now;
    m->checks[1] = now + BS_WINDOW_MODE_RECHECK_MS;
    m->checks[2] = now + m->late_check_ms;
}

double bs_window_mode_next_check(const bs_window_mode *m)
{
    double next = -1;
    for (int i = 0; i < BS_WINDOW_MODE_CHECKS; i++)
        if (m->checks[i] >= 0 && (next < 0 || m->checks[i] < next))
            next = m->checks[i];
    return next;
}

bool bs_window_mode_check_due(bs_window_mode *m, double now)
{
    for (int i = 0; i < BS_WINDOW_MODE_CHECKS; i++) {
        if (m->checks[i] >= 0 && m->checks[i] <= now) {
            m->checks[i] = -1;
            return m->fullscreen;
        }
    }
    return false;
}

unsigned bs_window_mode_checked(bs_window_mode *m, bool intact)
{
    if (!m->fullscreen || intact)
        return 0;
    /* Put it all back: SDL's enter re-applies the style, the display's
     * rect and the z-order (on top if it should be). */
    if (m->focused)
        m->topmost = true;
    return (m->focused ? BS_WM_TOPMOST : 0) | BS_WM_ENTER;
}

void bs_window_mode_placed(bs_window_mode *m, bs_window_rect r)
{
    if (m->fullscreen || r.w <= 0 || r.h <= 0)
        return;
    m->rect = r;
    m->have_rect = true;
}

bs_window_rect bs_window_mode_windowed_rect(const bs_window_mode *m, bs_window_rect usable)
{
    if (m->have_rect)
        return m->rect;
    int w = usable.w * 2 / 3, h = usable.h * 2 / 3;
    return (bs_window_rect){usable.x + (usable.w - w) / 2, usable.y + (usable.h - h) / 2, w, h};
}
