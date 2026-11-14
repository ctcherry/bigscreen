/*
 * The watcher (spec module 10, ADR 0006, ADR 0011): what puts the display
 * back after the app exits for any reason, a crash included. It is
 * platform-private. On Linux (watcher_linux.c) it is the Supervisor: a
 * plain launch runs it from main(), after bs_instance_acquire and before
 * anything initialises SDL, GL or libmpv. It links only the display
 * library (src/display/, which links only libwayland-client), the instance
 * layer (platform/instance.h) and libc: no core or SDL headers. Windows has
 * none (the OS reverts the mode; ADR 0011).
 *
 *   - It forks. The child carries on into the app and inherits the lock
 *     and the listening socket (the instance layer's), so both outlive a
 *     killed parent.
 *   - The parent forwards SIGTERM and SIGINT to the child, and SIGHUP as
 *     SIGTERM (the app has no SIGHUP handler), and waits, on the child
 *     itself (a pidfd) as well as on the "closing" pipe below, so a process
 *     that inherited the pipe can't hold up the restore. The child ignores
 *     SIGHUP, so a closing terminal (SIGHUP to the whole process group)
 *     ends it through that SIGTERM and its closing save. When the child has
 *     exited, a leftover display-mode marker is put back
 *     (bs_display_restore_marker) before anything is written, and the parent
 *     exits with the child's status (128 + the signal if it was killed; 1 if
 *     there was no status to be had). It never restarts the app. SIGCHLD is
 *     set to its default before the fork, whatever the launcher left.
 *
 *   - "closing": the app tells the parent over a pipe when it is about to
 *     finish a slow exit (bs_instance_closing runs the hook this sets). The
 *     parent restores the marker, unlinks the socket and releases the lock
 *     at once, and then only waits for the child's status; it skips its
 *     exit-time restore and unlink, which would by then touch a newer
 *     instance's files.
 *
 * Without the lock (no usable $XDG_RUNTIME_DIR) it still supervises.
 * It writes its few lines to stderr and to the log file (bs_instance_say).
 */
#ifndef BS_CLI_WATCHER_H
#define BS_CLI_WATCHER_H

#include "display/timeouts.h" /* BS_DISPLAY_SUPERVISOR_RESTORE_MS */

/* Returns -1 in the child, which carries on into the app; otherwise the
 * exit code the parent should exit with. */
int bs_watcher_start(void);

#endif
