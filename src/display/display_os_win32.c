/*
 * The Display backend on Windows (display_os.h), over display_win32.h. A
 * Display's id is its \\.\DISPLAYn device, its name the CCD friendly name
 * (Codex PX-3: two TVs of one model share it); either is resolved at every
 * call. Switch and restore are synchronous:
 * the answer goes into the queue before the call returns, and the wake
 * (if any) tells the loop to drain it. There is no watcher thread: the
 * Displays going and coming back (ticket 18) are read again when the loop
 * hands over one of SDL's display events, and diffed by id against the
 * last read (presence.h).
 *
 * Every read of the Displays is a QueryDisplayConfig and an
 * EnumDisplayDevicesW walk on the loop thread, and listing the modes one
 * EnumDisplaySettingsExW call per mode (DC-14). A switch lists the modes
 * once: find_mode keeps its read and its pick, and the set_mode right
 * after it switches to that pick without reading them again.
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
    /* find_mode's read, for the set_mode that follows it (one use). */
    bs_display_win32_list found;
    const bs_display_win32 *found_display; /* in `found`; NULL: nothing kept */
    int found_pick;
    bs_display_os_mode found_mode; /* what find_mode gave */
};

static void forget_found(bs_display_os *os)
{
    bs_display_win32_list_free(&os->found);
    os->found_display = NULL;
}

/* Reads the Displays' ids into `present`, queueing what changed when `q`
 * is set. How many changed. */
static size_t read_present(bs_display_os *os, bs_display_answers *q)
{
    bs_display_win32_list list;
    bs_display_win32_list_read_names(&list);
    const char *names[BS_DISPLAY_PRESENCE_MAX];
    size_t n = 0;
    for (size_t i = 0; i < list.count && n < BS_DISPLAY_PRESENCE_MAX; i++)
        names[n++] = list.items[i].device;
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

bs_display_os *bs_display_os_open_within(bs_display_answers *answers, int timeout_ms, char **error)
{
    (void)timeout_ms; /* synchronous calls: nothing to wait for */
    return bs_display_os_open(answers, error);
}

void bs_display_os_close(bs_display_os *os)
{
    if (!os)
        return;
    forget_found(os);
    free(os);
}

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
        snprintf(out->id, sizeof out->id, "%s", d->device);
        snprintf(out->name, sizeof out->name, "%s", d->name);
        snprintf(out->description, sizeof out->description, "%s on %s", d->device, d->adapter);
    }
    bs_display_win32_list_free(&list);
    return d != NULL;
}

bool bs_display_os_find_mode(bs_display_os *os, const char *display, const bs_display_os_mode *want,
                             bs_display_os_mode *out)
{
    forget_found(os);
    bs_display_win32_list_read(&os->found);
    const bs_display_win32 *d = bs_display_win32_find(&os->found, display);
    int pick = d ? bs_display_modes_pick(d->modes, d->mode_count, want) : -1;
    if (pick < 0) {
        forget_found(os);
        return false;
    }
    /* The current mode is reported at its exact rate, so the policy sees
     * it as the one already set. */
    *out = pick == d->current_index ? d->current : d->modes[pick];
    os->found_display = d;
    os->found_pick = pick;
    os->found_mode = *out;
    return true;
}

static bool same_mode(const bs_display_os_mode *x, const bs_display_os_mode *y)
{
    return x->width == y->width && x->height == y->height && x->refresh_mhz == y->refresh_mhz;
}

/* Runs a switch (mode) or a restore (NULL) and queues its answer. A switch
 * to what find_mode just gave for the same Display uses its read; any
 * other lists the modes here, once. A restore needs the names alone.
 *
 * find_mode's read is taken out of `os` before Windows is called: a
 * WM_ENDSESSION delivered inside ChangeDisplaySettingsExW runs Settle,
 * whose restore comes back in here (Codex R3L-1), and must not free the
 * list this call is still using. */
static uint32_t change(bs_display_os *os, const char *display, const bs_display_os_mode *mode)
{
    bs_display_win32_list kept = os->found;
    const bs_display_win32 *kept_display = os->found_display;
    os->found = (bs_display_win32_list){0};
    os->found_display = NULL;
    bs_display_win32_list list = {0};
    const bs_display_win32 *d = NULL;
    int pick = -1;
    if (mode && kept_display && same_mode(mode, &os->found_mode) &&
        bs_display_win32_find(&kept, display) == kept_display) {
        d = kept_display;
        pick = os->found_pick;
    } else if (mode) {
        bs_display_win32_list_read(&list);
        d = bs_display_win32_find(&list, display);
        pick = d ? bs_display_modes_pick(d->modes, d->mode_count, mode) : -1;
    } else {
        bs_display_win32_list_read_names(&list);
        d = bs_display_win32_find(&list, display);
    }
    uint32_t id = 0;
    if (d) {
        id = ++os->next_id;
        if (!id)
            id = ++os->next_id;
        bs_display_answer a = {.id = id};
        if (mode && pick < 0)
            snprintf(a.reason, sizeof a.reason, "%s has no %dx%d mode at %.3f Hz", d->name, (int)mode->width,
                     (int)mode->height, mode->refresh_mhz / 1000.0);
        else
            a.applied = mode ? bs_display_win32_set_mode(d, pick, a.reason, sizeof a.reason)
                             : bs_display_win32_restore(d, a.reason, sizeof a.reason);
        bs_display_answers_push(os->answers, &a);
        if (os->wake)
            os->wake();
    }
    bs_display_win32_list_free(&list);
    bs_display_win32_list_free(&kept);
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
