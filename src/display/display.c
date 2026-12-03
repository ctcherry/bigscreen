/* The Display Mode Switcher's Wayland side; see display.h.
 *
 * Every object of the two output protocols is handled through one
 * dispatcher per kind (wl_proxy_add_dispatcher) that switches on the
 * event's name, rather than through listener structs. KWin adds events to
 * kde_output_device_v2 nearly every release; a dispatcher needs no stub for
 * each, and an event this code doesn't know is simply ignored. */
#include "display/display.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>

#include "osfile/mono.h"

#include "kde-output-device-v2-client-protocol.h"
#include "kde-output-management-v2-client-protocol.h"
#include "wlr-output-management-unstable-v1-client-protocol.h"

#define BS_DRM_MODE_FLAG_INTERLACE (1u << 4) /* drm_mode.h; the cvt event's flags are DRM_MODE_FLAG_* */

typedef struct dout dout;

typedef struct dmode {
    struct wl_proxy *proxy;
    dout *out;
    uint32_t version;
    bs_display_os_mode info;
} dmode;

struct dout {
    struct wl_proxy *proxy;
    bs_display *d;
    uint32_t global;  /* registry name for a kde_output_device_v2 global; 0 otherwise */
    uint32_t version;
    char name[BS_DISPLAY_NAME_MAX];
    char description[128];
    char make[64];
    char model[64];
    bool enabled;
    bool has_priority;
    uint32_t priority;
    uint32_t caps;    /* KDE capabilities (device v3+) */
    bool hdr, wcg;    /* KDE high_dynamic_range, wide_color_gamut (device v3+) */
    bool hdr_known;   /* the compositor said (the events came) */
    dmode **modes;
    size_t mode_count;
    dmode *current;
    bool gone;
    bool announce; /* came after connecting: reported back at its first `done` */
    bs_display_os_mode *snapshot;
};

typedef struct dreq {
    bs_display *d;
    uint32_t id;
    struct wl_proxy *config;
    struct wl_proxy **config_heads; /* wlr */
    size_t config_head_count;
    char reason[128];
} dreq;

struct bs_display {
    struct wl_display *wl;
    struct wl_registry *registry;
    bs_display_backend backend;
    char label[128];
    struct wl_proxy *kde_management;
    uint32_t kde_management_version;
    struct wl_proxy *kde_registry;
    struct wl_proxy *wlr_manager;
    uint32_t wlr_name; /* the manager's registry name (0: not offered); bound only when KDE's isn't */
    uint32_t wlr_version;
    uint32_t wlr_serial;
    dout **outs;
    size_t out_count;
    dreq **reqs;
    size_t req_count;
    bs_display_result *results;
    size_t result_count;
    uint32_t next_id;
    bool lost;
    bool ready; /* connected: outputs from now on are changes */
    bs_display_change changes[BS_DISPLAY_CHANGES_MAX];
    size_t change_head, change_count;
};

static uint32_t min_u32(uint32_t a, uint32_t b) { return a < b ? a : b; }

static void *xrealloc_array(void *p, size_t count, size_t size)
{
    void *q = realloc(p, count * size);
    if (!q && count) {
        fputs("bigscreen: out of memory\n", stderr);
        abort();
    }
    return q;
}

static void copy_str(char *dst, size_t size, const char *src)
{
    snprintf(dst, size, "%s", src ? src : "");
}

/* ---- Modes ---------------------------------------------------------------- */

static void mode_free(dmode *m, bool release)
{
    if (!m)
        return;
    if (m->proxy) {
        if (release && m->out && m->out->d->backend == BS_DISPLAY_BACKEND_KDE &&
            m->version >= KDE_OUTPUT_DEVICE_MODE_V2_RELEASE_SINCE_VERSION)
            kde_output_device_mode_v2_release((struct kde_output_device_mode_v2 *)m->proxy);
        else if (release && m->out && m->out->d->backend == BS_DISPLAY_BACKEND_WLR &&
                 m->version >= ZWLR_OUTPUT_MODE_V1_RELEASE_SINCE_VERSION)
            zwlr_output_mode_v1_release((struct zwlr_output_mode_v1 *)m->proxy);
        else
            wl_proxy_destroy(m->proxy);
    }
    free(m);
}

