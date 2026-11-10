/* Cold start stages; see cold_start.h. */
#include "ui/cold_start.h"

#include <stdio.h>
#include <string.h>

#include "ui/mono.h"

static const char *const names[BS_COLD_COUNT] = {
    "main", "checks", "core", "sdl", "window", "context", "shaders", "fonts", "renderer", "workers",
    "first_frame", "home", "gamepad",
};

static struct {
    bool have_origin;
    double origin, paused;
    bool marked[BS_COLD_COUNT];
    double at[BS_COLD_COUNT]; /* loop clock, less the pauses so far */
} C;

const char *bs_cold_name(bs_cold_stage stage)
{
    return (int)stage >= 0 && (int)stage < BS_COLD_COUNT ? names[stage] : "?";
}

void bs_cold_set_origin(double process_start_ms)
{
    C.origin = process_start_ms;
    C.have_origin = true;
}

void bs_cold_pause(double ms)
{
    if (ms > 0)
        C.paused += ms;
}

void bs_cold_mark_at(bs_cold_stage stage, double at_ms)
{
    if ((int)stage < 0 || (int)stage >= BS_COLD_COUNT || C.marked[stage])
        return;
    C.marked[stage] = true;
    C.at[stage] = at_ms - C.paused;
}

void bs_cold_mark(bs_cold_stage stage) { bs_cold_mark_at(stage, bs_mono_ms()); }

double bs_cold_ms(bs_cold_stage stage)
{
    if ((int)stage < 0 || (int)stage >= BS_COLD_COUNT || !C.marked[stage] || !C.have_origin)
        return -1;
    double ms = C.at[stage] - C.origin;
    return ms < 0 ? 0 : ms;
}

void bs_cold_format(char *buf, size_t size)
{
    if (!size)
        return;
    buf[0] = 0;
    bool done[BS_COLD_COUNT] = {0};
    double prev = 0;
    size_t len = 0;
    for (;;) {
        /* The earliest stage not yet written (stable by stage order). */
        int next = -1;
        for (int s = 0; s < BS_COLD_COUNT; s++)
            if (!done[s] && bs_cold_ms((bs_cold_stage)s) >= 0 &&
                (next < 0 || bs_cold_ms((bs_cold_stage)s) < bs_cold_ms((bs_cold_stage)next)))
                next = s;
        if (next < 0)
            break;
        done[next] = true;
        double ms = bs_cold_ms((bs_cold_stage)next);
        int n = snprintf(buf + len, size - len, "%s%s %.0f (+%.0f)", len ? ", " : "", names[next], ms, ms - prev);
        if (n < 0 || (size_t)n >= size - len) {
            buf[len] = 0; /* whole stages only */
            break;
        }
        len += (size_t)n;
        prev = ms;
    }
}

void bs_cold_reset(void) { memset(&C, 0, sizeof C); }
