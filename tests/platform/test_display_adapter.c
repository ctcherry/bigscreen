/* The shared Display restore policy (ADR 0011, ADR 0012) over a fake
 * Display backend: the marker rules (src/platform/display_port.c), the
 * next-start backstop (src/display/backstop.c) and the answer queue
 * (src/display/answers.c). The fake stands in for display_os_linux.c (or
 * Windows' backend): it answers on the next pump, as Wayland does, or at
 * once, as Windows does. It can also take a request and never answer
 * (applied or not), lose its connection, and fail to open again, for the
 * adapter's deadline and reconnect (DC-6), on a test clock. */
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../test.h"
#include "core/log.h"
#include "osfile_test_os.h"
#include "display/backstop.h"
#include "display/display_os.h"
#include "display/marker.h"
#include "display/presence.h"
#include "platform/display_port.h"
#include "platform/refresh_count.h"

/* ---- The fake backend ------------------------------------------------------- */

#define MAX_MODES 8

static struct fake {
    bool fail_open;
    bool can_switch;
    double slow_ms;       /* each set_mode and restore_desktop takes this long on the test clock (Windows: ~1 s) */
    const char *name;     /* the one Display; also the default */
    bs_display_os_mode current;
    bs_display_os_mode modes[MAX_MODES];
    size_t mode_count;
    bool sync;            /* answer inside set_mode (Windows) instead of on the next pump */
    bool silent;          /* apply, and never answer */
    bool drop;            /* take the request, change nothing, never answer */
    bool lost;            /* the connection is gone: the pump says -1 (until the next open) */
    bool fail_reopen;     /* the second and later opens fail */
    int opens;
    int wake_after_ms;    /* the last bs_display_os_wake_after */
    const char *lost_reason;
    bool refuse;          /* set_mode and restore_desktop ask nothing */
    bool hdr_capable;     /* HDR output's ticket 03: the Display can turn HDR on (current.hdr/wcg its state) */
    bool next_fails;      /* the next answer is "failed" */
    bool gone;            /* the Display is unplugged (ticket 17) */
    bool reads_on_change; /* gone/back found by reading again when told (Windows, ticket 18) */
    const char *other;    /* another Display, or NULL */
    bool other_default;   /* the default is `other` (Windows: the window moved there) */
    bool windows_ids;     /* Windows' naming (PX-3): ids are \\.\DISPLAY1 (`name`) and \\.\DISPLAY2
                           * (`other`), names and ids match ignoring case, and a name both share
                           * is the first's */
    int changed_calls;
    bs_display_presence present;
    /* What was asked. */
    int sets, restores;
    bs_display_os_mode last_asked;
    char last_display[BS_DISPLAY_NAME_MAX];
    bool marker_there_when_asked;
    const char *marker_path; /* checked at each ask */
    /* An answer on its way. */
    bool in_flight;
    bs_display_answer wire;
    uint32_t next_id;
    bs_display_answers *answers;
    void (*wake)(void);
    /* The open beside the window (create_beside): who opened, and a hold
     * that keeps the open waiting until the test lets it go. */
    pthread_t open_thread;
    atomic_bool hold_open, open_entered, open_done;
} fake;

struct bs_display_os {
    int unused;
};
static bs_display_os the_os;

/* The adapter's clock (bs_display_adapter_clock_hook), moved by hand. */
static double test_now;
static double test_clock(void) { return test_now; }

/* Log lines containing `log_watch`, counted (and still printed). */
static const char *log_watch;
static int log_seen;
static char log_match[512]; /* the last line that matched, whole */

static void log_sink(void *self, bs_log_level level, const char *module, const char *message)
{
    fprintf(stderr, "%s: %s: %s\n", bs_log_level_name(level), module, message);
    if (log_watch && strstr(message, log_watch)) {
        log_seen++;
        snprintf(log_match, sizeof log_match, "%s", message);
    }
}

/* The boot id the adapter reads for the switch count (ticket 261): none
 * (the count off, as on Windows) unless a test sets one. */
static const char *test_boot_id;
static const char *boot_id_hook(void) { return test_boot_id; }

static void watch_log(const char *text)
{
    log_watch = text;
    log_seen = 0;
    log_match[0] = '\0';
}

static void fake_reset(void)
{
    test_now = 1000;
    log_watch = NULL;
    fake = (struct fake){
        .can_switch = true,
        .name = "HDMI-A-2",
        .current = {.width = 3840, .height = 2160, .refresh_mhz = 60000, .preferred = false, .interlaced = false},
        .modes = {{.width = 3840, .height = 2160, .refresh_mhz = 60000, .preferred = false, .interlaced = false},
                  {.width = 3840, .height = 2160, .refresh_mhz = 59940, .preferred = false, .interlaced = false},
                  {.width = 3840, .height = 2160, .refresh_mhz = 24000, .preferred = false, .interlaced = false},
                  {.width = 3840, .height = 2160, .refresh_mhz = 23976, .preferred = false, .interlaced = false}},
        .mode_count = 4,
        .next_id = 1,
    };
}

static bool exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

/* The Displays as slots: 0 is `name`, 1 is `other`. */
static const char *slot_name(int s) { return s ? fake.other : fake.name; }
static const char *slot_id(int s)
{
    if (!fake.windows_ids)
        return slot_name(s);
    return s ? "\\\\.\\DISPLAY2" : "\\\\.\\DISPLAY1";
}
static bool slot_there(int s) { return s ? fake.other != NULL : !fake.gone; }

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }

static bool same_name(const char *a, const char *b)
{
    if (!fake.windows_ids)
        return strcmp(a, b) == 0;
    for (; *a && *b; a++, b++)
        if (lower(*a) != lower(*b))
            return false;
    return *a == *b;
}

/* The slot `display` names (NULL or "": the default), or -1 when it isn't
 * there. */
static int slot_of(const char *display)
{
    if (!display || !display[0])
        return fake.other_default && fake.other ? 1 : fake.gone ? -1 : 0;
    for (int s = 0; s < 2; s++)
        if (slot_there(s) && (same_name(display, slot_name(s)) || same_name(display, slot_id(s))))
            return s;
    return -1;
}

static bool names_ours(const char *display) { return slot_of(display) >= 0; }

/* The Displays there now, diffed into `q` by id (Windows' way, presence.h). */
static size_t fake_read(bs_display_answers *q)
{
    const char *names[2];
    size_t n = 0;
    for (int s = 0; s < 2; s++)
        if (slot_there(s))
            names[n++] = slot_id(s);
    return bs_display_presence_update(&fake.present, names, n, q);
}

bs_display_os *bs_display_os_open(bs_display_answers *answers, char **error)
{
    fake.open_thread = pthread_self();
    atomic_store(&fake.open_entered, true);
    while (atomic_load(&fake.hold_open))
        nanosleep(&(struct timespec){0, 1000000}, NULL);
    atomic_store(&fake.open_done, true);
    fake.opens++;
    if (fake.fail_open || (fake.fail_reopen && fake.opens > 1)) {
        *error = strdup("no compositor");
        return NULL;
    }
    fake.answers = answers;
    fake.lost = false; /* a new connection */
    fake_read(NULL);
    return &the_os;
}

/* An answer on its way is lost with the connection. */
void bs_display_os_close(bs_display_os *os)
{
    fake.answers = NULL;
    fake.in_flight = false;
    fake.wake = NULL;
    fake.wake_after_ms = 0;
}
const char *bs_display_os_label(bs_display_os *os) { return "fake"; }
bool bs_display_os_can_switch(bs_display_os *os) { return fake.can_switch; }

bool bs_display_os_current_mode(bs_display_os *os, const char *display, bs_display_os_info *out)
{
    if (!names_ours(display))
        return false;
    int slot = slot_of(display);
    *out = (bs_display_os_info){.current = fake.current, .mode_count = fake.mode_count, .hdr_capable = fake.hdr_capable};
    snprintf(out->id, sizeof out->id, "%s", slot_id(slot));
    snprintf(out->name, sizeof out->name, "%s", slot_name(slot));
    snprintf(out->description, sizeof out->description, "Fake TV");
    return true;
}

bool bs_display_os_find_mode(bs_display_os *os, const char *display, const bs_display_os_mode *want,
                             bs_display_os_mode *out)
{
    if (!names_ours(display))
        return false;
    for (size_t i = 0; i < fake.mode_count; i++) {
        const bs_display_os_mode *m = &fake.modes[i];
        if (m->width == want->width && m->height == want->height && m->refresh_mhz == want->refresh_mhz) {
            *out = *m;
            return true;
        }
    }
    return false;
}

static uint32_t asked(const char *display, const bs_display_os_mode *mode)
{
    test_now += fake.slow_ms;
    if (fake.refuse)
        return 0;
    fake.last_asked = *mode;
    snprintf(fake.last_display, sizeof fake.last_display, "%s", display ? display : "");
    fake.marker_there_when_asked = fake.marker_path && exists(fake.marker_path);
    uint32_t id = fake.next_id++;
    if (fake.drop)
        return id;
    bool applied = !fake.next_fails;
    fake.next_fails = false;
    if (applied) {
        bs_display_os_mode was = fake.current;
        fake.current = *mode;
        if (!mode->hdr)
            fake.current.hdr = was.hdr; /* KEEP leaves it */
        if (!mode->wcg)
            fake.current.wcg = was.wcg;
    }
    if (fake.silent)
        return id;
    bs_display_answer a = {.id = id, .applied = applied};
    if (!applied)
        snprintf(a.reason, sizeof a.reason, "nope");
    if (fake.sync) {
        bs_display_answers_push(fake.answers, &a);
    } else {
        fake.wire = a;
        fake.in_flight = true;
    }
    return id;
}

uint32_t bs_display_os_set_mode(bs_display_os *os, const char *display, const bs_display_os_mode *mode)
{
    fake.sets++;
    return asked(display, mode);
}

uint32_t bs_display_os_restore_desktop(bs_display_os *os, const char *display, const bs_display_os_mode *old)
{
    fake.restores++;
    return asked(display, old);
}

int bs_display_os_pump(bs_display_os *os, uint32_t wait_id, int timeout_ms)
{
    if (fake.in_flight) {
        bs_display_answers_push(fake.answers, &fake.wire);
        fake.in_flight = false;
    }
    return fake.lost ? -1 : 0;
}

