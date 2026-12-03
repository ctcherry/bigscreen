/* The fake compositor (design D-display-tests); see fake_compositor.h.
 * What it sends follows KWin's outputdevice_v2.cpp and the vendored XML in
 * protocols/; its server headers are generated from that XML. */
#include "fake_compositor.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server.h>

#include "kde-output-device-v2-server-protocol.h"
#include "kde-output-management-v2-server-protocol.h"
#include "wlr-output-management-unstable-v1-server-protocol.h"

#define FC_MAX_OUTPUTS 64 /* output slots are never reused (indices stay stable), so a power-cycling test needs room */
#define FC_MAX_MODES 16
#define FC_MAX_APPLIES 64
#define FC_DRM_MODE_FLAG_INTERLACE (1u << 4)

typedef struct fc_out {
    bool used, gone;
    char name[64], make[64], model[64];
    uint32_t priority;
    fc_mode modes[FC_MAX_MODES];
    bool mode_gone[FC_MAX_MODES];
    size_t mode_count;
    int current;
    struct wl_global *global; /* FC_KDE_GLOBALS */
    bool hdr_capable, hdr, wcg; /* KDE device v3+: capabilities, high_dynamic_range, wide_color_gamut */
} fc_out;

/* One client's view of one output: its device (KDE) or head (wlr), and
 * the mode objects made for it. */
typedef struct fc_dev {
    struct wl_list link;
    fc *c;
    bool wlr;
    int output;
    struct wl_resource *res;
    struct wl_resource *modes[FC_MAX_MODES];
} fc_dev;

typedef struct fc_mres {
    fc *c;
    fc_dev *dev; /* NULL once its device is gone */
    int mode;
} fc_mres;

typedef struct fc_cfg {
    struct wl_list link; /* c->held, when held */
    fc *c;
    bool wlr, held;
    struct wl_resource *res;
    int output, mode;
    uint32_t serial;              /* wlr: the serial the client created it with */
    int hdr, wcg;                 /* KDE: set_high_dynamic_range / set_wide_color_gamut; -1 = not sent */
    bool named[FC_MAX_OUTPUTS];   /* wlr: heads enabled or disabled in it */
} fc_cfg;

typedef struct fc_call {
    struct fc_call *next;
    void (*fn)(fc *c, void *arg);
    void *arg;
    bool done;
} fc_call;

struct fc {
    fc_options opt;
    char path[108];
    struct wl_display *display;
    struct wl_event_loop *loop;
    int listen_fd, call_fd;
    struct wl_event_source *call_source;
    pthread_t thread;
    bool stop;

    fc_out outs[FC_MAX_OUTPUTS];
    struct fc_global_data *global_data[FC_MAX_OUTPUTS];
    struct wl_list devs;      /* fc_dev */
    struct wl_list held;      /* fc_cfg */
    struct wl_list registries; /* kde registry resources, by wl_resource link */
    struct wl_list managers;   /* wlr manager resources */
    uint32_t wlr_serial;
    bool wlr_change_on_create; /* fc_wlr_change_during_next_configuration */
    fc_answer answer;
    char reason[128];
    struct wl_listener client_created;

    pthread_mutex_t lock;
    pthread_cond_t changed;
    fc_call *calls, **calls_tail;
    fc_call pause_call; /* fc_pause's, not waited for */
    bool paused, holding;
    fc_counts counts;
    fc_apply applies[FC_MAX_APPLIES];
};

static _Noreturn void die(const char *what)
{
    fprintf(stderr, "fake compositor: %s: %s\n", what, strerror(errno));
    exit(99);
}

static uint32_t version_or(uint32_t asked, int xml) { return asked ? asked : (uint32_t)xml; }

/* ---- Counters the test reads --------------------------------------------- */

static void count(fc *c, size_t *field, long by)
{
    pthread_mutex_lock(&c->lock);
    *field = (size_t)((long)*field + by);
    pthread_cond_broadcast(&c->changed);
    pthread_mutex_unlock(&c->lock);
}

/* ---- Modes and devices ------------------------------------------------------- */

static void mode_resource_destroyed(struct wl_resource *res)
{
    fc_mres *m = wl_resource_get_user_data(res);
    if (m->dev)
        m->dev->modes[m->mode] = NULL;
    count(m->c, &m->c->counts.live_modes, -1);
    free(m);
}

static void mode_release(struct wl_client *client, struct wl_resource *res)
{
    fc_mres *m = wl_resource_get_user_data(res);
    count(m->c, &m->c->counts.mode_releases, 1);
    wl_resource_destroy(res);
}

static const struct kde_output_device_mode_v2_interface kde_mode_impl = {.release = mode_release};
static const struct zwlr_output_mode_v1_interface wlr_mode_impl = {.release = mode_release};

