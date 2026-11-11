/*
 * Collapses repeated log lines (ticket 51). mpv can log the same line for
 * every frame ("[ffmpeg/video] hevc: Multiple Dolby Vision RPUs found in
 * one AU", 86 times in one film). The first of a run of identical lines
 * is logged; the rest are counted, and the count is logged as "repeated N
 * more times" when a different line comes, when the run goes quiet for
 * BS_LOG_REPEAT_QUIET_NS, or every BS_LOG_REPEAT_EVERY_NS while it goes
 * on. The same line again after a quiet spell is logged in full. Any
 * line, not one message in particular. Pure (the caller passes
 * the time), so tests/ui/ can check it.
 */
#ifndef BS_LOG_REPEAT_H
#define BS_LOG_REPEAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BS_LOG_REPEAT_LINE 512                   /* longer lines are always logged, never collapsed */
#define BS_LOG_REPEAT_QUIET_NS 2000000000LL      /* a run that stops: its count after 2 s */
#define BS_LOG_REPEAT_EVERY_NS 30000000000LL     /* a run that goes on: its count every 30 s */

typedef struct bs_log_repeat {
    char line[BS_LOG_REPEAT_LINE]; /* the line last logged; "" = none */
    int level;
    size_t count;     /* identical lines since it was logged (or since the last count) */
    int64_t last_ns;  /* when the latest of them came */
    int64_t since_ns; /* when the line, or the last count, was logged */
} bs_log_repeat;

/* A count to log: "<line> (repeated <count> more times)", at `level`. */
typedef struct bs_log_repeat_report {
    size_t count; /* 0 = nothing to log */
    int level;
    char line[BS_LOG_REPEAT_LINE];
} bs_log_repeat_report;

/* A line at `level` arrived at now_ns. True to log it; false when it was
 * counted instead. Fills *report (count 0 = none) with a count to log
 * first: the previous line's, or this line's periodic one. */
bool bs_log_repeat_feed(bs_log_repeat *r, int level, const char *line, int64_t now_ns,
                        bs_log_repeat_report *report);

/* Called when no line is waiting: the count of a run that has been quiet
 * for BS_LOG_REPEAT_QUIET_NS. True when *report holds one. */
bool bs_log_repeat_tick(bs_log_repeat *r, int64_t now_ns, bs_log_repeat_report *report);

/* The count still held, now (at the end of a file, or on quit), and
 * forgets the line. True when *report holds one. */
bool bs_log_repeat_flush(bs_log_repeat *r, bs_log_repeat_report *report);

#endif
