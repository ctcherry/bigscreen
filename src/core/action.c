#include "core/action.h"

#include <string.h>

static const char *const names[] = {
#define BS_ACTION_NAME(id, name) [BS_ACTION_##id] = name,
    BS_ACTION_LIST(BS_ACTION_NAME)
#undef BS_ACTION_NAME
};

const char *bs_action_name(bs_action action)
{
    return (unsigned)action < BS_ACTION_COUNT ? names[action] : NULL;
}

bool bs_action_from_name(const char *name, bs_action *out)
{
    for (int i = 0; i < BS_ACTION_COUNT; i++) {
        if (strcmp(names[i], name) == 0) {
            *out = (bs_action)i;
            return true;
        }
    }
    return false;
}

bool bs_action_is_direction(bs_action action)
{
    return action == BS_ACTION_UP || action == BS_ACTION_DOWN || action == BS_ACTION_LEFT ||
           action == BS_ACTION_RIGHT;
}

int bs_action_list_end(bs_action action, int count)
{
    if (count <= 0)
        return -1;
    if (action == BS_ACTION_FIRST)
        return 0;
    if (action == BS_ACTION_LAST)
        return count - 1;
    return -1;
}