void bs_display_os_wake_after(bs_display_os *os, int after_ms) { fake.wake_after_ms = after_ms; }

void bs_display_os_lost_reason(bs_display_os *os, char *out, size_t size)
{
    snprintf(out, size, "%s", fake.lost ? (fake.lost_reason ? fake.lost_reason : "the compositor closed the connection") : "");
}

void bs_display_os_displays_changed(bs_display_os *os)
{
    fake.changed_calls++;
    if (fake.reads_on_change && fake_read(fake.answers) && fake.wake)
        fake.wake();
}

bool bs_display_os_set_wake(bs_display_os *os, void (*wake)(void))
{
    fake.wake = wake;
    return true;
}

/* ---- Helpers ---------------------------------------------------------------- */

/* A new temp folder, by this OS's calls (osfile_test_os.h). */
static char *temp_dir(void) { return osfile_test_temp_dir(); }

static void write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    CHECK(f != NULL);
    fputs(text, f);
    fclose(f);
}

typedef struct world {
    char *dir;
    char *marker;
    bs_display_adapter *a;
    const bs_display_port *port;
    int applied, failed;
    char changes[256]; /* "-NAME" gone, "+NAME" back, in order */
    int moves;         /* the mode changed under us (ticket 241) */
    bs_display_mode moved_to;
    char moved_display[BS_DISPLAY_NAME_MAX];
} world;

static void deliver(void *ctx, bool applied)
{
    world *w = ctx;
    if (applied)
        w->applied++;
    else
        w->failed++;
}

static void world_begin(world *w)
{
    *w = (world){0};
    w->dir = temp_dir();
    w->marker = bs_display_marker_path(w->dir);
    fake.marker_path = w->marker;
}

static void world_create(world *w)
{
    w->a = bs_display_adapter_create(w->dir, NULL);
    w->port = bs_display_adapter_port(w->a);
}

static void world_end(world *w)
{
    bs_display_adapter_destroy(w->a);
    unlink(w->marker);
    osfile_test_remove_dir(w->dir);
    free(w->marker);
    free(w->dir);
}

static void change(void *ctx, bool back, const char *display)
{
    world *w = ctx;
    size_t n = strlen(w->changes);
    snprintf(w->changes + n, sizeof w->changes - n, "%s%s", back ? "+" : "-", display);
}

static void moved(void *ctx, const char *display, const bs_display_mode *mode)
{
    world *w = ctx;
    w->moves++;
    w->moved_to = *mode;
    snprintf(w->moved_display, sizeof w->moved_display, "%s", display);
}

static size_t drain(world *w) { return bs_display_adapter_drain(w->a, deliver, change, moved, w); }

/* The backend reports a Display gone or back. */
static void hotplug(bool back, const char *display)
{
    bs_display_answer a = {.kind = back ? BS_DISPLAY_ANSWER_BACK : BS_DISPLAY_ANSWER_GONE};
    snprintf(a.display, sizeof a.display, "%s", display);
    bs_display_answers_push(fake.answers, &a);
}

static const bs_display_mode FILM = {.width = 3840, .height = 2160, .refresh_hz = 23.976};
static const bs_display_mode DESKTOP = {.width = 3840, .height = 2160, .refresh_hz = 60};

/* ---- The marker rules ------------------------------------------------------- */

static void test_a_switch_writes_the_display_and_old_mode_before_asking(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    bs_display_mode now;
    CHECK(w.port->current_mode(w.port->self, &now));
    CHECK_INT(now.refresh_hz == 60, 1);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK(fake.marker_there_when_asked);
    CHECK_INT(fake.last_asked.refresh_mhz, 23976);
    CHECK_STR(fake.last_display, "HDMI-A-2");
    bs_display_marker m;
    CHECK_INT(bs_display_marker_read(w.marker, &m), 0);
    CHECK_STR(m.display, "HDMI-A-2");
    CHECK_INT(m.refresh_mhz, 60000);
    CHECK_INT(m.width, 3840);
    /* One request at a time. */
    CHECK(!w.port->request_mode(w.port->self, &DESKTOP));
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.applied, 1);
    CHECK(exists(w.marker)); /* switched: the marker stays until the restore */
    /* A second switch keeps the mode from before the first. */
    bs_display_mode pal = {.width = 3840, .height = 2160, .refresh_hz = 24};
    CHECK(w.port->request_mode(w.port->self, &pal));
    drain(&w);
    CHECK_INT(bs_display_marker_read(w.marker, &m), 0);
    CHECK_INT(m.refresh_mhz, 60000);
    /* The restore deletes it once applied. */
    CHECK(w.port->restore_mode(w.port->self, &DESKTOP));
    CHECK(exists(w.marker));
    CHECK_INT((int)drain(&w), 1);
    CHECK(!exists(w.marker));
    CHECK_INT(fake.current.refresh_mhz, 60000);
    world_end(&w);
}

/* HDR output's ticket 03: turning HDR on records the HDR and WCG to put
 * back, also into a marker an earlier rate switch wrote (keeping its
 * mode); the restore puts both back. HDR alone is a switch too. */
static void test_turning_hdr_on_records_it_in_the_marker_and_the_restore_puts_it_back(void)
{
    fake_reset();
    fake.hdr_capable = true;
    fake.current.hdr = BS_DISPLAY_FLAG_OFF;
    fake.current.wcg = BS_DISPLAY_FLAG_OFF;
    world w;
    world_begin(&w);
    world_create(&w);
    bs_display_mode now;
    CHECK(w.port->current_mode(w.port->self, &now));
    CHECK(now.hdr_capable);
    CHECK_INT(now.hdr, BS_DISPLAY_HDR_OFF);
    /* A rate switch first: no HDR in the marker. */
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK_INT(fake.last_asked.hdr, BS_DISPLAY_FLAG_KEEP);
    drain(&w);
    bs_display_marker m;
    CHECK_INT(bs_display_marker_read(w.marker, &m), 0);
    CHECK_INT(m.hdr, BS_DISPLAY_FLAG_KEEP);
    /* Then HDR on alone, at the rate it has: the marker gains it. */
    bs_display_mode hdr_on = FILM;
    hdr_on.hdr = BS_DISPLAY_HDR_ON;
    CHECK(w.port->request_mode(w.port->self, &hdr_on));
    CHECK_INT(fake.last_asked.hdr, BS_DISPLAY_FLAG_ON);
    CHECK_INT(fake.last_asked.refresh_mhz, 23976);
    drain(&w);
    CHECK_INT(bs_display_marker_read(w.marker, &m), 0);
    CHECK_INT(m.refresh_mhz, 60000); /* the mode from before the first switch */
    CHECK_INT(m.hdr, BS_DISPLAY_FLAG_OFF);
    CHECK_INT(m.wcg, BS_DISPLAY_FLAG_OFF);
    CHECK_INT(fake.current.hdr, BS_DISPLAY_FLAG_ON);
    /* As KWin may: WCG went on with HDR. The restore puts both back. */
    fake.current.wcg = BS_DISPLAY_FLAG_ON;
    bs_display_mode back = DESKTOP;
    back.hdr = BS_DISPLAY_HDR_OFF;
    CHECK(w.port->restore_mode(w.port->self, &back));
    CHECK_INT(fake.last_asked.hdr, BS_DISPLAY_FLAG_OFF);
    CHECK_INT(fake.last_asked.wcg, BS_DISPLAY_FLAG_OFF);
    drain(&w);
    CHECK(!exists(w.marker));
    CHECK_INT(fake.current.hdr, BS_DISPLAY_FLAG_OFF);
    CHECK_INT(fake.current.refresh_mhz, 60000);
    /* A Display that can't: HDR is dropped, and HDR alone asks nothing. */
    fake.hdr_capable = false;
    bs_display_mode just_hdr = DESKTOP;
    just_hdr.hdr = BS_DISPLAY_HDR_ON;
    CHECK(!w.port->request_mode(w.port->self, &just_hdr));
    world_end(&w);
}

/* A restore that only turns HDR back off and gets no answer: the Display
 * is at the mode asked for, but HDR is still on, so it failed and the
 * marker stays (ticket 03). */
static void test_an_unanswered_hdr_restore_with_hdr_still_on_keeps_the_marker(void)
{
    fake_reset();
    fake.hdr_capable = true;
    fake.current.hdr = BS_DISPLAY_FLAG_OFF;
    world w;
    world_begin(&w);
    world_create(&w);
    bs_display_mode hdr_on = DESKTOP;
    hdr_on.hdr = BS_DISPLAY_HDR_ON;
    CHECK(w.port->request_mode(w.port->self, &hdr_on));
    drain(&w);
    CHECK_INT(fake.current.hdr, BS_DISPLAY_FLAG_ON);
    fake.drop = true;
    bs_display_mode back = DESKTOP;
    back.hdr = BS_DISPLAY_HDR_OFF;
    CHECK(w.port->restore_mode(w.port->self, &back));
    test_now += 12000;
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.failed, 1);
    CHECK(exists(w.marker));
    bs_display_marker m;
    CHECK_INT(bs_display_marker_read(w.marker, &m), 0);
    CHECK_INT(m.hdr, BS_DISPLAY_FLAG_OFF);
    world_end(&w);
}

static void test_a_marker_that_cannot_be_written_refuses_the_switch(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    w.a = bs_display_adapter_create("/nonexistent-bigscreen-dir", NULL);
    w.port = bs_display_adapter_port(w.a);
    CHECK(!w.port->request_mode(w.port->self, &FILM));
    CHECK_INT(fake.sets, 0);
    CHECK_INT(fake.current.refresh_mhz, 60000);
    world_end(&w);
}

static void test_a_failed_switch_deletes_the_marker_it_wrote(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    fake.next_fails = true;
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK(exists(w.marker));
    drain(&w);
    CHECK_INT(w.failed, 1);
    CHECK(!exists(w.marker)); /* nothing changed */
    /* And a switch nothing was asked for leaves none either. */
    fake.refuse = true;
    CHECK(!w.port->request_mode(w.port->self, &FILM));
    CHECK(!exists(w.marker));
    world_end(&w);
}

static void test_no_switch_and_no_marker_when_the_mode_is_already_set_or_missing(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    CHECK(!w.port->request_mode(w.port->self, &DESKTOP)); /* already there */
    bs_display_mode none = {.width = 1920, .height = 1080, .refresh_hz = 50};
    CHECK(!w.port->request_mode(w.port->self, &none)); /* no such mode */
    CHECK_INT(fake.sets, 0);
    CHECK(!exists(w.marker));
    world_end(&w);
}

