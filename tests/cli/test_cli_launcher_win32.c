/* bigscreen.com, the console launcher (Windows only): it runs bigscreen.exe
 * beside it with the same arguments, and passes the app's stdout, stderr
 * and exit code through, with non-ASCII arguments intact. Each case runs
 * the same command through the launcher and straight against the exe, and
 * expects the same answer. In a console of its own (Wine's conhost), the
 * app's UTF-8 and the launcher's own messages show right on code page 437,
 * and the code page is never changed, Ctrl+C included; a stock Windows
 * console is on the hardware checklist (W4). Meson passes the launcher's
 * path in $BIGSCREEN_COM. */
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

static const char *com_path(void)
{
    const char *com = getenv("BIGSCREEN_COM");
    if (!com) {
        fprintf(stderr, "BIGSCREEN_COM is not set\n");
        exit(99);
    }
    return com;
}

/* The log lines in `text` without their leading "2026-11-10T01:24:24.123 "
 * times, so two runs a second apart compare equal. Free it. */
static char *untimed(const char *text)
{
    char *out = bs_xstrdup(text);
    char *w = out;
    for (const char *r = text; *r;) {
        if (strlen(r) > 24 && r[4] == '-' && r[7] == '-' && r[10] == 'T' && r[13] == ':' && r[16] == ':' &&
            r[19] == '.' && r[23] == ' ')
            r += 24;
        while (*r && *r != '\n')
            *w++ = *r++;
        if (*r)
            *w++ = *r++;
    }
    *w = '\0';
    return out;
}

/* Runs the launcher with output in files (cli_spawn) and waits. */
#define RUN_COM(env, ...) cli_proc_wait(cli_spawn((env), com_path(), NULL, __VA_ARGS__, NULL))

static void test_stdout_and_exit_0_pass_through(void)
{
    cli_env *env = cli_env_new();
    cli_result direct = cli_run(env, "--help", NULL);
    cli_result via = RUN_COM(env, "--help");
    CHECK_INT(via.exit_code, 0);
    CHECK_CONTAINS(via.out, "Usage: bigscreen [--config <path>]");
    CHECK_STR(via.out, direct.out);
    CHECK_STR(via.err, "");
    cli_result_free(&direct);
    cli_result_free(&via);
    cli_env_free(env);
}

static void test_stderr_exit_code_and_utf8_args_pass_through(void)
{
    cli_env *env = cli_env_new();
    const char *arg = "--caf\xc3\xa9-\xe6\x98\xa0\xe7\x94\xbb-\xf0\x9f\x8e\xac"; /* --café-映画-🎬 */
    cli_result direct = cli_run(env, arg, NULL);
    cli_result via = RUN_COM(env, arg);
    CHECK_INT(direct.exit_code, 2);
    CHECK_INT(via.exit_code, 2);
    char *expected = bs_xasprintf("bigscreen: unknown option \"%s\".", arg);
    CHECK_CONTAINS(via.err, expected);
    {
        char *a = untimed(via.err), *b = untimed(direct.err);
        CHECK_STR(a, b);
        free(a);
        free(b);
    }
    CHECK_STR(via.out, "");
    free(expected);
    cli_result_free(&direct);
    cli_result_free(&via);
    cli_env_free(env);
}

/* A path with spaces and non-ASCII letters reaches the app as one argument
 * and opens: the config there is the one --check reads. */
static void test_utf8_path_argument_opens_the_file(void)
{
    cli_env *env = cli_env_new();
    char *dir = cli_env_mkdir(env, "Fichiers t\xc3\xa9l\xc3\xa9");
    char *config = bs_xasprintf("%s/\xe8\xa8\xad\xe5\xae\x9a config.toml", dir); /* 設定 */
    cli_write_file(config, "[sonarr\n", 0600);
    cli_result direct = cli_run(env, "--check", "--config", config, NULL);
    cli_result via = RUN_COM(env, "--check", "--config", config);
    CHECK_INT(direct.exit_code, 1);
    CHECK_INT(via.exit_code, 1);
    CHECK_STR(via.out, direct.out);
    {
        char *a = untimed(via.err), *b = untimed(direct.err);
        CHECK_STR(a, b);
        free(a);
        free(b);
    }
    /* Read and refused for its syntax, not reported missing. */
    CHECK_NOT_CONTAINS(via.out, "not found");
    char *shown = cli_display_path(config);
    CHECK(strstr(via.out, shown) || strstr(via.err, shown));
    free(shown);
    free(config);
    free(dir);
    cli_result_free(&direct);
    cli_result_free(&via);
    cli_env_free(env);
}

/* Output larger than a pipe's buffer, through pipes on both sides (as when
 * a console's output is piped on), arrives whole. */
