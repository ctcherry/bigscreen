/* The real Artwork port; see artwork.h. */
#include "platform/artwork.h"

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "osfile/osfile.h"
#include "platform/art_codec.h"
#include "platform/art_image.h"
#include "platform/art_io.h"
#include "platform/art_store.h"
#include "platform/art_titlecard.h"
#include "platform/net_curl.h"
#include "platform/platform.h"

/* `path` as a person reads it, for the log. Free it. */
static char *shown_path(const char *path) { return bs_path_display(bs_host_fs()->path_style, path); }

#define MAX_FETCHES 4            /* downloads out at once */
#define FETCH_TIMEOUT_MS 60000
#define JPEG_QUALITY 88
#define BACKDROP_DIM 0.62f       /* fanart backdrop, before the left/bottom gradient */
#define FALLBACK_DIM 0.45f       /* the blurred poster is darker still */
#define FALLBACK_BLUR 6          /* box radius at 480x270, three passes */
#define MAX_EARLY 64             /* handles hurried before they were asked for */
/* An original larger than this fails like a bad download (the catalog's
 * replies may be 256 MB; a poster is about 1 MB, a large fanart PNG ten). */
#define IMAGE_MAX_BODY (32u << 20)

/* ---- Names ---------------------------------------------------------------------- */

/* The variants a job makes. Returns how many. */
static int variants_for(bs_artwork_role role, bool fallback, bs_art_variant out[2])
{
    switch (role) {
    case BS_ARTWORK_POSTER:
    case BS_ARTWORK_TITLE_CARD:
        out[0] = BS_ART_CARD;
        out[1] = BS_ART_BACKDROP;
        return fallback ? 2 : 1;
    case BS_ARTWORK_FANART:
        out[0] = BS_ART_BACKDROP;
        out[1] = BS_ART_LANDSCAPE;
        return 2;
    case BS_ARTWORK_CLEARLOGO:
        out[0] = BS_ART_LOGO;
        return 1;
    }
    return 0;
}

/* ---- A set of handles (those queued or in progress) ---------------------------- */

#define SET_BUCKETS 4096

struct op;

typedef struct set_node {
    char *key;
    struct op *job; /* the jobs map's value (else NULL) */
    struct set_node *next;
} set_node;

typedef struct name_set {
    set_node *buckets[SET_BUCKETS];
} name_set;

static unsigned set_hash(const char *s)
{
    unsigned h = 2166136261u;
    for (; *s; s++)
        h = (h ^ (unsigned char)*s) * 16777619u;
    return h % SET_BUCKETS;
}

/* Adds `key`; false if it was there already. */
static bool set_add(name_set *set, const char *key)
{
    set_node **b = &set->buckets[set_hash(key)];
    for (set_node *n = *b; n; n = n->next)
        if (strcmp(n->key, key) == 0)
            return false;
    set_node *n = bs_xmalloc(sizeof *n);
    n->key = bs_xstrdup(key);
    n->job = NULL;
    n->next = *b;
    *b = n;
    return true;
}

static set_node *set_find(const name_set *set, const char *key)
{
    for (set_node *n = set->buckets[set_hash(key)]; n; n = n->next)
        if (strcmp(n->key, key) == 0)
            return n;
    return NULL;
}

static void set_remove(name_set *set, const char *key)
{
    for (set_node **p = &set->buckets[set_hash(key)]; *p; p = &(*p)->next) {
        if (strcmp((*p)->key, key) == 0) {
            set_node *n = *p;
            *p = n->next;
            free(n->key);
            free(n);
            return;
        }
    }
}

static void set_clear(name_set *set)
{
    for (size_t i = 0; i < SET_BUCKETS; i++) {
        for (set_node *n = set->buckets[i], *next; n; n = next) {
            next = n->next;
            free(n->key);
            free(n);
        }
        set->buckets[i] = NULL;
    }
}

/* ---- Work items ------------------------------------------------------------------ */

typedef enum op_kind { OP_SCAN, OP_REQUEST, OP_DECODE, OP_FORGET, OP_SWEEP } op_kind;

typedef struct op {
    op_kind kind;
    bs_artwork *art;
    char *handle;
    bs_artwork_role role;
    char *url, *api_key, *title;
    int year;
    bool fallback;
    bool urgent; /* hurried: ahead of the rest in its queue */
    bool remake; /* OP_REQUEST: a variant on file won't decode; its files go first */
    char *body; /* OP_DECODE: the original */
    size_t body_len;
    name_set *keep; /* OP_SWEEP: the keys to keep */
    struct op *next;
} op;

typedef struct opq {
    op *head, *tail;
} opq;

static void push(opq *q, op *o)
{
    o->next = NULL;
    if (q->tail)
        q->tail->next = o;
    else
        q->head = o;
    q->tail = o;
}

/* Puts an urgent op after the urgent ones already at the front (so hurried
 * ops keep the order they were hurried in) and before everything else. */
