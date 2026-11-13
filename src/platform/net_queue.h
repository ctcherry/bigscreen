/*
 * The network thread's waiting requests (finding PL-5): a FIFO that hands
 * out at most `per_host` at a time to one host, oldest first, so a request
 * is given to libcurl only when its host has a connection for it and its
 * timeout counts time on the wire, not time waiting behind the others.
 *
 * A pure rule beside the adapter (net_curl.c): no libcurl, no threads, no
 * locks. The network thread alone owns a queue.
 */
#ifndef BS_PLATFORM_NET_QUEUE_H
#define BS_PLATFORM_NET_QUEUE_H

typedef struct bs_net_queue bs_net_queue;

bs_net_queue *bs_net_queue_new(int per_host);
/* Frees the queue; pop what still waits first (its items are not freed). */
void bs_net_queue_free(bs_net_queue *q);
/* The limit's key for a URL: "scheme://host:port" as written, lower-cased
 * (everything before the first '/', '?' or '#' after "://"). malloc'd. */
char *bs_net_queue_host(const char *url);
/* Puts `item` at the back, waiting for a slot on `host` (copied). */
void bs_net_queue_push(bs_net_queue *q, const char *host, void *item);
/* The oldest waiting item whose host has a slot free; takes the slot.
 * NULL when none can start now. */
void *bs_net_queue_start(bs_net_queue *q);
/* A started item's request is over: its host's slot is free. */
void bs_net_queue_ended(bs_net_queue *q, const char *host);
/* The oldest waiting item whatever its host, taking no slot (shutdown).
 * NULL when empty. */
void *bs_net_queue_pop(bs_net_queue *q);

#endif