static void mode_drop(dmode *m)
{
    dout *o = m->out;
    for (size_t i = 0; i < o->mode_count; i++) {
        if (o->modes[i] == m) {
            memmove(&o->modes[i], &o->modes[i + 1], (o->mode_count - i - 1) * sizeof *o->modes);
            o->mode_count--;
            break;
        }
    }
    if (o->current == m)
        o->current = NULL;
    mode_free(m, true);
}

/* Both protocols' mode events: size, refresh, preferred, KDE's cvt (v24+,
 * whose flags say whether the mode is interlaced), and the end of the mode
 * (KDE "removed", wlr "finished"). */
static int mode_dispatch(const void *impl, void *target, uint32_t opcode, const struct wl_message *msg,
                         union wl_argument *args)
{
    dmode *m = wl_proxy_get_user_data(target);
    if (!m)
        return 0;
    if (strcmp(msg->name, "size") == 0) {
        m->info.width = args[0].i;
        m->info.height = args[1].i;
    } else if (strcmp(msg->name, "refresh") == 0) {
        m->info.refresh_mhz = args[0].i;
    } else if (strcmp(msg->name, "preferred") == 0) {
        m->info.preferred = true;
    } else if (strcmp(msg->name, "cvt") == 0) {
        m->info.interlaced = (args[11].u & BS_DRM_MODE_FLAG_INTERLACE) != 0; /* flags, the twelfth argument */
    } else if (strcmp(msg->name, "removed") == 0 || strcmp(msg->name, "finished") == 0) {
        mode_drop(m);
    }
    return 0;
}

static void mode_add(dout *o, struct wl_proxy *proxy)
{
    if (!proxy)
        return;
    dmode *m = calloc(1, sizeof *m);
    if (!m)
        abort();
    m->proxy = proxy;
    m->out = o;
    m->version = wl_proxy_get_version(proxy);
    wl_proxy_add_dispatcher(proxy, mode_dispatch, NULL, m);
    o->modes = xrealloc_array(o->modes, o->mode_count + 1, sizeof *o->modes);
    o->modes[o->mode_count++] = m;
}

static dmode *mode_of(struct wl_proxy *proxy)
{
    return proxy ? wl_proxy_get_user_data(proxy) : NULL;
}

/* ---- Outputs -------------------------------------------------------------- */

/* Frees an output and its modes. At device v21+ (wlr head v3+) the device
 * is released, below that its proxy is destroyed locally; its modes are
 * released (KDE mode v26+, wlr mode v3+) only with release_modes: an output
 * that went away does, the connection closing doesn't. */
static void out_free(dout *o, bool release_modes)
{
    for (size_t i = 0; i < o->mode_count; i++)
        mode_free(o->modes[i], release_modes);
    free(o->modes);
    if (o->proxy) {
        if (o->d->backend == BS_DISPLAY_BACKEND_KDE && o->version >= KDE_OUTPUT_DEVICE_V2_RELEASE_SINCE_VERSION)
            kde_output_device_v2_release((struct kde_output_device_v2 *)o->proxy);
        else if (o->d->backend == BS_DISPLAY_BACKEND_WLR && o->version >= ZWLR_OUTPUT_HEAD_V1_RELEASE_SINCE_VERSION)
            zwlr_output_head_v1_release((struct zwlr_output_head_v1 *)o->proxy);
        else
            wl_proxy_destroy(o->proxy);
    }
    free(o->snapshot);
    free(o);
}

static void push_change(bs_display *d, bool back, const char *name)
{
    if (d->change_count == BS_DISPLAY_CHANGES_MAX) {
        d->change_head = (d->change_head + 1) % BS_DISPLAY_CHANGES_MAX;
        d->change_count--;
    }
    bs_display_change *c = &d->changes[(d->change_head + d->change_count) % BS_DISPLAY_CHANGES_MAX];
    c->back = back;
    copy_str(c->name, sizeof c->name, name);
    d->change_count++;
}

bool bs_display_take_change(bs_display *d, bs_display_change *out)
{
    if (!d->change_count)
        return false;
    *out = d->changes[d->change_head];
    d->change_head = (d->change_head + 1) % BS_DISPLAY_CHANGES_MAX;
    d->change_count--;
    return true;
}

/* A new output's name and properties are in: it is back. */
static void out_done(dout *o)
{
    if (!o->announce || o->gone || !o->name[0])
        return;
    o->announce = false;
    push_change(o->d, true, o->name);
}

/* An output that went away is marked gone here, inside its dispatcher, and
 * released and freed by the next pump (sweep_gone). */
