/*
 * `bigscreen --bench` (ticket 24): a scripted run of the real window that
 * reports, per phase, what the Platform Loop and Renderer cost, and checks
 * it against the agreed bars (spec, "Outside the automated seams").
 *
 * The loop calls these hooks and nothing else; the script drives the core
 * only through Actions (bs_core_on_action, and bs_core_on_held_action for
 * holds), so the Household's [keys] can't change what it does (ticket 85).
 * It is closed-loop where it matters: each phase starts with a check of the
 * Screen Model, each navigation is followed by one, and Select is sent only
 * when the focused item is the one the script means; a check that fails
 * stops the run, named by its step. It refuses to start unless both grids
 * are sorted A-Z with no filter, and a run that wrote any of the
 * Household's state to state.db fails (bs_core_household_writes). When Play
 * shows a message (no Movie file reachable), the rest of the return phase
 * and its bars are skipped, and the report says so. Home's phases don't
 * depend on the rows' lengths: the home-scroll's held Left is let go at the
 * row's first card and the fanart moves have no Left, so neither reaches
 * the rail (ticket 160; tests/core/test_bench_home.c).
 * Phases: load (start to Home with cards, plus a settle), idle, home-scroll,
 * home-fanart (cross-fades), movies-grid, fast-scroll (Down held through
 * the Movies grid at the key repeat, then letter-strip jumps; the grid
 * sorted A-Z), pages (open and close), return (Play and Stop on Movie
 * pages with a stand-in Player, bench_player.h: the first frames back,
 * ticket 41), standby (only when asked for), hidden (the window is
 * minimised).
 *
 * Per phase: frame intervals (swap to swap; on Wayland the frame
 * callbacks' stamps are in the JSON too) p50/p99, missed vsyncs, frame CPU and GPU time (GL
 * timer queries), input-to-swap latency, idle wakeups (context switches),
 * frames drawn while hidden or in standby, process CPU, and card art: cards
 * that came on screen without their art, how long it took to be drawn
 * (p50/p95/max), the most a frame's art uploads took on the loop. Overall: cold start
 * to the first Home frame with cards.
 *
 * Bars (a phase is only checked where it applies):
 *   missed vsyncs <= 1%, none ahead of the display    (animating phases)
 *   windowed: frame CPU+GPU p95 <= half the vsync budget (animating phases)
 *   fullscreen: frame interval p99 <= 1.5 refresh periods (animating phases);
 *         the CPU+GPU p95 is information, beside the GPU clock it ran at
 *         (bench_rules.h; ticket 60: fullscreen, an iGPU's governor runs
 *         our frames at its floor clock, so the p95 measured the governor)
 *   return: no missed vsync on the first 60 frames back from playback,
 *         judged on their own (ticket 84)
 *   0 frames while hidden or in standby
 *   idle: 0 frames, < 1 wakeup/s on bigscreen's own threads (the loop, our
 *         workers, SDL's and mpv's), with the driver's and the OS's threads
 *         listed beside it by module and not judged; but no more driver/OS
 *         threads waking >= 1/s, and no materially higher driver/OS rate,
 *         than a baseline of one plain GL window and context (bench_rules.h;
 *         ticket 24's amendment, 2026-11-10); a thread that started or
 *         ended in the phase counts as a wakeup; and process CPU < 1% of
 *         one core (ticket 83: a thread that spins never blocks)
 *   cold start to Home < 1000 ms (less the baseline's sample, plus any of
 *         the Display adapter's and the core's opening the sample hid:
 *         ticket 86, bench_rules.h)
 *
 * The baseline is sampled at create, before the renderer, its upload
 * context and the workers exist (3 s, 1 s short). The idle phase starts
 * once no frame has been drawn for 3 s.
 *
 * The library (ticket 250): headless and dev-box runs use
 * tools/bench-fixture.sh, the bench library: 572 Movies and a Recently
 * Added Movies row of 13, so home-scroll runs (bs_bench_scroll_row) and
 * the grid phases measure a grid as long as winbox's
 * (tests/core/test_bench_fixture.c). The 52-Movie default fixture skips
 * home-scroll and gives an 8-row grid.
 *
 * Environment (read here; the CLI only has --bench):
 *   BIGSCREEN_BENCH_JSON=<file>   where the JSON goes (default ./bigscreen-bench.json)
 *   BIGSCREEN_BENCH_STANDBY_S=<n> add a standby phase of n seconds: the operator turns
 *                                 the TV off meanwhile (see the ticket), 0/unset = skip
 *   BIGSCREEN_BENCH_DPMS=1        turn the display off at the start of the standby phase (needs
 *                                 BIGSCREEN_BENCH_STANDBY_S too: DPMS alone skips standby)
 *                                 and on at its end (bench_os.h: `kscreen-doctor --dpms`
 *                                 on Linux; SC_MONITORPOWER, then a SendInput move, on Windows)
 *
 * The screensaver and the display's and system's sleep are held off for the
 * whole run (keep_awake.h, ticket 65), except that the display hold is let
 * go while BIGSCREEN_BENCH_DPMS has the display off.
 *   BIGSCREEN_BENCH_SHORT=1       a quarter-length script, for mechanics checks
 *   BIGSCREEN_BENCH_LAYERS=1      GPU time per layer (gfx.h's timestamps) in the report and JSON
 *   BIGSCREEN_BENCH_DRIVER_BASELINE="threads=<n>,rate=<per s>"
 *                                 a stored baseline for this machine instead of the sample at
 *                                 create; "baseline unknown" (the guard skipped) with neither
 *   BIGSCREEN_BENCH_CAPACITY=1    the capacity diagnostic (ticket 60): whether the GPU clock
 *                                 is pinned; pinned, each animating phase's CPU+GPU p95 at that
 *                                 clock; not, the root commands that pin it and undo it
 *   BIGSCREEN_BENCH_TRACE=<file>  one line per frame: phase, CPU/GPU ms, swap interval, the wait
 *                                 for the frame callback (and the layers, with the above; and
 *                                 the presentation feedback, below)
 *
 * On Wayland the bench also asks for presentation feedback on every frame
 * (pacer.h; tickets 42 and 43): per phase, frames presented or discarded,
 * zero copy (direct scanout), two in one refresh, the vblanks the
 * compositor saw missed, and the GPU time spent on discarded frames.
 */
