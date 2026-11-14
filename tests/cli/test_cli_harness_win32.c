/* The CLI harness on Windows (Windows only): a test that dies midway takes
 * the processes it started with it. The harness puts every child in a
 * kill-on-close job. Without that, a failed test_cli_instance_win32 once
 * left a fake_instance_app running on the PC, holding its folder locked.
 *
 * The test runs itself again as "--orphan <file>". That copy starts
 * `bigscreen keys` (a window that runs until it is closed), writes its own
 * pid and temp folder to <file>, and exits at once without cleaning up, as
 * a failed CHECK's exit or a crash would. Then nothing it started may still
 * be running.
 *
 * A temp folder with a non-ASCII name (an account named "Zoë") works under
 * any ANSI code page: the harness writes and reads its files by their
 * UTF-8 names, and bigscreen opens the same file. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include <tlhelp32.h>

#include "../test.h"
#include "cli_harness.h"
#include "cli_harness_os.h"

static char *self_path(void)
{
    wchar_t w[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(NULL, w, MAX_PATH * 2);
    if (!n || n >= MAX_PATH * 2) {
        fprintf(stderr, "GetModuleFileNameW failed\n");
        exit(99);
    }
    char *out = bs_xmalloc(MAX_PATH * 8);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out, MAX_PATH * 8, NULL, NULL);
    return out;
}

/* The copy that starts a child and dies without cleaning up. */
static int orphan(const char *note)
{
    cli_env *env = cli_env_new();
    env->no_display = false; /* the real (null) driver: `keys` stays up */
    cli_proc *p = cli_spawn(env, NULL, NULL, "keys", NULL);
    if (!cli_wait_for(cli_proc_out_path(p), "bigscreen keys: press keys", 15000))
        return 98;
    FILE *f = fopen(note, "wb");
    if (!f)
        return 97;
    fprintf(f, "%lu\n%s\n", (unsigned long)GetCurrentProcessId(), env->root);
    fclose(f);
    ExitProcess(99); /* no cli_proc_free, no cli_env_free */
}

/* Whether process `pid` is still running. A process that has ended can
 * stay in the process list while something holds a handle to it (on a
 * real PC, the GPU driver or the window manager tidying up after it), so
 * the list alone doesn't say. */
static bool still_running(DWORD pid)
{
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!h)
        return GetLastError() != ERROR_INVALID_PARAMETER; /* no such process: ended */
    bool running = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
    CloseHandle(h);
    return running;
}

/* How many processes `parent` started are still running; with `say`,
 * names each one on stderr. */
static int children_of(DWORD parent, bool say)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return -1;
    PROCESSENTRY32W e = {.dwSize = sizeof e};
    int n = 0;
    for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e))
        if (e.th32ParentProcessID == parent && e.th32ProcessID != parent && still_running(e.th32ProcessID)) {
            n++;
            if (say)
                fprintf(stderr, "still running: %ls (pid %lu), started by pid %lu\n", e.szExeFile,
                        (unsigned long)e.th32ProcessID, (unsigned long)parent);
        }
    CloseHandle(snap);
    return n;
}

static void test_a_test_that_dies_takes_its_children_with_it(void)
{
    cli_env *env = cli_env_new();
    char *note = bs_xasprintf("%s/orphan.txt", env->root);
    char *self = self_path();
    /* The copy finds bigscreen as this test does. */
    char *bin = bs_xasprintf("BIGSCREEN_BIN=%s", getenv("BIGSCREEN_BIN") ? getenv("BIGSCREEN_BIN") : "");
    const char *extra[] = {bin, NULL};
    cli_proc *p = cli_spawn(env, self, extra, "--orphan", note, NULL);
    cli_result r = cli_proc_wait(p);
    CHECK_INT(r.exit_code, 99);
    cli_result_free(&r);

    char *text = cli_read_file(note);
    CHECK(text != NULL);
    if (text) {
        unsigned long pid = strtoul(text, NULL, 10);
        char *root = strchr(text, '\n');
        CHECK(pid != 0 && root);
        int left = -1;
        for (int waited = 0; waited <= 5000; waited += 100) {
            left = children_of((DWORD)pid, false);
            if (left == 0)
                break;
            Sleep(100);
        }
        if (left != 0)
            children_of((DWORD)pid, true);
        CHECK_INT(left, 0);
        if (root && root[1]) {
            char *end = strchr(root + 1, '\n');
            if (end)
                *end = '\0';
            cli_os_delete_tree(root + 1);
        }
        free(text);
    }
    free(bin);
    free(self);
    free(note);
    cli_env_free(env);
}

/* Points TMP and TEMP at <temp>\bigscreen-Zoë-<pid> (made here) and
 * returns it; restore_temp undoes both. */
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
    wchar_t *dir = bs_xmalloc((MAX_PATH + 1) * sizeof *dir);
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

static bool exists_utf8(const char *path)
{
    wchar_t w[MAX_PATH * 2];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, w, MAX_PATH * 2))
        return false;
    for (wchar_t *p = w; *p; p++)
        if (*p == L'/')
            *p = L'\\';
    return GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES;
}

static void test_a_non_ascii_temp_folder_works(void)
{
    fprintf(stderr, "ANSI code page %u\n", GetACP());
    wchar_t *dir = non_ascii_temp();
    cli_env *env = cli_env_new();
    CHECK_CONTAINS(env->root, "bigscreen-Zo\xc3\xab-");
    char *config = cli_env_write(env, "caf\xc3\xa9/r\xc3\xa9glages.toml", "[sonarr\n", 0600);
    CHECK(exists_utf8(config)); /* under its own name, not its ANSI reading */
    char *back = cli_read_file(config);
    CHECK_STR(back, "[sonarr\n");
    free(back);
    cli_result r = cli_run(env, "--check", "--config", config, NULL);
    CHECK_INT(r.exit_code, 1); /* bigscreen read the same file: a TOML error */
    CHECK_CONTAINS(r.err, "r\xc3\xa9glages.toml");
    cli_result_free(&r);
    free(config);
    char *root = bs_xstrdup(env->root);
    cli_env_free(env);
    CHECK(!exists_utf8(root));
    free(root);
    restore_temp(dir);
}

int main(int argc, char **argv)
{
    if (argc == 3 && strcmp(argv[1], "--orphan") == 0)
        return orphan(argv[2]);
    RUN(test_a_test_that_dies_takes_its_children_with_it);
    RUN(test_a_non_ascii_temp_folder_works);
    return test_report();
}