static void test_nothing_is_switched_where_the_backend_cannot(void)
{
    fake_reset();
    fake.can_switch = false;
    world w;
    world_begin(&w);
    world_create(&w);
    bs_display_mode now;
    CHECK(!w.port->current_mode(w.port->self, &now));
    CHECK(!w.port->request_mode(w.port->self, &FILM));
    CHECK_INT(fake.sets, 0);
    world_end(&w);

    fake_reset();
    fake.fail_open = true;
    world_begin(&w);
    world_create(&w);
    CHECK(!w.port->current_mode(w.port->self, &now));
    CHECK(!w.port->request_mode(w.port->self, &FILM));
    CHECK_INT((int)drain(&w), 0);
    world_end(&w);
}

/* ---- The answer queue ------------------------------------------------------- */

static void test_answers_given_at_once_are_delivered_by_the_drain(void)
{
    fake_reset();
    fake.sync = true; /* as Windows answers */
    world w;
    world_begin(&w);
    world_create(&w);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK_INT(w.applied, 0); /* not from inside the request */
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.applied, 1);
    CHECK(w.port->restore_mode(w.port->self, &DESKTOP));
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.applied, 2);
    CHECK(!exists(w.marker));
    world_end(&w);
}

/* Ticket 228: the loop's bracket around each request to the backend. */
static struct timed {
    int enters, leaves, depth;
    int calls_at_enter, calls_inside; /* set_mode and restore_desktop calls, all told / inside the bracket */
    double t_enter, inside_ms;
} timed;

static void timed_enter(void *ctx)
{
    CHECK(ctx == &timed);
    timed.enters++;
    if (timed.depth++ == 0) {
        timed.t_enter = test_now;
        timed.calls_at_enter = fake.sets + fake.restores;
    }
}

static void timed_leave(void *ctx)
{
    CHECK(ctx == &timed);
    timed.leaves++;
    if (--timed.depth == 0) {
        timed.inside_ms += test_now - timed.t_enter;
        timed.calls_inside += fake.sets + fake.restores - timed.calls_at_enter;
    }
}

static void test_a_slow_synchronous_switch_is_bracketed_for_the_loop(void)
{
    fake_reset();
    fake.sync = true;     /* as Windows answers */
    fake.slow_ms = 995;   /* ChangeDisplaySettingsExW through winbox's AVR */
    timed = (struct timed){0};
    world w;
    world_begin(&w);
    world_create(&w);
    bs_display_adapter_set_timing(w.a, timed_enter, timed_leave, &timed);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK_INT(timed.enters, 1);
    CHECK_INT(timed.leaves, 1);
    CHECK_INT(timed.calls_inside, 1); /* the backend's call, inside the bracket */
    CHECK_NUM(timed.inside_ms, 995, 0.001);
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(timed.enters, 1); /* the drain asks nothing of the backend */
    /* Stop's put-back. */
    CHECK(w.port->restore_mode(w.port->self, &DESKTOP));
    CHECK_INT(timed.leaves, 2);
    CHECK_INT(timed.calls_inside, 2);
    CHECK_NUM(timed.inside_ms, 1990, 0.001);
    drain(&w);
    /* A leftover marker's put-back too (Settle here; the Display back). */
    CHECK(w.port->request_mode(w.port->self, &FILM));
    drain(&w);
    bs_display_adapter_settle(w.a);
    CHECK_INT(fake.restores, 2);
    CHECK_INT(timed.leaves, 4);
    CHECK_INT(timed.calls_inside, 4);
    CHECK_NUM(timed.inside_ms, 4 * 995, 0.001);
    CHECK_INT(timed.depth, 0);
    world_end(&w);

    /* Taken off: nothing is called. */
    fake_reset();
    timed = (struct timed){0};
    world_begin(&w);
    world_create(&w);
    bs_display_adapter_set_timing(w.a, timed_enter, timed_leave, &timed);
    bs_display_adapter_set_timing(w.a, NULL, NULL, NULL);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK_INT(timed.enters, 0);
    bs_display_adapter_set_timing(NULL, timed_enter, timed_leave, &timed); /* NULL adapter: fine */
    world_end(&w);
}

static void test_answers_to_requests_not_in_flight_are_dropped(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    bs_display_answer stray = {.id = 99, .applied = true};
    bs_display_answers_push(fake.answers, &stray);
    CHECK_INT((int)drain(&w), 0);
    CHECK_INT(w.applied, 0);
    world_end(&w);
}

static void test_the_queue_keeps_order_and_drops_the_oldest_when_full(void)
{
    bs_display_answers q = {0};
    bs_display_answer a;
    CHECK(!bs_display_answers_take(&q, &a));
    for (uint32_t id = 1; id <= BS_DISPLAY_ANSWERS_MAX + 2; id++)
        bs_display_answers_push(&q, &(bs_display_answer){.id = id, .applied = id % 2});
    CHECK(!bs_display_answers_has(&q, 2)); /* the two oldest went */
    CHECK(bs_display_answers_has(&q, 3));
    CHECK(bs_display_answers_take_id(&q, 5, &a));
    CHECK_INT((int)a.id, 5);
    CHECK(!bs_display_answers_has(&q, 5));
    uint32_t expect = 3;
    while (bs_display_answers_take(&q, &a)) {
        CHECK_INT((int)a.id, (int)expect);
        expect += expect == 4 ? 2 : 1;
    }
    CHECK_INT((int)expect, BS_DISPLAY_ANSWERS_MAX + 3);
}

/* ---- Settle and destroy ----------------------------------------------------- */

static void test_settle_waits_for_a_switch_in_flight_then_puts_the_mode_back(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    bs_display_adapter_settle(w.a); /* the quit path, before "closing" */
    CHECK_INT(fake.restores, 1);
    CHECK_INT(fake.last_asked.refresh_mhz, 60000);
    CHECK_INT(fake.current.refresh_mhz, 60000);
    CHECK(!exists(w.marker));
    /* Repeatable: nothing is left to do. */
    bs_display_adapter_settle(w.a);
    CHECK_INT(fake.restores, 1);
    world_end(&w);
}

static void test_destroy_puts_back_a_mode_still_switched(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    drain(&w);
    CHECK_INT(fake.current.refresh_mhz, 23976);
    bs_display_adapter_destroy(w.a);
    w.a = NULL;
    CHECK_INT(fake.current.refresh_mhz, 60000);
    CHECK(!exists(w.marker));
    world_end(&w);
}

static void test_a_failed_restore_at_exit_keeps_the_marker(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    drain(&w);
    fake.silent = true; /* a stuck compositor */
    bs_display_adapter_settle(w.a);
    CHECK(exists(w.marker)); /* for the supervisor, or the next start */
    world_end(&w);
}

/* Ticket 240: a quit straight from a film asks the restore as the window
 * closes, and nothing drains the answer for the core after that, so
 * settle's line is the only record of how it went. Windows answers inside
 * the request (fake.sync), as on winbox; then a failure, and no answer. */
static void exit_answer_is_logged(bool sync, bool fails, bool silent, const char *line)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    fake.sync = sync;
    CHECK(w.port->request_mode(w.port->self, &FILM));
    drain(&w);
    CHECK_INT(fake.current.refresh_mhz, 23976);
    fake.next_fails = fails;
    fake.silent = silent;
    CHECK(w.port->restore_mode(w.port->self, &DESKTOP)); /* bs_playback_close, as the window closes */
    watch_log(line);
    bs_display_adapter_settle(w.a); /* no drain in between */
    CHECK_INT(log_seen, 1);
    /* The backstop after it decides the marker as before: a failed restore
     * is asked again and applies; one that applied silently is found at
     * the desktop mode. */
    CHECK(!exists(w.marker));
    CHECK_INT(fake.current.refresh_mhz, 60000);
    world_end(&w);
}

static void test_settle_logs_a_restore_applied_at_exit(void)
{
    exit_answer_is_logged(true, false, false, "at exit: restore applied");
    exit_answer_is_logged(false, false, false, "at exit: restore applied");
}

static void test_settle_logs_a_restore_failed_at_exit(void)
{
    exit_answer_is_logged(true, true, false, "at exit: restore failed: nope");
}

static void test_settle_logs_a_restore_with_no_answer_at_exit(void)
{
    exit_answer_is_logged(false, false, true, "at exit: the restore in flight got no answer within 3000 ms");
}

/* DC-1: a switch the compositor applies but never answers, then quit.
 * No answer is not a failure: the marker stays, so the Display is put back
 * now, or later by the Supervisor or the next start. */
static void test_settle_keeps_the_marker_of_a_switch_that_got_no_answer(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    fake.silent = true; /* takes the request, applies it, never answers */
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK(exists(w.marker));
    CHECK_INT(fake.current.refresh_mhz, 23976); /* the Display is switched */
    bs_display_adapter_settle(w.a);
    CHECK(exists(w.marker)); /* the restore at exit got no answer either */
    CHECK_INT(fake.restores, 1);
    world_end(&w);
}

/* Codex PX-5: a switch the compositor holds (no answer, no new mode yet),
 * then quit. The Display still reports the desktop mode, but that is the
 * last mode heard of, not proof: the switch may still apply. The marker
 * stays, and nothing is asked. */
static void test_settle_keeps_the_marker_when_a_switch_got_no_answer_and_no_mode(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    fake.drop = true; /* takes the request, says nothing, applies nothing yet */
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK(exists(w.marker));
    CHECK_INT(fake.current.refresh_mhz, 60000);
    watch_log("a switch got no answer; the marker stays");
    bs_display_adapter_settle(w.a);
    CHECK(exists(w.marker));
    CHECK_INT(log_seen, 1);
    CHECK_INT(fake.restores, 0);
    /* The held switch applies after all: the marker still puts it back. */
    fake.current = (bs_display_os_mode){.width = 3840, .height = 2160, .refresh_mhz = 23976, .preferred = false, .interlaced = false};
    bs_display_marker m = {0};
    CHECK_INT(bs_display_marker_read(w.marker, &m), 0);
    CHECK_INT(m.refresh_mhz, 60000);
    world_end(&w);
}

