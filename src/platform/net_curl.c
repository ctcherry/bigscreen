/* The network thread over libcurl multi; see net_curl.h. */
#include "platform/net_curl.h"

#include <curl/curl.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "compat.h"

#include "core/log.h"
#include "core/util.h"
#include "platform/net_os.h"
#include "platform/net_queue.h"

#define MAX_BODY (256 * 1024 * 1024) /* unless the request says less (an image, PL-1) */
/* At most this many requests at a time to one host: the FIFO's limit
 * (net_queue.h), and libcurl's own as a backstop. */
#define MAX_HOST_CONNECTIONS 4
#define IDLE_POLL_MS (24 * 60 * 60 * 1000) /* woken by curl_multi_wakeup long before */

static pthread_once_t global_once = PTHREAD_ONCE_INIT;

static void global_init(void) { curl_global_init(CURL_GLOBAL_DEFAULT); }

/* ---- One transfer ----------------------------------------------------------- */

typedef struct transfer {
    CURL *curl;
    struct curl_slist *headers;
    char *data;
    size_t len, cap;
    size_t max_body;
    bool too_big;
    char errbuf[CURL_ERROR_SIZE];
    bs_net_done_fn done;
    void *ctx;
    char *host;            /* the per-host limit's key (bs_net_queue_host) */
    struct transfer *next; /* in the submit queue */
} transfer;

static size_t on_data(char *ptr, size_t size, size_t nmemb, void *userdata)
{
    transfer *t = userdata;
    size_t n = size * nmemb;
    if (t->len + n + 1 > t->max_body) {
        t->too_big = true;
        return 0;
    }
    if (t->len + n + 1 > t->cap) {
        size_t cap = t->cap ? t->cap : 16384;
        while (cap < t->len + n + 1)
            cap *= 2;
        t->data = bs_xrealloc(t->data, cap);
        t->cap = cap;
    }
    memcpy(t->data + t->len, ptr, n);
    t->len += n;
    t->data[t->len] = '\0';
    return n;
}

static transfer *transfer_new(const bs_http_request *req, const char *accept)
{
    pthread_once(&global_once, global_init);
    transfer *t = bs_xcalloc(1, sizeof *t);
    t->max_body = req->max_body && req->max_body < MAX_BODY ? req->max_body : MAX_BODY;
    t->curl = curl_easy_init();
    if (!t->curl)
        return t;
    t->host = bs_net_queue_host(req->url);
    char *accept_header = bs_xasprintf("Accept: %s", accept);
    t->headers = curl_slist_append(NULL, accept_header);
    free(accept_header);
    if (req->api_key) {
        char *key_header = bs_xasprintf("X-Api-Key: %s", req->api_key);
        t->headers = curl_slist_append(t->headers, key_header);
        free(key_header);
    }
    CURL *c = t->curl;
    curl_easy_setopt(c, CURLOPT_URL, req->url);
    curl_easy_setopt(c, CURLOPT_HTTPGET, 1L);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, t->headers);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, (long)(req->timeout_ms > 0 ? req->timeout_ms : 0));
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_data);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, t);
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, t->errbuf);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "bigscreen");
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(c, CURLOPT_PRIVATE, t);
    return t;
}

static char *connect_detail(CURL *curl, CURLcode rc)
{
    if (rc == CURLE_COULDNT_RESOLVE_HOST)
        return bs_xstrdup("host not found");
    long os_errno = 0;
    curl_easy_getinfo(curl, CURLINFO_OS_ERRNO, &os_errno);
    switch (os_errno) {
    case BS_SOCKERR_CONNREFUSED: return bs_xstrdup("connection refused");
    case BS_SOCKERR_HOSTUNREACH: return bs_xstrdup("host unreachable");
    case BS_SOCKERR_NETUNREACH: return bs_xstrdup("network unreachable");
    case 0: return bs_xstrdup("couldn't connect");
    default: {
        char buf[64];
        return bs_xstrdup(bs_net_os_strerror(os_errno, buf));
    }
    }
}

/* Turns a finished transfer into a response and frees the transfer. */
static void transfer_finish(transfer *t, CURLcode rc, bs_http_response *out)
{
    *out = (bs_http_response){0};
    if (!t->curl) {
        out->outcome = BS_HTTP_FAILED;
        out->error = bs_xstrdup("libcurl failed to start");
    } else {
        switch (rc) {
        case CURLE_OK:
            out->outcome = BS_HTTP_OK;
            curl_easy_getinfo(t->curl, CURLINFO_RESPONSE_CODE, &out->status);
            break;
        case CURLE_OPERATION_TIMEDOUT:
            out->outcome = BS_HTTP_TIMEOUT;
            out->error = bs_xstrdup("timed out");
            break;
        case CURLE_COULDNT_RESOLVE_HOST:
        case CURLE_COULDNT_RESOLVE_PROXY:
        case CURLE_COULDNT_CONNECT:
            out->outcome = BS_HTTP_CONNECT_FAILED;
            out->error = connect_detail(t->curl, rc);
            break;
        default:
            out->outcome = BS_HTTP_FAILED;
            out->error = bs_xstrdup(t->too_big       ? "reply too large"
                                    : t->errbuf[0] ? t->errbuf
                                                   : curl_easy_strerror(rc));
            break;
        }
    }
    if (out->outcome == BS_HTTP_OK) {
        out->body = t->data ? t->data : bs_xstrdup("");
        out->body_len = t->len;
    } else {
        free(t->data);
        out->body = bs_xstrdup("");
    }
    curl_slist_free_all(t->headers);
    if (t->curl)
        curl_easy_cleanup(t->curl);
    free(t->host);
    free(t);
}

