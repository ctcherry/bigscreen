/*
 * Media Share errors in words (core/fs_errors.h), in both path styles: a
 * share the server doesn't have, a server that isn't found, permission
 * denied and a failed sign-in each say so on a UNC path, and read as
 * before on a drive or POSIX path. Plus `--check`'s [[path_map]] line
 * built from them (startup.c). And the start check's ladder
 * (bs_fs_probe_classify) over the fake fs: what it says of the share, and
 * that it asks nothing more once the server can't be reached.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/fs_errors.h"
#include "core/startup.h"
#include "core/util.h"
#include "harness.h"

#define P BS_PATH_POSIX
#define W BS_PATH_WINDOWS

/* A filesystem where only the paths listed in `missing` are ENOENT (and
 * everything else is a folder); stat calls are counted. */
typedef struct shape_fs {
    bs_fs_port port;
    const char *missing[4];
    int stats;
} shape_fs;

static int shape_stat(void *self, const char *path, bs_fs_stat *out)
{
    shape_fs *fs = self;
    fs->stats++;
    for (size_t i = 0; i < 4 && fs->missing[i]; i++)
        if (strcmp(path, fs->missing[i]) == 0)
            return ENOENT;
    *out = (bs_fs_stat){.is_dir = true};
    return 0;
}

static shape_fs make_fs(bs_path_style style)
{
    shape_fs fs = {.port = {.stat = shape_stat, .path_style = style}};
    return fs;
}

/* The phrase for err on path. */
static char *why(shape_fs *fs, const char *path, int err)
{
    fs->port.self = fs;
    bs_fs_why_kind kind = bs_fs_why_kind_of(&fs->port, path, err);
    return bs_fs_why_text(fs->port.path_style, path, kind, err);
}

#define CHECK_WHY(fs, path, err, expected)                                                 \
    do {                                                                                   \
        char *s_ = why((fs), (path), (err));                                               \
        CHECK_STR(s_, expected);                                                           \
        free(s_);                                                                          \
    } while (0)

static void test_a_missing_share_names_the_share_and_server(void)
{
    shape_fs fs = make_fs(W);
    /* The share itself: told by the path's shape, with no more asking. */
    CHECK_INT(bs_fs_why_kind_of(&fs.port, "//Vault/NoSuchShare", ENOENT), BS_FS_WHY_NO_SHARE);
    CHECK_INT(fs.stats, 0);
    CHECK_WHY(&fs, "//Vault/NoSuchShare", ENOENT, "isn't there (share \"NoSuchShare\" not found on Vault)");
    CHECK_WHY(&fs, "//Vault/NoSuchShare/", ENOENT, "isn't there (share \"NoSuchShare\" not found on Vault)");
    CHECK_WHY(&fs, "\\\\Vault\\NoSuchShare", ENOENT, "isn't there (share \"NoSuchShare\" not found on Vault)");

    /* Below the share: the share is asked about. */
    fs = make_fs(W);
    fs.missing[0] = "//Vault/NoSuchShare";
    fs.port.self = &fs;
    CHECK_INT(bs_fs_why_kind_of(&fs.port, "//Vault/NoSuchShare/Media/Movies", ENOENT), BS_FS_WHY_NO_SHARE);
    CHECK_INT(fs.stats, 1);
    CHECK_WHY(&fs, "//Vault/NoSuchShare/Media/Movies", ENOENT,
              "isn't there (share \"NoSuchShare\" not found on Vault)");
    /* The share is there, a folder in it isn't. */
    CHECK_WHY(&fs, "//Vault/Public/Media/Nope", ENOENT, "doesn't exist");
    /* ENOTDIR is never the share. */
    CHECK_WHY(&fs, "//Vault/NoSuchShare/x", ENOTDIR, "doesn't exist");
}

