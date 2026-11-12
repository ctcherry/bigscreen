/* The Artwork Pipeline's queue (ticket 29): art the renderer is waiting
 * for jumps the queue. Drives the real Artwork port (platform/artwork.h)
 * with its own download function, which records the order downloads start
 * in and holds each until the test answers it: 404 (nothing decoded or
 * written) or a tiny PNG. At most 4 downloads run at once, so after a
 * sync on a cold cache hundreds wait behind them; and downloads finish
 * faster than the workers decode them, so the workers always have
 * decoding to do. */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../test.h"
#include "core/util.h"
#include "platform/art_codec.h"
#include "platform/art_store.h"
#include "platform/artwork.h"
#include "osfile/osfile.h"
#include "osfile_test_os.h"

#define JOBS 12

/* ---- The download function and the wake ------------------------------------- */

typedef struct fetch_call {
    char *url;
    void (*done)(void *ctx, bs_http_response *response);
    void *ctx;
    bool answered;
    int seq; /* when it started, counted with the wakes */
} fetch_call;

static struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    fetch_call calls[64];
    size_t count;
    int seq;           /* events so far: downloads started, handles made */
    int first_made;    /* seq of the first handle made (the wake); -1 = none */
    bool blocking;     /* a download of ".../block" holds the worker that starts it */
    bool blocked, released;
} F = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, {{0}}, 0, 0, -1, false, false, false};

static bool ends_with(const char *s, const char *tail)
{
    size_t n = strlen(s), m = strlen(tail);
    return n >= m && strcmp(s + n - m, tail) == 0;
}

static void fake_fetch(void *ctx, const bs_http_request *request, void (*done)(void *, bs_http_response *),
                       void *done_ctx)
{
    (void)ctx;
    pthread_mutex_lock(&F.lock);
    if (F.count < sizeof F.calls / sizeof F.calls[0])
        F.calls[F.count++] = (fetch_call){bs_xstrdup(request->url), done, done_ctx, false, F.seq++};
    pthread_cond_broadcast(&F.changed);
    if (F.blocking && ends_with(request->url, "/block")) {
        /* Started from the worker that checked the cache: it waits here. */
        F.blocked = true;
        pthread_cond_broadcast(&F.changed);
        while (!F.released)
            pthread_cond_wait(&F.changed, &F.lock);
    }
    pthread_mutex_unlock(&F.lock);
}

static void on_made(void)
{
    pthread_mutex_lock(&F.lock);
    if (F.first_made < 0)
        F.first_made = F.seq;
    F.seq++;
    pthread_cond_broadcast(&F.changed);
    pthread_mutex_unlock(&F.lock);
}

/* Waits (up to 5 s) until `n` downloads have started; how many have. */
static size_t wait_started(size_t n)
{
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += 5;
    pthread_mutex_lock(&F.lock);
    while (F.count < n && pthread_cond_timedwait(&F.changed, &F.lock, &until) != ETIMEDOUT)
        ;
    size_t got = F.count;
    pthread_mutex_unlock(&F.lock);
    return got;
}

/* Waits (up to 5 s) for the worker to block, or for something to be made. */
static bool wait_for(bool *flag_or_null, int *made_or_null)
{
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += 5;
    pthread_mutex_lock(&F.lock);
    while (!(flag_or_null ? *flag_or_null : *made_or_null >= 0) &&
           pthread_cond_timedwait(&F.changed, &F.lock, &until) != ETIMEDOUT)
        ;
    bool ok = flag_or_null ? *flag_or_null : *made_or_null >= 0;
    pthread_mutex_unlock(&F.lock);
    return ok;
}

/* The i-th download started: which job (its URL's number), or -1. */
static int started(size_t i)
{
    pthread_mutex_lock(&F.lock);
    int job = i < F.count ? atoi(strrchr(F.calls[i].url, '/') + 1) : -1;
    pthread_mutex_unlock(&F.lock);
    return job;
}

/* When the download whose URL ends with `tail` started (seq), or -1. */
static int started_at(const char *tail)
{
    int seq = -1;
    pthread_mutex_lock(&F.lock);
    for (size_t i = 0; i < F.count && seq < 0; i++)
        if (ends_with(F.calls[i].url, tail))
            seq = F.calls[i].seq;
    pthread_mutex_unlock(&F.lock);
    return seq;
}

