/* The idle wakeup bar's rules; see bench_rules.h. */
#include "ui/bench_rules.h"

#include <math.h>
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

bool bs_bench_present_same_refresh(const bs_bench_present *a, const bs_bench_present *b)
{
    if (a->msc && b->msc)
        return a->msc == b->msc;
    double period = b->refresh_ms > 0 ? b->refresh_ms : a->refresh_ms;
    return a->time_ms >= 0 && b->time_ms >= 0 && period > 0 && b->time_ms - a->time_ms < 0.5 * period;
}

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}


void bs_bench_present_summarize(const bs_bench_present *recs, size_t n, int phase, bs_bench_present_sum *out)
{
    memset(out, 0, sizeof *out);
    double *lat = n ? malloc(n * sizeof *lat) : NULL;
    size_t nlat = 0;
    const bs_bench_present *prev = NULL; /* the last presented frame before this one */
    size_t prev_i = 0;
    bool run_lost = false; /* the current run's start already counted a lost vblank */
    for (size_t i = 0; i < n; i++) {
        const bs_bench_present *r = &recs[i];
        bool mine = r->phase == phase;
        if (mine) {
            bool start = r->run >= 2 && r->run <= BS_BENCH_PRESENT_RUN_START_LAST;
            out->frames++;
            out->runs += r->run == 1;
            if (r->run == 1)
                run_lost = false;
            out->start_frames += start;
            if (r->state == BS_BENCH_PRESENT_DISCARDED) {
                out->discarded++;
                out->start_discarded += start;
                if (r->gpu_ms > 0) {
                    out->discarded_gpu_ms += r->gpu_ms;
                    if (start)
                        out->start_discarded_gpu_ms += r->gpu_ms;
                }
            } else if (r->state == BS_BENCH_PRESENT_NONE) {
                out->unanswered++;
            }
        }
        if (r->state != BS_BENCH_PRESENT_SHOWN)
            continue;
        if (mine) {
            out->presented++;
            out->zero_copy += (r->flags & BS_BENCH_PRESENT_ZERO_COPY) != 0;
            out->vsync += (r->flags & BS_BENCH_PRESENT_VSYNC) != 0;
            out->hw_clock += (r->flags & BS_BENCH_PRESENT_HW_CLOCK) != 0;
            out->hw_completion += (r->flags & BS_BENCH_PRESENT_HW_COMPLETION) != 0;
            if (r->time_ms >= 0 && lat)
                lat[nlat++] = r->time_ms - r->swap_ms;
            if (prev && bs_bench_present_same_refresh(prev, r)) {
                out->same_refresh++;
                out->start_same_refresh += r->run >= 2 && r->run <= BS_BENCH_PRESENT_RUN_START_LAST;
            }
            /* Back to back in one run: every frame between was drawn straight on. */
            bool same_run = prev && r->run >= 2 && r->run - prev->run == (long)(i - prev_i);
            if (same_run && prev->msc && r->msc > prev->msc) {
                long gap = (long)(r->msc - prev->msc);
                out->msc_slots += gap;
                out->msc_missed += gap - 1;
            }
            /* Ticket 257: a lost vblank at a run's start, by the present
             * times (or the vblank counter without them). */
            if (same_run && !run_lost && r->run <= BS_BENCH_PRESENT_RUN_START_LAST) {
                bool lost = r->time_ms >= 0 && prev->time_ms >= 0 && r->refresh_ms > 0
                                ? r->time_ms - prev->time_ms > 1.5 * r->refresh_ms
                                : prev->msc && r->msc > prev->msc + 1;
                if (lost) {
                    out->start_lost_runs++;
                    run_lost = true;
                }
            }
        }
        prev = r;
        prev_i = i;
    }
    if (nlat) {
        out->latency_p50_ms = bs_bench_pct(lat, nlat, 50);
        out->latency_p95_ms = bs_bench_pct(lat, nlat, 95);
    } else {
        out->latency_p50_ms = out->latency_p95_ms = -1;
    }
    free(lat);
}

bs_bench_window_mode bs_bench_phase_mode(long frames, long fullscreen_frames)
{
    return frames > 0 && fullscreen_frames >= frames ? BS_BENCH_FULLSCREEN : BS_BENCH_WINDOWED;
}