static void test_output_through_pipes_arrives_whole(void)
{
    cli_env *env = cli_env_new();
    cli_result direct = cli_run(env, "--help", NULL);
    /* cli_run reads the binary's stdout and stderr through pipes. */
    if (_putenv_s("BIGSCREEN_BIN", com_path()) != 0) {
        fprintf(stderr, "_putenv_s failed\n");
        exit(99);
    }
    cli_result via = cli_run(env, "--help", NULL);
    CHECK_INT(via.exit_code, 0);
    CHECK_STR(via.out, direct.out);
    cli_result_free(&direct);
    cli_result_free(&via);
    cli_env_free(env);
}

/* ---- In a console (DC-4) -------------------------------------------------- */

/* The launcher with its stdout and stderr on `console`, our own console,
 * and the env's folders; its exit code once it ends, or -1 when it hasn't
 * within `wait_ms`. With `started`, called once it runs with the
 * launcher's process ID (then the wait). */
/* One more "NAME=value" for run_with's launcher, or NULL. */
static const char *run_extra_var;

static int run_with(cli_env *env, const char *com_utf8, HANDLE out, HANDLE err, const wchar_t *args, int wait_ms,
                    void (*started)(DWORD))
{
    char **vars = cli_os_base_env(env);
    size_t count = 0;
    while (vars[count])
        count++;
    if (run_extra_var) {
        vars = bs_xrealloc(vars, (count + 2) * sizeof *vars);
        vars[count++] = bs_xstrdup(run_extra_var);
        vars[count] = NULL;
    }
    size_t total = 1;
    for (char **v = vars; *v; v++)
        total += strlen(*v) + 1;
    wchar_t *block = bs_xcalloc(total, sizeof *block);
    wchar_t *o = block;
    for (char **v = vars; *v; v++) {
        o += MultiByteToWideChar(CP_UTF8, 0, *v, -1, o, (int)(total - (size_t)(o - block)));
        free(*v);
    }
    free(vars);
    wchar_t com[1024], cmd[2048];
    MultiByteToWideChar(CP_UTF8, 0, com_utf8, -1, com, 1024);
    swprintf(cmd, 2048, L"\"%ls\" %ls", com, args);
    STARTUPINFOW si = {.cb = sizeof si, .dwFlags = STARTF_USESTDHANDLES};
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = out;
    si.hStdError = err;
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(com, cmd, NULL, NULL, TRUE, CREATE_UNICODE_ENVIRONMENT, block, NULL, &si, &pi)) {
        fprintf(stderr, "couldn't start bigscreen.com (Windows error %lu)\n", GetLastError());
        exit(99);
    }
    free(block);
    CloseHandle(pi.hThread);
    if (started)
        started(pi.dwProcessId);
    DWORD code = (DWORD)-1;
    if (WaitForSingleObject(pi.hProcess, (DWORD)wait_ms) == WAIT_OBJECT_0)
        GetExitCodeProcess(pi.hProcess, &code);
    else
        TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hProcess);
    return (int)code;
}

static int run_in_console(cli_env *env, const char *com_utf8, HANDLE console, const wchar_t *args, int wait_ms,
                          void (*started)(DWORD))
{
    return run_with(env, com_utf8, console, console, args, wait_ms, started);
}

#define run_com_in_console(env, console, args, wait_ms, started) \
    run_in_console((env), com_path(), (console), (args), (wait_ms), (started))

/* The console's whole screen buffer, row after row; its cell count in
 * `*got`. Free it. */
static wchar_t *screen_text(HANDLE console, DWORD *got)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    *got = 0;
    if (!GetConsoleScreenBufferInfo(console, &info))
        return bs_xcalloc(1, sizeof(wchar_t));
    DWORD cells = (DWORD)info.dwSize.X * (DWORD)info.dwSize.Y;
    wchar_t *screen = bs_xcalloc(cells + 1, sizeof *screen);
    ReadConsoleOutputCharacterW(console, screen, cells, (COORD){0, 0}, got);
    return screen;
}

/* Whether the console's screen shows `text`. */
static bool console_shows(HANDLE console, const wchar_t *text)
{
    DWORD got;
    wchar_t *screen = screen_text(console, &got);
    bool found = wcsstr(screen, text) != NULL;
    if (!found) {
        /* What it shows instead, without the blank cells. */
        char shown[2048];
        size_t n = 0;
        for (DWORD i = 0; i < got && n + 8 < sizeof shown; i++) {
            if (screen[i] == L' ' && i + 1 < got && screen[i + 1] == L' ')
                continue;
            n += (size_t)WideCharToMultiByte(CP_UTF8, 0, &screen[i], 1, shown + n, 8, NULL, NULL);
        }
        shown[n] = '\0';
        fprintf(stderr, "the console shows: %s\n", shown);
    }
    free(screen);
    return found;
}