static void send_mode(fc_dev *d, int index)
{
    fc *c = d->c;
    const fc_mode *mode = &c->outs[d->output].modes[index];
    struct wl_client *client = wl_resource_get_client(d->res);
    uint32_t v = (uint32_t)wl_resource_get_version(d->res);
    fc_mres *m = calloc(1, sizeof *m);
    m->c = c;
    m->dev = d;
    m->mode = index;
    struct wl_resource *res;
    if (d->wlr) {
        res = wl_resource_create(client, &zwlr_output_mode_v1_interface, (int)(v > 3 ? 3 : v), 0);
        wl_resource_set_implementation(res, &wlr_mode_impl, m, mode_resource_destroyed);
        zwlr_output_head_v1_send_mode(d->res, res);
        zwlr_output_mode_v1_send_size(res, mode->width, mode->height);
        zwlr_output_mode_v1_send_refresh(res, mode->refresh_mhz);
        if (mode->preferred)
            zwlr_output_mode_v1_send_preferred(res);
    } else {
        res = wl_resource_create(client, &kde_output_device_mode_v2_interface, (int)v, 0);
        wl_resource_set_implementation(res, &kde_mode_impl, m, mode_resource_destroyed);
        kde_output_device_v2_send_mode(d->res, res);
        kde_output_device_mode_v2_send_size(res, mode->width, mode->height);
        kde_output_device_mode_v2_send_refresh(res, mode->refresh_mhz);
        if (mode->preferred)
            kde_output_device_mode_v2_send_preferred(res);
        if (v >= KDE_OUTPUT_DEVICE_MODE_V2_FLAGS_SINCE_VERSION)
            kde_output_device_mode_v2_send_flags(res, 0);
        if (v >= KDE_OUTPUT_DEVICE_MODE_V2_CVT_SINCE_VERSION)
            kde_output_device_mode_v2_send_cvt(res, 594000, (uint32_t)mode->width, 0, 0, 0, 0, (uint32_t)mode->height, 0,
                                               0, 0, 0, mode->interlaced ? FC_DRM_MODE_FLAG_INTERLACE : 0);
    }
    d->modes[index] = res;
    count(c, &c->counts.live_modes, 1);
}

static void dev_resource_destroyed(struct wl_resource *res)
{
    fc_dev *d = wl_resource_get_user_data(res);
    for (int i = 0; i < FC_MAX_MODES; i++) {
        if (!d->modes[i])
            continue;
        fc_mres *m = wl_resource_get_user_data(d->modes[i]);
        m->dev = NULL; /* the mode object outlives it, inert */
    }
    wl_list_remove(&d->link);
    count(d->c, &d->c->counts.live_devices, -1);
    free(d);
}

static void dev_release(struct wl_client *client, struct wl_resource *res)
{
    fc_dev *d = wl_resource_get_user_data(res);
    count(d->c, &d->c->counts.device_releases, 1);
    wl_resource_destroy(res);
}

static const struct kde_output_device_v2_interface kde_dev_impl = {.release = dev_release};
static const struct zwlr_output_head_v1_interface wlr_head_impl = {.release = dev_release};

static void send_current(fc_dev *d)
{
    const fc_out *o = &d->c->outs[d->output];
    if (o->current < 0 || !d->modes[o->current])
        return;
    if (d->wlr)
        zwlr_output_head_v1_send_current_mode(d->res, d->modes[o->current]);
    else
        kde_output_device_v2_send_current_mode(d->res, d->modes[o->current]);
}

/* Everything a newly made device or head says of itself, in KWin's order
 * (outputdevice_v2.cpp): geometry, name, the modes, current_mode, enabled,
 * priority, done. */
/* KDE device v3+: what HDR the output can do and has. */
static void send_hdr(fc_dev *d)
{
    const fc_out *o = &d->c->outs[d->output];
    if (d->wlr || (uint32_t)wl_resource_get_version(d->res) < KDE_OUTPUT_DEVICE_V2_HIGH_DYNAMIC_RANGE_SINCE_VERSION)
        return;
    kde_output_device_v2_send_capabilities(d->res, o->hdr_capable ? 0x8 | 0x10 : 0);
    kde_output_device_v2_send_high_dynamic_range(d->res, o->hdr);
    kde_output_device_v2_send_wide_color_gamut(d->res, o->wcg);
}

static void dev_describe(fc_dev *d)
{
    const fc_out *o = &d->c->outs[d->output];
    uint32_t v = (uint32_t)wl_resource_get_version(d->res);
    if (d->wlr) {
        zwlr_output_head_v1_send_name(d->res, o->name);
        zwlr_output_head_v1_send_description(d->res, o->model);
        for (size_t i = 0; i < o->mode_count; i++)
            if (!o->mode_gone[i])
                send_mode(d, (int)i);
        zwlr_output_head_v1_send_enabled(d->res, o->current >= 0);
        send_current(d);
        if (v >= ZWLR_OUTPUT_HEAD_V1_MAKE_SINCE_VERSION) {
            zwlr_output_head_v1_send_make(d->res, o->make);
            zwlr_output_head_v1_send_model(d->res, o->model);
        }
        return;
    }
    kde_output_device_v2_send_geometry(d->res, 0, 0, 1210, 680, 0, o->make, o->model, 0);
    if (v >= KDE_OUTPUT_DEVICE_V2_NAME_SINCE_VERSION)
        kde_output_device_v2_send_name(d->res, o->name);
    for (size_t i = 0; i < o->mode_count; i++)
        if (!o->mode_gone[i])
            send_mode(d, (int)i);
    send_current(d);
    kde_output_device_v2_send_enabled(d->res, o->current >= 0);
    if (v >= KDE_OUTPUT_DEVICE_V2_PRIORITY_SINCE_VERSION)
        kde_output_device_v2_send_priority(d->res, o->priority);
    send_hdr(d);
    kde_output_device_v2_send_done(d->res);
}