static void out_gone(dout *o)
{
    if (o->gone)
        return;
    /* One never reported back (or with no name) goes unreported too. */
    if (o->d->ready && !o->announce && o->name[0])
        push_change(o->d, false, o->name);
    o->gone = true;
    o->enabled = false;
    o->current = NULL;
}

static void describe(dout *o)
{
    if (o->make[0] || o->model[0])
        snprintf(o->description, sizeof o->description, "%s%s%s", o->make, o->make[0] && o->model[0] ? " " : "",
                 o->model);
}

static int kde_device_dispatch(const void *impl, void *target, uint32_t opcode, const struct wl_message *msg,
                               union wl_argument *args)
{
    dout *o = wl_proxy_get_user_data(target);
    if (!o)
        return 0;
    const char *e = msg->name;
    if (strcmp(e, "geometry") == 0) {
        copy_str(o->make, sizeof o->make, args[5].s);
        copy_str(o->model, sizeof o->model, args[6].s);
        describe(o);
    } else if (strcmp(e, "mode") == 0) {
        mode_add(o, (struct wl_proxy *)args[0].o);
    } else if (strcmp(e, "current_mode") == 0) {
        o->current = mode_of((struct wl_proxy *)args[0].o);
    } else if (strcmp(e, "enabled") == 0) {
        o->enabled = args[0].i != 0;
        if (!o->enabled)
            o->current = NULL;
    } else if (strcmp(e, "name") == 0) {
        copy_str(o->name, sizeof o->name, args[0].s);
    } else if (strcmp(e, "priority") == 0) {
        o->has_priority = true;
        o->priority = args[0].u;
    } else if (strcmp(e, "capabilities") == 0) {
        o->caps = (uint32_t)args[0].i;
    } else if (strcmp(e, "high_dynamic_range") == 0) {
        o->hdr = args[0].u != 0;
        o->hdr_known = true;
    } else if (strcmp(e, "wide_color_gamut") == 0) {
        o->wcg = args[0].u != 0;
    } else if (strcmp(e, "done") == 0) {
        out_done(o);
    } else if (strcmp(e, "removed") == 0) {
        out_gone(o);
    }
    return 0;
}

static int wlr_head_dispatch(const void *impl, void *target, uint32_t opcode, const struct wl_message *msg,
                             union wl_argument *args)
{
    dout *o = wl_proxy_get_user_data(target);
    if (!o)
        return 0;
    const char *e = msg->name;
    if (strcmp(e, "name") == 0) {
        copy_str(o->name, sizeof o->name, args[0].s);
    } else if (strcmp(e, "description") == 0) {
        copy_str(o->description, sizeof o->description, args[0].s);
    } else if (strcmp(e, "make") == 0) {
        copy_str(o->make, sizeof o->make, args[0].s);
    } else if (strcmp(e, "model") == 0) {
        copy_str(o->model, sizeof o->model, args[0].s);
    } else if (strcmp(e, "mode") == 0) {
        mode_add(o, (struct wl_proxy *)args[0].o);
    } else if (strcmp(e, "current_mode") == 0) {
        o->current = mode_of((struct wl_proxy *)args[0].o);
    } else if (strcmp(e, "enabled") == 0) {
        o->enabled = args[0].i != 0;
        if (!o->enabled)
            o->current = NULL;
    } else if (strcmp(e, "finished") == 0) {
        out_gone(o);
    }
    return 0;
}

static dout *out_add(bs_display *d, struct wl_proxy *proxy, uint32_t global, wl_dispatcher_func_t dispatcher)
{
    dout *o = calloc(1, sizeof *o);
    if (!o)
        abort();
    o->proxy = proxy;
    o->d = d;
    o->global = global;
    o->version = wl_proxy_get_version(proxy);
    o->announce = d->ready;
    wl_proxy_add_dispatcher(proxy, dispatcher, NULL, o);
    d->outs = xrealloc_array(d->outs, d->out_count + 1, sizeof *d->outs);
    d->outs[d->out_count++] = o;
    return o;
}

static int kde_registry_dispatch(const void *impl, void *target, uint32_t opcode, const struct wl_message *msg,
                                 union wl_argument *args)
{
    bs_display *d = wl_proxy_get_user_data(target);
    if (strcmp(msg->name, "output") == 0 && args[0].o)
        out_add(d, (struct wl_proxy *)args[0].o, 0, kde_device_dispatch);
    else if (strcmp(msg->name, "finished") == 0) {
        wl_proxy_destroy(d->kde_registry);
        d->kde_registry = NULL;
    }
    return 0;
}

