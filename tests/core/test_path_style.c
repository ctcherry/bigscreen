/*
 * The path model (ADR 0012): join, dirname, is-absolute, root length and
 * the display form, in both path styles. Paths in the core use '/'; the
 * windows style adds drive and UNC roots and shows backslashes.
 */
#include <stdlib.h>

#include "../test.h"
#include "core/paths.h"
#include "core/util.h"

#define P BS_PATH_POSIX
#define W BS_PATH_WINDOWS

#define CHECK_OWNED(expr, expected)                                                        \
    do {                                                                                   \
        char *s_ = (expr);                                                                 \
        CHECK_STR(s_, expected);                                                           \
        free(s_);                                                                          \
    } while (0)

static void test_posix_root_and_absolute(void)
{
    CHECK_INT(bs_path_root_len(P, "/var/mnt"), 1);
    CHECK_INT(bs_path_root_len(P, "/"), 1);
    CHECK_INT(bs_path_root_len(P, "var/mnt"), 0);
    CHECK_INT(bs_path_root_len(P, "C:/Media"), 0);
    CHECK_INT(bs_path_root_len(P, "\\foo"), 0);
    CHECK(bs_path_is_absolute(P, "/var/mnt"));
    CHECK(bs_path_is_absolute(P, "//nas/share"));
    CHECK(!bs_path_is_absolute(P, "var/mnt"));
    CHECK(!bs_path_is_absolute(P, "C:/Media")); /* just a name on Linux */
    CHECK(!bs_path_is_absolute(P, "~/key"));
    CHECK(!bs_path_is_absolute(P, ""));
}

static void test_windows_drive_roots(void)
{
    CHECK_INT(bs_path_root_len(W, "C:/Users/ann"), 3);
    CHECK_INT(bs_path_root_len(W, "C:/"), 3);
    CHECK_INT(bs_path_root_len(W, "d:\\Media"), 3);
    CHECK_INT(bs_path_root_len(W, "C:foo"), 2);
    CHECK_INT(bs_path_root_len(W, "C:"), 2);
    CHECK(bs_path_is_absolute(W, "C:/Users/ann"));
    CHECK(bs_path_is_absolute(W, "C:/"));
    CHECK(bs_path_is_absolute(W, "d:\\Media"));
    CHECK(!bs_path_is_absolute(W, "C:foo")); /* drive-relative */
    CHECK(!bs_path_is_absolute(W, "C:"));
    CHECK(!bs_path_is_absolute(W, "1:/x"));
}

static void test_windows_unc_roots(void)
{
    CHECK_INT(bs_path_root_len(W, "//Vault/Public/Media"), 14);
    CHECK_INT(bs_path_root_len(W, "//Vault/Public"), 14);
    CHECK_INT(bs_path_root_len(W, "\\\\Vault\\Public\\Media"), 14);
    CHECK_INT(bs_path_root_len(W, "//Vault"), 7);
    CHECK(bs_path_is_absolute(W, "//Vault/Public/Media"));
    CHECK(bs_path_is_absolute(W, "//Vault/Public"));
    CHECK(bs_path_is_absolute(W, "\\\\Vault\\Public\\Media"));
    CHECK(!bs_path_is_absolute(W, "//Vault"));  /* no share */
    CHECK(!bs_path_is_absolute(W, "//Vault/")); /* no share */
    CHECK(!bs_path_is_absolute(W, "//"));
}

static void test_windows_rootless_and_relative(void)
{
    CHECK_INT(bs_path_root_len(W, "/foo"), 1); /* the current drive's root */
    CHECK_INT(bs_path_root_len(W, "\\foo"), 1);
    CHECK_INT(bs_path_root_len(W, "foo/bar"), 0);
    CHECK(!bs_path_is_absolute(W, "/foo"));
    CHECK(!bs_path_is_absolute(W, "\\foo"));
    CHECK(!bs_path_is_absolute(W, "foo/bar"));
    CHECK(!bs_path_is_absolute(W, ""));
}