void bs_bench_frame_bars(bs_bench_window_mode mode, const bs_bench_frame_stats *s, bs_bench_frame_verdict *out)
{
    memset(out, 0, sizeof *out);
    bool fullscreen = mode == BS_BENCH_FULLSCREEN;
    double half = s->period_ms / 2;
    out->cost_judged = !fullscreen;
    out->cost_has_gpu = !isnan(s->cpu_gpu_p95_ms);
    out->cost_ms = out->cost_has_gpu ? s->cpu_gpu_p95_ms : s->cpu_p95_ms;
    out->cost_ok = !isnan(out->cost_ms) && out->cost_ms <= half;
    out->missed_pct = s->slots ? 100.0 * (double)s->missed / (double)s->slots : 0;
    out->missed_ok = s->slots > 0 && out->missed_pct <= BS_BENCH_MISSED_BAR_PCT;
    out->interval_judged = fullscreen;
    out->interval_limit_ms = BS_BENCH_INTERVAL_P99_PERIODS * s->period_ms;
    out->interval_ok = s->slots > 0 && !isnan(s->interval_p99_ms) && s->interval_p99_ms <= out->interval_limit_ms;
}

bs_bench_pin bs_bench_clock_pin(const bs_bench_gpu_clocks *c)
{
    if (!c->known || c->min_mhz <= 0 || c->max_mhz <= 0 || c->top_mhz <= 0)
        return BS_BENCH_PIN_UNKNOWN;
    if (c->min_mhz < c->max_mhz - 0.5)
        return BS_BENCH_PIN_NONE;
    return c->min_mhz >= c->top_mhz - 0.5 ? BS_BENCH_PIN_TOP : BS_BENCH_PIN_BELOW;
}

bool bs_bench_clock_held(double p50_mhz, double pin_mhz)
{
    return pin_mhz > 0 && p50_mhz >= 0.95 * pin_mhz;
}

/* One "echo <mhz> | sudo tee <file>" line. */
static int tee_line(char *out, size_t n, int at, double mhz, const char *path)
{
    size_t left = (size_t)at < n ? n - (size_t)at : 0;
    return at + snprintf(left ? out + at : NULL, left, "echo %.0f | sudo tee %s\n", mhz, path);
}

int bs_bench_pin_commands(const bs_bench_gpu_clocks *c, char *out, size_t n)
{
    if (n)
        out[0] = '\0';
    bs_bench_pin pin = bs_bench_clock_pin(c);
    if (pin == BS_BENCH_PIN_UNKNOWN)
        return 0;
    /* Already pinned, "as now" would undo nothing: the hardware's range
     * instead (a reboot also puts the driver's defaults back). */
    double min = pin == BS_BENCH_PIN_NONE ? c->min_mhz : c->floor_mhz;
    double max = pin == BS_BENCH_PIN_NONE ? c->max_mhz : c->top_mhz;
    int at = 0;
    size_t left = n;
    at += snprintf(out, left, "# pin at the top clock (max first: the driver refuses min > max)\n");
    at = tee_line(out, n, at, c->top_mhz, c->max_path);
    at = tee_line(out, n, at, c->top_mhz, c->min_path);
    left = (size_t)at < n ? n - (size_t)at : 0;
    at += snprintf(left ? out + at : NULL, left, "# undo: %s (min first; a reboot also undoes it)\n",
                   pin == BS_BENCH_PIN_NONE ? "the limits as they are now" : "the hardware's range");
    at = tee_line(out, n, at, min, c->min_path);
    at = tee_line(out, n, at, max, c->max_path);
    return at;
}

/* ---- Ticket 251: the clock of the GPU that draws -------------------------- */

static bool has_word(const char *s, const char *word)
{
    size_t n = strlen(word);
    for (; s && *s; s++) {
        size_t i = 0;
        while (i < n && s[i] && (s[i] | 0x20) == (word[i] | 0x20))
            i++;
        if (i == n)
            return true;
    }
    return false;
}