static void push_urgent(opq *q, op *o)
{
    o->urgent = true;
    op **at = &q->head;
    while (*at && (*at)->urgent)
        at = &(*at)->next;
    o->next = *at;
    *at = o;
    if (!o->next)
        q->tail = o;
}

/* Moves the request (not a forget) for `handle` in `q` to the urgent ones
 * at the front, unless it's there already. False if it isn't in `q`. */
static bool hurry_in(opq *q, const char *handle)
{
    op *prev = NULL;
    for (op *o = q->head; o; prev = o, o = o->next) {
        if (o->kind == OP_FORGET || o->kind == OP_SCAN || o->kind == OP_SWEEP || strcmp(o->handle, handle) != 0)
            continue;
        if (o->urgent)
            return true;
        if (prev)
            prev->next = o->next;
        else
            q->head = o->next;
        if (q->tail == o)
            q->tail = prev;
        o->next = NULL;
        push_urgent(q, o);
        return true;
    }
    return false;
}

static op *pop(opq *q)
{
    op *o = q->head;
    if (o) {
        q->head = o->next;
        if (!q->head)
            q->tail = NULL;
        o->next = NULL;
    }
    return o;
}

static void op_free(op *o)
{
    if (!o)
        return;
    free(o->handle);
    free(o->url);
    free(o->api_key);
    free(o->title);
    free(o->body);
    if (o->keep) {
        set_clear(o->keep);
        free(o->keep);
    }
    free(o);
}

static void free_queue(opq *q)
{
    for (op *o; (o = pop(q));)
        op_free(o);
}

static void jobs_clear(name_set *jobs)
{
    for (size_t i = 0; i < SET_BUCKETS; i++)
        for (set_node *n = jobs->buckets[i]; n; n = n->next) {
            op_free(n->job);
            n->job = NULL;
        }
    set_clear(jobs);
}

struct bs_artwork {
    bs_artwork_port port;
    char *dir;
    bs_art_store *store;
    bool own_store; /* opened here (no store in the options) */
    char *font;
    pthread_mutex_t lock;
    pthread_cond_t work; /* workers wait on it */
    pthread_cond_t idle; /* bs_artwork_wait_idle waits on it */
    opq decode, requests, fetch_wait;
    /* Originals waiting in `decode` (PL-1): no download starts while they
     * are BS_ART_DECODE_WAIT_MAX or BS_ART_DECODE_WAIT_BYTES. */
    size_t decode_n, decode_bytes;
    int in_flight;       /* downloads out */
    int busy;            /* items a worker is on */
    int decoding;        /* decodes a worker is on */
    bool paused, stop;
    name_set active;       /* handles queued or in progress */
    /* Each handle's last request, as asked (OP_REQUEST ops, never queued),
     * so a variant on file that won't decode can be made again in this run
     * (bs_artwork_remake); dropped by a forget. */
    name_set jobs;         /* handle -> op * (set_node.job) */
    name_set remade;       /* handles remade this run: once each */
    /* Handles hurried while not waiting in a queue (not asked for yet, or
     * between queues): the next request or download of one is urgent.
     * char *, oldest first, at most MAX_EARLY. */
    bs_ptr_list early;
    bs_artwork_fetch_fn fetch; /* NULL = bs_net_submit */
    void *fetch_ctx;
    bs_ptr_list ready;   /* char *, finished handles not yet drained */
    void (*wake)(void);
    pthread_t *threads;
    int thread_count;
    /* For the log. */
    size_t made, failed;
    bool worked_since_log;
    size_t converted;       /* .card.jpg -> .card2.jpg since the last idle log */
    int64_t convert_ms;     /* their time, summed over the workers */
};

static bool is_idle(const bs_artwork *a)
{
    return !a->decode.head && !a->requests.head && !a->busy && !a->in_flight && (!a->fetch_wait.head || a->paused);
}

/* Takes the downloads that may start now (under the lock); the caller
 * submits them after unlocking, since a submit may call back at once.
 * None once stopping: each download cancelled at shutdown would otherwise
 * start the next one waiting (finding XC-3). None while the originals
 * waiting to be decoded are at their limit (PL-1): downloads finish faster
 * than two workers decode, so they would otherwise all wait in memory; a
 * worker taking a decode lets the next one start. */
static op *take_fetches(bs_artwork *a)
{
    opq out = {0};
    while (!a->stop && !a->paused && a->in_flight < MAX_FETCHES && a->fetch_wait.head &&
           a->decode_n < BS_ART_DECODE_WAIT_MAX && a->decode_bytes < BS_ART_DECODE_WAIT_BYTES) {
        push(&out, pop(&a->fetch_wait));
        a->in_flight++;
    }
    return out.head;
}

static void on_fetched(void *ctx, bs_http_response *response);