static void test_a_missing_folder_reads_as_before_off_a_share(void)
{
    shape_fs fs = make_fs(W);
    CHECK_WHY(&fs, "D:/Media", ENOENT, "doesn't exist");
    CHECK_WHY(&fs, "//Vault", ENOENT, "doesn't exist"); /* no share named */
    CHECK_INT(fs.stats, 0);
    /* The posix style has no UNC: "//Vault/x" is a folder path. */
    fs = make_fs(P);
    CHECK_WHY(&fs, "//Vault/NoSuchShare", ENOENT, "doesn't exist");
    CHECK_WHY(&fs, "/var/mnt/Vault/Public", ENOENT, "doesn't exist");
    CHECK_INT(fs.stats, 0);
}

static void test_an_unreachable_server(void)
{
    shape_fs fs = make_fs(W);
    const int codes[] = {EHOSTUNREACH, ENETUNREACH, ETIMEDOUT, ECONNREFUSED};
    for (size_t i = 0; i < sizeof codes / sizeof *codes; i++) {
        CHECK_WHY(&fs, "//Vault/Public", codes[i], "can't be reached (server Vault not found or not answering)");
        CHECK_WHY(&fs, "//Vault/Public/Media", codes[i],
                  "can't be reached (server Vault not found or not answering)");
    }
    char *hint = bs_fs_why_hint(W, "//Vault/Public", BS_FS_WHY_NO_SERVER);
    CHECK_STR(hint, "Check that Vault is on and on the network.");
    free(hint);
    /* Off a share it keeps the system's words. */
    char *expected = bs_xasprintf("can't be reached (%s)", strerror(EHOSTUNREACH));
    CHECK_WHY(&fs, "Z:/Media", EHOSTUNREACH, expected);
    fs = make_fs(P);
    CHECK_WHY(&fs, "/var/mnt/vault", EHOSTUNREACH, expected);
    free(expected);
}

/* PB-18: what a Linux CIFS mount whose server is gone answers (host down,
 * not connected, a stale handle) is "can't be reached" too. Windows' CRT
 * has no EHOSTDOWN or ESTALE; its fs adapter answers EHOSTUNREACH there. */
static void test_a_dead_cifs_mount_is_unreachable(void)
{
    const int codes[] = {BS_EHOSTDOWN, ENOTCONN, BS_ESTALE};
    for (size_t i = 0; i < sizeof codes / sizeof *codes; i++) {
        CHECK(bs_fs_err_unreachable(codes[i]));
        shape_fs fs = make_fs(P);
        CHECK_INT(bs_fs_why_kind_of(&fs.port, "/var/mnt/vault", codes[i]), BS_FS_WHY_UNREACHABLE);
        fs = make_fs(W);
        CHECK_WHY(&fs, "//Vault/Public", codes[i], "can't be reached (server Vault not found or not answering)");
    }
    CHECK(!bs_fs_err_unreachable(EIO));
}

static void test_permission_denied(void)
{
    shape_fs fs = make_fs(W);
    CHECK_WHY(&fs, "//Vault/Private", EACCES, "can't be opened (permission denied)");
    CHECK_WHY(&fs, "D:/Media", EPERM, "can't be opened (permission denied)");
    fs = make_fs(P);
    CHECK_WHY(&fs, "/var/mnt/private", EACCES, "can't be opened (permission denied)");
    char *hint = bs_fs_why_hint(W, "//Vault/Private", BS_FS_WHY_DENIED);
    CHECK_STR(hint, ""); /* the caller's own advice */
    free(hint);
}

static void test_a_failed_sign_in(void)
{
    shape_fs fs = make_fs(W);
    CHECK_INT(bs_fs_why_kind_of(&fs.port, "//Vault/Public/Media", BS_FS_ESIGNIN), BS_FS_WHY_SIGNIN);
    CHECK_WHY(&fs, "//Vault/Public/Media", BS_FS_ESIGNIN, "can't be opened (Windows couldn't sign in to Vault)");
    char *hint = bs_fs_why_hint(W, "//Vault/Public", BS_FS_WHY_SIGNIN);
    CHECK_STR(hint, "Check the credentials Windows has saved for Vault (Credential Manager).");
    free(hint);
    CHECK_STR(bs_fs_strerror(BS_FS_ESIGNIN), "sign-in to the share failed");
    CHECK_STR(bs_fs_strerror(ENOENT), strerror(ENOENT));
    /* Never mistaken for an errno. */
    CHECK(BS_FS_ESIGNIN != EACCES && BS_FS_ESIGNIN != EPERM && BS_FS_ESIGNIN > 1000);
}

