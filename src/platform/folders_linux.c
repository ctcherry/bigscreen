/*
 * Where this host keeps bigscreen's files: the Linux flavour of the core's
 * folder rules over getenv. No OS fallback, so behaviour matches the XDG
 * spec exactly (HOME unset and no XDG_*_HOME is an error).
 */
#include "platform/platform.h"

#include <pwd.h>
#include <stdlib.h>
#include <unistd.h>

static const char *env_get(void *ctx, const char *name)
{
    (void)ctx;
    return getenv(name);
}

/* The login name, for the permission remedy (ticket 06): the passwd entry
 * for our uid, which is right even where $USER isn't set (services, sudo
 * -E); $USER if there's no entry. NULL if neither. */
static const char *account_name(void)
{
    struct passwd *pw = getpwuid(geteuid());
    if (pw && pw->pw_name && pw->pw_name[0])
        return pw->pw_name;
    const char *user = getenv("USER");
    return user && user[0] ? user : NULL;
}

bool bs_host_paths(bs_paths *out)
{
    bs_env_lookup lookup = {.env = env_get};
    return bs_paths_from_env(BS_HOST_LINUX, &lookup, account_name(), out);
}