static void submit_fetches(op *o)
{
    for (op *next; o; o = next) {
        next = o->next;
        o->next = NULL;
        const bs_http_request request = {
            .url = o->url, .api_key = o->api_key, .timeout_ms = FETCH_TIMEOUT_MS, .max_body = IMAGE_MAX_BODY};
        if (o->art->fetch)
            o->art->fetch(o->art->fetch_ctx, &request, on_fetched, o);
        else
            bs_net_submit(&request, "image/*", on_fetched, o);
    }
}

/* Under the lock: takes `handle` off the early list; true if it was on it. */
static bool take_early(bs_artwork *a, const char *handle)
{
    for (size_t i = 0; i < a->early.count; i++) {
        if (strcmp(a->early.items[i], handle) == 0) {
            free(a->early.items[i]);
            memmove(&a->early.items[i], &a->early.items[i + 1], (a->early.count - i - 1) * sizeof *a->early.items);
            a->early.count--;
            return true;
        }
    }
    return false;
}

/* A handle is done (written or not). */
static void finish(bs_artwork *a, const char *handle, bool wrote)
{
    pthread_mutex_lock(&a->lock);
    set_remove(&a->active, handle);
    take_early(a, handle);
    if (wrote) {
        bs_ptr_list_push(&a->ready, bs_xstrdup(handle));
        a->made++;
    }
    a->worked_since_log = true;
    void (*wake)(void) = a->wake;
    pthread_cond_broadcast(&a->work); /* so an idle worker can notice */
    pthread_mutex_unlock(&a->lock);
    if (wrote && wake)
        wake();
}

static void fail(bs_artwork *a, const char *handle)
{
    pthread_mutex_lock(&a->lock);
    a->failed++;
    pthread_mutex_unlock(&a->lock);
    finish(a, handle, false);
}

/* On the network thread. */
static void on_fetched(void *ctx, bs_http_response *response)
{
    op *o = ctx;
    bs_artwork *a = o->art;
    bool ok = response->outcome == BS_HTTP_OK && response->status == 200 && response->body_len > 0;
    bool cancelled = response->outcome == BS_HTTP_FAILED && response->error && strcmp(response->error, "cancelled") == 0;
    if (!ok && !cancelled) {
        if (response->outcome == BS_HTTP_OK)
            BS_LOG_W("artwork", "couldn't fetch %s: HTTP %ld", o->handle, response->status);
        else
            BS_LOG_W("artwork", "couldn't fetch %s: %s", o->handle, response->error ? response->error : "failed");
    }
    pthread_mutex_lock(&a->lock);
    a->in_flight--;
    /* Stopping: the workers are gone or going, so nothing would decode it
     * (finding PL-4). */
    bool stopping = a->stop;
    if (ok && !stopping) {
        o->kind = OP_DECODE;
        o->body = response->body;
        o->body_len = response->body_len;
        response->body = NULL;
        /* Hurried while it was downloading: decode it first. */
        if (o->urgent || take_early(a, o->handle))
            push_urgent(&a->decode, o);
        else
            push(&a->decode, o);
        a->decode_n++;
        a->decode_bytes += o->body_len;
        o = NULL;
    }
    op *more = take_fetches(a);
    pthread_cond_broadcast(&a->work);
    pthread_mutex_unlock(&a->lock);
    bs_http_response_clear(response);
    if (o) {
        if (cancelled || stopping)
            finish(a, o->handle, false);
        else
            fail(a, o->handle);
        op_free(o);
    }
    submit_fetches(more);
}

/* ---- Making the variants ------------------------------------------------------ */

/* Encoded once, then put in the store (the file, and a one-file store's
 * copy). */
static bool write_variant(bs_artwork *a, const char *handle, bs_art_variant v, const bs_image *img)
{
    char key[BS_ART_KEY_MAX];
    bs_art_key(handle, key);
    unsigned char *data = NULL;
    size_t len = 0;
    char *error = NULL;
    bool ok = v == BS_ART_LOGO ? bs_image_encode_png(img, &data, &len, &error)
                               : bs_image_encode_jpeg(img, JPEG_QUALITY, &data, &len, &error);
    if (ok) {
        free(error);
        ok = bs_art_store_put(a->store, key, v, data, len, img->w, img->h, &error);
    }
    if (!ok) {
        char *path = bs_art_key_path(a->dir, key, v);
        char *shown = shown_path(path);
        BS_LOG_W("artwork", "couldn't write %s: %s", shown, error ? error : "failed");
        free(shown);
        free(path);
    }
    free(error);
    free(data);
    return ok;
}

static bool write_fallback_backdrop(bs_artwork *a, const char *handle, const bs_image *poster)
{
    bs_image small = bs_image_cover(poster, BS_ART_FALLBACK_W / 2, BS_ART_FALLBACK_H / 2);
    bs_image_blur(&small, FALLBACK_BLUR);
    bs_image big = bs_image_resize(&small, BS_ART_FALLBACK_W, BS_ART_FALLBACK_H);
    bs_image_bake_backdrop(&big, FALLBACK_DIM);
    bool ok = write_variant(a, handle, BS_ART_BACKDROP, &big);
    bs_image_free(&small);
    bs_image_free(&big);
    return ok;
}

