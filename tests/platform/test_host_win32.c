/* Where bigscreen finds things on Windows: the data root next to the
 * binary (data_root_win32.c) and the folder lookup (folders_win32.c):
 * the environment first, then SHGetKnownFolderPath, and the account name
 * as DOMAIN\user. Runs under Wine and on the PC. That the known folders
 * ignore a child's environment, which is why the lookup reads it first,
 * is PC-only (hardware checklist). */
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "../test.h"
#include "core/util.h"
#include "platform/platform.h"

static void set_env(const wchar_t *name, const wchar_t *value) { SetEnvironmentVariableW(name, value); }

/* The exe's folder, in the core's '/' form, and fonts/ is looked for there. */
static void test_data_root_is_the_exes_folder(void)
{
    char *root = bs_data_root_next_to_binary();
    CHECK(root != NULL);
    if (!root)
        return;
    CHECK(bs_path_is_absolute(BS_PATH_WINDOWS, root));
    CHECK(strchr(root, '\\') == NULL);
    /* This test's own exe sits in it. */
    char *exe = bs_path_join(BS_PATH_WINDOWS, root, "test_host_win32.exe");
    CHECK_INT(bs_host_fs()->probe_readable(NULL, exe), 0);
    free(exe);
    CHECK(bs_data_root_installed() == NULL);
    free(root);
}

static void test_folders_come_from_the_environment(void)
{
    set_env(L"USERPROFILE", L"C:\\Users\\Zoë");
    set_env(L"APPDATA", L"C:\\Users\\Zoë\\AppData\\Roaming");
    set_env(L"LOCALAPPDATA", L"D:\\Local");
    bs_paths p;
    CHECK(bs_host_paths(&p));
    CHECK_STR(p.home, "C:/Users/Zoë");
    CHECK_STR(p.config_file, "C:/Users/Zoë/AppData/Roaming/bigscreen/config.toml");
    CHECK_STR(p.dirs.data, "D:/Local/bigscreen");
    CHECK_STR(p.dirs.state, "D:/Local/bigscreen");
    CHECK_STR(p.dirs.cache, "D:/Local/bigscreen/cache");
    CHECK_STR(p.log_file, "D:/Local/bigscreen/bigscreen.log");
    bs_paths_free(&p);
}

/* Unset, empty or relative: the known folder answers instead. */
static void test_known_folders_are_the_fallback(void)
{
    set_env(L"USERPROFILE", NULL);
    set_env(L"APPDATA", L"");
    set_env(L"LOCALAPPDATA", L"relative\\Local");
    bs_paths p;
    CHECK(bs_host_paths(&p));
    CHECK(p.home && bs_path_is_absolute(BS_PATH_WINDOWS, p.home));
    CHECK(p.config_file && bs_path_is_absolute(BS_PATH_WINDOWS, p.config_file));
    CHECK_CONTAINS(p.config_file, "/bigscreen/config.toml");
    CHECK(p.dirs.cache && bs_path_is_absolute(BS_PATH_WINDOWS, p.dirs.cache));
    CHECK_NOT_CONTAINS(p.dirs.cache, "relative");
    bs_paths_free(&p);
}

static void test_account_is_domain_and_user(void)
{
    bs_paths p;
    CHECK(bs_host_paths(&p));
    CHECK(p.account != NULL);
    CHECK_CONTAINS(p.account ? p.account : "", "\\");
    bs_paths_free(&p);
}

int main(void)
{
    RUN(test_data_root_is_the_exes_folder);
    RUN(test_folders_come_from_the_environment);
    RUN(test_known_folders_are_the_fallback);
    RUN(test_account_is_domain_and_user);
    return test_report();
}
