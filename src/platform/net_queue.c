/* The network thread's per-host FIFO; see net_queue.h. */
#include "platform/net_queue.h"

#include <stdlib.h>
#include <string.h>

#include "core/util.h"

typedef struct waiting {
    void *item;
    size_t host; /* index in hosts */
    struct waiting *next;
} waiting;

typedef struct host_slot {
    char *host;
    int active;
} host_slot;

struct bs_net_queue {
    int per_host;
    waiting *head, *tail; /* oldest first */
    /* Two or three hosts in practice: searched linearly, never shrunk. */
    host_slot *hosts;
    size_t host_count;
};

bs_net_queue *bs_net_queue_new(int per_host)
{
    bs_net_queue *q = bs_xcalloc(1, sizeof *q);
    q->per_host = per_host;
    return q;
}

void bs_net_queue_free(bs_net_queue *q)
{
    if (!q)
        return;
    while (q->head) {
        waiting *next = q->head->next;
        free(q->head);
        q->head = next;
    }
    for (size_t i = 0; i < q->host_count; i++)
        free(q->hosts[i].host);
    free(q->hosts);
    free(q);
}

char *bs_net_queue_host(const char *url)
{
    const char *p = strstr(url, "://");
    size_t len = p ? (size_t)(p + 3 - url) + strcspn(p + 3, "/?#") : strcspn(url, "/?#");
    char *key = bs_xstrndup(url, len);
    for (char *c = key; *c; c++)
        if (*c >= 'A' && *c <= 'Z')
            *c = (char)(*c - 'A' + 'a');
    return key;
}

static size_t slot_of(bs_net_queue *q, const char *host)
{
    for (size_t i = 0; i < q->host_count; i++)
        if (strcmp(q->hosts[i].host, host) == 0)
            return i;
    q->hosts = bs_xrealloc(q->hosts, (q->host_count + 1) * sizeof *q->hosts);
    q->hosts[q->host_count] = (host_slot){.host = bs_xstrdup(host)};
    return q->host_count++;
}

void bs_net_queue_push(bs_net_queue *q, const char *host, void *item)
{
    waiting *w = bs_xcalloc(1, sizeof *w);
    w->item = item;
    w->host = slot_of(q, host);
    if (q->tail)
        q->tail->next = w;
    else
        q->head = w;
    q->tail = w;
}

/* Unlinks `w` (after `prev`, or the head) and frees it; returns its item. */
static void *take(bs_net_queue *q, waiting *prev, waiting *w)
{
    if (prev)
        prev->next = w->next;
    else
        q->head = w->next;
    if (q->tail == w)
        q->tail = prev;
    void *item = w->item;
    free(w);
    return item;
}

void *bs_net_queue_start(bs_net_queue *q)
{
    for (waiting *prev = NULL, *w = q->head; w; prev = w, w = w->next) {
        host_slot *h = &q->hosts[w->host];
        if (h->active < q->per_host) {
            h->active++;
            return take(q, prev, w);
        }
    }
    return NULL;
}

void bs_net_queue_ended(bs_net_queue *q, const char *host)
{
    for (size_t i = 0; i < q->host_count; i++)
        if (strcmp(q->hosts[i].host, host) == 0) {
            if (q->hosts[i].active > 0)
                q->hosts[i].active--;
            return;
        }
}

void *bs_net_queue_pop(bs_net_queue *q) { return q->head ? take(q, NULL, q->head) : NULL; }
