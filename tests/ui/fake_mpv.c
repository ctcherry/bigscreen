/* The scripted fake libmpv; see fake_mpv.h. */
#include "fake_mpv.h"

#include "ui/mpv_lazy.h"

#include "osfile/mono.h"

#include <SDL3/SDL.h>
#include <mpv/render.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

fake_mpv_state fake_mpv = {.now_ns = FAKE_MPV_START_NS};

/* mpv_lazy.h, which this file stands in for with mpv_lazy.c: counted. */
void bs_mpv_lazy_preload(void) { fake_mpv.preloads++; }
bool bs_mpv_lazy_tried(void) { return fake_mpv.preloads > 0 || fake_mpv.creates > 0; }

/* ---- Events and nodes ----------------------------------------------------- */

typedef struct fake_event {
    mpv_event ev;
    mpv_event_start_file start;
    mpv_event_end_file end;
    mpv_event_command cmd;
    mpv_event_property prop;
    mpv_event_log_message log;
    double d;
    int64_t i;
    int flag;
    char *str;   /* the property's string value (prop.data points at this pointer) */
    char *name;  /* the property's name */
    char *prefix, *text;
    mpv_node node; /* a map: the command's result, audio-out-params, a cache state */
} fake_event;

struct mpv_handle {
    int id;
    bool destroyed;
    fake_event **queue;
    size_t count, cap, head;
    fake_event *current; /* the last one mpv_wait_event returned */
    struct {
        char name[64];
        uint64_t reply;
    } observed[32];
    size_t observed_count;
    struct mpv_handle *next;
};

struct mpv_render_context {
    struct mpv_render_context *next;
    bool freed;
};

static struct mpv_handle *handles;           /* newest first */
static struct mpv_render_context *contexts;  /* every one made, freed at reset */
static fake_event none_event = {.ev = {.event_id = MPV_EVENT_NONE}};

static struct {
    char name[64];
    char *value;
} props[64];
static size_t prop_count;

static char *str_copy(const char *s) { return s ? strcpy(malloc(strlen(s) + 1), s) : NULL; }

static void free_node(mpv_node *n)
{
    if ((n->format == MPV_FORMAT_NODE_MAP || n->format == MPV_FORMAT_NODE_ARRAY) && n->u.list) {
        for (int i = 0; i < n->u.list->num; i++) {
            free_node(&n->u.list->values[i]);
            if (n->u.list->keys)
                free(n->u.list->keys[i]);
        }
        free(n->u.list->values);
        free(n->u.list->keys);
        free(n->u.list);
    } else if (n->format == MPV_FORMAT_STRING) {
        free(n->u.string);
    }
    n->format = MPV_FORMAT_NONE;
}

/* A map with `count` keys; each value is set by the caller. */
static mpv_node_list *new_map(mpv_node *n, int count)
{
    n->format = MPV_FORMAT_NODE_MAP;
    n->u.list = calloc(1, sizeof *n->u.list);
    n->u.list->num = count;
    n->u.list->values = calloc((size_t)count, sizeof(mpv_node));
    n->u.list->keys = calloc((size_t)count, sizeof(char *));
    return n->u.list;
}

static void map_int(mpv_node_list *l, int i, const char *key, int64_t v)
{
    l->keys[i] = str_copy(key);
    l->values[i] = (mpv_node){.format = MPV_FORMAT_INT64, .u.int64 = v};
}

static void map_str(mpv_node_list *l, int i, const char *key, const char *v)
{
    l->keys[i] = str_copy(key);
    l->values[i] = (mpv_node){.format = MPV_FORMAT_STRING, .u.string = str_copy(v)};
}

static void free_event(fake_event *e)
{
    if (!e || e == &none_event)
        return;
    free(e->str);
    free(e->name);
    free(e->prefix);
    free(e->text);
    free_node(&e->node);
    free(e);
}

static void free_handle(struct mpv_handle *h)
{
    for (size_t i = h->head; i < h->count; i++)
        free_event(h->queue[i]);
    free(h->queue);
    free_event(h->current);
    free(h);
}

void fake_mpv_reset(void)
{
    while (handles) {
        struct mpv_handle *next = handles->next;
        free_handle(handles);
        handles = next;
    }
    while (contexts) {
        struct mpv_render_context *next = contexts->next;
        free(contexts);
        contexts = next;
    }
    for (size_t i = 0; i < prop_count; i++)
        free(props[i].value);
    prop_count = 0;
    memset(&fake_mpv, 0, sizeof fake_mpv);
    fake_mpv.now_ns = FAKE_MPV_START_NS;
}

