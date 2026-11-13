/* The process's environment (environ_os.h): `environ`. */
#include "platform/environ_os.h"

#include <stdlib.h>

#include "core/util.h"

extern char **environ;

char **bs_environ_list(size_t *n)
{
    *n = 0;
    if (!environ)
        return NULL;
    size_t count = 0;
    while (environ[count])
        count++;
    if (!count)
        return NULL;
    char **list = bs_xcalloc(count, sizeof *list);
    for (size_t i = 0; i < count; i++)
        list[i] = bs_xstrdup(environ[i]);
    *n = count;
    return list;
}

void bs_environ_free(char **list, size_t n)
{
    for (size_t i = 0; i < n; i++)
        free(list[i]);
    free(list);
}