static int wlr_manager_dispatch(const void *impl, void *target, uint32_t opcode, const struct wl_message *msg,
                                union wl_argument *args)
{
    bs_display *d = wl_proxy_get_user_data(target);
    if (strcmp(msg->name, "head") == 0 && args[0].o)
        out_add(d, (struct wl_proxy *)args[0].o, 0, wlr_head_dispatch);
    else if (strcmp(msg->name, "done") == 0) {
        d->wlr_serial = args[0].u;
        for (size_t i = 0; i < d->out_count; i++)
            out_done(d->outs[i]);
    }
    else if (strcmp(msg->name, "finished") == 0) {
        wl_proxy_destroy(d->wlr_manager);
        d->wlr_manager = NULL;
    }
    return 0;
}

/* ---- The registry ------------------------------------------------------- */

static void registry_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface,
                            uint32_t version)
{
    bs_display *d = data;
    if (strcmp(interface, kde_output_management_v2_interface.name) == 0 && !d->kde_management) {
        d->kde_management_version = min_u32(version, (uint32_t)kde_output_management_v2_interface.version);
        d->kde_management = wl_registry_bind(registry, name, &kde_output_management_v2_interface,
                                             d->kde_management_version);
    } else if (strcmp(interface, kde_output_device_registry_v2_interface.name) == 0 && !d->kde_registry &&
               version >= 21) {
        /* KWin 6.5+: the outputs come through this registry. Binding it
         * below version 21 is a protocol error. */
        uint32_t v = min_u32(version, (uint32_t)kde_output_device_registry_v2_interface.version);
        d->kde_registry = wl_registry_bind(registry, name, &kde_output_device_registry_v2_interface, v);
        wl_proxy_add_dispatcher(d->kde_registry, kde_registry_dispatch, NULL, d);
    } else if (strcmp(interface, kde_output_device_v2_interface.name) == 0) {
        /* Older KWin: one global per output. */
        uint32_t v = min_u32(version, (uint32_t)kde_output_device_v2_interface.version);
        struct wl_proxy *p = wl_registry_bind(registry, name, &kde_output_device_v2_interface, v);
        out_add(d, p, name, kde_device_dispatch);
    } else if (strcmp(interface, zwlr_output_manager_v1_interface.name) == 0 && !d->wlr_name) {
        /* Not bound here: the manager sends its heads at bind, and if KDE's
         * management is offered too they would arrive for a proxy dropped
         * unread, which loses the connection. Bound in bs_display_connect
         * once every global is in, and only without KDE's. */
        d->wlr_name = name;
        d->wlr_version = min_u32(version, (uint32_t)zwlr_output_manager_v1_interface.version);
    }
}

static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
    bs_display *d = data;
    for (size_t i = 0; i < d->out_count; i++)
        if (d->outs[i]->global == name)
            out_gone(d->outs[i]);
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

/* ---- Connecting ----------------------------------------------------------- */

static int pump(bs_display *d, int timeout_ms);
static int64_t now_ms(void);

static void sync_done(void *data, struct wl_callback *cb, uint32_t serial)
{
    (void)cb;
    (void)serial;
    *(bool *)data = true;
}

static const struct wl_callback_listener sync_listener = {.done = sync_done};

/* wl_display_roundtrip with a deadline (monotonic ms; < 0: none): a sync
 * and the bounded pump bs_display_wait uses. 0 when answered, 1 past the
 * deadline, -1 when the connection is lost. */
static int roundtrip_until(bs_display *d, int64_t deadline)
{
    if (deadline < 0)
        return wl_display_roundtrip(d->wl) < 0 ? -1 : 0;
    bool done = false;
    struct wl_callback *cb = wl_display_sync(d->wl);
    wl_callback_add_listener(cb, &sync_listener, &done);
    int rc = 0;
    while (!done) {
        int64_t left = deadline - now_ms();
        if (left <= 0) {
            rc = 1;
            break;
        }
        if (pump(d, (int)left) < 0) {
            rc = -1;
            break;
        }
    }
    wl_callback_destroy(cb);
    return rc;
}

bs_display *bs_display_connect(const char *socket, char **error) { return bs_display_connect_within(socket, -1, error); }