static fc_dev *dev_new(fc *c, bool wlr, int output, struct wl_resource *res)
{
    fc_dev *d = calloc(1, sizeof *d);
    d->c = c;
    d->wlr = wlr;
    d->output = output;
    d->res = res;
    wl_resource_set_implementation(res, wlr ? (const void *)&wlr_head_impl : (const void *)&kde_dev_impl, d,
                                   dev_resource_destroyed);
    wl_list_insert(c->devs.prev, &d->link);
    count(c, &c->counts.live_devices, 1);
    return d;
}

/* ---- The three ways outputs are announced ---------------------------------- */

static void announce_through_registry(fc *c, struct wl_resource *registry, int output)
{
    struct wl_resource *res = wl_resource_create(wl_resource_get_client(registry), &kde_output_device_v2_interface,
                                                 wl_resource_get_version(registry), 0);
    fc_dev *d = dev_new(c, false, output, res);
    kde_output_device_registry_v2_send_output(registry, res);
    dev_describe(d);
}

static void unlink_resource(struct wl_resource *res) { wl_list_remove(wl_resource_get_link(res)); }

static void kde_registry_stop(struct wl_client *client, struct wl_resource *res)
{
    kde_output_device_registry_v2_send_finished(res);
    wl_resource_destroy(res);
}

static const struct kde_output_device_registry_v2_interface kde_registry_impl = {.stop = kde_registry_stop};

static void bind_kde_registry(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
    fc *c = data;
    struct wl_resource *res = wl_resource_create(client, &kde_output_device_registry_v2_interface, (int)version, id);
    wl_resource_set_implementation(res, &kde_registry_impl, c, unlink_resource);
    wl_list_insert(c->registries.prev, wl_resource_get_link(res));
    if (version < 21) {
        wl_resource_post_error(res, KDE_OUTPUT_DEVICE_REGISTRY_V2_ERROR_UNSUPPORTED_VERSION, "unsupported version");
        return;
    }
    for (int i = 0; i < FC_MAX_OUTPUTS; i++)
        if (c->outs[i].used && !c->outs[i].gone)
            announce_through_registry(c, res, i);
}

typedef struct fc_global_data {
    fc *c;
    int output;
} fc_global_data;

static void bind_kde_device(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
    fc_global_data *g = data;
    struct wl_resource *res = wl_resource_create(client, &kde_output_device_v2_interface, (int)version, id);
    dev_describe(dev_new(g->c, false, g->output, res));
}

/* ---- Configurations ---------------------------------------------------------- */

static void cfg_destroyed(struct wl_resource *res)
{
    fc_cfg *cfg = wl_resource_get_user_data(res);
    if (cfg->held)
        wl_list_remove(&cfg->link);
    free(cfg);
}

static void cfg_destroy(struct wl_client *client, struct wl_resource *res) { wl_resource_destroy(res); }

static void kde_cfg_hdr(struct wl_client *client, struct wl_resource *res, struct wl_resource *device, uint32_t on)
{
    fc_cfg *cfg = wl_resource_get_user_data(res);
    cfg->hdr = on != 0;
}

static void kde_cfg_wcg(struct wl_client *client, struct wl_resource *res, struct wl_resource *device, uint32_t on)
{
    fc_cfg *cfg = wl_resource_get_user_data(res);
    cfg->wcg = on != 0;
}

static void kde_cfg_mode(struct wl_client *client, struct wl_resource *res, struct wl_resource *device,
                         struct wl_resource *mode)
{
    fc_cfg *cfg = wl_resource_get_user_data(res);
    fc_dev *d = wl_resource_get_user_data(device);
    fc_mres *m = wl_resource_get_user_data(mode);
    cfg->output = d->output;
    cfg->mode = m->mode;
}

static void destroy_client_idle(void *data) { wl_client_destroy(data); }

static void wlr_done_all(fc *c)
{
    struct wl_resource *manager;
    c->wlr_serial++;
    wl_resource_for_each(manager, &c->managers) zwlr_output_manager_v1_send_done(manager, c->wlr_serial);
}

static void current_changed(fc *c, int output)
{
    fc_dev *d;
    wl_list_for_each(d, &c->devs, link)
    {
        if (d->output != output)
            continue;
        send_current(d);
        if (!d->wlr)
            kde_output_device_v2_send_done(d->res);
    }
    if (c->opt.shape == FC_WLR)
        wlr_done_all(c);
}

