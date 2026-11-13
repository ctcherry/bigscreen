/*
 * Cold start, stage by stage (O14): when each step of a launch finished,
 * in ms since the process started. The loop logs them once at the first
 * Home frame with cards, and `--bench` puts them in its JSON.
 *
 * Marks are taken on the loop's clock (mono.h); bs_cold_set_origin says
 * where on that clock the process started (the loop asks the OS, through
 * bench_os.h). The first mark of a stage wins. Main thread only: a stage
 * done on another thread (the core, opened while the window starts) is
 * marked with its time once that thread is joined.
 */
#ifndef BS_UI_COLD_START_H
#define BS_UI_COLD_START_H

#include <stdbool.h>
#include <stddef.h>

typedef enum bs_cold_stage {
    BS_COLD_MAIN,        /* bs_cli_main entered: the exe and its DLLs are loaded */
    BS_COLD_CHECKS,      /* the startup checks (config, folders) */
    BS_COLD_CORE,        /* the core is open: the catalog read, Home built */
    BS_COLD_SDL,         /* SDL_Init (video, events) */
    BS_COLD_WINDOW,      /* the window made */
    BS_COLD_CONTEXT,     /* the GL context made */
    BS_COLD_SHADERS,     /* the batch drawer's programs linked */
    BS_COLD_FONTS,       /* the text engine ready */
    BS_COLD_RENDERER,    /* the renderer ready (textures, painters) */
    BS_COLD_WORKERS,     /* the workers, devices and raise listener started */
    BS_COLD_FIRST_FRAME, /* the first frame swapped */
    BS_COLD_HOME,        /* the first Home frame with cards swapped: the cold start */
    BS_COLD_GAMEPAD,     /* SDL's gamepad subsystem up (after the first frame by default) */
    BS_COLD_COUNT
} bs_cold_stage;

/* A short name for the log and the JSON ("first_frame"). */
const char *bs_cold_name(bs_cold_stage stage);

/* Where the process started, on the loop's clock (ms). */
void bs_cold_set_origin(double process_start_ms);
/* Leave the time from `from_ms` to `to_ms` (loop clock) out of every stage
 * that ended after it, and the part before a stage's end out of one that
 * ended during it (the bench's driver baseline sample). */
void bs_cold_pause(double from_ms, double to_ms);
/* The stage is done now / at `at_ms` on the loop's clock. */
void bs_cold_mark(bs_cold_stage stage);
void bs_cold_mark_at(bs_cold_stage stage, double at_ms);
/* The stage's time since the process started, less the pauses before it;
 * -1 if it wasn't marked or the origin isn't known. */
double bs_cold_ms(bs_cold_stage stage);
/* "main 5, checks 9 (+4), ..." in the order they happened, with the step
 * from the one before; "" when nothing is known. */
void bs_cold_format(char *buf, size_t size);
/* The time from `from_ms` to `to_ms` (loop clock) less the pauses that fell
 * inside it: a step of a stage, so the steps add up to at most the stage's
 * own time. */
double bs_cold_span_ms(double from_ms, double to_ms);
/* When the stage was marked, on the loop's clock as marked (no pause left
 * out, no origin taken off); -1 if it wasn't. The bench's cold start
 * (ticket 86) needs the core's own finish against the pause. */
double bs_cold_at_ms(bs_cold_stage stage);
/* Forget everything (tests). */
void bs_cold_reset(void);

#endif