static bool make_poster(bs_artwork *a, const op *o, const bs_image *img)
{
    bs_image card = bs_image_cover(img, BS_ART_POSTER_W, BS_ART_POSTER_H);
    bool ok = write_variant(a, o->handle, BS_ART_CARD, &card);
    if (ok && o->fallback)
        ok = write_fallback_backdrop(a, o->handle, img);
    bs_image_free(&card);
    return ok;
}

static bool make_fanart(bs_artwork *a, const op *o, const bs_image *img)
{
    /* The backdrop: 16:9, at most 1920x1080, never upscaled. */
    int w = img->w < BS_ART_BACKDROP_W ? img->w : BS_ART_BACKDROP_W, h = w * 9 / 16;
    if (h > img->h) {
        h = img->h;
        w = h * 16 / 9;
    }
    bs_image backdrop = bs_image_cover(img, w < 16 ? 16 : w, h < 9 ? 9 : h);
    bs_image_bake_backdrop(&backdrop, BACKDROP_DIM);
    bool ok = write_variant(a, o->handle, BS_ART_BACKDROP, &backdrop);
    bs_image_free(&backdrop);
    if (ok) {
        bs_image card = bs_image_cover(img, BS_ART_LANDSCAPE_W, BS_ART_LANDSCAPE_H);
        bs_image_bake_foot(&card, BS_ART_LANDSCAPE_FOOT);
        ok = write_variant(a, o->handle, BS_ART_LANDSCAPE, &card);
        bs_image_free(&card);
    }
    return ok;
}

/* A fanart card made before the foot shade was baked (.card.jpg): baked
 * from that file into .card2.jpg, which replaces it, with no download.
 * False if there is none, or it can't be read. */
static bool convert_landscape(bs_artwork *a, const op *o)
{
    const bs_clock_port *clock = bs_host_clock();
    int64_t t0 = clock->monotonic_ms(clock->self);
    char key[BS_ART_KEY_MAX];
    bs_art_key(o->handle, key);
    uint64_t ns[BS_ART_IO_STAGES] = {0}; /* ticket 37: each step timed */
    uint64_t s0 = bs_art_io_now();
    const bs_art_variant backdrop = BS_ART_BACKDROP;
    bool ok = false;
    bs_art_store_have(a->store, key, &backdrop, 1, &ok);
    ns[BS_ART_IO_STAT] = bs_art_io_now() - s0;
    bs_image card = {0};
    char *error = NULL;
    bs_image_want want = {.ns = ns}; /* full size, timed */
    unsigned char *bytes = NULL;
    size_t len = 0;
    bool read = ok && bs_art_store_get(a->store, NULL, key, BS_ART_CARD, &bytes, &len, ns) == 0 &&
                bs_image_decode_as(bytes, len, &want, &card, &error);
    free(bytes);
    ok = read && card.w == BS_ART_LANDSCAPE_W && card.h == BS_ART_LANDSCAPE_H;
    if (ok) {
        uint64_t b0 = bs_art_io_now();
        bs_image_bake_foot(&card, BS_ART_LANDSCAPE_FOOT);
        ok = write_variant(a, o->handle, BS_ART_LANDSCAPE, &card);
        ns[BS_ART_IO_OTHER] = bs_art_io_now() - b0;
    }
    if (read) { /* a conversion that read its file (most fanart has none to convert) */
        int slot = bs_art_io_begin(BS_ART_IO_CONVERT);
        for (int st = BS_ART_IO_STAT; st <= BS_ART_IO_OTHER; st++)
            if (st != BS_ART_IO_OTHER || ns[st])
                bs_art_io_add(slot, (bs_art_io_stage)st, ns[st]);
    }
    if (ok) {
        bs_art_store_remove(a->store, key, BS_ART_CARD);
        int64_t ms = clock->monotonic_ms(clock->self) - t0;
        pthread_mutex_lock(&a->lock);
        a->converted++;
        a->convert_ms += ms;
        pthread_mutex_unlock(&a->lock);
    }
    bs_image_free(&card);
    free(error);
    return ok;
}

static bool make_logo(bs_artwork *a, const op *o, const bs_image *img)
{
    int w, h;
    bs_image_fit_size(img->w, img->h, BS_ART_LOGO_W, BS_ART_LOGO_H, &w, &h);
    bs_image logo = w == img->w && h == img->h ? (bs_image){0} : bs_image_resize(img, w, h);
    bool ok = write_variant(a, o->handle, BS_ART_LOGO, logo.px ? &logo : img);
    bs_image_free(&logo);
    return ok;
}