static void answer_cfg(fc *c, fc_cfg *cfg, fc_answer answer, const char *reason)
{
    switch (answer) {
    case FC_APPLIED:
        if (cfg->output >= 0 && (cfg->hdr >= 0 || cfg->wcg >= 0)) {
            fc_out *o = &c->outs[cfg->output];
            if (cfg->hdr >= 0)
                o->hdr = cfg->hdr;
            if (cfg->wcg >= 0)
                o->wcg = cfg->wcg;
            fc_dev *d;
            wl_list_for_each(d, &c->devs, link) if (d->output == cfg->output) send_hdr(d);
        }
        if (cfg->output >= 0 && cfg->mode >= 0) {
            c->outs[cfg->output].current = cfg->mode;
            current_changed(c, cfg->output);
        }
        if (cfg->wlr)
            zwlr_output_configuration_v1_send_succeeded(cfg->res);
        else
            kde_output_configuration_v2_send_applied(cfg->res);
        break;
    case FC_FAILED:
        if (cfg->wlr) {
            zwlr_output_configuration_v1_send_failed(cfg->res);
        } else {
            if (reason && reason[0] &&
                wl_resource_get_version(cfg->res) >= KDE_OUTPUT_CONFIGURATION_V2_FAILURE_REASON_SINCE_VERSION)
                kde_output_configuration_v2_send_failure_reason(cfg->res, reason);
            kde_output_configuration_v2_send_failed(cfg->res);
        }
        break;
    case FC_CANCELLED:
        if (cfg->wlr)
            zwlr_output_configuration_v1_send_cancelled(cfg->res);
        break;
    case FC_SILENT:
        cfg->held = true;
        wl_list_insert(c->held.prev, &cfg->link);
        break;
    case FC_DISCONNECT:
        wl_event_loop_add_idle(c->loop, destroy_client_idle, wl_resource_get_client(cfg->res));
        break;
    case FC_PROTOCOL_ERROR:
        wl_resource_post_error(cfg->res, 0, "the fake compositor was told to");
        break;
    }
}

static void cfg_apply(struct wl_client *client, struct wl_resource *res)
{
    fc_cfg *cfg = wl_resource_get_user_data(res);
    fc *c = cfg->c;
    pthread_mutex_lock(&c->lock);
    if (c->counts.applies < FC_MAX_APPLIES) {
        fc_apply *a = &c->applies[c->counts.applies];
        *a = (fc_apply){.mode = cfg->mode, .hdr = cfg->hdr, .wcg = cfg->wcg};
        if (cfg->output >= 0) {
            const fc_out *o = &c->outs[cfg->output];
            memcpy(a->output, o->name, sizeof a->output);
            if (cfg->mode >= 0) {
                a->width = o->modes[cfg->mode].width;
                a->height = o->modes[cfg->mode].height;
                a->refresh_mhz = o->modes[cfg->mode].refresh_mhz;
                a->interlaced = o->modes[cfg->mode].interlaced;
            }
        }
    }
    c->counts.applies++;
    pthread_cond_broadcast(&c->changed);
    pthread_mutex_unlock(&c->lock);
    fc_answer answer = c->answer;
    if (cfg->wlr) {
        /* As wlroots: a configuration made before the last `done` is
         * cancelled; one that leaves out a live head is a protocol error. */
        if (cfg->serial != c->wlr_serial) {
            answer = FC_CANCELLED;
        } else {
            for (int i = 0; i < FC_MAX_OUTPUTS; i++)
                if (c->outs[i].used && !c->outs[i].gone && !cfg->named[i]) {
                    wl_resource_post_error(cfg->res, ZWLR_OUTPUT_CONFIGURATION_V1_ERROR_UNCONFIGURED_HEAD,
                                           "head %s not configured", c->outs[i].name);
                    return;
                }
        }
    }
    answer_cfg(c, cfg, answer, c->reason);
}

static const struct kde_output_configuration_v2_interface kde_cfg_impl = {
    .mode = kde_cfg_mode,
    .set_high_dynamic_range = kde_cfg_hdr,
    .set_wide_color_gamut = kde_cfg_wcg,
    .apply = cfg_apply,
    .destroy = cfg_destroy,
};

static fc_cfg *cfg_new(fc *c, bool wlr, struct wl_resource *res, const void *impl)
{
    fc_cfg *cfg = calloc(1, sizeof *cfg);
    cfg->c = c;
    cfg->wlr = wlr;
    cfg->res = res;
    cfg->output = cfg->mode = -1;
    cfg->hdr = cfg->wcg = -1;
    wl_resource_set_implementation(res, impl, cfg, cfg_destroyed);
    return cfg;
}

static void kde_create_configuration(struct wl_client *client, struct wl_resource *res, uint32_t id)
{
    struct wl_resource *cres =
        wl_resource_create(client, &kde_output_configuration_v2_interface, wl_resource_get_version(res), id);
    cfg_new(wl_resource_get_user_data(res), false, cres, &kde_cfg_impl);
}

static const struct kde_output_management_v2_interface kde_management_impl = {
    .create_configuration = kde_create_configuration,
};

static void bind_kde_management(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
    fc *c = data;
    struct wl_resource *res = wl_resource_create(client, &kde_output_management_v2_interface, (int)version, id);
    wl_resource_set_implementation(res, &kde_management_impl, c, NULL);
}