bs_display *bs_display_connect_within(const char *socket, int timeout_ms, char **error)
{
    *error = NULL;
    struct wl_display *wl = wl_display_connect(socket);
    if (!wl) {
        const char *name = socket ? socket : getenv("WAYLAND_DISPLAY");
        char buf[256];
        snprintf(buf, sizeof buf, "can't reach a Wayland compositor (WAYLAND_DISPLAY=%s): %s",
                 name && name[0] ? name : "unset", strerror(errno));
        *error = strdup(buf);
        return NULL;
    }
    bs_display *d = calloc(1, sizeof *d);
    if (!d)
        abort();
    d->wl = wl;
    d->next_id = 1;
    d->registry = wl_display_get_registry(wl);
    wl_registry_add_listener(d->registry, &registry_listener, d);
    int64_t deadline = timeout_ms < 0 ? -1 : now_ms() + timeout_ms;
    int rc = roundtrip_until(d, deadline); /* the globals */
    /* KDE wins over wlr if a compositor offered both: the wlr manager is
     * then never bound. */
    if (d->kde_management) {
        d->backend = BS_DISPLAY_BACKEND_KDE;
        snprintf(d->label, sizeof d->label, "KDE (kde_output_management_v2 v%u)", d->kde_management_version);
    } else if (d->wlr_name) {
        d->backend = BS_DISPLAY_BACKEND_WLR;
        /* Its dispatcher is attached before anything is read for it (DC-8:
         * heads arriving before a dispatcher were lost). */
        d->wlr_manager = wl_registry_bind(d->registry, d->wlr_name, &zwlr_output_manager_v1_interface, d->wlr_version);
        wl_proxy_add_dispatcher(d->wlr_manager, wlr_manager_dispatch, NULL, d);
        snprintf(d->label, sizeof d->label, "wlroots (zwlr_output_manager_v1 v%u, untested)", d->wlr_version);
    } else {
        d->backend = BS_DISPLAY_BACKEND_NONE;
        snprintf(d->label, sizeof d->label, "none (the compositor offers no output management)");
    }
    /* The outputs, then their modes and properties (objects announced in
     * one roundtrip send their own events in the next). */
    for (int i = 0; i < 3 && rc == 0; i++)
        rc = roundtrip_until(d, deadline);
    if (rc > 0) {
        bs_display_disconnect(d);
        char buf[160];
        snprintf(buf, sizeof buf, "the Wayland compositor didn't answer within %d ms", timeout_ms);
        *error = strdup(buf);
        return NULL;
    }
    if (rc < 0)
        d->lost = true;
    d->ready = true;
    return d;
}

static void req_free(dreq *r)
{
    for (size_t i = 0; i < r->config_head_count; i++)
        wl_proxy_destroy(r->config_heads[i]);
    free(r->config_heads);
    if (r->config) {
        if (r->d->backend == BS_DISPLAY_BACKEND_KDE)
            kde_output_configuration_v2_destroy((struct kde_output_configuration_v2 *)r->config);
        else
            zwlr_output_configuration_v1_destroy((struct zwlr_output_configuration_v1 *)r->config);
    }
    free(r);
}

void bs_display_disconnect(bs_display *d)
{
    if (!d)
        return;
    for (size_t i = 0; i < d->req_count; i++)
        req_free(d->reqs[i]);
    free(d->reqs);
    for (size_t i = 0; i < d->out_count; i++)
        out_free(d->outs[i], false);
    free(d->outs);
    free(d->results);
    if (d->kde_registry)
        wl_proxy_destroy(d->kde_registry);
    if (d->kde_management)
        wl_proxy_destroy(d->kde_management);
    if (d->wlr_manager)
        wl_proxy_destroy(d->wlr_manager);
    wl_registry_destroy(d->registry);
    wl_display_flush(d->wl);
    wl_display_disconnect(d->wl);
    free(d);
}

bs_display_backend bs_display_backend_of(const bs_display *d) { return d->backend; }
const char *bs_display_backend_label(const bs_display *d) { return d->label; }

/* ---- Outputs, read ---------------------------------------------------------- */

/* KDE: the output says it can do HDR (capability 0x8) and its state, and
 * the management can set it (v4+). */
#define KDE_CAP_HDR 0x8u
#define KDE_CAP_WCG 0x10u
static bool hdr_switchable(const dout *o)
{
    return o->d->backend == BS_DISPLAY_BACKEND_KDE && o->d->kde_management_version >= 4 && o->hdr_known &&
           (o->caps & KDE_CAP_HDR);
}

