#include "core/watch_rules.h"

#include "core/tunables.h"

int64_t bs_watch_resume_minimum_ms(int64_t duration_ms)
{
    if (duration_ms <= 0)
        return BS_RESUME_MIN_MS;
    int64_t fraction = (int64_t)((double)duration_ms * BS_RESUME_MIN_FRACTION);
    return fraction < BS_RESUME_MIN_MS ? fraction : BS_RESUME_MIN_MS;
}

bool bs_watch_keeps_resume_point(int64_t position_ms, int64_t duration_ms)
{
    return position_ms > 0 && position_ms >= bs_watch_resume_minimum_ms(duration_ms);
}

bool bs_watch_passed_threshold(int64_t position_ms, int64_t duration_ms, double percent_pos, double threshold_pct)
{
    if (percent_pos >= 0 && percent_pos >= threshold_pct)
        return true;
    return position_ms >= 0 && duration_ms > 0 && (double)position_ms * 100.0 >= threshold_pct * (double)duration_ms;
}

int64_t bs_watch_start_ms(int64_t resume_ms, bool from_start)
{
    if (from_start || resume_ms <= 0)
        return 0;
    return resume_ms > BS_RESUME_REWIND_MS ? resume_ms - BS_RESUME_REWIND_MS : 0;
}