/*
 * Where it lives (ticket 93): the script and these hooks in bench.c; the
 * frame accounting and every rule a bar applies in bench_rules.c (pure,
 * tests/ui/test_bench_rules.c); the report, judged and written from one
 * results struct, in bench_report.c (tests/ui/test_bench_report.c renders
 * a fixed one, and a fixed run's whole report against a kept copy).
 */
#ifndef BS_UI_BENCH_H
#define BS_UI_BENCH_H

#include <SDL3/SDL.h>
#include <stdbool.h>

#include "core/core.h"

typedef struct bs_bench bs_bench;

/* Needs the GL context current, and is called before the renderer and the
 * workers start: it samples the driver baseline first. `owns_frames`: the pacer paces from the
 * Wayland frame callback (its timestamps then measure the vsyncs).
 * `pacing`, `pacing_json`: how, for the report (bs_pacer_label). */
bs_bench *bs_bench_create(SDL_Window *window, bool owns_frames, const char *pacing, const char *pacing_json);
/* The art cache, once the renderer exists: each phase reports cards drawn
 * without their art and how long card art took (textures.h's counts). */
struct bs_textures;
void bs_bench_set_textures(bs_bench *b, struct bs_textures *tex);
/* The Artwork Pipeline (ticket 256): before the script (and so idle)
 * starts, the bench waits for it to have nothing queued or in flight, up
 * to BS_BENCH_ART_WAIT_CAP_MS; idle's bars are skipped, with a note, when
 * it made images during the phase. NULL: nothing to wait for. */
struct bs_artwork;
void bs_bench_set_artwork(bs_bench *b, struct bs_artwork *art);
/* Ticket 86: the loop reached the Display adapter's join at `join_ms`
 * (loop clock), and the adapter's opener thread had finished at `done_ms`
 * (-1: it opened on the main thread). */
void bs_bench_set_adapter(bs_bench *b, double join_ms, double done_ms);
/* Prints the report and writes the JSON; true when every bar held. */
bool bs_bench_finish(bs_bench *b, const char *backend, const char *gl_renderer, int fb_w, int fb_h);
void bs_bench_destroy(bs_bench *b);

/* Top of each loop iteration. Runs the script; false once it is over (the
 * loop should quit). */
bool bs_bench_poll(bs_bench *b, bs_core *core, double now_ms);
/* The standby phase is turning the display off (BIGSCREEN_BENCH_DPMS):
 * the loop lets go of its display hold meanwhile (keep_awake.h). False
 * for NULL. */
bool bs_bench_display_off(const bs_bench *b);
/* When the script next needs the loop (monotonic ms), or -1. */
double bs_bench_next_deadline_ms(const bs_bench *b);

/* Around the drawing of one frame (the GPU query brackets them). */
void bs_bench_frame_begin(bs_bench *b);
void bs_bench_frame_end(bs_bench *b);
/* Right after SDL_GL_SwapWindow returned. */
void bs_bench_swapped(bs_bench *b, double now_ms, const bs_screen_model *model);
/* The loop went to sleep (waiting for an event or a deadline). */
void bs_bench_slept(bs_bench *b);
/* The wake handler ran from t0 to t1 (the workers drained into the core). */
void bs_bench_wake(bs_bench *b, double t0_ms, double t1_ms);
/* A frame callback was answered; `time_ms` is the compositor's timestamp. */
void bs_bench_frame_callback(void *b, uint32_t time_ms);
/* Presentation feedback is on (bs_pacer_set_presentation said so). */
void bs_bench_set_presentation(bs_bench *b, bool on);
/* A frame's presentation feedback (a bs_pacer_presented). */
struct bs_pacer_presented;
void bs_bench_presented(void *b, const struct bs_pacer_presented *pr);
/* The loop waited for the frame callback from t0 to t1 (for the trace). */
void bs_bench_waited(bs_bench *b, double t0_ms, double t1_ms);
#endif
