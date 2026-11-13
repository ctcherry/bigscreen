/* Art I/O timing (ticket 37); see art_io.h. */
#include "platform/art_io.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "compat.h"
#include "core/log.h"
#include "core/util.h"

const char *const bs_art_io_kind_names[BS_ART_IO_KINDS] = {"card",     "card2", "backdrop", "fallback",
                                                           "logo",     "check", "convert"};
const char *const bs_art_io_stage_names[BS_ART_IO_STAGES] = {"stat",   "open",  "read",  "close",
                                                             "decode", "other", "upload"};

/* ---- Recording ------------------------------------------------------------------- */

/* A ring: record i (counted from the start) is recs[i % BS_ART_IO_MAX], so
 * the buffer holds the latest BS_ART_IO_MAX, not the first (PL-17: the
 * pipeline's checks filled it within an hour). */
static bs_art_io_rec recs[BS_ART_IO_MAX];
static size_t claimed; /* records claimed so far; may pass BS_ART_IO_MAX */

uint64_t bs_art_io_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

int bs_art_io_begin(bs_art_io_kind kind)
{
    size_t i = __atomic_fetch_add(&claimed, 1, __ATOMIC_RELAXED) % BS_ART_IO_MAX;
    bs_art_io_rec *r = &recs[i];
    for (int s = 0; s < BS_ART_IO_STAGES; s++)
        __atomic_store_n(&r->ns[s], 0, __ATOMIC_RELAXED);
    __atomic_store_n(&r->has, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&r->kind, (uint8_t)kind, __ATOMIC_RELAXED);
    return (int)i;
}

void bs_art_io_set_kind(int slot, bs_art_io_kind kind)
{
    if (slot >= 0)
        __atomic_store_n(&recs[slot].kind, (uint8_t)kind, __ATOMIC_RELAXED);
}

void bs_art_io_add(int slot, bs_art_io_stage stage, uint64_t ns)
{
    if (slot < 0)
        return;
    bs_art_io_rec *r = &recs[slot];
    uint32_t add = ns > UINT32_MAX ? UINT32_MAX : (uint32_t)ns;
    uint32_t old = __atomic_load_n(&r->ns[stage], __ATOMIC_RELAXED), sum;
    do
        sum = old > UINT32_MAX - add ? UINT32_MAX : old + add;
    while (!__atomic_compare_exchange_n(&r->ns[stage], &old, sum, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED));
    __atomic_fetch_or(&r->has, (uint8_t)(1u << stage), __ATOMIC_RELAXED);
}

size_t bs_art_io_mark(void) { return __atomic_load_n(&claimed, __ATOMIC_RELAXED); }

/* ---- Summing up ------------------------------------------------------------------- */

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

/* Nearest rank: the smallest sample with at least p% at or below it. */
static double rank_ms(const uint32_t *sorted, size_t n, unsigned p)
{
    size_t k = (n * p + 99) / 100;
    return (double)sorted[k ? k - 1 : 0] / 1e6;
}

void bs_art_io_summarize(const bs_art_io_rec *r, size_t n, bs_art_io_summary *out)
{
    *out = (bs_art_io_summary){0};
    uint32_t *v = n ? bs_xmalloc(n * sizeof *v) : NULL;
    for (size_t i = 0; i < n; i++)
        if (r[i].kind < BS_ART_IO_KINDS) {
            out->files[r[i].kind]++;
            out->files[BS_ART_IO_KINDS]++;
        }
    for (int k = 0; k <= BS_ART_IO_KINDS; k++) {
        for (int s = 0; s < BS_ART_IO_STAGES; s++) {
            size_t m = 0;
            double total = 0;
            for (size_t i = 0; i < n; i++) {
                if (r[i].kind >= BS_ART_IO_KINDS || (k < BS_ART_IO_KINDS && r[i].kind != k) || !(r[i].has & (1u << s)))
                    continue;
                v[m++] = r[i].ns[s];
                total += r[i].ns[s] / 1e6;
            }
            bs_art_io_cell *c = &out->cell[k][s];
            c->n = m;
            if (!m)
                continue;
            qsort(v, m, sizeof *v, cmp_u32);
            c->p50_ms = rank_ms(v, m, 50);
            c->p95_ms = rank_ms(v, m, 95);
            c->max_ms = v[m - 1] / 1e6;
            c->total_ms = total;
        }
    }
    free(v);
    const bs_art_io_cell *all = out->cell[BS_ART_IO_KINDS];
    for (int s = 0; s < BS_ART_IO_STAGES; s++)
        out->total_ms += all[s].total_ms;
    out->open_read_ms = all[BS_ART_IO_OPEN].total_ms + all[BS_ART_IO_READ].total_ms;
    out->file_io_ms = out->open_read_ms + all[BS_ART_IO_STAT].total_ms + all[BS_ART_IO_CLOSE].total_ms;
    if (out->total_ms > 0) {
        out->open_read_share = out->open_read_ms / out->total_ms;
        out->file_io_share = out->file_io_ms / out->total_ms;
    }
}