/* The process that started process `pid`; 0 if it can't be found. */
static DWORD parent_of(DWORD pid)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    PROCESSENTRY32W e = {.dwSize = sizeof e};
    DWORD parent = 0;
    for (BOOL more = Process32FirstW(snap, &e); more; more = Process32NextW(snap, &e)) {
        if (e.th32ProcessID == pid) {
            parent = e.th32ParentProcessID;
            break;
        }
    }
    CloseHandle(snap);
    return parent;
}

typedef struct keys_window {
    DWORD launcher_pid;
    bool up;
} keys_window;

/* A visible "bigscreen keys" window of the app the launcher started (not
 * one of another bigscreen's: test_cli_keys_win32 may run alongside). */
static BOOL CALLBACK keys_window_up(HWND hwnd, LPARAM arg)
{
    keys_window *k = (keys_window *)arg;
    wchar_t title[64];
    DWORD pid = 0;
    if (IsWindowVisible(hwnd) && GetWindowTextW(hwnd, title, 64) && wcscmp(title, L"bigscreen keys") == 0 &&
        GetWindowThreadProcessId(hwnd, &pid) && parent_of(pid) == k->launcher_pid) {
        k->up = true;
        return FALSE;
    }
    return TRUE;
}

/* Ctrl+C in the console once the window of the `bigscreen keys` this
 * launcher started is up: by then the launcher is ready for it. Sooner, a
 * Ctrl+C can reach it before it has its handler: it is ended by Windows's
 * default (STATUS_CONTROL_C_EXIT), or, under Wine, the event can be lost
 * and the app runs on. */
static void press_ctrl_c(DWORD launcher_pid)
{
    keys_window k = {.launcher_pid = launcher_pid};
    for (int i = 0; i < 300 && !k.up; i++) {
        EnumWindows(keys_window_up, (LPARAM)&k);
        if (!k.up)
            Sleep(50);
    }
    CHECK(k.up);
    CHECK_INT((int)GetConsoleOutputCP(), 437); /* while the app runs */
    CHECK(GenerateConsoleCtrlEvent(CTRL_C_EVENT, 0));
}

/* A visible "bigscreen keys" window of our own, on a thread that answers
 * its messages (a window that doesn't would hold up the app's broadcasts). */
typedef struct decoy {
    HANDLE ready;
    HWND hwnd;
    DWORD thread_id;
} decoy;

static DWORD WINAPI decoy_main(void *arg)
{
    decoy *d = arg;
    d->thread_id = GetCurrentThreadId();
    d->hwnd = CreateWindowExW(0, L"STATIC", L"bigscreen keys", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 200, 100,
                              NULL, NULL, GetModuleHandleW(NULL), NULL);
    MSG msg;
    PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE); /* the thread's queue, before ready */
    SetEvent(d->ready);
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (d->hwnd)
        DestroyWindow(d->hwnd);
    return 0;
}

static BOOL WINAPI ignore_ctrl_c(DWORD event) { return event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT; }

/* In a console on a stock code page (437), the app's UTF-8 shows as
 * written, and the launcher never changes the code page: it is 437 before,
 * while the app runs and after, a normal exit and Ctrl+C alike (ticket 33).
 * Before DC-4 the console showed "--caf├⌐-..." for "--café-...". */
static void test_a_console_shows_utf8_and_its_code_page_never_changes(void)
{
    FreeConsole();
    if (!AllocConsole()) {
        fprintf(stderr, "couldn't make a console (Windows error %lu)\n", GetLastError());
        CHECK(false);
        return;
    }
    /* Our own Ctrl+C below is for the launcher. A handler, not
     * SetConsoleCtrlHandler(NULL, TRUE): children inherit that, and the
     * launcher would never see Ctrl+C. */
    SetConsoleCtrlHandler(ignore_ctrl_c, TRUE);
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof inherit, .bInheritHandle = TRUE};
    HANDLE console = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 &inherit, OPEN_EXISTING, 0, NULL);
    CHECK(console != INVALID_HANDLE_VALUE);
    CHECK(SetConsoleOutputCP(437));
    CHECK_INT((int)GetConsoleOutputCP(), 437);

    cli_env *env = cli_env_new();
    CHECK_INT(run_com_in_console(env, console, L"--café-x", 30000, NULL), 2);
    CHECK(console_shows(console, L"unknown option \"--café-x\""));
    CHECK_INT((int)GetConsoleOutputCP(), 437);

    /* Ctrl+C: the launcher closes the app's window; the code page is
     * checked while the window is up, then after. Another "bigscreen keys" window is already up (as
     * when test_cli_keys_win32 runs alongside): the Ctrl+C waits for the
     * window of the app this launcher started, not for any of that title. */
    decoy d = {.ready = CreateEventW(NULL, TRUE, FALSE, NULL)};
    HANDLE decoy_thread = CreateThread(NULL, 0, decoy_main, &d, 0, NULL);
    CHECK(decoy_thread && WaitForSingleObject(d.ready, 10000) == WAIT_OBJECT_0 && d.hwnd);
    CHECK_INT(run_com_in_console(env, console, L"keys", 30000, press_ctrl_c), 0);
    CHECK_INT((int)GetConsoleOutputCP(), 437);
    PostThreadMessageW(d.thread_id, WM_QUIT, 0, 0);
    WaitForSingleObject(decoy_thread, 10000);
    CloseHandle(decoy_thread);
    CloseHandle(d.ready);

    CloseHandle(console);
    SetConsoleCtrlHandler(ignore_ctrl_c, FALSE);
    FreeConsole();
    cli_env_free(env);
}

