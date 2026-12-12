/*
 * The Player port over libmpv's OpenGL render API (spec module 13, ADR
 * 0005). It lives beside the loop because it needs the window's GL context
 * (SDL's: EGL or GLX on Linux, WGL on Windows) and, on Wayland, its
 * display; only the binary links it (the core never sees mpv).
 *
 * mpv starts on the first load (vo=libmpv), with:
 *   - OSC, mpv's input bindings and its terminal off: bigscreen owns input;
 *   - profile=fast as the base, and hwdec the platform's default (ADR 0005's
 *     amendment), given by app_os_*.c: vaapi on Linux, with
 *     MPV_RENDER_PARAM_WL_DISPLAY (X11_DISPLAY under X11) so VA-API decodes
 *     zero-copy; exactly d3d11va-copy on Windows (no display parameter);
 *     mpv falls back to software decoding by itself; gpu-hwdec-interop
 *     names only the interop that hwdec needs (vaapi, or none for a copy
 *     mode), so the render context doesn't load every one (ticket 227);
 *   - SRT (and other unstyled text subtitles) in Inter with a soft shadow,
 *     from the shipped font dir; ASS and PGS keep their own look;
 *   - then the config's [mpv] overrides (the load's options), applied last.
 * Per file, unless [mpv] set them: once the first frame is decoded (still
 * paused) video-sync=display-resample up to 1080p and audio above, and for
 * HDR output's decision (hdr_rules.h): an HDR10 file, with the desktop in
 * HDR, goes out as HDR10 (target-trc=pq, target-prim=bt.2020, the surface
 * tagged PQ, hdr_surface.h); otherwise 2160p HDR gets
 * vf=format:dolbyvision=no, tone-mapping=clip and
 * gamut-mapping-mode=clip, as before. Then it reports BS_PLAYER_LOADED with the
 * height and the frame rate (container-fps, else estimated-vf-fps); the
 * core switches the display and holds if it must (ticket 10), sets
 * display-fps-override through the port and unpauses.
 *
 * Threads: mpv's wakeup and render-update callbacks only call the wake
 * function (bs_ui_wake). On wake the loop drains mpv's events into the core
 * (bs_mpv_player_drain, from workers.c). While the playback screen shows
 * video the loop renders a frame into the default framebuffer every vsync
 * (paused: only when mpv has a new one), draws the UI over it, swaps and
 * reports the swap. Every command is asynchronous, so a slow Media Share
 * never blocks the loop. Synchronous reads wait for mpv's core thread, so
 * after an mpv has started they are made only at a file's first frame
 * (height, transfer, frame rate, chapters, tracks), never on a handle with
 * a stop out (ADR 0005's amendment); the log's other values, and the Info
 * Panel's stats (request_stats, a batch of gets about once a second while
 * the panel shows), are observed or asked for asynchronously.
 */
#ifndef BS_UI_PLAYER_MPV_H
#define BS_UI_PLAYER_MPV_H

#include <SDL3/SDL.h>
#include <stdbool.h>

#include "core/ports.h"

typedef struct bs_mpv_player bs_mpv_player;

/* `font_dir` holds Inter-*.ttf (for subtitles). `hwdec` is the platform's
 * default hwdec ("vaapi", "d3d11va-copy"), which [mpv] may override.
 * Starts nothing yet. */
bs_mpv_player *bs_mpv_player_create(const char *font_dir, const char *hwdec);
void bs_mpv_player_destroy(bs_mpv_player *p);
const bs_player_port *bs_mpv_player_port(bs_mpv_player *p);

/* The loop's window, its GL context current on this thread from now until
 * detach. Loads before attach (or after detach) are refused. */
void bs_mpv_player_attach(bs_mpv_player *p, SDL_Window *window);
/* Frees the render context (GL context still current) and mpv. */
void bs_mpv_player_detach(bs_mpv_player *p);
/* The window's framebuffer depth, bits a channel (the loop reads it once
 * its context is up): HDR10 needs 10. */
void bs_mpv_player_set_fb_bits(bs_mpv_player *p, int bits);
/* Called from mpv's threads when there are events or a new frame; NULL
 * unhooks it. */
void bs_mpv_player_set_wake(bs_mpv_player *p, void (*wake)(void));

/* Delivers every pending event, in order. Returns how many. */
size_t bs_mpv_player_drain(bs_mpv_player *p, void (*deliver)(void *ctx, const bs_player_event *event), void *ctx);
/* mpv has a new frame to show (consumes the render-update flag). */
bool bs_mpv_player_frame_ready(bs_mpv_player *p);
/* Renders the current frame into framebuffer `fbo` (0: the window's;
 * HDR10's video layer, hdr_compose.h), without waiting for its target time. */
void bs_mpv_player_render(bs_mpv_player *p, unsigned fbo, int fb_w, int fb_h);
/* HDR output (.scratch/hdr-output): before each frame with video. True
 * when mpv renders PQ/BT.2020 now (as it confirmed) and the surface's PQ
 * description is ready: the loop then draws through hdr_compose.h. */
bool bs_mpv_player_hdr_frame(bs_mpv_player *p);
/* Before every swap, video or not: whether this frame was composed in PQ.
 * The surface is tagged PQ exactly then, sRGB otherwise. */
void bs_mpv_player_hdr_shown(bs_mpv_player *p, bool pq);
/* The loop couldn't compose a PQ frame (hdr_compose.h failed): it drew
 * that frame as SDR, and mpv is asked for SDR, for the rest of the run. */
void bs_mpv_player_hdr_compose_failed(bs_mpv_player *p);
/* SDL_EVENT_WINDOW_HDR_STATE_CHANGED: the desktop's HDR went on or off;
 * the playing file is decided again. */
void bs_mpv_player_desktop_hdr_changed(bs_mpv_player *p);
/* Where subtitles sit, as mpv's sub-pos (100 = the bottom): the loop
 * moves them up above the Playback Overlay and the mini progress bar
 * while those show. Left alone when [mpv] sets sub-pos. */
void bs_mpv_player_set_subtitle_pos(bs_mpv_player *p, int percent);
/* Right after the swap that showed it. */
void bs_mpv_player_report_swap(bs_mpv_player *p);
/* Opens libmpv ahead of the first Play, on a thread of its own
 * (mpv_lazy.h, ticket 226), unless mpv has started or can't. The loop
 * calls it once its first screen is up. Starts no mpv. */
void bs_mpv_player_preload(bs_mpv_player *p);

#endif
