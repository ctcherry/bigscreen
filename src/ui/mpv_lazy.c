/*
 * libmpv's API, loaded on first use (O14). bigscreen doesn't link libmpv:
 * these are the mpv_* functions player_mpv.c calls, each forwarding to the
 * library, which the first call opens (dynlib.h). A launch then never loads
 * libmpv before its first screen (on Linux ~200 libraries, ~60 ms of the
 * dynamic loader; on Windows the 120 MB libmpv-2.dll, which Defender scans
 * on load).
 *
 * Once the first screen is up the loop opens it ahead of the first Play on
 * a thread of its own (bs_mpv_lazy_preload, mpv_lazy.h, ticket 226), so
 * that Play doesn't open it on the loop thread. Without that, the first
 * call is mpv_create, on the loop thread, in start_mpv. Either way the
 * open runs once, under pthread_once, and every mpv_* call goes through it
 * first, so the table below is filled before anything reads it. If the
 * library can't be opened, mpv_create returns NULL and Play fails as it
 * would on a broken libmpv (the log says why).
 */
#include "ui/mpv_lazy.h"

#include <mpv/client.h>
#include <mpv/render.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <string.h>

#include "core/log.h"
#include "osfile/mono.h"
#include "ui/dynlib.h"

#define MPV_FUNCS(X)                                                                                        \
    X(mpv_client_api_version) X(mpv_error_string) X(mpv_event_name) X(mpv_free) X(mpv_create) X(mpv_initialize)               \
    X(mpv_terminate_destroy) X(mpv_set_option_string) X(mpv_command_async) X(mpv_set_property_async)        \
    X(mpv_get_property) X(mpv_get_property_async) X(mpv_get_property_string) X(mpv_observe_property)        \
    X(mpv_request_log_messages)                                                                             \
    X(mpv_wait_event) X(mpv_set_wakeup_callback) X(mpv_free_node_contents) X(mpv_render_context_create)     \
    X(mpv_render_context_set_update_callback) X(mpv_render_context_update) X(mpv_render_context_render)     \
    X(mpv_render_context_report_swap) X(mpv_render_context_free)

#define FIELD(name) bs_dynlib_fn name;
static struct {
    bool ok;
    MPV_FUNCS(FIELD)
} L;
/* Set (release) after the open, so a caller that sees it (acquire) sees
 * the table; before that, callers go through pthread_once. */
static atomic_bool tried;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static atomic_bool preload_started;
static _Thread_local bool on_preload_thread;

