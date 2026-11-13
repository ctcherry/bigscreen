/*
 * The texture cache's scheduling rules (textures.c), with no GL and no
 * threads, so tests/ui/ can check them on every OS: which want list an ask
 * goes on, the loaders' queue order, whether prefetches may start and how
 * many, which decoded image uploads next and whether it may, what decoded
 * art is dropped before its upload, what leaves the GPU over the cap, and
 * what becomes of a finished load. (Whether a pump is blocked is
 * bs_fit_pump_blocked in texture_rules.h, from the loop design.)
 *
 * Frame numbers: `frame` is always the cache's frame counter at the call
 * (it goes up at the end of bs_textures_end_frame). So during a frame's
 * drawing and its end_frame it is that frame's number; in the next
 * begin_frame or pump it is one more.
 *
 * Lists are arrays of pointers to items (the cache's entries start with
 * their item).
 */
#ifndef BS_UI_TEXTURE_SCHED_H
#define BS_UI_TEXTURE_SCHED_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BS_TEXSCHED_MAX_QUEUED 6  /* loads handed to the loaders at once */
#define BS_TEXSCHED_SOON_SLOTS (BS_TEXSCHED_MAX_QUEUED - 1) /* prefetches leave a loader slot for visible art */
#define BS_TEXSCHED_STALE_FRAMES 30 /* decoded art nobody asked for in this many frames is dropped before its upload */
#define BS_TEXSCHED_RECENT_FRAMES 60 /* a prefetch never makes room by evicting art wanted this recently */
#define BS_TEXSCHED_ROOM_BATCH 8  /* textures' worth of old art evicted at a time to make room for prefetches */
#define BS_TEXSCHED_STARVE_FRAMES 8 /* costly new storage waits at most this many frames */

/* One image as the rules see it. The loop thread's alone, in every state. */
typedef struct bs_texsched_item {
    uint64_t last_wanted; /* the frame a painter last asked for it, shown or prefetched */
    uint64_t drawn;       /* frame + 1 a painter last asked for it to draw; 0 = never */
    uint64_t queued_at;   /* frame + 1 its load started */
    unsigned rank;        /* the order it was asked for in last_wanted's frame */
    size_t bytes;         /* what it counts against the caps: its pixels while decoded, its texture while resident */
    bool soon;            /* its load was queued as a prefetch */
    bool pinned;          /* shown by the screen the playback screen covers (ticket 41) */
} bs_texsched_item;

/* ---- Asks ---- */

typedef enum bs_texsched_list { BS_TEXSCHED_LIST_NONE, BS_TEXSCHED_LIST_NOW, BS_TEXSCHED_LIST_SOON } bs_texsched_list;

/* The want list an ask puts an image on: `visible` (bs_textures_get, _ask)
 * or a prefetch; `loadable` = not loaded and not with a loader; on_now and
 * on_soon = already on that list this frame. A visible ask goes on the
 * visible list even if a prefetch listed it earlier in the frame (UR-9). */
bs_texsched_list bs_texsched_list_for(bool visible, bool loadable, bool on_now, bool on_soon);

/* ---- The loaders' queue ---- */

/* The order the visible list's loads are handed to the loaders, at a
 * frame's end: art drawn this frame without it (a card on screen waiting)
 * first, then art only asked for (bs_textures_ask with no draw yet), each
 * in the order asked. Without it a card that came on screen waited behind
 * every image asked for ahead of it; at the resident cap those could be
 * asked, loaded and dropped again every frame, and the card never loaded
 * (UR-19). Writes indices of `now` to order[]; returns n. Either prefetch. */
size_t bs_texsched_visible_order(const bs_texsched_item *const *now, size_t n, uint64_t frame, size_t *order);

/* Direction-aware prefetch only: */

/* The queued loads not started yet, at a frame's end: those no painter
 * asked for this frame are cancelled; the rest are put in order, on screen
 * first (as they were), then prefetches nearest first (by rank). A prefetch
 * drawn this frame counts as on screen from now (its `soon` is cleared).
 * Writes the kept jobs' indices to order[] in their new order; returns how
 * many. n is at most BS_TEXSCHED_MAX_QUEUED. */
size_t bs_texsched_order_jobs(bs_texsched_item *const *jobs, size_t n, uint64_t frame, size_t *order);

/* The index a new load is inserted at in the ordered queue: on screen
 * ahead of every prefetch not started yet, a prefetch last. */
size_t bs_texsched_job_slot(const bs_texsched_item *const *jobs, size_t n, bool soon);

/* ---- Whether prefetches may start (direction-aware only) ---- */

typedef struct bs_texsched_load {
    size_t cap;            /* the resident cap, bytes */
    size_t decoded_cap;    /* the cap on decoded art waiting */
    size_t resident_bytes, decoded_bytes;
    size_t avg;            /* a texture's bytes, on average so far */
    int queued;            /* loads with the loaders (and the upload thread) */
    bool loop_uploads;     /* decoded art waits for the loop (no upload thread) */
} bs_texsched_load;

/* Spare capacity only: no prefetch starts in a frame that drew a card
 * without its art, or with no loader slot to spare. */
bool bs_texsched_prefetch_open(int queued, unsigned shown_waiting);

/* Bytes of old art (bs_texsched_make_room) to evict before this frame's
 * prefetches are sized: 0 while one more texture fits. */
