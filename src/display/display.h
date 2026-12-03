/*
 * The Display Mode Switcher's Wayland side (spec module 14): a small,
 * standalone library over libwayland-client only. No SDL, no GL, no core
 * headers, no allocator wrappers: the Supervisor (cli/watcher.h) links it as is
 * before anything else is loaded, and the app links it behind the core's
 * display port (src/platform/display_port.c).
 *
 * The backend is picked from the Wayland registry (wayfinder 15):
 *   - kde_output_management_v2 with kde_output_device_v2 (the outputs come
 *     as globals on older KWin, through kde_output_device_registry_v2 from
 *     version 21 on): BS_DISPLAY_BACKEND_KDE, the one v1 targets;
 *   - zwlr_output_manager_v1 (cage, sway): BS_DISPLAY_BACKEND_WLR, which
 *     ships untested;
 *   - anything else (gamescope, X11, no compositor): BS_DISPLAY_BACKEND_NONE,
 *     where outputs may still be listed but nothing can be switched.
 * Every interface is bound at the lower of the compositor's version and the
 * vendored XML's (protocols/README.md).
 *
 * A mode change is asynchronous: bs_display_request_mode sends it and
 * returns a request id; the compositor's answer (KDE applied()/failed(),
 * wlr succeeded/failed/cancelled) arrives later through bs_display_dispatch
 * and is collected with bs_display_take_result, or waited for with
 * bs_display_wait. A connection is single-threaded: one thread calls
 * everything here; another may only poll bs_display_fd.
 *
 * Refresh rates are integers in mHz, as both protocols give them
 * (23976 = 23.976 Hz).
 */
#ifndef BS_DISPLAY_H
#define BS_DISPLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "display/mode_pick.h" /* bs_display_os_mode, BS_DISPLAY_NAME_MAX, the pick */

typedef enum bs_display_backend {
    BS_DISPLAY_BACKEND_NONE,
    BS_DISPLAY_BACKEND_KDE,
    BS_DISPLAY_BACKEND_WLR,
} bs_display_backend;

/* A snapshot of one output, valid until the next call on the connection. */
typedef struct bs_display_output {
    const char *name;        /* connector, e.g. "HDMI-A-2" ("" if unknown) */
    const char *description; /* make and model, or the compositor's description */
    bool enabled;
    bool has_priority;       /* KDE v18+: lower is earlier (1 = primary) */
    uint32_t priority;
    const bs_display_os_mode *modes; /* with the compositor's `preferred` */
    size_t mode_count;
    int current; /* index into modes, -1 = none (disabled) */
    /* HDR output (ticket 03): KDE only. Whether bs_display_request can set
     * HDR on it (the output's capability, management v4+), and its HDR
     * and wide colour gamut now (BS_DISPLAY_FLAG_*; KEEP: not known). */
    bool hdr_capable;
    uint8_t hdr, wcg;
} bs_display_output;

typedef struct bs_display bs_display;

/* Connects to `socket` (NULL: $WAYLAND_DISPLAY), picks the backend and
 * reads every output and mode (a few roundtrips). NULL with *error set to a
 * malloc'd sentence when there is no Wayland compositor to talk to. */
bs_display *bs_display_connect(const char *socket, char **error);
/* The same, giving up when the compositor hasn't answered every read
 * within timeout_ms of the call (< 0: waits as long as it takes, as
 * bs_display_connect does): NULL with *error set. The Supervisor's
 * connection (Codex PX-4): a compositor that accepts the connection but
 * answers nothing must not keep it, and the instance lock, forever. */
bs_display *bs_display_connect_within(const char *socket, int timeout_ms, char **error);
void bs_display_disconnect(bs_display *d);

bs_display_backend bs_display_backend_of(const bs_display *d);
/* "KDE (kde_output_management_v2 v21)", "wlroots (...)" or "none". */
const char *bs_display_backend_label(const bs_display *d);

size_t bs_display_output_count(bs_display *d);
bool bs_display_output_at(bs_display *d, size_t index, bs_display_output *out);
/* The output called `name`, or with NULL or "" the default: the only
 * enabled output, else the enabled one with the lowest priority, else the
 * first enabled. false when there's no such output. */
bool bs_display_output_find(bs_display *d, const char *name, bs_display_output *out);

/* Asks the compositor to set `output`'s mode (NULL/"": the default) to the
 * one bs_display_modes_pick finds. Returns the request's id (> 0), or 0 when
 * it can't be asked: no backend that switches, no such output or mode, or
 * the connection is gone. */
uint32_t bs_display_request_mode(bs_display *d, const char *output, int32_t width, int32_t height,
                                 int32_t refresh_mhz);
/* The same, also setting the output's HDR and wide colour gamut
 * (BS_DISPLAY_FLAG_ON/OFF; KEEP leaves one as it is) in the same
 * configuration, so the TV re-locks once. 0 when HDR or WCG is asked of an
 * output that isn't hdr_capable. WCG is left alone where the output has no
 * such capability. */
uint32_t bs_display_request(bs_display *d, const char *output, int32_t width, int32_t height, int32_t refresh_mhz,
                            uint8_t hdr, uint8_t wcg);

/* Whether the connection is gone (every call then gives 0, false or -1). */
bool bs_display_lost(const bs_display *d);
/* Why, for one log line: "protocol error 1 on wl_display", the errno's
 * text, or "the compositor closed the connection". "" while not lost. */
void bs_display_lost_reason(const bs_display *d, char *out, size_t size);

/* The connection's fd, to poll for POLLIN. */
int bs_display_fd(const bs_display *d);
/* Sends what is queued and handles what has arrived, without blocking.
 * 0, or -1 once the connection is lost. */
int bs_display_dispatch(bs_display *d);

typedef struct bs_display_result {
    uint32_t id;
    bool applied;
    char reason[128]; /* the compositor's failure reason, if it gave one */
} bs_display_result;

/* The oldest answer not yet taken. */
bool bs_display_take_result(bs_display *d, bs_display_result *out);
/* Dispatches until request `id` is answered (and takes that answer) or
 * timeout_ms passes. 1 applied, 0 failed, -1 timed out or lost. */
int bs_display_wait(bs_display *d, uint32_t id, int timeout_ms, bs_display_result *out);

/* Outputs coming and going after connecting (ticket 17, Display loss): an
 * output removed (KDE `removed`, wlr `finished`, or its registry global
 * going away) is gone; an output announced later is back once its name and
 * properties have arrived (`done`). Collected by bs_display_dispatch; the
 * oldest is dropped past BS_DISPLAY_CHANGES_MAX untaken. */
typedef struct bs_display_change {
    bool back; /* else gone */
    char name[BS_DISPLAY_NAME_MAX];
} bs_display_change;

#define BS_DISPLAY_CHANGES_MAX 16

/* The oldest change not yet taken. */
bool bs_display_take_change(bs_display *d, bs_display_change *out);

#endif