static void do_decode(bs_artwork *a, op *o)
{
    int min_w = 0, min_h = 0;
    if (o->role == BS_ARTWORK_POSTER)
        min_w = BS_ART_POSTER_W, min_h = BS_ART_POSTER_H;
    else if (o->role == BS_ARTWORK_FANART)
        min_w = BS_ART_BACKDROP_W, min_h = BS_ART_BACKDROP_H;
    bs_image img;
    char *error = NULL;
    if (!bs_image_decode((const unsigned char *)o->body, o->body_len, min_w, min_h, &img, &error)) {
        BS_LOG_W("artwork", "couldn't decode %s: %s", o->handle, error);
        free(error);
        fail(a, o->handle);
        return;
    }
    free(o->body);
    o->body = NULL;
    bool ok = o->role == BS_ARTWORK_FANART      ? make_fanart(a, o, &img)
              : o->role == BS_ARTWORK_CLEARLOGO ? make_logo(a, o, &img)
                                                : make_poster(a, o, &img);
    bs_image_free(&img);
    if (ok)
        finish(a, o->handle, true);
    else
        fail(a, o->handle);
}

static bool have_all(bs_artwork *a, const op *o)
{
    bs_art_variant v[2];
    int n = variants_for(o->role, o->fallback, v);
    char key[BS_ART_KEY_MAX];
    bs_art_key(o->handle, key);
    bool have[2] = {false, false};
    /* Ticket 37: the size checks timed, one record a request (with a
     * one-file store, its index lookup). */
    uint64_t t0 = bs_art_io_now();
    bs_art_store_have(a->store, key, v, n, have);
    bs_art_io_add(bs_art_io_begin(BS_ART_IO_CHECK), BS_ART_IO_STAT, bs_art_io_now() - t0);
    bool all = true;
    for (int i = 0; i < n; i++)
        all = all && have[i];
    return all;
}

static void remove_variants(bs_artwork *a, const char *key);

/* Returns true if the op was handed on (to the download queue). */
static bool do_request(bs_artwork *a, op *o)
{
    if (o->remake) {
        /* A variant on file won't decode: every variant goes, and the job
         * runs as on a cold cache. */
        char key[BS_ART_KEY_MAX];
        bs_art_key(o->handle, key);
        remove_variants(a, key);
    }
    if (have_all(a, o)) {
        finish(a, o->handle, false);
        return false;
    }
    if (o->role == BS_ARTWORK_FANART && convert_landscape(a, o)) {
        finish(a, o->handle, true);
        return false;
    }
    if (o->role == BS_ARTWORK_TITLE_CARD) {
        bs_image card = bs_title_card(a->font, o->title, o->year, BS_ART_POSTER_W, BS_ART_POSTER_H);
        bool ok = make_poster(a, o, &card);
        bs_image_free(&card);
        if (ok)
            finish(a, o->handle, true);
        else
            fail(a, o->handle);
        return false;
    }
    pthread_mutex_lock(&a->lock);
    if (a->stop) {
        /* Stopped during the cache check: no download from here on
         * (finding PL-4). */
        pthread_mutex_unlock(&a->lock);
        return false;
    }
    if (o->urgent || take_early(a, o->handle))
        push_urgent(&a->fetch_wait, o);
    else
        push(&a->fetch_wait, o);
    op *now = take_fetches(a);
    pthread_mutex_unlock(&a->lock);
    submit_fetches(now);
    return true;
}

/* Deletes a variant; 1 if it was there. */
static size_t remove_one(bs_artwork *a, const char *key, bs_art_variant v)
{
    int err = bs_art_store_remove(a->store, key, v);
    if (err && err != ENOENT) {
        char *path = bs_art_key_path(a->dir, key, v);
        char *shown = shown_path(path);
        BS_LOG_W("artwork", "couldn't delete %s: %s", shown, strerror(err));
        free(shown);
        free(path);
    }
    return !err;
}

static void remove_variants(bs_artwork *a, const char *key)
{
    for (int v = 0; v < BS_ART_VARIANT_COUNT; v++)
        remove_one(a, key, (bs_art_variant)v);
}

static void do_forget(bs_artwork *a, const op *o)
{
    char key[BS_ART_KEY_MAX];
    bs_art_key(o->handle, key);
    remove_variants(a, key);
    pthread_mutex_lock(&a->lock);
    a->worked_since_log = true;
    pthread_mutex_unlock(&a->lock);
}

/* PL-8: every file in the art folder whose key the catalog doesn't name
 * goes (a forget overtaken by a download in progress, or lost at exit).
 * Temporary files and the one-file stores' own files don't parse as
 * variants, so they stay. */