/* Codex R3L-3: the switch already left without an answer before the quit,
 * forgotten by the core's 10 s in-session hold (`forget`) or decided as
 * failed after 12 s. Settle then has nothing in flight, but the held
 * switch may still apply: the marker stays all the same. */
static void settle_after_an_unanswered_switch(bool forgotten)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    fake.drop = true;
    CHECK(w.port->request_mode(w.port->self, &FILM));
    if (forgotten) {
        w.port->forget(w.port->self);
    } else {
        test_now += 12000;
        CHECK_INT((int)drain(&w), 1);
        CHECK_INT(w.failed, 1);
    }
    CHECK(exists(w.marker));
    CHECK_INT(fake.current.refresh_mhz, 60000);
    watch_log("a switch got no answer; the marker stays");
    bs_display_adapter_settle(w.a);
    CHECK(exists(w.marker));
    CHECK_INT(log_seen, 1);
    CHECK_INT(fake.restores, 0);
    world_end(&w);
}

static void test_settle_keeps_the_marker_after_a_switch_was_forgotten_unanswered(void)
{
    settle_after_an_unanswered_switch(true);
}

static void test_settle_keeps_the_marker_after_a_switch_timed_out_unanswered(void)
{
    settle_after_an_unanswered_switch(false);
}

/* A later answer from the compositor settles it: here a restore that
 * applied (the marker is gone), then a switch that applied and is put
 * back at exit as usual. */
static void test_a_later_answer_ends_the_doubt_about_an_unanswered_switch(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    fake.drop = true;
    CHECK(w.port->request_mode(w.port->self, &FILM));
    w.port->forget(w.port->self);
    fake.drop = false;
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.applied, 1);
    /* The Household puts it back by hand: the Display reports the desktop
     * mode, and the backstop deletes the marker. */
    fake.current = (bs_display_os_mode){.width = 3840, .height = 2160, .refresh_mhz = 60000, .preferred = false, .interlaced = false};
    watch_log("a switch got no answer; the marker stays");
    bs_display_adapter_settle(w.a);
    CHECK(!exists(w.marker));
    CHECK_INT(log_seen, 0);
    world_end(&w);
}

/* Codex R4B-1: a switch the compositor holds is forgotten (the core's 10 s
 * hold), Stop asks for a restore, and the compositor holds that too. After
 * 12 s the restore is decided from the mode reported, the desktop one, so
 * it counts as applied, but only the compositor's own answer settles the
 * earlier switch: the marker stays, through Settle, and still puts the
 * Display back when the held switch applies late. `fails`: the compositor
 * answers the restore "failed" instead; that settles nothing either. */
static void a_restore_after_an_unanswered_switch(bool fails)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    fake.drop = true;
    CHECK(w.port->request_mode(w.port->self, &FILM));
    w.port->forget(w.port->self);
    if (fails) {
        fake.drop = false;
        fake.next_fails = true;
    }
    CHECK(w.port->restore_mode(w.port->self, &DESKTOP));
    if (!fails)
        test_now += 12000;
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(fails ? w.failed : w.applied, 1);
    CHECK(exists(w.marker));
    CHECK_INT(fake.current.refresh_mhz, 60000);
    watch_log("a switch got no answer; the marker stays");
    bs_display_adapter_settle(w.a);
    CHECK(exists(w.marker));
    CHECK_INT(log_seen, 1);
    CHECK_INT(fake.restores, 1); /* Stop's only */
    /* The held switch applies after all: the marker still puts it back. */
    fake.current = (bs_display_os_mode){.width = 3840, .height = 2160, .refresh_mhz = 23976, .preferred = false, .interlaced = false};
    bs_display_marker m = {0};
    CHECK_INT(bs_display_marker_read(w.marker, &m), 0);
    CHECK_INT(m.refresh_mhz, 60000);
    world_end(&w);
}

static void test_an_unanswered_restore_after_an_unanswered_switch_keeps_the_marker(void)
{
    a_restore_after_an_unanswered_switch(false);
}

static void test_a_failed_restore_after_an_unanswered_switch_keeps_the_marker(void)
{
    a_restore_after_an_unanswered_switch(true);
}

/* R4B-1, the Display-loss path: a switch held when the Display went is
 * forgotten; the Display comes back reporting the desktop mode. The
 * backstop on return keeps the marker and asks nothing, as at exit. */
static void test_the_display_back_after_an_unanswered_switch_keeps_the_marker(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    fake.drop = true;
    CHECK(w.port->request_mode(w.port->self, &FILM));
    w.port->forget(w.port->self);
    fake.drop = false;
    watch_log("a switch got no answer; the marker stays");
    bs_display_mode from, to;
    CHECK(!w.port->backstop(w.port->self, &from, &to));
    CHECK(exists(w.marker));
    CHECK_INT(log_seen, 1);
    CHECK_INT(fake.restores, 0);
    bs_display_adapter_settle(w.a);
    CHECK(exists(w.marker));
    CHECK_INT(log_seen, 2);
    world_end(&w);
}

/* The compositor's own "applied" to a later restore does end the doubt:
 * the marker goes, and a later switch decided from the mode alone (applied,
 * no answer) and put back by hand is settled from the mode as usual. */
static void test_an_answered_restore_ends_the_doubt_about_an_unanswered_switch(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    fake.drop = true;
    CHECK(w.port->request_mode(w.port->self, &FILM));
    w.port->forget(w.port->self);
    fake.drop = false;
    CHECK(w.port->restore_mode(w.port->self, &DESKTOP));
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.applied, 1);
    CHECK(!exists(w.marker));
    fake.silent = true;
    CHECK(w.port->request_mode(w.port->self, &FILM));
    test_now += 12000;
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.applied, 2);
    CHECK(exists(w.marker));
    fake.current = (bs_display_os_mode){.width = 3840, .height = 2160, .refresh_mhz = 60000, .preferred = false, .interlaced = false};
    watch_log("a switch got no answer; the marker stays");
    bs_display_adapter_settle(w.a);
    CHECK(!exists(w.marker));
    CHECK_INT(log_seen, 0);
    world_end(&w);
}

/* XC-1: after settling for "closing" the lock is let go, and a newer
 * instance may switch the Display and write its own marker. Destroy then
 * leaves both alone (ADR 0006, ticket 28). */
static void test_destroy_after_settle_leaves_a_newer_instances_marker(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    drain(&w);
    bs_display_adapter_settle(w.a); /* closing: put back, then the lock goes */
    CHECK_INT(fake.restores, 1);
    CHECK(!exists(w.marker));
    /* The newer instance switches and writes its marker. */
    bs_display_marker m = {.display = "HDMI-A-2", .width = 3840, .height = 2160, .refresh_mhz = 60000};
    CHECK_INT(bs_display_marker_write(w.marker, &m), 0);
    fake.current = (bs_display_os_mode){.width = 3840, .height = 2160, .refresh_mhz = 23976, .preferred = false, .interlaced = false};
    bs_display_adapter_destroy(w.a);
    w.a = NULL;
    CHECK(exists(w.marker));
    CHECK_INT(fake.restores, 1);
    CHECK_INT(fake.current.refresh_mhz, 23976);
    world_end(&w);
}

/* ---- The next-start backstop ------------------------------------------------ */

static void test_the_next_start_restores_a_leftover_marker(void)
{
    fake_reset();
    fake.current = (bs_display_os_mode){.width = 3840, .height = 2160, .refresh_mhz = 23976, .preferred = false, .interlaced = false}; /* left switched by a crash */
    world w;
    world_begin(&w);
    bs_display_marker m = {.display = "HDMI-A-2", .width = 3840, .height = 2160, .refresh_mhz = 60000};
    CHECK_INT(bs_display_marker_write(w.marker, &m), 0);
    world_create(&w);
    CHECK_INT(fake.restores, 1);
    CHECK_STR(fake.last_display, "HDMI-A-2");
    CHECK_INT(fake.current.refresh_mhz, 60000);
    CHECK(!exists(w.marker));
    CHECK_INT((int)drain(&w), 0); /* startup's restore took its own answer */
    world_end(&w);
}

static void test_the_backstop_over_a_fake_backend(void)
{
    fake_reset();
    bs_display_answers q = {0};
    char *err = NULL;
    bs_display_os *os = bs_display_os_open(&q, &err);
    char *dir = temp_dir();
    char *path = bs_display_marker_path(dir);
    char detail[256];
    bs_display_marker m = {.display = "HDMI-A-2", .width = 3840, .height = 2160, .refresh_mhz = 60000};

    /* Already at that mode: deleted without asking. */
    CHECK_INT(bs_display_marker_write(path, &m), 0);
    CHECK_INT(bs_display_restore_marker(os, &q, path, 100, detail, sizeof detail), BS_DISPLAY_RESTORE_ALREADY);
    CHECK_INT(fake.restores, 0);
    CHECK(!exists(path));

    /* Switched: put back, answered at once or on the next pump. */
    fake.current = (bs_display_os_mode){.width = 3840, .height = 2160, .refresh_mhz = 23976, .preferred = false, .interlaced = false};
    CHECK_INT(bs_display_marker_write(path, &m), 0);
    CHECK_INT(bs_display_restore_marker(os, &q, path, 100, detail, sizeof detail), BS_DISPLAY_RESTORE_DONE);
    CHECK_CONTAINS(detail, "put HDMI-A-2 back to 3840x2160@60.000 Hz");
    CHECK(!exists(path));
    fake.sync = true;
    fake.current = (bs_display_os_mode){.width = 3840, .height = 2160, .refresh_mhz = 23976, .preferred = false, .interlaced = false};
    CHECK_INT(bs_display_marker_write(path, &m), 0);
    CHECK_INT(bs_display_restore_marker(os, &q, path, 100, detail, sizeof detail), BS_DISPLAY_RESTORE_DONE);
    CHECK(!exists(path));

    /* Refused, or no answer: the marker stays. */
    fake.current = (bs_display_os_mode){.width = 3840, .height = 2160, .refresh_mhz = 23976, .preferred = false, .interlaced = false};
    CHECK_INT(bs_display_marker_write(path, &m), 0);
    fake.next_fails = true;
    CHECK_INT(bs_display_restore_marker(os, &q, path, 100, detail, sizeof detail), BS_DISPLAY_RESTORE_FAILED);
    CHECK_CONTAINS(detail, "failed: nope");
    CHECK(exists(path));
    fake.silent = true;
    CHECK_INT(bs_display_restore_marker(os, &q, path, 100, detail, sizeof detail), BS_DISPLAY_RESTORE_FAILED);
    CHECK_CONTAINS(detail, "got no answer");
    CHECK(exists(path));
    fake.silent = false;

    /* A Display that isn't there: the marker stays for later. */
    snprintf(m.display, sizeof m.display, "DP-1");
    CHECK_INT(bs_display_marker_write(path, &m), 0);
    CHECK_INT(bs_display_restore_marker(os, &q, path, 100, detail, sizeof detail), BS_DISPLAY_RESTORE_FAILED);
    CHECK_CONTAINS(detail, "DP-1, which isn't connected");
    CHECK(exists(path));

    bs_display_marker_remove(path);
    bs_display_os_close(os);
    osfile_test_remove_dir(dir);
    free(path);
    free(dir);
}

