/*
 * LD_PRELOAD shim for tools/check-mpv-dr.sh (Linux only, never shipped).
 *
 * It holds bigscreen's loop thread where Windows blocks it, so a libmpv
 * render thread that mpv waits on without a timeout (direct rendering
 * under MPV_RENDER_PARAM_ADVANCED_CONTROL) shows up as a hang here too.
 *
 * Our own functions are static and called directly inside the executable,
 * so they can't be interposed. The holds hang on calls into shared
 * libraries made on the loop thread at those moments instead:
 *
 *   BS_HOLD_SWITCH_MS  The pre-play display switch. playback_switch.c's
 *                      ask_switch() logs "<fps> fps...: switching WxH@R Hz
 *                      to T Hz" on the loop thread just before it calls the
 *                      Display port's request_mode, which on Windows runs
 *                      the mode change synchronously (about 1.5 s on
 *                      winbox). The log sink writes each line with
 *                      fprintf(stderr, ...) on the calling thread
 *                      (platform/log_sink.c), so the shim's fprintf holds
 *                      the thread after that line, before the request: the
 *                      early switch (before libmpv loads the file) and the
 *                      one at the first frame (while the decoder runs).
 *   BS_HOLD_QUIT_MS    Just before the closing stop. bs_pb_finish logs
 *                      "playback: closing: Resume Point of ... saved" (debug)
 *                      after it writes the Resume Point to state.db and
 *                      before it stops the Player, on the loop thread. A
 *                      block there (a slow SQLite write, a synchronous
 *                      mpv_get_property, anything) leaves the decoder parked
 *                      in DR's dispatch when the stop reaches mpv's core,
 *                      and the loop then only waits for events: the
 *                      deadlock, every time instead of now and then.
 *   BS_HOLD_STOP_MS    The display restore after the closing stop: the loop
 *                      calls SDL_EnableScreenSaver right after it
 *                      (loop.c's hold_awake), where Windows puts the mode
 *                      back synchronously.
 *
 * Each hold writes "### loop_hold: ..." to stderr, which the script counts.
 * The constructor also allows any process to ptrace this one (Yama
 * ptrace_scope 1), so eu-stack or gdb can dump a hung run's threads.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>

static int env_ms(const char *name)
{
    const char *v = getenv(name);
    return v ? atoi(v) : 0;
}

static void say(const char *what, int ms)
{
    char line[160];
    int n = snprintf(line, sizeof line, "### loop_hold: holding the loop thread %d ms at %s\n", ms, what);
    if (n > 0)
        (void)!write(2, line, (size_t)n < sizeof line ? (size_t)n : sizeof line - 1);
}

static void hold(const char *what, int ms)
{
    say(what, ms);
    struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000L};
    while (nanosleep(&t, &t) != 0)
        ;
}

/* The log lines above. Lines go to stderr and then to the log file; only
 * the stderr one holds. */
static void maybe_hold(FILE *stream, const char *fmt, va_list ap)
{
    if (stream != stderr)
        return;
    int switch_ms = env_ms("BS_HOLD_SWITCH_MS"), quit_ms = env_ms("BS_HOLD_QUIT_MS");
    if (switch_ms <= 0 && quit_ms <= 0)
        return;
    char line[1024];
    vsnprintf(line, sizeof line, fmt, ap);
    if (switch_ms > 0 && strstr(line, " display: ") && strstr(line, " fps") && strstr(line, ": switching ") &&
        strstr(line, " Hz to "))
        hold("the display switch", switch_ms);
    if (quit_ms > 0 && strstr(line, " playback: closing: Resume Point of "))
        hold("the closing stop", quit_ms);
}

int fprintf(FILE *stream, const char *fmt, ...)
{
    va_list ap, cp;
    va_start(ap, fmt);
    va_copy(cp, ap);
    int n = vfprintf(stream, fmt, ap);
    va_end(ap);
    fflush(stream);
    maybe_hold(stream, fmt, cp);
    va_end(cp);
    return n;
}

/* The same, for a build with _FORTIFY_SOURCE. */
int __vfprintf_chk(FILE *stream, int flag, const char *fmt, va_list ap);
int __fprintf_chk(FILE *stream, int flag, const char *fmt, ...);
int __fprintf_chk(FILE *stream, int flag, const char *fmt, ...)
{
    va_list ap, cp;
    va_start(ap, fmt);
    va_copy(cp, ap);
    int n = __vfprintf_chk(stream, flag, fmt, ap);
    va_end(ap);
    fflush(stream);
    maybe_hold(stream, fmt, cp);
    va_end(cp);
    return n;
}

/* SDL3 returns bool here. */
bool SDL_EnableScreenSaver(void)
{
    int ms = env_ms("BS_HOLD_STOP_MS");
    if (ms > 0)
        hold("the display restore after the stop", ms);
    bool (*real)(void) = (bool (*)(void))dlsym(RTLD_NEXT, "SDL_EnableScreenSaver");
    return real ? real() : false;
}

static void allow_ptrace(void) { prctl(PR_SET_PTRACER, PR_SET_PTRACER_ANY, 0, 0, 0); }

__attribute__((constructor)) static void loop_hold_init(void)
{
    allow_ptrace();
    pthread_atfork(NULL, NULL, allow_ptrace); /* the app runs in the supervisor's forked child */
}