static void snapshot(dout *o, bs_display_output *out)
{
    free(o->snapshot);
    o->snapshot = o->mode_count ? xrealloc_array(NULL, o->mode_count, sizeof *o->snapshot) : NULL;
    int current = -1;
    for (size_t i = 0; i < o->mode_count; i++) {
        o->snapshot[i] = o->modes[i]->info;
        if (o->modes[i] == o->current)
            current = (int)i;
    }
    *out = (bs_display_output){
        .name = o->name,
        .description = o->description,
        .enabled = o->enabled,
        .has_priority = o->has_priority,
        .priority = o->priority,
        .modes = o->snapshot,
        .mode_count = o->mode_count,
        .current = o->enabled ? current : -1,
        .hdr_capable = hdr_switchable(o),
        .hdr = o->hdr_known ? (o->hdr ? BS_DISPLAY_FLAG_ON : BS_DISPLAY_FLAG_OFF) : BS_DISPLAY_FLAG_KEEP,
        .wcg = o->hdr_known ? (o->wcg ? BS_DISPLAY_FLAG_ON : BS_DISPLAY_FLAG_OFF) : BS_DISPLAY_FLAG_KEEP,
    };
}

static dout *live_out(bs_display *d, size_t index)
{
    size_t n = 0;
    for (size_t i = 0; i < d->out_count; i++)
        if (!d->outs[i]->gone && n++ == index)
            return d->outs[i];
    return NULL;
}

size_t bs_display_output_count(bs_display *d)
{
    size_t n = 0;
    for (size_t i = 0; i < d->out_count; i++)
        n += !d->outs[i]->gone;
    return n;
}

bool bs_display_output_at(bs_display *d, size_t index, bs_display_output *out)
{
    dout *o = live_out(d, index);
    if (!o)
        return false;
    snapshot(o, out);
    return true;
}

static dout *find_out(bs_display *d, const char *name)
{
    if (name && name[0]) {
        for (size_t i = 0; i < d->out_count; i++)
            if (!d->outs[i]->gone && strcmp(d->outs[i]->name, name) == 0)
                return d->outs[i];
        return NULL;
    }
    dout *best = NULL;
    for (size_t i = 0; i < d->out_count; i++) {
        dout *o = d->outs[i];
        if (o->gone || !o->enabled)
            continue;
        if (!best || (o->has_priority && (!best->has_priority || o->priority < best->priority)))
            best = o;
    }
    return best;
}

bool bs_display_output_find(bs_display *d, const char *name, bs_display_output *out)
{
    dout *o = find_out(d, name);
    if (!o)
        return false;
    snapshot(o, out);
    return true;
}

/* ---- Requests ------------------------------------------------------------- */

static void push_result(bs_display *d, dreq *r, bool applied)
{
    d->results = xrealloc_array(d->results, d->result_count + 1, sizeof *d->results);
    bs_display_result *res = &d->results[d->result_count++];
    *res = (bs_display_result){.id = r->id, .applied = applied};
    copy_str(res->reason, sizeof res->reason, r->reason);
    for (size_t i = 0; i < d->req_count; i++) {
        if (d->reqs[i] == r) {
            memmove(&d->reqs[i], &d->reqs[i + 1], (d->req_count - i - 1) * sizeof *d->reqs);
            d->req_count--;
            break;
        }
    }
    req_free(r);
}

/* KDE applied / failed / failure_reason; wlr succeeded / failed / cancelled. */
static int config_dispatch(const void *impl, void *target, uint32_t opcode, const struct wl_message *msg,
                           union wl_argument *args)
{
    dreq *r = wl_proxy_get_user_data(target);
    if (!r)
        return 0;
    const char *e = msg->name;
    if (strcmp(e, "failure_reason") == 0) {
        copy_str(r->reason, sizeof r->reason, args[0].s);
    } else if (strcmp(e, "applied") == 0 || strcmp(e, "succeeded") == 0) {
        push_result(r->d, r, true);
    } else if (strcmp(e, "failed") == 0) {
        push_result(r->d, r, false);
    } else if (strcmp(e, "cancelled") == 0) {
        copy_str(r->reason, sizeof r->reason, "the output configuration changed meanwhile (cancelled)");
        push_result(r->d, r, false);
    }
    return 0;
}