/* ---- Display loss (ticket 17) ------------------------------------------------- */

/* Gone and back come through the drain in order with the answers, only
 * for the switched Display. */
static void test_gone_and_back_are_drained_in_order_for_the_switched_display_only(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    hotplug(false, "DP-3"); /* another output */
    bs_display_os_pump(NULL, 0, 0); /* the switch's answer, after it */
    hotplug(false, "HDMI-A-2");
    hotplug(true, "HDMI-A-2");
    CHECK_INT((int)drain(&w), 3);
    CHECK_INT(w.applied, 1);
    CHECK_STR(w.changes, "-HDMI-A-2+HDMI-A-2");
    /* The id queries see answers only. */
    bs_display_answers q = {0};
    bs_display_answers_push(&q, &(bs_display_answer){.kind = BS_DISPLAY_ANSWER_GONE});
    CHECK(!bs_display_answers_has(&q, 0));
    world_end(&w);
}

/* With no Display at startup, the first one to come back is ours. */
static void test_a_display_found_later_is_adopted_when_it_comes(void)
{
    fake_reset();
    fake.gone = true;
    world w;
    world_begin(&w);
    world_create(&w);
    hotplug(false, "DP-3"); /* not ours: nothing is yet */
    hotplug(true, "HDMI-A-2");
    hotplug(true, "DP-3");
    fake.gone = false;
    CHECK_INT((int)drain(&w), 1);
    CHECK_STR(w.changes, "+HDMI-A-2");
    world_end(&w);
}

/* While the Display is gone the adapter switches nothing in its place, a
 * forgotten request's late answer isn't delivered, and the marker stays. */
static void test_forget_drops_the_late_answer_and_keeps_the_marker(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK(exists(w.marker));
    fake.gone = true;
    w.port->forget(w.port->self);
    bs_display_mode now;
    CHECK(!w.port->current_mode(w.port->self, &now));
    CHECK(!w.port->restore_mode(w.port->self, &DESKTOP));
    CHECK_INT((int)drain(&w), 0); /* the late answer */
    CHECK_INT(w.applied + w.failed, 0);
    CHECK(exists(w.marker));
    world_end(&w);
}

/* Windows (ticket 18): the loop hands SDL's display events to the adapter,
 * the backend reads its Displays again, and what changed comes through the
 * drain as on Wayland: a blip in order after the switch's answer, another
 * Display's coming and going dropped. */
static void test_displays_changed_reads_again_and_drains_gone_and_back(void)
{
    fake_reset();
    fake.sync = true;
    fake.reads_on_change = true;
    fake.name = "KYREL-AVR";
    world w;
    world_begin(&w);
    world_create(&w);
    bs_display_adapter_displays_changed(w.a); /* nothing changed */
    CHECK_INT((int)drain(&w), 0);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    fake.gone = true; /* the re-lock blips hotplug */
    bs_display_adapter_displays_changed(w.a);
    fake.gone = false;
    fake.other = "DELL U2720Q";
    bs_display_adapter_displays_changed(w.a);
    CHECK_INT((int)drain(&w), 3);
    CHECK_INT(w.applied, 1);
    CHECK_STR(w.changes, "-KYREL-AVR+KYREL-AVR");
    CHECK_INT(fake.changed_calls, 3);
    bs_display_adapter_displays_changed(NULL); /* no adapter: nothing */
    world_end(&w);
}

/* ---- The mode changed under us (ticket 241) ---------------------------------------- */

static int test_wakes;
static void test_wake(void) { test_wakes++; }

static const bs_display_os_mode OS_DESKTOP = {.width = 3840, .height = 2160, .refresh_mhz = 60000, .preferred = false, .interlaced = false};

/* Windows: the TV behind the AVR came back on and Windows put the output
 * back to 60 Hz, the Display present all along. The adapter reads its
 * Display's mode on the display event, wakes the loop, and the drain
 * delivers one "mode changed". Our own switch and restore deliver none. */
static void test_a_mode_set_under_us_is_delivered_once_on_windows(void)
{
    fake_reset();
    fake.sync = true;
    fake.reads_on_change = true;
    fake.name = "KYREL-AVR";
    world w;
    world_begin(&w);
    world_create(&w);
    test_wakes = 0;
    bs_display_adapter_set_wake(w.a, test_wake);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    bs_display_adapter_displays_changed(w.a); /* WM_DISPLAYCHANGE from our own switch, before the drain */
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.applied, 1);
    bs_display_adapter_displays_changed(w.a); /* ... or after it */
    CHECK_INT((int)drain(&w), 0);
    CHECK_INT(w.moves, 0);
    CHECK_INT(test_wakes, 0);

    fake.current = OS_DESKTOP; /* Windows re-detected the Display */
    bs_display_adapter_displays_changed(w.a);
    CHECK_INT(test_wakes, 1);
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.moves, 1);
    CHECK_STR(w.moved_display, "KYREL-AVR");
    CHECK_INT(w.moved_to.width, 3840);
    CHECK_INT(w.moved_to.height, 2160);
    CHECK(w.moved_to.refresh_hz == 60.0);
    CHECK_STR(w.changes, ""); /* not gone, not back */
    /* Once: nothing more until it changes again. */
    bs_display_adapter_displays_changed(w.a);
    CHECK_INT((int)drain(&w), 0);
    CHECK_INT(w.moves, 1);
    CHECK_INT(test_wakes, 1);

    /* The core switches again: ours, so none. */
    CHECK(w.port->request_mode(w.port->self, &FILM));
    bs_display_adapter_displays_changed(w.a);
    CHECK_INT((int)drain(&w), 1);
    bs_display_adapter_displays_changed(w.a);
    CHECK_INT((int)drain(&w), 0);
    CHECK_INT(w.moves, 1);
    /* And the restore at the end: none either. */
    CHECK(w.port->restore_mode(w.port->self, &DESKTOP));
    CHECK_INT((int)drain(&w), 1);
    bs_display_adapter_displays_changed(w.a);
    CHECK_INT((int)drain(&w), 0);
    CHECK_INT(w.moves, 1);
    CHECK_INT(test_wakes, 1);
    bs_display_adapter_set_wake(w.a, NULL);
    world_end(&w);
}

/* Wayland: the pump reads the outputs' modes, so the drain compares them
 * itself. A change while our request is in flight is that request's
 * (its answer says what it left). */
static void test_a_mode_set_under_us_is_delivered_by_the_drain_on_wayland(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    CHECK_INT((int)drain(&w), 0);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK_INT((int)drain(&w), 1); /* the answer, and the mode it left */
    CHECK_INT(w.moves, 0);
    CHECK_INT((int)drain(&w), 0);
    fake.current = OS_DESKTOP; /* set behind our back */
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.moves, 1);
    CHECK(w.moved_to.refresh_hz == 60.0);
    CHECK_STR(w.moved_display, "HDMI-A-2");
    CHECK_INT((int)drain(&w), 0);
    /* A request in flight: nothing until it is answered, and its answer's
     * mode is the one seen. */
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.moves, 1);
    world_end(&w);
}

/* Gone and back at another mode is the core's "Display back" check, not
 * a change under us: only gone and back are delivered. */
static void test_a_display_back_at_another_mode_is_not_a_mode_change(void)
{
    fake_reset();
    fake.sync = true;
    fake.reads_on_change = true;
    world w;
    world_begin(&w);
    world_create(&w);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK_INT((int)drain(&w), 1);
    fake.gone = true;
    bs_display_adapter_displays_changed(w.a);
    fake.gone = false;
    fake.current = OS_DESKTOP;
    bs_display_adapter_displays_changed(w.a);
    CHECK_INT((int)drain(&w), 2);
    CHECK_STR(w.changes, "-HDMI-A-2+HDMI-A-2");
    CHECK_INT(w.moves, 0);
    world_end(&w);
}

/* Windows: the window moved to another Display (ui/display_target.h).
 * While nothing is switched the adapter adopts it, and its gone/back
 * count from then on; a request in flight or a switch made (the marker)
 * keeps the Display switched until it is restored. */
static void test_follow_default_adopts_the_windows_display_only_while_nothing_is_switched(void)
{
    fake_reset();
    fake.other = "DELL U2720Q";
    world w;
    world_begin(&w);
    world_create(&w);
    bs_display_adapter_follow_default(w.a); /* still on HDMI-A-2: nothing */
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK_STR(fake.last_display, "HDMI-A-2");
    fake.other_default = true;
    bs_display_adapter_follow_default(w.a); /* in flight */
    CHECK_INT((int)drain(&w), 1);
    bs_display_adapter_follow_default(w.a); /* switched: the marker */
    CHECK(w.port->restore_mode(w.port->self, &DESKTOP));
    CHECK_STR(fake.last_display, "HDMI-A-2");
    CHECK_INT((int)drain(&w), 1);
    CHECK(!exists(w.marker));
    bs_display_adapter_follow_default(w.a); /* nothing switched: adopted */
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK_STR(fake.last_display, "DELL U2720Q");
    bs_display_marker m;
    CHECK_INT(bs_display_marker_read(w.marker, &m), 0);
    CHECK_STR(m.display, "DELL U2720Q");
    CHECK_INT((int)drain(&w), 1);
    hotplug(false, "HDMI-A-2");
    hotplug(false, "DELL U2720Q");
    CHECK_INT((int)drain(&w), 1);
    CHECK_STR(w.changes, "-DELL U2720Q");
    world_end(&w);
}

/* Codex PX-3 (Windows): two Displays with one friendly name (two TVs of a
 * model), the window on the second. The adapter keeps the Display by its
 * id (the device), so the switch, the marker, the restore and the gone and
 * back all go to the second; the friendly name is what the log and the
 * marker's text say. */
