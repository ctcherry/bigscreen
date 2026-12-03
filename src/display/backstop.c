/* The next-start backstop; see backstop.h. */
#include "display/backstop.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "display/marker.h"

int bs_display_wait_answer(bs_display_os *os, bs_display_answers *answers, uint32_t id, int timeout_ms,
                           bs_display_answer *out)
{
    *out = (bs_display_answer){0};
    if (!bs_display_answers_take_id(answers, id, out)) {
        bs_display_os_pump(os, id, timeout_ms);
        if (!bs_display_answers_take_id(answers, id, out))
            return -1;
    }
    return out->applied ? 1 : 0;
}

static bs_display_restore restore_marker(bs_display_os *os, bs_display_answers *answers, const char *path,
                                         int timeout_ms, bool unsure, char *detail, size_t detail_size)
{
    bs_display_marker m;
    int err = bs_display_marker_read(path, &m);
    if (err == ENOENT) {
        snprintf(detail, detail_size, "no display-mode marker");
        return BS_DISPLAY_RESTORE_NONE;
    }
    if (err) {
        snprintf(detail, detail_size, "the display-mode marker %s is unreadable (%s), so it was deleted", path,
                 strerror(err));
        bs_display_marker_remove(path);
        return BS_DISPLAY_RESTORE_INVALID;
    }
    /* A marker from before the Display's name was recorded names none:
     * it is the default Display's. */
    const char *name = m.display[0] ? m.display : m.device[0] ? m.device : "the default output";
    /* By its id, else by its name (marker.h, Codex PX-3). */
    bs_display_os_info info;
    const char *display = m.device;
    if (os && (!display[0] || !bs_display_os_current_mode(os, display, &info)))
        display = m.display;
    if (!os || !bs_display_os_current_mode(os, display, &info)) {
        snprintf(detail, detail_size, "the display-mode marker names %s, which isn't connected; it stays for later",
                 name);
        return BS_DISPLAY_RESTORE_FAILED;
    }
    const bs_display_os_mode old = {
        .width = m.width, .height = m.height, .refresh_mhz = m.refresh_mhz, .hdr = m.hdr, .wcg = m.wcg};
    /* HDR (ticket 03): a flag the marker records counts where the Display
     * says its state; one it can't set any more is left as it is. */
    bool flags_ok = (!old.hdr || !info.current.hdr || info.current.hdr == old.hdr) &&
                    (!old.wcg || !info.current.wcg || info.current.wcg == old.wcg);
    bs_display_os_mode ask = old;
    if (!info.hdr_capable) {
        ask.hdr = ask.wcg = BS_DISPLAY_FLAG_KEEP;
        flags_ok = true;
    }
    if (ask.hdr == info.current.hdr)
        ask.hdr = BS_DISPLAY_FLAG_KEEP; /* only what differs */
    if (ask.wcg == info.current.wcg)
        ask.wcg = BS_DISPLAY_FLAG_KEEP;
    char hdr_note[24] = "";
    if (old.hdr)
        snprintf(hdr_note, sizeof hdr_note, ", HDR %s", old.hdr == BS_DISPLAY_FLAG_ON ? "on" : "off");
    if (info.current.width == old.width && info.current.height == old.height &&
        info.current.refresh_mhz == old.refresh_mhz && flags_ok) {
        if (unsure) {
            snprintf(detail, detail_size, "%s reports %dx%d@%.3f Hz, but a switch got no answer; the marker stays",
                     name, (int)m.width, (int)m.height, m.refresh_mhz / 1000.0);
            return BS_DISPLAY_RESTORE_FAILED;
        }
        bs_display_marker_remove(path);
        snprintf(detail, detail_size, "%s is already at %dx%d@%.3f Hz%s; marker deleted", name, (int)m.width,
                 (int)m.height, m.refresh_mhz / 1000.0, hdr_note);
        return BS_DISPLAY_RESTORE_ALREADY;
    }
    uint32_t id = bs_display_os_restore_desktop(os, display, &ask);
    if (!id) {
        snprintf(detail, detail_size, "can't put %s back to %dx%d@%.3f Hz (no such mode, or the compositor can't "
                 "switch); the marker stays", name, (int)m.width, (int)m.height, m.refresh_mhz / 1000.0);
        return BS_DISPLAY_RESTORE_FAILED;
    }
    bs_display_answer answer;
    int rc = bs_display_wait_answer(os, answers, id, timeout_ms, &answer);
    if (rc == 1) {
        bs_display_marker_remove(path);
        snprintf(detail, detail_size, "put %s back to %dx%d@%.3f Hz%s; marker deleted", name, (int)m.width,
                 (int)m.height, m.refresh_mhz / 1000.0, hdr_note);
        return BS_DISPLAY_RESTORE_DONE;
    }
    snprintf(detail, detail_size, "putting %s back to %dx%d@%.3f Hz %s%s%s; the marker stays", name, (int)m.width,
             (int)m.height, m.refresh_mhz / 1000.0, rc == 0 ? "failed" : "got no answer",
             answer.reason[0] ? ": " : "", answer.reason);
    return BS_DISPLAY_RESTORE_FAILED;
}

bs_display_restore bs_display_restore_marker(bs_display_os *os, bs_display_answers *answers, const char *path,
                                             int timeout_ms, char *detail, size_t detail_size)
{
    return restore_marker(os, answers, path, timeout_ms, false, detail, detail_size);
}

bs_display_restore bs_display_restore_marker_unsure(bs_display_os *os, bs_display_answers *answers, const char *path,
                                                    int timeout_ms, char *detail, size_t detail_size)
{
    return restore_marker(os, answers, path, timeout_ms, true, detail, detail_size);
}
