/*
 * Art uploads on their own thread, with a GL context sharing the loop's
 * (Linux's default; upload_context_os.h makes the context). Loaders
 * submit decoded images; the thread uploads all that is queued as one
 * batch through a 32 MB staging buffer, has the GPU make the mipmaps,
 * waits until the batch is complete on the GPU, and hands it back.
 */
#ifndef BS_UI_UPLOAD_THREAD_H
#define BS_UI_UPLOAD_THREAD_H

#include <stddef.h>

#include "ui/texture_load.h"
#include "ui/texture_pool.h"
#include "ui/textures_stats.h"

typedef struct bs_upload_thread bs_upload_thread;

/* On the upload thread, no lock held: a batch of n images linked by
 * ->next, each complete on the GPU (tex set) with its pixels freed, and
 * the ms the batch took. The receiver wakes the loop. */
typedef void (*bs_upload_batch_fn)(void *ctx, bs_texture_load *batch, size_t n, double batch_ms);

/* Loop thread, GL context current. Returns once the thread's context is
 * current, or NULL if there is no upload thread (no shared context, or it
 * could not be made current: logged where that is a surprise); the caller
 * then uploads on the loop. */
bs_upload_thread *bs_upload_thread_start(bs_texture_pool *pool, bs_textures_stats *stats, bs_upload_batch_fn done,
                                         void *ctx);
/* Any thread. The upload thread holds the image until `done` hands it back. */
void bs_upload_thread_submit(bs_upload_thread *t, bs_texture_load *load);
/* Loop thread, after every submitter has stopped: finishes the batch in
 * hand (`done` still runs for it), joins, destroys the context. Images
 * still queued are the caller's again, untouched. */
void bs_upload_thread_stop(bs_upload_thread *t);

#endif