/* Answers the i-th download (on this thread, as the network thread would):
 * with `body` (malloc'd, handed over) a 200, else a 404. The next waiting
 * download starts. */
static void answer_with(size_t i, char *body, size_t len)
{
    pthread_mutex_lock(&F.lock);
    fetch_call c = i < F.count ? F.calls[i] : (fetch_call){0};
    bool ok = i < F.count && !c.answered;
    if (ok)
        F.calls[i].answered = true;
    pthread_mutex_unlock(&F.lock);
    if (!ok) {
        free(body);
        return;
    }
    bs_http_response r = {.outcome = BS_HTTP_OK, .status = body ? 200 : 404, .body = body, .body_len = len};
    c.done(c.ctx, &r);
}

static void answer(size_t i) { answer_with(i, NULL, 0); }

/* Answers every download until `total` have run. */
static void answer_all(size_t total)
{
    for (size_t i = 0; i < total; i++) {
        wait_started(i + 1);
        answer(i);
    }
}

static void reset_fetches(void)
{
    pthread_mutex_lock(&F.lock);
    for (size_t i = 0; i < F.count; i++)
        free(F.calls[i].url);
    F.count = 0;
    F.seq = 0;
    F.first_made = -1;
    F.blocking = F.blocked = F.released = false;
    pthread_mutex_unlock(&F.lock);
}

/* A tiny PNG, as a download's body (malloc'd). */
static char *tiny_png(const char *dir, size_t *len)
{
    char *path = bs_xasprintf("%s/tiny.png", dir);
    bs_image img = bs_image_new(64, 24, 4);
    memset(img.px, 200, (size_t)64 * 24 * 4);
    char *error = NULL;
    CHECK(bs_image_write_png(path, &img, &error));
    free(error);
    bs_image_free(&img);
    char *body = NULL;
    *len = 0;
    FILE *f = fopen(path, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        body = bs_xmalloc((size_t)n + 1);
        *len = fread(body, 1, (size_t)n, f);
        fclose(f);
    }
    unlink(path);
    free(path);
    return body;
}

/* ---- The pipeline ----------------------------------------------------------------- */

static char *art_dir;
static bs_art_store_kind store_kind; /* the art store the pipeline is given (ticket 37b) */
static bs_art_store *store;          /* NULL: the pipeline opens the files itself */

/* One worker, so the queue order is exactly the order asked (two workers
 * checking the cache at once can swap neighbours). */
static bs_artwork *start(void)
{
    reset_fetches();
    art_dir = osfile_test_temp_dir(); /* per OS: $TMPDIR or /tmp, or Windows' temp folder */
    store = store_kind == BS_ART_STORE_FILES
                ? NULL
                : bs_art_store_open(&(bs_art_store_options){.art_dir = art_dir, .kind = store_kind});
    bs_artwork *art = bs_artwork_create(
        &(bs_artwork_options){.art_dir = art_dir, .workers = 1, .fetch = fake_fetch, .store = store});
    bs_artwork_set_wake(art, on_made);
    return art;
}

static void stop_after(bs_artwork *art, size_t downloads)
{
    answer_all(downloads);
    bs_artwork_wait_idle(art);
    bs_artwork_destroy(art);
    bs_art_store_close(store);
    store = NULL;
    osfile_test_remove_dir(art_dir);
    free(art_dir);
}

static void stop(bs_artwork *art) { stop_after(art, JOBS); }

static char *handle_of(int job) { return bs_xasprintf("sonarr:%d:clearlogo:1", job); }

static void hurry(bs_artwork *art, int job)
{
    char *h = handle_of(job);
    bs_artwork_hurry(art, h);
    free(h);
}

/* Asks for job's clearlogo from ".../<tail>". */
static void request_one(bs_artwork *art, int job, const char *tail)
{
    const bs_artwork_port *port = bs_artwork_port_of(art);
    char *h = handle_of(job), *url = bs_xasprintf("http://sonarr.test/MediaCover/%s", tail);
    port->request(port->self, &(bs_artwork_job){.handle = h, .role = BS_ARTWORK_CLEARLOGO, .url = url});
    free(h);
    free(url);
}

/* Asks for jobs 1..JOBS' art, in order, as a sync does. */
static void request_all(bs_artwork *art)
{
    for (int job = 1; job <= JOBS; job++) {
        char tail[16];
        snprintf(tail, sizeof tail, "%d", job);
        request_one(art, job, tail);
    }
}