/* A copy of the launcher `launcher` as bigscreen.com beside
 * split_writer.exe as its bigscreen.exe, in the env's folder; its path
 * (free it). */
static char *launcher_with_split_writer(cli_env *env, const char *launcher)
{
    const char *writer = getenv("SPLIT_WRITER_BIN");
    if (!writer) {
        fprintf(stderr, "SPLIT_WRITER_BIN is not set\n");
        exit(99);
    }
    char *dir = cli_env_mkdir(env, "split");
    char *com = bs_xasprintf("%s/bigscreen.com", dir), *exe = bs_xasprintf("%s/bigscreen.exe", dir);
    if (!CopyFileA(launcher, com, FALSE) || !CopyFileA(writer, exe, FALSE)) {
        fprintf(stderr, "couldn't copy bigscreen.com and split_writer.exe to %s\n", dir);
        exit(99);
    }
    free(exe);
    free(dir);
    return com;
}

static char *com_with_split_writer(cli_env *env) { return launcher_with_split_writer(env, com_path()); }

/* Our own console on code page 437, on `*console`. False if it can't be
 * had. */
static bool open_console(HANDLE *console)
{
    FreeConsole();
    if (!AllocConsole()) {
        fprintf(stderr, "couldn't make a console (Windows error %lu)\n", GetLastError());
        return false;
    }
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof inherit, .bInheritHandle = TRUE};
    *console = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                           OPEN_EXISTING, 0, NULL);
    return *console != INVALID_HANDLE_VALUE && SetConsoleOutputCP(437);
}

/* The app's line comes in pieces through its pipe, and a piece can end
 * inside a character: the console still shows the character whole, not as
 * two "?" (each half written on its own). Here a stand-in app always cuts
 * the "é" of "--café-x" in two; with the real app it happened in some runs
 * only (ticket 29). */
static void test_a_character_cut_between_writes_shows_whole(void)
{
    cli_env *env = cli_env_new();
    char *com = com_with_split_writer(env);
    HANDLE console;
    CHECK(open_console(&console));
    CHECK_INT(run_in_console(env, com, console, L"x", 30000, NULL), 2);
    CHECK(console_shows(console, L"unknown option \"--café-x\"."));
    CHECK_INT((int)GetConsoleOutputCP(), 437);
    CloseHandle(console);
    FreeConsole();
    free(com);
    cli_env_free(env);
}

/* Into a console, the app's UTF-8 shows right whatever the console's
 * output code page: the launcher writes UTF-16 to a console, which no code
 * page touches (on a real console, WriteFile of UTF-8 lost the first
 * character after a switch to UTF-8, ticket 29). The stand-in app reports
 * the code page it sees while it runs: the console's own, unchanged. */
static void test_console_output_does_not_depend_on_the_code_page(void)
{
    cli_env *env = cli_env_new();
    char *com = com_with_split_writer(env);
    HANDLE console;
    CHECK(open_console(&console));
    CHECK_INT(run_in_console(env, com, console, L"cp", 30000, NULL), 0);
    CHECK(console_shows(console, L"\x2713 code page 437"));
    CHECK_INT((int)GetConsoleOutputCP(), 437);
    CHECK(SetConsoleOutputCP(850));
    CHECK_INT(run_in_console(env, com, console, L"cp", 30000, NULL), 0);
    CHECK(console_shows(console, L"\x2713 code page 850"));
    CHECK_INT((int)GetConsoleOutputCP(), 850);
    CloseHandle(console);
    FreeConsole();
    free(com);
    cli_env_free(env);
}

/* Into a file, the bytes go through exactly, UTF-8 or not, a lone lead
 * byte at the very end included. */
