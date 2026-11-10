/*
 * The texture cache's upload thread needs a GL context that shares the
 * loop's (textures.c, ticket 27). Making one is per OS (ADR 0012):
 * upload_context_linux.c makes a surfaceless EGL context,
 * upload_context_win32.c a second WGL context through SDL. Without one,
 * art is uploaded on the loop thread under the frame budget.
 */
#ifndef BS_UI_UPLOAD_CONTEXT_OS_H
#define BS_UI_UPLOAD_CONTEXT_OS_H

#include <stdbool.h>

typedef struct bs_upload_context bs_upload_context;

/* Whether art goes up on the upload thread unless BIGSCREEN_UPLOAD_THREAD
 * says (0 or 1): yes on Linux; no on Windows, where NVIDIA keeps a driver
 * thread waking 10 times a second for every context that has existed
 * (ticket 24), so one context is the default there. */
bool bs_upload_thread_by_default(void);

/* On the loop thread, with its context current: a context sharing it, or
 * NULL (logged where it is a surprise) to upload on the loop thread. */
bs_upload_context *bs_upload_context_create(void);
/* On the upload thread, first: false (logged) if it can't be made current. */
bool bs_upload_context_make_current(bs_upload_context *u);
/* On the upload thread, last, whether or not it was made current. */
void bs_upload_context_release(bs_upload_context *u);
/* On the loop thread, once the upload thread has ended. NULL is fine. */
void bs_upload_context_destroy(bs_upload_context *u);

#endif
