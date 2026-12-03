/* The window's colour tag over wp_color_management_v1; see hdr_surface.h. */
#include "ui/hdr_surface.h"

#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>

#include "color-management-v1-client-protocol.h"
#include "core/log.h"

struct bs_hdr_surface {
    struct wl_display *display;
    struct wl_surface *surface;
    struct wl_event_queue *queue;
    struct wl_display *display_wrap; /* the display, on our queue */
    struct wl_registry *registry;
    struct wp_color_manager_v1 *manager;
    struct wp_color_management_surface_v1 *cm_surface; /* made on the first tag */
    uint32_t features, tfs, primaries, intents; /* bit per enum value */
    bool done;
    /* The description asked for and not yet answered, and the one set. */
    struct wp_image_description_v1 *pending;
    struct wp_image_description_v1 *current;
    bool pending_failed;
};

static void mgr_intent(void *d, struct wp_color_manager_v1 *m, uint32_t v)
{
    (void)m;
    if (v < 32)
        ((bs_hdr_surface *)d)->intents |= 1u << v;
}
static void mgr_feature(void *d, struct wp_color_manager_v1 *m, uint32_t v)
{
    (void)m;
    if (v < 32)
        ((bs_hdr_surface *)d)->features |= 1u << v;
}
static void mgr_tf(void *d, struct wp_color_manager_v1 *m, uint32_t v)
{
    (void)m;
    if (v < 32)
        ((bs_hdr_surface *)d)->tfs |= 1u << v;
}
static void mgr_primaries(void *d, struct wp_color_manager_v1 *m, uint32_t v)
{
    (void)m;
    if (v < 32)
        ((bs_hdr_surface *)d)->primaries |= 1u << v;
}
static void mgr_done(void *d, struct wp_color_manager_v1 *m)
{
    (void)m;
    ((bs_hdr_surface *)d)->done = true;
}
static const struct wp_color_manager_v1_listener mgr_listener = {mgr_intent, mgr_feature, mgr_tf, mgr_primaries,
                                                                  mgr_done};

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t version)
{
    bs_hdr_surface *s = d;
    (void)version;
    if (!s->manager && strcmp(iface, wp_color_manager_v1_interface.name) == 0) {
        s->manager = wl_registry_bind(r, name, &wp_color_manager_v1_interface, 1);
        wp_color_manager_v1_add_listener(s->manager, &mgr_listener, s);
    }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) { (void)d, (void)r, (void)name; }
static const struct wl_registry_listener reg_listener = {reg_global, reg_remove};

static bool has(uint32_t set, uint32_t bit) { return bit < 32 && (set & (1u << bit)) != 0; }

void bs_hdr_surface_destroy(bs_hdr_surface *s)
{
    if (!s)
        return;
    if (s->pending)
        wp_image_description_v1_destroy(s->pending);
    if (s->current)
        wp_image_description_v1_destroy(s->current);
    if (s->cm_surface)
        wp_color_management_surface_v1_destroy(s->cm_surface);
    if (s->manager)
        wp_color_manager_v1_destroy(s->manager);
    if (s->registry)
        wl_registry_destroy(s->registry);
    if (s->display_wrap)
        wl_proxy_wrapper_destroy(s->display_wrap);
    if (s->queue) {
        wl_display_flush(s->display);
        wl_event_queue_destroy(s->queue);
    }
    free(s);
}

bs_hdr_surface *bs_hdr_surface_create(SDL_Window *window)
{
    SDL_PropertiesID props = SDL_GetWindowProperties(window);
    struct wl_display *display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, NULL);
    struct wl_surface *surface = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, NULL);
    if (!display || !surface) {
        BS_LOG_I("hdr", "HDR output: not on Wayland; HDR films are tone-mapped to SDR");
        return NULL;
    }
    bs_hdr_surface *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    s->display = display;
    s->surface = surface;
    s->queue = wl_display_create_queue(display);
    s->display_wrap = s->queue ? wl_proxy_create_wrapper(display) : NULL;
    if (!s->display_wrap) {
        bs_hdr_surface_destroy(s);
        return NULL;
    }
    wl_proxy_set_queue((struct wl_proxy *)s->display_wrap, s->queue);
    s->registry = wl_display_get_registry(s->display_wrap);
    wl_registry_add_listener(s->registry, &reg_listener, s);
    /* The globals, then the manager's capabilities (sent on bind). */
    for (int i = 0; i < 3 && !(s->manager && s->done); i++)
        if (wl_display_roundtrip_queue(display, s->queue) < 0)
            break;
    const char *missing = !s->manager                                                                   ? "no wp_color_manager_v1"
                          : !has(s->features, WP_COLOR_MANAGER_V1_FEATURE_PARAMETRIC)                   ? "no parametric descriptions"
                          : !has(s->tfs, WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_ST2084_PQ)              ? "no PQ"
                          : !has(s->primaries, WP_COLOR_MANAGER_V1_PRIMARIES_BT2020)                   ? "no BT.2020"
                          : !has(s->intents, WP_COLOR_MANAGER_V1_RENDER_INTENT_PERCEPTUAL)              ? "no perceptual intent"
                                                                                                         : NULL;
    if (missing) {
        BS_LOG_I("hdr", "HDR output: the compositor can't take it (%s); HDR films are tone-mapped to SDR", missing);
        bs_hdr_surface_destroy(s);
        return NULL;
    }
    BS_LOG_I("hdr", "HDR output: the compositor takes PQ/BT.2020 (mastering metadata %s, HLG %s)",
             has(s->features, WP_COLOR_MANAGER_V1_FEATURE_SET_MASTERING_DISPLAY_PRIMARIES) ? "yes" : "no",
             has(s->tfs, WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_HLG) ? "yes" : "no");
    return s;
}

