/*
 * Which section of a loop pass held the loop (D-loop decision 1): every
 * section loop.c times is fed here, and a run of 100 ms or more is logged
 * by name, at most once per section every 10 s; slow runs in between are
 * counted and come out with the next line. While the loop thread is held
 * nothing else runs, window messages included (past 5 s Windows shows its
 * "Not Responding" ghost), so these lines name what to look at.
 *
 * Pure, so tests/ui/ runs it on every OS; loop.c keeps one per loop.
 */
#ifndef BS_UI_LOOP_SLOW_H
#define BS_UI_LOOP_SLOW_H

#include <stdbool.h>
#include <stddef.h>

#define BS_LOOP_SLOW_MS 100.0             /* a section this long is logged */
#define BS_LOOP_SLOW_LOG_EVERY_MS 10000.0 /* per section: one line at most this often; the rest are counted */

typedef enum bs_loop_section {
    BS_SEC_EVENTS,        /* SDL events handled, less the sections below that ran inside them */
    BS_SEC_POLL_CORE,     /* opt->poll_core (cli.c: start-up news) */
    BS_SEC_TICK,          /* bs_core_tick, after_input, check_fullscreen, less a restart inside */
    BS_SEC_RESTART,       /* Try again: opt->restart */
    BS_SEC_DRAIN_HTTP,
    BS_SEC_DRAIN_FS,
    BS_SEC_DRAIN_ART,
    BS_SEC_DRAIN_PLAYER,
    BS_SEC_DRAIN_DISPLAY,
    BS_SEC_RAISE,         /* bs_ui_raise_take */
    BS_SEC_PADS,          /* bs_devices_on_wake */
    BS_SEC_UPDATE,        /* bs_renderer_update */
    BS_SEC_PREWARM,       /* bs_renderer_prewarm */
    BS_SEC_PUMP,          /* bs_renderer_pump_uploads */
    BS_SEC_DRAW,          /* bs_mpv_player_render + bs_renderer_draw */
    BS_SEC_SWAP,          /* bs_pacer_before_swap, SDL_GL_SwapWindow, bs_pacer_after_swap */
    BS_SEC_AFTER_SWAP,    /* the first frame's extras: target_display, bs_renderer_first_frame_shown */
    BS_SEC_DISPLAY_SWITCH, /* the Display backend asked for a switch or put-back (ticket 228); runs inside any of the
                            * above, which are not charged for it (bs_loop_slow_nested) */
    BS_SEC_COUNT
} bs_loop_section;

#define BS_LOOP_SLOW_NESTED_MAX 8 /* display switches remembered for the sections around them */

typedef struct bs_loop_slow {
    struct {
        double last_log_ms; /* 0 = never */
        unsigned skipped;   /* slow runs since that line */
        double worst_ms;    /* the longest of them */
    } s[BS_SEC_COUNT];
    /* The last display switches (start, length), the oldest overwritten:
     * a section that ended after one began, and began before it, leaves
     * it out of its own time. */
    struct {
        double start_ms, took_ms;
    } nested[BS_LOOP_SLOW_NESTED_MAX];
    unsigned nested_next;
} bs_loop_slow;

typedef struct bs_loop_slow_line {
    unsigned skipped;  /* slow runs of this section not logged since its last line */
    double worst_ms;   /* the longest of those; 0 when skipped is 0 */
} bs_loop_slow_line;

/* A run of `sec` took took_ms and ended at now_ms. True when a line is due
 * (took_ms >= BS_LOOP_SLOW_MS and the section's last line is at least
 * BS_LOOP_SLOW_LOG_EVERY_MS old, or it has none); *line then says what was
 * skipped meanwhile. A slow run that isn't logged is counted. */
bool bs_loop_slow_feed(bs_loop_slow *t, bs_loop_section sec, double took_ms, double now_ms, bs_loop_slow_line *line);
/* A display switch ran from start_ms for took_ms, inside whatever section
 * was running then (ticket 228: Windows' ChangeDisplaySettingsExW is
 * synchronous, about 1 s through an AVR, and runs inside the file-probe
 * drain at Play and inside SDL events at Stop). The caller feeds it as
 * BS_SEC_DISPLAY_SWITCH; this keeps it out of the enclosing section's own
 * time (bs_loop_slow_own). */
void bs_loop_slow_nested(bs_loop_slow *t, double start_ms, double took_ms);
/* A section begun at t0 ended at now_ms: its own time, less any display
 * switch that began inside it. */
double bs_loop_slow_own(const bs_loop_slow *t, double t0, double now_ms);
/* The held-loop warning for a line bs_loop_slow_feed said is due:
 * "the loop was held for 995 ms in the display switch (Windows changes the
 * mode synchronously)", with the skipped runs after it when there were
 * any. Returns snprintf's count. */
int bs_loop_slow_format(char *out, size_t size, bs_loop_section sec, double took_ms, const bs_loop_slow_line *line);
/* What the section's line says in parentheses: "window messages wait
 * meanwhile", or for the display switch "Windows changes the mode
 * synchronously". */
const char *bs_loop_section_why(bs_loop_section sec);
/* "SDL events", "start-up news", "the core's tick", "Try again", "the HTTP drain",
 * "the file-probe drain", "the art drain", "the Player drain", "the Display drain",
 * "the raise", "the pads", "the renderer's update", "prewarm", "the upload pump",
 * "the draw", "the swap", "after the first swap", "the display switch". */
const char *bs_loop_section_name(bs_loop_section sec);

#endif
