/*
 * Carrying out keep_awake.h's holds beside SDL_DisableScreenSaver, which
 * the loop calls first (ADR 0012):
 *
 *   keep_awake_linux.c  nothing: SDL's inhibit (the screensaver D-Bus
 *                       interface) already holds the session's idle.
 *   keep_awake_win32.c  SetThreadExecutionState with ES_SYSTEM_REQUIRED
 *                       too. SDL3's own call asks only ES_DISPLAY_REQUIRED,
 *                       which keeps the display on but not, on every power
 *                       plan, the PC from sleeping; and the bench's
 *                       standby phase lets go of the display alone.
 *
 * Call it on the loop thread, right after SDL_DisableScreenSaver or
 * SDL_EnableScreenSaver: the execution state is the calling thread's, and
 * each call replaces SDL's.
 */
#ifndef BS_UI_KEEP_AWAKE_OS_H
#define BS_UI_KEEP_AWAKE_OS_H

#include "ui/keep_awake.h"

void bs_ui_keep_awake_os(bs_keep_awake k);

#endif
