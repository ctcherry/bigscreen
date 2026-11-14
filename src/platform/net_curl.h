/*
 * bigscreen's one network thread: libcurl multi, shared by the Catalog
 * Source HTTP port's asynchronous `start` (http_curl.c) and the Artwork
 * Pipeline's downloads (artwork.c). Part of bigscreen_http_curl, so core
 * tests never link libcurl.
 *
 * Every request is a GET with the same rules as the synchronous port: the
 * API key in an X-Api-Key header, never the URL; no redirects (they could
 * carry the key to another host); gzip accepted; http/https only.
 * A reply over the request's max_body (else 256 MB) fails as "reply too
 * large".
 *
 * The thread starts on the first bs_net_submit. It sleeps in
 * curl_multi_poll and is woken only by new work or by its sockets, so an
 * idle bigscreen costs it no wakeups.
 */
#ifndef BS_PLATFORM_NET_CURL_H
#define BS_PLATFORM_NET_CURL_H

#include <stdbool.h>

#include "core/ports.h"

/* Called on the network thread when a request finishes, with the response
 * (whose contents it now owns; clear it with bs_http_response_clear).
 * Must be quick: no decoding here, hand the bytes to another thread. */
typedef void (*bs_net_done_fn)(void *ctx, bs_http_response *response);

/* Queues a GET. `accept` is the Accept header ("application/json",
 * "image/jpeg"). A request may wait inside the adapter before it is sent
 * (it sends at most 4 at a time to one host, oldest first). `timeout_ms`
 * counts from when the request is sent, not from the submit, so a caller
 * may submit any number at once and none times out unsent.
 * `done` is called exactly once, also when the thread shuts down
 * first (outcome BS_HTTP_FAILED, "cancelled"). A submit while it shuts down,
 * also one from inside a `done`, is only queued and cancelled after the
 * submitter returns, never inside the call, so the calls never nest.
 * After bs_net_shutdown_final it starts nothing: `done` is called with the
 * cancellation on the caller's thread before it returns (one from inside
 * a `done` after the outer one returns, so these never nest either). */
void bs_net_submit(const bs_http_request *request, const char *accept, bs_net_done_fn done, void *ctx);

/* Stops the thread, cancelling what is in flight (each `done` is called,
 * on the network thread; one submitted from another thread after the
 * thread's last look is cancelled on the caller's thread after the join).
 * Safe to call when it never started. A later submit starts it again
 * (the Artwork Pipeline stops it while the Catalog Source may still ask). */
void bs_net_shutdown(void);
/* The last stop, at exit (bs_curl_http_cleanup): as bs_net_shutdown, and
 * from then on nothing starts the thread again; a later submit is
 * cancelled (finding PL-4). */
void bs_net_shutdown_final(void);

/* The synchronous form, on the caller's thread (the port's `get`). */
void bs_net_get(const bs_http_request *request, const char *accept, bs_http_response *out);

#endif