static void test_anything_else_keeps_the_system_words(void)
{
    shape_fs fs = make_fs(W);
    char *expected = bs_xasprintf("can't be opened (%s)", strerror(EIO));
    CHECK_WHY(&fs, "//Vault/Public", EIO, expected);
    free(expected);
}

/* ---- --check's [[path_map]] line --------------------------------------------- */

/* A filesystem answering every stat with one error, except the share
 * itself when `share_err` is set. */
typedef struct err_fs {
    bs_fs_port port;
    const char *share;
    int share_err;
    int err;
} err_fs;

static int err_stat(void *self, const char *path, bs_fs_stat *out)
{
    err_fs *fs = self;
    (void)out;
    if (fs->share && strcmp(path, fs->share) == 0)
        return fs->share_err;
    return fs->err;
}

static char *path_map_line(bs_path_style style, const char *to, int err, const char *share, int share_err)
{
    err_fs fs = {.port = {.stat = err_stat, .path_style = style},
                 .share = share,
                 .share_err = share_err,
                 .err = err};
    fs.port.self = &fs;
    bs_path_rule rule = {.from = (char *)"/movies", .to = (char *)to};
    bs_config config = {.path_map = &rule, .path_map_count = 1};
    bs_config_result result = {.config = &config};
    bs_startup startup = {.config_result = &result};
    bs_check_report report;
    bs_startup_check_shares(&startup, &fs.port, &report);
    char *line = report.count ? bs_xstrdup(report.items[0].message) : bs_xstrdup("(none)");
    bs_check_report_clear(&report);
    return line;
}

#define CHECK_LINE(style, to, err, share, share_err, expected)                             \
    do {                                                                                   \
        char *s_ = path_map_line((style), (to), (err), (share), (share_err));              \
        CHECK_STR(s_, expected);                                                           \
        free(s_);                                                                          \
    } while (0)

static void test_the_path_map_check_says_which(void)
{
    CHECK_LINE(W, "//Vault/NoSuchShare/Movies", ENOENT, "//Vault/NoSuchShare", ENOENT,
               "[[path_map]] rule 1 to \"\\\\Vault\\NoSuchShare\\Movies\" isn't there (share \"NoSuchShare\" not "
               "found on Vault). Check the share name, or run bigscreen paths.");
    CHECK_LINE(W, "//Vault/Public/Movies", ENOENT, "//Vault/Public", 0,
               "[[path_map]] rule 1 to \"\\\\Vault\\Public\\Movies\" doesn't exist. Check that the Media Share is "
               "mounted, or fix the path.");
    CHECK_LINE(W, "//Vault/Public/Movies", EHOSTUNREACH, NULL, 0,
               "[[path_map]] rule 1 to \"\\\\Vault\\Public\\Movies\" can't be reached (server Vault not found or not "
               "answering). Check that Vault is on and on the network.");
    CHECK_LINE(W, "//Vault/Public/Movies", EACCES, NULL, 0,
               "[[path_map]] rule 1 to \"\\\\Vault\\Public\\Movies\" can't be opened (permission denied). Check its "
               "permissions on the NAS.");
    CHECK_LINE(W, "//Vault/Public/Movies", BS_FS_ESIGNIN, NULL, 0,
               "[[path_map]] rule 1 to \"\\\\Vault\\Public\\Movies\" can't be opened (Windows couldn't sign in to "
               "Vault). Check the credentials Windows has saved for Vault (Credential Manager).");
    /* POSIX: the mount point's words, as before. */
    CHECK_LINE(P, "/var/mnt/vault/Movies", ENOENT, NULL, 0,
               "[[path_map]] rule 1 to \"/var/mnt/vault/Movies\" doesn't exist. Check that the Media Share is "
               "mounted, or fix the path.");
    char *expected = bs_xasprintf("[[path_map]] rule 1 to \"/var/mnt/vault/Movies\" can't be reached (%s). Check "
                                  "that the Media Share is mounted and readable.",
                                  strerror(EHOSTUNREACH));
    CHECK_LINE(P, "/var/mnt/vault/Movies", EHOSTUNREACH, NULL, 0, expected);
    free(expected);
    CHECK_LINE(P, "/var/mnt/vault/Movies", EACCES, NULL, 0,
               "[[path_map]] rule 1 to \"/var/mnt/vault/Movies\" can't be opened (permission denied). Check its "
               "permissions on the NAS.");
}