void bs_net_get(const bs_http_request *request, const char *accept, bs_http_response *out)
{
    transfer *t = transfer_new(request, accept);
    CURLcode rc = t->curl ? curl_easy_perform(t->curl) : CURLE_FAILED_INIT;
    transfer_finish(t, rc, out);
}

/* ---- The thread --------------------------------------------------------------- */

static struct {
    pthread_mutex_t lock;
    bool running;
    bool final; /* bs_net_shutdown_final: never start again */
    atomic_bool stop;
    pthread_t thread;
    CURLM *multi;
    transfer *queue_head, *queue_tail; /* submitted, not yet added */
} N = {.lock = PTHREAD_MUTEX_INITIALIZER};

static void deliver(transfer *t, CURLcode rc)
{
    bs_net_done_fn done = t->done;
    void *ctx = t->ctx;
    bs_http_response res;
    transfer_finish(t, rc, &res);
    done(ctx, &res);
}

static void cancel(transfer *t)
{
    bs_net_done_fn done = t->done;
    void *ctx = t->ctx;
    bs_http_response res;
    transfer_finish(t, CURLE_ABORTED_BY_CALLBACK, &res);
    res.outcome = BS_HTTP_FAILED;
    free(res.error);
    res.error = bs_xstrdup("cancelled");
    done(ctx, &res);
}

static transfer *take_queue(void)
{
    pthread_mutex_lock(&N.lock);
    transfer *t = N.queue_head;
    N.queue_head = N.queue_tail = NULL;
    pthread_mutex_unlock(&N.lock);
    return t;
}

/* Hands libcurl every waiting transfer whose host has a slot free, oldest
 * first. True when any started. */
static bool start_waiting(bs_net_queue *q)
{
    bool started = false;
    for (transfer *t; (t = bs_net_queue_start(q));) {
        if (curl_multi_add_handle(N.multi, t->curl) != CURLM_OK) {
            bs_net_queue_ended(q, t->host);
            deliver(t, CURLE_FAILED_INIT);
            continue;
        }
        started = true;
    }
    return started;
}

static void *net_main(void *arg)
{
    (void)arg;
    /* The waiting transfers (finding PL-5): this thread's alone, no lock.
     * libcurl is given at most MAX_HOST_CONNECTIONS per host, so each one
     * it has is on the wire and its CURLOPT_TIMEOUT_MS counts from there. */
    bs_net_queue *q = bs_net_queue_new(MAX_HOST_CONNECTIONS);
    int running = 0;
    while (!atomic_load(&N.stop)) {
        for (transfer *t = take_queue(), *next; t; t = next) {
            next = t->next;
            t->next = NULL;
            if (!t->curl)
                deliver(t, CURLE_FAILED_INIT);
            else
                bs_net_queue_push(q, t->host, t);
        }
        start_waiting(q);
        curl_multi_perform(N.multi, &running);
        CURLMsg *msg;
        int left;
        bool ended = false;
        while ((msg = curl_multi_info_read(N.multi, &left))) {
            if (msg->msg != CURLMSG_DONE)
                continue;
            CURL *c = msg->easy_handle;
            CURLcode rc = msg->data.result;
            transfer *t = NULL;
            curl_easy_getinfo(c, CURLINFO_PRIVATE, (char **)&t);
            curl_multi_remove_handle(N.multi, c);
            bs_net_queue_ended(q, t->host); /* before deliver frees t */
            deliver(t, rc);
            ended = true;
        }
        /* Slots came free and waiting ones took them: perform those now. */
        if (ended && start_waiting(q))
            continue;
        /* Sleeps until a socket is ready, curl's own timer, or a wakeup. */
        curl_multi_poll(N.multi, NULL, 0, running ? 1000 : IDLE_POLL_MS, NULL);
    }
    /* Shutting down: cancel everything still out, then what waits for a
     * slot, oldest first. */
    CURL **handles = curl_multi_get_handles(N.multi);
    for (size_t i = 0; handles && handles[i]; i++) {
        transfer *t = NULL;
        curl_easy_getinfo(handles[i], CURLINFO_PRIVATE, (char **)&t);
        curl_multi_remove_handle(N.multi, handles[i]);
        bs_net_queue_ended(q, t->host);
        cancel(t);
    }
    curl_free(handles);
    for (transfer *t; (t = bs_net_queue_pop(q));)
        cancel(t);
    /* A `done` may submit again (the Artwork Pipeline starts its next
     * download); while stopping that only queues, so take the queue until
     * it stays empty, one level deep however many follow. */
    for (transfer *t; (t = take_queue());)
        for (transfer *next; t; t = next) {
            next = t->next;
            cancel(t);
        }
    bs_net_queue_free(q);
    return NULL;
}

