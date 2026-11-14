/* Media Share errors in words; see fs_errors.h. */
#include "core/fs_errors.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

const char *bs_fs_strerror(int err)
{
    if (err == BS_FS_ESIGNIN)
        return "sign-in to the share failed";
    return strerror(err);
}

/* EHOSTDOWN, ENOTCONN and ESTALE: what a CIFS mount whose server is gone
 * answers (BS_EHOSTDOWN and BS_ESTALE are EHOSTUNREACH where the OS has no
 * such code: compat.h). */
bool bs_fs_err_unreachable(int err)
{
    return err == EHOSTUNREACH || err == ENETUNREACH || err == ENETDOWN || err == ETIMEDOUT ||
           err == ECONNREFUSED || err == ECONNRESET || err == BS_EHOSTDOWN || err == ENOTCONN || err == BS_ESTALE;
}

bs_fs_probe_result bs_fs_probe_classify(const bs_fs_port *fs, const char *path, const char *share_root)
{
    bs_fs_probe_result r = {.err = fs->probe_readable(fs->self, path), .share_up = true, .root_err = -1};
    if (!r.err)
        return r;
    r.share_up = false;
    if (bs_fs_err_unreachable(r.err) || !share_root)
        return r; /* the server can't be reached: asking it again would only wait again */
    bs_fs_stat st;
    r.root_err = fs->stat(fs->self, share_root, &st);
    if (r.root_err || !st.is_dir)
        return r;
    if (r.err != ENOENT) {
        r.share_up = true;
        return r;
    }
    /* A file that isn't there: an unmounted share often leaves its mount
     * point behind as an empty folder, and a file "missing" there is an
     * outage, not a file problem (wayfinder 18). So the share counts as up
     * only if the file's own folder exists, or the root has sub-folders (a
     * real Movies or TV root does). */
    if (path) {
        char *parent = bs_path_dirname(fs->path_style, path);
        bool there = fs->stat(fs->self, parent, &st) == 0 && st.is_dir;
        free(parent);
        if (there) {
            r.share_up = true;
            return r;
        }
    }
    char **names = NULL;
    size_t count = 0;
    if (fs->list_subdirs(fs->self, share_root, &names, &count) != 0)
        return r;
    for (size_t i = 0; i < count; i++)
        free(names[i]);
    free(names);
    r.share_up = count > 0;
    return r;
}

static bool is_sep(char c) { return c == '/' || c == '\\'; }

/* "//Vault/Public/Movies" -> server "Vault" (*server, *server_len) and
 * share "Public" (*share, *share_len, 0 when there is none). False for a
 * path that isn't UNC, or under the posix style. */
static bool unc_parts(bs_path_style style, const char *path, const char **server, size_t *server_len,
                      const char **share, size_t *share_len)
{
    if (style != BS_PATH_WINDOWS || !path || !is_sep(path[0]) || !is_sep(path[1]) || is_sep(path[2]) || !path[2])
        return false;
    const char *p = path + 2;
    size_t n = 0;
    while (p[n] && !is_sep(p[n]))
        n++;
    *server = p;
    *server_len = n;
    p += n;
    while (is_sep(*p))
        p++;
    n = 0;
    while (p[n] && !is_sep(p[n]))
        n++;
    *share = p;
    *share_len = n;
    return true;
}

/* For a UNC path below its share ("//Vault/Public/x"), the length of the
 * share's own path ("//Vault/Public"); 0 for any other path, including the
 * share itself. */
static size_t unc_share_root_len(bs_path_style style, const char *path)
{
    const char *server, *share;
    size_t server_len, share_len;
    if (!unc_parts(style, path, &server, &server_len, &share, &share_len) || !share_len)
        return 0;
    const char *rest = share + share_len;
    while (is_sep(*rest))
        rest++;
    return *rest ? (size_t)(share + share_len - path) : 0;
}