/* bs_fs_why_kind_from is bs_fs_why_kind_of with the share's own answer
 * passed in: for every code and path shape they agree, given what the
 * fake's stat of the share would say. */
static void test_the_kind_without_the_port_agrees_with_the_kind_with_it(void)
{
    static const int errs[] = {ENOENT, ENOTDIR, EHOSTUNREACH, ETIMEDOUT, ENOTCONN, EACCES, EPERM, BS_FS_ESIGNIN, EIO};
    static const struct {
        bs_path_style style;
        const char *path;
    } paths[] = {
        {W, "//Vault/NoSuchShare/Media/a.mkv"}, {W, "//Vault/Public/Media/a.mkv"}, {W, "//Vault/NoSuchShare"},
        {W, "//Vault"}, {W, "D:/Media/a.mkv"}, {P, "/mnt/vault/a.mkv"}, {P, "//Vault/NoSuchShare/a.mkv"},
    };
    for (size_t p = 0; p < sizeof paths / sizeof *paths; p++) {
        for (size_t e = 0; e < sizeof errs / sizeof *errs; e++) {
            shape_fs fs = make_fs(paths[p].style);
            fs.missing[0] = "//Vault/NoSuchShare";
            fs.port.self = &fs;
            bs_fs_why_kind with = bs_fs_why_kind_of(&fs.port, paths[p].path, errs[e]);
            bool share_missing = strncmp(paths[p].path, "//Vault/NoSuchShare", 19) == 0;
            bs_fs_why_kind without = bs_fs_why_kind_from(paths[p].style, paths[p].path, errs[e], share_missing);
            CHECK_AT(with == without, __FILE__, __LINE__, "%s, error %d: %d with the port, %d without",
                     paths[p].path, errs[e], (int)with, (int)without);
        }
    }
}

static void test_the_share_down_sentence_has_a_hint_only_on_unc_paths(void)
{
    char *s = bs_fs_share_down_sentence(W, "//Vault/Public/Movies", "//Vault/Public/Movies/a.mkv", BS_FS_ESIGNIN);
    CHECK_STR(s, "The Media Share isn't available at \\\\Vault\\Public\\Movies. Check the credentials Windows has saved "
                 "for Vault (Credential Manager).");
    free(s);
    s = bs_fs_share_down_sentence(W, "//Vault/Public/Movies", "//Vault/Public/Movies/a.mkv", EHOSTUNREACH);
    CHECK_STR(s, "The Media Share isn't available at \\\\Vault\\Public\\Movies. Check that Vault is on and on the network.");
    free(s);
    /* Other codes on a UNC path: no hint. */
    s = bs_fs_share_down_sentence(W, "//Vault/Public/Movies", "//Vault/Public/Movies/a.mkv", EIO);
    CHECK_STR(s, "The Media Share isn't available at \\\\Vault\\Public\\Movies.");
    free(s);
    s = bs_fs_share_down_sentence(W, "//Vault/Public/Movies", "//Vault/Public/Movies/a.mkv", 0);
    CHECK_STR(s, "The Media Share isn't available at \\\\Vault\\Public\\Movies.");
    free(s);
    /* A drive letter or a POSIX path: never a hint. */
    s = bs_fs_share_down_sentence(W, "D:/Movies", "D:/Movies/a.mkv", EHOSTUNREACH);
    CHECK_STR(s, "The Media Share isn't available at D:\\Movies.");
    free(s);
    s = bs_fs_share_down_sentence(W, "D:/Movies", "D:/Movies/a.mkv", BS_FS_ESIGNIN);
    CHECK_STR(s, "The Media Share isn't available at D:\\Movies.");
    free(s);
    s = bs_fs_share_down_sentence(P, "/mnt/vault/Movies", "/mnt/vault/Movies/a.mkv", BS_FS_ESIGNIN);
    CHECK_STR(s, "The Media Share isn't available at /mnt/vault/Movies.");
    free(s);
    s = bs_fs_share_down_sentence(P, "/mnt/vault/Movies", "/mnt/vault/Movies/a.mkv", EHOSTUNREACH);
    CHECK_STR(s, "The Media Share isn't available at /mnt/vault/Movies.");
    free(s);
}

