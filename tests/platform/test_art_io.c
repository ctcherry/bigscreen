/* Art I/O timing (ticket 37): the records and their summing up. */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "../test.h"
#include "platform/art_io.h"

#define MS 1000000u /* ns */
#define ALL BS_ART_IO_KINDS

static bool near(double a, double b) { return fabs(a - b) < 1e-9; }

/* A loader's record: open, read, close, decode, other, upload. */
static bs_art_io_rec load(bs_art_io_kind kind, uint32_t open, uint32_t read, uint32_t decode, uint32_t upload)
{
    bs_art_io_rec r = {.kind = (uint8_t)kind};
    uint32_t ns[BS_ART_IO_STAGES] = {0, open, read, 1000, decode, 2000, upload};
    for (int s = BS_ART_IO_OPEN; s < BS_ART_IO_STAGES; s++) {
        r.ns[s] = ns[s];
        r.has |= (uint8_t)(1u << s);
    }
    return r;
}

static void test_nothing_timed_is_all_zeros(void)
{
    bs_art_io_summary s;
    bs_art_io_summarize(NULL, 0, &s);
    CHECK_INT((int)s.files[ALL], 0);
    CHECK(s.total_ms == 0 && s.open_read_share == 0 && s.file_io_share == 0);
    char line[256];
    bs_art_io_format_head(&s, line, sizeof line);
    CHECK_CONTAINS(line, "0 timed (art loads, the pipeline's checks and conversions), 0.0 ms in all; open+read "
                         "0.0 ms = 0.0%");
}

static void test_percentiles_are_nearest_rank_per_kind_and_stage(void)
{
    /* 20 cards, open 1..20 ms: p50 = 10th, p95 = 19th, max 20, total 210. */
    bs_art_io_rec r[22];
    for (int i = 0; i < 20; i++)
        r[i] = load(BS_ART_IO_CARD, (uint32_t)(20 - i) * MS, 0, 5 * MS, 3 * MS);
    r[20] = load(BS_ART_IO_BACKDROP, 100 * MS, 50 * MS, 40 * MS, 10 * MS);
    r[21] = load(BS_ART_IO_BACKDROP, 0, 0, 20 * MS, 30 * MS);
    bs_art_io_summary s;
    bs_art_io_summarize(r, 22, &s);
    CHECK_INT((int)s.files[BS_ART_IO_CARD], 20);
    CHECK_INT((int)s.files[BS_ART_IO_BACKDROP], 2);
    CHECK_INT((int)s.files[BS_ART_IO_LOGO], 0);
    CHECK_INT((int)s.files[ALL], 22);
    const bs_art_io_cell *open = &s.cell[BS_ART_IO_CARD][BS_ART_IO_OPEN];
    CHECK_INT((int)open->n, 20);
    CHECK(near(open->p50_ms, 10));
    CHECK(near(open->p95_ms, 19));
    CHECK(near(open->max_ms, 20));
    CHECK(near(open->total_ms, 210));
    /* Two samples: p50 is the first, p95 the second. */
    const bs_art_io_cell *dec = &s.cell[BS_ART_IO_BACKDROP][BS_ART_IO_DECODE];
    CHECK(near(dec->p50_ms, 20) && near(dec->p95_ms, 40) && near(dec->max_ms, 40) && near(dec->total_ms, 60));
    /* The all-kinds row pools them. */
    CHECK_INT((int)s.cell[ALL][BS_ART_IO_OPEN].n, 22);
    CHECK(near(s.cell[ALL][BS_ART_IO_OPEN].max_ms, 100));
    CHECK(near(s.cell[ALL][BS_ART_IO_OPEN].total_ms, 310));
    CHECK(near(s.cell[ALL][BS_ART_IO_UPLOAD].total_ms, 20 * 3 + 40));
    /* A stage nobody went through has no samples. */
    CHECK_INT((int)s.cell[ALL][BS_ART_IO_STAT].n, 0);
}

