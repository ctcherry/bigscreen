/* What the loop keeps awake; see keep_awake.h. */
#include "ui/keep_awake.h"

bs_keep_awake bs_keep_awake_want(bool playing, bool bench, bool display_off)
{
    bool on = playing || bench;
    return (bs_keep_awake){.screensaver = on, .display = on && !(bench && display_off), .system = on};
}

bool bs_keep_awake_same(bs_keep_awake a, bs_keep_awake b)
{
    return a.screensaver == b.screensaver && a.display == b.display && a.system == b.system;
}

bool bs_keep_awake_any(bs_keep_awake k) { return k.screensaver || k.display || k.system; }
