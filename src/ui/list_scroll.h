/*
 * The scroll rules of the painters' plain lists (US-2, US-16): the Series
 * page's Episode list (rows scrolled smoothly, in canvas units) and the
 * Notices page (a window of whole rows from `first`). Beside grid_layout.h
 * and pure (no SDL or GL), so tests/ui/ checks them; the painters keep
 * only the drawing.
 *
 * Each list has a rule for keys (and the pad and the wheel) and one for
 * the pointer (the model's focus_by_pointer): hovering a row must not
 * scroll the list from under the pointer, so the list keeps where it is
 * while the focused row shows whole, else moves the least that shows it.
 */
#ifndef BS_UI_LIST_SCROLL_H
#define BS_UI_LIST_SCROLL_H

/* A list of `count` rows `row_h` apart from its top; `rows` whole rows fit
 * its window. Keys: the scroll (from the list's top) that keeps row
 * `focus` in view given `current`: rows move only when focus would leave
 * the window, and focus stays one row clear of its edge when there is
 * more. A whole number of rows, from 0 to the last row at the window's
 * foot. */
float bs_list_scroll_for_focus(float current, int focus, int count, int rows, float row_h);
/* The pointer: `current` while row `focus` shows whole in `shown_h` from
 * the list's top (the clip line down to the canvas's bottom), else the
 * least scroll that shows it, in the same clamps. focus -1 keeps
 * `current`. */
float bs_list_scroll_for_pointer(float current, int focus, int count, int rows, float row_h, float shown_h);

/* A window of `visible` whole rows. Keys: the first row shown, from focus
 * alone (focus stays the last row once past the window). */
int bs_list_first_for_focus(int focus, int visible);
/* The pointer: `first` while row `focus` is among the rows shown, else the
 * least move that shows it; focus -1 keeps `first`. */
int bs_list_first_for_pointer(int first, int focus, int count, int visible);

/* The row a list scrolls for (US-9): `focus` while it is in the list
 * (0..count-1), else `kept`, the last row focused (focus is elsewhere:
 * under the Menu, on the rail), within the list. 0 for an empty list. */
int bs_list_kept_focus(int kept, int focus, int count);

#endif
