/*
 * Dropped art textures kept for the next image of the same size and mip
 * levels: making storage is the costly part of an upload (ticket 27). At
 * most 16 and a byte cap (24 MB at 1080p, scaled with the framebuffer up
 * to 4x; batch 8's UR-16: it is outside the resident cap); a full pool
 * drops its oldest, so it keeps the sizes in use (ticket 31).
 *
 * Shared with the upload thread when there is one: then every call takes
 * the pool's own lock, and a texture put carries a fence the taker waits
 * on before writing, so the upload thread's context never overwrites a
 * texture a frame on the GPU may still draw. The cache and both uploaders
 * use it, which is why it has a file of its own.
 */
#ifndef BS_UI_TEXTURE_POOL_H
#define BS_UI_TEXTURE_POOL_H

#include <stdbool.h>
#include <stddef.h>

#include "ui/textures.h"

typedef struct bs_texture_pool bs_texture_pool;

bs_texture_pool *bs_texture_pool_create(void);
/* Loop thread, GL context current: deletes what it holds. */
void bs_texture_pool_destroy(bs_texture_pool *p);
/* Loop thread, before the upload thread starts and after it has ended. */
void bs_texture_pool_set_shared(bs_texture_pool *p, bool shared);
/* Loop thread, GL context current: the framebuffer the byte cap scales
 * with; a smaller cap drops the oldest at once. */
void bs_texture_pool_set_framebuffer(bs_texture_pool *p, int fb_w, int fb_h);

/* Loop thread, GL context current. The pool owns the texture from here:
 * kept (dropping its oldest while full by count or bytes), or deleted at
 * once if it is bigger than the whole cap. */
void bs_texture_pool_put(bs_texture_pool *p, bs_texture tex, int levels);
/* Loop thread, pool not shared: whether one of this size and levels is there. */
bool bs_texture_pool_has(const bs_texture_pool *p, int w, int h, int levels);
/* Takes one of this size and levels: its id, or 0. *fence (a GLsync, or
 * NULL) is the caller's to wait on and delete before it writes. */
unsigned bs_texture_pool_take(bs_texture_pool *p, int w, int h, int levels, void **fence);
/* Bytes of the textures it holds. */
size_t bs_texture_pool_bytes(bs_texture_pool *p);

#endif
