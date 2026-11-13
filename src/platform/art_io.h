/*
 * Art I/O timing (ticket 37), measurement only: what each art load spends
 * opening, reading and closing its file, decoding it, on the rest of the
 * pixel work and on its upload, per variant, so the exit log and --bench can
 * say what share of art time the file I/O is.
 *
 * Recording: a load claims a record (bs_art_io_begin) and adds each stage's
 * steady-clock time to it, from any thread. The records sit in one static
 * buffer (BS_ART_IO_MAX of them, claimed in order); later loads are only
 * counted (dropped). Nothing allocates or logs while recording.
 *
 * Summing up (bs_art_io_summarize) is pure: count, p50, p95, max and total
 * per variant and stage, over any run of records, and the open+read share.
 */
#ifndef BS_PLATFORM_ART_IO_H
#define BS_PLATFORM_ART_IO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum bs_art_io_kind {
    BS_ART_IO_CARD,     /* poster or title card (.card.jpg) */
    BS_ART_IO_CARD2,    /* landscape fanart card (.card2.jpg) */
    BS_ART_IO_BACKDROP, /* fanart backdrop (.backdrop.jpg) */
    BS_ART_IO_FALLBACK, /* the poster's blurred backdrop (.backdrop.jpg, 960x540) */
    BS_ART_IO_LOGO,     /* clearlogo (.logo.png) */
    BS_ART_IO_CHECK,    /* the pipeline's cache hit: its variants' sizes (have_all) */
    BS_ART_IO_CONVERT,  /* the pipeline's .card.jpg -> .card2.jpg conversion */
    BS_ART_IO_KINDS
} bs_art_io_kind;

typedef enum bs_art_io_stage {
    BS_ART_IO_STAT,   /* a file's size (the pipeline's checks) */
    BS_ART_IO_OPEN,   /* open() / CreateFileW */
    BS_ART_IO_READ,   /* fread to the end, buffer growth included */
    BS_ART_IO_CLOSE,  /* fclose */
    BS_ART_IO_DECODE, /* libjpeg / libpng / libwebp */
    BS_ART_IO_OTHER,  /* RGBA expand, mip levels; the conversion's bake and write */
    BS_ART_IO_UPLOAD, /* GL: the upload thread's calls plus its share of the batch's wait; the loop's steps */
    BS_ART_IO_STAGES
} bs_art_io_stage;

extern const char *const bs_art_io_kind_names[BS_ART_IO_KINDS];
extern const char *const bs_art_io_stage_names[BS_ART_IO_STAGES];

/* One load. ns per stage (saturating at about 4.3 s); `has` has bit 1 << stage
 * for each stage it went through. */
typedef struct bs_art_io_rec {
    uint32_t ns[BS_ART_IO_STAGES];
    uint8_t kind;
    uint8_t has;
} bs_art_io_rec;

#define BS_ART_IO_MAX 16384

/* ---- Recording (any thread) ---- */

/* Steady clock (CLOCK_MONOTONIC; QueryPerformanceCounter on Windows), ns.
 * On Windows it moves in 100 ns ticks (winpthreads' clock over a 10 MHz
 * QueryPerformanceFrequency), so a stage shorter than a tick (the pack's
 * in-memory index lookup) is often timed as 0: still recorded, and its
 * totals over many files come out right on average. */
uint64_t bs_art_io_now(void);
/* For tests: a clock that bs_art_io_now returns instead (NULL: the real
 * one). Set it while no other thread is timing. */
extern uint64_t (*bs_art_io_clock)(void);
/* Claims a record; -1 once the buffer is full (then every call taking the
 * slot does nothing). */
int bs_art_io_begin(bs_art_io_kind kind);
void bs_art_io_set_kind(int slot, bs_art_io_kind kind);
/* Adds ns to a stage of the record (atomically: the upload may come from
 * another thread than the load). */
void bs_art_io_add(int slot, bs_art_io_stage stage, uint64_t ns);
/* Records claimed so far (at most BS_ART_IO_MAX): a phase is the run of
 * records between two marks. */
size_t bs_art_io_mark(void);

/* ---- Summing up (pure) ---- */

typedef struct bs_art_io_cell {
    size_t n; /* records with this stage */
    double p50_ms, p95_ms, max_ms, total_ms;
} bs_art_io_cell;

typedef struct bs_art_io_summary {
    size_t files[BS_ART_IO_KINDS + 1]; /* records per kind; [BS_ART_IO_KINDS] = all */
    bs_art_io_cell cell[BS_ART_IO_KINDS + 1][BS_ART_IO_STAGES]; /* row BS_ART_IO_KINDS = all kinds */
    double total_ms;     /* every stage of every record */
    double open_read_ms; /* open + read */
    double file_io_ms;   /* stat + open + read + close */
    double open_read_share, file_io_share; /* of total_ms, 0-1 (0 when nothing was timed) */
    size_t dropped;      /* loads after the buffer filled (not in the figures) */
} bs_art_io_summary;

/* Sums up records [0, n). */
void bs_art_io_summarize(const bs_art_io_rec *recs, size_t n, bs_art_io_summary *out);
/* The same over the recorded buffer's [from, to) (marks), read atomically;
 * with_dropped says whether to report the loads dropped so far. */
void bs_art_io_summarize_marks(size_t from, size_t to, bool with_dropped, bs_art_io_summary *out);

/* One log line for a kind (BS_ART_IO_KINDS = all kinds): "card n=12: open
 * 0.01/0.02/0.05/0.12 read ..." (p50/p95/max/total ms per stage it has).
 * Returns the length written (snprintf's rules). */
int bs_art_io_format_kind(const bs_art_io_summary *s, int kind, char *buf, size_t size);
/* The headline: files, total ms, the open+read and file I/O shares. */
int bs_art_io_format_head(const bs_art_io_summary *s, char *buf, size_t size);

/* The exit log's block (`art io:` lines), over everything recorded. */
void bs_art_io_log(void);

#endif
