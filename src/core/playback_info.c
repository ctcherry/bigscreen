/*
 * The Info Panel, part of the Playback Controller: the playing file's
 * stats (core/info_rules.h) in a panel over the picture, opened and closed
 * by the Playback Overlay's Info button. It doesn't take the keys: it
 * stays while the overlay hides and playback carries on, so dropped
 * frames or the cache can be watched from the sofa. Back with the overlay
 * hidden closes it, before Back asks "Stop watching?"; the burn-in dim
 * closes it too, so it never sits over a paused picture for long.
 *
 * While it is open the core asks the Player (request_stats) at once and
 * then every BS_INFO_REFRESH_MS, a deadline on the Clock port (ADR 0010);
 * closed, it asks nothing. The rows are made when an answer comes, from it
 * and from what the session knows (the frame rate, the audio track
 * playing); they stay until the next answer.
 */
#include "core/core_internal.h"
#include "core/log.h"
#include "core/playback_internal.h"
#include "core/tunables.h"

static bool running(const bs_playback *p)
{
    return p->active && (p->phase == BS_PLAYBACK_PLAYING || p->phase == BS_PLAYBACK_PAUSED);
}

static void ask(bs_core *core, bs_playback *p, int64_t now)
{
    const bs_player_port *player = bs_core_ports(core)->player;
    if (player && player->request_stats)
        player->request_stats(player->self);
    p->info_due_ms = now + BS_INFO_REFRESH_MS;
}

void bs_pb_info_begin(bs_core *core, bs_playback *p)
{
    const bs_player_port *player = bs_core_ports(core)->player;
    p->info_offered = player && player->request_stats;
    bs_pb_info_close(p);
}

void bs_pb_info_close(bs_playback *p)
{
    if (p->info_open)
        BS_LOG_D("playback", "Info Panel closed");
    p->info_open = false;
    p->info_due_ms = -1;
    p->info_row_count = 0;
}

void bs_pb_info_toggle(bs_core *core, bs_playback *p)
{
    if (p->info_open) {
        bs_pb_info_close(p);
        return;
    }
    if (!p->info_offered || !running(p))
        return;
    p->info_open = true;
    p->info_row_count = 0;
    BS_LOG_D("playback", "Info Panel opened");
    ask(core, p, bs_pb_monotonic_now(core));
}

bool bs_pb_info_on_stats(bs_playback *p, const bs_player_event *e)
{
    if (!p->info_open || !e->stats)
        return false; /* an answer after it closed */
    const bs_player_track *audio = NULL;
    for (size_t i = 0; i < p->track_count && p->cur_audio; i++)
        if (p->tracks[i].audio && p->tracks[i].id == p->cur_audio)
            audio = &p->tracks[i];
    bs_info_extra extra = {.content_fps = p->content_fps, .audio = audio};
    p->info_row_count = bs_info_rows(e->stats, &extra, p->info_rows);
    return true;
}

int64_t bs_pb_info_deadline(const bs_playback *p) { return p->info_open && running(p) ? p->info_due_ms : -1; }

bool bs_pb_info_tick(bs_core *core, bs_playback *p, int64_t now)
{
    if (!p->info_open || !running(p) || p->info_due_ms < 0 || now < p->info_due_ms)
        return false;
    ask(core, p, now);
    return false; /* the answer changes the model, not the ask */
}

void bs_pb_info_build_model(const bs_playback *p, bs_model_playback *out)
{
    if (!p->info_open || !running(p) || p->dimmed)
        return;
    out->info_panel = true;
    if (!p->info_row_count)
        return;
    out->info_rows = bs_xcalloc(p->info_row_count, sizeof *out->info_rows);
    for (size_t i = 0; i < p->info_row_count; i++) {
        out->info_rows[i].label = bs_xstrdup(p->info_rows[i].label);
        out->info_rows[i].value = bs_xstrdup(p->info_rows[i].value);
    }
    out->info_row_count = p->info_row_count;
}
