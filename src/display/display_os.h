/*
 * The Display backend (ADR 0011, ADR 0012): the few primitives the shared
 * Display restore policy needs from each OS. The policy itself (the marker
 * rules, the next-start backstop, Settle and destroy, the answer queue) is
 * written once over these, in src/display/backstop.c and
 * src/platform/display_port.c.
 *
 * Implementations, one per OS, picked in Meson:
 *   - display_os_linux.c: Wayland (kde_output_management_v2, wlr), over the
 *     library in display.h;
 *   - display_os_win32.c: ChangeDisplaySettingsExW, over display_win32.h,
 *     answering synchronously.
 *
 * Plain C over libc, like the rest of src/display/: no core headers, so the
 * Supervisor can link it.
 *
 * A Display has an id, unique among those attached, and a name for people
 * (Codex PX-3): on Linux both are the Wayland output name ("HDMI-A-2"); on
 * Windows the id is the device ("\\.\DISPLAY2") and the name the CCD
 * friendly name ("KYREL-AVR"), which two TVs of one model share. Every
 * call that takes a `display` takes either; on Windows ignoring ASCII
 * case, and a name several Displays share names the first Windows lists.
 * So a caller looks a Display up once and keeps to its id. A NULL or ""
 * `display` means the default Display (on Linux: the only enabled output,
 * else the primary; on Windows: the one the window is on, else the
 * primary).
 *
 * Displays coming and going (ticket 17) are pushed into the same queue as
 * GONE/BACK entries, by id: by the pump on Wayland (an output removed or
 * added), and on Windows by bs_display_os_displays_changed, which the loop
 * calls on SDL's display events (ticket 18).
 *
 * Mode changes are asynchronous. set_mode and restore_desktop return a
 * request id (> 0), or 0 when nothing was asked. Each answer, applied or
 * failed, goes into the caller's answer queue (bs_display_answers): read in
 * by bs_display_os_pump on Wayland, pushed at once by a backend that answers
 * synchronously. Single-threaded: one thread calls everything here; the
 * backend's own watcher only calls `wake`.
 */
#ifndef BS_DISPLAY_OS_H
#define BS_DISPLAY_OS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "display/mode_pick.h" /* bs_display_os_mode, BS_DISPLAY_NAME_MAX */

/* One Display as it is now. */
typedef struct bs_display_os_info {
    char id[BS_DISPLAY_NAME_MAX];   /* unique among the Displays attached (above) */
    char name[BS_DISPLAY_NAME_MAX]; /* for people: the log and the marker; "" if the OS gives none */
    char description[128];          /* make and model, for the log */
    bs_display_os_mode current;     /* with its hdr and wcg where the OS says (KDE) */
    size_t mode_count;              /* 0 when the backend didn't list them (Windows) */
    bool hdr_capable;               /* set_mode can turn its HDR on and off (ticket 03; KDE only) */
} bs_display_os_info;

/* ---- The answer queue (shared, answers.c) ------------------------------------ */

/* One entry of the queue: an answer to a set_mode or restore_desktop, or
 * (ticket 17, Display loss) a Display gone or back, by id, so the loop's
 * drain delivers both in the order they happened. */
typedef enum bs_display_answer_kind {
    BS_DISPLAY_ANSWER_RESULT, /* id, applied, reason */
    BS_DISPLAY_ANSWER_GONE,   /* display (its id): removed */
    BS_DISPLAY_ANSWER_BACK,   /* display (its id): added */
} bs_display_answer_kind;

typedef struct bs_display_answer {
    uint32_t id;
    bool applied;
    char reason[128]; /* the OS's failure reason, if it gave one */
    bs_display_answer_kind kind;
    char display[BS_DISPLAY_NAME_MAX]; /* GONE, BACK */
} bs_display_answer;

#define BS_DISPLAY_ANSWERS_MAX 32 /* room for a burst of hotplug events */

typedef struct bs_display_answers {
    bs_display_answer items[BS_DISPLAY_ANSWERS_MAX];
    size_t head, count;
} bs_display_answers;

