/* `--bench`'s report; see bench_report.h. Judging and writing only: every
 * number comes in the results struct. */
#include "ui/bench_report.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "core/util.h"

/* ---- Judging -------------------------------------------------------------- */

static void add_bar(bs_bench_results *r, const char *pname, const char *what, double value, double limit,
                    const char *unit, bs_bench_bar_verdict v, const char *note)
{
    if (r->nb < BS_BENCH_REPORT_BARS)
        r->bars[r->nb++] = (bs_bench_bar){pname, what, value, limit, unit, v, note};
}

/* "nvoglv64.dll 10.02/s (1 thread, 1 at >= 1/s); ntdll.dll 0.03/s (2 threads)" */
static void modules_text(const bs_bench_split *s, char *out, size_t size)
{
    size_t used = 0;
    out[0] = '\0';
    for (int m = 0; m < s->module_n && used < size; m++) {
        const bs_bench_module *mod = &s->modules[m];
        int w = snprintf(out + used, size - used, "%s%s %.2f/s (%d thread%s", m ? "; " : "", mod->name,
                         s->secs > 0 ? (double)mod->n / s->secs : 0, mod->threads, mod->threads == 1 ? "" : "s");
        if (w > 0 && (size_t)w < size - used && mod->active)
            w += snprintf(out + used + (size_t)w, size - used - (size_t)w, ", %d at >= %.0f/s", mod->active,
                          BS_BENCH_DRIVER_ACTIVE_PER_S);
        if (w > 0 && (size_t)w < size - used)
            w += snprintf(out + used + (size_t)w, size - used - (size_t)w, ")");
        used += w > 0 ? (size_t)w : 0;
    }
    if (!s->module_n)
        snprintf(out, size, "none");
}

/* The idle phase's bar on bigscreen's own threads, the driver/OS threads
 * beside it (info), and the guard against the driver baseline. */
static void idle_wakeup_bars(bs_bench_results *r, bs_bench_phase_result *p)
{
    double own = p->switches_known ? bs_bench_split_ours_per_s(&p->split) : NAN;
    add_bar(r, p->name, r->wakeup_bar, own, BS_BENCH_IDLE_WAKE_BAR_PER_S, "/s",
            p->switches_known && own < BS_BENCH_IDLE_WAKE_BAR_PER_S ? BS_BENCH_BAR_PASS : BS_BENCH_BAR_FAIL,
            p->switches_known ? NULL : "the OS wouldn't list the threads");
    if (p->switches_known) {
        modules_text(&p->split, p->modules_note, sizeof p->modules_note);
        add_bar(r, p->name, "driver/OS threads by module (reported, not judged)", NAN, NAN, "", BS_BENCH_BAR_INFO,
                p->modules_note);
        snprintf(p->cursor_note, sizeof p->cursor_note, "%.2f/s", bs_bench_split_compositor_per_s(&p->split));
        add_bar(r, p->name, "SDL's Wayland cursor thread, compositor-driven (reported, not judged)", NAN, NAN, "",
                BS_BENCH_BAR_INFO, p->cursor_note);
    }
    bs_bench_driver idle = p->switches_known ? bs_bench_split_driver(&p->split) : (bs_bench_driver){0};
    bs_bench_guard g = bs_bench_driver_guard(idle, r->base_from ? r->drv_base : (bs_bench_driver){0});
    if (g == BS_BENCH_GUARD_UNKNOWN) {
        snprintf(p->guard_what, sizeof p->guard_what, "driver threads vs baseline: %s",
                 r->base_from ? "no idle reading" : "baseline unknown");
        add_bar(r, p->name, p->guard_what, NAN, NAN, "/s", BS_BENCH_BAR_SKIP,
                r->base_from ? "the OS wouldn't list the threads"
                             : "set BIGSCREEN_BENCH_DRIVER_BASELINE=\"threads=<n>,rate=<per s>\"");
        return;
    }
    snprintf(p->guard_what, sizeof p->guard_what, "driver threads vs baseline: %d vs %d, rate %.2f vs %.2f/s",
             idle.threads, r->drv_base.threads, idle.rate, r->drv_base.rate);
    if (g == BS_BENCH_GUARD_MORE_THREADS)
        snprintf(p->guard_note, sizeof p->guard_note, "more driver/OS threads waking >= %.0f/s than the baseline",
                 BS_BENCH_DRIVER_ACTIVE_PER_S);
    else
        snprintf(p->guard_note, sizeof p->guard_note, "driver/OS rate over baseline x %.2f + %.1f/s",
                 BS_BENCH_DRIVER_RATE_FACTOR, BS_BENCH_DRIVER_RATE_SLACK_PER_S);
    add_bar(r, p->name, p->guard_what, idle.rate, bs_bench_driver_rate_limit(r->drv_base.rate), "/s",
            g == BS_BENCH_GUARD_PASS ? BS_BENCH_BAR_PASS : BS_BENCH_BAR_FAIL,
            g == BS_BENCH_GUARD_PASS ? NULL : p->guard_note);
}

/* BIGSCREEN_BENCH_CAPACITY (ticket 60): with the GPU clock pinned, an
 * animating phase's CPU+GPU p95 is its cost at that clock, reported (not
 * judged) against half the budget, and whether the clock held. */
static void capacity_bar(bs_bench_results *r, bs_bench_phase_result *p, bs_bench_frame_verdict fv)
{
    bs_bench_pin pin = bs_bench_clock_pin(&r->clocks);
    if (!r->capacity || !fv.cost_has_gpu || (pin != BS_BENCH_PIN_TOP && pin != BS_BENCH_PIN_BELOW))
        return;
    const char *below = pin == BS_BENCH_PIN_BELOW ? "; pinned below the top" : "";
    if (p->mhz_n)
        snprintf(p->cap_note, sizeof p->cap_note, "%s half the budget; the clock %s (p50 %.0f MHz)%s",
                 fv.cost_ok ? "within" : "over",
                 bs_bench_clock_held(p->mhz_p50, r->clocks.min_mhz) ? "held" : "did NOT hold", p->mhz_p50, below);
    else
        snprintf(p->cap_note, sizeof p->cap_note, "%s half the budget; the clock wasn't sampled%s",
                 fv.cost_ok ? "within" : "over", below);
    snprintf(r->capacity_what, sizeof r->capacity_what, "capacity: frame CPU+GPU p95 at a pinned %.0f MHz",
             r->clocks.min_mhz);
    add_bar(r, p->name, r->capacity_what, fv.cost_ms, r->budget_ms / 2, "ms", BS_BENCH_BAR_INFO, p->cap_note);
}

