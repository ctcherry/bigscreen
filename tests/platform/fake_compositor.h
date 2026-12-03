/*
 * A fake compositor inside the test process (design D-display-tests), over
 * libwayland-server, for the three output protocols src/display/display.c
 * speaks: kde_output_device_v2 (through the registry, or as globals),
 * kde_output_management_v2 and zwlr_output_manager_v1. Nothing else: no
 * wl_compositor, so SDL's Wayland video driver can't use it (a test that
 * launches the real binary against it sets env->no_display).
 *
 * It runs on its own thread with its own event loop and listens on a
 * socket path the test gives it, so the library's blocking roundtrips, a
 * watcher thread and a client in another process all reach it. It never
 * reads XDG_RUNTIME_DIR or WAYLAND_DISPLAY.
 *
 * Every call below is made from the test's thread. The ones that change or
 * read the compositor's state run on the compositor's thread and return
 * when they have run and what they sent is in the socket, so the client's
 * next non-blocking dispatch reads it. fc_sync is the barrier the other
 * way. No sleeps.
 *
 * A request the fake has no handler for (anything display.c doesn't send)
 * calls a NULL function inside libwayland and crashes the test: the client
 * sent something the fake doesn't play.
 */
#ifndef FAKE_COMPOSITOR_H
#define FAKE_COMPOSITOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct fc fc;

typedef enum fc_shape {
    FC_KDE_REGISTRY, /* KWin 6.5+: outputs through kde_output_device_registry_v2 */
    FC_KDE_GLOBALS,  /* older KWin: one kde_output_device_v2 global per output */
    FC_WLR,          /* zwlr_output_manager_v1 */
    FC_NONE,         /* no output management (gamescope) */
} fc_shape;

typedef struct fc_options {
    fc_shape shape;
    uint32_t device_version;     /* 0: the vendored XML's (26); FC_KDE_GLOBALS: 20 */
    uint32_t management_version; /* 0: the vendored XML's (22) */
    uint32_t wlr_version;        /* 0: the vendored XML's (4) */
    bool also_wlr;               /* a KDE shape that offers the wlr manager too */
} fc_options;

typedef struct fc_mode {
    int32_t width, height, refresh_mhz;
    bool preferred;
    bool interlaced; /* sent as DRM_MODE_FLAG_INTERLACE in `cvt` (device v24+) */
} fc_mode;

typedef enum fc_answer {
    FC_APPLIED,        /* the output's current mode changes, then applied / succeeded */
    FC_FAILED,         /* failure_reason (management v12+, if a reason is set), then failed */
    FC_SILENT,         /* held: nothing until fc_answer_held */
    FC_CANCELLED,      /* wlr only */
    FC_DISCONNECT,     /* the client is destroyed without an answer */
    FC_PROTOCOL_ERROR, /* a protocol error on the configuration: fatal to the client's connection */
} fc_answer;

typedef struct fc_apply {
    char output[64];
    int mode; /* index as given to fc_output_add / fc_mode_add; -1: none named */
    int32_t width, height, refresh_mhz;
    bool interlaced;
    int hdr, wcg; /* KDE: what set_high_dynamic_range / set_wide_color_gamut sent; -1 = not sent */
} fc_apply;

typedef struct fc_counts {
    size_t clients;         /* connections accepted so far */
    size_t applies;         /* apply requests so far */
    size_t device_releases; /* kde_output_device_v2.release / zwlr_output_head_v1.release */
    size_t mode_releases;   /* kde_output_device_mode_v2.release / zwlr_output_mode_v1.release */
    size_t live_devices;    /* device and head resources alive now, over all clients */
    size_t live_modes;      /* mode resources alive now */
} fc_counts;

/* Listens on `socket_path` (absolute, under 108 bytes; made and unlinked
 * by the fake) and starts the thread. Never returns NULL: exits 99 when it
 * can't start. */
fc *fc_start(const char *socket_path, const fc_options *options);
void fc_stop(fc *c);

/* An output with its modes; `current` indexes modes, -1 = disabled.
 * Returns its index. Before or after clients connect. */
int fc_output_add(fc *c, const char *name, const char *make, const char *model, uint32_t priority,
                  const fc_mode *modes, size_t count, int current);
void fc_output_remove(fc *c, int output);
int fc_mode_add(fc *c, int output, const fc_mode *mode);
/* KDE: `removed` on the mode, and below mode version 26 the object is
 * destroyed at once, as the XML says. wlr: `finished`. */
void fc_mode_remove(fc *c, int output, int mode);
void fc_output_set_current(fc *c, int output, int mode);
/* KDE: the output's HDR capability and its HDR and wide colour gamut,
 * sent (device v3+) to every client and to later ones; an applied
 * configuration that sets them changes them. */
void fc_output_hdr(fc *c, int output, bool capable, bool hdr, bool wcg);

/* What every later apply gets (default FC_APPLIED). */
void fc_on_apply(fc *c, fc_answer answer, const char *reason);
/* wlr: the next configuration created sees the state move on before its
 * apply (a `done` with a new serial right after create_configuration, as
 * when an output changes), so that apply is cancelled. Every wlr apply is
 * also checked as wlroots does: a serial older than the last `done` is
 * cancelled whatever fc_on_apply says, and a head enabled or disabled
 * twice, or a live head left out, is a protocol error. */
void fc_wlr_change_during_next_configuration(fc *c);
/* Answers the oldest held (FC_SILENT) apply. */
void fc_answer_held(fc *c, fc_answer answer, const char *reason);
/* Ends every connection (the compositor closed it). */
void fc_disconnect_clients(fc *c);

/* A wedged compositor: fc_pause returns once the compositor's thread is
 * held, and until fc_resume it reads nothing and answers nothing (new
 * connections still land in the listen backlog). Nothing else may be
 * called on `c` in between. */
void fc_pause(fc *c);
void fc_resume(fc *c);

/* The barrier: returns once the compositor has handled everything any
 * client had sent before the call. */
void fc_sync(fc *c);
/* For a client in another process: waits until that many applies have
 * arrived. false after timeout_ms (only how long a broken build takes to
 * fail). */
bool fc_wait_applies(fc *c, size_t count, int timeout_ms);

fc_counts fc_counts_now(fc *c);
fc_apply fc_apply_at(fc *c, size_t index);
/* The output's current mode as the compositor has it ({0} when disabled). */
fc_mode fc_output_current(fc *c, int output);

#endif
