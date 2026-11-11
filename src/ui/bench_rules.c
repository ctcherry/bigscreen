/* The idle wakeup bar's rules; see bench_rules.h. */
#include "ui/bench_rules.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; }

static bool same_name(const char *a, const char *b)
{
    for (; *a && *b; a++, b++)
        if (lower((unsigned char)*a) != lower((unsigned char)*b))
            return false;
    return *a == *b;
}

/* A driver that starts its threads through the UCRT's _beginthreadex
 * counts as ours too; that too can only make the bar harder. */
bool bs_bench_module_is_ours(const char *module)
{
    static const char *const ours[] = {"bigscreen.exe", "SDL3.dll", "libmpv-2.dll", "ucrtbase.dll"};
    if (!module || !module[0] || strcmp(module, "?") == 0)
        return true;
    const char *base = module;
    for (const char *p = module; *p; p++)
        if (*p == '\\' || *p == '/')
            base = p + 1;
    for (size_t i = 0; i < sizeof ours / sizeof ours[0]; i++)
        if (same_name(base, ours[i]))
            return true;
    return false;
}

static bool is_digits(const char *s)
{
    if (!*s)
        return false;
    for (; *s; s++)
        if (*s < '0' || *s > '9')
            return false;
    return true;
}

bool bs_bench_comm_is_driver(const char *comm)
{
    if (!comm)
        return false;
    if (strncmp(comm, "llvmpipe-", 9) == 0 && is_digits(comm + 9))
        return true;
    /* Mesa's util_queue: "<process>:<queue><index>", e.g. gdrv, sh, shlo,
     * disk$, traceq. */
    const char *colon = strrchr(comm, ':');
    if (!colon || colon == comm)
        return false;
    const char *q = colon + 1, *p = q;
    while ((*p >= 'a' && *p <= 'z') || *p == '$' || *p == '_')
        p++;
    return p > q && is_digits(p);
}

bool bs_bench_comm_is_wayland_cursor(const char *comm)
{
    /* comm is cut at 15 characters; a full name starts the same way. */
    return comm && strncmp(comm, "wl_cursor_surfa", 15) == 0;
}

#define OTHERS "(others)"

static int find_module(const bs_bench_split *s, const char *name)
{
    for (int m = 0; m < s->module_n; m++)
        if (strcmp(s->modules[m].name, name) == 0)
            return m;
    return -1;
}

void bs_bench_split_init(bs_bench_split *s, double secs)
{
    memset(s, 0, sizeof *s);
    s->secs = secs;
}

static bool active(const bs_bench_split *s, long n)
{
    return s->secs > 0 && (double)n / s->secs >= BS_BENCH_DRIVER_ACTIVE_PER_S;
}

void bs_bench_split_add(bs_bench_split *s, const char *origin, bool ours, long n)
{
    if (n <= 0)
        return;
    if (ours) {
        s->ours += n;
        return;
    }
    s->driver += n;
    bool on = active(s, n);
    if (on)
        s->driver_threads++;
    const char *name = origin && origin[0] ? origin : "?";
    int at = find_module(s, name);
    if (at < 0 && s->module_n < BS_BENCH_MAX_MODULES) {
        at = s->module_n++;
        s->modules[at] = (bs_bench_module){0};
        snprintf(s->modules[at].name, sizeof s->modules[at].name, "%s", name);
    } else if (at < 0 && (at = find_module(s, OTHERS)) < 0) {
        /* Full: the least of them becomes "(others)", for the rest too. */
        at = s->module_n - 1;
        snprintf(s->modules[at].name, sizeof s->modules[at].name, OTHERS);
    }
    s->modules[at].threads++;
    s->modules[at].active += on;
    s->modules[at].n += n;
    /* Most wakeups first. */
    while (at > 0 && s->modules[at - 1].n < s->modules[at].n) {
        bs_bench_module t = s->modules[at - 1];
        s->modules[at - 1] = s->modules[at];
        s->modules[at] = t;
        at--;
    }
}

void bs_bench_split_add_compositor(bs_bench_split *s, long n)
{
    if (n > 0)
        s->compositor += n;
}

double bs_bench_split_compositor_per_s(const bs_bench_split *s) { return s->secs > 0 ? (double)s->compositor / s->secs : 0; }
double bs_bench_split_ours_per_s(const bs_bench_split *s) { return s->secs > 0 ? (double)s->ours / s->secs : 0; }
double bs_bench_split_driver_per_s(const bs_bench_split *s) { return s->secs > 0 ? (double)s->driver / s->secs : 0; }

bs_bench_driver bs_bench_split_driver(const bs_bench_split *s)
{
    return (bs_bench_driver){.known = s->secs > 0, .threads = s->driver_threads, .rate = bs_bench_split_driver_per_s(s)};
}

static const char *skip_space(const char *p)
{
    while (*p == ' ' || *p == '\t')
        p++;
    return p;
}

/* After "<name>=" (spaces allowed around the "="), or NULL. */
static const char *value_of(const char *p, const char *name)
{
    size_t len = strlen(name);
    if (strncmp(p, name, len) != 0)
        return NULL;
    p = skip_space(p + len);
    return *p == '=' ? skip_space(p + 1) : NULL;
}

bool bs_bench_parse_driver_baseline(const char *text, bs_bench_driver *out)
{
    if (!text)
        return false;
    bool have_threads = false, have_rate = false;
    long threads = 0;
    double rate = 0;
    const char *p = skip_space(text), *v;
    while (*p) {
        char *end;
        if ((v = value_of(p, "threads"))) {
            threads = strtol(v, &end, 10);
            if (end == v || threads < 0 || threads > 10000)
                return false;
            have_threads = true;
        } else if ((v = value_of(p, "rate"))) {
            rate = strtod(v, &end);
            if (end == v || !(rate >= 0 && rate < 1e6))
                return false;
            have_rate = true;
        } else {
            return false;
        }
        p = skip_space(end);
        if (*p == ',')
            p = skip_space(p + 1);
        else if (*p)
            return false;
    }
    if (!have_threads || !have_rate)
        return false;
    *out = (bs_bench_driver){.known = true, .threads = (int)threads, .rate = rate};
    return true;
}

double bs_bench_driver_rate_limit(double baseline_rate)
{
    return baseline_rate * BS_BENCH_DRIVER_RATE_FACTOR + BS_BENCH_DRIVER_RATE_SLACK_PER_S;
}

bs_bench_guard bs_bench_driver_guard(bs_bench_driver idle, bs_bench_driver baseline)
{
    if (!idle.known || !baseline.known)
        return BS_BENCH_GUARD_UNKNOWN;
    if (idle.threads > baseline.threads)
        return BS_BENCH_GUARD_MORE_THREADS;
    if (idle.rate > bs_bench_driver_rate_limit(baseline.rate))
        return BS_BENCH_GUARD_HIGHER_RATE;
    return BS_BENCH_GUARD_PASS;
}

bool bs_bench_fps_counts(bool frame_callback, long nth)
{
    return nth >= 2 && (!frame_callback || nth >= BS_BENCH_FPS_RUN_START + 2);
}