static void phase_bars(bs_bench_results *r, bs_bench_phase_result *p)
{
    if (!p->ran) {
        /* Ticket 161: skipped on purpose, with the reason. */
        if (p->skipped)
            add_bar(r, p->name, "the phase ran", NAN, NAN, "", BS_BENCH_BAR_SKIP, p->skipped);
        /* Ticket 80: an animating phase every script has, never entered. */
        else if (bs_bench_absent_phase_fails(p->animating))
            add_bar(r, p->name, "the phase ran", NAN, NAN, "", BS_BENCH_BAR_FAIL, "it never started");
        return;
    }
    double budget = r->budget_ms;
    bs_bench_window_mode mode = bs_bench_phase_mode(p->frames, p->fs_frames);
    bool fs = mode == BS_BENCH_FULLSCREEN;
    int first_bar = r->nb;
    if (p->animating) {
        /* Ticket 60: windowed, the cost is the bar; fullscreen, frames on
         * time are, and the cost is shown beside its GPU clock. */
        bs_bench_frame_stats fst = {.period_ms = budget, .slots = p->slots, .missed = p->missed,
                                    .interval_p99_ms = p->i99,
                                    .cpu_gpu_p95_ms = r->timer_queries && p->tot_n ? p->t95 : NAN,
                                    .cpu_p95_ms = p->frames ? p->c95 : NAN};
        bs_bench_frame_verdict fv;
        bs_bench_frame_bars(mode, &fst, &fv);
        const char *cost_what = fv.cost_has_gpu ? (fs ? "frame CPU+GPU p95 (fullscreen: information)"
                                                      : "frame CPU+GPU p95 within half the vsync budget (windowed)")
                                                : (fs ? "frame CPU p95, no GPU times (fullscreen: information)"
                                                      : "frame CPU p95 within half the vsync budget (windowed; no GPU times)");
        if (fs) {
            if (p->mhz_n)
                snprintf(p->cost_note, sizeof p->cost_note,
                         "%s half the budget at a GPU clock of %.0f/%.0f MHz mean/p50, top %.0f",
                         fv.cost_ok ? "within" : "over", p->mhz_mean, p->mhz_p50, r->gpu_max_mhz);
            else
                snprintf(p->cost_note, sizeof p->cost_note, "%s half the budget; GPU clock n/a here",
                         fv.cost_ok ? "within" : "over");
        }
        add_bar(r, p->name, cost_what, fv.cost_ms, budget / 2, "ms",
                fs ? BS_BENCH_BAR_INFO : fv.cost_ok ? BS_BENCH_BAR_PASS : BS_BENCH_BAR_FAIL, fs ? p->cost_note : NULL);
        add_bar(r, p->name, "missed vsyncs", fv.missed_pct, BS_BENCH_MISSED_BAR_PCT, "%",
                fv.missed_ok ? BS_BENCH_BAR_PASS : BS_BENCH_BAR_FAIL, p->slots ? NULL : "no continuous frames were drawn");
        /* Ticket 257: the run starts apart from the steady state, beside
         * the bar above (information; the bar still counts every miss). */
        if (p->slots) {
            long steady_slots = p->slots - p->start_slots, steady_missed = p->missed - p->start_missed;
            snprintf(p->run_start_note, sizeof p->run_start_note,
                     "%ld of %ld runs (%ld missed in %ld slots); steady state %ld missed in %ld slots, %.2f%%",
                     p->runs_start_missed, p->runs, p->start_missed, p->start_slots, steady_missed, steady_slots,
                     steady_slots ? 100.0 * (double)steady_missed / (double)steady_slots : 0.0);
            add_bar(r, p->name, "missed vsyncs at run starts (frames 2-4)", NAN, NAN, "", BS_BENCH_BAR_INFO,
                    p->run_start_note);
        }
        if (fv.interval_judged)
            add_bar(r, p->name, "frame interval p99 within 1.5 refresh periods (fullscreen)", p->i99,
                    fv.interval_limit_ms, "ms", fv.interval_ok ? BS_BENCH_BAR_PASS : BS_BENCH_BAR_FAIL,
                    p->slots ? NULL : "no continuous frames were drawn");
        capacity_bar(r, p, fv);
        if (r->owns)
            snprintf(p->fps_note, sizeof p->fps_note, "from each run's frame %d on; %.2f fps counting every interval",
                     BS_BENCH_FPS_RUN_START + 2, p->fps_all);
        add_bar(r, p->name, "back-to-back frame rate within 2% of the display's", p->fps, r->hz * 1.02, " fps",
                p->fps <= r->hz * 1.02 ? BS_BENCH_BAR_PASS : BS_BENCH_BAR_FAIL, r->owns ? p->fps_note : NULL);
    }
    if (p->idle) {
        int idle_first = r->nb;
        add_bar(r, p->name, "frames drawn", (double)p->frames, 0, "",
                p->frames == 0 ? BS_BENCH_BAR_PASS : BS_BENCH_BAR_FAIL, NULL);
        idle_wakeup_bars(r, p);
        /* Ticket 83: a thread that spins never blocks, so only the CPU shows it. */
        add_bar(r, p->name, "process CPU, share of one core", p->cpu_pct, BS_BENCH_IDLE_CPU_BAR_PCT, "%",
                bs_bench_idle_cpu_ok(p->cpu_pct) ? BS_BENCH_BAR_PASS : BS_BENCH_BAR_FAIL, NULL);
        /* Ticket 256: the Artwork Pipeline made images during the phase,
         * so its wakeups and CPU were that work, not idle's: skipped, with
         * the cause (bs_bench_idle_art_busy). Information rows stay. */
        if (bs_bench_idle_art_busy(p->art_made)) {
            snprintf(p->art_note, sizeof p->art_note, "measured while artwork was busy: %zu images made", p->art_made);
            for (int k = idle_first; k < r->nb; k++)
                if (r->bars[k].v != BS_BENCH_BAR_INFO) {
                    r->bars[k].v = BS_BENCH_BAR_SKIP;
                    r->bars[k].note = p->art_note;
                }
        }
    }
    if (p->silent)
        add_bar(r, p->name, "frames drawn after the grace period", (double)p->late_frames, 0, "",
                p->late_frames == 0 ? BS_BENCH_BAR_PASS : BS_BENCH_BAR_FAIL, NULL);
    if (p->is_return) { /* ticket 41: storage made on the frames back (loop uploads; the upload thread makes its own) */
        bool skipped = bs_bench_return_skipped(p->returns, r->return_skipped);
        add_bar(r, p->name, "new storage on the first frames back from playback", (double)p->return_makes, 0, "",
                skipped ? BS_BENCH_BAR_SKIP : p->return_makes == 0 ? BS_BENCH_BAR_PASS : BS_BENCH_BAR_FAIL,
                skipped ? "the playback screen never came up" : NULL);
        /* Ticket 84: those frames on their own, not diluted by the playback screen's. */
        bs_bench_back back = {.frames = p->back_frames,
                              .fr = {.intervals = p->back_intervals, .missed = p->back_missed}};
        bs_bench_back_verdict bv = bs_bench_back_judge(&back, skipped ? 0 : p->returns);
        if (skipped)
            snprintf(p->back_note, sizeof p->back_note, "the playback screen never came up");
        else if (!p->back_intervals)
            snprintf(p->back_note, sizeof p->back_note, "none of the %ld frames back came straight after another",
                     p->back_frames);
        else
            snprintf(p->back_note, sizeof p->back_note, "%ld intervals of %ld frames, the longest %.1f ms",
                     p->back_intervals, p->back_frames, p->back_longest_ms);
        add_bar(r, p->name, "missed vsyncs on the first frames back from playback",
                bv == BS_BENCH_BACK_SKIP ? NAN : (double)p->back_missed, 0, "",
                bv == BS_BENCH_BACK_PASS   ? BS_BENCH_BAR_PASS
                : bv == BS_BENCH_BACK_FAIL ? BS_BENCH_BAR_FAIL
                                           : BS_BENCH_BAR_SKIP,
                p->back_note);
        /* Ticket 85 (US-4 C): never played, the phase drew a message
         * screen; none of its bars is judged on that. */
        if (skipped)
            for (int k = first_bar; k < r->nb; k++) {
                r->bars[k].v = BS_BENCH_BAR_SKIP;
                r->bars[k].note = "skipped: the playback screen never came up (no Movie file reachable)";
            }
    }
}