static void do_sweep(bs_artwork *a, const op *o)
{
    bs_osfile_entry *list = NULL;
    size_t count = 0;
    int err = bs_osfile_list_files(a->dir, &list, &count);
    if (err) {
        char *shown = shown_path(a->dir);
        BS_LOG_W("artwork", "can't list %s (%s); no sweep this run", shown, strerror(err));
        free(shown);
        return;
    }
    size_t removed = 0;
    for (size_t i = 0; i < count; i++) {
        char key[BS_ART_KEY_MAX];
        bs_art_variant v;
        if (bs_art_parse_name(list[i].name, key, &v) && !set_find(o->keep, key))
            removed += remove_one(a, key, v);
    }
    bs_osfile_list_free(list, count);
    if (removed)
        BS_LOG_I("artwork", "deleted %zu cached image%s no Title names any more", removed, removed == 1 ? "" : "s");
    pthread_mutex_lock(&a->lock);
    a->worked_since_log = true;
    pthread_mutex_unlock(&a->lock);
}

/* At start, as the art folder's owner: the temp files a killed write left
 * (DC-16). An image being written meanwhile is far younger than the
 * cut-off. */
static void sweep_temps(bs_artwork *a)
{
    size_t swept = 0;
    if (bs_osfile_sweep_temps(a->dir, BS_OSFILE_TEMP_STALE_S, &swept) == 0 && swept)
        BS_LOG_I("artwork", "deleted %zu temp file%s a killed write left", swept, swept == 1 ? "" : "s");
}

static void log_cache(bs_artwork *a, const char *when)
{
    /* Conversions since the last log: one line a burst, not one a file. */
    pthread_mutex_lock(&a->lock);
    size_t converted = a->converted;
    int64_t convert_ms = a->convert_ms;
    a->converted = 0;
    a->convert_ms = 0;
    pthread_mutex_unlock(&a->lock);
    if (converted)
        BS_LOG_I("artwork", "baked the foot shade into %zu fanart card%s (.card.jpg to .card2.jpg) in %lld ms of "
                            "worker time; poster cards stay .card.jpg",
                 converted, converted == 1 ? "" : "s", (long long)convert_ms);
    size_t files = 0;
    long long bytes = 0;
    if (bs_art_store_usage(a->store, &files, &bytes) != 0)
        return;
    pthread_mutex_lock(&a->lock);
    size_t made = a->made, failed = a->failed;
    pthread_mutex_unlock(&a->lock);
    if (strcmp(when, "start") == 0) {
        char *shown = shown_path(a->dir);
        BS_LOG_I("artwork", "cache %s: %zu files, %.1f MB", shown, files, bytes / 1048576.0);
        free(shown);
    } else
        BS_LOG_I("artwork", "%zu images made, %zu failed so far; cache now %zu files, %.1f MB", made, failed, files,
                 bytes / 1048576.0);
    bs_art_store_idle(a->store); /* a one-file store's line and upkeep */
}

static void *worker_main(void *arg)
{
    bs_artwork *a = arg;
    pthread_mutex_lock(&a->lock);
    while (!a->stop) {
        /* Hurried requests first: downloads finish faster than they
         * decode, so with decodes first a later sync's art (even the art
         * on screen) waits for every download of the one before. Then
         * decodes (their downloads are done; finishing them frees the
         * memory), then the rest. */
        op *o = a->requests.head && a->requests.head->urgent ? pop(&a->requests) : NULL;
        /* While downloads are paused for playback, one worker decodes at
         * a time: what is left to decode doesn't take both cores from the
         * film starting. */
        op *more = NULL;
        if (!o && (!a->paused || !a->decoding) && (o = pop(&a->decode))) {
            a->decode_n--;
            a->decode_bytes -= o->body_len;
            a->decoding++;
            more = take_fetches(a); /* room for the next download (PL-1) */
        }
        if (!o)
            o = pop(&a->requests);
        if (!o) {
            if (is_idle(a)) {
                pthread_cond_broadcast(&a->idle);
                if (a->worked_since_log) {
                    a->worked_since_log = false;
                    a->busy++;
                    pthread_mutex_unlock(&a->lock);
                    log_cache(a, "idle");
                    pthread_mutex_lock(&a->lock);
                    a->busy--;
                    continue;
                }
            }
            pthread_cond_wait(&a->work, &a->lock);
            continue;
        }
        a->busy++;
        pthread_mutex_unlock(&a->lock);
        submit_fetches(more);
        bool kept = false, decoded = o->kind == OP_DECODE;
        switch (o->kind) {
        case OP_SCAN:
            sweep_temps(a);
            log_cache(a, "start");
            break;
        case OP_REQUEST: kept = do_request(a, o); break;
        case OP_DECODE: do_decode(a, o); break;
        case OP_FORGET: do_forget(a, o); break;
        case OP_SWEEP: do_sweep(a, o); break;
        }
        if (!kept)
            op_free(o);
        pthread_mutex_lock(&a->lock);
        a->busy--;
        if (decoded) {
            a->decoding--;
            pthread_cond_broadcast(&a->work); /* paused: the next decode may start */
        }
    }
    pthread_mutex_unlock(&a->lock);
    return NULL;
}

/* ---- The port --------------------------------------------------------------------- */

