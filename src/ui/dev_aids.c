/* The window's dev aids' pure parts; see dev_aids.h. */
#include "ui/dev_aids.h"

#include <string.h>

bool bs_dev_aids_wanted(const char *screenshot_path, const char *actions)
{
    return (screenshot_path && screenshot_path[0]) || (actions && actions[0]);
}

char *bs_dev_next_token(char **next)
{
    char *tok = *next + strspn(*next, ", ");
    char *end = tok + strcspn(tok, ", ");
    *next = *end ? end + 1 : end;
    *end = '\0';
    return *tok ? tok : NULL;
}