void fake_mpv_core_hung(bool hung) { fake_mpv.hung = hung; }
void fake_mpv_advance_ms(int64_t ms) { fake_mpv.now_ns += ms * 1000000; }

void fake_mpv_set_property(const char *name, const char *value)
{
    for (size_t i = 0; i < prop_count; i++) {
        if (strcmp(props[i].name, name) == 0) {
            free(props[i].value);
            props[i].value = str_copy(value);
            return;
        }
    }
    if (prop_count < sizeof props / sizeof props[0]) {
        snprintf(props[prop_count].name, sizeof props[prop_count].name, "%s", name);
        props[prop_count++].value = str_copy(value);
    }
}

/* A property's value: true when known (*value may still be NULL: set unavailable). */
static bool prop_value(const char *name, const char **value)
{
    for (size_t i = 0; i < prop_count; i++) {
        if (strcmp(props[i].name, name) == 0) {
            *value = props[i].value;
            return true;
        }
    }
    *value = NULL;
    return false;
}

static fake_event *push(mpv_event_id id)
{
    struct mpv_handle *h = handles;
    if (!h) {
        fprintf(stderr, "fake_mpv: an event pushed with no handle\n");
        abort();
    }
    fake_event *e = calloc(1, sizeof *e);
    e->ev.event_id = id;
    if (h->count == h->cap) {
        h->cap = h->cap ? h->cap * 2 : 16;
        h->queue = realloc(h->queue, h->cap * sizeof *h->queue);
    }
    h->queue[h->count++] = e;
    return e;
}

void fake_mpv_push_start_file(int64_t entry)
{
    fake_event *e = push(MPV_EVENT_START_FILE);
    e->start.playlist_entry_id = entry;
    e->ev.data = &e->start;
}

void fake_mpv_push_end_file(int64_t entry, mpv_end_file_reason reason, int error)
{
    fake_event *e = push(MPV_EVENT_END_FILE);
    e->end = (mpv_event_end_file){.reason = reason, .error = error, .playlist_entry_id = entry};
    e->ev.data = &e->end;
}

void fake_mpv_push_command_reply(uint64_t reply, int error, int64_t entry)
{
    fake_event *e = push(MPV_EVENT_COMMAND_REPLY);
    e->ev.reply_userdata = reply;
    e->ev.error = error;
    if (entry > 0)
        map_int(new_map(&e->node, 1), 0, "playlist_entry_id", entry);
    e->cmd.result = e->node;
    e->ev.data = &e->cmd;
}

void fake_mpv_push_set_reply(uint64_t reply, int error)
{
    fake_event *e = push(MPV_EVENT_SET_PROPERTY_REPLY);
    e->ev.reply_userdata = reply;
    e->ev.error = error;
}

void fake_mpv_push_playback_restart(void) { push(MPV_EVENT_PLAYBACK_RESTART); }
void fake_mpv_push_shutdown(void) { push(MPV_EVENT_SHUTDOWN); }

void fake_mpv_push_log(const char *prefix, mpv_log_level level, const char *text)
{
    fake_event *e = push(MPV_EVENT_LOG_MESSAGE);
    e->prefix = str_copy(prefix);
    e->text = str_copy(text);
    e->log = (mpv_event_log_message){.prefix = e->prefix, .level = "info", .text = e->text, .log_level = level};
    e->ev.data = &e->log;
}

static uint64_t observed_reply(const char *name)
{
    struct mpv_handle *h = handles;
    for (size_t i = 0; h && i < h->observed_count; i++)
        if (strcmp(h->observed[i].name, name) == 0)
            return h->observed[i].reply;
    fprintf(stderr, "fake_mpv: %s isn't observed\n", name);
    abort();
}

static fake_event *push_prop(const char *name, mpv_format format)
{
    fake_event *e = push(MPV_EVENT_PROPERTY_CHANGE);
    e->ev.reply_userdata = observed_reply(name);
    e->name = str_copy(name);
    e->prop = (mpv_event_property){.name = e->name, .format = format};
    e->ev.data = &e->prop;
    return e;
}

void fake_mpv_push_double(const char *name, double value)
{
    fake_event *e = push_prop(name, MPV_FORMAT_DOUBLE);
    e->d = value;
    e->prop.data = &e->d;
}

void fake_mpv_push_flag(const char *name, bool value)
{
    fake_event *e = push_prop(name, MPV_FORMAT_FLAG);
    e->flag = value;
    e->prop.data = &e->flag;
}

