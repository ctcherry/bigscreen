/* The clock style from LC_TIME; see locale_os.h. 24-hour in the C locale. */
#include "ui/locale_os.h"

#include <langinfo.h>
#include <string.h>

bool bs_ui_locale_24_hour(void)
{
    const char *fmt = nl_langinfo(T_FMT);
    return fmt && (strstr(fmt, "%H") || strstr(fmt, "%T") || strstr(fmt, "%R") || strstr(fmt, "%k"));
}
