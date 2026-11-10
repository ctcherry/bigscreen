/*
 * The Windows half of single instance that the window needs (ADR 0011);
 * the rest is instance.h. Windows-only: include it only from _win32 files.
 *
 * A second launch finds the running app by its window class, so the app's
 * window must have the class bs_instance_win32_window_class names: register
 * it with SDL_RegisterApp before SDL_Init. Raise requests arrive as a
 * window message, caught by a subclass of that window, so the listener
 * (bs_instance_listen_start) has nothing to catch them with until the
 * window is handed over here. Everything runs on the window's thread.
 *
 * The same subclass takes the session's end (log off, shut down), which
 * SDL3 drops (ADR 0011): WM_QUERYENDSESSION is always answered TRUE, so
 * bigscreen never blocks it, and WM_ENDSESSION runs the session-end hook
 * before it returns, since Windows may end the process as soon as it has.
 */
#ifndef BS_PLATFORM_INSTANCE_WIN32_H
#define BS_PLATFORM_INSTANCE_WIN32_H

#include <stdbool.h>
#include <stddef.h>

/* "bigscreen-<key>" in UTF-8, where <key> names this data folder. false
 * when there is no data folder to name (then there is no lock either). */
bool bs_instance_win32_window_class(char *out, size_t size);

/* The app's window (an HWND) once it is open, or NULL as it goes. While
 * listening, the window is subclassed to take raise requests; NULL takes
 * the subclass off. Call it on the window's thread. */
void bs_instance_win32_set_window(void *hwnd);

/* Run once, on the window's thread, when WM_ENDSESSION says the session
 * really is ending: it must save what needs saving and put the Display
 * back before it returns. The window is subclassed for it whether or not
 * the app listens for raise requests. NULL unhooks. */
void bs_instance_win32_on_session_end(void (*hook)(void *ctx), void *ctx);

#endif
