/*
 * One image on its way from its file to the GPU: what a loader made of it
 * and what an uploader makes of that. The texture cache's entry holds one
 * (textures.c); the uploaders (upload_loop.h, upload_thread.h) see nothing
 * else of an entry.
 *
 * Whose it is. A load belongs to whoever holds it, and only the holder
 * reads or writes any field of it:
 *   - the loop thread, whenever its entry is not E_QUEUED;
 *   - while the entry is E_QUEUED, in turn: the loaders' queue (under the
 *     cache's lock), the loader that took it (no lock), then either the
 *     cache's results list (under the cache's lock), or the upload thread's
 *     queue (under its lock), the upload thread (no lock) and then the
 *     results list.
 * The loop thread gets it back when it takes the results (take_loads).
 */
#ifndef BS_UI_TEXTURE_LOAD_H
#define BS_UI_TEXTURE_LOAD_H

#include <stdbool.h>
#include <stddef.h>

#include "platform/art_image.h"
#include "ui/textures.h"

typedef struct bs_texture_load {
    /* Written by the loader that decoded it. */
    bs_image pixels;        /* RGBA; px NULL = no file, or one that didn't decode */
    int levels;             /* mip levels held in pixels: 0 = level 0 only and the GPU makes the rest (upload thread);
                             * 1 or more = every level the texture has (loop uploads) */
    int stored_w, stored_h; /* the file's size, before any fit */
    bool mips;              /* its texture has a mip chain */
    bool reduced;           /* decoded smaller than the file (fitted to the framebuffer) */
    size_t bytes;           /* of pixels, every level held */
    int io_slot;            /* its art_io record (ticket 37), -1 = none */
    /* Written by the uploader. */
    bs_texture tex;         /* id 0 until its storage exists; complete on the GPU once the uploader reports it */
    int up_level, up_row;   /* loop uploads: the next chunk */
    struct bs_texture_load *next; /* the uploader's own lists */
} bs_texture_load;

#endif