static op *request_op(bs_artwork *a, const bs_artwork_job *job)
{
    op *o = bs_xcalloc(1, sizeof *o);
    *o = (op){
        .kind = OP_REQUEST,
        .art = a,
        .handle = bs_xstrdup(job->handle),
        .role = job->role,
        .url = job->url ? bs_xstrdup(job->url) : NULL,
        .api_key = job->api_key ? bs_xstrdup(job->api_key) : NULL,
        .title = job->title ? bs_xstrdup(job->title) : NULL,
        .year = job->year,
        .fallback = job->backdrop_fallback,
    };
    return o;
}

static op *copy_request(const op *o)
{
    return request_op(o->art, &(bs_artwork_job){.handle = o->handle,
                                                .role = o->role,
                                                .url = o->url,
                                                .api_key = o->api_key,
                                                .title = o->title,
                                                .year = o->year,
                                                .backdrop_fallback = o->fallback});
}

static void port_request(void *self, const bs_artwork_job *job)
{
    bs_artwork *a = self;
    if (!job->handle || (!job->url && job->role != BS_ARTWORK_TITLE_CARD))
        return;
    pthread_mutex_lock(&a->lock);
    set_add(&a->jobs, job->handle); /* the last one asked, for bs_artwork_remake */
    set_node *kept = set_find(&a->jobs, job->handle); /* just added: found */
    if (kept) {
        op_free(kept->job);
        kept->job = request_op(a, job);
    }
    if (set_add(&a->active, job->handle)) {
        op *o = request_op(a, job);
        if (take_early(a, job->handle))
            push_urgent(&a->requests, o);
        else
            push(&a->requests, o);
        pthread_cond_signal(&a->work);
    }
    pthread_mutex_unlock(&a->lock);
}

void bs_artwork_hurry(bs_artwork *a, const char *handle)
{
    if (!a || !handle)
        return;
    pthread_mutex_lock(&a->lock);
    if (!hurry_in(&a->decode, handle) && !hurry_in(&a->fetch_wait, handle) && !hurry_in(&a->requests, handle)) {
        /* Not asked for yet, or on a worker between the queues, or
         * downloading or decoding already (finish takes it off again). */
        bool listed = false;
        for (size_t i = 0; i < a->early.count && !listed; i++)
            listed = strcmp(a->early.items[i], handle) == 0;
        if (!listed) {
            if (a->early.count == MAX_EARLY)
                take_early(a, a->early.items[0]);
            bs_ptr_list_push(&a->early, bs_xstrdup(handle));
        }
    }
    pthread_mutex_unlock(&a->lock);
}

void bs_artwork_remake(bs_artwork *a, const char *handle)
{
    if (!a || !handle)
        return;
    pthread_mutex_lock(&a->lock);
    set_node *job = set_find(&a->jobs, handle);
    /* Not asked for this run (the sync hasn't run, or it was forgotten),
     * or queued or in progress already: nothing now (the renderer asks
     * again a second later). Made again once a run, so a variant that
     * keeps failing can't loop. */
    if (job && !a->stop && !set_find(&a->active, handle) && set_add(&a->remade, handle)) {
        set_add(&a->active, handle);
        op *o = copy_request(job->job);
        o->remake = true;
        push_urgent(&a->requests, o);
        pthread_cond_signal(&a->work);
        BS_LOG_I("artwork", "a cached image of %s won't decode; making it again", handle);
    }
    pthread_mutex_unlock(&a->lock);
}

static void port_keep_only(void *self, const char *const *handles, size_t count)
{
    bs_artwork *a = self;
    if (!count) /* never: an empty catalog sweeps nothing */
        return;
    op *o = bs_xcalloc(1, sizeof *o);
    *o = (op){.kind = OP_SWEEP, .art = a, .keep = bs_xcalloc(1, sizeof *o->keep)};
    for (size_t i = 0; i < count; i++) {
        char key[BS_ART_KEY_MAX];
        bs_art_key(handles[i], key);
        set_add(o->keep, key);
    }
    pthread_mutex_lock(&a->lock);
    push(&a->requests, o); /* behind the sync's requests */
    pthread_cond_signal(&a->work);
    pthread_mutex_unlock(&a->lock);
}

static void port_forget(void *self, const char *handle)
{
    bs_artwork *a = self;
    op *o = bs_xcalloc(1, sizeof *o);
    *o = (op){.kind = OP_FORGET, .art = a, .handle = bs_xstrdup(handle)};
    pthread_mutex_lock(&a->lock);
    set_node *job = set_find(&a->jobs, handle);
    if (job) {
        op_free(job->job);
        job->job = NULL;
        set_remove(&a->jobs, handle);
    }
    push(&a->requests, o);
    pthread_cond_signal(&a->work);
    pthread_mutex_unlock(&a->lock);
}