/* ---- The start check's ladder (bs_fs_probe_classify) ---------------------------- */

/* root/share/movies with one Movie folder holding a readable file. */
typedef struct ladder {
    test_env *env;
    char *root; /* the share root: share/movies */
    char *file; /* share/movies/Dune/dune.mkv, readable */
} ladder;

static ladder ladder_new(bool with_file)
{
    ladder l = {.env = test_env_new()};
    l.root = bs_xstrdup(test_env_mkdir(l.env, "share/movies"));
    if (with_file)
        test_env_write(l.env, "share/movies/Dune/dune.mkv", "v", 0644);
    l.file = bs_path_join(BS_PATH_POSIX, l.root, "Dune/dune.mkv");
    return l;
}

static void ladder_free(ladder *l)
{
    free(l->file);
    free(l->root);
    test_env_free(l->env);
}

static void test_a_readable_file_asks_the_share_nothing(void)
{
    ladder l = ladder_new(true);
    bs_fs_probe_result r = fake_fs_classify(&l.env->fs, l.file, l.root);
    CHECK_INT(r.err, 0);
    CHECK(r.share_up);
    CHECK_INT(r.root_err, -1);
    CHECK_INT(l.env->fs.classify_followups, 0);
    ladder_free(&l);
}

static void test_an_unreachable_error_makes_no_further_call(void)
{
    static const int codes[] = {EHOSTUNREACH, ENETUNREACH, ENETDOWN, ETIMEDOUT, ECONNREFUSED,
                                ECONNRESET,   BS_EHOSTDOWN, ENOTCONN, BS_ESTALE};
    for (size_t i = 0; i < sizeof codes / sizeof codes[0]; i++) {
        ladder l = ladder_new(true);
        fake_fs_fail(&l.env->fs, l.file, codes[i]);
        bs_fs_probe_result r = fake_fs_classify(&l.env->fs, l.file, l.root);
        CHECK_INT(r.err, codes[i]);
        CHECK(!r.share_up);
        CHECK_INT(r.root_err, -1);
        CHECK_INT(l.env->fs.classify_followups, 0);
        ladder_free(&l);
    }
}

static void test_a_missing_root_or_a_root_that_is_a_file_is_the_share_down(void)
{
    ladder l = ladder_new(true);
    fake_fs_fail(&l.env->fs, l.root, ENOENT); /* not mounted: the root itself is gone */
    bs_fs_probe_result r = fake_fs_classify(&l.env->fs, l.file, l.root);
    CHECK_INT(r.err, ENOENT);
    CHECK(!r.share_up);
    CHECK_INT(r.root_err, ENOENT);
    ladder_free(&l);

    l = ladder_new(false);
    const char *plain = test_env_write(l.env, "share/plain", "not a folder", 0644);
    char *below = bs_path_join(BS_PATH_POSIX, plain, "dune.mkv");
    r = fake_fs_classify(&l.env->fs, below, plain);
    CHECK(r.err != 0);
    CHECK(!r.share_up);
    CHECK_INT(r.root_err, 0); /* it answers, but isn't a folder */
    free(below);
    ladder_free(&l);
}

