/* Which section of a loop pass held the loop; see loop_slow.h. */
#include "ui/loop_slow.h"

bool bs_loop_slow_feed(bs_loop_slow *t, bs_loop_section sec, double took_ms, double now_ms, bs_loop_slow_line *line)
{
    if ((unsigned)sec >= BS_SEC_COUNT || took_ms < BS_LOOP_SLOW_MS)
        return false;
    if (t->s[sec].last_log_ms > 0 && now_ms - t->s[sec].last_log_ms < BS_LOOP_SLOW_LOG_EVERY_MS) {
        t->s[sec].skipped++;
        if (took_ms > t->s[sec].worst_ms)
            t->s[sec].worst_ms = took_ms;
        return false;
    }
    line->skipped = t->s[sec].skipped;
    line->worst_ms = t->s[sec].skipped ? t->s[sec].worst_ms : 0;
    t->s[sec].skipped = 0;
    t->s[sec].worst_ms = 0;
    t->s[sec].last_log_ms = now_ms > 0 ? now_ms : 1e-9; /* 0 means never */
    return true;
}

const char *bs_loop_section_name(bs_loop_section sec)
{
    switch (sec) {
    case BS_SEC_EVENTS: return "SDL events";
    case BS_SEC_POLL_CORE: return "start-up news";
    case BS_SEC_TICK: return "the core's tick";
    case BS_SEC_RESTART: return "Try again";
    case BS_SEC_DRAIN_HTTP: return "the HTTP drain";
    case BS_SEC_DRAIN_FS: return "the file-probe drain";
    case BS_SEC_DRAIN_ART: return "the art drain";
    case BS_SEC_DRAIN_PLAYER: return "the Player drain";
    case BS_SEC_DRAIN_DISPLAY: return "the Display drain";
    case BS_SEC_RAISE: return "the raise";
    case BS_SEC_PADS: return "the pads";
    case BS_SEC_UPDATE: return "the renderer's update";
    case BS_SEC_PREWARM: return "prewarm";
    case BS_SEC_PUMP: return "the upload pump";
    case BS_SEC_DRAW: return "the draw";
    case BS_SEC_SWAP: return "the swap";
    case BS_SEC_AFTER_SWAP: return "after the first swap";
    case BS_SEC_COUNT: break;
    }
    return "a section of the loop";
}
