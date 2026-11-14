/*
 * libmpv opened on first use (mpv_lazy.c, O14), and opened ahead of the
 * first Play (ticket 226).
 *
 * The first mpv_* call opens the library. On the first Play that call is
 * mpv_create, on the loop thread, inside the Play's start check answer
 * (the file-probe drain): on Windows the 120 MB libmpv-2.dll, read and
 * scanned by Defender, and on Linux the ~200 libraries behind libmpv.so
 * (about 140 ms on the dev box). bs_mpv_lazy_preload opens it on a thread
 * of its own instead, once the first screen is up, so the first Play finds
 * it open. The two never race: both open it through one pthread_once, and
 * a Play that comes while the thread is still opening it waits for that
 * open rather than starting a second.
 */
#ifndef BS_UI_MPV_LAZY_H
#define BS_UI_MPV_LAZY_H

#include <stdbool.h>

/* Opens libmpv on a short-lived thread of its own, once per process; a
 * second call does nothing. If no thread can be started, nothing happens
 * and the first mpv_* call opens it as before. */
void bs_mpv_lazy_preload(void);
/* True once the library has been opened (or found missing); never opens
 * it. */
bool bs_mpv_lazy_tried(void);

#endif