static void test_permission_denied_with_the_root_up_is_the_file(void)
{
    ladder l = ladder_new(true);
    fake_fs_fail(&l.env->fs, l.file, EACCES);
    bs_fs_probe_result r = fake_fs_classify(&l.env->fs, l.file, l.root);
    CHECK_INT(r.err, EACCES);
    CHECK(r.share_up);
    CHECK_INT(r.root_err, 0);
    ladder_free(&l);
}

static void test_a_missing_file_in_a_folder_that_exists_is_the_file(void)
{
    ladder l = ladder_new(false);
    test_env_mkdir(l.env, "share/movies/Dune");
    bs_fs_probe_result r = fake_fs_classify(&l.env->fs, l.file, l.root);
    CHECK_INT(r.err, ENOENT);
    CHECK(r.share_up);
    ladder_free(&l);
}

static void test_a_missing_file_on_an_empty_mount_point_is_the_share_down(void)
{
    ladder l = ladder_new(false); /* share/movies is there, but empty */
    bs_fs_probe_result r = fake_fs_classify(&l.env->fs, l.file, l.root);
    CHECK_INT(r.err, ENOENT);
    CHECK(!r.share_up);
    CHECK_INT(r.root_err, 0);
    ladder_free(&l);
}

static void test_a_missing_file_whose_root_has_folders_is_the_file(void)
{
    ladder l = ladder_new(false);
    test_env_mkdir(l.env, "share/movies/Arrival");
    bs_fs_probe_result r = fake_fs_classify(&l.env->fs, l.file, l.root);
    CHECK_INT(r.err, ENOENT);
    CHECK(r.share_up);
    ladder_free(&l);
}

static void test_no_share_root_counts_as_down(void)
{
    ladder l = ladder_new(false);
    test_env_mkdir(l.env, "share/movies/Dune");
    bs_fs_probe_result r = fake_fs_classify(&l.env->fs, l.file, NULL);
    CHECK_INT(r.err, ENOENT);
    CHECK(!r.share_up);
    CHECK_INT(r.root_err, -1);
    CHECK_INT(l.env->fs.classify_followups, 0);
    ladder_free(&l);
}

static void test_sign_in_failure_on_the_root_is_the_share_down(void)
{
    ladder l = ladder_new(true);
    fake_fs_fail(&l.env->fs, l.root, BS_FS_ESIGNIN);
    bs_fs_probe_result r = fake_fs_classify(&l.env->fs, l.file, l.root);
    CHECK_INT(r.err, BS_FS_ESIGNIN);
    CHECK(!r.share_up);
    CHECK_INT(r.root_err, BS_FS_ESIGNIN);
    ladder_free(&l);
}

int main(void)
{
    RUN(test_a_missing_share_names_the_share_and_server);
    RUN(test_a_missing_folder_reads_as_before_off_a_share);
    RUN(test_an_unreachable_server);
    RUN(test_a_dead_cifs_mount_is_unreachable);
    RUN(test_permission_denied);
    RUN(test_a_failed_sign_in);
    RUN(test_anything_else_keeps_the_system_words);
    RUN(test_the_path_map_check_says_which);
    RUN(test_the_kind_without_the_port_agrees_with_the_kind_with_it);
    RUN(test_the_share_down_sentence_has_a_hint_only_on_unc_paths);
    RUN(test_a_readable_file_asks_the_share_nothing);
    RUN(test_an_unreachable_error_makes_no_further_call);
    RUN(test_a_missing_root_or_a_root_that_is_a_file_is_the_share_down);
    RUN(test_permission_denied_with_the_root_up_is_the_file);
    RUN(test_a_missing_file_in_a_folder_that_exists_is_the_file);
    RUN(test_a_missing_file_on_an_empty_mount_point_is_the_share_down);
    RUN(test_a_missing_file_whose_root_has_folders_is_the_file);
    RUN(test_no_share_root_counts_as_down);
    RUN(test_sign_in_failure_on_the_root_is_the_share_down);
    return test_report();
}
