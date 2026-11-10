/*
 * The Household's clock style, per OS (ADR 0012): locale_posix.c reads
 * LC_TIME (the loop sets it from the environment at start), locale_win32.c
 * the user's time format in Windows' Region settings.
 */
#ifndef BS_UI_LOCALE_OS_H
#define BS_UI_LOCALE_OS_H

#include <stdbool.h>

/* True when the clock is 24-hour. */
bool bs_ui_locale_24_hour(void);

#endif