unsigned bs_bench_gl_pci_vendor(const char *gl_vendor, const char *gl_renderer)
{
    /* Mesa's software renderers name no hardware vendor's card. */
    if (has_word(gl_renderer, "llvmpipe") || has_word(gl_renderer, "softpipe"))
        return 0;
    const char *s[2] = {gl_vendor, gl_renderer};
    for (int i = 0; i < 2; i++) {
        if (has_word(s[i], "NVIDIA"))
            return BS_BENCH_PCI_NVIDIA;
        if (has_word(s[i], "AMD") || has_word(s[i], "ATI Technologies") || has_word(s[i], "Radeon"))
            return BS_BENCH_PCI_AMD;
        if (has_word(s[i], "Intel"))
            return BS_BENCH_PCI_INTEL;
    }
    return 0;
}

int bs_bench_gpu_card(int egl_card, unsigned gl_vendor, const unsigned *card_vendor, int n)
{
    if (egl_card >= 0 && egl_card < n && card_vendor[egl_card])
        return egl_card;
    if (!gl_vendor)
        return -1;
    int found = -1;
    for (int i = 0; i < n; i++) {
        if (card_vendor[i] != gl_vendor)
            continue;
        if (found >= 0)
            return -1; /* two of that vendor's cards: which one draws isn't known */
        found = i;
    }
    return found;
}

bs_bench_clock_kind bs_bench_gpu_clock_kind(const char *driver)
{
    if (!driver)
        return BS_BENCH_CLOCK_NONE;
    if (!strcmp(driver, "i915"))
        return BS_BENCH_CLOCK_I915;
    if (!strcmp(driver, "xe"))
        return BS_BENCH_CLOCK_XE;
    if (!strcmp(driver, "amdgpu"))
        return BS_BENCH_CLOCK_AMDGPU;
    if (!strcmp(driver, "nvidia"))
        return BS_BENCH_CLOCK_NVML;
    return BS_BENCH_CLOCK_NONE; /* nouveau, radeon, virtio, ...: n/a */
}

bs_bench_nvml_pick bs_bench_nvml_device(bool have_bus, unsigned gl_vendor, unsigned device_count)
{
    if (have_bus)
        return BS_BENCH_NVML_BY_BUS;
    if (gl_vendor == BS_BENCH_PCI_NVIDIA && device_count == 1)
        return BS_BENCH_NVML_ONLY_DEVICE;
    return BS_BENCH_NVML_NONE;
}

bool bs_bench_parse_dpm_sclk(const char *text, double *cur, double *top)
{
    bool marked = false;
    *cur = *top = -1;
    for (const char *line = text; line && *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        int level;
        double mhz;
        if (sscanf(line, "%d: %lfMhz", &level, &mhz) == 2 || sscanf(line, "%d: %lfMHz", &level, &mhz) == 2) {
            if (mhz > *top)
                *top = mhz;
            if (memchr(line, '*', len)) {
                *cur = mhz;
                marked = true;
            }
        }
        line = end ? end + 1 : NULL;
    }
    return marked;
}

void bs_bench_stopped_note(char *out, size_t n, const char *phase, const char *last, size_t step, size_t steps,
                           const char *why)
{
    if (!n)
        return;
    int w;
    if (!steps)
        w = snprintf(out, n, "the script never started");
    else if (phase)
        w = snprintf(out, n, "stopped in %s at step %zu of %zu", phase, step, steps);
    else if (last)
        w = snprintf(out, n, "stopped after %s, between phases, at step %zu of %zu", last, step, steps);
    else
        w = snprintf(out, n, "stopped before the first phase at step %zu of %zu", step, steps);
    if (why && why[0] && w > 0 && (size_t)w < n)
        snprintf(out + w, n - (size_t)w, ": %s", why);
}

bool bs_bench_absent_phase_fails(bool animating) { return animating; }

long bs_bench_thread_wakes(const bs_bench_switches *snap, int snap_n, const bs_bench_switches *now)
{
    for (int j = 0; j < snap_n; j++)
        if (snap[j].tid == now->tid)
            return now->count >= snap[j].count ? (long)(now->count - snap[j].count) : (long)now->count;
    return now->count > 0 ? (long)now->count : 1;
}

int bs_bench_threads_gone(const bs_bench_switches *snap, int snap_n, const bs_bench_switches *now, int now_n)
{
    int gone = 0;
    for (int j = 0; j < snap_n; j++) {
        bool there = false;
        for (int i = 0; i < now_n && !there; i++)
            there = now[i].tid == snap[j].tid;
        gone += !there;
    }
    return gone;
}