void bs_bench_report_judge(bs_bench_results *r)
{
    r->nb = 0;
    for (int i = 0; i < BS_BENCH_REPORT_PHASES; i++)
        phase_bars(r, &r->ph[i]);
    add_bar(r, "load", "cold start to Home", r->cold_ms < 0 ? NAN : r->cold_ms, BS_BENCH_COLD_START_BAR_MS, "ms",
            r->cold_ms >= 0 && r->cold_ms < BS_BENCH_COLD_START_BAR_MS ? BS_BENCH_BAR_PASS : BS_BENCH_BAR_FAIL,
            r->cold_ms < 0 ? "Home never showed cards (sync the catalog first)" : NULL);
    if (r->standby_s <= 0)
        add_bar(r, "standby", "frames drawn in standby", NAN, 0, "", BS_BENCH_BAR_SKIP,
                "not run: set BIGSCREEN_BENCH_STANDBY_S on the machine with the TV");
    if (r->writes_known) { /* ticket 85: the script must not change the Household's state */
        bool untouched = bs_bench_state_untouched(r->writes0, r->writes1);
        add_bar(r, "run", "rows of the Household's state written to state.db", (double)(r->writes1 - r->writes0), 0,
                "", untouched ? BS_BENCH_BAR_PASS : BS_BENCH_BAR_FAIL,
                untouched ? NULL : "a sort, filter, Watch State, follow or track choice was saved during the run");
    }
    if (!r->complete) /* ticket 80: the phases so far may all hold; the run doesn't */
        add_bar(r, "run", "the script ran to its end", NAN, NAN, "", BS_BENCH_BAR_FAIL, r->stop_note);
}

bool bs_bench_report_held(const bs_bench_results *r)
{
    for (int i = 0; i < r->nb; i++)
        if (r->bars[i].v == BS_BENCH_BAR_FAIL)
            return false;
    return true;
}

static const char *verdict_word(bs_bench_bar_verdict v)
{
    return v == BS_BENCH_BAR_PASS ? "PASS" : v == BS_BENCH_BAR_FAIL ? "FAIL" : v == BS_BENCH_BAR_INFO ? "info" : "skip";
}

/* ---- The text report ------------------------------------------------------- */

static void capacity_text(const bs_bench_results *r, FILE *out)
{
    if (!r->capacity)
        return;
    const bs_bench_gpu_clocks *c = &r->clocks;
    bs_bench_pin pin = bs_bench_clock_pin(c);
    fprintf(out, "\ncapacity diagnostic (BIGSCREEN_BENCH_CAPACITY; ticket 60): ");
    if (pin == BS_BENCH_PIN_UNKNOWN) {
        fprintf(out, "the GPU's clock isn't readable here, so no capacity number.\n%s",
                r->gpu_clock_hint ? r->gpu_clock_hint : "");
    } else if (pin == BS_BENCH_PIN_NONE) {
        char cmds[1024];
        bs_bench_pin_commands(c, cmds, sizeof cmds);
        fprintf(out, "the clock is the governor's (%s, limits %.0f-%.0f MHz, hardware %.0f-%.0f), so the c+g95 above is\n"
                     "at the clocks the GPU clock lines show, not a capacity number. Only root can pin it: to measure at\n"
                     "full clock, run these, run the bench again with BIGSCREEN_BENCH_CAPACITY=1, then undo:\n%s",
                c->driver, c->min_mhz, c->max_mhz, c->floor_mhz, c->top_mhz, cmds);
    } else {
        char cmds[1024];
        bs_bench_pin_commands(c, cmds, sizeof cmds);
        const char *undo = strstr(cmds, "# undo");
        fprintf(out, "the clock is pinned at %.0f MHz (%s; the top is %.0f): each animating phase's \"capacity\" line in\n"
                     "the bars is its CPU+GPU p95 at that clock. Undo the pin when done:\n%s",
                c->min_mhz, c->driver, c->top_mhz, undo ? undo : "");
    }
}