void fake_mpv_push_string(const char *name, const char *value)
{
    fake_event *e = push_prop(name, MPV_FORMAT_STRING);
    e->str = str_copy(value);
    e->prop.data = &e->str;
}

void fake_mpv_push_unset(const char *name) { push_prop(name, MPV_FORMAT_NONE); }

void fake_mpv_push_audio_out(int64_t samplerate, const char *channels, int64_t channel_count, const char *format)
{
    fake_event *e = push_prop("audio-out-params", MPV_FORMAT_NODE);
    mpv_node_list *l = new_map(&e->node, 4);
    map_int(l, 0, "samplerate", samplerate);
    map_str(l, 1, "channels", channels);
    map_int(l, 2, "channel-count", channel_count);
    map_str(l, 3, "format", format);
    e->prop.data = &e->node;
}

void fake_mpv_push_get_reply(uint64_t reply, const char *name, int error, const char *value)
{
    fake_event *e = push(MPV_EVENT_GET_PROPERTY_REPLY);
    e->ev.reply_userdata = reply;
    e->ev.error = error;
    e->name = str_copy(name);
    e->prop = (mpv_event_property){.name = e->name, .format = MPV_FORMAT_NONE};
    if (error >= 0 && value) {
        e->str = str_copy(value);
        e->prop.format = MPV_FORMAT_STRING;
        e->prop.data = &e->str;
    }
    e->ev.data = &e->prop;
}

void fake_mpv_push_get_number_reply(uint64_t reply, const char *name, mpv_format format, double value)
{
    fake_event *e = push(MPV_EVENT_GET_PROPERTY_REPLY);
    e->ev.reply_userdata = reply;
    e->name = str_copy(name);
    e->prop = (mpv_event_property){.name = e->name, .format = format};
    if (format == MPV_FORMAT_INT64) {
        e->i = (int64_t)value;
        e->prop.data = &e->i;
    } else {
        e->d = value;
        e->prop.data = &e->d;
    }
    e->ev.data = &e->prop;
}

void fake_mpv_push_cache_state_reply(uint64_t reply, int64_t fw_bytes, int64_t total_bytes)
{
    fake_event *e = push(MPV_EVENT_GET_PROPERTY_REPLY);
    e->ev.reply_userdata = reply;
    e->name = str_copy("demuxer-cache-state");
    mpv_node_list *l = new_map(&e->node, 2);
    map_int(l, 0, "fw-bytes", fw_bytes);
    map_int(l, 1, "total-bytes", total_bytes);
    e->prop = (mpv_event_property){.name = e->name, .format = MPV_FORMAT_NODE, .data = &e->node};
    e->ev.data = &e->prop;
}

size_t fake_mpv_queued(void) { return handles ? handles->count - handles->head : 0; }

const fake_mpv_sent *fake_mpv_find(fake_mpv_sent_kind kind, const char *name, size_t from)
{
    for (size_t i = fake_mpv.sent_count; i-- > from;)
        if (fake_mpv.sent[i].kind == kind && strcmp(fake_mpv.sent[i].name, name) == 0)
            return &fake_mpv.sent[i];
    return NULL;
}

size_t fake_mpv_count(fake_mpv_sent_kind kind, const char *name, size_t from)
{
    size_t n = 0;
    for (size_t i = from; i < fake_mpv.sent_count; i++)
        n += fake_mpv.sent[i].kind == kind && strcmp(fake_mpv.sent[i].name, name) == 0;
    return n;
}

size_t fake_mpv_reads_of(const char *name)
{
    size_t n = 0;
    for (size_t i = 0; i < fake_mpv.read_count; i++)
        n += strcmp(fake_mpv.reads[i], name) == 0;
    return n;
}

static fake_mpv_sent *record(mpv_handle *h, fake_mpv_sent_kind kind, uint64_t reply, const char *name)
{
    if (fake_mpv.sent_count == FAKE_MPV_SENT) {
        fprintf(stderr, "fake_mpv: more than %d requests\n", FAKE_MPV_SENT);
        abort();
    }
    fake_mpv_sent *s = &fake_mpv.sent[fake_mpv.sent_count++];
    *s = (fake_mpv_sent){.kind = kind, .handle = h ? h->id : 0, .reply = reply};
    snprintf(s->name, sizeof s->name, "%s", name);
    return s;
}

