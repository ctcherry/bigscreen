/* The core harness on Windows (Windows only): a temp folder whose name has
 * a non-ASCII letter (an account named "Zoë": TEMP is
 * C:\Users\Zoë\AppData\Local\Temp) still gives a tree the UTF-8 fs port can
 * use, under any ANSI code page (Wine's is normally 1252). The test points
 * TMP and TEMP at such a folder, then starts the core over the fakes in it,
 * and expects the tree gone afterwards. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

#include "../test.h"
#include "core/paths.h"
#include "harness.h"
#include "osfile/osfile_win32.h"

/* Makes <temp>\bigscreen-Zoë-<pid> and points TMP and TEMP at it. Returns
 * it; restore_temp puts the old values back and deletes it. */
static wchar_t old_tmp[MAX_PATH + 1], old_temp[MAX_PATH + 1];
static DWORD had_tmp, had_temp;

static wchar_t *non_ascii_temp(void)
{
    wchar_t base[MAX_PATH + 1];
    DWORD n = GetTempPathW(MAX_PATH + 1, base);
    if (n == 0 || n > MAX_PATH) {
        fprintf(stderr, "GetTempPathW failed\n");
        exit(99);
    }
    wchar_t *dir = malloc((MAX_PATH + 1) * sizeof *dir);
    swprintf(dir, MAX_PATH + 1, L"%lsbigscreen-Zo\u00eb-%lu", base, (unsigned long)GetCurrentProcessId());
    if (!CreateDirectoryW(dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
        fprintf(stderr, "CreateDirectoryW failed: %lu\n", (unsigned long)GetLastError());
        exit(99);
    }
    had_tmp = GetEnvironmentVariableW(L"TMP", old_tmp, MAX_PATH + 1);
    had_temp = GetEnvironmentVariableW(L"TEMP", old_temp, MAX_PATH + 1);
    SetEnvironmentVariableW(L"TMP", dir);
    SetEnvironmentVariableW(L"TEMP", dir);
    return dir;
}

static void restore_temp(wchar_t *dir)
{
    SetEnvironmentVariableW(L"TMP", had_tmp ? old_tmp : NULL);
    SetEnvironmentVariableW(L"TEMP", had_temp ? old_temp : NULL);
    RemoveDirectoryW(dir);
    free(dir);
}

static bool is_dir(const char *utf8)
{
    wchar_t *w = bs_win32_wide_path(utf8);
    DWORD a = w ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES;
    free(w);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static void test_a_non_ascii_temp_folder_holds_the_tree(void)
{
    fprintf(stderr, "ANSI code page %u\n", GetACP());
    wchar_t *dir = non_ascii_temp();
    test_env *env = test_env_new();
    /* UTF-8, and named as the folder is. */
    CHECK_CONTAINS(env->root, "bigscreen-Zo\xc3\xab-");
    CHECK(is_dir(env->root));
    CHECK(test_env_write(env, "a/caf\xc3\xa9.txt", "x", 0600) != NULL);
    CHECK(test_env_start(env) != NULL);
    char *catalog = bs_dirs_catalog_db(&env->dirs);
    wchar_t *w = bs_win32_wide_path(catalog);
    CHECK(w && GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES);
    free(w);
    free(catalog);
    char *root = bs_xstrdup(env->root);
    test_env_free(env);
    CHECK(!is_dir(root)); /* the cleanup found it */
    free(root);
    restore_temp(dir);
}

int main(void)
{
    RUN(test_a_non_ascii_temp_folder_holds_the_tree);
    return test_report();
}