void bs_bench_report_text(const bs_bench_results *r, FILE *out)
{
    const double budget = r->budget_ms;
    const bs_bench_phase_result *ph = r->ph;
    const int n = BS_BENCH_REPORT_PHASES;
    fprintf(out, "\nbigscreen --bench: %s, %dx%d at %.3f Hz (vsync budget %.2f ms, half %.2f ms)\n", r->backend, r->fb_w,
            r->fb_h, r->hz, budget, budget / 2);
    fprintf(out, "GL: %s; pacing: %s; timer queries: %s\n", r->gl_renderer, r->pacing,
            r->timer_queries ? "on" : "unavailable");
    {
        /* Ticket 60: which frame bar the animating phases get. */
        int fs_n = 0, win_n = 0;
        for (int i = 0; i < n; i++)
            if (ph[i].ran && ph[i].animating)
                bs_bench_phase_mode(ph[i].frames, ph[i].fs_frames) == BS_BENCH_FULLSCREEN ? fs_n++ : win_n++;
        const char *fs_rule = "fullscreen: frames are judged by missed vsyncs (<= 1%) and the frame interval (p99 <= 1.5\n"
                              "refresh periods); the CPU+GPU p95 is information, beside the GPU clock it ran at (the\n"
                              "governor clocks an iGPU down when the compositor scans us out; ticket 60)";
        const char *win_rule = "windowed: today's bar, frame CPU+GPU p95 within half the vsync budget and missed vsyncs <= 1%";
        if (fs_n && !win_n)
            fprintf(out, "window %s\n", fs_rule);
        else if (win_n && !fs_n)
            fprintf(out, "window %s\n", win_rule);
        else if (fs_n)
            fprintf(out, "window: mixed, by phase (the bars say which). %s; %s\n", fs_rule, win_rule);
        fprintf(out, "\n");
    }
    fprintf(out, "%-12s %6s %6s | %7s %7s %6s | %6s %6s %6s %6s | %6s %6s | %5s %5s %6s %4s\n", "phase", "secs", "frames",
            "int p50", "int p99", "miss%", "cpu50", "cpu95", "gpu95", "c+g95", "lat50", "lat99", "cpu%", "sw/s",
            "mainsw", "late");
    for (int i = 0; i < n; i++) {
        const bs_bench_phase_result *p = &ph[i];
        if (!p->ran)
            continue;
        fprintf(out, "%-12s %6.1f %6ld | %7.2f %7.2f %6.2f | %6.2f %6.2f %6.2f %6.2f | %6.1f %6.1f | %5.1f %5.1f %6ld %4ld\n",
                p->name, p->secs, p->frames, p->i50, p->i99, p->missed_pct, p->c50, p->c95, p->g95, p->t95, p->l50,
                p->l99, p->cpu_pct, p->sw_s, p->sw_main, p->late_frames);
    }

    fprintf(out, "\ncolumns: int = swap-to-swap ms between back-to-back frames (the compositor's callback stamps are in the JSON);\n"
                 "miss%% = missed vsyncs over vsync slots, from swap-to-swap intervals of back-to-back frames (> 1.5 periods);\n"
                 "cpu/gpu/c+g = frame CPU, GPU (GL_TIME_ELAPSED) and their sum, ms; lat = input to swap, ms;\n"
                 "cpu%% = process CPU as a share of one core; sw/s, mainsw = %s (all threads per\n"
                 "second, main thread total); late = frames swapped 600 ms or more into the phase (standby: BIGSCREEN_BENCH_STANDBY_GRACE_S).\n",
            r->switches_label);
    fprintf(out, "\ncard art per phase: shown = cards that came on screen, bare = of them without their art (bare\n"
                 "frames: card draws without it), ready = ms from on screen to its art drawn, for the bare ones (p50/p95/max,\n"
                 "count), upload max = the loop's texture work in one animating frame (any frame), ms (0 with the upload thread):\n");
    fprintf(out, "%-12s %6s %6s %7s | %7s %7s %7s %5s | %6s %6s\n", "phase", "shown", "bare", "frames", "rdy50", "rdy95",
            "rdymax", "n", "upmax", "(any)");
    for (int i = 0; i < n; i++) {
        const bs_bench_phase_result *p = &ph[i];
        if (!p->ran || p->silent)
            continue;
        fprintf(out, "%-12s %6zu %6zu %7zu | %7.1f %7.1f %7.1f %5zu | %6.2f %6.2f\n", p->name, p->cards_shown,
                p->cards_bare, p->card_frames_bare, p->rdy50, p->rdy95, p->rdymax, p->art_ready_n, p->upload_max_ms,
                p->upload_max_any_ms);
    }
    for (int i = 0; i < n; i++) {
        const bs_bench_phase_result *p = &ph[i];
        if (!p->ran || bs_bench_return_skipped(p->returns, p->is_return && r->return_skipped))
            continue;
        fprintf(out, "\nthe way back from playback (ticket 41), %s: %zu returns (stand-in Player loads %u), %zu frames watched; "
                     "new storage on them %zu (slowest %.2f ms), the most a frame's texture work took %.2f ms; storage made "
                     "before the first frame back: %s\n",
                p->name, p->returns, r->player_loads, p->return_frames, p->return_makes, p->return_make_max_ms,
                p->return_frame_max_ms, p->return_storage_ms >= 0 ? "yes" : "none");
        if (p->return_storage_ms >= 0)
            fprintf(out, "  (the slowest of that: %.2f ms)\n", p->return_storage_ms);
    }
    for (int i = 0; i < n; i++)
        if (!ph[i].ran && ph[i].skipped)
            fprintf(out, "\n%s was not measured: %s, so it and its bars are skipped\n", ph[i].name, ph[i].skipped);
    if (r->art_known)
        fprintf(out, "\nartwork: the bench waited %.1f s for the Artwork Pipeline to go quiet before idle (%zu images made "
                     "meanwhile)%s\n",
                r->art_waited_ms / 1000, r->art_wait_made,
                r->art_capped ? "; it was still busy at the cap, so idle ran anyway" : "");
    for (int i = 0; i < n; i++)
        if (ph[i].ran && ph[i].idle && bs_bench_idle_art_busy(ph[i].art_made))
            fprintf(out, "\n%s was measured while artwork was busy (%zu images made during it), so its bars are skipped\n",
                    ph[i].name, ph[i].art_made);
    if (r->return_skipped)
        fprintf(out, "\nthe way back from playback (ticket 41) was not measured: Play showed a message (no Movie file\n"
                     "reachable through [[path_map]]), so the rest of the return phase and all of its bars are skipped\n");
    const bs_art_store_stats *store = &r->store;
    if (r->store_known && store->asked != BS_ART_STORE_FILES)
        fprintf(out, "\nart store (ticket 37b): %s%s, first open %.1f ms, first queries %.1f ms, import %s; %zu reads from "
                     "the store, %zu from the files, %zu imported this run (open = the lookup, read = the blob read)\n",
                bs_art_store_names[store->kind], store->fell_back ? " (corrupt: fell back to the files)" : "",
                store->open_ms, store->index_ms,
                store->import_ms >= 0 ? (store->import_done ? "done this run" : "partial this run")
                                      : (store->import_done ? "done before" : "none"),
                store->hits, store->misses, store->imported);
    fprintf(out, "\nart I/O per phase (ticket 37; loads finished in the phase): files, ms in all, open+read share,\n"
                 "p95 ms of open, read, decode and upload (the exit log's \"art io:\" lines have the rest):\n");
    fprintf(out, "%-12s %6s %8s %6s | %7s %7s %7s %7s\n", "phase", "files", "ms", "o+r%", "open95", "read95", "dec95",
            "up95");
    for (int i = 0; i < n; i++) {
        const bs_bench_phase_result *p = &ph[i];
        if (!p->ran || !p->io_any)
            continue;
        const bs_art_io_summary *io = &p->io;
        const bs_art_io_cell *c = io->cell[BS_ART_IO_KINDS];
        fprintf(out, "%-12s %6zu %8.1f %6.1f | %7.3f %7.3f %7.3f %7.3f\n", p->name, io->files[BS_ART_IO_KINDS],
                io->total_ms, 100.0 * io->open_read_share, c[BS_ART_IO_OPEN].p95_ms, c[BS_ART_IO_READ].p95_ms,
                c[BS_ART_IO_DECODE].p95_ms, c[BS_ART_IO_UPLOAD].p95_ms);
    }
    if (r->layers) {
        fprintf(out, "\nGPU ms per frame by layer (mean/p95):\n%-12s", "phase");
        for (int l = 0; l < r->ncols; l++)
            fprintf(out, " %11s", bs_gfx_layer_names[l]);
        fprintf(out, "\n");
        for (int i = 0; i < n; i++) {
            if (!ph[i].ran || !ph[i].layer_any)
                continue;
            fprintf(out, "%-12s", ph[i].name);
            for (int l = 0; l < r->ncols; l++)
                fprintf(out, " %5.2f/%5.2f", ph[i].layer_mean[l], ph[i].layer_p95[l]);
            fprintf(out, "\n");
        }
    }
    bool busy_known = false;
    for (int i = 0; i < n; i++)
        busy_known = busy_known || (ph[i].ran && !isnan(ph[i].gpu_busy_per_frame));
    if (busy_known) {
        /* Ticket 42: a GL timer spans whatever else the GPU ran meanwhile
         * (the compositor, preempting); the kernel's count is ours only,
         * the upload thread's work included. */
        fprintf(out, "\nGPU busy, this process only (the kernel's per-client count, the upload thread's included),\n"
                     "ms a frame drawn, against the GL timer's mean (which also spans other processes' work):\n");
        for (int i = 0; i < n; i++) {
            const bs_bench_phase_result *p = &ph[i];
            if (p->ran && p->frames > 0 && !isnan(p->gpu_busy_per_frame))
                fprintf(out, "  %-12s busy %5.2f, timer mean %5.2f\n", p->name, p->gpu_busy_per_frame, p->gpu_mean);
        }
    }
    bool clock_known = false;
    for (int i = 0; i < n; i++)
        clock_known = clock_known || (ph[i].ran && ph[i].mhz_n);
    if (clock_known) {
        /* Ticket 42: the GPU's governor clocks down when the GPU has little
         * to do (KWin not compositing us, for one), and the same frame then
         * takes longer: gpu ms are time, not work. */
        fprintf(out, "\nGPU clock while each frame runs (%s, sampled at its swap), MHz mean and p50 of a %.0f top, beside\n"
                     "the GPU ms mean/p95 (the same work takes longer at a lower clock):\n",
                r->gpu_clock_source ? r->gpu_clock_source : "sysfs", r->gpu_max_mhz);
        for (int i = 0; i < n; i++) {
            const bs_bench_phase_result *p = &ph[i];
            if (p->ran && p->mhz_n)
                fprintf(out, "  %-12s %5.0f / %5.0f MHz; gpu %5.2f/%5.2f\n", p->name, p->mhz_mean, p->mhz_p50,
                        p->gpu_mean, p->g95);
        }
    }
    if (r->pres_on) {
        /* Tickets 42 and 43: what the compositor did with each frame. */
        fprintf(out, "\npresentation feedback (the compositor's, per frame): presented or discarded (replaced before it\n"
                     "was shown); zero copy = scanned out from our buffer (no composite; KWin sets it from 6.8 on, never\n"
                     "before); vsync = presented at a vblank;\n"
                     "2-in-1 = presented in the refresh the frame before already was (an extra frame); run start = a\n"
                     "run's frames 2-%d (KWin answers their callbacks early); missed = vblanks between frames of a run\n"
                     "with no new frame, by the compositor's counter; light = swap to presented, p50/p95 ms:\n",
                BS_BENCH_PRESENT_RUN_START_LAST);
        for (int i = 0; i < n; i++) {
            const bs_bench_phase_result *p = &ph[i];
            if (!p->ran || !p->frames)
                continue;
            const bs_bench_present_sum *ps = &p->ps;
            double pp = ps->presented ? 100.0 / (double)ps->presented : 0;
            fprintf(out, "  %-12s presentation: %ld presented, %ld discarded%s, zero-copy %.0f%%, vsync %.0f%%, "
                         "hw-clock %.0f%%, hw-completion %.0f%%, 2-in-1 %ld; run start: %ld frames, %ld discarded, %ld "
                         "2-in-1, %ld with a lost vblank, GPU thrown away %.2f ms/run; missed %ld/%ld; light %.1f/%.1f\n",
                    p->name, ps->presented, ps->discarded, ps->unanswered ? " (some unanswered)" : "",
                    pp * (double)ps->zero_copy, pp * (double)ps->vsync, pp * (double)ps->hw_clock,
                    pp * (double)ps->hw_completion, ps->same_refresh, ps->start_frames, ps->start_discarded,
                    ps->start_same_refresh, ps->start_lost_runs,
                    ps->runs ? ps->start_discarded_gpu_ms / (double)ps->runs : 0,
                    ps->msc_missed, ps->msc_slots, ps->latency_p50_ms, ps->latency_p95_ms);
        }
    }
    capacity_text(r, out);
    fprintf(out, "\nwake events and the longest drain (workers into the core, on the loop thread):\n");
    for (int i = 0; i < n; i++)
        if (ph[i].ran && ph[i].wakes)
            fprintf(out, "  %-12s %ld wakes, longest %.1f ms\n", ph[i].name, ph[i].wakes, ph[i].wake_max_ms);
    for (int i = 0; i < n; i++) {
        const bs_bench_phase_result *p = &ph[i];
        if (!p->ran || !p->idle)
            continue;
        double s = p->secs;
        fprintf(out, "\n%s: the loop woke %ld times (%.2f/s). Threads by %s, most first:\n", p->name, p->sleeps,
                s > 0 ? (double)p->sleeps / s : 0, r->switches_label);
        if (!p->top_n)
            fprintf(out, "  none\n");
        for (int k = 0; k < p->top_n; k++)
            fprintf(out, "  %6ld  %6.2f/s  tid %-8lu %s [%s]%s\n", p->top[k].n, s > 0 ? (double)p->top[k].n / s : 0,
                    p->top[k].tid, p->top[k].name,
                    p->top[k].compositor ? "compositor cursor"
                    : p->top[k].ours     ? "ours"
                                         : "driver/OS",
                    p->top[k].tid == r->main_tid ? " [the loop]" : "");
        if (p->switches_known) {
            char mods[512];
            modules_text(&p->split, mods, sizeof mods);
            fprintf(out, "  bigscreen's own threads %.2f/s; driver/OS threads %.2f/s, %d at >= %.0f/s: %s\n",
                    bs_bench_split_ours_per_s(&p->split), bs_bench_split_driver_per_s(&p->split),
                    p->split.driver_threads, BS_BENCH_DRIVER_ACTIVE_PER_S, mods);
            fprintf(out, "  SDL's Wayland cursor thread (compositor-driven, outside the bar) %.2f/s\n",
                    bs_bench_split_compositor_per_s(&p->split));
        }
    }
    fprintf(out, "\ndriver baseline (one plain GL window and context, before the renderer and workers): ");
    if (!r->base_from) {
        fprintf(out, "baseline unknown\n");
    } else if (r->base_split.secs > 0) {
        char mods[512];
        modules_text(&r->base_split, mods, sizeof mods);
        fprintf(out, "%d driver/OS threads at >= %.0f/s, %.2f/s in all, over %.1f s here: %s\n", r->drv_base.threads,
                BS_BENCH_DRIVER_ACTIVE_PER_S, r->drv_base.rate, r->base_split.secs, mods);
    } else {
        fprintf(out, "%d driver/OS threads, %.2f/s, from %s\n", r->drv_base.threads, r->drv_base.rate, r->base_from);
    }
    if (r->base_from)
        fprintf(out, "  the guard fails on more such threads while idle, or a rate over baseline x %.2f + %.1f/s (%.2f/s)\n",
                BS_BENCH_DRIVER_RATE_FACTOR, BS_BENCH_DRIVER_RATE_SLACK_PER_S,
                bs_bench_driver_rate_limit(r->drv_base.rate));
    fprintf(out, "\ncold start to the first Home frame with cards: ");
    if (r->cold_ms < 0)
        fprintf(out, "never reached Home with cards\n");
    else if (r->base_pause_ms > 0)
        fprintf(out, "%.0f ms (less the %.0f ms driver baseline sample, plus the %.0f ms of the Display adapter's and the core's opening it hid)\n",
                r->cold_ms, r->base_pause_ms, r->cold_hidden_ms);
    else
        fprintf(out, "%.0f ms\n", r->cold_ms);

    fprintf(out, "\nbars:\n");
    for (int i = 0; i < r->nb; i++) {
        const bs_bench_bar *b = &r->bars[i];
        if (b->v == BS_BENCH_BAR_INFO && isnan(b->value)) { /* a list, not a number */
            fprintf(out, "  info  %-12s %s: %s\n", b->phase, b->what, b->note);
            continue;
        }
        /* Information with a number (ticket 60: fullscreen's CPU+GPU p95, the
         * capacity diagnostic): shown against the limit, not judged. */
        fprintf(out, "  %s  %-12s %-52s ", verdict_word(b->v), b->phase, b->what);
        if (isnan(b->value))
            fprintf(out, "n/a");
        else
            fprintf(out, "%.2f%s (limit %.2f%s%s)", b->value, b->unit, b->limit, b->unit,
                    b->v == BS_BENCH_BAR_INFO ? ", not judged" : "");
        if (b->note)
            fprintf(out, "  [%s]", b->note);
        fprintf(out, "\n");
    }
    fprintf(out, "\n%s\n", bs_bench_report_held(r) ? "bench: all bars held" : "bench: BARS FAILED");
}