/* ---- wlr ----------------------------------------------------------------------- */

typedef struct fc_cfg_head {
    fc_cfg *cfg;
    int output;
} fc_cfg_head;

static void cfg_head_destroyed(struct wl_resource *res) { free(wl_resource_get_user_data(res)); }

static void wlr_cfg_head_set_mode(struct wl_client *client, struct wl_resource *res, struct wl_resource *mode)
{
    fc_cfg_head *h = wl_resource_get_user_data(res);
    fc_mres *m = wl_resource_get_user_data(mode);
    /* The head whose mode differs from its current one is the change asked. */
    if (h->cfg->output < 0 || m->mode != h->cfg->c->outs[h->output].current) {
        h->cfg->output = h->output;
        h->cfg->mode = m->mode;
    }
}

static const struct zwlr_output_configuration_head_v1_interface wlr_cfg_head_impl = {
    .set_mode = wlr_cfg_head_set_mode,
};

/* Each head is enabled or disabled at most once in a configuration. */
static void wlr_cfg_name_head(fc_cfg *cfg, int output)
{
    if (cfg->named[output])
        wl_resource_post_error(cfg->res, ZWLR_OUTPUT_CONFIGURATION_V1_ERROR_ALREADY_CONFIGURED_HEAD,
                               "head %s configured twice", cfg->c->outs[output].name);
    cfg->named[output] = true;
}

static void wlr_cfg_enable_head(struct wl_client *client, struct wl_resource *res, uint32_t id,
                                struct wl_resource *head)
{
    fc_cfg_head *h = calloc(1, sizeof *h);
    h->cfg = wl_resource_get_user_data(res);
    h->output = ((fc_dev *)wl_resource_get_user_data(head))->output;
    struct wl_resource *hres =
        wl_resource_create(client, &zwlr_output_configuration_head_v1_interface, wl_resource_get_version(res), id);
    wl_resource_set_implementation(hres, &wlr_cfg_head_impl, h, cfg_head_destroyed);
    wlr_cfg_name_head(h->cfg, h->output);
}

static void wlr_cfg_disable_head(struct wl_client *client, struct wl_resource *res, struct wl_resource *head)
{
    wlr_cfg_name_head(wl_resource_get_user_data(res), ((fc_dev *)wl_resource_get_user_data(head))->output);
}

static const struct zwlr_output_configuration_v1_interface wlr_cfg_impl = {
    .enable_head = wlr_cfg_enable_head,
    .disable_head = wlr_cfg_disable_head,
    .apply = cfg_apply,
    .destroy = cfg_destroy,
};

static void wlr_create_configuration(struct wl_client *client, struct wl_resource *res, uint32_t id, uint32_t serial)
{
    struct wl_resource *cres =
        wl_resource_create(client, &zwlr_output_configuration_v1_interface, wl_resource_get_version(res), id);
    fc *c = wl_resource_get_user_data(res);
    cfg_new(c, true, cres, &wlr_cfg_impl)->serial = serial;
    if (c->wlr_change_on_create) {
        /* The compositor's state moves on while the client builds it. */
        c->wlr_change_on_create = false;
        wlr_done_all(c);
    }
}

static void wlr_manager_stop(struct wl_client *client, struct wl_resource *res)
{
    zwlr_output_manager_v1_send_finished(res);
    wl_resource_destroy(res);
}

static const struct zwlr_output_manager_v1_interface wlr_manager_impl = {
    .create_configuration = wlr_create_configuration,
    .stop = wlr_manager_stop,
};

static void announce_head(fc *c, struct wl_resource *manager, int output)
{
    struct wl_resource *res = wl_resource_create(wl_resource_get_client(manager), &zwlr_output_head_v1_interface,
                                                 wl_resource_get_version(manager), 0);
    fc_dev *d = dev_new(c, true, output, res);
    zwlr_output_manager_v1_send_head(manager, res);
    dev_describe(d);
}

static void bind_wlr_manager(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
    fc *c = data;
    struct wl_resource *res = wl_resource_create(client, &zwlr_output_manager_v1_interface, (int)version, id);
    wl_resource_set_implementation(res, &wlr_manager_impl, c, unlink_resource);
    wl_list_insert(c->managers.prev, wl_resource_get_link(res));
    for (int i = 0; i < FC_MAX_OUTPUTS; i++)
        if (c->outs[i].used && !c->outs[i].gone)
            announce_head(c, res, i);
    zwlr_output_manager_v1_send_done(res, c->wlr_serial);
}

/* ---- The thread ---------------------------------------------------------------- */

static int on_call(int fd, uint32_t mask, void *data)
{
    fc *c = data;
    uint64_t n;
    if (read(fd, &n, sizeof n) < 0) {
        /* nothing to read: a call taken by an earlier pass */
    }
    /* One snapshot per pass: a call made after this runs in a later pass
     * of the event loop, after every client that had sent something has
     * been read. fc_sync depends on that. */
    pthread_mutex_lock(&c->lock);
    fc_call *calls = c->calls;
    c->calls = NULL;
    c->calls_tail = &c->calls;
    pthread_mutex_unlock(&c->lock);
    while (calls) {
        fc_call *call = calls;
        calls = call->next;
        if (call->fn)
            call->fn(c, call->arg);
        wl_display_flush_clients(c->display);
        pthread_mutex_lock(&c->lock);
        call->done = true;
        pthread_cond_broadcast(&c->changed);
        pthread_mutex_unlock(&c->lock);
    }
    return 0;
}