static void test_the_open_read_share_is_of_every_stage(void)
{
    /* open 1 + read 3 + close 0.001 + decode 10 + other 0.002 + upload 6 ms;
     * and a pipeline check of 2 ms of stat. */
    bs_art_io_rec r[2] = {load(BS_ART_IO_CARD2, 1 * MS, 3 * MS, 10 * MS, 6 * MS),
                          {.kind = BS_ART_IO_CHECK, .has = 1u << BS_ART_IO_STAT, .ns = {2 * MS}}};
    bs_art_io_summary s;
    bs_art_io_summarize(r, 2, &s);
    double total = 1 + 3 + 0.001 + 10 + 0.002 + 6 + 2;
    CHECK(near(s.total_ms, total));
    CHECK(near(s.open_read_ms, 4));
    CHECK(near(s.file_io_ms, 4 + 2 + 0.001));
    CHECK(near(s.open_read_share, 4 / total));
    CHECK(near(s.file_io_share, (4 + 2 + 0.001) / total));
    CHECK_INT((int)s.files[BS_ART_IO_CHECK], 1);
    CHECK_INT((int)s.cell[BS_ART_IO_CHECK][BS_ART_IO_OPEN].n, 0);
}

static void test_log_lines(void)
{
    bs_art_io_rec r[2] = {load(BS_ART_IO_LOGO, 1 * MS, 3 * MS, 10 * MS, 6 * MS),
                          {.kind = BS_ART_IO_CHECK, .has = 1u << BS_ART_IO_STAT, .ns = {2 * MS}}};
    bs_art_io_summary s;
    bs_art_io_summarize(r, 2, &s);
    char line[512];
    bs_art_io_format_kind(&s, BS_ART_IO_LOGO, line, sizeof line);
    CHECK_STR(line, "logo n=1: open 1.000/1.000/1.00/1.0 read 3.000/3.000/3.00/3.0 close 0.001/0.001/0.00/0.0 "
                    "decode 10.000/10.000/10.00/10.0 other 0.002/0.002/0.00/0.0 upload 6.000/6.000/6.00/6.0");
    bs_art_io_format_kind(&s, BS_ART_IO_CHECK, line, sizeof line);
    CHECK_STR(line, "check n=1: stat 2.000/2.000/2.00/2.0");
    bs_art_io_format_kind(&s, ALL, line, sizeof line);
    CHECK(strncmp(line, "all n=2: stat 2.000", 19) == 0);
    bs_art_io_format_head(&s, line, sizeof line);
    CHECK_STR(line, "2 timed (art loads, the pipeline's checks and conversions), 22.0 ms in all; open+read 4.0 ms = "
                    "18.2%, file I/O (stat, open, read, close) 27.3%");
    /* Too small a buffer: cut, but the length it needed. */
    char small[8];
    int n = bs_art_io_format_kind(&s, BS_ART_IO_CHECK, small, sizeof small);
    CHECK_INT(n, (int)strlen("check n=1: stat 2.000/2.000/2.00/2.0"));
    CHECK_STR(small, "check n");
}