static dreq *req_new(bs_display *d, struct wl_proxy *config)
{
    dreq *r = calloc(1, sizeof *r);
    if (!r)
        abort();
    r->d = d;
    r->id = d->next_id++;
    if (!d->next_id)
        d->next_id = 1;
    r->config = config;
    wl_proxy_add_dispatcher(config, config_dispatch, NULL, r);
    d->reqs = xrealloc_array(d->reqs, d->req_count + 1, sizeof *d->reqs);
    d->reqs[d->req_count++] = r;
    return r;
}

uint32_t bs_display_request_mode(bs_display *d, const char *output, int32_t width, int32_t height,
                                 int32_t refresh_mhz)
{
    return bs_display_request(d, output, width, height, refresh_mhz, BS_DISPLAY_FLAG_KEEP, BS_DISPLAY_FLAG_KEEP);
}

uint32_t bs_display_request(bs_display *d, const char *output, int32_t width, int32_t height, int32_t refresh_mhz,
                            uint8_t hdr, uint8_t wcg)
{
    if (d->lost || d->backend == BS_DISPLAY_BACKEND_NONE)
        return 0;
    /* Read what has arrived before naming any object (DC-6): below device
     * version 26 the compositor destroys a removed mode at once, and naming
     * it is a protocol error that ends the connection. This narrows the
     * race to the time between this read and the flush below; the adapter
     * reconnects if it is lost anyway. */
    if (pump(d, 0) < 0)
        return 0;
    dout *o = find_out(d, output);
    if (!o || !o->enabled)
        return 0;
    bs_display_output snap;
    snapshot(o, &snap);
    int index = bs_display_modes_pick(snap.modes, snap.mode_count,
                                      &(bs_display_os_mode){.width = width, .height = height, .refresh_mhz = refresh_mhz});
    if (index < 0)
        return 0;
    dmode *mode = o->modes[index];
    bool set_hdr = hdr != BS_DISPLAY_FLAG_KEEP, set_wcg = wcg != BS_DISPLAY_FLAG_KEEP;
    if ((set_hdr || set_wcg) && !hdr_switchable(o))
        return 0; /* HDR asked of an output (or a backend) that can't */
    dreq *r;
    if (d->backend == BS_DISPLAY_BACKEND_KDE) {
        struct kde_output_configuration_v2 *config =
            kde_output_management_v2_create_configuration((struct kde_output_management_v2 *)d->kde_management);
        r = req_new(d, (struct wl_proxy *)config);
        kde_output_configuration_v2_mode(config, (struct kde_output_device_v2 *)o->proxy,
                                         (struct kde_output_device_mode_v2 *)mode->proxy);
        /* One configuration: the TV re-locks once for the rate and HDR. */
        if (set_hdr)
            kde_output_configuration_v2_set_high_dynamic_range(config, (struct kde_output_device_v2 *)o->proxy,
                                                               hdr == BS_DISPLAY_FLAG_ON);
        if (set_wcg && (o->caps & KDE_CAP_WCG))
            kde_output_configuration_v2_set_wide_color_gamut(config, (struct kde_output_device_v2 *)o->proxy,
                                                             wcg == BS_DISPLAY_FLAG_ON);
        kde_output_configuration_v2_apply(config);
    } else {
        if (!d->wlr_manager)
            return 0;
        struct zwlr_output_configuration_v1 *config = zwlr_output_manager_v1_create_configuration(
            (struct zwlr_output_manager_v1 *)d->wlr_manager, d->wlr_serial);
        r = req_new(d, (struct wl_proxy *)config);
        /* wlr wants every head named: the others keep their state. */
        for (size_t i = 0; i < d->out_count; i++) {
            dout *h = d->outs[i];
            if (h->gone)
                continue;
            if (!h->enabled) {
                zwlr_output_configuration_v1_disable_head(config, (struct zwlr_output_head_v1 *)h->proxy);
                continue;
            }
            struct zwlr_output_configuration_head_v1 *ch =
                zwlr_output_configuration_v1_enable_head(config, (struct zwlr_output_head_v1 *)h->proxy);
            r->config_heads = xrealloc_array(r->config_heads, r->config_head_count + 1, sizeof *r->config_heads);
            r->config_heads[r->config_head_count++] = (struct wl_proxy *)ch;
            dmode *m = h == o ? mode : h->current;
            if (m)
                zwlr_output_configuration_head_v1_set_mode(ch, (struct zwlr_output_mode_v1 *)m->proxy);
        }
        zwlr_output_configuration_v1_apply(config);
    }
    if (wl_display_flush(d->wl) < 0 && errno != EAGAIN)
        d->lost = true;
    return r->id;
}

