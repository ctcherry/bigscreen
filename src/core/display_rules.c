/* Refresh-rate rules; see display_rules.h. */
#include "core/display_rules.h"

#include "core/tunables.h"

#include <math.h>

#define STRICT BS_DISPLAY_RATE_STRICT
#define LOOSE BS_DISPLAY_RATE_LOOSE
#define MAX_MULTIPLE BS_DISPLAY_RATE_MAX_MULTIPLE

static const double rates[] = {24000.0 / 1001.0, 24.0, 25.0, 30000.0 / 1001.0, 50.0, 60000.0 / 1001.0, 60.0};

/* How far `hz` is from the nearest whole multiple (1x..5x) of `fps`, as a
 * fraction of `hz`; *multiple gets that multiple. */
static double multiple_error(double hz, double fps, int *multiple)
{
    int n = (int)lround(hz / fps);
    if (n < 1)
        n = 1;
    if (n > MAX_MULTIPLE)
        n = MAX_MULTIPLE;
    *multiple = n;
    return fabs(hz - n * fps) / hz;
}

bool bs_display_rate_matches(double display_hz, double content_fps)
{
    if (display_hz <= 0 || content_fps <= 0)
        return false;
    int n;
    return multiple_error(display_hz, content_fps, &n) <= STRICT;
}

static bool refused_rate(double hz, const double *refused, size_t refused_count)
{
    for (size_t i = 0; i < refused_count; i++)
        if (fabs(hz - refused[i]) / hz <= STRICT)
            return true;
    return false;
}

double bs_display_switch_target_except(double display_hz, double content_fps, const double *refused,
                                       size_t refused_count)
{
    if (content_fps <= 0 || bs_display_rate_matches(display_hz, content_fps))
        return 0;
    double best = 0;
    int best_n = 0;
    double best_err = 0;
    bool any_exact = false;
    for (size_t i = 0; i < sizeof rates / sizeof rates[0]; i++) {
        int n;
        double err = multiple_error(rates[i], content_fps, &n);
        if (err > STRICT)
            continue;
        any_exact = true;
        if (refused_rate(rates[i], refused, refused_count))
            continue;
        if (!best || n < best_n || (n == best_n && err < best_err)) {
            best = rates[i];
            best_n = n;
            best_err = err;
        }
    }
    if (!any_exact) {
        /* No exact fit: the nearest rate within 0.5% (one frame rate, not a
         * multiple, so a noisy 23.95 lands on 23.976). Refused, there is no
         * next one: another rate near a noisy estimate isn't known to play
         * it evenly. */
        for (size_t i = 0; i < sizeof rates / sizeof rates[0]; i++) {
            double err = fabs(rates[i] - content_fps) / rates[i];
            if (err <= LOOSE && (!best || err < best_err)) {
                best = rates[i];
                best_err = err;
            }
        }
        if (best && refused_rate(best, refused, refused_count))
            return 0;
    }
    if (!best || (display_hz > 0 && fabs(best - display_hz) / best <= STRICT))
        return 0; /* nothing fits, or that's where the display already is */
    return best;
}

double bs_display_switch_target(double display_hz, double content_fps)
{
    return bs_display_switch_target_except(display_hz, content_fps, NULL, 0);
}

static bool sixty_class(double hz) { return fabs(hz - 60.0) / 60.0 <= LOOSE * 2; }

int64_t bs_display_relock_delay_ms(double from_hz, double to_hz, const bs_playback_config *config)
{
    if (sixty_class(to_hz))
        return sixty_class(from_hz) ? config->relock_delay_59_60_ms : config->relock_delay_60_ms;
    return config->relock_delay_film_ms;
}

int64_t bs_display_longest_relock_ms(const bs_playback_config *config)
{
    int64_t ms = config->relock_delay_film_ms;
    if (config->relock_delay_60_ms > ms)
        ms = config->relock_delay_60_ms;
    if (config->relock_delay_59_60_ms > ms)
        ms = config->relock_delay_59_60_ms;
    if (config->hdr_switching && config->relock_delay_hdr_ms > ms)
        ms = config->relock_delay_hdr_ms;
    return ms;
}