static void client_gone(struct wl_listener *listener, void *data) { free(listener); }

static void on_client_created(struct wl_listener *listener, void *data)
{
    fc *c = wl_container_of(listener, c, client_created);
    struct wl_listener *gone = calloc(1, sizeof *gone);
    gone->notify = client_gone;
    wl_client_add_destroy_listener(data, gone);
    count(c, &c->counts.clients, 1);
}

static void *run(void *arg)
{
    fc *c = arg;
    while (!c->stop) {
        wl_event_loop_dispatch(c->loop, -1);
        wl_display_flush_clients(c->display);
    }
    return NULL;
}

static void fc_run(fc *c, void (*fn)(fc *c, void *arg), void *arg)
{
    fc_call call = {.fn = fn, .arg = arg};
    pthread_mutex_lock(&c->lock);
    *c->calls_tail = &call;
    c->calls_tail = &call.next;
    pthread_mutex_unlock(&c->lock);
    uint64_t one = 1;
    if (write(c->call_fd, &one, sizeof one) != sizeof one)
        die("write to the call fd");
    pthread_mutex_lock(&c->lock);
    while (!call.done)
        pthread_cond_wait(&c->changed, &c->lock);
    pthread_mutex_unlock(&c->lock);
}

static void do_hold(fc *c, void *arg)
{
    (void)arg;
    pthread_mutex_lock(&c->lock);
    c->holding = true;
    pthread_cond_broadcast(&c->changed);
    while (c->paused)
        pthread_cond_wait(&c->changed, &c->lock);
    c->holding = false;
    pthread_mutex_unlock(&c->lock);
}

void fc_pause(fc *c)
{
    pthread_mutex_lock(&c->lock);
    c->paused = true;
    c->pause_call = (fc_call){.fn = do_hold};
    *c->calls_tail = &c->pause_call;
    c->calls_tail = &c->pause_call.next;
    pthread_mutex_unlock(&c->lock);
    uint64_t one = 1;
    if (write(c->call_fd, &one, sizeof one) != sizeof one)
        die("write to the call fd");
    pthread_mutex_lock(&c->lock);
    while (!c->holding)
        pthread_cond_wait(&c->changed, &c->lock);
    pthread_mutex_unlock(&c->lock);
}

void fc_resume(fc *c)
{
    pthread_mutex_lock(&c->lock);
    c->paused = false;
    pthread_cond_broadcast(&c->changed);
    while (!c->pause_call.done)
        pthread_cond_wait(&c->changed, &c->lock);
    pthread_mutex_unlock(&c->lock);
}

void fc_sync(fc *c)
{
    fc_run(c, NULL, NULL);
    fc_run(c, NULL, NULL);
}

fc *fc_start(const char *socket_path, const fc_options *options)
{
    fc *c = calloc(1, sizeof *c);
    c->opt = *options;
    c->calls_tail = &c->calls;
    pthread_mutex_init(&c->lock, NULL);
    pthread_cond_init(&c->changed, NULL);
    wl_list_init(&c->devs);
    wl_list_init(&c->held);
    wl_list_init(&c->registries);
    wl_list_init(&c->managers);
    c->wlr_serial = 1;
    if (strlen(socket_path) >= sizeof c->path)
        die("socket path too long");
    snprintf(c->path, sizeof c->path, "%s", socket_path);

    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", socket_path);
    c->listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    unlink(socket_path);
    if (c->listen_fd < 0 || bind(c->listen_fd, (struct sockaddr *)&addr, sizeof addr) != 0 ||
        listen(c->listen_fd, 8) != 0)
        die("listen");
    c->display = wl_display_create();
    if (!c->display || wl_display_add_socket_fd(c->display, c->listen_fd) != 0)
        die("wl_display_add_socket_fd");
    c->loop = wl_display_get_event_loop(c->display);
    c->client_created.notify = on_client_created;
    wl_display_add_client_created_listener(c->display, &c->client_created);
    c->call_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    c->call_source = c->call_fd < 0 ? NULL : wl_event_loop_add_fd(c->loop, c->call_fd, WL_EVENT_READABLE, on_call, c);
    if (!c->call_source)
        die("eventfd");

    const fc_options *o = &c->opt;
    bool kde = o->shape == FC_KDE_REGISTRY || o->shape == FC_KDE_GLOBALS;
    if (kde)
        wl_global_create(c->display, &kde_output_management_v2_interface,
                         (int)version_or(o->management_version, kde_output_management_v2_interface.version), c,
                         bind_kde_management);
    if (o->shape == FC_WLR || (kde && o->also_wlr))
        wl_global_create(c->display, &zwlr_output_manager_v1_interface,
                         (int)version_or(o->wlr_version, zwlr_output_manager_v1_interface.version), c,
                         bind_wlr_manager);
    if (o->shape == FC_KDE_REGISTRY)
        wl_global_create(c->display, &kde_output_device_registry_v2_interface,
                         (int)version_or(o->device_version, kde_output_device_registry_v2_interface.version), c,
                         bind_kde_registry);
    if (pthread_create(&c->thread, NULL, run, c) != 0)
        die("pthread_create");
    return c;
}

