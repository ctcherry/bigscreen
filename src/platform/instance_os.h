/*
 * The per-OS primitives under single instance (instance.h; ADR 0011,
 * ADR 0012). instance.c holds the policy over these; each OS implements
 * them once: instance_os_posix.c (an flock and a Unix socket in the runtime
 * dir) and instance_os_win32.c (a named mutex and a window message).
 *
 * Everything here is process-wide state, used from one thread except the
 * listener's callback.
 */
#ifndef BS_PLATFORM_INSTANCE_OS_H
#define BS_PLATFORM_INSTANCE_OS_H

#include <stdbool.h>

#include "core/paths.h"
#include <stddef.h>

#define BS_INSTANCE_TOKEN_MAX 256 /* an activation token, with its NUL */

typedef enum bs_instance_lock {
    BS_INSTANCE_LOCK_ACQUIRED,    /* this process is the instance now */
    BS_INSTANCE_LOCK_HELD,        /* another process is; try again later */
    BS_INSTANCE_LOCK_UNAVAILABLE, /* no lock can be had here at all */
} bs_instance_lock;

typedef enum bs_instance_raise {
    BS_INSTANCE_RAISE_ANSWERED,    /* the running instance took the request */
    BS_INSTANCE_RAISE_UNCONFIRMED, /* delivered, but no answer in time */
    BS_INSTANCE_RAISE_NO_ANSWER,   /* nobody to deliver it to */
} bs_instance_raise;

/* Tries once for the single-instance lock, without waiting. Once acquired
 * it also opens whatever a later raise_listen_start listens on, so a
 * second launch can find it. A sentence for the log goes to note (else
 * ""): why for UNAVAILABLE, a warning that raising won't work for an
 * ACQUIRED. */
bs_instance_lock bs_instance_os_lock_try(char *note, size_t size);
/* Lets go of this process's hold on the lock. Nothing when not held. */
void bs_instance_os_lock_release(void);

/* Asks the running instance to raise its window, carrying this launch's
 * activation token (opaque; the xdg-activation token on Linux, none on
 * Windows). Waits up to timeout_ms for the answer. */
bs_instance_raise bs_instance_os_raise_send(int timeout_ms);
/* What a second launch talks to, for the log (e.g. a socket's path). */
const char *bs_instance_os_raise_endpoint(void);

/* Starts taking raise requests; cb gets each request's token ("" for none),
 * on any thread. false when there is nothing to listen on (no lock, or the
 * listening end couldn't be opened). */
bool bs_instance_os_raise_listen_start(void (*cb)(const char *token));
/* Stops taking requests and closes this process's listening end, started
 * or not. Nothing when there's none. */
void bs_instance_os_raise_listen_stop(void);
/* Removes what a second launch would find (a socket file), when this
 * process made it. Only for whoever still holds the lock. */
void bs_instance_os_raise_endpoint_remove(void);

/* This host's folders, as the app finds them (the core's rule,
 * core/paths.h): the log for bs_instance_say, the cache (the display-mode
 * marker) for the watcher. On POSIX bs_paths_from_env over getenv, which
 * is libc only, so the Supervisor may call it; on Windows bs_host_paths.
 * false when the folders can't be found. Free with bs_paths_free. */
bool bs_instance_os_paths(bs_paths *out);
/* Sleeps for ms milliseconds. */
void bs_instance_os_sleep_ms(int ms);

#endif