/* ---- Events ----------------------------------------------------------------- */

int bs_display_fd(const bs_display *d) { return wl_display_get_fd(d->wl); }

/* Releases and frees the outputs that went away (DC-15). Run at the start
 * of a pump, outside every dispatcher, so it is the dispatch after the one
 * that saw the removal. */
static void sweep_gone(bs_display *d)
{
    size_t kept = 0;
    for (size_t i = 0; i < d->out_count; i++) {
        if (d->outs[i]->gone)
            out_free(d->outs[i], true);
        else
            d->outs[kept++] = d->outs[i];
    }
    d->out_count = kept;
}

/* Reads and dispatches, waiting up to timeout_ms (0: not at all) for
 * something to arrive. */
static int pump(bs_display *d, int timeout_ms)
{
    if (d->lost)
        return -1;
    sweep_gone(d);
    while (wl_display_prepare_read(d->wl) != 0)
        if (wl_display_dispatch_pending(d->wl) < 0)
            goto lost;
    if (wl_display_flush(d->wl) < 0 && errno != EAGAIN) {
        wl_display_cancel_read(d->wl);
        goto lost;
    }
    struct pollfd pfd = {.fd = wl_display_get_fd(d->wl), .events = POLLIN};
    int n = poll(&pfd, 1, timeout_ms);
    if (n > 0 && (pfd.revents & POLLIN)) {
        if (wl_display_read_events(d->wl) < 0)
            goto lost;
    } else {
        wl_display_cancel_read(d->wl);
        if (n > 0 && (pfd.revents & (POLLERR | POLLHUP)))
            goto lost;
    }
    if (wl_display_dispatch_pending(d->wl) < 0)
        goto lost;
    /* What the dispatchers queued (a mode's release) goes out now. */
    if (wl_display_flush(d->wl) < 0 && errno != EAGAIN)
        goto lost;
    return 0;
lost:
    d->lost = true;
    return -1;
}

int bs_display_dispatch(bs_display *d) { return pump(d, 0); }

bool bs_display_lost(const bs_display *d) { return d->lost; }

void bs_display_lost_reason(const bs_display *d, char *out, size_t size)
{
    if (!size)
        return;
    out[0] = '\0';
    if (!d->lost)
        return;
    int err = wl_display_get_error(d->wl);
    if (err == EPROTO) {
        const struct wl_interface *iface = NULL;
        uint32_t code = wl_display_get_protocol_error(d->wl, &iface, NULL);
        snprintf(out, size, "protocol error %u on %s", code, iface ? iface->name : "an object");
    } else if (err && err != EPIPE) {
        snprintf(out, size, "%s", strerror(err));
    } else {
        /* The end of the stream (libwayland says EPIPE), or a hang-up
         * seen before libwayland read it. */
        snprintf(out, size, "the compositor closed the connection");
    }
}

bool bs_display_take_result(bs_display *d, bs_display_result *out)
{
    if (!d->result_count)
        return false;
    *out = d->results[0];
    memmove(&d->results[0], &d->results[1], (d->result_count - 1) * sizeof *d->results);
    d->result_count--;
    return true;
}

static int64_t now_ms(void) { return bs_mono_ns() / 1000000; }

int bs_display_wait(bs_display *d, uint32_t id, int timeout_ms, bs_display_result *out)
{
    int64_t deadline = now_ms() + timeout_ms;
    for (;;) {
        for (size_t i = 0; i < d->result_count; i++) {
            if (d->results[i].id == id) {
                bs_display_result r = d->results[i];
                memmove(&d->results[i], &d->results[i + 1], (d->result_count - i - 1) * sizeof *d->results);
                d->result_count--;
                if (out)
                    *out = r;
                return r.applied ? 1 : 0;
            }
        }
        int64_t left = deadline - now_ms();
        if (left <= 0)
            return -1;
        if (pump(d, (int)left) < 0) {
            /* The answer may have been read with the loss. */
            for (size_t i = 0; i < d->result_count; i++) {
                if (d->results[i].id == id) {
                    bs_display_result r = d->results[i];
                    memmove(&d->results[i], &d->results[i + 1], (d->result_count - i - 1) * sizeof *d->results);
                    d->result_count--;
                    if (out)
                        *out = r;
                    return r.applied ? 1 : 0;
                }
            }
            return -1;
        }
    }
}
