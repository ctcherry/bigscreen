/*
 * The real Catalog Source HTTP port over libcurl. Its own static library
 * (bigscreen_http_curl, with the network thread in net_curl.c) so core
 * tests never link libcurl.
 *
 * GET only. The API key goes in an X-Api-Key header, never the URL.
 * Redirects are not followed (they could carry the key to another host).
 * gzip/deflate are accepted.
 *
 * `get` runs on the caller's thread (CLI-only paths). `start` hands the
 * request to the network thread; the answer waits on a locked queue, the
 * wake function (bs_ui_wake in the window) is called, and the loop calls
 * bs_curl_http_drain to deliver it into the core on the core's thread.
 */
#ifndef BS_PLATFORM_HTTP_CURL_H
#define BS_PLATFORM_HTTP_CURL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/ports.h"

const bs_http_port *bs_curl_http(void);

/* Called (from the network thread) whenever an answer is queued. */
void bs_curl_http_set_wake(void (*wake)(void));
/* A loop turn begins: the drains in it deliver at most `max` answers
 * between them (finding X-3: a full sweep's Episode answers are parsed a
 * few per frame, not all in one). Returns whether answers are waiting now.
 * Never called (the headless paths): no limit. */
bool bs_curl_http_begin_turn(size_t max);
/* Delivers the queued answers, oldest first, on the caller's thread, then
 * clears each: all of them, or after bs_curl_http_begin_turn no more than
 * what is left of the turn's budget (the rest stay queued). Returns how
 * many. */
size_t bs_curl_http_drain(void (*deliver)(void *ctx, uint64_t id, bs_http_response *response), void *ctx);
/* Blocks until an answer is queued or nothing is in flight (for headless
 * callers such as --sync-once). */
void bs_curl_http_wait(void);

/* Stops the network thread for good (a later submit is cancelled), frees
 * undelivered answers and lifts the per-turn limit; call once, at exit. */
void bs_curl_http_cleanup(void);

#endif
