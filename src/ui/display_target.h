/*
 * Which Display the window is on, for the Display Mode Switcher's default
 * Display (ADR 0012): the loop tells it once the first frame is up (or at
 * the first press, if that comes sooner: before any switch) and again
 * whenever the window moves to another Display.
 *
 *   display_target_linux.c  nothing: the Wayland backend's default is
 *                           unchanged.
 *   display_target_win32.c  hands the window's HMONITOR to the Win32
 *                           backend (bs_display_win32_follow_monitor), so
 *                           the Display switched is the one the window is
 *                           on, not the primary, and tells the Display
 *                           adapter, whose Display's name otherwise sticks
 *                           once found (bs_display_adapter_follow_default).
 */
#ifndef BS_UI_DISPLAY_TARGET_H
#define BS_UI_DISPLAY_TARGET_H

#include <SDL3/SDL.h>

struct bs_display_adapter;

/* The window is up, or now on another Display. `display` may be NULL. */
void bs_ui_display_target(SDL_Window *window, struct bs_display_adapter *display);

#endif