static void sync_call(const char *name, bool read)
{
    fake_mpv.sync_calls++;
    if (fake_mpv.hung)
        fake_mpv.sync_calls_while_hung++;
    if (read && fake_mpv.read_count < FAKE_MPV_READS)
        snprintf(fake_mpv.reads[fake_mpv.read_count++], sizeof fake_mpv.reads[0], "%s", name);
}

/* ---- libmpv --------------------------------------------------------------- */

unsigned long mpv_client_api_version(void) { return MPV_CLIENT_API_VERSION; }

const char *mpv_error_string(int error)
{
    switch (error) {
    case MPV_ERROR_SUCCESS:
        return "success";
    case MPV_ERROR_PROPERTY_UNAVAILABLE:
        return "property unavailable";
    case MPV_ERROR_LOADING_FAILED:
        return "loading failed";
    case MPV_ERROR_UNKNOWN_FORMAT:
        return "unrecognized file format";
    default:
        return "error";
    }
}

const char *mpv_event_name(mpv_event_id event)
{
    switch (event) {
    case MPV_EVENT_NONE:
        return "none";
    case MPV_EVENT_SHUTDOWN:
        return "shutdown";
    case MPV_EVENT_LOG_MESSAGE:
        return "log-message";
    case MPV_EVENT_GET_PROPERTY_REPLY:
        return "get-property-reply";
    case MPV_EVENT_COMMAND_REPLY:
        return "command-reply";
    case MPV_EVENT_START_FILE:
        return "start-file";
    case MPV_EVENT_END_FILE:
        return "end-file";
    case MPV_EVENT_PLAYBACK_RESTART:
        return "playback-restart";
    case MPV_EVENT_PROPERTY_CHANGE:
        return "property-change";
    default:
        return "other";
    }
}

void mpv_free(void *data) { free(data); }

mpv_handle *mpv_create(void)
{
    struct mpv_handle *h = calloc(1, sizeof *h);
    h->id = ++fake_mpv.creates;
    h->next = handles;
    handles = h;
    fake_mpv.hung = false; /* a new core */
    return h;
}

int mpv_initialize(mpv_handle *ctx)
{
    (void)ctx;
    return 0;
}

void mpv_terminate_destroy(mpv_handle *ctx)
{
    sync_call("terminate", false);
    ctx->destroyed = true;
    fake_mpv.destroys++;
}

int mpv_set_option_string(mpv_handle *ctx, const char *name, const char *data)
{
    (void)ctx;
    sync_call(name, false);
    if (fake_mpv.option_count < FAKE_MPV_OPTIONS) {
        snprintf(fake_mpv.options[fake_mpv.option_count].name, sizeof fake_mpv.options[0].name, "%s", name);
        snprintf(fake_mpv.options[fake_mpv.option_count].value, sizeof fake_mpv.options[0].value, "%s", data);
        fake_mpv.option_count++;
    }
    return 0;
}

const char *fake_mpv_option(const char *name)
{
    for (size_t i = fake_mpv.option_count; i-- > 0;)
        if (strcmp(fake_mpv.options[i].name, name) == 0)
            return fake_mpv.options[i].value;
    return NULL;
}

int mpv_command_async(mpv_handle *ctx, uint64_t reply_userdata, const char **args)
{
    fake_mpv_sent *s = record(ctx, FAKE_MPV_COMMAND, reply_userdata, args[0]);
    size_t len = 0;
    for (size_t i = 0; args[i]; i++) {
        int n = snprintf(s->text + len, sizeof s->text - len, "%s%s", i ? " " : "", args[i]);
        if (n > 0 && (size_t)n < sizeof s->text - len)
            len += (size_t)n;
    }
    return 0;
}

int mpv_set_property_async(mpv_handle *ctx, uint64_t reply_userdata, const char *name, mpv_format format, void *data)
{
    fake_mpv_sent *s = record(ctx, FAKE_MPV_SET, reply_userdata, name);
    if (format == MPV_FORMAT_STRING)
        snprintf(s->text, sizeof s->text, "%s", *(const char **)data);
    else if (format == MPV_FORMAT_DOUBLE)
        snprintf(s->text, sizeof s->text, "%.3f", *(double *)data);
    return 0;
}