static void test_two_displays_with_one_name_keep_to_the_one_found(void)
{
    fake_reset();
    fake.windows_ids = true;
    fake.name = "SONY TV";
    fake.other = "SONY TV";
    fake.other_default = true; /* the window is on the second */
    world w;
    world_begin(&w);
    world_create(&w);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK_STR(fake.last_display, "\\\\.\\DISPLAY2");
    bs_display_marker m = {0};
    CHECK_INT(bs_display_marker_read(w.marker, &m), 0);
    CHECK_STR(m.display, "SONY TV");
    CHECK_STR(m.device, "\\\\.\\DISPLAY2");
    CHECK_INT((int)drain(&w), 1);
    fake.other_default = false; /* the default moves; the switched one stays ours */
    CHECK(w.port->restore_mode(w.port->self, &DESKTOP));
    CHECK_STR(fake.last_display, "\\\\.\\DISPLAY2");
    CHECK_INT((int)drain(&w), 1);
    CHECK(!exists(w.marker));
    hotplug(false, "\\\\.\\DISPLAY1"); /* the other TV, of the same name */
    hotplug(false, "\\\\.\\DISPLAY2");
    hotplug(true, "\\\\.\\DISPLAY2");
    CHECK_INT((int)drain(&w), 2);
    CHECK_STR(w.changes, "-SONY TV+SONY TV");
    world_end(&w);
}

/* Codex PX-3: BIGSCREEN_OUTPUT names the Display in another case, or by
 * its device. The backend matches either; the gone and back it reports
 * (by id) still count as ours, so a Display lost pauses playback. */
static void test_an_output_given_in_another_case_or_by_device_gets_its_gone_and_back(void)
{
    const char *aliases[] = {"kyrel-avr", "\\\\.\\display1"};
    for (int i = 0; i < 2; i++) {
        fake_reset();
        fake.windows_ids = true;
        fake.sync = true;
        fake.reads_on_change = true;
        fake.name = "KYREL-AVR";
        world w;
        world_begin(&w);
        w.a = bs_display_adapter_create(w.dir, aliases[i]);
        w.port = bs_display_adapter_port(w.a);
        CHECK(w.port->request_mode(w.port->self, &FILM));
        CHECK_STR(fake.last_display, "\\\\.\\DISPLAY1");
        fake.gone = true;
        bs_display_adapter_displays_changed(w.a);
        fake.gone = false;
        bs_display_adapter_displays_changed(w.a);
        CHECK_INT((int)drain(&w), 3);
        CHECK_STR(w.changes, "-KYREL-AVR+KYREL-AVR");
        world_end(&w);
    }
}

/* Codex PX-3: a marker names its Display by device as well as by name; one
 * written before (the name alone) is read by the name: with two Displays
 * of that name, the first Windows lists (restoring a Display that wasn't
 * switched puts it at its own desktop mode, which it already has). */
static void test_the_backstop_finds_a_markers_display_by_device_else_by_name(void)
{
    fake_reset();
    fake.windows_ids = true;
    fake.name = "SONY TV";
    fake.other = "SONY TV";
    fake.current = (bs_display_os_mode){.width = 3840, .height = 2160, .refresh_mhz = 23976, .preferred = false, .interlaced = false};
    world w;
    world_begin(&w);
    bs_display_marker m = {.display = "SONY TV", .device = "\\\\.\\DISPLAY2", .width = 3840, .height = 2160,
                           .refresh_mhz = 60000};
    CHECK_INT(bs_display_marker_write(w.marker, &m), 0);
    world_create(&w); /* the start-up backstop */
    CHECK_INT(fake.restores, 1);
    CHECK_STR(fake.last_display, "\\\\.\\DISPLAY2");
    CHECK(!exists(w.marker));
    world_end(&w);

    fake_reset();
    fake.windows_ids = true;
    fake.name = "SONY TV";
    fake.other = "SONY TV";
    fake.current = (bs_display_os_mode){.width = 3840, .height = 2160, .refresh_mhz = 23976, .preferred = false, .interlaced = false};
    world_begin(&w);
    write_text(w.marker, "version=1\ndisplay=sony tv\nwidth=3840\nheight=2160\nrefresh_mhz=60000\n");
    world_create(&w);
    CHECK_INT(fake.restores, 1);
    CHECK_STR(fake.last_display, "sony tv");
    CHECK(!exists(w.marker));
    world_end(&w);

    /* A device gone since (renumbered after a restart): the name. */
    fake_reset();
    fake.windows_ids = true;
    fake.name = "SONY TV";
    fake.current = (bs_display_os_mode){.width = 3840, .height = 2160, .refresh_mhz = 23976, .preferred = false, .interlaced = false};
    world_begin(&w);
    bs_display_marker moved = {.display = "SONY TV", .device = "\\\\.\\DISPLAY7", .width = 3840, .height = 2160,
                               .refresh_mhz = 60000};
    CHECK_INT(bs_display_marker_write(w.marker, &moved), 0);
    world_create(&w);
    CHECK_INT(fake.restores, 1);
    CHECK_STR(fake.last_display, "SONY TV");
    world_end(&w);
}

/* A Display that is gone stays ours (ticket 17), and `output` always wins. */
static void test_follow_default_keeps_a_gone_display_and_an_output(void)
{
    fake_reset();
    fake.other = "DELL U2720Q";
    world w;
    world_begin(&w);
    world_create(&w);
    fake.gone = true;
    fake.other_default = true;
    bs_display_adapter_follow_default(w.a);
    fake.gone = false;
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK_STR(fake.last_display, "HDMI-A-2");
    drain(&w);
    world_end(&w);

    fake_reset();
    fake.other = "DELL U2720Q";
    world_begin(&w);
    w.a = bs_display_adapter_create(w.dir, "HDMI-A-2");
    w.port = bs_display_adapter_port(w.a);
    fake.other_default = true;
    bs_display_adapter_follow_default(w.a);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK_STR(fake.last_display, "HDMI-A-2");
    drain(&w);
    world_end(&w);
    bs_display_adapter_follow_default(NULL); /* no adapter: nothing */
}

/* Back: the backstop restores to the marker, or deletes it if the Display
 * is already at that mode. */
static void test_the_backstop_on_return_restores_or_deletes_the_marker(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    drain(&w);
    CHECK_INT(fake.current.refresh_mhz, 23976);
    bs_display_mode from, to;
    /* Came back still switched. */
    CHECK(w.port->backstop(w.port->self, &from, &to));
    CHECK(from.refresh_hz == 23.976);
    CHECK(to.refresh_hz == 60);
    CHECK_INT(fake.current.refresh_mhz, 60000);
    CHECK(!exists(w.marker));
    /* Came back at the desktop mode ("already"). */
    CHECK(w.port->request_mode(w.port->self, &FILM));
    drain(&w);
    fake.current = (bs_display_os_mode){.width = 3840, .height = 2160, .refresh_mhz = 60000, .preferred = false, .interlaced = false};
    int restores = fake.restores;
    CHECK(!w.port->backstop(w.port->self, &from, &to));
    CHECK_INT(fake.restores, restores);
    CHECK(!exists(w.marker));
    /* No marker: nothing. */
    CHECK(!w.port->backstop(w.port->self, &from, &to));
    world_end(&w);
}

/* Markers written before the Display's name was added: `output=`, or no
 * name at all (the default Display). Both are still put back. */
static void test_an_old_format_marker_is_still_honoured(void)
{
    fake_reset();
    bs_display_answers q = {0};
    char *err = NULL;
    bs_display_os *os = bs_display_os_open(&q, &err);
    char *dir = temp_dir();
    char *path = bs_display_marker_path(dir);
    char detail[256];

    fake.current = (bs_display_os_mode){.width = 3840, .height = 2160, .refresh_mhz = 23976, .preferred = false, .interlaced = false};
    write_text(path, "# bigscreen: the display mode to put back (ADR 0006)\n"
                     "version=1\noutput=HDMI-A-2\nwidth=3840\nheight=2160\nrefresh_mhz=60000\n");
    CHECK_INT(bs_display_restore_marker(os, &q, path, 100, detail, sizeof detail), BS_DISPLAY_RESTORE_DONE);
    CHECK_STR(fake.last_display, "HDMI-A-2");
    CHECK_INT(fake.current.refresh_mhz, 60000);
    CHECK(!exists(path));

    fake.current = (bs_display_os_mode){.width = 3840, .height = 2160, .refresh_mhz = 23976, .preferred = false, .interlaced = false};
    write_text(path, "version=1\nwidth=3840\nheight=2160\nrefresh_mhz=60000\n");
    CHECK_INT(bs_display_restore_marker(os, &q, path, 100, detail, sizeof detail), BS_DISPLAY_RESTORE_DONE);
    CHECK_STR(fake.last_display, ""); /* the default Display */
    CHECK_CONTAINS(detail, "the default output");
    CHECK_INT(fake.current.refresh_mhz, 60000);
    CHECK(!exists(path));

    bs_display_os_close(os);
    osfile_test_remove_dir(dir);
    free(path);
    free(dir);
}

/* ---- The open beside the window (ticket 27) ---------------------------------- */

static void test_the_open_goes_beside_the_window_only_without_a_marker(void)
{
    CHECK(bs_display_adapter_open_beside(ENOENT, true));
    CHECK(!bs_display_adapter_open_beside(0, true));      /* a marker: put it back first */
    CHECK(!bs_display_adapter_open_beside(EINVAL, true)); /* an unreadable one: the backstop deletes it first */
    CHECK(!bs_display_adapter_open_beside(EACCES, true));
    CHECK(!bs_display_adapter_open_beside(ENOENT, false)); /* BIGSCREEN_EXP_DISPLAY_BESIDE=0: as before */
}

static void wait_for(atomic_bool *flag)
{
    for (int i = 0; i < 5000 && !atomic_load(flag); i++)
        nanosleep(&(struct timespec){0, 1000000}, NULL);
}

