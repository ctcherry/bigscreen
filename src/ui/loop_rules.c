/* The loop's decision, once a pass; see loop_rules.h. */
#include "ui/loop_rules.h"

double bs_loop_earliest(double a, double b) { return a < 0 ? b : b < 0 ? a : a < b ? a : b; }

/* Nothing keeps a frame from being shown. */
static bool can_draw(const bs_loop_inputs *in) { return !in->hidden && !in->display_hidden && !in->stalled; }

bool bs_loop_draws(const bs_loop_inputs *in)
{
    return (in->dirty || in->animations_end_ms > in->now_ms || in->every_vsync) && can_draw(in);
}

bs_loop_decision bs_loop_decide(const bs_loop_inputs *in)
{
    if (bs_loop_draws(in))
        return (bs_loop_decision){BS_LOOP_DRAW, -1};
    if (in->prewarm)
        return (bs_loop_decision){BS_LOOP_PREWARM, -1};
    double wake = bs_loop_earliest(in->core_ms, in->dev_ms);
    wake = bs_loop_earliest(wake, in->bench_ms);
    wake = bs_loop_earliest(wake, in->devices_ms);
    wake = bs_loop_earliest(wake, in->window_check_ms);
    if (in->stalled)
        wake = bs_loop_earliest(wake, in->now_ms + BS_PACE_STALLED_POLL_MS);
    return (bs_loop_decision){can_draw(in) && in->uploads_pending ? BS_LOOP_PUMP : BS_LOOP_SLEEP, wake};
}

bs_loop_decision bs_loop_after_pump(bs_loop_decision before, double now_ms, bool shown, bool still_pending)
{
    if (shown)
        return (bs_loop_decision){BS_LOOP_DRAW, -1};
    double wake = still_pending ? bs_loop_earliest(before.wake_ms, now_ms + BS_UPLOAD_PUMP_MS) : before.wake_ms;
    return (bs_loop_decision){BS_LOOP_SLEEP, wake};
}

bool bs_loop_resample_after_wait(double waited_ms) { return waited_ms >= BS_LOOP_RESAMPLE_AFTER_WAIT_MS; }

bs_loop_post_wait bs_loop_after_wait(double waited_ms, bool core_due)
{
    (void)core_due; /* due or not, it waits for the next pass */
    return (bs_loop_post_wait){.poll = bs_loop_resample_after_wait(waited_ms), .tick = false};
}

bool bs_loop_update_after_wait(bool polled, bool same_core, uint64_t revision_before, uint64_t revision_after)
{
    return polled && (!same_core || revision_before != revision_after);
}

bool bs_loop_presenting(const bs_loop_inputs *in) { return !in->stalled && !in->hidden; }

bs_loop_tell bs_loop_presenting_tell(bs_loop_told *t, uint64_t core_id, bool presenting)
{
    if (core_id != t->core_id) {
        t->core_id = core_id;
        t->presenting = true;
    }
    if (presenting == t->presenting)
        return BS_LOOP_TELL_NOTHING;
    t->presenting = presenting;
    return presenting ? BS_LOOP_TELL_PRESENTING : BS_LOOP_TELL_NOT_PRESENTING;
}

bool bs_loop_mpv_preload_due(double first_frame_ms, bool settled, bool drawing, bool uploads_pending, double now_ms)
{
    if (first_frame_ms <= 0)
        return false;
    return (settled && !drawing && !uploads_pending) || now_ms >= first_frame_ms + BS_LOOP_MPV_PRELOAD_LATEST_MS;
}