/* Every job checked against the cache and waiting for a download
 * (downloads are paused, as during playback). */
static void queue_all_paused(bs_artwork *art)
{
    const bs_artwork_port *port = bs_artwork_port_of(art);
    port->set_paused(port->self, true);
    request_all(art);
    bs_artwork_wait_idle(art);
    CHECK_INT(wait_started(0), 0);
}

static void resume(bs_artwork *art)
{
    const bs_artwork_port *port = bs_artwork_port_of(art);
    port->set_paused(port->self, false);
}

/* ---- Tests ------------------------------------------------------------------------ */

static void test_without_a_hurry_downloads_start_in_the_order_asked(void)
{
    bs_artwork *art = start();
    CHECK(art != NULL);
    queue_all_paused(art);
    resume(art);
    CHECK_INT(wait_started(4), 4);
    for (size_t i = 0; i < 4; i++)
        CHECK_INT(started(i), (int)i + 1);
    stop(art);
}

static void test_the_handle_on_screen_is_downloaded_first(void)
{
    bs_artwork *art = start();
    queue_all_paused(art);
    hurry(art, JOBS); /* asked for last, on screen now */
    resume(art);
    CHECK_INT(wait_started(4), 4);
    CHECK_INT(started(0), JOBS);
    CHECK_INT(started(1), 1);
    CHECK_INT(started(2), 2);
    CHECK_INT(started(3), 3);
    stop(art);
}

static void test_a_handle_hurried_while_downloads_run_is_next(void)
{
    bs_artwork *art = start();
    queue_all_paused(art);
    resume(art);
    CHECK_INT(wait_started(4), 4); /* 1-4 out */
    hurry(art, 9);
    hurry(art, 7); /* hurried ones keep their order */
    hurry(art, 9); /* again: no change */
    answer(0);
    CHECK_INT(wait_started(5), 5);
    CHECK_INT(started(4), 9);
    answer(1);
    CHECK_INT(wait_started(6), 6);
    CHECK_INT(started(5), 7);
    answer(2);
    CHECK_INT(wait_started(7), 7);
    CHECK_INT(started(6), 5); /* then the rest in order */
    stop(art);
}

static void test_a_handle_hurried_before_the_sync_asks_for_it_is_urgent_when_it_comes(void)
{
    bs_artwork *art = start();
    hurry(art, 11); /* on screen from catalog.db before the sync has run */
    queue_all_paused(art);
    resume(art);
    CHECK_INT(wait_started(4), 4);
    CHECK_INT(started(0), 11);
    CHECK_INT(started(1), 1);
    stop(art);
}

static void test_hurrying_a_handle_nobody_asks_for_changes_nothing(void)
{
    bs_artwork *art = start();
    for (int i = 0; i < 100; i++) /* more than it remembers */
        hurry(art, 1000 + i);
    queue_all_paused(art);
    resume(art);
    CHECK_INT(wait_started(4), 4);
    for (size_t i = 0; i < 4; i++)
        CHECK_INT(started(i), (int)i + 1);
    stop(art);
}

/* The second sync's art (Radarr's after Sonarr's, say) waits for a worker
 * to check the cache, and the workers are busy decoding the first sync's
 * downloads. A hurried request is checked, and its download started,
 * before those decodes. */
static void test_a_hurried_request_comes_before_downloads_waiting_to_decode(void)
{
    bs_artwork *art = start();
    pthread_mutex_lock(&F.lock);
    F.blocking = true;
    pthread_mutex_unlock(&F.lock);
    request_one(art, 1, "1");
    request_one(art, 2, "2");
    request_one(art, 3, "3");
    CHECK_INT(wait_started(3), 3);
    request_one(art, 4, "block"); /* the one worker waits in its download */
    CHECK(wait_for(&F.blocked, NULL));
    size_t len = 0;
    for (size_t i = 0; i < 3; i++) { /* three originals wait to be decoded */
        char *png = tiny_png(art_dir, &len);
        answer_with(i, png, len);
    }
    request_one(art, 5, "5"); /* the next sync */
    request_one(art, 6, "6");
    hurry(art, 6); /* on screen */
    pthread_mutex_lock(&F.lock);
    F.released = true;
    pthread_cond_broadcast(&F.changed);
    pthread_mutex_unlock(&F.lock);
    CHECK(wait_for(NULL, &F.first_made));
    CHECK_INT(wait_started(6), 6);
    int hurried = started_at("/6");
    pthread_mutex_lock(&F.lock);
    int made = F.first_made;
    pthread_mutex_unlock(&F.lock);
    CHECK(hurried >= 0 && hurried < made);
    for (size_t i = 3; i < 6; i++)
        answer(i);
    stop_after(art, 0);
}

