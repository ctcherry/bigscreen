/*
 * The Menu's contents, as data (spec, Contracts → Menu contents). The Menu
 * Action opens the Menu overlay (screens/menu.c) for the focused item, or
 * for the page's own Title when the focus is on a button; it lists every
 * entry in the table in menu.c that covers the subject's kind and whose
 * predicate holds, in table order.
 *
 * To add an entry, append a row to that table: a label, the subject kinds
 * it covers, an optional predicate (e.g. "Mark unwatched" only on a
 * Watched item) and a handler. Nothing switches on entries.
 *
 * A row covering BS_SUBJECT_NONE is offered when nothing is focused too
 * (Refresh catalog on an empty Home); the Menu then has no subject.
 *
 * Handlers run after the overlay has closed, so focus is back on the item
 * the Menu was opened from (or wherever the handler sends it).
 */
#ifndef BS_CORE_MENU_H
#define BS_CORE_MENU_H

#include <stdbool.h>
#include <stddef.h>

#include "core/screen_model.h"

typedef struct bs_core bs_core;

#define BS_MENU_ON(kind) (1u << (kind)) /* a bs_subject_kind bit for bs_menu_entry.subjects */
#define BS_MENU_MAX_ENTRIES 16

typedef struct bs_menu_entry {
    const char *label;
    unsigned subjects; /* BS_MENU_ON(BS_SUBJECT_MOVIE) | ... */
    /* Whether it is offered for this subject now; NULL = always. */
    bool (*applies)(const bs_core *core, const bs_subject *subject);
    void (*run)(bs_core *core, const bs_subject *subject);
} bs_menu_entry;

/* The entries offered for `subject`, in table order: up to `max` written
 * to `out`; returns how many there are. */
size_t bs_menu_entries_for(const bs_core *core, const bs_subject *subject, const bs_menu_entry **out, size_t max);

/* What the core pushes the Menu overlay (BS_SCREEN_menu) with; copied. */
typedef struct bs_menu_params {
    bs_subject subject;
    const char *title; /* the heading: the subject's title; may be NULL */
} bs_menu_params;

#endif