static void test_output_into_a_file_is_byte_exact(void)
{
    cli_env *env = cli_env_new();
    char *com = com_with_split_writer(env);
    cli_result via = cli_proc_wait(cli_spawn(env, com, NULL, "raw", NULL));
    CHECK_INT(via.exit_code, 0);
    CHECK_STR(via.err, "ok \xff\xc3\x28 end \xe2");
    CHECK_STR(via.out, "");
    cli_result_free(&via);
    free(com);
    cli_env_free(env);
}

/* A file handle that a child inherits, at `path` (made empty), in `*out`
 * and a second handle to it in `*err`: one file through two handles, as
 * `2>&1` gives. */
static void open_one_file_twice(const char *path, HANDLE *out, HANDLE *err)
{
    wchar_t wpath[1024];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024);
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof inherit, .bInheritHandle = TRUE};
    *out = CreateFileW(wpath, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    *err = NULL;
    CHECK(*out != INVALID_HANDLE_VALUE);
    CHECK(DuplicateHandle(GetCurrentProcess(), *out, GetCurrentProcess(), err, 0, TRUE, DUPLICATE_SAME_ACCESS));
}

/* The same lone lead byte at the end, with stdout and stderr in one file
 * (`2>&1`): the launcher still sees the pipe end, writes the byte as it is
 * and exits. It used to hold the byte for the rest of its character and
 * never read again, so it spun at full CPU and never exited (Codex R3L-2,
 * ticket 199). */
static void test_a_cut_character_at_the_end_of_shared_output_ends(void)
{
    cli_env *env = cli_env_new();
    char *com = com_with_split_writer(env);
    char *path = bs_xasprintf("%s/raw.txt", env->root);
    HANDLE out, err;
    open_one_file_twice(path, &out, &err);
    CHECK_INT(run_with(env, com, out, err, L"raw", 30000, NULL), 0);
    CloseHandle(out);
    CloseHandle(err);
    char *text = cli_read_file(path);
    CHECK_STR(text ? text : "", "ok \xff\xc3\x28 end \xe2");
    free(text);
    free(path);
    free(com);
    cli_env_free(env);
}

/* The launcher's own messages show right too: in a folder named
 * "Fichiers télé 映画" with no bigscreen.exe beside it, it says it couldn't
 * start that path, into a console as written (code page 437, never
 * changed), into a file as UTF-8. */
static void test_a_launcher_message_with_non_ascii_text(void)
{
    cli_env *env = cli_env_new();
    const char *name = "Fichiers t\xc3\xa9l\xc3\xa9 \xe6\x98\xa0\xe7\x94\xbb";
    char *dir = cli_env_mkdir(env, name);
    char *com = bs_xasprintf("%s/bigscreen.com", dir);
    wchar_t from[1024], to[1024];
    MultiByteToWideChar(CP_UTF8, 0, com_path(), -1, from, 1024);
    MultiByteToWideChar(CP_UTF8, 0, com, -1, to, 1024);
    CHECK(CopyFileW(from, to, FALSE));

    HANDLE console;
    CHECK(open_console(&console));
    CHECK_INT(run_in_console(env, com, console, L"--help", 30000, NULL), 1);
    CHECK(console_shows(console, L"bigscreen: couldn't start "));
    CHECK(console_shows(console, L"Fichiers télé 映画"));
    CHECK(console_shows(console, L"bigscreen.exe (Windows error 2)."));
    CHECK_INT((int)GetConsoleOutputCP(), 437);
    CloseHandle(console);
    FreeConsole();

    cli_result via = cli_proc_wait(cli_spawn(env, com, NULL, "--help", NULL));
    CHECK_INT(via.exit_code, 1);
    CHECK_CONTAINS(via.err, "bigscreen: couldn't start ");
    CHECK_CONTAINS(via.err, name);
    CHECK_CONTAINS(via.err, "bigscreen.exe (Windows error 2).\n");
    CHECK_STR(via.out, "");
    cli_result_free(&via);
    free(com);
    free(dir);
    cli_env_free(env);
}

/* ---- Two streams, one place (ticket 34) ----------------------------------- */

#define SPLIT_LINES 150 /* split_writer.c's LINES */

/* Whether `line` (`n` characters) is one whole line of split_writer's
 * `lines` mode; counts it in out[] or err[] by its number. */
static bool count_line(const wchar_t *line, size_t n, int *outs, int *errs)
{
    if (n != 35 || line[3] != L' ' || line[8] != L' ' || wcsncmp(line + 9, L"abcdefghijklmnopqrstuvwxyz", 26) != 0)
        return false;
    int num = 0;
    for (int i = 4; i < 8; i++) {
        if (line[i] < L'0' || line[i] > L'9')
            return false;
        num = num * 10 + (line[i] - L'0');
    }
    if (num < 1 || num > SPLIT_LINES)
        return false;
    if (wcsncmp(line, L"out", 3) == 0)
        outs[num - 1]++;
    else if (wcsncmp(line, L"err", 3) == 0)
        errs[num - 1]++;
    else
        return false;
    return true;
}

