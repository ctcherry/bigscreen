#include "core/screen_model.h"

#include <stdarg.h>
#include <stdlib.h>

static bs_subject make_subject(bs_subject_kind kind, const char *key)
{
    return (bs_subject){.kind = kind, .key = key ? bs_xstrdup(key) : NULL};
}

const bs_model_screen *bs_model_top(const bs_screen_model *model)
{
    return model->screen_count ? &model->screens[model->screen_count - 1] : NULL;
}

const bs_model_section *bs_model_find_section(const bs_screen_model *model, bs_section_kind kind)
{
    for (size_t i = 0; i < model->section_count; i++)
        if (model->sections[i].kind == kind)
            return &model->sections[i];
    return NULL;
}

const bs_model_item *bs_model_focused(const bs_screen_model *model)
{
    bs_focus f = model->focus;
    if (f.section < 0 || (size_t)f.section >= model->section_count)
        return NULL;
    const bs_model_section *s = &model->sections[f.section];
    if (f.item < 0 || (size_t)f.item >= s->item_count)
        return NULL;
    return &s->items[f.item];
}

const bs_model_screen *bs_model_content(const bs_screen_model *model)
{
    if (model->content_screen < 0 || (size_t)model->content_screen >= model->screen_count)
        return NULL;
    return &model->screens[model->content_screen];
}

const bs_model_section *bs_model_overlay_find_section(const bs_screen_model *model, bs_section_kind kind)
{
    if (!model->overlay.active)
        return NULL;
    for (size_t i = 0; i < model->overlay.section_count; i++)
        if (model->overlay.sections[i].kind == kind)
            return &model->overlay.sections[i];
    return NULL;
}

const bs_model_item *bs_model_overlay_focused(const bs_screen_model *model)
{
    const bs_model_overlay *o = &model->overlay;
    if (!o->active || o->focus.section < 0 || (size_t)o->focus.section >= o->section_count)
        return NULL;
    const bs_model_section *s = &o->sections[o->focus.section];
    if (o->focus.item < 0 || (size_t)o->focus.item >= s->item_count)
        return NULL;
    return &s->items[o->focus.item];
}

static void free_item(bs_model_item *item)
{
    free(item->subject.key);
    for (int i = 0; i < BS_MODEL_MAX_LINES; i++)
        free(item->lines[i]);
    free(item->badge);
    free(item->media);
    for (int i = 0; i < BS_IMAGE_ROLE_COUNT; i++)
        free(item->images[i]);
}

static void free_sections(bs_model_section *sections, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        bs_model_section *s = &sections[i];
        for (size_t j = 0; j < s->item_count; j++)
            free_item(&s->items[j]);
        free(s->items);
        free(s->title);
        free(s->empty_text);
        free(s->empty_hint);
    }
    free(sections);
}

static void free_info(bs_model_info *info)
{
    free(info->subject.key);
    free(info->title);
    free(info->certification);
    free(info->overview);
    free(info->tag);
    free(info->unplayable);
    for (int i = 0; i < BS_IMAGE_ROLE_COUNT; i++)
        free(info->images[i]);
    for (int i = 0; i < BS_MODEL_MEDIA_BADGES; i++)
        free(info->media_badges[i]);
    free(info->media);
    free(info->episode.heading);
    free(info->episode.meta);
    free(info->episode.overview);
}

static void free_playback(bs_model_playback *p)
{
    free(p->subject.key);
    free(p->title);
    free(p->message);
    free(p->chapter_ms);
    free(p->prompt_label);
    free(p->end_title);
    free(p->heading);
    free(p->detail);
    for (size_t i = 0; i < p->info_row_count; i++) {
        free(p->info_rows[i].label);
        free(p->info_rows[i].value);
    }
    free(p->info_rows);
}

static void free_notices(bs_model_notices *n)
{
    for (size_t i = 0; i < n->count; i++) {
        free(n->items[i].key);
        free(n->items[i].sentence);
    }
    free(n->items);
    free(n->label);
    free(n->toast);
}

void bs_model_help_free(bs_model_help *h)
{
    for (int g = 0; g < BS_HELP_GROUP_COUNT; g++) {
        bs_model_help_section *sec = &h->groups[g];
        for (size_t i = 0; i < sec->row_count; i++) {
            free(sec->rows[i].label);
            for (size_t k = 0; k < sec->rows[i].key_count; k++)
                free(sec->rows[i].keys[k]);
        }
        free(sec->rows);
    }
    free(h->title);
    free(h->note);
    free(h->footer);
    *h = (bs_model_help){0};
}

void bs_model_clear(bs_screen_model *model)
{
    for (size_t i = 0; i < model->screen_count; i++)
        free(model->screens[i].subject.key);
    free(model->screens);
    free_sections(model->sections, model->section_count);
    free_sections(model->overlay.sections, model->overlay.section_count);
    free(model->overlay.title);
    free_info(&model->info);
    free_playback(&model->playback);
    free_notices(&model->notices);
    bs_model_help_free(&model->help);
    *model = (bs_screen_model){
        .focus = {-1, -1},
        .next_deadline_ms = -1,
        .rail = {.focus_entry = -1},
        .content_screen = -1,
        .overlay = {.focus = {-1, -1}},
        .info = {.rating = -1},
        .playback = {.position_ms = -1, .duration_ms = -1, .preview_ms = -1, .ends_at_wall_ms = -1},
        .accent = BS_ACCENT_DEFAULT,
    };
}

