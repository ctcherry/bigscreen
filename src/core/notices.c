#include "core/notices.h"

#include <stdlib.h>
#include <string.h>

#include "core/tunables.h"
#include "core/util.h"

typedef struct notice {
    char *key;
    char *sentence;
    bool dismissed;
    bool toast_pending; /* wants its toast */
} notice;

struct bs_notices {
    notice *items;
    size_t count;
    size_t cap;
    int showing;        /* index of the notice on the toast, or -1 */
    int64_t toast_until; /* monotonic ms */
};

bs_notices *bs_notices_new(void)
{
    bs_notices *n = bs_xcalloc(1, sizeof *n);
    n->showing = -1;
    return n;
}

static void free_notice(notice *x)
{
    free(x->key);
    free(x->sentence);
}

void bs_notices_free(bs_notices *n)
{
    if (!n)
        return;
    for (size_t i = 0; i < n->count; i++)
        free_notice(&n->items[i]);
    free(n->items);
    free(n);
}

static int find(const bs_notices *n, const char *key)
{
    for (size_t i = 0; i < n->count; i++)
        if (strcmp(n->items[i].key, key) == 0)
            return (int)i;
    return -1;
}

bool bs_notices_raise(bs_notices *n, const char *key, const char *sentence)
{
    int i = find(n, key);
    if (i >= 0) {
        notice *x = &n->items[i];
        if (strcmp(x->sentence, sentence) == 0)
            return false;
        free(x->sentence);
        x->sentence = bs_xstrdup(sentence);
        x->dismissed = false;
        x->toast_pending = true;
        if (n->showing == i)
            n->showing = -1; /* shown again from the top on the next sync */
        return true;
    }
    if (n->count >= BS_NOTICE_MAX)
        return false;
    if (n->count == n->cap) {
        n->cap = n->cap ? n->cap * 2 : 8;
        n->items = bs_xrealloc(n->items, n->cap * sizeof *n->items);
    }
    n->items[n->count++] = (notice){.key = bs_xstrdup(key), .sentence = bs_xstrdup(sentence), .toast_pending = true};
    return true;
}

bool bs_notices_clear(bs_notices *n, const char *key)
{
    int i = find(n, key);
    if (i < 0)
        return false;
    free_notice(&n->items[i]);
    memmove(&n->items[i], &n->items[i + 1], (n->count - (size_t)i - 1) * sizeof *n->items);
    n->count--;
    if (n->showing == i)
        n->showing = -1;
    else if (n->showing > i)
        n->showing--;
    return true;
}

bool bs_notices_dismiss(bs_notices *n, const char *key)
{
    int i = find(n, key);
    if (i < 0 || n->items[i].dismissed)
        return false;
    n->items[i].dismissed = true;
    n->items[i].toast_pending = false;
    if (n->showing == i)
        n->showing = -1;
    return true;
}

/* The index-th listed (not dismissed) notice, or NULL. */
static const notice *listed(const bs_notices *n, size_t index)
{
    for (size_t i = 0; i < n->count; i++)
        if (!n->items[i].dismissed && index-- == 0)
            return &n->items[i];
    return NULL;
}

size_t bs_notices_count(const bs_notices *n)
{
    size_t c = 0;
    for (size_t i = 0; i < n->count; i++)
        c += !n->items[i].dismissed;
    return c;
}

const char *bs_notices_key_at(const bs_notices *n, size_t index)
{
    const notice *x = listed(n, index);
    return x ? x->key : NULL;
}

const char *bs_notices_sentence_at(const bs_notices *n, size_t index)
{
    const notice *x = listed(n, index);
    return x ? x->sentence : NULL;
}

const char *bs_notices_sentence(const bs_notices *n, const char *key)
{
    int i = find(n, key);
    return i < 0 ? NULL : n->items[i].sentence;
}

bool bs_notices_sync(bs_notices *n, int64_t now_ms, bool hold)
{
    bool changed = false;
    if (n->showing >= 0 && hold) {
        /* A session started: the toast waits and is shown in full after it. */
        n->items[n->showing].toast_pending = true;
        n->showing = -1;
        changed = true;
    }
    if (n->showing >= 0 && now_ms >= n->toast_until) {
        n->items[n->showing].toast_pending = false;
        n->showing = -1;
        changed = true;
    }
    if (n->showing < 0 && !hold) {
        for (size_t i = 0; i < n->count; i++) {
            if (!n->items[i].toast_pending || n->items[i].dismissed)
                continue;
            n->showing = (int)i;
            n->toast_until = now_ms + BS_NOTICE_TOAST_MS;
            changed = true;
            break;
        }
    }
    return changed;
}

const char *bs_notices_toast(const bs_notices *n) { return n->showing >= 0 ? n->items[n->showing].sentence : NULL; }

int64_t bs_notices_next_deadline_ms(const bs_notices *n) { return n->showing >= 0 ? n->toast_until : -1; }