double bs_bench_cpu_pct(double cpu_ms, double wall_ms) { return wall_ms > 0 ? 100.0 * cpu_ms / wall_ms : 0; }

bool bs_bench_idle_cpu_ok(double cpu_pct) { return cpu_pct < BS_BENCH_IDLE_CPU_BAR_PCT; }

long bs_bench_interval_slots(double interval_ms, double period_ms)
{
    double slots = period_ms > 0 ? floor(interval_ms / period_ms + 0.5) : 1;
    return slots < 1 ? 1 : (long)slots;
}

long bs_bench_interval_missed(double interval_ms, double period_ms)
{
    if (!(period_ms > 0) || !(interval_ms > 1.5 * period_ms))
        return 0;
    return bs_bench_interval_slots(interval_ms, period_ms) - 1;
}

long bs_bench_run_place(long before, bool back_to_back) { return back_to_back ? before + 1 : 1; }

void bs_bench_frames_add(bs_bench_frames *f, double period_ms, double interval_ms, long run_place,
                         bool frame_callback)
{
    if (f->iv_n == f->iv_cap) {
        size_t cap = f->iv_cap ? f->iv_cap * 2 : 256;
        double *iv = realloc(f->iv, cap * sizeof *iv);
        if (!iv)
            abort();
        f->iv = iv;
        f->iv_cap = cap;
    }
    f->iv[f->iv_n++] = interval_ms;
    f->slots += bs_bench_interval_slots(interval_ms, period_ms);
    long missed = bs_bench_interval_missed(interval_ms, period_ms);
    f->missed += missed;
    if (run_place == 2) {
        f->runs++;
        f->run_flagged = false;
    }
    if (bs_bench_run_start(run_place))
        f->start_slots += bs_bench_interval_slots(interval_ms, period_ms);
    if (bs_bench_run_start(run_place) && missed) {
        f->start_missed += missed;
        if (!f->run_flagged)
            f->runs_start_missed++;
        f->run_flagged = true;
    }
    f->intervals_ms += interval_ms;
    f->intervals++;
    if (bs_bench_fps_counts(frame_callback, run_place)) {
        f->fps_ms += interval_ms;
        f->fps_intervals++;
    }
}

double bs_bench_frames_fps(const bs_bench_frames *f, bool fps_only)
{
    double ms = fps_only ? f->fps_ms : f->intervals_ms;
    long n = fps_only ? f->fps_intervals : f->intervals;
    return ms > 0 ? 1000.0 * (double)n / ms : 0;
}

bool bs_bench_run_start(long run_place) { return run_place >= 2 && run_place <= BS_BENCH_RUN_START_LAST; }

double bs_bench_frames_missed_pct(const bs_bench_frames *f)
{
    return f->slots ? 100.0 * (double)f->missed / (double)f->slots : 0;
}

void bs_bench_frames_free(bs_bench_frames *f)
{
    free(f->iv);
    *f = (bs_bench_frames){0};
}

double bs_bench_pct(double *v, size_t n, double p)
{
    return bs_bench_pct_with_zeros(v, n, 0, p);
}

double bs_bench_pct_with_zeros(double *v, size_t n, size_t zeros, double p)
{
    size_t all = zeros + n;
    if (!all)
        return NAN;
    size_t i = (size_t)ceil(p / 100.0 * (double)all);
    i = i ? i - 1 : 0;
    if (i < zeros)
        return 0;
    qsort(v, n, sizeof *v, cmp_double);
    return v[i - zeros];
}

void bs_bench_back_end(bs_bench_back *b)
{
    if (b->pending)
        bs_bench_frames_add(&b->fr, b->pending_period_ms, b->pending_ms, 0, false);
    b->pending = false;
}