static void desc_failed(void *d, struct wp_image_description_v1 *desc, uint32_t cause, const char *msg)
{
    bs_hdr_surface *s = d;
    if (desc != s->pending)
        return;
    BS_LOG_W("hdr", "the compositor refused the PQ description (%u: %s); this film goes out as it is drawn", cause,
             msg ? msg : "");
    s->pending_failed = true;
}

static void set_ready(bs_hdr_surface *s, struct wp_image_description_v1 *desc)
{
    if (desc != s->pending)
        return;
    if (!s->cm_surface)
        s->cm_surface = wp_color_manager_v1_get_surface(s->manager, s->surface);
    wp_color_management_surface_v1_set_image_description(s->cm_surface, desc,
                                                         WP_COLOR_MANAGER_V1_RENDER_INTENT_PERCEPTUAL);
    if (s->current)
        wp_image_description_v1_destroy(s->current);
    s->current = desc;
    s->pending = NULL;
}

static void desc_ready(void *d, struct wp_image_description_v1 *desc, uint32_t identity)
{
    (void)identity;
    set_ready(d, desc);
}

static void desc_ready2(void *d, struct wp_image_description_v1 *desc, uint32_t hi, uint32_t lo)
{
    (void)hi, (void)lo;
    set_ready(d, desc);
}

static const struct wp_image_description_v1_listener desc_listener = {desc_failed, desc_ready, desc_ready2};

void bs_hdr_surface_set_pq(bs_hdr_surface *s, const bs_hdr_meta *m)
{
    if (!s)
        return;
    if (s->pending)
        wp_image_description_v1_destroy(s->pending);
    s->pending = NULL;
    s->pending_failed = false;
    /* The manager is on our queue, so the creator and the description are too. */
    struct wp_image_description_creator_params_v1 *c = wp_color_manager_v1_create_parametric_creator(s->manager);
    wp_image_description_creator_params_v1_set_tf_named(c, WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_ST2084_PQ);
    wp_image_description_creator_params_v1_set_primaries_named(c, WP_COLOR_MANAGER_V1_PRIMARIES_BT2020);
    if (has(s->features, WP_COLOR_MANAGER_V1_FEATURE_SET_MASTERING_DISPLAY_PRIMARIES)) {
        wp_image_description_creator_params_v1_set_mastering_display_primaries(
            c, m->red_x, m->red_y, m->green_x, m->green_y, m->blue_x, m->blue_y, m->white_x, m->white_y);
        wp_image_description_creator_params_v1_set_mastering_luminance(c, m->min_lum, m->max_lum);
        if (m->max_cll)
            wp_image_description_creator_params_v1_set_max_cll(c, m->max_cll);
        if (m->max_fall)
            wp_image_description_creator_params_v1_set_max_fall(c, m->max_fall);
    }
    s->pending = wp_image_description_creator_params_v1_create(c); /* destroys the creator */
    wp_image_description_v1_add_listener(s->pending, &desc_listener, s);
    /* KWin answers at once; one round trip (at a file's first frame, still
     * paused) so the tag is in by the first frame shown. A later answer is
     * read by the pump. */
    wl_display_roundtrip_queue(s->display, s->queue);
}

void bs_hdr_surface_set_sdr(bs_hdr_surface *s)
{
    if (!s)
        return;
    if (s->pending)
        wp_image_description_v1_destroy(s->pending);
    s->pending = NULL;
    s->pending_failed = false;
    if (s->current) {
        wp_color_management_surface_v1_unset_image_description(s->cm_surface);
        wp_image_description_v1_destroy(s->current);
        s->current = NULL;
        wl_display_flush(s->display);
    }
}

int bs_hdr_surface_pump(bs_hdr_surface *s)
{
    if (!s)
        return -1;
    /* SDL reads the display; our events wait on our queue. */
    if (s->pending)
        wl_display_dispatch_queue_pending(s->display, s->queue);
    if (s->pending && s->pending_failed) {
        wp_image_description_v1_destroy(s->pending);
        s->pending = NULL;
    }
    return s->current ? 1 : s->pending ? 0 : -1;
}
