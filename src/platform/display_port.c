/* The Display port over the Display backend; see display_port.h. Shared by
 * every OS: no Wayland or OS calls here, only display/display_os.h. */
#include "platform/display_port.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "display/backstop.h"
#include "display/display_os.h"
#include "display/marker.h"

#define ANSWER_TIMEOUT_MS 3000 /* KWin answers in ~10 ms; this is for a stuck compositor */

struct bs_display_adapter {
    bs_display_port port;
    bs_display_os *os; /* NULL: nothing to talk to */
    bs_display_answers answers;
    char *marker_path;
    char *output; /* NULL: the default */

    /* The request in flight (the core keeps at most one). */
    uint32_t pending_id;
    bool pending_restore;
    bool pending_wrote_marker;
};

static int32_t to_mhz(double hz) { return (int32_t)lround(hz * 1000.0); }

/* The Display to switch, when it is on and can be switched. */
static bool find_display(bs_display_adapter *a, bs_display_os_info *out)
{
    return a->os && bs_display_os_can_switch(a->os) && bs_display_os_current_mode(a->os, a->output, out) &&
           out->current.width > 0;
}

static bool same_mode(const bs_display_os_mode *x, const bs_display_os_mode *y)
{
    return x->width == y->width && x->height == y->height && x->refresh_mhz == y->refresh_mhz;
}

/* ---- The port ------------------------------------------------------------ */

static bool port_current_mode(void *self, bs_display_mode *mode)
{
    bs_display_adapter *a = self;
    bs_display_os_info info;
    if (!find_display(a, &info))
        return false;
    *mode = (bs_display_mode){.width = info.current.width,
                              .height = info.current.height,
                              .refresh_hz = info.current.refresh_mhz / 1000.0};
    return info.current.refresh_mhz > 0;
}

static bool ask(bs_display_adapter *a, const bs_display_mode *mode, bool restore)
{
    bs_display_os_info info;
    if (a->pending_id || !find_display(a, &info))
        return false;
    bool wrote = false;
    const char *display = info.name[0] ? info.name : a->output;
    bs_display_os_mode want = {.width = mode->width, .height = mode->height, .refresh_mhz = to_mhz(mode->refresh_hz)};
    bs_display_os_mode pick;
    if (!bs_display_os_find_mode(a->os, display, &want, &pick)) {
        BS_LOG_W("display", "%s has no %dx%d mode at %.3f Hz", info.name[0] ? info.name : "the output", mode->width,
                 mode->height, mode->refresh_hz);
        return false;
    }
    if (!restore) {
        if (same_mode(&pick, &info.current)) {
            /* The nearest mode is the one already set (no exact one): no
             * switch, so no blank screen for nothing. */
            BS_LOG_I("display", "%s has no mode nearer %.3f Hz than its current one", info.name, mode->refresh_hz);
            return false;
        }
        bs_display_marker existing;
        int err = bs_display_marker_read(a->marker_path, &existing);
        if (err) {
            /* None yet (or an unreadable one): record the Display and the
             * mode to put back. */
            bs_display_marker m = {
                .width = info.current.width, .height = info.current.height, .refresh_mhz = info.current.refresh_mhz};
            snprintf(m.display, sizeof m.display, "%s", info.name);
            int werr = bs_display_marker_write(a->marker_path, &m);
            if (werr) {
                BS_LOG_E("display", "can't write the display-mode marker %s (%s), so the display isn't switched",
                         a->marker_path, strerror(werr));
                return false;
            }
            wrote = true;
        }
    }
    uint32_t id = restore ? bs_display_os_restore_desktop(a->os, display, &pick)
                          : bs_display_os_set_mode(a->os, display, &pick);
    if (!id) {
        BS_LOG_W("display", "couldn't ask the compositor for %dx%d@%.3f Hz", mode->width, mode->height,
                 mode->refresh_hz);
        if (wrote)
            bs_display_marker_remove(a->marker_path);
        return false;
    }
    a->pending_id = id;
    a->pending_restore = restore;
    a->pending_wrote_marker = wrote;
    BS_LOG_D("display", "asked %s for %dx%d@%.3f Hz (request %u%s)", info.name, mode->width, mode->height,
             mode->refresh_hz, id, wrote ? ", marker written" : "");
    return true;
}

static bool port_request_mode(void *self, const bs_display_mode *mode) { return ask(self, mode, false); }
static bool port_restore_mode(void *self, const bs_display_mode *mode) { return ask(self, mode, true); }

/* The marker after the answer to the request in flight. */
static void settle_marker(bs_display_adapter *a, bool applied)
{
    if (applied && a->pending_restore) {
        int err = bs_display_marker_remove(a->marker_path);
        if (err)
            BS_LOG_W("display", "can't delete the display-mode marker %s: %s", a->marker_path, strerror(err));
    } else if (!applied && !a->pending_restore && a->pending_wrote_marker) {
        bs_display_marker_remove(a->marker_path); /* nothing changed */
    }
    a->pending_id = 0;
}