bs_model_playback *bs_model_set_playback(bs_screen_model *model, bs_playback_phase phase, bs_subject_kind kind,
                                         const char *key, const char *title)
{
    free_playback(&model->playback);
    model->playback = (bs_model_playback){
        .phase = phase,
        .subject = make_subject(kind, key),
        .title = title ? bs_xstrdup(title) : NULL,
        .position_ms = -1,
        .duration_ms = -1,
        .preview_ms = -1,
        .ends_at_wall_ms = -1,
    };
    return &model->playback;
}

void bs_model_set_overlay_title(bs_screen_model *model, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    free(model->overlay.title);
    model->overlay.title = bs_xvasprintf(fmt, ap);
    va_end(ap);
}

bs_model_info *bs_model_set_info(bs_screen_model *model, bs_subject_kind kind, const char *key, const char *title)
{
    free_info(&model->info);
    model->info = (bs_model_info){
        .present = true,
        .subject = make_subject(kind, key),
        .title = title ? bs_xstrdup(title) : NULL,
        .rating = -1,
    };
    return &model->info;
}

void bs_model_info_set_text(char **field, const char *text)
{
    free(*field);
    *field = text ? bs_xstrdup(text) : NULL;
}

void bs_model_info_set_image(bs_model_info *info, bs_image_role role, const char *handle)
{
    bs_model_info_set_text(&info->images[role], handle);
}

static void grow_notices(bs_model_notices *n)
{
    n->items = bs_xrealloc(n->items, (n->count + 1) * sizeof *n->items);
}

void bs_model_add_notice(bs_screen_model *model, const char *key, const char *sentence)
{
    bs_model_notices *n = &model->notices;
    grow_notices(n);
    n->items[n->count++] = (bs_model_notice){.key = bs_xstrdup(key), .sentence = bs_xstrdup(sentence)};
    free(n->label);
    n->label = bs_xasprintf("%zu notice%s", n->count, n->count == 1 ? "" : "s");
}

void bs_model_set_toast(bs_screen_model *model, const char *sentence)
{
    free(model->notices.toast);
    model->notices.toast = sentence ? bs_xstrdup(sentence) : NULL;
}

void bs_model_take_overlay(bs_screen_model *to, bs_screen_model *from, bs_screen_kind kind)
{
    free_sections(to->overlay.sections, to->overlay.section_count);
    free(to->overlay.title);
    to->overlay = (bs_model_overlay){
        .active = true,
        .kind = kind,
        .title = from->overlay.title,
        .sections = from->sections,
        .section_count = from->section_count,
        .section_cap = from->section_cap,
        .focus = from->focus,
    };
    from->overlay.title = NULL;
    from->sections = NULL;
    from->section_count = from->section_cap = 0;
}

#define GROW(array, count, cap)                                                            \
    do {                                                                                   \
        if ((count) == (cap)) {                                                            \
            (cap) = (cap) ? (cap) * 2 : 8;                                                 \
            (array) = bs_xrealloc((array), (cap) * sizeof *(array));                       \
        }                                                                                  \
    } while (0)

void bs_model_push_screen(bs_screen_model *model, bs_screen_kind kind, bs_subject_kind subject_kind,
                          const char *subject_key)
{
    GROW(model->screens, model->screen_count, model->screen_cap);
    model->screens[model->screen_count++] = (bs_model_screen){
        .kind = kind,
        .subject = make_subject(subject_kind, subject_key),
    };
}

int bs_model_add_section(bs_screen_model *model, bs_section_kind kind, const char *title, int columns)
{
    GROW(model->sections, model->section_count, model->section_cap);
    model->sections[model->section_count] = (bs_model_section){
        .kind = kind,
        .title = title ? bs_xstrdup(title) : NULL,
        .columns = columns,
    };
    return (int)model->section_count++;
}

bs_model_item *bs_model_add_item(bs_screen_model *model, int section, bs_card_kind card,
                                 bs_subject_kind subject_kind, const char *subject_key)
{
    bs_model_section *s = &model->sections[section];
    GROW(s->items, s->item_count, s->item_cap);
    bs_model_item *item = &s->items[s->item_count++];
    *item = (bs_model_item){.subject = make_subject(subject_kind, subject_key), .card = card};
    return item;
}

void bs_model_item_set_line(bs_model_item *item, int line, const char *fmt, ...)
{
    if (line < 0 || line >= BS_MODEL_MAX_LINES)
        return;
    va_list ap;
    va_start(ap, fmt);
    free(item->lines[line]);
    item->lines[line] = bs_xvasprintf(fmt, ap);
    va_end(ap);
}

void bs_model_item_set_image(bs_model_item *item, bs_image_role role, const char *handle)
{
    free(item->images[role]);
    item->images[role] = handle ? bs_xstrdup(handle) : NULL;
}

void bs_model_section_set_empty_hint(bs_screen_model *model, int section, const char *text)
{
    bs_model_section *s = &model->sections[section];
    free(s->empty_hint);
    s->empty_hint = text ? bs_xstrdup(text) : NULL;
}

void bs_model_section_set_row_id(bs_screen_model *model, int section, int row_id)
{
    model->sections[section].row_id = row_id;
}

void bs_model_section_set_empty_text(bs_screen_model *model, int section, const char *text)
{
    bs_model_section *s = &model->sections[section];
    free(s->empty_text);
    s->empty_text = text ? bs_xstrdup(text) : NULL;
}