/* Every line on the console's screen is one whole line, each stdout and
 * stderr line exactly once. Says the first that isn't. */
static bool console_has_whole_lines(HANDLE console)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (!GetConsoleScreenBufferInfo(console, &info))
        return false;
    int outs[SPLIT_LINES] = {0}, errs[SPLIT_LINES] = {0};
    wchar_t row[512];
    bool ok = true;
    for (SHORT y = 0; y < info.dwSize.Y && ok; y++) {
        DWORD got = 0, w = (DWORD)info.dwSize.X < 511 ? (DWORD)info.dwSize.X : 511;
        ReadConsoleOutputCharacterW(console, row, w, (COORD){0, y}, &got);
        while (got > 0 && row[got - 1] == L' ')
            got--;
        row[got] = 0;
        if (got && !count_line(row, got, outs, errs)) {
            char shown[1024];
            WideCharToMultiByte(CP_UTF8, 0, row, -1, shown, sizeof shown, NULL, NULL);
            fprintf(stderr, "console row %d is not one whole line: \"%s\"\n", y, shown);
            ok = false;
        }
    }
    for (int i = 0; i < SPLIT_LINES && ok; i++)
        if (outs[i] != 1 || errs[i] != 1) {
            fprintf(stderr, "line %d shown %d times (stdout), %d (stderr)\n", i + 1, outs[i], errs[i]);
            ok = false;
        }
    return ok;
}

/* Gives the console room for every line the stand-in writes (2 *
 * SPLIT_LINES, and a few more), at least as wide as one line. A console
 * can refuse the size (a ConPTY, the terminal panel of the PC's test runner,
 * does); then the size it has is used if it holds that many rows, and if not
 * the case is skipped, saying so, rather than failed: it is the setup that
 * can't be done there, not the launcher that is wrong. The environment's
 * BIGSCREEN_TEST_CONSOLE_REFUSES_SIZE makes the console seem to refuse, to
 * try this under Wine: "1" refuses without changing the buffer, "after"
 * changes it and then says it refused. */
static bool console_has_room_for_lines(HANDLE console)
{
    const COORD want = {100, 2 * SPLIT_LINES + 50};
    const char *pretend = getenv("BIGSCREEN_TEST_CONSOLE_REFUSES_SIZE");
    bool refuse_first = pretend && strcmp(pretend, "1") == 0;
    bool set = !refuse_first && SetConsoleScreenBufferSize(console, want);
    if (pretend && strcmp(pretend, "after") == 0)
        set = false;
    if (set)
        return true;
    CONSOLE_SCREEN_BUFFER_INFO info;
    bool known = GetConsoleScreenBufferInfo(console, &info);
    if (known && info.dwSize.Y >= want.Y && info.dwSize.X >= 36)
        return true;
    int w = known ? info.dwSize.X : 0, h = known ? info.dwSize.Y : 0;
    fprintf(stderr, "skipped: console refused buffer size %dx%d (it is %dx%d, the case needs 36x%d at least)\n",
            want.X, want.Y, w, h, want.Y);
    return false;
}

/* The app writes lines to stdout and stderr at once, in pieces: in a
 * console each line shows whole, never one stream's line cut by the
 * other's (on the PC, "Startup" then a log line then "2 checks
 * passed."). */
static void test_stdout_and_stderr_lines_stay_whole_in_a_console(void)
{
    cli_env *env = cli_env_new();
    char *com = com_with_split_writer(env);
    HANDLE console;
    CHECK(open_console(&console));
    if (console_has_room_for_lines(console)) {
        CHECK_INT(run_in_console(env, com, console, L"lines", 60000, NULL), 0);
        CHECK(console_has_whole_lines(console));
    }
    CloseHandle(console);
    FreeConsole();
    free(com);
    cli_env_free(env);
}