/* ---- The loop's side -------------------------------------------------------- */

void bs_display_adapter_set_wake(bs_display_adapter *a, void (*wake)(void))
{
    if (!a || !a->os)
        return;
    if (!bs_display_os_set_wake(a->os, wake))
        BS_LOG_E("display", "can't start the display watcher");
}

size_t bs_display_adapter_drain(bs_display_adapter *a, void (*deliver)(void *ctx, bool applied), void *ctx)
{
    if (!a || !a->os)
        return 0;
    if (bs_display_os_pump(a->os, 0, 0) < 0)
        BS_LOG_W("display", "lost the connection to the compositor's output management");
    size_t n = 0;
    bs_display_answer r;
    /* Ticket 17: Display gone/back events come through this queue too,
     * and are delivered here beside the answers, in order. */
    while (bs_display_answers_take(&a->answers, &r)) {
        if (!a->pending_id || r.id != a->pending_id)
            continue; /* answered elsewhere (startup's restore waited for its own) */
        BS_LOG_I("display", "%s %s%s%s", a->pending_restore ? "restore" : "switch", r.applied ? "applied" : "failed",
                 r.reason[0] ? ": " : "", r.reason);
        settle_marker(a, r.applied);
        deliver(ctx, r.applied);
        n++;
    }
    return n;
}

/* ---- Lifecycle -------------------------------------------------------------- */

static void log_displays(bs_display_adapter *a)
{
    BS_LOG_I("display", "output management: %s", bs_display_os_label(a->os));
    bs_display_os_info info;
    if (bs_display_os_current_mode(a->os, a->output, &info) && info.current.width > 0) {
        BS_LOG_I("display", "switching %s (%s): now %dx%d@%.3f Hz, %zu modes", info.name, info.description,
                 (int)info.current.width, (int)info.current.height, info.current.refresh_mhz / 1000.0,
                 info.mode_count);
    } else {
        BS_LOG_W("display", "no enabled output%s%s%s: no refresh-rate switching", a->output ? " called \"" : "",
                 a->output ? a->output : "", a->output ? "\"" : "");
    }
}

/* The backstop: a marker left by a run that didn't get to restore. */
static void restore_leftover(bs_display_adapter *a, const char *when)
{
    char detail[256];
    if (!a->os || !bs_display_os_can_switch(a->os)) {
        bs_display_marker m;
        if (bs_display_marker_read(a->marker_path, &m) == 0)
            BS_LOG_W("display", "%s: a display-mode marker is left in %s, but this session can't switch modes",
                     when, a->marker_path);
        return;
    }
    bs_display_restore r =
        bs_display_restore_marker(a->os, &a->answers, a->marker_path, ANSWER_TIMEOUT_MS, detail, sizeof detail);
    if (r == BS_DISPLAY_RESTORE_NONE)
        return;
    if (r == BS_DISPLAY_RESTORE_FAILED)
        BS_LOG_W("display", "%s: %s", when, detail);
    else
        BS_LOG_I("display", "%s: %s", when, detail);
}

bs_display_adapter *bs_display_adapter_create(const char *cache_dir, const char *output)
{
    bs_display_adapter *a = bs_xcalloc(1, sizeof *a);
    a->port = (bs_display_port){
        .self = a,
        .current_mode = port_current_mode,
        .request_mode = port_request_mode,
        .restore_mode = port_restore_mode,
    };
    a->marker_path = bs_display_marker_path(cache_dir);
    a->output = output && output[0] ? bs_xstrdup(output) : NULL;
    char *error = NULL;
    a->os = bs_display_os_open(&a->answers, &error);
    if (!a->os) {
        BS_LOG_I("display", "%s: no refresh-rate switching", error);
        free(error);
    } else {
        log_displays(a);
    }
    restore_leftover(a, "at startup");
    return a;
}

void bs_display_adapter_settle(bs_display_adapter *a)
{
    if (!a || !a->os)
        return;
    bs_display_os_set_wake(a->os, NULL);
    if (a->pending_id) {
        bs_display_answer r;
        int rc = bs_display_wait_answer(a->os, &a->answers, a->pending_id, ANSWER_TIMEOUT_MS, &r);
        settle_marker(a, rc == 1);
    }
    restore_leftover(a, "at exit");
}

void bs_display_adapter_destroy(bs_display_adapter *a)
{
    if (!a)
        return;
    bs_display_adapter_settle(a);
    bs_display_os_close(a->os);
    free(a->marker_path);
    free(a->output);
    free(a);
}

const bs_display_port *bs_display_adapter_port(bs_display_adapter *a) { return &a->port; }