/* ---- The JSON ------------------------------------------------------------------ */

/* A JSON string: quotes, backslashes and control characters escaped
 * (bench_rules.h). */
static void json_str(FILE *f, const char *s)
{
    char small[256];
    size_t need = bs_bench_json_escape(s, small, sizeof small);
    if (need < sizeof small) {
        fputs(small, f);
        return;
    }
    char *big = bs_xmalloc(need + 1);
    bs_bench_json_escape(s, big, need + 1);
    fputs(big, f);
    free(big);
}

static void json_num(FILE *f, const char *key, double v, bool last)
{
    if (isnan(v))
        fprintf(f, "\"%s\": null%s", key, last ? "" : ", ");
    else
        fprintf(f, "\"%s\": %.3f%s", key, v, last ? "" : ", ");
}

static void json_modules(FILE *f, const bs_bench_split *s)
{
    fprintf(f, "[");
    for (int m = 0; m < s->module_n; m++) {
        const bs_bench_module *mod = &s->modules[m];
        fprintf(f, "%s{\"module\": ", m ? ", " : "");
        json_str(f, mod->name);
        fprintf(f, ", \"threads\": %d, \"active_threads\": %d, \"ctx_switches\": %ld, ", mod->threads, mod->active,
                mod->n);
        json_num(f, "per_s", s->secs > 0 ? (double)mod->n / s->secs : NAN, true);
        fprintf(f, "}");
    }
    fprintf(f, "]");
}