static void do_stop(fc *c, void *arg) { c->stop = true; }

void fc_stop(fc *c)
{
    fc_run(c, do_stop, NULL);
    pthread_join(c->thread, NULL);
    wl_event_source_remove(c->call_source);
    wl_display_destroy_clients(c->display);
    wl_display_destroy(c->display);
    for (int i = 0; i < FC_MAX_OUTPUTS; i++)
        free(c->global_data[i]);
    close(c->call_fd);
    unlink(c->path);
    pthread_cond_destroy(&c->changed);
    pthread_mutex_destroy(&c->lock);
    free(c);
}

/* ---- The script's steps ------------------------------------------------------- */

typedef struct add_args {
    int output;
    fc_out out;
} add_args;

static void do_output_add(fc *c, void *arg)
{
    add_args *a = arg;
    for (int i = 0; i < FC_MAX_OUTPUTS; i++) {
        if (c->outs[i].used)
            continue;
        c->outs[i] = a->out;
        c->outs[i].used = true;
        a->output = i;
        if (c->opt.shape == FC_KDE_GLOBALS) {
            fc_global_data *g = calloc(1, sizeof *g); /* freed at fc_stop: a bind may still be on its way */
            free(c->global_data[i]);
            c->global_data[i] = g;
            g->c = c;
            g->output = i;
            c->outs[i].global = wl_global_create(
                c->display, &kde_output_device_v2_interface,
                (int)version_or(c->opt.device_version, 20 /* the last version with one global per output */), g,
                bind_kde_device);
        } else if (c->opt.shape == FC_KDE_REGISTRY) {
            struct wl_resource *registry;
            wl_resource_for_each(registry, &c->registries) if (wl_resource_get_version(registry) >= 21)
                announce_through_registry(c, registry, i);
        } else if (c->opt.shape == FC_WLR) {
            struct wl_resource *manager;
            wl_resource_for_each(manager, &c->managers) announce_head(c, manager, i);
            wlr_done_all(c);
        }
        return;
    }
    die("too many outputs");
}

int fc_output_add(fc *c, const char *name, const char *make, const char *model, uint32_t priority,
                  const fc_mode *modes, size_t count_, int current)
{
    add_args a = {.output = -1, .out = {.priority = priority, .mode_count = count_, .current = current}};
    snprintf(a.out.name, sizeof a.out.name, "%s", name);
    snprintf(a.out.make, sizeof a.out.make, "%s", make);
    snprintf(a.out.model, sizeof a.out.model, "%s", model);
    memcpy(a.out.modes, modes, count_ * sizeof *modes);
    fc_run(c, do_output_add, &a);
    return a.output;
}

static void mode_gone(fc *c, fc_dev *d, int mode)
{
    struct wl_resource *res = d->modes[mode];
    if (!res)
        return;
    if (d->wlr) {
        zwlr_output_mode_v1_send_finished(res);
        return; /* the client releases it */
    }
    kde_output_device_mode_v2_send_removed(res);
    if (wl_resource_get_version(res) < KDE_OUTPUT_DEVICE_MODE_V2_RELEASE_SINCE_VERSION)
        wl_resource_destroy(res); /* "the compositor will destroy the object immediately" */
}

static void do_output_remove(fc *c, void *arg)
{
    int output = *(int *)arg;
    fc_out *o = &c->outs[output];
    o->gone = true;
    o->current = -1;
    if (o->global) {
        wl_global_destroy(o->global); /* older KWin: wl_registry.global_remove */
        o->global = NULL;
        return;
    }
    fc_dev *d;
    wl_list_for_each(d, &c->devs, link)
    {
        if (d->output != output)
            continue;
        if (d->wlr) {
            zwlr_output_head_v1_send_finished(d->res);
        } else {
            /* KWin: `removed` first, then the modes go. */
            if (wl_resource_get_version(d->res) >= KDE_OUTPUT_DEVICE_V2_REMOVED_SINCE_VERSION)
                kde_output_device_v2_send_removed(d->res);
            for (int i = 0; i < FC_MAX_MODES; i++)
                mode_gone(c, d, i);
        }
    }
    if (c->opt.shape == FC_WLR)
        wlr_done_all(c);
}

void fc_output_remove(fc *c, int output) { fc_run(c, do_output_remove, &output); }

typedef struct mode_args {
    int output, mode;
    fc_mode info;
} mode_args;

static void do_mode_add(fc *c, void *arg)
{
    mode_args *a = arg;
    fc_out *o = &c->outs[a->output];
    a->mode = (int)o->mode_count;
    o->modes[o->mode_count++] = a->info;
    fc_dev *d;
    wl_list_for_each(d, &c->devs, link)
    {
        if (d->output != a->output)
            continue;
        send_mode(d, a->mode);
        if (!d->wlr)
            kde_output_device_v2_send_done(d->res);
    }
    if (c->opt.shape == FC_WLR)
        wlr_done_all(c);
}

