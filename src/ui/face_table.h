/*
 * Which font faces text.c keeps (US-6, UR-3): one per (weight, pixel
 * size), at most BS_FACE_TABLE_MAX. When the table is full, the least
 * recently used face goes, and only it: text.c then drops that face's
 * glyphs, shaped runs and wraps, which name it by index, and keeps
 * everything else. (It used to clear the atlas and every cache.)
 *
 * The size: the painters use about 46 fixed (weight, size) pairs at one
 * window scale (a count of the bs_text_* call sites in src/ui/, their
 * constants resolved: 39 named or literal sizes, 3 landscape-card sizes
 * from the card height, Home's information area at 0.84), plus the
 * information area's title on Home, the Movie page, the Series page and
 * Search: at most BS_TITLE_FIT_STEPS + 1 sizes each (title_fit.h), 36 in
 * all. About 82, so 128 holds a session's faces with room; after a window
 * scale change the old scale's faces age out one at a time.
 *
 * Pure (no SDL, GL or FreeType), so tests/ui/ can check it.
 */
#ifndef BS_UI_FACE_TABLE_H
#define BS_UI_FACE_TABLE_H

#include <stdbool.h>

#define BS_FACE_TABLE_MAX 128 /* the glyph key has room for 65,535 */

typedef struct bs_face_slot {
    bool live;
    int weight, px;
    long used; /* the table's tick at its last use */
} bs_face_slot;

/* Zeroed: empty. */
typedef struct bs_face_table {
    bs_face_slot slot[BS_FACE_TABLE_MAX];
    long tick;
    long made, evicted; /* for the exit log */
} bs_face_table;

typedef struct bs_face_find {
    int index;   /* the face's slot */
    bool made;   /* the slot is new for this face: make it */
    int evicted; /* when made, the slot's old face, which must go first; else -1 */
} bs_face_find;

/* The slot for (weight, px), marked used: its own, a free one, or the
 * least recently used one's (evicted). */
bs_face_find bs_face_table_find(bs_face_table *t, int weight, int px);

/* Slot `index` holds no face (making it failed). */
void bs_face_table_drop(bs_face_table *t, int index);

/* Slots holding a face. */
int bs_face_table_live(const bs_face_table *t);

#endif