bs_fs_why_kind bs_fs_why_kind_from(bs_path_style style, const char *path, int err, bool unc_share_missing)
{
    const char *server, *share;
    size_t server_len, share_len;
    bool unc = unc_parts(style, path, &server, &server_len, &share, &share_len);
    if (err == ENOENT || err == ENOTDIR) {
        if (err != ENOENT || !unc || !share_len)
            return BS_FS_WHY_MISSING;
        /* The share itself is told by the path's shape; below it, by what
         * the share itself answered. */
        if (!unc_share_root_len(style, path))
            return BS_FS_WHY_NO_SHARE;
        return unc_share_missing ? BS_FS_WHY_NO_SHARE : BS_FS_WHY_MISSING;
    }
    if (bs_fs_err_unreachable(err))
        return unc && server_len ? BS_FS_WHY_NO_SERVER : BS_FS_WHY_UNREACHABLE;
    if (err == EACCES || err == EPERM)
        return BS_FS_WHY_DENIED;
    if (err == BS_FS_ESIGNIN)
        return BS_FS_WHY_SIGNIN;
    return BS_FS_WHY_OTHER;
}

bs_fs_why_kind bs_fs_why_kind_of(const bs_fs_port *fs, const char *path, int err)
{
    bool share_missing = false;
    size_t root_len = err == ENOENT ? unc_share_root_len(fs->path_style, path) : 0;
    if (root_len) {
        /* Something below the share: ask about the share. */
        char *root = bs_xstrndup(path, root_len);
        bs_fs_stat st;
        share_missing = fs->stat(fs->self, root, &st) == ENOENT;
        free(root);
    }
    return bs_fs_why_kind_from(fs->path_style, path, err, share_missing);
}

/* The server's name in the path, or "the server" when it isn't UNC. */
static char *server_of(bs_path_style style, const char *path)
{
    const char *server, *share;
    size_t server_len, share_len;
    if (!unc_parts(style, path, &server, &server_len, &share, &share_len) || !server_len)
        return bs_xstrdup("the server");
    return bs_xstrndup(server, server_len);
}

char *bs_fs_why_text(bs_path_style style, const char *path, bs_fs_why_kind kind, int err)
{
    switch (kind) {
    case BS_FS_WHY_MISSING:
        return bs_xstrdup("doesn't exist");
    case BS_FS_WHY_NO_SHARE: {
        const char *server, *share;
        size_t server_len, share_len;
        if (!unc_parts(style, path, &server, &server_len, &share, &share_len))
            return bs_xstrdup("doesn't exist");
        return bs_xasprintf("isn't there (share \"%.*s\" not found on %.*s)", (int)share_len, share,
                            (int)server_len, server);
    }
    case BS_FS_WHY_NO_SERVER: {
        char *server = server_of(style, path);
        char *text = bs_xasprintf("can't be reached (server %s not found or not answering)", server);
        free(server);
        return text;
    }
    case BS_FS_WHY_UNREACHABLE:
        return bs_xasprintf("can't be reached (%s)", bs_fs_strerror(err));
    case BS_FS_WHY_DENIED:
        return bs_xstrdup("can't be opened (permission denied)");
    case BS_FS_WHY_SIGNIN: {
        char *server = server_of(style, path);
        char *text = bs_xasprintf("can't be opened (Windows couldn't sign in to %s)", server);
        free(server);
        return text;
    }
    case BS_FS_WHY_OTHER:
        break;
    }
    return bs_xasprintf("can't be opened (%s)", bs_fs_strerror(err));
}

char *bs_fs_why_hint(bs_path_style style, const char *path, bs_fs_why_kind kind)
{
    char *server = server_of(style, path);
    char *hint = kind == BS_FS_WHY_NO_SERVER
                     ? bs_xasprintf("Check that %s is on and on the network.", server)
                 : kind == BS_FS_WHY_SIGNIN
                     ? bs_xasprintf("Check the credentials Windows has saved for %s (Credential Manager).", server)
                     : bs_xstrdup("");
    free(server);
    return hint;
}

char *bs_fs_share_down_sentence(bs_path_style style, const char *share_root, const char *path, int err)
{
    char *root = bs_path_display(style, share_root);
    /* Only a UNC path names the server the hint is about. */
    const char *server, *share;
    size_t server_len, share_len;
    bool unc = unc_parts(style, path, &server, &server_len, &share, &share_len) && server_len;
    bs_fs_why_kind kind = err && unc ? bs_fs_why_kind_from(style, path, err, false) : BS_FS_WHY_OTHER;
    char *hint = bs_fs_why_hint(style, path, kind);
    char *sentence = bs_xasprintf("The Media Share isn't available at %s.%s%s", root, *hint ? " " : "", hint);
    free(hint);
    free(root);
    return sentence;
}