int fc_mode_add(fc *c, int output, const fc_mode *mode)
{
    mode_args a = {.output = output, .info = *mode};
    fc_run(c, do_mode_add, &a);
    return a.mode;
}

static void do_mode_remove(fc *c, void *arg)
{
    mode_args *a = arg;
    c->outs[a->output].mode_gone[a->mode] = true;
    fc_dev *d;
    wl_list_for_each(d, &c->devs, link)
    {
        if (d->output != a->output)
            continue;
        mode_gone(c, d, a->mode);
        if (!d->wlr)
            kde_output_device_v2_send_done(d->res);
    }
    if (c->opt.shape == FC_WLR)
        wlr_done_all(c);
}

void fc_mode_remove(fc *c, int output, int mode)
{
    mode_args a = {.output = output, .mode = mode};
    fc_run(c, do_mode_remove, &a);
}

static void do_set_current(fc *c, void *arg)
{
    mode_args *a = arg;
    c->outs[a->output].current = a->mode;
    current_changed(c, a->output);
}

typedef struct hdr_args {
    int output;
    bool capable, hdr, wcg;
} hdr_args;

static void do_output_hdr(fc *c, void *arg)
{
    hdr_args *a = arg;
    fc_out *o = &c->outs[a->output];
    o->hdr_capable = a->capable;
    o->hdr = a->hdr;
    o->wcg = a->wcg;
    fc_dev *d;
    wl_list_for_each(d, &c->devs, link)
    {
        if (d->output != a->output || d->wlr)
            continue;
        send_hdr(d);
        kde_output_device_v2_send_done(d->res);
    }
}

void fc_output_hdr(fc *c, int output, bool capable, bool hdr, bool wcg)
{
    hdr_args a = {output, capable, hdr, wcg};
    fc_run(c, do_output_hdr, &a);
}

void fc_output_set_current(fc *c, int output, int mode)
{
    mode_args a = {.output = output, .mode = mode};
    fc_run(c, do_set_current, &a);
}

typedef struct answer_args {
    fc_answer answer;
    const char *reason;
} answer_args;

static void do_on_apply(fc *c, void *arg)
{
    answer_args *a = arg;
    c->answer = a->answer;
    snprintf(c->reason, sizeof c->reason, "%s", a->reason ? a->reason : "");
}

void fc_on_apply(fc *c, fc_answer answer, const char *reason)
{
    answer_args a = {answer, reason};
    fc_run(c, do_on_apply, &a);
}

static void do_wlr_change(fc *c, void *arg) { c->wlr_change_on_create = true; }

void fc_wlr_change_during_next_configuration(fc *c) { fc_run(c, do_wlr_change, NULL); }

static void do_answer_held(fc *c, void *arg)
{
    answer_args *a = arg;
    if (wl_list_empty(&c->held))
        return;
    fc_cfg *cfg = wl_container_of(c->held.next, cfg, link);
    wl_list_remove(&cfg->link);
    cfg->held = false;
    answer_cfg(c, cfg, a->answer, a->reason);
}

void fc_answer_held(fc *c, fc_answer answer, const char *reason)
{
    answer_args a = {answer, reason};
    fc_run(c, do_answer_held, &a);
}

static void do_disconnect(fc *c, void *arg) { wl_display_destroy_clients(c->display); }

void fc_disconnect_clients(fc *c) { fc_run(c, do_disconnect, NULL); }

bool fc_wait_applies(fc *c, size_t n, int timeout_ms)
{
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += timeout_ms / 1000;
    until.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (until.tv_nsec >= 1000000000L) {
        until.tv_sec++;
        until.tv_nsec -= 1000000000L;
    }
    pthread_mutex_lock(&c->lock);
    int rc = 0;
    while (c->counts.applies < n && rc == 0)
        rc = pthread_cond_timedwait(&c->changed, &c->lock, &until);
    bool ok = c->counts.applies >= n;
    pthread_mutex_unlock(&c->lock);
    return ok;
}

fc_counts fc_counts_now(fc *c)
{
    pthread_mutex_lock(&c->lock);
    fc_counts n = c->counts;
    pthread_mutex_unlock(&c->lock);
    return n;
}

fc_apply fc_apply_at(fc *c, size_t index)
{
    pthread_mutex_lock(&c->lock);
    fc_apply a = index < FC_MAX_APPLIES ? c->applies[index] : (fc_apply){.mode = -1};
    pthread_mutex_unlock(&c->lock);
    return a;
}

typedef struct current_args {
    int output;
    fc_mode mode;
} current_args;

static void do_current(fc *c, void *arg)
{
    current_args *a = arg;
    const fc_out *o = &c->outs[a->output];
    a->mode = o->current >= 0 ? o->modes[o->current] : (fc_mode){0};
}

fc_mode fc_output_current(fc *c, int output)
{
    current_args a = {.output = output};
    fc_run(c, do_current, &a);
    return a.mode;
}