void bs_bench_back_add(bs_bench_back *b, double interval_ms, double period_ms, long run_place, bool frame_callback)
{
    b->frames++;
    bool span_end = b->pending && interval_ms >= 0 && frame_callback && run_place == 3;
    if (!span_end)
        bs_bench_back_end(b);
    if (interval_ms < 0)
        return;
    if (interval_ms > b->longest_ms)
        b->longest_ms = interval_ms;
    if (span_end) {
        /* The run's first two intervals as one span (ticket 167): both kept
         * for the percentiles, the span's slots, and a miss only past 2. */
        long slots = bs_bench_interval_slots(b->pending_ms + interval_ms, period_ms);
        bs_bench_frames *f = &b->fr;
        bs_bench_frames_add(f, period_ms, b->pending_ms, 0, false);
        bs_bench_frames_add(f, period_ms, interval_ms, 0, false);
        f->slots -= bs_bench_interval_slots(b->pending_ms, period_ms) + bs_bench_interval_slots(interval_ms, period_ms);
        f->missed -= bs_bench_interval_missed(b->pending_ms, period_ms) + bs_bench_interval_missed(interval_ms, period_ms);
        f->slots += slots;
        f->missed += slots > 2 ? slots - 2 : 0;
        b->pending = false;
        return;
    }
    if (frame_callback && run_place == 2) {
        b->pending = true;
        b->pending_ms = interval_ms;
        b->pending_period_ms = period_ms;
        return;
    }
    bs_bench_frames_add(&b->fr, period_ms, interval_ms, 0, false);
}

static const char *const expect_names[BS_BENCH_EXPECT_COUNT] = {
    [BS_BENCH_EXPECT_HOME] = "Home, nothing over it, the rail without focus",
    [BS_BENCH_EXPECT_RAIL_MOVIES] = "the rail with focus on Movies",
    [BS_BENCH_EXPECT_GRID] = "the Movies grid sorted A-Z, focus on a Movie",
    [BS_BENCH_EXPECT_STRIP_TOP] = "the Movies grid's letter strip, focus on '#'",
    [BS_BENCH_EXPECT_STRIP] = "the Movies grid's letter strip with focus",
    [BS_BENCH_EXPECT_MOVIE_PAGE] = "a Movie page, nothing over it",
    [BS_BENCH_EXPECT_PLAY] = "a Movie page, focus on Play",
    [BS_BENCH_EXPECT_MENU] = "the Menu",
    [BS_BENCH_EXPECT_PLAYING] = "the playback screen, playing",
    [BS_BENCH_EXPECT_STOP_ASKED] = "\"Stop watching?\", focus on Stop",
    [BS_BENCH_EXPECT_GRID_SCREEN] = "the Movies grid, nothing over it",
};

const char *bs_bench_expect_name(bs_bench_expect e)
{
    return (int)e >= 0 && e < BS_BENCH_EXPECT_COUNT ? expect_names[e] : "?";
}

static const char *const screen_names[] = {
#define BS_SCREEN(name) #name,
#include "core/screens/screen_list.h"
#undef BS_SCREEN
};

static const char *screen_name(bs_screen_kind k)
{
    return (int)k >= 0 && k < BS_SCREEN_KIND_COUNT ? screen_names[k] : "?";
}

static const bs_model_screen *content_of(const bs_screen_model *m)
{
    if (m->content_screen < 0 || (size_t)m->content_screen >= m->screen_count)
        return NULL;
    return &m->screens[m->content_screen];
}

static bool content_is(const bs_screen_model *m, bs_screen_kind k)
{
    const bs_model_screen *c = content_of(m);
    return c && c->kind == k;
}

static bool nothing_over(const bs_screen_model *m) { return !m->overlay.active && !m->help.active; }

static const bs_model_section *focused_section(const bs_screen_model *m)
{
    if (m->focus.section < 0 || (size_t)m->focus.section >= m->section_count)
        return NULL;
    return &m->sections[m->focus.section];
}

static const bs_model_item *focused_item(const bs_screen_model *m)
{
    const bs_model_section *s = focused_section(m);
    if (!s || m->focus.item < 0 || (size_t)m->focus.item >= s->item_count)
        return NULL;
    return &s->items[m->focus.item];
}

static const bs_model_item *overlay_focused(const bs_screen_model *m)
{
    const bs_model_overlay *o = &m->overlay;
    if (!o->active || o->focus.section < 0 || (size_t)o->focus.section >= o->section_count)
        return NULL;
    const bs_model_section *s = &o->sections[o->focus.section];
    if (o->focus.item < 0 || (size_t)o->focus.item >= s->item_count)
        return NULL;
    return &s->items[o->focus.item];
}

