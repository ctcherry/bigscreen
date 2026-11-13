/*
 * Whether the loop thread is inside a call into the core, for the
 * session's end (UL-15). On Windows WM_ENDSESSION reaches the window's
 * subclass on the loop thread whenever that thread takes sent messages,
 * which includes while it waits inside a call into the core: the
 * Playback Controller's synchronous mode switch (ChangeDisplaySettingsExW
 * sends WM_DISPLAYCHANGE and takes sent messages meanwhile). Closing the
 * session there would re-enter the controller mid-switch. So the loop
 * counts its calls into the core (input, ticks, the workers' drains,
 * closing), and the session's end closes the session at once only
 * outside them; inside, the close is due when the outermost call
 * returns. The caller (app_os_win32.c) puts the Display back at once
 * either way.
 *
 * Pure, so tests/ui/ runs it on every OS; loop.c keeps one per loop.
 */
#ifndef BS_UI_CORE_CALLS_H
#define BS_UI_CORE_CALLS_H

#include <stdbool.h>

typedef struct bs_core_calls {
    int depth;        /* calls into the core under way (they nest) */
    bool end_pending; /* the session's end came during one */
} bs_core_calls;

void bs_core_calls_enter(bs_core_calls *c);
/* The call returned. True when it was the outermost one and the session
 * ended meanwhile: close the session now (once; the request is used up). */
bool bs_core_calls_leave(bs_core_calls *c);
/* The session is ending. True: close the session now. False: inside a
 * call into the core; bs_core_calls_leave says when. */
bool bs_core_calls_end_session(bs_core_calls *c);

#endif