static void test_without_a_marker_the_open_runs_on_a_helper_and_the_first_use_joins_it(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    atomic_store(&fake.hold_open, true);
    w.a = bs_display_adapter_create_beside(w.dir, NULL);
    w.port = bs_display_adapter_port(w.a);
    /* create_beside came back while the open is still held. */
    wait_for(&fake.open_entered);
    CHECK(atomic_load(&fake.open_entered));
    CHECK(!atomic_load(&fake.open_done));
    CHECK(!pthread_equal(fake.open_thread, pthread_self()));
    atomic_store(&fake.hold_open, false);
    /* The first use waits for the open, then works as ever. */
    bs_display_mode now;
    CHECK(w.port->current_mode(w.port->self, &now));
    CHECK(atomic_load(&fake.open_done));
    CHECK_INT(now.refresh_hz == 60, 1);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK(fake.marker_there_when_asked);
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.applied, 1);
    world_end(&w); /* puts it back */
    CHECK_INT(fake.current.refresh_mhz, 60000);
}

static void test_every_entry_point_joins_the_helper_first(void)
{
    /* The loop's first call is set_wake (bs_workers_start), before the
     * first frame; the quit path's is settle; an early exit's is destroy. */
    for (int which = 0; which < 4; which++) {
        fake_reset();
        world w;
        world_begin(&w);
        atomic_store(&fake.hold_open, true);
        w.a = bs_display_adapter_create_beside(w.dir, NULL);
        wait_for(&fake.open_entered);
        atomic_store(&fake.hold_open, false);
        switch (which) {
        case 0:
            bs_display_adapter_set_wake(w.a, NULL);
            break;
        case 1:
            bs_display_adapter_settle(w.a);
            break;
        case 2:
            drain(&w);
            break;
        default:
            break; /* destroy alone */
        }
        if (which < 3)
            CHECK(atomic_load(&fake.open_done));
        world_end(&w);
        CHECK(atomic_load(&fake.open_done));
    }
}

static void test_with_a_marker_the_backstop_runs_before_create_beside_returns(void)
{
    fake_reset();
    fake.current = (bs_display_os_mode){.width = 3840, .height = 2160, .refresh_mhz = 23976, .preferred = false, .interlaced = false}; /* left switched by a crash */
    world w;
    world_begin(&w);
    bs_display_marker m = {.display = "HDMI-A-2", .width = 3840, .height = 2160, .refresh_mhz = 60000};
    CHECK_INT(bs_display_marker_write(w.marker, &m), 0);
    w.a = bs_display_adapter_create_beside(w.dir, NULL);
    w.port = bs_display_adapter_port(w.a);
    /* Put back on this thread, before the window would open. */
    CHECK(atomic_load(&fake.open_done));
    CHECK(pthread_equal(fake.open_thread, pthread_self()));
    CHECK_INT(fake.restores, 1);
    CHECK_INT(fake.current.refresh_mhz, 60000);
    CHECK(!exists(w.marker));
    CHECK_INT((int)drain(&w), 0);
    world_end(&w);

    /* An unreadable marker too: the backstop deletes it first. */
    fake_reset();
    world_begin(&w);
    write_text(w.marker, "garbage\n");
    w.a = bs_display_adapter_create_beside(w.dir, NULL);
    w.port = bs_display_adapter_port(w.a);
    CHECK(pthread_equal(fake.open_thread, pthread_self()));
    CHECK(!exists(w.marker));
    world_end(&w);
}

/* Ticket 86: when the helper finished, for the bench's cold start; -1
 * when the open ran on the caller's thread. */
static void test_the_helpers_finish_time_is_known_only_for_an_open_beside(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    double before = (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6;
    w.a = bs_display_adapter_create_beside(w.dir, NULL);
    w.port = bs_display_adapter_port(w.a);
    double done = bs_display_adapter_opened_at_ms(w.a); /* joins it */
    CHECK(atomic_load(&fake.open_done));
    CHECK(done >= before);
    world_end(&w);

    fake_reset();
    world_begin(&w);
    write_text(w.marker, "garbage\n"); /* a marker: the open runs here */
    w.a = bs_display_adapter_create_beside(w.dir, NULL);
    w.port = bs_display_adapter_port(w.a);
    CHECK(bs_display_adapter_opened_at_ms(w.a) < 0);
    world_end(&w);
    CHECK(bs_display_adapter_opened_at_ms(NULL) < 0);
}

/* ---- No answer, and a lost connection (DC-6) --------------------------------- */

static void loop_wake(void) {}

/* A switch applied whose answer never came: after 12 s it counts as
 * applied (the Display is at the mode asked for), and Stop restores. */
static void test_a_switch_whose_answer_was_lost_counts_as_applied_after_the_deadline(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    fake.silent = true;
    CHECK(w.port->request_mode(w.port->self, &FILM));
    test_now += 11999;
    CHECK_INT((int)drain(&w), 0);
    CHECK(!w.port->request_mode(w.port->self, &DESKTOP)); /* still in flight */
    test_now += 1;
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.applied, 1);
    CHECK_INT((int)bs_display_adapter_applied(w.a), 1);
    CHECK(exists(w.marker)); /* switched: the marker stays */
    fake.silent = false;
    CHECK(w.port->restore_mode(w.port->self, &DESKTOP));
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.applied, 2);
    CHECK(!exists(w.marker));
    world_end(&w);
}

/* A switch that never happened: it counts as failed, the marker stays (no
 * answer never deletes one), and the next switch may be asked. */
static void test_a_switch_that_never_happened_counts_as_failed_and_keeps_its_marker(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    fake.drop = true;
    CHECK(w.port->request_mode(w.port->self, &FILM));
    test_now += 12000;
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.failed, 1);
    CHECK(exists(w.marker));
    fake.drop = false;
    bs_display_mode pal = {.width = 3840, .height = 2160, .refresh_hz = 24};
    CHECK(w.port->request_mode(w.port->self, &pal));
    CHECK_INT(fake.sets, 2);
    bs_display_marker m;
    CHECK_INT(bs_display_marker_read(w.marker, &m), 0);
    CHECK_INT(m.refresh_mhz, 60000); /* still the mode from before the first */
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.applied, 1);
    world_end(&w);
}

static void test_a_restore_with_no_answer_deletes_the_marker_only_if_the_display_is_back(void)
{
    /* Back at the desktop mode: applied, and the marker is deleted. */
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    drain(&w);
    fake.silent = true;
    CHECK(w.port->restore_mode(w.port->self, &DESKTOP));
    test_now += 12000;
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.applied, 2);
    CHECK(!exists(w.marker));
    world_end(&w);

    /* Not back: failed, and the marker stays. */
    fake_reset();
    world_begin(&w);
    world_create(&w);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    drain(&w);
    fake.drop = true;
    CHECK(w.port->restore_mode(w.port->self, &DESKTOP));
    test_now += 12000;
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.failed, 1);
    CHECK(exists(w.marker));
    CHECK_INT(fake.current.refresh_mhz, 23976);
    world_end(&w);
}

static void test_a_late_answer_after_the_deadline_is_dropped(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    fake.silent = true;
    CHECK(w.port->request_mode(w.port->self, &FILM));
    uint32_t id = fake.next_id - 1;
    test_now += 12000;
    CHECK_INT((int)drain(&w), 1);
    bs_display_answers_push(fake.answers, &(bs_display_answer){.id = id, .applied = true});
    CHECK_INT((int)drain(&w), 0);
    CHECK_INT(w.applied, 1);
    world_end(&w);
}

static void test_a_request_asks_for_a_wake_at_its_deadline_and_an_answer_cancels_it(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK_INT(fake.wake_after_ms, 12100);
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(fake.wake_after_ms, 0);
    /* Forgotten by the core: cancelled too. */
    CHECK(w.port->restore_mode(w.port->self, &DESKTOP));
    CHECK_INT(fake.wake_after_ms, 12100);
    w.port->forget(w.port->self);
    CHECK_INT(fake.wake_after_ms, 0);
    world_end(&w);
}

static void test_a_lost_connection_is_reopened_once_and_said_once(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    bs_display_adapter_set_wake(w.a, loop_wake);
    watch_log("lost the connection");
    fake.lost = true;
    fake.lost_reason = "protocol error 1 on wl_display";
    drain(&w);
    drain(&w);
    drain(&w);
    CHECK_INT(fake.opens, 2);
    CHECK_INT(log_seen, 1);
    CHECK(fake.wake == loop_wake); /* the new connection wakes the loop too */
    CHECK_STR(w.changes, ""); /* the Display was there and still is */
    CHECK(w.port->request_mode(w.port->self, &FILM));
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.applied, 1);
    world_end(&w);
}

static void test_a_request_in_flight_when_the_connection_goes_is_settled_from_the_new_one(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    CHECK(w.port->request_mode(w.port->self, &FILM)); /* applied; the answer is lost with the connection */
    fake.lost = true;
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.applied, 1);
    CHECK(exists(w.marker));
    /* And one that never happened. */
    fake.drop = true;
    CHECK(w.port->restore_mode(w.port->self, &DESKTOP));
    fake.lost = true; /* the second loss: no new connection, so it failed */
    CHECK_INT((int)drain(&w), 1);
    CHECK_INT(w.failed, 1);
    CHECK(exists(w.marker));
    world_end(&w);
}

static void test_a_second_loss_ends_switching_with_one_more_line(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    watch_log("lost the connection");
    fake.lost = true;
    drain(&w);
    CHECK_INT(log_seen, 1);
    fake.lost = true;
    drain(&w);
    CHECK_INT(log_seen, 2);
    CHECK_INT(fake.opens, 2);
    bs_display_mode now;
    CHECK(!w.port->current_mode(w.port->self, &now));
    CHECK(!w.port->request_mode(w.port->self, &FILM));
    watch_log("");
    for (int i = 0; i < 10; i++)
        CHECK_INT((int)drain(&w), 0);
    CHECK_INT(log_seen, 0);
    world_end(&w);
}

static void test_a_reopen_that_fails_keeps_the_marker_for_the_supervisor(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    CHECK(w.port->request_mode(w.port->self, &FILM));
    drain(&w);
    CHECK(exists(w.marker));
    fake.fail_reopen = true;
    fake.lost = true;
    drain(&w);
    CHECK_INT(fake.opens, 2);
    CHECK_STR(w.changes, ""); /* nothing is known, so nothing is said */
    bs_display_adapter_settle(w.a);
    CHECK(exists(w.marker));
    CHECK_INT(fake.restores, 0);
    world_end(&w);
}

/* A new connection reports nothing as a change: what differs from what was
 * last said is reported. */