static void port_set_paused(void *self, bool paused)
{
    bs_artwork *a = self;
    pthread_mutex_lock(&a->lock);
    a->paused = paused;
    op *now = take_fetches(a);
    pthread_cond_broadcast(&a->work);
    pthread_mutex_unlock(&a->lock);
    submit_fetches(now);
    BS_LOG_D("artwork", "downloads %s", paused ? "paused" : "resumed");
}

bs_artwork *bs_artwork_create(const bs_artwork_options *opt)
{
    const bs_fs_port *fs = bs_host_fs();
    int err = fs->make_dirs(fs->self, opt->art_dir, 0700);
    if (err) {
        char *shown = shown_path(opt->art_dir);
        BS_LOG_W("artwork", "can't create %s (%s); no art this time", shown, strerror(err));
        free(shown);
        return NULL;
    }
    bs_artwork *a = bs_xcalloc(1, sizeof *a);
    a->port = (bs_artwork_port){
        .self = a,
        .request = port_request,
        .forget = port_forget,
        .set_paused = port_set_paused,
        .keep_only = port_keep_only};
    a->dir = bs_xstrdup(opt->art_dir);
    a->store = opt->store;
    if (!a->store) {
        a->store = bs_art_store_open(&(bs_art_store_options){.art_dir = opt->art_dir});
        a->own_store = true;
    }
    a->font = opt->font_path ? bs_xstrdup(opt->font_path) : NULL;
    a->fetch = opt->fetch;
    a->fetch_ctx = opt->fetch_ctx;
    pthread_mutex_init(&a->lock, NULL);
    pthread_cond_init(&a->work, NULL);
    pthread_cond_init(&a->idle, NULL);
    op *scan = bs_xcalloc(1, sizeof *scan);
    scan->kind = OP_SCAN;
    push(&a->requests, scan);
    int n = opt->workers > 0 ? opt->workers : 2;
    a->threads = bs_xcalloc((size_t)n, sizeof *a->threads);
    for (int i = 0; i < n; i++)
        if (pthread_create(&a->threads[a->thread_count], NULL, worker_main, a) == 0)
            a->thread_count++;
    if (!a->thread_count) {
        BS_LOG_E("artwork", "couldn't start the artwork workers; no art this time");
        bs_artwork_destroy(a);
        return NULL;
    }
    return a;
}

void bs_artwork_destroy(bs_artwork *a)
{
    if (!a)
        return;
    /* Stopping first, so no download starts from here on (take_fetches),
     * and the workers end; then the network thread, whose cancelled
     * downloads call back into us. The workers go before it, so none can
     * submit a download it took before the stop after the network thread
     * has gone (which would start it again, calling back into a freed
     * pipeline). */
    pthread_mutex_lock(&a->lock);
    a->stop = true;
    pthread_cond_broadcast(&a->work);
    pthread_mutex_unlock(&a->lock);
    for (int i = 0; i < a->thread_count; i++)
        pthread_join(a->threads[i], NULL);
    bs_net_shutdown();
    free(a->threads);
    free_queue(&a->decode);
    free_queue(&a->requests);
    free_queue(&a->fetch_wait);
    set_clear(&a->active);
    jobs_clear(&a->jobs);
    set_clear(&a->remade);
    bs_ptr_list_clear(&a->early, free);
    bs_ptr_list_clear(&a->ready, free);
    pthread_mutex_destroy(&a->lock);
    pthread_cond_destroy(&a->work);
    pthread_cond_destroy(&a->idle);
    bs_title_card_shutdown();
    if (a->own_store)
        bs_art_store_close(a->store);
    free(a->dir);
    free(a->font);
    free(a);
}

const bs_artwork_port *bs_artwork_port_of(bs_artwork *a) { return &a->port; }

void bs_artwork_set_wake(bs_artwork *a, void (*wake)(void))
{
    pthread_mutex_lock(&a->lock);
    a->wake = wake;
    pthread_mutex_unlock(&a->lock);
}

size_t bs_artwork_drain_ready(bs_artwork *a, void (*fn)(void *ctx, const char *handle), void *ctx)
{
    pthread_mutex_lock(&a->lock);
    bs_ptr_list ready = a->ready;
    a->ready = (bs_ptr_list){0};
    pthread_mutex_unlock(&a->lock);
    for (size_t i = 0; i < ready.count; i++)
        fn(ctx, ready.items[i]);
    size_t n = ready.count;
    bs_ptr_list_clear(&ready, free);
    return n;
}

bool bs_artwork_busy(bs_artwork *a, size_t *made)
{
    pthread_mutex_lock(&a->lock);
    bool busy = !is_idle(a);
    if (made)
        *made = a->made;
    pthread_mutex_unlock(&a->lock);
    return busy;
}

void bs_artwork_wait_idle(bs_artwork *a)
{
    pthread_mutex_lock(&a->lock);
    while (!is_idle(a) && !a->stop)
        pthread_cond_wait(&a->idle, &a->lock);
    pthread_mutex_unlock(&a->lock);
}