/* The art store (ticket 37b): which one served, its first open (where
 * Defender scans it), its first queries and the one-off import; null where
 * there was none (the files). */
static void json_art_store(FILE *f, const bs_bench_results *r)
{
    bs_art_store_stats st = r->store_known ? r->store
                                           : (bs_art_store_stats){.open_ms = -1, .index_ms = -1, .import_ms = -1};
    fprintf(f, "  \"art_store\": \"%s\", \"art_store_asked\": \"%s\", ", bs_art_store_names[st.kind],
            bs_art_store_names[st.asked]);
    json_num(f, "store_open_ms", st.open_ms < 0 ? NAN : st.open_ms, false);
    json_num(f, "store_index_ms", st.index_ms < 0 ? NAN : st.index_ms, false);
    json_num(f, "import_ms", st.import_ms < 0 ? NAN : st.import_ms, false);
    fprintf(f, "\"import_done\": %s, \"store_imported\": %zu, \"store_hits\": %zu, \"store_misses\": %zu, "
               "\"store_fell_back\": %s,\n",
            st.import_done ? "true" : "false", st.imported, st.hits, st.misses, st.fell_back ? "true" : "false");
}

/* Art I/O timing (ticket 37): per kind and stage, count and ms. */
static void json_art_io(FILE *f, const bs_art_io_summary *s)
{
    fprintf(f, "{\"files\": %zu, ", s->files[BS_ART_IO_KINDS]);
    json_num(f, "total_ms", s->total_ms, false);
    json_num(f, "open_read_ms", s->open_read_ms, false);
    json_num(f, "open_read_pct", 100.0 * s->open_read_share, false);
    json_num(f, "file_io_ms", s->file_io_ms, false);
    json_num(f, "file_io_pct", 100.0 * s->file_io_share, false);
    fprintf(f, "\"dropped\": %zu, \"kinds\": {", s->dropped);
    bool first = true;
    for (int k = 0; k <= BS_ART_IO_KINDS; k++) {
        if (!s->files[k])
            continue;
        fprintf(f, "%s\"%s\": {\"files\": %zu", first ? "" : ", ", k < BS_ART_IO_KINDS ? bs_art_io_kind_names[k] : "all",
                s->files[k]);
        first = false;
        for (int st = 0; st < BS_ART_IO_STAGES; st++) {
            const bs_art_io_cell *c = &s->cell[k][st];
            if (!c->n)
                continue;
            fprintf(f, ", \"%s\": {\"n\": %zu, ", bs_art_io_stage_names[st], c->n);
            json_num(f, "p50_ms", c->p50_ms, false);
            json_num(f, "p95_ms", c->p95_ms, false);
            json_num(f, "max_ms", c->max_ms, false);
            json_num(f, "total_ms", c->total_ms, true);
            fprintf(f, "}");
        }
        fprintf(f, "}");
    }
    fprintf(f, "}}");
}

