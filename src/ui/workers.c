/* The loop's side of the worker threads; see workers.h. */
#include "ui/workers.h"

#include "core/tunables.h"
#include "platform/artwork.h"
#include "platform/display_port.h"
#include "platform/http_curl.h"
#include "platform/instance.h"
#include "platform/platform.h"
#include "ui/player_mpv.h"

void bs_workers_start(const bs_ui_options *opt)
{
    bs_curl_http_set_wake(bs_ui_wake);
    bs_fs_probe_set_wake(bs_ui_wake);
    if (opt->artwork)
        bs_artwork_set_wake(opt->artwork, bs_ui_wake);
    if (opt->player)
        bs_mpv_player_set_wake(opt->player, bs_ui_wake);
    if (opt->display)
        bs_display_adapter_set_wake(opt->display, bs_ui_wake);
    bs_instance_set_wake(bs_ui_wake);
}

void bs_workers_stop(const bs_ui_options *opt)
{
    bs_curl_http_set_wake(NULL);
    bs_fs_probe_set_wake(NULL);
    if (opt->artwork)
        bs_artwork_set_wake(opt->artwork, NULL);
    if (opt->player)
        bs_mpv_player_set_wake(opt->player, NULL);
    if (opt->display)
        bs_display_adapter_set_wake(opt->display, NULL);
    bs_instance_set_wake(NULL);
}

static void deliver_http(void *ctx, uint64_t id, bs_http_response *response)
{
    bs_core_on_http_response(ctx, id, response);
}

static void deliver_fs(void *ctx, uint64_t id, int err) { bs_core_on_fs_result(ctx, id, err); }

static void art_ready(void *ctx, const char *handle) { bs_renderer_art_ready(ctx, handle); }

static void deliver_player(void *ctx, const bs_player_event *event) { bs_core_on_player_event(ctx, event); }

static void deliver_display(void *ctx, bool applied) { bs_core_on_display_result(ctx, applied); }

static void deliver_display_change(void *ctx, bool back, const char *display)
{
    if (back)
        bs_core_on_display_back(ctx, display);
    else
        bs_core_on_display_gone(ctx, display);
}

void bs_workers_turn(void)
{
    if (bs_curl_http_begin_turn(BS_HTTP_ANSWERS_PER_TURN))
        bs_ui_wake();
}

bool bs_workers_drain(bs_core *core, bs_renderer *renderer, const bs_ui_options *opt, unsigned source)
{
    switch (source) {
    case BS_WAKE_HTTP:
        bs_curl_http_drain(deliver_http, core);
        return true;
    case BS_WAKE_FS:
        bs_fs_probe_drain(deliver_fs, core);
        return true;
    case BS_WAKE_ART:
        if (opt->artwork)
            bs_artwork_drain_ready(opt->artwork, art_ready, renderer);
        return true;
    case BS_WAKE_PLAYER:
        if (opt->player)
            bs_mpv_player_drain(opt->player, deliver_player, core);
        return true;
    case BS_WAKE_DISPLAY:
        if (opt->display)
            bs_display_adapter_drain(opt->display, deliver_display, deliver_display_change, core);
        return true;
    default:
        return false;
    }
}