/* After the final shutdown: submitted, not yet cancelled. Taken by the
 * outermost submit on each thread, so a `done` that submits again only adds
 * to it and the calls never nest. */
static transfer *late_head, *late_tail;
static _Thread_local bool late_cancelling;

/* After the final shutdown: cancels `t` (and whatever its `done` submits)
 * on the caller's thread, without libcurl (it may be cleaned up). */
static void cancel_late(transfer *t)
{
    pthread_mutex_lock(&N.lock);
    if (late_tail)
        late_tail->next = t;
    else
        late_head = t;
    late_tail = t;
    pthread_mutex_unlock(&N.lock);
    if (late_cancelling)
        return; /* inside a `done`: the loop below, further out, takes it */
    late_cancelling = true;
    for (;;) {
        pthread_mutex_lock(&N.lock);
        transfer *batch = late_head;
        late_head = late_tail = NULL;
        pthread_mutex_unlock(&N.lock);
        if (!batch)
            break;
        for (transfer *next; batch; batch = next) {
            next = batch->next;
            cancel(batch);
        }
    }
    late_cancelling = false;
}

void bs_net_submit(const bs_http_request *request, const char *accept, bs_net_done_fn done, void *ctx)
{
    /* After the final shutdown libcurl may be cleaned up: no handle. */
    pthread_mutex_lock(&N.lock);
    bool final = N.final;
    pthread_mutex_unlock(&N.lock);
    transfer *t = final ? bs_xcalloc(1, sizeof *t) : transfer_new(request, accept);
    t->done = done;
    t->ctx = ctx;
    pthread_mutex_lock(&N.lock);
    if (N.final && !N.running) {
        /* Nothing may start the network thread again after the final
         * shutdown (finding PL-4): cancel it, as one in flight would be. */
        pthread_mutex_unlock(&N.lock);
        cancel_late(t);
        return;
    }
    if (N.running && atomic_load(&N.stop)) {
        /* Shutting down: queue it for the thread's tail (or for
         * bs_net_shutdown after the join) to cancel. Never cancel here: from
         * inside a `done` that would nest one call deeper per submit. */
        if (N.queue_tail)
            N.queue_tail->next = t;
        else
            N.queue_head = t;
        N.queue_tail = t;
        pthread_mutex_unlock(&N.lock);
        return;
    }
    if (!N.running) {
        N.multi = curl_multi_init();
        curl_multi_setopt(N.multi, CURLMOPT_MAX_HOST_CONNECTIONS, (long)MAX_HOST_CONNECTIONS);
        atomic_store(&N.stop, false);
        if (pthread_create(&N.thread, NULL, net_main, NULL) == 0) {
            N.running = true;
        } else {
            curl_multi_cleanup(N.multi);
            N.multi = NULL;
            pthread_mutex_unlock(&N.lock);
            BS_LOG_E("net", "couldn't start the network thread");
            cancel(t);
            return;
        }
    }
    if (N.queue_tail)
        N.queue_tail->next = t;
    else
        N.queue_head = t;
    N.queue_tail = t;
    curl_multi_wakeup(N.multi);
    pthread_mutex_unlock(&N.lock);
}

/* `final` is set with `stop`, so a submit that sees it while the thread
 * still runs is queued and cancelled with the rest. */
static void shutdown_thread(bool final)
{
    pthread_mutex_lock(&N.lock);
    N.final = N.final || final;
    bool running = N.running;
    if (running) {
        atomic_store(&N.stop, true);
        curl_multi_wakeup(N.multi);
    }
    pthread_mutex_unlock(&N.lock);
    if (!running)
        return;
    pthread_join(N.thread, NULL);
    /* Submits from other threads that came after the thread's last look at
     * the queue: cancel them here, until none is left. */
    for (;;) {
        pthread_mutex_lock(&N.lock);
        transfer *t = N.queue_head;
        N.queue_head = N.queue_tail = NULL;
        if (!t) {
            curl_multi_cleanup(N.multi);
            N.multi = NULL;
            N.running = false;
            pthread_mutex_unlock(&N.lock);
            break;
        }
        pthread_mutex_unlock(&N.lock);
        for (transfer *next; t; t = next) {
            next = t->next;
            cancel(t);
        }
    }
}

void bs_net_shutdown(void) { shutdown_thread(false); }

void bs_net_shutdown_final(void) { shutdown_thread(true); }
