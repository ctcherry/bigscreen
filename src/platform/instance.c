/* Single instance; see instance.h. Shared by every OS: ISO C only, the OS
 * through instance_os.h, files through osfile.h. */
#include "platform/instance.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "osfile/osfile.h"

/* The latest raise request, for the loop. The listener writes it from its
 * own thread; a tiny spin lock is enough for a copy of 256 bytes a few
 * times a second at most. */
static atomic_flag request_busy = ATOMIC_FLAG_INIT;
static bool request_pending;
static char request_token[BS_INSTANCE_TOKEN_MAX];
static _Atomic(void (*)(void)) wake_fn;
static void (*release_hook)(void);

/* One line to stderr and, if its folder exists, the log, spelled as the
 * app's log sink spells it (bs_osfile_log_write). The log is opened per
 * line: the app may rotate it meanwhile. */
void bs_instance_say(const char *level, const char *fmt, ...)
{
    char msg[512], stamp[BS_OSFILE_LOG_STAMP_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    bs_osfile_log_stamp(stamp);
    bs_osfile_log_write(stderr, stamp, level, "supervisor", msg);
    bs_paths paths;
    if (!bs_instance_os_paths(&paths))
        return;
    FILE *f = bs_osfile_open_append(paths.log_file, 0600);
    if (f) {
        bs_osfile_log_write(f, stamp, level, "supervisor", msg);
        fclose(f);
    }
    bs_paths_free(&paths);
}

bool bs_instance_is_launch(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--config") == 0 && i + 1 < argc && argv[i + 1][0])
            i++;
        else if (strncmp(argv[i], "--config=", 9) != 0 || !argv[i][9])
            return false;
    }
    return true;
}

int bs_instance_acquire(void)
{
    char note[512];
    for (int waited = 0;; waited += 50) {
        switch (bs_instance_os_lock_try(note, sizeof note)) {
        case BS_INSTANCE_LOCK_ACQUIRED:
            if (note[0])
                bs_instance_say("warn", "%s", note);
            return -1; /* held for the life of the process, or until closing */
        case BS_INSTANCE_LOCK_UNAVAILABLE:
            bs_instance_say("warn", "%s; running without the single-instance lock", note);
            return -1;
        case BS_INSTANCE_LOCK_HELD:
            break;
        }
        bs_instance_raise r = bs_instance_os_raise_send(BS_INSTANCE_RAISE_TIMEOUT_MS);
        if (r != BS_INSTANCE_RAISE_NO_ANSWER) {
            if (r == BS_INSTANCE_RAISE_UNCONFIRMED)
                bs_instance_say("warn", "bigscreen is running but didn't confirm the raise");
            bs_instance_say("info", "bigscreen is already running; asked it to come to the front");
            return 0;
        }
        if (waited >= BS_INSTANCE_LOCK_WAIT_MS) {
            bs_instance_say("error", "bigscreen is already running but doesn't answer on %s",
                            bs_instance_os_raise_endpoint());
            return 1;
        }
        bs_instance_os_sleep_ms(50);
    }
}

/* A request from a second launch (the listener's thread). */
static void on_raise(const char *token)
{
    while (atomic_flag_test_and_set_explicit(&request_busy, memory_order_acquire)) {
    }
    request_pending = true;
    snprintf(request_token, sizeof request_token, "%s", token);
    atomic_flag_clear_explicit(&request_busy, memory_order_release);
    void (*wake)(void) = atomic_load(&wake_fn);
    if (wake)
        wake();
}

bool bs_instance_listen_start(void) { return bs_instance_os_raise_listen_start(on_raise); }

void bs_instance_listen_stop(void) { bs_instance_os_raise_listen_stop(); }

/* A request that came before the wake was set (the listener starts before
 * the loop's workers) wakes the loop now, which takes it on that raise
 * wake. A request racing this may wake twice; the second take finds
 * nothing. */
void bs_instance_set_wake(void (*wake)(void))
{
    atomic_store(&wake_fn, wake);
    if (!wake)
        return;
    while (atomic_flag_test_and_set_explicit(&request_busy, memory_order_acquire)) {
    }
    bool pending = request_pending;
    atomic_flag_clear_explicit(&request_busy, memory_order_release);
    if (pending)
        wake();
}

bool bs_instance_take(char token[BS_INSTANCE_TOKEN_MAX])
{
    while (atomic_flag_test_and_set_explicit(&request_busy, memory_order_acquire)) {
    }
    bool pending = request_pending;
    if (pending)
        memcpy(token, request_token, BS_INSTANCE_TOKEN_MAX);
    request_pending = false;
    atomic_flag_clear_explicit(&request_busy, memory_order_release);
    return pending;
}

void bs_instance_set_release_hook(void (*hook)(void)) { release_hook = hook; }

void bs_instance_closing(void (*put_back)(void *ctx), void *ctx)
{
    /* Stop answering first: the Display's put-back can take seconds, and a
     * relaunch answered "ok" meanwhile would end with nothing on screen.
     * Unanswered, it waits for the lock and starts fresh (PL-11). */
    bs_instance_os_raise_listen_stop();
    if (put_back)
        put_back(ctx);
    bs_instance_os_lock_release();
    void (*hook)(void) = release_hook;
    release_hook = NULL;
    if (hook)
        hook();
}
