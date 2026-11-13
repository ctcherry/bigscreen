/*
 * The Display backend on Windows (display_os.h), over display_win32.h. A
 * Display is named by its CCD friendly name and resolved to its
 * \\.\DISPLAYn device at every call. Switch and restore are synchronous:
 * the answer goes into the queue before the call returns, and the wake
 * (if any) tells the loop to drain it. There is no watcher thread: the
 * Displays going and coming back (ticket 18) are read again when the loop
 * hands over one of SDL's display events, and diffed by name against the
 * last read (presence.h).
 */
#include "display/display_os.h"

#include <stdio.h>
#include <stdlib.h>

#include "display/display_win32.h"
#include "display/mode_rules.h"
#include "display/presence.h"

struct bs_display_os {
    bs_display_answers *answers;
    uint32_t next_id;
    void (*wake)(void);
    bs_display_presence present; /* the Displays at the last read */
};

/* Reads the Displays' names into `present`, queueing what changed when
 * `q` is set. How many changed. */
static size_t read_present(bs_display_os *os, bs_display_answers *q)
{
    bs_display_win32_list list;
    bs_display_win32_list_read_names(&list);
    const char *names[BS_DISPLAY_PRESENCE_MAX];
    size_t n = 0;
    for (size_t i = 0; i < list.count && n < BS_DISPLAY_PRESENCE_MAX; i++)
        names[n++] = list.items[i].name;
    size_t changed = bs_display_presence_update(&os->present, names, n, q);
    bs_display_win32_list_free(&list);
    return changed;
}

bs_display_os *bs_display_os_open(bs_display_answers *answers, char **error)
{
    (void)error; /* Windows always has something to ask */
    bs_display_os *os = calloc(1, sizeof *os);
    if (!os)
        abort();
    os->answers = answers;
    read_present(os, NULL);
    return os;
}

void bs_display_os_close(bs_display_os *os) { free(os); }

const char *bs_display_os_label(bs_display_os *os)
{
    (void)os;
    return "Windows (ChangeDisplaySettingsExW, exact rates from QueryDisplayConfig)";
}

/* Only find_mode reads the modes (display_win32.h): the rest are asked at
 * start-up and on every display event, and need the names and current
 * modes alone. */
bool bs_display_os_can_switch(bs_display_os *os)
{
    (void)os;
    bs_display_win32_list list;
    bs_display_win32_list_read_names(&list);
    bool any = list.count > 0;
    bs_display_win32_list_free(&list);
    return any;
}

bool bs_display_os_current_mode(bs_display_os *os, const char *display, bs_display_os_info *out)
{
    (void)os;
    bs_display_win32_list list;
    bs_display_win32_list_read_names(&list);
    const bs_display_win32 *d = bs_display_win32_find(&list, display);
    if (d) {
        *out = (bs_display_os_info){.current = d->current}; /* modes not read: mode_count 0 */
        snprintf(out->name, sizeof out->name, "%s", d->name);
        snprintf(out->description, sizeof out->description, "%s on %s", d->device, d->adapter);
    }
    bs_display_win32_list_free(&list);
    return d != NULL;
}

bool bs_display_os_find_mode(bs_display_os *os, const char *display, const bs_display_os_mode *want,
                             bs_display_os_mode *out)
{
    (void)os;
    bs_display_win32_list list;
    bs_display_win32_list_read(&list);
    const bs_display_win32 *d = bs_display_win32_find(&list, display);
    int pick = d ? bs_display_modes_pick(d->modes, d->mode_count, want) : -1;
    if (pick >= 0) {
        /* The current mode is reported at its exact rate, so the policy
         * sees it as the one already set. */
        *out = pick == d->current_index ? d->current : d->modes[pick];
    }
    bs_display_win32_list_free(&list);
    return pick >= 0;
}

/* Runs a switch (mode) or a restore (NULL) and queues its answer. */
static uint32_t change(bs_display_os *os, const char *display, const bs_display_os_mode *mode)
{
    bs_display_win32_list list;
    bs_display_win32_list_read_names(&list); /* set_mode reads the modes it picks from */
    const bs_display_win32 *d = bs_display_win32_find(&list, display);
    uint32_t id = 0;
    if (d) {
        id = ++os->next_id;
        if (!id)
            id = ++os->next_id;
        bs_display_answer a = {.id = id};
        a.applied = mode ? bs_display_win32_set_mode(d, mode, a.reason, sizeof a.reason)
                         : bs_display_win32_restore(d, a.reason, sizeof a.reason);
        bs_display_answers_push(os->answers, &a);
        if (os->wake)
            os->wake();
    }
    bs_display_win32_list_free(&list);
    return id;
}

uint32_t bs_display_os_set_mode(bs_display_os *os, const char *display, const bs_display_os_mode *mode)
{
    return change(os, display, mode);
}

/* Windows keeps the desktop mode in the registry: `old` is only for the
 * log, the marker and `display-modes`. */
uint32_t bs_display_os_restore_desktop(bs_display_os *os, const char *display, const bs_display_os_mode *old)
{
    (void)old;
    return change(os, display, NULL);
}

/* Every answer is already queued. */
int bs_display_os_pump(bs_display_os *os, uint32_t wait_id, int timeout_ms)
{
    (void)os;
    (void)wait_id;
    (void)timeout_ms;
    return 0;
}

void bs_display_os_displays_changed(bs_display_os *os)
{
    if (read_present(os, os->answers) && os->wake)
        os->wake();
}

bool bs_display_os_set_wake(bs_display_os *os, void (*wake)(void))
{
    os->wake = wake;
    return true;
}

/* Every answer comes inside set_mode: no deadline to wake for. */
void bs_display_os_wake_after(bs_display_os *os, int after_ms)
{
    (void)os;
    (void)after_ms;
}

/* There is no connection to lose. */
void bs_display_os_lost_reason(bs_display_os *os, char *out, size_t size)
{
    (void)os;
    if (size)
        out[0] = '\0';
}