int mpv_get_property(mpv_handle *ctx, const char *name, mpv_format format, void *data)
{
    (void)ctx;
    sync_call(name, true);
    const char *v;
    bool known = prop_value(name, &v);
    if (format == MPV_FORMAT_NODE) {
        bool list = strcmp(name, "chapter-list") == 0 || strcmp(name, "track-list") == 0;
        if (!list || (known && !v))
            return MPV_ERROR_PROPERTY_UNAVAILABLE;
        mpv_node *n = data;
        n->format = MPV_FORMAT_NODE_ARRAY;
        n->u.list = calloc(1, sizeof *n->u.list);
        return 0;
    }
    if (!v)
        return MPV_ERROR_PROPERTY_UNAVAILABLE;
    if (format == MPV_FORMAT_INT64)
        *(int64_t *)data = strtoll(v, NULL, 10);
    else if (format == MPV_FORMAT_DOUBLE)
        *(double *)data = strtod(v, NULL);
    else if (format == MPV_FORMAT_FLAG)
        *(int *)data = strcmp(v, "yes") == 0;
    else if (format == MPV_FORMAT_STRING)
        *(char **)data = str_copy(v);
    else
        return MPV_ERROR_PROPERTY_FORMAT;
    return 0;
}

int mpv_get_property_async(mpv_handle *ctx, uint64_t reply_userdata, const char *name, mpv_format format)
{
    (void)format;
    record(ctx, FAKE_MPV_GET, reply_userdata, name);
    return 0;
}

char *mpv_get_property_string(mpv_handle *ctx, const char *name)
{
    (void)ctx;
    sync_call(name, true);
    const char *v;
    prop_value(name, &v);
    return str_copy(v);
}

int mpv_observe_property(mpv_handle *mpv, uint64_t reply_userdata, const char *name, mpv_format format)
{
    (void)format;
    if (mpv->observed_count < sizeof mpv->observed / sizeof mpv->observed[0]) {
        snprintf(mpv->observed[mpv->observed_count].name, sizeof mpv->observed[0].name, "%s", name);
        mpv->observed[mpv->observed_count++].reply = reply_userdata;
    }
    return 0;
}

int mpv_request_log_messages(mpv_handle *ctx, const char *min_level)
{
    (void)ctx;
    (void)min_level;
    return 0;
}

mpv_event *mpv_wait_event(mpv_handle *ctx, double timeout)
{
    free_event(ctx->current);
    ctx->current = NULL;
    if (ctx->head == ctx->count) {
        if (timeout > 0)
            fake_mpv.now_ns += (int64_t)(timeout * 1e9); /* the wait at quit: time passes */
        return &none_event.ev;
    }
    ctx->current = ctx->queue[ctx->head++];
    return &ctx->current->ev;
}

void mpv_set_wakeup_callback(mpv_handle *ctx, void (*cb)(void *d), void *d)
{
    (void)ctx;
    (void)cb;
    (void)d;
}

void mpv_free_node_contents(mpv_node *node) { free_node(node); }

int mpv_render_context_create(mpv_render_context **res, mpv_handle *mpv, mpv_render_param *params)
{
    (void)mpv;
    (void)params;
    struct mpv_render_context *c = calloc(1, sizeof *c);
    c->next = contexts;
    contexts = c;
    *res = c;
    return 0;
}

void mpv_render_context_set_update_callback(mpv_render_context *ctx, mpv_render_update_fn callback,
                                            void *callback_ctx)
{
    (void)ctx;
    (void)callback;
    (void)callback_ctx;
}

uint64_t mpv_render_context_update(mpv_render_context *ctx)
{
    (void)ctx;
    return 0;
}

int mpv_render_context_render(mpv_render_context *ctx, mpv_render_param *params)
{
    (void)ctx;
    (void)params;
    return 0;
}

void mpv_render_context_report_swap(mpv_render_context *ctx) { (void)ctx; }

void mpv_render_context_free(mpv_render_context *ctx)
{
    ctx->freed = true;
    fake_mpv.render_frees++;
}

/* ---- The clock player_mpv.c reads (osfile/mono.h), the test's own ------------ */

int64_t bs_mono_ns(void) { return fake_mpv.now_ns; }

/* ---- The SDL functions player_mpv.c calls ---------------------------------- */

SDL_PropertiesID SDL_GetWindowProperties(SDL_Window *window)
{
    (void)window;
    return 0;
}

void *SDL_GetPointerProperty(SDL_PropertiesID props_id, const char *name, void *default_value)
{
    (void)props_id;
    (void)name;
    return default_value;
}

bool SDL_GetBooleanProperty(SDL_PropertiesID props_id, const char *name, bool default_value)
{
    (void)props_id;
    if (strcmp(name, SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN) == 0)
        return fake_mpv.desktop_hdr;
    return default_value;
}

SDL_FunctionPointer SDL_GL_GetProcAddress(const char *proc)
{
    (void)proc;
    return NULL;
}