static void test_a_display_that_went_while_the_connection_was_down_is_reported_gone(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    fake.lost = true;
    fake.gone = true;
    CHECK_INT((int)drain(&w), 1);
    CHECK_STR(w.changes, "-HDMI-A-2");
    world_end(&w);
}

static void test_a_display_that_came_back_while_the_connection_was_down_is_reported_back(void)
{
    fake_reset();
    world w;
    world_begin(&w);
    world_create(&w);
    fake.gone = true;
    hotplug(false, "HDMI-A-2");
    CHECK_INT((int)drain(&w), 1);
    fake.lost = true;
    fake.gone = false;
    CHECK_INT((int)drain(&w), 1);
    CHECK_STR(w.changes, "-HDMI-A-2+HDMI-A-2");
    world_end(&w);
}

/* ---- The switch count since boot (ticket 261) --------------------------------- */

static char *count_path(const world *w)
{
    size_t n = strlen(w->dir) + sizeof "/" BS_REFRESH_COUNT_FILE;
    char *p = malloc(n);
    snprintf(p, n, "%s/%s", w->dir, BS_REFRESH_COUNT_FILE);
    return p;
}

static void read_text(const char *path, char *out, size_t size)
{
    out[0] = '\0';
    FILE *f = fopen(path, "rb");
    if (!f)
        return;
    size_t n = fread(out, 1, size - 1, f);
    out[n] = '\0';
    fclose(f);
}

/* One switch and its restore, answered on the next pump. */
static void switch_and_back(world *w, const char *switch_line, const char *restore_line)
{
    CHECK(w->port->request_mode(w->port->self, &FILM));
    watch_log("switch applied");
    drain(w);
    CHECK_STR(log_match, switch_line);
    CHECK(w->port->restore_mode(w->port->self, &DESKTOP));
    watch_log("restore applied");
    drain(w);
    CHECK_STR(log_match, restore_line);
}

static void test_with_no_boot_id_the_answer_lines_are_as_before_and_no_count_is_kept(void)
{
    fake_reset();
    test_boot_id = NULL;
    world w;
    world_begin(&w);
    world_create(&w);
    switch_and_back(&w, "switch applied", "restore applied");
    CHECK_INT(bs_refresh_count_since_boot(), -1);
    char *path = count_path(&w);
    CHECK(!exists(path));
    free(path);
    world_end(&w);
}

static void test_every_request_sent_is_counted_on_its_answer_line(void)
{
    fake_reset();
    test_boot_id = "boot-a";
    world w;
    world_begin(&w);
    world_create(&w);
    CHECK_INT(bs_refresh_count_since_boot(), 0);
    switch_and_back(&w, "switch applied (switch 1 since boot)", "restore applied (switch 2 since boot)");
    CHECK_INT(bs_refresh_count_since_boot(), 2);
    /* A failed one was sent too. */
    fake.next_fails = true;
    CHECK(w.port->request_mode(w.port->self, &FILM));
    watch_log("switch failed");
    drain(&w);
    CHECK_STR(log_match, "switch failed: nope (switch 3 since boot)");
    /* One refused before it was sent isn't. */
    fake.refuse = true;
    CHECK(!w.port->request_mode(w.port->self, &FILM));
    fake.refuse = false;
    CHECK_INT(bs_refresh_count_since_boot(), 3);
    char *path = count_path(&w);
    char text[128];
    read_text(path, text, sizeof text);
    CHECK_STR(text, "boot-a 3\n");
    CHECK_INT(osfile_test_count_entries(w.dir), 1); /* the count alone: no marker, no temp file */

    /* The next run in the same boot goes on from it. */
    bs_display_adapter_destroy(w.a);
    world_create(&w);
    CHECK_INT(bs_refresh_count_since_boot(), 3);
    switch_and_back(&w, "switch applied (switch 4 since boot)", "restore applied (switch 5 since boot)");

    /* After a reboot it starts again. */
    bs_display_adapter_destroy(w.a);
    test_boot_id = "boot-b";
    world_create(&w);
    CHECK_INT(bs_refresh_count_since_boot(), 0);
    switch_and_back(&w, "switch applied (switch 1 since boot)", "restore applied (switch 2 since boot)");
    read_text(path, text, sizeof text);
    CHECK_STR(text, "boot-b 2\n");
    free(path);
    world_end(&w);
    test_boot_id = NULL;
}

/* The next-start backstop's put-back is a request too. */
static void test_a_put_back_at_startup_is_counted(void)
{
    fake_reset();
    test_boot_id = "boot-a";
    world w;
    world_begin(&w);
    fake.current.refresh_mhz = 23976;
    bs_display_marker m = {.width = 3840, .height = 2160, .refresh_mhz = 60000};
    snprintf(m.display, sizeof m.display, "HDMI-A-2");
    CHECK_INT(bs_display_marker_write(w.marker, &m), 0);
    watch_log("at startup: put");
    world_create(&w);
    CHECK_INT(log_seen, 1);
    CHECK_CONTAINS(log_match, "; marker deleted (switch 1 since boot)");
    world_end(&w);
    test_boot_id = NULL;
}

int main(void)
{
    bs_log_set_sink(log_sink, NULL);
    bs_display_adapter_clock_hook = test_clock;
    bs_display_adapter_boot_id_hook = boot_id_hook;
    RUN(test_with_no_boot_id_the_answer_lines_are_as_before_and_no_count_is_kept);
    RUN(test_every_request_sent_is_counted_on_its_answer_line);
    RUN(test_a_put_back_at_startup_is_counted);
    RUN(test_a_switch_writes_the_display_and_old_mode_before_asking);
    RUN(test_turning_hdr_on_records_it_in_the_marker_and_the_restore_puts_it_back);
    RUN(test_an_unanswered_hdr_restore_with_hdr_still_on_keeps_the_marker);
    RUN(test_a_marker_that_cannot_be_written_refuses_the_switch);
    RUN(test_a_failed_switch_deletes_the_marker_it_wrote);
    RUN(test_no_switch_and_no_marker_when_the_mode_is_already_set_or_missing);
    RUN(test_nothing_is_switched_where_the_backend_cannot);
    RUN(test_answers_given_at_once_are_delivered_by_the_drain);
    RUN(test_a_slow_synchronous_switch_is_bracketed_for_the_loop);
    RUN(test_answers_to_requests_not_in_flight_are_dropped);
    RUN(test_the_queue_keeps_order_and_drops_the_oldest_when_full);
    RUN(test_settle_waits_for_a_switch_in_flight_then_puts_the_mode_back);
    RUN(test_settle_logs_a_restore_applied_at_exit);
    RUN(test_settle_logs_a_restore_failed_at_exit);
    RUN(test_settle_logs_a_restore_with_no_answer_at_exit);
    RUN(test_destroy_puts_back_a_mode_still_switched);
    RUN(test_a_failed_restore_at_exit_keeps_the_marker);
    RUN(test_settle_keeps_the_marker_of_a_switch_that_got_no_answer);
    RUN(test_settle_keeps_the_marker_when_a_switch_got_no_answer_and_no_mode);
    RUN(test_settle_keeps_the_marker_after_a_switch_was_forgotten_unanswered);
    RUN(test_settle_keeps_the_marker_after_a_switch_timed_out_unanswered);
    RUN(test_a_later_answer_ends_the_doubt_about_an_unanswered_switch);
    RUN(test_an_unanswered_restore_after_an_unanswered_switch_keeps_the_marker);
    RUN(test_a_failed_restore_after_an_unanswered_switch_keeps_the_marker);
    RUN(test_the_display_back_after_an_unanswered_switch_keeps_the_marker);
    RUN(test_an_answered_restore_ends_the_doubt_about_an_unanswered_switch);
    RUN(test_destroy_after_settle_leaves_a_newer_instances_marker);
    RUN(test_the_next_start_restores_a_leftover_marker);
    RUN(test_the_backstop_over_a_fake_backend);
    RUN(test_an_old_format_marker_is_still_honoured);
    RUN(test_gone_and_back_are_drained_in_order_for_the_switched_display_only);
    RUN(test_a_display_found_later_is_adopted_when_it_comes);
    RUN(test_forget_drops_the_late_answer_and_keeps_the_marker);
    RUN(test_the_backstop_on_return_restores_or_deletes_the_marker);
    RUN(test_displays_changed_reads_again_and_drains_gone_and_back);
    RUN(test_a_mode_set_under_us_is_delivered_once_on_windows);
    RUN(test_a_mode_set_under_us_is_delivered_by_the_drain_on_wayland);
    RUN(test_a_display_back_at_another_mode_is_not_a_mode_change);
    RUN(test_follow_default_adopts_the_windows_display_only_while_nothing_is_switched);
    RUN(test_follow_default_keeps_a_gone_display_and_an_output);
    RUN(test_two_displays_with_one_name_keep_to_the_one_found);
    RUN(test_an_output_given_in_another_case_or_by_device_gets_its_gone_and_back);
    RUN(test_the_backstop_finds_a_markers_display_by_device_else_by_name);
    RUN(test_the_open_goes_beside_the_window_only_without_a_marker);
    RUN(test_without_a_marker_the_open_runs_on_a_helper_and_the_first_use_joins_it);
    RUN(test_every_entry_point_joins_the_helper_first);
    RUN(test_with_a_marker_the_backstop_runs_before_create_beside_returns);
    RUN(test_the_helpers_finish_time_is_known_only_for_an_open_beside);
    RUN(test_a_switch_whose_answer_was_lost_counts_as_applied_after_the_deadline);
    RUN(test_a_switch_that_never_happened_counts_as_failed_and_keeps_its_marker);
    RUN(test_a_restore_with_no_answer_deletes_the_marker_only_if_the_display_is_back);
    RUN(test_a_late_answer_after_the_deadline_is_dropped);
    RUN(test_a_request_asks_for_a_wake_at_its_deadline_and_an_answer_cancels_it);
    RUN(test_a_lost_connection_is_reopened_once_and_said_once);
    RUN(test_a_request_in_flight_when_the_connection_goes_is_settled_from_the_new_one);
    RUN(test_a_second_loss_ends_switching_with_one_more_line);
    RUN(test_a_reopen_that_fails_keeps_the_marker_for_the_supervisor);
    RUN(test_a_display_that_went_while_the_connection_was_down_is_reported_gone);
    RUN(test_a_display_that_came_back_while_the_connection_was_down_is_reported_back);
    return test_report();
}
