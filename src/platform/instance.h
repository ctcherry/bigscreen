/*
 * Single instance, raise-to-front and closing (spec module 9, ADR 0006,
 * ADR 0011). The policy, written once over the per-OS primitives in
 * instance_os.h. libc only: a plain launch runs bs_instance_acquire from
 * main(), before anything initialises SDL, GL or libmpv.
 *
 *   - A plain launch takes the single-instance lock. If another instance
 *     holds it, this launch asks it to raise its window (carrying the
 *     launch's activation token) and exits 0. If the lock is held but
 *     nobody answers (the app is just closing), it waits up to
 *     BS_INSTANCE_LOCK_WAIT_MS for the lock and then launches.
 *   - The app listens for raise requests. Requests that arrive together
 *     count as one; each wakes the loop (bs_instance_set_wake), which
 *     takes it on its own thread (bs_instance_take).
 *   - Closing: once the window is gone and the Resume Point saved, the app
 *     stops listening, puts the Display back and lets go of the lock, in
 *     that order (bs_instance_closing), before a teardown that may hang. A
 *     relaunch meanwhile gets no answer, waits for the lock and starts
 *     fresh rather than raising the dying app.
 *
 * On Linux the lock is $XDG_RUNTIME_DIR/bigscreen.lock with bigscreen.sock
 * beside it ($XDG_RUNTIME_DIR/app/$FLATPAK_ID/ in the Flatpak); see
 * instance_os_posix.c. On Windows it is the mutex
 * Local\bigscreen-<SID>-<key>, one per data folder, and a second launch
 * raises the window with a window message; see instance_os_win32.c and
 * instance_win32.h. The watcher around the app (cli/watcher.h) is
 * platform-private.
 */
#ifndef BS_PLATFORM_INSTANCE_H
#define BS_PLATFORM_INSTANCE_H

#include <stdbool.h>

#include "display/timeouts.h" /* BS_INSTANCE_LOCK_WAIT_MS: outlasts a closing app's hold */
#include "platform/instance_os.h"

#define BS_INSTANCE_RAISE_TIMEOUT_MS 2000 /* for the running app's answer */

/* True for a plain launch: no arguments but --config <path>. Everything
 * else (--check, paths, display-modes, --sync-once, --help, bad usage)
 * runs without the lock. */
bool bs_instance_is_launch(int argc, char **argv);

/* Takes the lock, or hands off to the running instance. -1 when this
 * process carries on into the app (with the lock, or without it when none
 * can be had); otherwise the exit code: 0 after a raise, 1 when the
 * running instance never answered nor let go. */
int bs_instance_acquire(void);

/* Starts listening for raise requests; false when there's nothing to
 * listen on (no lock). */
bool bs_instance_listen_start(void);
/* Stops listening. Safe to call again, or when not listening. */
void bs_instance_listen_stop(void);
/* Called after each request, on any thread; NULL to unhook. Called once
 * here too when a request is already waiting. */
void bs_instance_set_wake(void (*wake)(void));
/* True once per request (requests that arrive together count as one). The
 * request's activation token, or "", goes to token. */
bool bs_instance_take(char token[BS_INSTANCE_TOKEN_MAX]);

/* The closing order, once the window is gone and the Resume Point saved:
 * stop listening, put_back(ctx) (put the Display back; may be NULL), let
 * go of the lock, then the release hook. Once is enough; does nothing more
 * when nothing is held. */
void bs_instance_closing(void (*put_back)(void *ctx), void *ctx);
/* A watcher's hook, run by bs_instance_closing once the lock is let go
 * (Linux: tells the watcher "closing"). NULL to clear. */
void bs_instance_set_release_hook(void (*hook)(void));

/* A line for stderr and the log, for code that runs before the core's
 * log (the instance, the watcher). level is "info", "warn" or "error". */
void bs_instance_say(const char *level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

#endif
