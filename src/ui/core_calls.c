/* Whether the loop thread is inside a call into the core (core_calls.h). */
#include "ui/core_calls.h"

void bs_core_calls_enter(bs_core_calls *c) { c->depth++; }

bool bs_core_calls_leave(bs_core_calls *c)
{
    if (c->depth > 0)
        c->depth--;
    if (c->depth > 0 || !c->end_pending)
        return false;
    c->end_pending = false;
    return true;
}

bool bs_core_calls_end_session(bs_core_calls *c)
{
    if (c->depth == 0)
        return true;
    c->end_pending = true;
    return false;
}
