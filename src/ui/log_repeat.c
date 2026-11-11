/* Collapsing repeated log lines; see log_repeat.h. */
#include "ui/log_repeat.h"

#include <string.h>

/* Moves the held count into *report and zeroes it. */
static bool take(bs_log_repeat *r, bs_log_repeat_report *report)
{
    report->count = r->count;
    report->level = r->level;
    memcpy(report->line, r->line, sizeof report->line);
    r->count = 0;
    return report->count > 0;
}

bool bs_log_repeat_feed(bs_log_repeat *r, int level, const char *line, int64_t now_ns,
                        bs_log_repeat_report *report)
{
    report->count = 0;
    size_t n = strlen(line);
    /* The same line after a quiet spell starts a new run, logged in full. */
    bool again = r->line[0] && level == r->level && now_ns - r->last_ns < BS_LOG_REPEAT_QUIET_NS;
    if (again && strcmp(line, r->line) == 0) {
        r->count++;
        r->last_ns = now_ns;
        if (now_ns - r->since_ns >= BS_LOG_REPEAT_EVERY_NS) {
            take(r, report);
            r->since_ns = now_ns;
        }
        return false;
    }
    if (r->count)
        take(r, report);
    if (n >= sizeof r->line) {
        r->line[0] = '\0'; /* too long to hold: logged every time */
    } else {
        memcpy(r->line, line, n + 1);
        r->level = level;
    }
    r->count = 0;
    r->last_ns = r->since_ns = now_ns;
    return true;
}

bool bs_log_repeat_tick(bs_log_repeat *r, int64_t now_ns, bs_log_repeat_report *report)
{
    report->count = 0;
    if (!r->count || now_ns - r->last_ns < BS_LOG_REPEAT_QUIET_NS)
        return false;
    /* The run stopped: the next one is logged again in full. */
    take(r, report);
    r->line[0] = '\0';
    return true;
}

bool bs_log_repeat_flush(bs_log_repeat *r, bs_log_repeat_report *report)
{
    report->count = 0;
    bool held = r->count && take(r, report);
    r->line[0] = '\0';
    return held;
}
