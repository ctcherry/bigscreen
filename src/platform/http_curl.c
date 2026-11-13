/* The Catalog Source HTTP port over libcurl; see http_curl.h. */
#include "platform/http_curl.h"

#include <curl/curl.h>
#include <pthread.h>
#include <stdlib.h>

#include "core/util.h"
#include "platform/net_curl.h"

typedef struct answer {
    uint64_t id;
    bs_http_response response;
    struct answer *next;
} answer;

static struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    answer *head, *tail; /* finished, not yet drained */
    size_t in_flight;
    void (*wake)(void);
    /* bs_curl_http_begin_turn: what this loop turn's drains may still
     * deliver. Unlimited until a turn begins (the headless paths). */
    bool limited;
    size_t budget;
} H = {.lock = PTHREAD_MUTEX_INITIALIZER, .changed = PTHREAD_COND_INITIALIZER};

static void http_get(void *self, const bs_http_request *req, bs_http_response *out)
{
    (void)self;
    bs_net_get(req, "application/json", out);
}

/* On the network thread. */
static void on_done(void *ctx, bs_http_response *response)
{
    answer *a = ctx;
    a->response = *response;
    pthread_mutex_lock(&H.lock);
    if (H.tail)
        H.tail->next = a;
    else
        H.head = a;
    H.tail = a;
    H.in_flight--;
    void (*wake)(void) = H.wake;
    pthread_cond_broadcast(&H.changed);
    pthread_mutex_unlock(&H.lock);
    if (wake)
        wake();
}

static void http_start(void *self, const bs_http_request *req, uint64_t id)
{
    (void)self;
    answer *a = bs_xcalloc(1, sizeof *a);
    a->id = id;
    pthread_mutex_lock(&H.lock);
    H.in_flight++;
    pthread_mutex_unlock(&H.lock);
    bs_net_submit(req, "application/json", on_done, a);
}

static const bs_http_port curl_http = {.self = NULL, .get = http_get, .start = http_start};

const bs_http_port *bs_curl_http(void) { return &curl_http; }

void bs_curl_http_set_wake(void (*wake)(void))
{
    pthread_mutex_lock(&H.lock);
    H.wake = wake;
    pthread_mutex_unlock(&H.lock);
}

bool bs_curl_http_begin_turn(size_t max)
{
    pthread_mutex_lock(&H.lock);
    H.limited = true;
    H.budget = max;
    bool waiting = H.head != NULL;
    pthread_mutex_unlock(&H.lock);
    return waiting;
}

size_t bs_curl_http_drain(void (*deliver)(void *ctx, uint64_t id, bs_http_response *response), void *ctx)
{
    /* Take the oldest answers the turn's budget allows; the rest wait for
     * the next turn (whose begin wakes the loop again). */
    pthread_mutex_lock(&H.lock);
    answer *a = H.head, *last = NULL;
    size_t n = 0;
    for (answer *t = H.head; t && (!H.limited || n < H.budget); t = t->next) {
        last = t;
        n++;
    }
    if (last) {
        H.head = last->next;
        if (!H.head)
            H.tail = NULL;
        last->next = NULL;
    } else {
        a = NULL;
    }
    if (H.limited)
        H.budget -= n;
    pthread_mutex_unlock(&H.lock);
    while (a) {
        answer *next = a->next;
        deliver(ctx, a->id, &a->response);
        bs_http_response_clear(&a->response);
        free(a);
        a = next;
    }
    return n;
}

void bs_curl_http_wait(void)
{
    pthread_mutex_lock(&H.lock);
    while (!H.head && H.in_flight)
        pthread_cond_wait(&H.changed, &H.lock);
    pthread_mutex_unlock(&H.lock);
}

void bs_curl_http_cleanup(void)
{
    bs_net_shutdown_final(); /* a later submit is cancelled, never starts it again */
    /* Answers nobody drained (the window closed first). */
    pthread_mutex_lock(&H.lock);
    answer *a = H.head;
    H.head = H.tail = NULL;
    H.wake = NULL;
    H.limited = false;
    pthread_mutex_unlock(&H.lock);
    while (a) {
        answer *next = a->next;
        bs_http_response_clear(&a->response);
        free(a);
        a = next;
    }
    curl_global_cleanup();
}