void bs_art_io_summarize_marks(size_t from, size_t to, bool with_dropped, bs_art_io_summary *out)
{
    size_t end = bs_art_io_mark();
    size_t oldest = end > BS_ART_IO_MAX ? end - BS_ART_IO_MAX : 0; /* the ring's first */
    if (to > end)
        to = end;
    if (from > to)
        from = to;
    size_t overwritten = from < oldest ? (to < oldest ? to : oldest) - from : 0;
    from += overwritten;
    size_t n = to - from;
    bs_art_io_rec *copy = n ? bs_xmalloc(n * sizeof *copy) : NULL;
    for (size_t i = 0; i < n; i++) {
        const bs_art_io_rec *r = &recs[(from + i) % BS_ART_IO_MAX];
        for (int s = 0; s < BS_ART_IO_STAGES; s++)
            copy[i].ns[s] = __atomic_load_n(&r->ns[s], __ATOMIC_RELAXED);
        copy[i].kind = __atomic_load_n(&r->kind, __ATOMIC_RELAXED);
        copy[i].has = __atomic_load_n(&r->has, __ATOMIC_RELAXED);
    }
    bs_art_io_summarize(copy, n, out);
    free(copy);
    if (with_dropped)
        out->dropped = overwritten;
}

/* Appends to buf at *len, keeping snprintf's return rule (the length it
 * would have had). */
static void put(char *buf, size_t size, int *len, const char *fmt, ...) BS_PRINTF(4, 5);
static void put(char *buf, size_t size, int *len, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    size_t at = (size_t)*len < size ? (size_t)*len : size;
    int n = vsnprintf(buf + at, size - at, fmt, ap);
    va_end(ap);
    if (n > 0)
        *len += n;
}

int bs_art_io_format_kind(const bs_art_io_summary *s, int kind, char *buf, size_t size)
{
    if (size)
        buf[0] = '\0';
    int len = 0;
    put(buf, size, &len, "%s n=%zu:", kind < BS_ART_IO_KINDS ? bs_art_io_kind_names[kind] : "all", s->files[kind]);
    for (int st = 0; st < BS_ART_IO_STAGES; st++) {
        const bs_art_io_cell *c = &s->cell[kind][st];
        if (c->n)
            put(buf, size, &len, " %s %.3f/%.3f/%.2f/%.1f", bs_art_io_stage_names[st], c->p50_ms, c->p95_ms, c->max_ms,
                c->total_ms);
    }
    return len;
}

int bs_art_io_format_head(const bs_art_io_summary *s, char *buf, size_t size)
{
    if (size)
        buf[0] = '\0';
    int len = 0;
    put(buf, size, &len,
        "%zu timed (art loads, the pipeline's checks and conversions), %.1f ms in all; open+read %.1f ms = %.1f%%, "
        "file I/O (stat, open, read, close) %.1f%%",
        s->files[BS_ART_IO_KINDS], s->total_ms, s->open_read_ms, 100.0 * s->open_read_share, 100.0 * s->file_io_share);
    if (s->dropped)
        put(buf, size, &len, "; %zu older ones overwritten (these are the latest %d)", s->dropped, BS_ART_IO_MAX);
    return len;
}

void bs_art_io_log(void)
{
    bs_art_io_summary s;
    bs_art_io_summarize_marks(0, SIZE_MAX, true, &s);
    if (!s.files[BS_ART_IO_KINDS])
        return;
    char line[1024];
    bs_art_io_format_head(&s, line, sizeof line);
    BS_LOG_I("art", "art io: %s; per kind, stage p50/p95/max/total ms:", line);
    for (int k = 0; k <= BS_ART_IO_KINDS; k++) {
        if (!s.files[k])
            continue;
        bs_art_io_format_kind(&s, k, line, sizeof line);
        BS_LOG_I("art", "art io: %s", line);
    }
}