static bool has_section(const bs_screen_model *m, bs_section_kind kind)
{
    for (size_t i = 0; i < m->section_count; i++)
        if (m->sections[i].kind == kind)
            return true;
    return false;
}

static bool on_strip(const bs_screen_model *m)
{
    const bs_model_section *s = focused_section(m);
    return content_is(m, BS_SCREEN_movies_grid) && nothing_over(m) && s && s->kind == BS_SECTION_LETTER_STRIP &&
           focused_item(m);
}

bool bs_bench_expect_check(const bs_screen_model *m, bs_bench_expect e, char *saw, size_t n)
{
    const bs_model_item *item = focused_item(m);
    const bs_model_section *sec = focused_section(m);
    bool ok = false;
    switch (e) {
    case BS_BENCH_EXPECT_HOME:
        ok = content_is(m, BS_SCREEN_home) && nothing_over(m) && !m->rail.focused;
        break;
    case BS_BENCH_EXPECT_RAIL_MOVIES:
        ok = nothing_over(m) && m->rail.focused && m->rail.focus_entry == BS_RAIL_MOVIES;
        break;
    case BS_BENCH_EXPECT_GRID:
        ok = content_is(m, BS_SCREEN_movies_grid) && nothing_over(m) && !m->rail.focused &&
             has_section(m, BS_SECTION_LETTER_STRIP) && sec && sec->kind == BS_SECTION_GRID && item &&
             item->subject.kind == BS_SUBJECT_MOVIE;
        break;
    case BS_BENCH_EXPECT_STRIP_TOP:
        ok = on_strip(m) && m->focus.item == 0;
        break;
    case BS_BENCH_EXPECT_STRIP:
        ok = on_strip(m);
        break;
    case BS_BENCH_EXPECT_MOVIE_PAGE:
        ok = content_is(m, BS_SCREEN_movie_page) && nothing_over(m);
        break;
    case BS_BENCH_EXPECT_PLAY:
        ok = content_is(m, BS_SCREEN_movie_page) && nothing_over(m) && !m->rail.focused && item && item->primary &&
             !item->disabled;
        break;
    case BS_BENCH_EXPECT_MENU:
        ok = m->overlay.active && m->overlay.kind == BS_SCREEN_menu && !m->help.active;
        break;
    case BS_BENCH_EXPECT_PLAYING:
        ok = content_is(m, BS_SCREEN_playback) && m->playback.phase == BS_PLAYBACK_PLAYING;
        break;
    case BS_BENCH_EXPECT_GRID_SCREEN:
        ok = content_is(m, BS_SCREEN_movies_grid) && nothing_over(m);
        break;
    case BS_BENCH_EXPECT_STOP_ASKED: {
        const bs_model_item *o = overlay_focused(m);
        ok = m->overlay.kind == BS_SCREEN_exit_confirm && !m->help.active && o && o->lines[0] &&
             strcmp(o->lines[0], "Stop") == 0;
        break;
    }
    default:
        break;
    }
    if (!ok && saw && n) {
        const bs_model_screen *c = content_of(m);
        const bs_model_item *o = overlay_focused(m);
        const bs_model_item *f = m->overlay.active ? o : item;
        snprintf(saw, n, "saw %s%s%s%s%s, focus %s%d/%d%s%s%s", c ? screen_name(c->kind) : "no screen",
                 m->overlay.active ? ", " : "", m->overlay.active ? screen_name(m->overlay.kind) : "",
                 m->overlay.active ? " over it" : "", m->help.active ? ", the keys overlay up" : "",
                 m->rail.focused ? "on the rail " : "", m->overlay.active ? m->overlay.focus.section : m->focus.section,
                 m->overlay.active ? m->overlay.focus.item : m->focus.item, f && f->lines[0] ? " \"" : "",
                 f && f->lines[0] ? f->lines[0] : "", f && f->lines[0] ? "\"" : "");
    }
    return ok;
}

