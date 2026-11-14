/*
 * What the headless GL tests (test_render_gl.c, test_render_gl_stress.c)
 * put around the real gfx.c, text.c and textures.c: an offscreen EGL
 * context, an art store that serves one in-memory JPEG for every key, and
 * stand-ins for the loop's wake, the Artwork Pipeline's hurry and the
 * upload thread's context (UR-7).
 *
 * The context is on Mesa's surfaceless platform or an EGL device, never
 * EGL_DEFAULT_DISPLAY, so nothing connects to the desktop's Wayland or X
 * server and no window opens: the frames go to a pbuffer.
 */
#ifndef BS_TESTS_RENDER_GL_SUPPORT_H
#define BS_TESTS_RENDER_GL_SUPPORT_H

#include <stdatomic.h>
#include <stdbool.h>

/* The exit code meson counts as a skipped test. */
#define RGL_SKIP 77

/* The pbuffer's size: frames of any size up to it can be drawn. */
#define RGL_W 3840
#define RGL_H 2160

/* An OpenGL 3.3 core context current on a RGL_W x RGL_H pbuffer, or false
 * (why, in `why`) when this machine has no EGL device that can make one. */
bool rgl_open(const char **why);
void rgl_close(void);

/* Whether textures.c gets a real shared EGL context for its upload thread
 * (bs_upload_context_create), and whether that is its default. Off (the
 * default): art is uploaded on the loop thread, as on Windows. Set before
 * bs_textures_create. */
extern bool rgl_upload_contexts;
/* Whether this EGL display can give the upload thread its context
 * (EGL_KHR_surfaceless_context): without it textures.c falls back to
 * loop uploads, and the thread cases skip with a line. */
bool rgl_upload_thread_possible(void);
/* Upload contexts made current so far (one for each upload thread that
 * started): the thread cases check it rose, so a silent fallback to loop
 * uploads fails them (Codex R2T-4). */
extern atomic_int rgl_thread_contexts;

/* bs_ui_wake calls so far. */
extern atomic_int rgl_wakes;
/* bs_artwork_hurry calls so far: [1] for keys starting "bad-", [0] the rest. */
extern atomic_int rgl_hurries[2];
/* bs_artwork_remake calls so far. */
extern atomic_int rgl_remakes;

/* The art store's reads of keys starting "held-" wait while the hold is
 * on, then go on as for the rest of the key ("held-missing-x" has no
 * file). rgl_held_reads counts the reads waiting now. */
void rgl_hold(bool on);
int rgl_held_reads(void);

/* Unsets every BIGSCREEN_* variable, so a developer's experiment switches
 * don't change what the tests see. */
void rgl_clean_env(void);

/* The shipped fonts (assets/fonts in the source tree). */
const char *rgl_font_dir(void);

#endif