static void test_join(void)
{
    CHECK_OWNED(bs_path_join(P, "/var/mnt", "nas"), "/var/mnt/nas");
    CHECK_OWNED(bs_path_join(P, "/var/mnt/", "/nas"), "/var/mnt/nas");
    CHECK_OWNED(bs_path_join(P, "/", "nas"), "/nas");
    CHECK_OWNED(bs_path_join(P, "rel", "x"), "rel/x");
    CHECK_OWNED(bs_path_join(P, "a\\", "x"), "a\\/x"); /* a backslash is a name character */

    CHECK_OWNED(bs_path_join(W, "C:/Users/ann", "bigscreen"), "C:/Users/ann/bigscreen");
    CHECK_OWNED(bs_path_join(W, "C:/", "x"), "C:/x");
    CHECK_OWNED(bs_path_join(W, "C:/Users/", "\\x"), "C:/Users/x");
    CHECK_OWNED(bs_path_join(W, "D:\\Media\\", "TV"), "D:\\Media/TV");
    CHECK_OWNED(bs_path_join(W, "//Vault/Public", "Media"), "//Vault/Public/Media");
    CHECK_OWNED(bs_path_join(W, "//Vault/Public/", "Media"), "//Vault/Public/Media");
}

static void test_dirname(void)
{
    CHECK_OWNED(bs_path_dirname(P, "/var/mnt/nas"), "/var/mnt");
    CHECK_OWNED(bs_path_dirname(P, "/var"), "/");
    CHECK_OWNED(bs_path_dirname(P, "/"), "/");
    CHECK_OWNED(bs_path_dirname(P, "config.toml"), ".");
    CHECK_OWNED(bs_path_dirname(P, "a/b"), "a");
    CHECK_OWNED(bs_path_dirname(P, "C:/x"), "C:");

    CHECK_OWNED(bs_path_dirname(W, "C:/Users/ann/config.toml"), "C:/Users/ann");
    CHECK_OWNED(bs_path_dirname(W, "C:/config.toml"), "C:/");
    CHECK_OWNED(bs_path_dirname(W, "C:/"), "C:/");
    CHECK_OWNED(bs_path_dirname(W, "C:\\Users\\ann"), "C:\\Users");
    CHECK_OWNED(bs_path_dirname(W, "//Vault/Public/Media"), "//Vault/Public");
    CHECK_OWNED(bs_path_dirname(W, "//Vault/Public"), "//Vault/Public");
    CHECK_OWNED(bs_path_dirname(W, "config.toml"), ".");
    CHECK_OWNED(bs_path_dirname(W, "keys/a.key"), "keys");
}

static void test_display_and_internal_forms(void)
{
    CHECK_OWNED(bs_path_display(P, "/var/mnt/nas"), "/var/mnt/nas");
    CHECK_OWNED(bs_path_display(P, "odd\\name"), "odd\\name");
    CHECK_OWNED(bs_path_internal(P, "odd\\name"), "odd\\name");

    CHECK_OWNED(bs_path_display(W, "D:/Media/TV"), "D:\\Media\\TV");
    CHECK_OWNED(bs_path_display(W, "//Vault/Public/Media"), "\\\\Vault\\Public\\Media");
    CHECK_OWNED(bs_path_internal(W, "D:\\Media\\TV"), "D:/Media/TV");
    CHECK_OWNED(bs_path_internal(W, "\\\\Vault\\Public\\Media"), "//Vault/Public/Media");
    CHECK_OWNED(bs_path_internal(W, "~\\bigscreen\\key.txt"), "~/bigscreen/key.txt");
}

/* Home becomes "~" on Linux only: Windows shows the whole path. */
static void test_paths_display_shortens_home_then_uses_the_style(void)
{
    bs_paths posix = {.home = (char *)"/home/ann"};
    CHECK_OWNED(bs_paths_display(&posix, P, "/home/ann/.config/bigscreen/config.toml"),
                "~/.config/bigscreen/config.toml");
    CHECK_OWNED(bs_paths_display(&posix, P, "/etc/bigscreen.toml"), "/etc/bigscreen.toml");

    bs_paths windows = {.home = (char *)"C:/Users/ann"};
    CHECK_OWNED(bs_paths_display(&windows, W, "C:/Users/ann/AppData/Roaming/bigscreen/config.toml"),
                "C:\\Users\\ann\\AppData\\Roaming\\bigscreen\\config.toml");
    CHECK_OWNED(bs_paths_display(&windows, W, "D:/bigscreen.toml"), "D:\\bigscreen.toml");
}

int main(void)
{
    RUN(test_posix_root_and_absolute);
    RUN(test_windows_drive_roots);
    RUN(test_windows_unc_roots);
    RUN(test_windows_rootless_and_relative);
    RUN(test_join);
    RUN(test_dirname);
    RUN(test_display_and_internal_forms);
    RUN(test_paths_display_shortens_home_then_uses_the_style);
    return test_report();
}
