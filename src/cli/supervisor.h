/*
 * The Supervisor (spec module 17, ADR 0006). A plain launch of `bigscreen`
 * runs this first, from main(), before anything initialises SDL, GL or
 * libmpv. It links only the display library (src/display/, which links only
 * libwayland-client) and libc: no core or SDL headers.
 *
 *   - Single instance: an flock on <runtime dir>/bigscreen.lock and a Unix
 *     socket, <runtime dir>/bigscreen.sock, beside it. The runtime dir is
 *     $XDG_RUNTIME_DIR, or $XDG_RUNTIME_DIR/app/$FLATPAK_ID inside the
 *     Flatpak (the only part of it two sandboxes of one app share). A
 *     second launch connects, sends "raise\n" (and "token=<t>\n" with its
 *     $XDG_ACTIVATION_TOKEN), and exits 0. If the lock is held but nobody
 *     answers (the app is just closing), it waits up to
 *     BS_SUPERVISOR_LOCK_WAIT_MS for the lock and then launches.
 *   - It forks. The child carries on into the app and inherits the
 *     listening socket (bs_supervisor_listen_fd; the raise listener accepts
 *     on it) and the lock, so both outlive a killed parent.
 *   - The parent forwards SIGTERM, SIGINT and SIGHUP to the child and waits.
 *     When the child has exited, a leftover display-mode marker is put back
 *     (bs_display_restore_marker), and the parent exits with the child's
 *     status (128 + the signal if it was killed). It never restarts the app.
 *
 *   - "closing": the app tells the parent over a pipe when it is about to
 *     finish a slow exit (see bs_supervisor_closing). The parent restores the
 *     marker, unlinks the socket and releases the lock at once, and then
 *     only waits for the child's status; it skips its exit-time restore and
 *     unlink, which would by then touch a newer instance's files.
 *
 * With no usable $XDG_RUNTIME_DIR it still supervises, without the lock.
 * It writes its few lines to stderr and to the log file.
 */
#ifndef BS_CLI_SUPERVISOR_H
#define BS_CLI_SUPERVISOR_H

#include <stdbool.h>

#define BS_SUPERVISOR_LOCK_WAIT_MS 12000    /* a closing app may take its 10 s restore */
#define BS_SUPERVISOR_RESTORE_TIMEOUT_MS 10000 /* KWin answers in ~10 ms */

/* True for a plain launch: no arguments but --config <path>. Everything
 * else (--check, paths, display-modes, --sync-once, --help, bad usage)
 * runs without the supervisor. */
bool bs_supervisor_is_launch(int argc, char **argv);

/* Returns -1 in the child, which carries on into the app; otherwise the
 * exit code the process should exit with (the parent, or a second launch). */
int bs_supervisor_launch(void);

/* In the child: the listening socket for "raise" requests, or -1. */
int bs_supervisor_listen_fd(void);

/* In the child, once the app has saved its Resume Point and put the display
 * back and its raise listener is stopped: tells the Supervisor "closing"
 * and closes this process's copies of the lock and socket. The Supervisor
 * then restores any leftover marker, removes the socket and releases the
 * lock, so a new launch starts fresh while this process finishes a slow
 * (kernel-blocked) exit. Does nothing when unsupervised; once is enough. */
void bs_supervisor_closing(void);

#endif
