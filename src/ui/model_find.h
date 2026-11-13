/*
 * Small readers over the Screen Model for the painters, pure (no SDL or
 * GL) so tests/ui/ checks them.
 */
#ifndef BS_UI_MODEL_FIND_H
#define BS_UI_MODEL_FIND_H

#include "core/screen_model.h"

/* The index of the item in `s` about `subject` (same kind and key), or -1
 * (no section, no subject, or none matches). */
int bs_model_item_about(const bs_model_section *s, const bs_subject *subject);

/* Search's results (US-1): the result the core focuses, or will focus
 * when focus comes back from the keyboard. That is the focused item while
 * focus is in `results`, else the one the information area describes
 * (the core builds it for its own result), else 0. */
int bs_search_result_focus(const bs_screen_model *m, const bs_model_section *results);

#endif