size_t bs_texsched_room_wanted(const bs_texsched_load *s);

/* Bytes the prefetches may bring in this frame: what is left of the
 * resident cap after what is resident, decoded and loading, and of half
 * the decoded cap (the other half is visible art's). */
size_t bs_texsched_prefetch_room(const bs_texsched_load *s);

/* How many of `wanted` loadable prefetches start. */
int bs_texsched_prefetch_starts(int wanted, int queued, size_t room, size_t avg);

/* ---- Uploads on the loop ---- */

/* Whether x uploads before b. Direction-aware: on screen in the last frame
 * first, then wanted most lately, then in the order asked. Else: drawn
 * most lately, then wanted most lately. */
bool bs_texsched_upload_before(const bs_texsched_item *x, const bs_texsched_item *b, uint64_t frame, bool directed);

/* The waiting image to upload next: its index, or -1 if none wait. */
int bs_texsched_next_upload(const bs_texsched_item *const *waiting, size_t n, uint64_t frame, bool directed);

typedef enum bs_texsched_gate {
    BS_TEXSCHED_GO,
    BS_TEXSCHED_WAIT_ROOM,    /* prefetched, and it would take the resident cap's last room: until a frame changes that */
    BS_TEXSCHED_WAIT_STORAGE, /* it needs new storage and this step may not make any */
} bs_texsched_gate;

/* Whether the next image may start now. `pooled`: storage of its size is
 * in the pool. `may_make`: this step may make new storage. */
bs_texsched_gate bs_texsched_upload_gate(const bs_texsched_item *e, uint64_t frame, bool directed, size_t resident_bytes,
                                         size_t cap, bool pooled, bool may_make);

typedef struct bs_texsched_storage {
    bool may_make; /* this step may make a texture's new storage */
    bool alone;    /* and if it does, nothing else goes in the frame */
} bs_texsched_storage;

/* Whether a step of a frame's uploads may make new storage. spent_ms: the
 * frame's texture work so far, CPU plus the GPU estimate. make_ms: the
 * running estimate of new storage; recent_ms: the median of the last few
 * (make_ms if none yet). made_frame: frame + 1 new storage was last made, 0
 * = never. As a frame's first step: under a quarter of the budget spent;
 * storage costlier than what is left goes alone in its frame, at most once
 * in as many frames as it takes budgets (BS_TEXSCHED_STARVE_FRAMES at
 * most). Later in a frame: if the recent estimate fits what is left. */
bs_texsched_storage bs_texsched_storage_step(bool first_step, double spent_ms, double budget_ms, double make_ms,
                                             double recent_ms, uint64_t made_frame, uint64_t frame);

/* ---- Decoded art dropped before its upload ---- */

typedef enum bs_texsched_prune {
    BS_TEXSCHED_KEEP,
    BS_TEXSCHED_DROP_STALE,       /* nobody asked for it in BS_TEXSCHED_STALE_FRAMES */
    BS_TEXSCHED_DROP_LEFT_WINDOW, /* only prefetched, and out of the window (direction-aware) */
    BS_TEXSCHED_DROP_OVER_CAP,    /* the least wanted, while more than the decoded cap waits */
} bs_texsched_prune;

/* A verdict for each waiting image; returns how many are dropped. Pinned
 * art is dropped only by the cap. */
size_t bs_texsched_prune_waiting(const bs_texsched_item *const *waiting, size_t n, uint64_t frame, bool directed,
                                 size_t decoded_bytes, size_t decoded_cap, bs_texsched_prune *verdict);

/* ---- What leaves the GPU ---- */

/* At a frame's end, over the cap: the resident textures to drop, in order,
 * until under it. First those not wanted in this frame or the last, least
 * lately wanted first. Then (direction-aware) prefetched art not drawn in
 * the last recent_frames, asked for longest ago first, then farthest in the
 * window. Never pinned art. Writes their indices to drop[]; returns how
 * many, and in *from_window how many of them the second rule took. */
size_t bs_texsched_evict(const bs_texsched_item *const *resident, size_t n, uint64_t frame, bool directed,
                         uint64_t recent_frames, size_t resident_bytes, size_t cap, size_t *drop,
                         size_t *from_window);

/* For a prefetch: the resident textures nobody wanted in the last
 * recent_frames, least lately wanted first, until `need` bytes are freed
 * or none are left. Never pinned art. Returns how many (0 = nothing old). */
size_t bs_texsched_make_room(const bs_texsched_item *const *resident, size_t n, uint64_t frame,
                             uint64_t recent_frames, size_t need, size_t *drop);

/* ---- A finished load ---- */

typedef enum bs_texsched_loaded {
    BS_TEXSCHED_READY,   /* uploaded on the upload thread: on the GPU */
    BS_TEXSCHED_DECODED, /* pixels for the loop to upload */
    BS_TEXSCHED_MISSING, /* no file (yet): waits for art_ready */
    BS_TEXSCHED_AGAIN,   /* load it again when asked: its file arrived meanwhile, or it was fitted to a smaller framebuffer */
} bs_texsched_loaded;

/* What a load that has come back from the loaders is now. too_small: it
 * was decoded smaller than the current framebuffer needs
 * (bs_fit_too_small): the framebuffer grew while it was loading (UR-5). */
bs_texsched_loaded bs_texsched_accept(bool uploaded, bool has_pixels, bool recheck, bool too_small);

#endif
