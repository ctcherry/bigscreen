/*
 * What every screen shows about a Title, wherever it came from (design
 * D-stalls 6.2): the information area and a poster card are built from one
 * set of facts, so the Movie page, the Series page, Search, Home and the grids
 * cannot drift apart.
 */
#ifndef BS_SCREENS_TITLE_MODEL_H
#define BS_SCREENS_TITLE_MODEL_H

#include "core/library.h"
#include "core/screen_model.h"

/* The facts hold borrowed pointers: build them and use them at once. */
typedef struct bs_title_facts {
    bs_subject_kind kind; /* the subject: a Movie, a Series, or (Home) an Episode */
    const char *key;
    const char *title;
    int year;        /* 0 = unknown */
    int runtime_min; /* 0 = unknown or not shown */
    double rating;   /* < 0 = none */
    const char *certification;
    const char *overview;
    const char *images[BS_IMAGE_ROLE_COUNT];
    int season_count; /* a Series; 0 otherwise */
    const char *tag;  /* "Following" / "Ignored"; NULL = none */
} bs_title_facts;

/* `details` may be NULL (a list item has none): no rating, overview,
 * certification, Season count or tag. */
bs_title_facts bs_title_facts_of_movie(const bs_library_movie *m, const bs_library_movie_details *d);
bs_title_facts bs_title_facts_of_series(const bs_library_series *s, const bs_library_series_details *d);

/* The information area: bs_model_set_info and every field above. */
bs_model_info *bs_title_info(bs_screen_model *model, const bs_title_facts *facts);

/* A poster card: the subject, lines [0] title and [1] year when known, the
 * three images. Returns the item for the caller's own fields. */
bs_model_item *bs_title_poster_item(bs_screen_model *model, int section, const bs_title_facts *facts);

/* Media Facts into the information area: the badges and the details line
 * (core/media_facts.h); clears them when nothing is known. */
void bs_title_info_set_media(bs_model_info *info, const bs_media_facts *media);

#endif
