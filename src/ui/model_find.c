/* Readers over the Screen Model for the painters; see model_find.h. */
#include "ui/model_find.h"

#include <string.h>

int bs_model_item_about(const bs_model_section *s, const bs_subject *subject)
{
    if (!s || !subject || !subject->key)
        return -1;
    for (size_t i = 0; i < s->item_count; i++) {
        const bs_subject *it = &s->items[i].subject;
        if (it->kind == subject->kind && it->key && strcmp(it->key, subject->key) == 0)
            return (int)i;
    }
    return -1;
}

int bs_search_result_focus(const bs_screen_model *m, const bs_model_section *results)
{
    if (!results || results->item_count == 0)
        return 0;
    if (m->focus.section >= 0 && (size_t)m->focus.section < m->section_count &&
        &m->sections[m->focus.section] == results && m->focus.item >= 0 &&
        (size_t)m->focus.item < results->item_count)
        return m->focus.item;
    int k = m->info.present ? bs_model_item_about(results, &m->info.subject) : -1;
    return k >= 0 ? k : 0;
}
