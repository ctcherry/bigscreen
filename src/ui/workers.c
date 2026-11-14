/* The loop's side of the worker threads; see workers.h. */
#include "ui/workers.h"

#include "core/tunables.h"
#include "platform/artwork.h"
#include "platform/display_port.h"
#include "platform/http_curl.h"
#include "platform/instance.h"
#include "platform/platform.h"
#include "ui/player_mpv.h"

/* Each worker's wake says which it is (ui.h); the platform's setters keep
 * void (*)(void), so no platform header learns the loop's bits. */
static void wake_http(void) { bs_ui_wake(BS_WAKE_HTTP); }
static void wake_fs(void) { bs_ui_wake(BS_WAKE_FS); }
static void wake_art(void) { bs_ui_wake(BS_WAKE_ART); }
static void wake_player(void) { bs_ui_wake(BS_WAKE_PLAYER); }
static void wake_display(void) { bs_ui_wake(BS_WAKE_DISPLAY); }
static void wake_raise(void) { bs_ui_wake(BS_WAKE_RAISE); }

void bs_workers_start(const bs_ui_options *opt)
{
    bs_curl_http_set_wake(wake_http);
    bs_fs_probe_set_wake(wake_fs);
    if (opt->artwork)
        bs_artwork_set_wake(opt->artwork, wake_art);
    if (opt->player)
        bs_mpv_player_set_wake(opt->player, wake_player);
    if (opt->display)
        bs_display_adapter_set_wake(opt->display, wake_display);
    bs_instance_set_wake(wake_raise);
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

static void deliver_fs(void *ctx, uint64_t id, const bs_fs_probe_result *result)
{
    bs_core_on_fs_result(ctx, id, result);
}

typedef struct art_drain {
    bs_renderer *renderer;
    bool due; /* a handle the last frame asked for */
} art_drain;

static void art_ready(void *ctx, const char *handle)
{
    art_drain *d = ctx;
    if (bs_renderer_art_ready(d->renderer, handle))
        d->due = true;
}

static void deliver_player(void *ctx, const bs_player_event *event) { bs_core_on_player_event(ctx, event); }

static void deliver_display(void *ctx, bool applied) { bs_core_on_display_result(ctx, applied); }

static void deliver_display_change(void *ctx, bool back, const char *display)
{
    if (back)
        bs_core_on_display_back(ctx, display);
    else
        bs_core_on_display_gone(ctx, display);
}

static void deliver_display_moved(void *ctx, const char *display, const bs_display_mode *mode)
{
    bs_core_on_display_mode_changed(ctx, display, mode);
}

void bs_workers_turn(void)
{
    if (bs_curl_http_begin_turn(BS_HTTP_ANSWERS_PER_TURN))
        bs_ui_wake(BS_WAKE_HTTP);
}

bool bs_workers_drain(bs_core *core, bs_renderer *renderer, const bs_ui_options *opt, unsigned source)
{
    /* What the core takes shows as the Screen Model's revision, and a new
     * video frame as bs_mpv_player_frame_ready: the loop reads both every
     * pass, so only art asks for a frame here. */
    switch (source) {
    case BS_WAKE_HTTP:
        bs_curl_http_drain(deliver_http, core);
        return false;
    case BS_WAKE_FS:
        bs_fs_probe_drain(deliver_fs, core);
        return false;
    case BS_WAKE_ART: {
        art_drain d = {renderer, false};
        if (opt->artwork)
            bs_artwork_drain_ready(opt->artwork, art_ready, &d);
        return d.due;
    }
    case BS_WAKE_PLAYER:
        if (opt->player)
            bs_mpv_player_drain(opt->player, deliver_player, core);
        return false;
    case BS_WAKE_DISPLAY:
        if (opt->display)
            bs_display_adapter_drain(opt->display, deliver_display, deliver_display_change, deliver_display_moved,
                                     core);
        return false;
    default:
        return false;
    }
}
