/* The clock style from the user's time format (Region settings, e.g.
 * "h:mm:ss tt" or "HH:mm:ss"); see locale_os.h. "H" is a 24-hour hour;
 * 24-hour if it can't be read. */
#include "ui/locale_os.h"

#include <wchar.h>
#include <windows.h>

bool bs_ui_locale_24_hour(void)
{
    wchar_t fmt[80];
    if (!GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_STIMEFORMAT, fmt, (int)(sizeof fmt / sizeof fmt[0])))
        return true;
    return wcschr(fmt, L'H') != NULL;
}