static void json_phase(FILE *jf, const bs_bench_results *r, const bs_bench_phase_result *p)
{
    bool fs = bs_bench_phase_mode(p->frames, p->fs_frames) == BS_BENCH_FULLSCREEN;
    fprintf(jf, "{\"name\": ");
    json_str(jf, p->name);
    fprintf(jf, ", \"description\": ");
    json_str(jf, p->what);
    fprintf(jf, ", ");
    json_num(jf, "seconds", p->secs, false);
    fprintf(jf, "\"frames\": %ld, \"late_frames\": %ld, ", p->frames, p->late_frames);
    fprintf(jf, "\"window_mode\": \"%s\", \"fullscreen_frames\": %ld, ", !p->frames ? "none" : fs ? "fullscreen" : "windowed",
            p->fs_frames);
    if (p->animating)
        fprintf(jf, "\"frame_bar\": \"%s\", ", fs ? "missed_and_interval" : "cpu_gpu_p95_and_missed");
    json_num(jf, "interval_p50_ms", p->i50, false);
    json_num(jf, "interval_p99_ms", p->i99, false);
    fprintf(jf, "\"interval_source\": \"%s\", \"swap_intervals\": %ld, \"vsync_slots\": %ld, \"missed_vsyncs\": %ld, ",
            "swap", p->swap_intervals, p->slots, p->missed);
    json_num(jf, "swap_interval_p50_ms", p->i50, false);
    json_num(jf, "swap_interval_p99_ms", p->i99, false);
    json_num(jf, "missed_pct", p->missed_pct, false);
    fprintf(jf, "\"run_starts\": %ld, \"runs_with_start_misses\": %ld, \"run_start_missed_vsyncs\": %ld, "
                "\"run_start_slots\": %ld, \"steady_missed_vsyncs\": %ld, \"steady_slots\": %ld, ",
            p->runs, p->runs_start_missed, p->start_missed, p->start_slots, p->missed - p->start_missed,
            p->slots - p->start_slots);
    fprintf(jf, "\"callback_intervals\": %ld, \"back_to_back_fps\": %.2f, \"back_to_back_fps_all\": %.2f, "
                "\"fps_intervals\": %ld, \"fps_from_run_frame\": %d, ",
            p->cb_intervals, p->fps, p->fps_all, p->fps_intervals, r->owns ? BS_BENCH_FPS_RUN_START + 2 : 2);
    json_num(jf, "callback_interval_p50_ms", p->cb50, false);
    json_num(jf, "callback_interval_p99_ms", p->cb99, false);
    json_num(jf, "cpu_p50_ms", p->c50, false);
    json_num(jf, "cpu_p95_ms", p->c95, false);
    json_num(jf, "gpu_p95_ms", p->g95, false);
    json_num(jf, "cpu_gpu_p95_ms", p->t95, false);
    json_num(jf, "latency_p50_ms", p->l50, false);
    json_num(jf, "latency_p99_ms", p->l99, false);
    fprintf(jf, "\"wake_events\": %ld, ", p->wakes);
    json_num(jf, "wake_drain_max_ms", p->wake_max_ms, false);
    fprintf(jf, "\"ctx_switches\": %ld, \"main_thread_ctx_switches\": %ld, ", p->sw_all, p->sw_main);
    json_num(jf, "ctx_switches_per_s", p->sw_s, false);
    fprintf(jf, "\"loop_wakeups\": %ld, ", p->sleeps);
    fprintf(jf, "\"cards_shown\": %zu, \"cards_without_art\": %zu, \"card_frames_without_art\": %zu, "
                "\"card_art_ready_n\": %zu, ",
            p->cards_shown, p->cards_bare, p->card_frames_bare, p->art_ready_n);
    json_num(jf, "card_art_ready_p50_ms", p->rdy50, false);
    json_num(jf, "card_art_ready_p95_ms", p->rdy95, false);
    json_num(jf, "card_art_ready_max_ms", p->rdymax, false);
    json_num(jf, "card_wait_all_p95_ms", p->wait95, false);
    json_num(jf, "card_wait_all_p99_ms", p->wait99, false);
    json_num(jf, "upload_frame_max_ms", p->upload_max_ms, false);
    json_num(jf, "upload_frame_max_any_ms", p->upload_max_any_ms, false);
    fprintf(jf, "\"returns\": %zu, \"return_frames\": %zu, \"return_new_storage\": %zu, ", p->returns, p->return_frames,
            p->return_makes);
    fprintf(jf, "\"back_frames\": %ld, \"back_intervals\": %ld, \"back_missed_vsyncs\": %ld, ", p->back_frames,
            p->back_intervals, p->back_missed);
    json_num(jf, "back_interval_max_ms", p->back_intervals ? p->back_longest_ms : NAN, false);
    json_num(jf, "return_new_storage_max_ms", p->return_make_max_ms, false);
    json_num(jf, "return_upload_frame_max_ms", p->return_frame_max_ms, false);
    json_num(jf, "return_storage_before_ms", p->return_storage_ms >= 0 ? p->return_storage_ms : NAN, false);
    fprintf(jf, "\"art_io\": ");
    json_art_io(jf, &p->io);
    fprintf(jf, ", ");
    if (p->idle) {
        fprintf(jf, "\"ctx_switches_by_thread\": [");
        for (int k = 0; k < p->top_n; k++) {
            fprintf(jf, "%s{\"tid\": %lu, \"name\": ", k ? ", " : "", p->top[k].tid);
            json_str(jf, p->top[k].name);
            fprintf(jf, ", \"origin\": ");
            json_str(jf, p->top[k].origin);
            fprintf(jf, ", \"ours\": %s, \"ctx_switches\": %ld, \"loop\": %s}", p->top[k].ours ? "true" : "false",
                    p->top[k].n, p->top[k].tid == r->main_tid ? "true" : "false");
        }
        fprintf(jf, "], ");
        bool known = p->switches_known;
        fprintf(jf, "\"own_ctx_switches\": %ld, ", p->split.ours);
        json_num(jf, "own_ctx_switches_per_s", known ? bs_bench_split_ours_per_s(&p->split) : NAN, false);
        fprintf(jf, "\"cursor_thread_ctx_switches\": %ld, ", p->split.compositor);
        json_num(jf, "cursor_thread_ctx_switches_per_s", known ? bs_bench_split_compositor_per_s(&p->split) : NAN,
                 false);
        fprintf(jf, "\"driver_ctx_switches\": %ld, ", p->split.driver);
        json_num(jf, "driver_ctx_switches_per_s", known ? bs_bench_split_driver_per_s(&p->split) : NAN, false);
        fprintf(jf, "\"driver_threads\": %d, \"driver_threads_by_module\": ", p->split.driver_threads);
        json_modules(jf, &p->split);
        fprintf(jf, ", ");
    }
    if (r->pres_on) {
        const bs_bench_present_sum *ps = &p->ps;
        fprintf(jf, "\"presentation\": {\"presented\": %ld, \"discarded\": %ld, \"unanswered\": %ld, "
                    "\"zero_copy\": %ld, \"vsync\": %ld, \"hw_clock\": %ld, \"hw_completion\": %ld, "
                    "\"same_refresh\": %ld, \"runs\": %ld, \"run_start_frames\": %ld, "
                    "\"run_start_discarded\": %ld, \"run_start_same_refresh\": %ld, ",
                ps->presented, ps->discarded, ps->unanswered, ps->zero_copy, ps->vsync, ps->hw_clock, ps->hw_completion,
                ps->same_refresh, ps->runs, ps->start_frames, ps->start_discarded, ps->start_same_refresh);
        json_num(jf, "zero_copy_pct", ps->presented ? 100.0 * (double)ps->zero_copy / (double)ps->presented : NAN, false);
        json_num(jf, "discarded_gpu_ms", ps->discarded_gpu_ms, false);
        json_num(jf, "run_start_discarded_gpu_ms_per_run", ps->runs ? ps->start_discarded_gpu_ms / (double)ps->runs : NAN,
                 false);
        fprintf(jf, "\"msc_slots\": %ld, \"msc_missed\": %ld, \"run_start_lost_vblank_runs\": %ld, ", ps->msc_slots,
                ps->msc_missed, ps->start_lost_runs);
        json_num(jf, "swap_to_present_p50_ms", ps->latency_p50_ms >= 0 ? ps->latency_p50_ms : NAN, false);
        json_num(jf, "swap_to_present_p95_ms", ps->latency_p95_ms >= 0 ? ps->latency_p95_ms : NAN, true);
        fprintf(jf, "}, ");
    }
    json_num(jf, "gpu_busy_per_frame_ms", p->gpu_busy_per_frame, false);
    json_num(jf, "gpu_clock_mhz_mean", p->mhz_n ? p->mhz_mean : NAN, false);
    json_num(jf, "gpu_clock_top_mhz", p->mhz_n ? r->gpu_max_mhz : NAN, false);
    json_num(jf, "gpu_clock_mhz_p50", p->mhz_n ? p->mhz_p50 : NAN, false);
    json_num(jf, "process_cpu_pct", p->cpu_pct, !r->layers);
    if (r->layers) {
        fprintf(jf, "\"gpu_layers_ms\": {");
        for (int l = 0; l < r->ncols; l++) {
            fprintf(jf, "%s\"%s\": {", l ? ", " : "", bs_gfx_layer_names[l]);
            json_num(jf, "mean", p->layer_mean[l], false);
            json_num(jf, "p95", p->layer_p95[l], true);
            fprintf(jf, "}");
        }
        fprintf(jf, "}");
    }
    fprintf(jf, "}");
}