/* The same into one file through two handles (`2>&1`): each line whole. */
static void test_stdout_and_stderr_lines_stay_whole_in_one_file(void)
{
    cli_env *env = cli_env_new();
    char *com = com_with_split_writer(env);
    char *path = bs_xasprintf("%s/both.txt", env->root);
    wchar_t wpath[1024];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024);
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof inherit, .bInheritHandle = TRUE};
    HANDLE out = CreateFileW(wpath, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, NULL);
    HANDLE err = NULL;
    CHECK(out != INVALID_HANDLE_VALUE);
    CHECK(DuplicateHandle(GetCurrentProcess(), out, GetCurrentProcess(), &err, 0, TRUE, DUPLICATE_SAME_ACCESS));
    CHECK_INT(run_with(env, com, out, err, L"lines", 60000, NULL), 0);
    CloseHandle(out);
    CloseHandle(err);

    char *text = cli_read_file(path);
    int outs[SPLIT_LINES] = {0}, errs[SPLIT_LINES] = {0};
    bool ok = text != NULL;
    for (char *line = text; ok && line && *line;) {
        char *end = strchr(line, '\n');
        CHECK(end != NULL);
        if (!end)
            break;
        wchar_t wline[128];
        int n = MultiByteToWideChar(CP_UTF8, 0, line, (int)(end - line), wline, 127);
        wline[n] = 0;
        if (!count_line(wline, (size_t)n, outs, errs)) {
            fprintf(stderr, "file line is not one whole line: \"%.*s\"\n", (int)(end - line), line);
            ok = false;
        }
        line = end + 1;
    }
    for (int i = 0; i < SPLIT_LINES && ok; i++)
        ok = outs[i] == 1 && errs[i] == 1;
    CHECK(ok);
    free(text);
    free(path);
    free(com);
    cli_env_free(env);
}

static HANDLE prompt_console, prompt_written, prompt_seen_event;
static bool prompt_seen;

/* Within 2.5 s of the stand-in writing "Continue? " (it says so with an
 * event), the prompt is on the screen; the stand-in writes the newline only
 * once told it was seen. Counted from the write, not from the launcher's
 * start: starting two processes under Wine on a loaded box can itself take
 * seconds (ticket 36). */
static void watch_for_prompt(DWORD launcher_pid)
{
    (void)launcher_pid;
    if (WaitForSingleObject(prompt_written, 30000) != WAIT_OBJECT_0) {
        fprintf(stderr, "the stand-in app never wrote its prompt\n");
        return;
    }
    DWORD start = GetTickCount();
    for (;;) {
        DWORD got;
        wchar_t *screen = screen_text(prompt_console, &got);
        prompt_seen = wcsstr(screen, L"Continue? ") != NULL;
        free(screen);
        if (prompt_seen || GetTickCount() - start >= 2500)
            break;
        Sleep(20);
    }
    if (!prompt_seen)
        fprintf(stderr, "\"Continue? \" not on the screen 2.5 s after the app wrote it\n");
    SetEvent(prompt_seen_event);
}

/* A prompt with no newline still shows at once in a console: the start of
 * a line waits for its end only PARTIAL_LINE_WAIT_MS. */
static void test_a_prompt_without_a_newline_shows_at_once(void)
{
    cli_env *env = cli_env_new();
    char *com = com_with_split_writer(env);
    wchar_t name[64], written[80], seen[80], args[96];
    swprintf(name, 64, L"bigscreen-test-prompt-%lu", GetCurrentProcessId());
    swprintf(written, 80, L"%ls-written", name);
    swprintf(seen, 80, L"%ls-seen", name);
    swprintf(args, 96, L"prompt %ls", name);
    prompt_written = CreateEventW(NULL, TRUE, FALSE, written);
    prompt_seen_event = CreateEventW(NULL, TRUE, FALSE, seen);
    CHECK(prompt_written && prompt_seen_event);
    CHECK(open_console(&prompt_console));
    prompt_seen = false;
    CHECK_INT(run_in_console(env, com, prompt_console, args, 60000, watch_for_prompt), 0);
    CHECK(prompt_seen);
    CloseHandle(prompt_console);
    CloseHandle(prompt_written);
    CloseHandle(prompt_seen_event);
    FreeConsole();
    free(com);
    cli_env_free(env);
}

/* The app is held up in the middle of a stdout line, far longer than the
 * launcher holds a line's start, and writes a stderr line meanwhile: the
 * start goes out on its own, but the stderr line waits until the stdout
 * line has ended, and doesn't land in the middle of it. On a busy PC (or
 * Wine on a loaded box, where this test's `lines` cousin failed in some
 * runs only: "console row 29 is not one whole line: \"err 0014
 * abcdefghijklmnopqrstuvwout 0017 ...\"") the app's CRT can stop between
 * two pieces of a line that long (ticket 36). */
static void test_a_line_the_app_stops_in_stays_whole(void)
{
    cli_env *env = cli_env_new();
    char *com = com_with_split_writer(env);
    HANDLE console;
    CHECK(open_console(&console));
    CHECK_INT(run_in_console(env, com, console, L"stall", 30000, NULL), 0);
    CHECK(console_shows(console, L"first half second half"));
    CHECK(console_shows(console, L"a stderr line"));
    CloseHandle(console);
    FreeConsole();

    /* And into one file through two handles (`2>&1`). */
    char *path = bs_xasprintf("%s/stall.txt", env->root);
    wchar_t wpath[1024];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024);
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof inherit, .bInheritHandle = TRUE};
    HANDLE out = CreateFileW(wpath, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, NULL);
    HANDLE err = NULL;
    CHECK(out != INVALID_HANDLE_VALUE);
    CHECK(DuplicateHandle(GetCurrentProcess(), out, GetCurrentProcess(), &err, 0, TRUE, DUPLICATE_SAME_ACCESS));
    CHECK_INT(run_with(env, com, out, err, L"stall", 30000, NULL), 0);
    CloseHandle(out);
    CloseHandle(err);
    char *text = cli_read_file(path);
    CHECK(text && (strcmp(text, "first half second half\na stderr line\n") == 0 ||
                   strcmp(text, "a stderr line\nfirst half second half\n") == 0));
    if (text && !strstr(text, "first half second half\n"))
        fprintf(stderr, "the file holds: \"%s\"\n", text);
    free(text);
    free(path);
    free(com);
    cli_env_free(env);
}

