/* The loop's side of the worker threads; see workers.h. */
#include "ui/workers.h"

#include "platform/artwork.h"
#include "platform/http_curl.h"
#include "ui/player_mpv.h"

void bs_workers_start(const bs_ui_options *opt)
{
    bs_curl_http_set_wake(bs_ui_wake);
    if (opt->artwork)
        bs_artwork_set_wake(opt->artwork, bs_ui_wake);
    if (opt->player)
        bs_mpv_player_set_wake(opt->player, bs_ui_wake);
}

void bs_workers_stop(const bs_ui_options *opt)
{
    bs_curl_http_set_wake(NULL);
    if (opt->artwork)
        bs_artwork_set_wake(opt->artwork, NULL);
    if (opt->player)
        bs_mpv_player_set_wake(opt->player, NULL);
}

static void deliver_http(void *ctx, uint64_t id, bs_http_response *response)
{
    bs_core_on_http_response(ctx, id, response);
}

static void art_ready(void *ctx, const char *handle) { bs_renderer_art_ready(ctx, handle); }

static void deliver_player(void *ctx, const bs_player_event *event) { bs_core_on_player_event(ctx, event); }

bool bs_workers_on_wake(bs_core *core, bs_renderer *renderer, const bs_ui_options *opt)
{
    bs_curl_http_drain(deliver_http, core);
    if (opt->artwork)
        bs_artwork_drain_ready(opt->artwork, art_ready, renderer);
    if (opt->player)
        bs_mpv_player_drain(opt->player, deliver_player, core);
    return true;
}