static void json_capacity(FILE *jf, const bs_bench_results *r)
{
    if (!r->capacity)
        return;
    const bs_bench_gpu_clocks *c = &r->clocks;
    static const char *const names[] = {"unknown", "none", "top", "below_top"};
    fprintf(jf, "  \"capacity\": {\"pin\": \"%s\", \"driver\": ", names[bs_bench_clock_pin(c)]);
    if (c->driver)
        json_str(jf, c->driver);
    else
        fprintf(jf, "null");
    fprintf(jf, ", ");
    json_num(jf, "min_mhz", c->known ? c->min_mhz : NAN, false);
    json_num(jf, "max_mhz", c->known ? c->max_mhz : NAN, false);
    json_num(jf, "floor_mhz", c->known && c->floor_mhz > 0 ? c->floor_mhz : NAN, false);
    json_num(jf, "top_mhz", c->known ? c->top_mhz : NAN, true);
    fprintf(jf, "},\n");
}

void bs_bench_report_json(const bs_bench_results *r, FILE *jf)
{
    fprintf(jf, "{\n  \"backend\": ");
    json_str(jf, r->backend ? r->backend : "");
    fprintf(jf, ", \"gl_renderer\": ");
    json_str(jf, r->gl_renderer ? r->gl_renderer : "");
    fprintf(jf, ", \"width\": %d, \"height\": %d,\n", r->fb_w, r->fb_h);
    fprintf(jf, "  \"refresh_hz\": %.3f, \"vsync_budget_ms\": %.3f, \"pacing\": ", r->hz, r->budget_ms);
    json_str(jf, r->pacing_json ? r->pacing_json : "");
    fprintf(jf, ", \"timer_queries\": %s,\n", r->timer_queries ? "true" : "false");
    if (r->cold_ms < 0)
        fprintf(jf, "  \"cold_start_ms\": null,\n");
    else
        fprintf(jf, "  \"cold_start_ms\": %.1f, \"cold_start_beside_hidden_ms\": %.1f,\n", r->cold_ms, r->cold_hidden_ms);
    /* Each stage's end, ms since the process started (cold_start.h). */
    fprintf(jf, "  \"cold_start_stages\": {");
    for (int s = 0; s < r->stage_n; s++) {
        fprintf(jf, "%s", s ? ", " : "");
        json_str(jf, r->stage_name[s]);
        fprintf(jf, ": %.1f", r->stage_ms[s]);
    }
    fprintf(jf, "},\n");
    json_art_store(jf, r);
    fprintf(jf, "  \"driver_baseline\": {\"source\": ");
    if (r->base_from)
        json_str(jf, r->base_from);
    else
        fprintf(jf, "null");
    fprintf(jf, ", \"pause_ms\": %.1f, ", r->base_pause_ms);
    json_num(jf, "seconds", r->base_from && r->base_split.secs > 0 ? r->base_split.secs : NAN, false);
    if (r->base_from)
        fprintf(jf, "\"threads\": %d, ", r->drv_base.threads);
    else
        fprintf(jf, "\"threads\": null, ");
    json_num(jf, "ctx_switches_per_s", r->base_from ? r->drv_base.rate : NAN, false);
    json_num(jf, "rate_limit_per_s", r->base_from ? bs_bench_driver_rate_limit(r->drv_base.rate) : NAN, false);
    fprintf(jf, "\"by_module\": ");
    json_modules(jf, &r->base_split);
    fprintf(jf, "},\n");
    fprintf(jf, "  \"driver_rate_factor\": %.2f, \"driver_rate_slack_per_s\": %.2f, \"driver_active_per_s\": %.2f,\n",
            BS_BENCH_DRIVER_RATE_FACTOR, BS_BENCH_DRIVER_RATE_SLACK_PER_S, BS_BENCH_DRIVER_ACTIVE_PER_S);
    fprintf(jf, "  \"phases\": [\n");
    bool first = true;
    for (int i = 0; i < BS_BENCH_REPORT_PHASES; i++) {
        if (!r->ph[i].ran)
            continue;
        fprintf(jf, "%s    ", first ? "" : ",\n");
        first = false;
        json_phase(jf, r, &r->ph[i]);
    }
    fprintf(jf, "\n  ],\n");
    fprintf(jf, "  \"art_io\": ");
    json_art_io(jf, &r->io_all);
    fprintf(jf, ",\n");
    json_capacity(jf, r);
    fprintf(jf, "  \"bars\": [\n");
    int json_bars = 0;
    for (int i = 0; i < r->nb; i++) {
        const bs_bench_bar *b = &r->bars[i];
        if (b->v == BS_BENCH_BAR_INFO && isnan(b->value))
            continue; /* a list, not a number: the text has it */
        fprintf(jf, "%s    {\"phase\": ", json_bars++ ? ",\n" : "");
        json_str(jf, b->phase);
        fprintf(jf, ", \"bar\": ");
        json_str(jf, b->what);
        fprintf(jf, ", ");
        json_num(jf, "value", b->value, false);
        json_num(jf, "limit", b->limit, false);
        if (b->note) {
            fprintf(jf, "\"note\": ");
            json_str(jf, b->note);
            fprintf(jf, ", ");
        }
        fprintf(jf, "\"result\": \"%s\"}", verdict_word(b->v));
    }
    if (json_bars)
        fprintf(jf, "\n");
    fprintf(jf, "  ],\n");
    if (r->art_known) /* ticket 256 */
        fprintf(jf, "  \"artwork_wait\": {\"seconds\": %.1f, \"images_made\": %zu, \"capped\": %s},\n",
                r->art_waited_ms / 1000, r->art_wait_made, r->art_capped ? "true" : "false");
    fprintf(jf, "  \"complete\": %s, ", r->complete ? "true" : "false");
    if (!r->complete) {
        fprintf(jf, "\"stopped\": ");
        json_str(jf, r->stop_note ? r->stop_note : "");
        fprintf(jf, ", ");
    }
    /* What the JSON can say: the write's own outcome is known after it. */
    fprintf(jf, "\"pass\": %s\n}\n",
            bs_bench_run_passes(bs_bench_report_held(r), r->complete, r->gave_up, true) ? "true" : "false");
}