/* ---- The baked landscape card (.card2.jpg) ------------------------------------ */

static void write_solid_jpeg(bs_art_variant v, const char *handle, int w, int h)
{
    bs_image img = bs_image_new(w, h, 3);
    memset(img.px, 200, (size_t)w * h * 3);
    char *path = bs_art_variant_path(art_dir, handle, v), *error = NULL;
    CHECK(bs_image_write_jpeg(path, &img, 90, &error));
    free(error);
    free(path);
    bs_image_free(&img);
}

static bool exists(bs_art_variant v, const char *handle)
{
    char *path = bs_art_variant_path(art_dir, handle, v);
    long long size = 0;
    bool there = bs_osfile_size(path, &size) == 0 && size > 0;
    free(path);
    return there;
}

/* A cache from before the foot shade was baked: the fanart's 800x450
 * .card.jpg becomes .card2.jpg, shaded toward the foot, with no download. */
static void test_an_old_landscape_card_is_baked_without_a_download(void)
{
    bs_artwork *art = start();
    const char *h = "radarr:2:fanart:6";
    write_solid_jpeg(BS_ART_CARD, h, BS_ART_LANDSCAPE_W, BS_ART_LANDSCAPE_H);
    write_solid_jpeg(BS_ART_BACKDROP, h, 320, 180);
    const bs_artwork_port *port = bs_artwork_port_of(art);
    port->request(port->self,
                  &(bs_artwork_job){.handle = h, .role = BS_ARTWORK_FANART, .url = "http://radarr.test/fanart.jpg"});
    bs_artwork_wait_idle(art);
    CHECK_INT(wait_started(0), 0);
    CHECK(exists(BS_ART_LANDSCAPE, h));
    CHECK(!exists(BS_ART_CARD, h));
    bs_image card = {0};
    char *path = bs_art_variant_path(art_dir, h, BS_ART_LANDSCAPE), *error = NULL;
    CHECK(bs_image_load(path, 0, 0, &card, &error));
    if (card.px) {
        CHECK_INT(card.w, BS_ART_LANDSCAPE_W);
        int top = card.px[0], foot = card.px[((size_t)(card.h - 1) * card.w) * card.channels];
        CHECK(top >= 195);
        CHECK(foot >= 52 && foot <= 62); /* 200 * (1 - 0.72) */
    }
    bs_image_free(&card);
    free(error);
    free(path);
    if (store) { /* the one-file store has the new card and not the old */
        bs_art_store_wait_import(store);
        char key[BS_ART_KEY_MAX];
        bs_art_key(h, key);
        bs_art_store_stats before, after;
        bs_art_store_read_stats(store, &before);
        unsigned char *bytes = NULL;
        size_t len = 0;
        CHECK_INT(bs_art_store_get(store, NULL, key, BS_ART_LANDSCAPE, &bytes, &len, NULL), 0);
        free(bytes);
        bs_art_store_read_stats(store, &after);
        CHECK_INT(after.hits, before.hits + 1);
        CHECK_INT(bs_art_store_get(store, NULL, key, BS_ART_CARD, &bytes, &len, NULL), ENOENT);
        free(bytes);
    }
    stop_after(art, 0);
}

int main(void)
{
    RUN(test_without_a_hurry_downloads_start_in_the_order_asked);
    RUN(test_the_handle_on_screen_is_downloaded_first);
    RUN(test_a_handle_hurried_while_downloads_run_is_next);
    RUN(test_a_handle_hurried_before_the_sync_asks_for_it_is_urgent_when_it_comes);
    RUN(test_hurrying_a_handle_nobody_asks_for_changes_nothing);
    RUN(test_a_hurried_request_comes_before_downloads_waiting_to_decode);
    RUN(test_an_old_landscape_card_is_baked_without_a_download);
    /* The same through the SQLite store: the pipeline's checks, its read
     * of the old card and its writes go through the seam. */
    store_kind = BS_ART_STORE_SQLITE;
    RUN(test_the_handle_on_screen_is_downloaded_first);
    RUN(test_an_old_landscape_card_is_baked_without_a_download);
    reset_fetches();
    return test_report();
}
