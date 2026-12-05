#include "core/screens/title_model.h"

static const char *follow_tag(bs_follow_state follow)
{
    return follow == BS_FOLLOW_FOLLOWING ? "Following" : follow == BS_FOLLOW_IGNORED ? "Ignored" : NULL;
}

bs_title_facts bs_title_facts_of_movie(const bs_library_movie *m, const bs_library_movie_details *d)
{
    bs_title_facts f = {
        .kind = BS_SUBJECT_MOVIE,
        .key = m->key,
        .title = m->title,
        .year = m->year,
        .runtime_min = m->runtime_min,
        .rating = d ? d->rating : -1,
        .certification = d ? d->certification : NULL,
        .overview = d ? d->overview : NULL,
        .images = {[BS_IMAGE_POSTER] = m->poster, [BS_IMAGE_FANART] = m->fanart, [BS_IMAGE_CLEARLOGO] = m->clearlogo},
    };
    return f;
}

bs_title_facts bs_title_facts_of_series(const bs_library_series *s, const bs_library_series_details *d)
{
    bs_title_facts f = {
        .kind = BS_SUBJECT_SERIES,
        .key = s->key,
        .title = s->title,
        .year = s->year,
        .rating = d ? d->rating : -1,
        .certification = d ? d->certification : NULL,
        .overview = d ? d->overview : NULL,
        .images = {[BS_IMAGE_POSTER] = s->poster, [BS_IMAGE_FANART] = s->fanart, [BS_IMAGE_CLEARLOGO] = s->clearlogo},
        .season_count = d ? d->season_count : 0,
        .tag = d ? follow_tag(d->follow) : NULL,
    };
    return f;
}

bs_model_info *bs_title_info(bs_screen_model *model, const bs_title_facts *f)
{
    bs_model_info *info = bs_model_set_info(model, f->kind, f->key, f->title);
    info->year = f->year;
    info->runtime_min = f->runtime_min;
    info->rating = f->rating;
    info->season_count = f->season_count;
    bs_model_info_set_text(&info->overview, f->overview);
    bs_model_info_set_text(&info->certification, f->certification);
    bs_model_info_set_text(&info->tag, f->tag);
    for (int r = 0; r < BS_IMAGE_ROLE_COUNT; r++)
        bs_model_info_set_image(info, (bs_image_role)r, f->images[r]);
    return info;
}

_Static_assert(BS_MEDIA_BADGES <= BS_MODEL_MEDIA_BADGES, "the model holds every badge");

void bs_title_info_set_media(bs_model_info *info, const bs_media_facts *media)
{
    char badges[BS_MEDIA_BADGES][BS_MEDIA_BADGE_SIZE];
    int n = bs_media_badges(media, badges);
    for (int i = 0; i < BS_MODEL_MEDIA_BADGES; i++)
        bs_model_info_set_text(&info->media_badges[i], i < n ? badges[i] : NULL);
    char details[256];
    bs_media_details(media, details, sizeof details);
    bs_model_info_set_text(&info->media, details[0] ? details : NULL);
}

bs_model_item *bs_title_poster_item(bs_screen_model *model, int section, const bs_title_facts *f)
{
    bs_model_item *item = bs_model_add_item(model, section, BS_CARD_POSTER, f->kind, f->key);
    bs_model_item_set_line(item, 0, "%s", f->title);
    if (f->year > 0)
        bs_model_item_set_line(item, 1, "%d", f->year);
    for (int r = 0; r < BS_IMAGE_ROLE_COUNT; r++)
        bs_model_item_set_image(item, (bs_image_role)r, f->images[r]);
    return item;
}
