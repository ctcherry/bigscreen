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

static void free_item(bs_model_item *item)
{
    free(item->subject.key);
    for (int i = 0; i < BS_MODEL_MAX_LINES; i++)
        free(item->lines[i]);
    free(item->badge);
    for (int i = 0; i < BS_IMAGE_ROLE_COUNT; i++)
        free(item->images[i]);
}

void bs_model_clear(bs_screen_model *model)
{
    for (size_t i = 0; i < model->screen_count; i++)
        free(model->screens[i].subject.key);
    for (size_t i = 0; i < model->section_count; i++) {
        bs_model_section *s = &model->sections[i];
        for (size_t j = 0; j < s->item_count; j++)
            free_item(&s->items[j]);
        free(s->items);
        free(s->title);
        free(s->empty_text);
    }
    free(model->screens);
    free(model->sections);
    *model = (bs_screen_model){.focus = {-1, -1}, .next_deadline_ms = -1, .rail = {.focus_entry = -1}};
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

void bs_model_section_set_empty_text(bs_screen_model *model, int section, const char *text)
{
    bs_model_section *s = &model->sections[section];
    free(s->empty_text);
    s->empty_text = text ? bs_xstrdup(text) : NULL;
}
