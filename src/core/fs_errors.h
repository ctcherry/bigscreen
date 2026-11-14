/*
 * Why a folder or file on the Media Share can't be opened, in words: one
 * place for the checks (`--check`'s [[path_map]] lines, `paths`' share
 * roots, the sample files) to say it the same way on every OS.
 *
 * The fs port's codes (ports.h) say what failed; the path's shape says
 * where. On a UNC path (windows style, "//Vault/Public/..."), a share the
 * server doesn't have (ENOENT on the share itself) and a server that isn't
 * found or isn't answering (EHOSTUNREACH and the like) name the server and
 * share; on any other path they read as before.
 */
#ifndef BS_FS_ERRORS_H
#define BS_FS_ERRORS_H

#include <stdbool.h>

#include "core/ports.h"
#include "core/util.h"

typedef enum bs_fs_why_kind {
    BS_FS_WHY_MISSING,     /* ENOENT / ENOTDIR */
    BS_FS_WHY_NO_SHARE,    /* ENOENT, and the UNC path's share isn't on its server */
    BS_FS_WHY_NO_SERVER,   /* unreachable, on a UNC path */
    BS_FS_WHY_UNREACHABLE, /* unreachable, on any other path */
    BS_FS_WHY_DENIED,      /* EACCES / EPERM */
    BS_FS_WHY_SIGNIN,      /* BS_FS_ESIGNIN */
    BS_FS_WHY_OTHER,       /* EIO and the rest */
} bs_fs_why_kind;

/* strerror, plus BS_FS_ESIGNIN's words. */
const char *bs_fs_strerror(int err);

/* Is err one of the "can't reach it" codes (EHOSTUNREACH, ETIMEDOUT, ...)? */
bool bs_fs_err_unreachable(int err);

/* The start check and what it says of the share, in one go. Touches no
 * core state: it calls only fs->probe_readable, fs->stat and
 * fs->list_subdirs, so an fs adapter runs it on its probe thread
 * (ports.h, probe_start).
 *   1. err = probe_readable(path). 0: share_up, done.
 *   2. bs_fs_err_unreachable(err): the share is down. No further call.
 *   3. No share_root: down.
 *   4. root_err = stat(share_root). An error, or not a folder: down.
 *   5. err != ENOENT: up.
 *   6. ENOENT: up if the file's own folder exists and is a folder; else up
 *      if the root has at least one sub-folder (list_subdirs); else down
 *      (an unmounted share's empty mount point, wayfinder 18). list_subdirs failing: down. */
bs_fs_probe_result bs_fs_probe_classify(const bs_fs_port *fs, const char *path, const char *share_root);

/* Which of the above `err` (not 0) on `path` is. For ENOENT below a UNC
 * share it asks `fs` about the share itself, so only call it once the
 * path has already answered. */
bs_fs_why_kind bs_fs_why_kind_of(const bs_fs_port *fs, const char *path, int err);
/* bs_fs_why_kind_of without the port: `unc_share_missing` says what a stat
 * of the UNC share itself would have (true: ENOENT). bs_fs_why_kind_of is
 * this plus that stat. */
bs_fs_why_kind bs_fs_why_kind_from(bs_path_style style, const char *path, int err, bool unc_share_missing);

/* The phrase that follows the path in a sentence, for that kind
 * (malloc'd):
 *   MISSING      "doesn't exist"
 *   NO_SHARE     "isn't there (share "NoSuchShare" not found on Vault)"
 *   NO_SERVER    "can't be reached (server Vault not found or not answering)"
 *   UNREACHABLE  "can't be reached (<strerror>)"
 *   DENIED       "can't be opened (permission denied)"
 *   SIGNIN       "can't be opened (Windows couldn't sign in to Vault)"
 *   OTHER        "can't be opened (<strerror>)" */
char *bs_fs_why_text(bs_path_style style, const char *path, bs_fs_why_kind kind, int err);

/* What to do about it, one sentence ending in '.', or "" for the kinds
 * whose advice is the caller's (all but NO_SERVER and SIGNIN):
 *   NO_SERVER  "Check that Vault is on and on the network."
 *   SIGNIN     "Check the credentials Windows has saved for Vault
 *              (Credential Manager)."
 * malloc'd. */
char *bs_fs_why_hint(bs_path_style style, const char *path, bs_fs_why_kind kind);

/* The "media-share" Notice: "The Media Share isn't available at <root>."
 * and, when `err` on `path` says the server isn't answering or Windows
 * couldn't sign in (UNC paths), a space and bs_fs_why_hint's sentence.
 * `share_root` is shown through bs_path_display. malloc'd. */
char *bs_fs_share_down_sentence(bs_path_style style, const char *share_root, const char *path, int err);

#endif
