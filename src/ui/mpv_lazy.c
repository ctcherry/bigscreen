/*
 * libmpv's API, loaded on first use (O14). bigscreen doesn't link libmpv:
 * these are the mpv_* functions player_mpv.c calls, each forwarding to the
 * library, which the first call opens (dynlib.h). A launch then never loads
 * libmpv (on Linux ~200 libraries, ~60 ms of the dynamic loader; on
 * Windows the 120 MB libmpv-2.dll, which Defender scans on load).
 *
 * The first call is mpv_create, on the loop thread, in start_mpv; every
 * other call comes after it, so the table below is filled before anything
 * else reads it. If the library can't be opened, mpv_create returns NULL
 * and Play fails as it would on a broken libmpv (the log says why).
 */
#include <mpv/client.h>
#include <mpv/render.h>
#include <stdbool.h>

#include "core/log.h"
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
    bool tried, ok;
    MPV_FUNCS(FIELD)
} L;

/* Opens libmpv and finds every function, once; false if any is missing. */
static bool load(void)
{
    if (L.tried)
        return L.ok;
    L.tried = true;
    char why[256] = "";
    void *lib = bs_dynlib_open(bs_dynlib_mpv_name, why, sizeof why);
    if (!lib) {
        BS_LOG_E("mpv", "%s can't be loaded: %s", bs_dynlib_mpv_name, why);
        return false;
    }
#define FIND(name)                                                                                          \
    if (!(L.name = bs_dynlib_sym(lib, #name))) {                                                            \
        BS_LOG_E("mpv", "%s has no %s: too old", bs_dynlib_mpv_name, #name);                                \
        return false;                                                                                       \
    }
    MPV_FUNCS(FIND)
#undef FIND
    BS_LOG_D("mpv", "%s loaded on first use", bs_dynlib_mpv_name);
    L.ok = true;
    return true;
}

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