static void test_recording_and_marks(void)
{
    /* The global buffer: claimed in order, stages added (saturating). */
    size_t m0 = bs_art_io_mark();
    CHECK_INT((int)m0, 0);
    int a = bs_art_io_begin(BS_ART_IO_CARD);
    int b = bs_art_io_begin(BS_ART_IO_BACKDROP);
    CHECK_INT(a, 0);
    CHECK_INT(b, 1);
    bs_art_io_add(a, BS_ART_IO_OPEN, 2 * MS);
    bs_art_io_add(a, BS_ART_IO_OPEN, 1 * MS);
    bs_art_io_add(b, BS_ART_IO_UPLOAD, 5000000000ull); /* over uint32: saturates */
    bs_art_io_add(b, BS_ART_IO_UPLOAD, 1);
    bs_art_io_set_kind(b, BS_ART_IO_FALLBACK);
    bs_art_io_add(-1, BS_ART_IO_OPEN, MS); /* no slot: nothing */
    bs_art_io_add(a, BS_ART_IO_READ, 0); /* under a clock tick: still counted */
    size_t m1 = bs_art_io_mark();
    CHECK_INT((int)m1, 2);
    bs_art_io_summary s;
    bs_art_io_summarize_marks(m0, m1, true, &s);
    CHECK_INT((int)s.files[BS_ART_IO_CARD], 1);
    CHECK_INT((int)s.files[BS_ART_IO_FALLBACK], 1);
    CHECK_INT((int)s.files[BS_ART_IO_BACKDROP], 0);
    CHECK(near(s.cell[BS_ART_IO_CARD][BS_ART_IO_OPEN].total_ms, 3));
    CHECK(near(s.cell[BS_ART_IO_FALLBACK][BS_ART_IO_UPLOAD].max_ms, UINT32_MAX / 1e6));
    CHECK_INT((int)s.cell[BS_ART_IO_CARD][BS_ART_IO_UPLOAD].n, 0);
    CHECK_INT((int)s.cell[BS_ART_IO_CARD][BS_ART_IO_READ].n, 1);
    CHECK(s.cell[BS_ART_IO_CARD][BS_ART_IO_READ].total_ms == 0);
    /* A later phase sees only its own. */
    int c = bs_art_io_begin(BS_ART_IO_LOGO);
    bs_art_io_add(c, BS_ART_IO_DECODE, MS);
    bs_art_io_summarize_marks(m1, bs_art_io_mark(), true, &s);
    CHECK_INT((int)s.files[ALL], 1);
    CHECK_INT((int)s.files[BS_ART_IO_LOGO], 1);
    /* PL-17: once full, the ring keeps the latest loads (a session's
     * recent art, not its first hour); the older ones are overwritten and
     * counted. */
    while (bs_art_io_mark() < BS_ART_IO_MAX)
        bs_art_io_begin(BS_ART_IO_CHECK);
    size_t m2 = bs_art_io_mark();
    int d = bs_art_io_begin(BS_ART_IO_CARD2);
    CHECK_INT(d, 0); /* the first slot again, cleared */
    bs_art_io_add(d, BS_ART_IO_READ, MS);
    bs_art_io_begin(BS_ART_IO_CARD2);
    bs_art_io_summarize_marks(0, SIZE_MAX, true, &s);
    CHECK_INT((int)s.dropped, 2);
    CHECK_INT((int)s.files[ALL], BS_ART_IO_MAX);
    CHECK_INT((int)s.files[BS_ART_IO_CARD2], 2);
    CHECK_INT((int)s.files[BS_ART_IO_CARD], 0); /* a's slot was taken */
    CHECK_INT((int)s.cell[BS_ART_IO_CARD2][BS_ART_IO_OPEN].n, 0); /* a's stages went with it */
    CHECK(near(s.cell[BS_ART_IO_CARD2][BS_ART_IO_READ].total_ms, 1));
    bs_art_io_summarize_marks(0, SIZE_MAX, false, &s);
    CHECK_INT((int)s.dropped, 0);
    /* A phase marked after the wrap sees only its own. */
    bs_art_io_summarize_marks(m2, bs_art_io_mark(), true, &s);
    CHECK_INT((int)s.files[ALL], 2);
    CHECK_INT((int)s.dropped, 0);
    char head[256];
    bs_art_io_summarize_marks(0, SIZE_MAX, true, &s);
    bs_art_io_format_head(&s, head, sizeof head);
    CHECK_CONTAINS(head, "; 2 older ones overwritten (these are the latest 16384)");
}

static uint64_t fixed_clock(void) { return 42; }

static void test_the_clock_is_steady(void)
{
    uint64_t a = bs_art_io_now(), b = bs_art_io_now();
    CHECK(a > 0 && b >= a);
    /* A test's clock stands in, and the real one comes back. */
    bs_art_io_clock = fixed_clock;
    CHECK(bs_art_io_now() == 42);
    bs_art_io_clock = NULL;
    CHECK(bs_art_io_now() >= b);
}

int main(void)
{
    RUN(test_nothing_timed_is_all_zeros);
    RUN(test_percentiles_are_nearest_rank_per_kind_and_stage);
    RUN(test_the_open_read_share_is_of_every_stage);
    RUN(test_log_lines);
    RUN(test_recording_and_marks);
    RUN(test_the_clock_is_steady);
    return test_report();
}
