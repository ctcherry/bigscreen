/* The window's dev aids' pure parts; see dev_aids.h. */
#include "ui/dev_aids.h"

#include <stdlib.h>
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

void bs_dev_rewind(char *buf, const char *script, char **next)
{
    memcpy(buf, script, strlen(script) + 1);
    *next = buf;
}

double bs_dev_hide_ms(const char *tok)
{
    if (strncmp(tok, "hide:", 5) != 0)
        return -1;
    char *end = NULL;
    double ms = strtod(tok + 5, &end);
    return end != tok + 5 && !*end && ms > 0 && ms < 3600000 ? ms : -1;
}

bool bs_dev_shot_due(double delay_ms, double anchor_ms, double now_ms, bool settled)
{
    if (delay_ms < 0)
        return settled;
    return now_ms >= anchor_ms + delay_ms;
}

bool bs_dev_end_due(double shot_ms, double now_ms, bool settled)
{
    return settled || now_ms >= shot_ms + BS_DEV_FINISH_MS;
}