/* Appends; when full, the oldest answer is dropped. */
void bs_display_answers_push(bs_display_answers *q, const bs_display_answer *a);
/* The oldest answer not yet taken. */
bool bs_display_answers_take(bs_display_answers *q, bs_display_answer *out);
/* Whether request `id`'s answer is queued (results only, as below). */
bool bs_display_answers_has(const bs_display_answers *q, uint32_t id);
/* The answer to request `id`, leaving the others queued. */
bool bs_display_answers_take_id(bs_display_answers *q, uint32_t id, bs_display_answer *out);

/* ---- The primitives (one implementation per OS) ------------------------------ */

typedef struct bs_display_os bs_display_os;

/* Connects; answers go into `answers`, which must outlive the connection.
 * NULL with *error set to a malloc'd sentence when there is nothing to talk
 * to (no compositor). */
bs_display_os *bs_display_os_open(bs_display_answers *answers, char **error);
/* The same, giving up (NULL, *error set) when the OS hasn't answered within
 * timeout_ms (< 0: never). The Supervisor's open (Codex PX-4). A backend
 * whose calls are synchronous OS calls (Windows) ignores the timeout. */
bs_display_os *bs_display_os_open_within(bs_display_answers *answers, int timeout_ms, char **error);
void bs_display_os_close(bs_display_os *os);

/* "KDE (kde_output_management_v2 v21)", "wlroots (...)" or "none". */
const char *bs_display_os_label(bs_display_os *os);
/* false when Displays may be listed but no mode can be set (gamescope,
 * X11, ...). */
bool bs_display_os_can_switch(bs_display_os *os);

/* The Display called `display` (NULL/"": the default) and its mode now.
 * false when there is no such Display or it is off (on Linux: a disabled
 * output, DC-19). */
bool bs_display_os_current_mode(bs_display_os *os, const char *display, bs_display_os_info *out);
/* The Display's mode that set_mode would set for `want`: same size, the
 * nearest rate within 0.5% (bs_display_modes_pick). false when it has
 * none. */
bool bs_display_os_find_mode(bs_display_os *os, const char *display, const bs_display_os_mode *want,
                             bs_display_os_mode *out);
/* Asks for `mode` (as find_mode picks it), and its hdr and wcg unless
 * KEEP (only on an hdr_capable Display; 0 otherwise). The request id, or
 * 0. */
uint32_t bs_display_os_set_mode(bs_display_os *os, const char *display, const bs_display_os_mode *mode);
/* Puts the Display back to its desktop mode. `old` is the mode the marker
 * recorded, with the HDR and WCG to put back (KEEP: leave them): the
 * Wayland backend asks for it; an OS that keeps the desktop mode itself
 * (Windows' registry mode) may ignore it. The request id, or 0. */
uint32_t bs_display_os_restore_desktop(bs_display_os *os, const char *display, const bs_display_os_mode *old);

/* Reads in what has arrived, without blocking, into the answer queue; with
 * wait_id > 0 it keeps reading until that request is answered or
 * timeout_ms passes. 0, or -1 once the connection is lost. Also tells the
 * watcher the loop has read what woke it. */
int bs_display_os_pump(bs_display_os *os, uint32_t wait_id, int timeout_ms);

/* The Displays may have changed (the loop saw one of SDL's display
 * events): a backend that can't watch them itself reads them again and
 * queues each Display gone or back by id (presence.h), then wakes the
 * loop. A no-op where the pump already reports them (Wayland). */
void bs_display_os_displays_changed(bs_display_os *os);

/* Starts (or with NULL stops) a watcher that calls `wake` from another
 * thread when something has arrived to pump. A backend that answers
 * synchronously may have none. false when the watcher couldn't start. */
bool bs_display_os_set_wake(bs_display_os *os, void (*wake)(void));
/* One extra call of `wake` about after_ms from now, whether or not anything
 * has arrived (the adapter's deadline on a request in flight). A later call
 * replaces an earlier one; 0 cancels. Does nothing without a watcher, and
 * in a backend that answers synchronously. */
void bs_display_os_wake_after(bs_display_os *os, int after_ms);
/* Why the last pump said -1, for one log line; "" when it never did. */
void bs_display_os_lost_reason(bs_display_os *os, char *out, size_t size);

#endif
