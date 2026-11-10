/* Which Displays are there; see presence.h. */
#include "display/presence.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static bool has(const bs_display_presence *p, const char *name)
{
    for (size_t i = 0; i < p->count; i++)
        if (strcmp(p->names[i], name) == 0)
            return true;
    return false;
}

static void push(bs_display_answers *q, bs_display_answer_kind kind, const char *name)
{
    bs_display_answer a = {.kind = kind};
    snprintf(a.display, sizeof a.display, "%s", name);
    bs_display_answers_push(q, &a);
}

size_t bs_display_presence_update(bs_display_presence *p, const char *const *names, size_t n,
                                  bs_display_answers *q)
{
    bs_display_presence now = {0};
    for (size_t i = 0; i < n && now.count < BS_DISPLAY_PRESENCE_MAX; i++) {
        /* Cut to fit as the answer would, so the names compare alike. */
        char name[BS_DISPLAY_NAME_MAX];
        snprintf(name, sizeof name, "%s", names[i] ? names[i] : "");
        if (name[0] && !has(&now, name))
            memcpy(now.names[now.count++], name, sizeof name);
    }
    size_t pushed = 0;
    if (q) {
        for (size_t i = 0; i < p->count; i++)
            if (!has(&now, p->names[i])) {
                push(q, BS_DISPLAY_ANSWER_GONE, p->names[i]);
                pushed++;
            }
        for (size_t i = 0; i < now.count; i++)
            if (!has(p, now.names[i])) {
                push(q, BS_DISPLAY_ANSWER_BACK, now.names[i]);
                pushed++;
            }
    }
    *p = now;
    return pushed;
}