/* A stdout line's start goes out after its hold while a stderr line comes:
 * the stderr line still waits for the stdout line's end. The check that
 * the other stream's line is open and the write after it must be one
 * locked step. With them apart, stdout's turn came, then stderr's (stdout
 * hadn't written yet), and stderr wrote its line into the middle of
 * stdout's: "first half a stderr line\nsecond half\n" (Codex R3L-4, ticket
 * 230). launcher_race.com's events put the relays in that order, no timing
 * (R4B-2, ticket 239): stdout has its turn with the start of a line, and
 * only once stderr has come for its own turn (and found the lock held, or
 * got its turn) does stdout write; stderr writes only once stdout's start
 * is out. */
static void test_a_turn_to_write_and_the_write_are_one_step(void)
{
    const char *race = getenv("LAUNCHER_RACE_BIN");
    if (!race) {
        fprintf(stderr, "LAUNCHER_RACE_BIN is not set\n");
        exit(99);
    }
    static const char *const milestones[] = {"out-turn", "err-contended", "err-turn", "out-wrote"};
    enum { N = sizeof milestones / sizeof *milestones };
    char prefix[64], name[128];
    snprintf(prefix, sizeof prefix, "bigscreen-test-relay-%lu", GetCurrentProcessId());
    HANDLE events[N];
    for (int i = 0; i < N; i++) {
        snprintf(name, sizeof name, "%s-%s", prefix, milestones[i]);
        events[i] = CreateEventA(NULL, TRUE, FALSE, name);
        CHECK(events[i] != NULL);
    }
    char *var = bs_xasprintf("BSTEST_RELAY_EVENTS=%s", prefix);
    run_extra_var = var;
    cli_env *env = cli_env_new();
    char *com = launcher_with_split_writer(env, race);
    char *path = bs_xasprintf("%s/race.txt", env->root);
    HANDLE out, err;
    open_one_file_twice(path, &out, &err);
    CHECK_INT(run_with(env, com, out, err, L"race", 60000, NULL), 0);
    run_extra_var = NULL;
    CloseHandle(out);
    CloseHandle(err);
    /* The order happened: stdout had its turn with the start of a line,
     * stderr came for its turn and found the lock held, and stdout wrote. */
    for (int i = 0; i < N; i++) {
        bool reached = WaitForSingleObject(events[i], 0) == WAIT_OBJECT_0;
        if (!reached)
            fprintf(stderr, "milestone %s never came\n", milestones[i]);
        CHECK(reached);
        CloseHandle(events[i]);
    }
    char *text = cli_read_file(path);
    CHECK(text && strcmp(text, "first half second half\na stderr line\n") == 0);
    if (text && strcmp(text, "first half second half\na stderr line\n") != 0)
        fprintf(stderr, "the file holds: \"%s\"\n", text);
    free(text);
    free(path);
    free(com);
    free(var);
    cli_env_free(env);
}

int main(void)
{
    RUN(test_stdout_and_exit_0_pass_through);
    RUN(test_stderr_exit_code_and_utf8_args_pass_through);
    RUN(test_utf8_path_argument_opens_the_file);
    RUN(test_output_through_pipes_arrives_whole);
    RUN(test_a_console_shows_utf8_and_its_code_page_never_changes);
    RUN(test_a_character_cut_between_writes_shows_whole);
    RUN(test_console_output_does_not_depend_on_the_code_page);
    RUN(test_output_into_a_file_is_byte_exact);
    RUN(test_a_cut_character_at_the_end_of_shared_output_ends);
    RUN(test_a_launcher_message_with_non_ascii_text);
    RUN(test_stdout_and_stderr_lines_stay_whole_in_a_console);
    RUN(test_stdout_and_stderr_lines_stay_whole_in_one_file);
    RUN(test_a_prompt_without_a_newline_shows_at_once);
    RUN(test_a_line_the_app_stops_in_stays_whole);
    RUN(test_a_turn_to_write_and_the_write_are_one_step);
    return test_report();
}
