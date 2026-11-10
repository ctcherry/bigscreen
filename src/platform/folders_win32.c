/*
 * Where this host keeps bigscreen's files: the Windows flavour of the
 * core's folder rules. The environment comes first (APPDATA, LOCALAPPDATA,
 * USERPROFILE), so tests and a deliberate override can move the folders;
 * SHGetKnownFolderPath answers only when a variable is unset, empty or
 * relative (ADR 0012). The variables are read with the W API and handed to
 * the core as UTF-8.
 */
#include "platform/platform.h"

#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>
#define SECURITY_WIN32
#include <security.h>

#include "core/util.h"
#include "osfile/osfile_win32.h"

/* The UTF-8 values the lookup handed out, freed once the core is done. */
typedef struct lookup_ctx {
    bs_ptr_list values;
} lookup_ctx;

/* A UTF-16 variable name or value from UTF-8 (ASCII names only here). */
static wchar_t *wide(const char *text)
{
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0);
    if (n <= 0)
        return NULL;
    wchar_t *out = bs_xmalloc((size_t)n * sizeof *out);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, out, n);
    return out;
}

static const char *env_get(void *ctx, const char *name)
{
    lookup_ctx *c = ctx;
    wchar_t *wname = wide(name);
    if (!wname)
        return NULL;
    DWORD n = GetEnvironmentVariableW(wname, NULL, 0);
    char *value = NULL;
    if (n > 0) {
        wchar_t *buf = bs_xmalloc((size_t)n * sizeof *buf);
        if (GetEnvironmentVariableW(wname, buf, n) < n)
            value = bs_win32_utf8(buf);
        free(buf);
    }
    free(wname);
    if (value)
        bs_ptr_list_push(&c->values, value);
    return value;
}

/* The known folder behind a variable, in the host's spelling, or NULL. */
static char *known_folder(void *ctx, const char *name)
{
    (void)ctx;
    const KNOWNFOLDERID *id = strcmp(name, "APPDATA") == 0        ? &FOLDERID_RoamingAppData
                              : strcmp(name, "LOCALAPPDATA") == 0 ? &FOLDERID_LocalAppData
                              : strcmp(name, "USERPROFILE") == 0  ? &FOLDERID_Profile
                                                                  : NULL;
    if (!id)
        return NULL;
    PWSTR path = NULL;
    char *out = NULL;
    if (SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, NULL, &path) == S_OK)
        out = bs_win32_utf8(path);
    CoTaskMemFree(path);
    return out;
}

/* DOMAIN\user (the SAM-compatible name), for the icacls remedy; the plain
 * user name if that isn't available. NULL if neither. */
static char *account_name(void)
{
    wchar_t buf[512];
    ULONG n = sizeof buf / sizeof buf[0];
    if (GetUserNameExW(NameSamCompatible, buf, &n) && buf[0])
        return bs_win32_utf8(buf);
    DWORD m = sizeof buf / sizeof buf[0];
    if (GetUserNameW(buf, &m) && buf[0])
        return bs_win32_utf8(buf);
    return NULL;
}

bool bs_host_paths(bs_paths *out)
{
    lookup_ctx ctx = {0};
    bs_env_lookup lookup = {.ctx = &ctx, .env = env_get, .fallback = known_folder};
    char *account = account_name();
    bool ok = bs_paths_from_env(BS_HOST_WINDOWS, &lookup, account, out);
    free(account);
    bs_ptr_list_clear(&ctx.values, free);
    return ok;
}