/* Opens libmpv and finds every function; L.ok false if any is missing. */
static void open_library(void)
{
    int64_t t0 = bs_mono_ns();
    char why[256] = "";
    void *lib = bs_dynlib_open(bs_dynlib_mpv_name, why, sizeof why);
    if (!lib) {
        BS_LOG_E("mpv", "%s can't be loaded: %s", bs_dynlib_mpv_name, why);
        atomic_store_explicit(&tried, true, memory_order_release);
        return;
    }
#define FIND(name)                                                                                          \
    if (!(L.name = bs_dynlib_sym(lib, #name))) {                                                            \
        BS_LOG_E("mpv", "%s has no %s: too old", bs_dynlib_mpv_name, #name);                                \
        atomic_store_explicit(&tried, true, memory_order_release);                                          \
        return;                                                                                             \
    }
    MPV_FUNCS(FIND)
#undef FIND
    L.ok = true;
    if (on_preload_thread)
        BS_LOG_I("mpv", "%s opened ahead of the first Play in %.0f ms, off the loop thread", bs_dynlib_mpv_name,
                 (double)(bs_mono_ns() - t0) / 1e6);
    else
        BS_LOG_D("mpv", "%s loaded on first use in %.0f ms", bs_dynlib_mpv_name, (double)(bs_mono_ns() - t0) / 1e6);
    atomic_store_explicit(&tried, true, memory_order_release);
}

/* Opens it once; false if it can't be used. */
static bool load(void)
{
    if (!atomic_load_explicit(&tried, memory_order_acquire))
        pthread_once(&once, open_library);
    return L.ok;
}

static void *preload_thread(void *arg)
{
    (void)arg;
    on_preload_thread = true;
    pthread_once(&once, open_library);
    return NULL;
}

void bs_mpv_lazy_preload(void)
{
    if (atomic_exchange(&preload_started, true) || atomic_load_explicit(&tried, memory_order_acquire))
        return;
    pthread_t thread;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&thread, &attr, preload_thread, NULL);
    pthread_attr_destroy(&attr);
    if (rc != 0)
        BS_LOG_D("mpv", "can't start a thread to open %s ahead of the first Play (%s): Play opens it", bs_dynlib_mpv_name,
                 strerror(rc));
}

bool bs_mpv_lazy_tried(void) { return atomic_load_explicit(&tried, memory_order_acquire); }

/* The function, typed; only called once load() succeeded. */
#define FN(name) ((__typeof__(&name))L.name)

mpv_handle *mpv_create(void) { return load() ? FN(mpv_create)() : NULL; }

/* The rest: mpv_create succeeded first, so the library is there. Without
 * a handle there is nothing to call them on; the guards only keep a stray
 * call from jumping to NULL. */
unsigned long mpv_client_api_version(void) { return load() ? FN(mpv_client_api_version)() : 0; }
const char *mpv_error_string(int error) { return load() ? FN(mpv_error_string)(error) : "libmpv isn't loaded"; }
const char *mpv_event_name(mpv_event_id event) { return load() ? FN(mpv_event_name)(event) : "?"; }
void mpv_free(void *data)
{
    if (data && load())
        FN(mpv_free)(data);
}
int mpv_initialize(mpv_handle *ctx) { return load() ? FN(mpv_initialize)(ctx) : MPV_ERROR_UNINITIALIZED; }
void mpv_terminate_destroy(mpv_handle *ctx)
{
    if (load())
        FN(mpv_terminate_destroy)(ctx);
}
int mpv_set_option_string(mpv_handle *ctx, const char *name, const char *data)
{
    return load() ? FN(mpv_set_option_string)(ctx, name, data) : MPV_ERROR_UNINITIALIZED;
}
int mpv_command_async(mpv_handle *ctx, uint64_t reply_userdata, const char **args)
{
    return load() ? FN(mpv_command_async)(ctx, reply_userdata, args) : MPV_ERROR_UNINITIALIZED;
}
int mpv_set_property_async(mpv_handle *ctx, uint64_t reply_userdata, const char *name, mpv_format format, void *data)
{
    return load() ? FN(mpv_set_property_async)(ctx, reply_userdata, name, format, data) : MPV_ERROR_UNINITIALIZED;
}
int mpv_get_property(mpv_handle *ctx, const char *name, mpv_format format, void *data)
{
    return load() ? FN(mpv_get_property)(ctx, name, format, data) : MPV_ERROR_UNINITIALIZED;
}
int mpv_get_property_async(mpv_handle *ctx, uint64_t reply_userdata, const char *name, mpv_format format)
{
    return load() ? FN(mpv_get_property_async)(ctx, reply_userdata, name, format) : MPV_ERROR_UNINITIALIZED;
}
char *mpv_get_property_string(mpv_handle *ctx, const char *name)
{
    return load() ? FN(mpv_get_property_string)(ctx, name) : NULL;
}
int mpv_observe_property(mpv_handle *mpv, uint64_t reply_userdata, const char *name, mpv_format format)
{
    return load() ? FN(mpv_observe_property)(mpv, reply_userdata, name, format) : MPV_ERROR_UNINITIALIZED;
}
int mpv_request_log_messages(mpv_handle *ctx, const char *min_level)
{
    return load() ? FN(mpv_request_log_messages)(ctx, min_level) : MPV_ERROR_UNINITIALIZED;
}
mpv_event *mpv_wait_event(mpv_handle *ctx, double timeout)
{
    return load() ? FN(mpv_wait_event)(ctx, timeout) : NULL;
}
void mpv_set_wakeup_callback(mpv_handle *ctx, void (*cb)(void *d), void *d)
{
    if (load())
        FN(mpv_set_wakeup_callback)(ctx, cb, d);
}
void mpv_free_node_contents(mpv_node *node)
{
    if (load())
        FN(mpv_free_node_contents)(node);
}
int mpv_render_context_create(mpv_render_context **res, mpv_handle *mpv, mpv_render_param *params)
{
    return load() ? FN(mpv_render_context_create)(res, mpv, params) : MPV_ERROR_UNINITIALIZED;
}
void mpv_render_context_set_update_callback(mpv_render_context *ctx, mpv_render_update_fn callback,
                                            void *callback_ctx)
{
    if (load())
        FN(mpv_render_context_set_update_callback)(ctx, callback, callback_ctx);
}
uint64_t mpv_render_context_update(mpv_render_context *ctx) { return load() ? FN(mpv_render_context_update)(ctx) : 0; }
int mpv_render_context_render(mpv_render_context *ctx, mpv_render_param *params)
{
    return load() ? FN(mpv_render_context_render)(ctx, params) : MPV_ERROR_UNINITIALIZED;
}
void mpv_render_context_report_swap(mpv_render_context *ctx)
{
    if (load())
        FN(mpv_render_context_report_swap)(ctx);
}
void mpv_render_context_free(mpv_render_context *ctx)
{
    if (load())
        FN(mpv_render_context_free)(ctx);
}