bool bs_bench_grid_refuses(const char *grid, bool az, const char *sort_label, bool unwatched_only, char *out,
                           size_t n)
{
    if (az && !unwatched_only)
        return false;
    snprintf(out, n,
             "the %s grid is %s%s%s; the bench's script needs both grids sorted A-Z with no filter. Set its Sort "
             "to A-Z and Unwatched only to Off (above the grid) and run the bench again",
             grid, az ? "" : "sorted ", az ? "" : (sort_label ? sort_label : "otherwise"),
             unwatched_only ? (az ? "filtered to Unwatched only" : " and filtered to Unwatched only") : "");
    return true;
}

bool bs_bench_state_untouched(uint64_t before, uint64_t after) { return after == before; }

bool bs_bench_return_skipped(size_t returns, bool script_skipped) { return script_skipped || returns == 0; }

bool bs_bench_path_has(const char *path_list, const char *name, bool (*is_exec)(const char *path, void *ctx),
                       void *ctx)
{
    if (!path_list || !name || !name[0])
        return false;
    for (const char *p = path_list;;) {
        const char *end = strchr(p, ':');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        char cand[1024];
        int w = len ? snprintf(cand, sizeof cand, "%.*s/%s", (int)len, p, name) : snprintf(cand, sizeof cand, "%s", name);
        if (w > 0 && (size_t)w < sizeof cand && is_exec(cand, ctx))
            return true;
        if (!end)
            return false;
        p = end + 1;
    }
}

static double later(double a, double b) { return a > b ? a : b; }

double bs_bench_cold_hidden_ms(double pause_from, double pause_to, const bs_bench_join *joins, size_t n)
{
    double pause = pause_to - pause_from;
    if (!(pause > 0) || !n)
        return 0;
    for (size_t i = 0; i < n; i++)
        if (joins[i].at < pause_to)
            return 0;
    /* Measured: the window left join i at max(at, done). Without the
     * pause it reaches the first join `pause` earlier, and each later one
     * after the same work as measured (at[i] - left[i - 1]). */
    double left = later(joins[0].at, joins[0].done);
    double plain_left = later(joins[0].at - pause, joins[0].done);
    for (size_t i = 1; i < n; i++) {
        double work = joins[i].at - left;
        left = later(joins[i].at, joins[i].done);
        plain_left = later(plain_left + (work > 0 ? work : 0), joins[i].done);
    }
    double hidden = plain_left - (left - pause);
    return hidden > 0 ? hidden : 0;
}

bs_bench_back_verdict bs_bench_back_judge(const bs_bench_back *b, size_t returns)
{
    if (!returns || !b->fr.intervals)
        return BS_BENCH_BACK_SKIP;
    return b->fr.missed ? BS_BENCH_BACK_FAIL : BS_BENCH_BACK_PASS;
}

bool bs_bench_run_passes(bool bars_held, bool complete, bool gave_up, bool json_written)
{
    return bars_held && complete && !gave_up && json_written;
}

size_t bs_bench_json_escape(const char *s, char *out, size_t n)
{
    size_t len = 0;
    char tmp[8];
#define PUT(str)                                                                                                  \
    do {                                                                                                          \
        for (const char *q_ = (str); *q_; q_++, len++)                                                            \
            if (len + 1 < n)                                                                                      \
                out[len] = *q_;                                                                                   \
    } while (0)
    PUT("\"");
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\')
            snprintf(tmp, sizeof tmp, "\\%c", c);
        else if (c < 0x20)
            snprintf(tmp, sizeof tmp, "\\u%04x", c);
        else
            snprintf(tmp, sizeof tmp, "%c", c);
        PUT(tmp);
    }
    PUT("\"");
#undef PUT
    if (n)
        out[len < n ? len : n - 1] = '\0';
    return len;
}

bool bs_bench_hold_left_done(const bs_screen_model *m)
{
    if (m->rail.focused || m->overlay.active || m->help.active || m->focus.section < 0 ||
        (size_t)m->focus.section >= m->section_count)
        return true;
    return m->focus.item <= 0;
}

const bs_action bs_bench_fanart_moves[] = {BS_ACTION_DOWN,  BS_ACTION_RIGHT, BS_ACTION_RIGHT, BS_ACTION_UP,
                                           BS_ACTION_RIGHT, BS_ACTION_DOWN,  BS_ACTION_RIGHT, BS_ACTION_DOWN,
                                           BS_ACTION_RIGHT, BS_ACTION_UP,    BS_ACTION_UP};
const size_t bs_bench_fanart_move_count = sizeof bs_bench_fanart_moves / sizeof bs_bench_fanart_moves[0];

int bs_bench_scroll_row(const bs_screen_model *m)
{
    for (size_t i = 0; i < m->section_count; i++)
        if (m->sections[i].kind == BS_SECTION_ROW && m->sections[i].item_count >= BS_BENCH_SCROLL_ROW_MIN)
            return (int)i;
    return -1;
}

int bs_bench_downs_to_row(const bs_screen_model *m, int row)
{
    if (row < 0 || (size_t)row >= m->section_count || m->rail.focused || m->overlay.active || m->help.active)
        return -1;
    int at = m->focus.section;
    if (at < 0 || (size_t)at >= m->section_count || m->sections[at].kind != BS_SECTION_ROW || at > row)
        return -1;
    return row - at;
}

const bs_bench_move bs_bench_grid_moves[] = {
    {BS_ACTION_DOWN, 5000, 700, false},       {BS_ACTION_UP, 3000, 700, true},
    {BS_ACTION_PAGE_DOWN, 0, 300, false},     {BS_ACTION_PAGE_DOWN, 0, 300, false},
    {BS_ACTION_PAGE_DOWN, 0, 300, false},     {BS_ACTION_PAGE_DOWN, 0, 300, false},
    {BS_ACTION_PAGE_DOWN, 0, 300 + 500, false}, {BS_ACTION_RIGHT, 2500, 700 + 1500 + 1500, false},
};
const size_t bs_bench_grid_move_count = sizeof bs_bench_grid_moves / sizeof bs_bench_grid_moves[0];

/* The focused content section, or NULL when the rail, an overlay or the
 * keys overlay has focus. */
static const bs_model_section *content_focus(const bs_screen_model *m)
{
    if (m->rail.focused || m->overlay.active || m->help.active)
        return NULL;
    return focused_section(m);
}

bool bs_bench_hold_up_done(const bs_screen_model *m)
{
    const bs_model_section *s = content_focus(m);
    if (!s || s->kind != BS_SECTION_GRID || s->columns <= 0)
        return true;
    return m->focus.item < s->columns;
}

bool bs_bench_held_done(const bs_screen_model *m, bs_action held)
{
    if (held == BS_ACTION_LEFT)
        return bs_bench_hold_left_done(m);
    if (held == BS_ACTION_UP)
        return bs_bench_hold_up_done(m);
    return false;
}

bool bs_bench_to_strip_move(const bs_screen_model *m, bs_action *move)
{
    const bs_model_section *s = content_focus(m);
    if (!s)
        return false;
    if (s->kind == BS_SECTION_BUTTONS && has_section(m, BS_SECTION_GRID)) {
        *move = BS_ACTION_DOWN; /* the sort/filter header */
        return true;
    }
    if (s->kind == BS_SECTION_GRID && has_section(m, BS_SECTION_LETTER_STRIP)) {
        *move = BS_ACTION_RIGHT;
        return true;
    }
    return false;
}

bool bs_bench_to_column0_move(const bs_screen_model *m, bs_action *move)
{
    const bs_model_section *s = content_focus(m);
    if (!s || s->kind != BS_SECTION_GRID || s->columns <= 0 || m->focus.item < 0)
        return false;
    int cols = s->columns, row_start = m->focus.item - m->focus.item % cols;
    if (row_start > 0 && (size_t)(row_start + cols) > s->item_count) {
        *move = BS_ACTION_UP; /* a short last row */
        return true;
    }
    if (m->focus.item % cols > 0) {
        *move = BS_ACTION_LEFT;
        return true;
    }
    return false;
}

bs_bench_art_gate bs_bench_art_gate_for(bool known, bool busy, double waited_ms)
{
    if (!known || !busy)
        return BS_BENCH_ART_GO;
    return waited_ms >= BS_BENCH_ART_WAIT_CAP_MS ? BS_BENCH_ART_GO_BUSY : BS_BENCH_ART_WAIT;
}

bool bs_bench_idle_art_busy(size_t images_made) { return images_made > 0; }
