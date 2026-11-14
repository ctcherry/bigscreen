/* cli_harness_os.h on Windows: CreateProcessW with an explicit UTF-16
 * environment and a handle list, one reader thread per pipe, wide-char
 * file APIs, Winsock and Win32 threads. Runs under Wine on the dev box and
 * on the real PC alike. Paths are UTF-8 with '/' in and out, as everywhere
 * in the harness; they become UTF-16 '\' only here. */
#include "cli_harness_os.h"
#include "cli_harness_win32.h"

/* winsock2.h must come before windows.h. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "core/util.h"

/* ---- UTF-8 and UTF-16 ------------------------------------------------------ */

static wchar_t *wide(const char *text)
{
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0);
    if (n <= 0)
        cli_die("not UTF-8");
    wchar_t *out = bs_xmalloc((size_t)n * sizeof *out);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, out, n);
    return out;
}

static char *narrow(const wchar_t *text)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    if (n <= 0)
        cli_die("not UTF-16");
    char *out = bs_xmalloc((size_t)n);
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out, n, NULL, NULL);
    return out;
}

/* A path for the W APIs: UTF-16 with '\' separators. */
static wchar_t *wide_path(const char *path)
{
    wchar_t *w = wide(path);
    for (wchar_t *p = w; *p; p++)
        if (*p == L'/')
            *p = L'\\';
    return w;
}

/* Prints `what` with the Win32 error and exits 99. */
_Noreturn static void win_die(const char *what)
{
    fprintf(stderr, "%s: Win32 error %lu\n", what, (unsigned long)GetLastError());
    exit(99);
}

/* ---- Files ---------------------------------------------------------------- */

char *cli_os_make_temp_dir(void)
{
    static LONG count;
    wchar_t tmp[MAX_PATH + 1];
    DWORD n = GetTempPathW(MAX_PATH + 1, tmp);
    if (n == 0 || n > MAX_PATH)
        win_die("GetTempPathW");
    char *base = narrow(tmp);
    for (char *p = base; *p; p++)
        if (*p == '\\')
            *p = '/';
    /* GetTempPathW ends in a separator. */
    for (int attempt = 0; attempt < 100; attempt++) {
        char *root = bs_xasprintf("%sbigscreen-cli-%lu-%ld-%lu", base, (unsigned long)GetCurrentProcessId(),
                                  (long)InterlockedIncrement(&count), (unsigned long)GetTickCount());
        wchar_t *w = wide_path(root);
        BOOL made = CreateDirectoryW(w, NULL);
        free(w);
        if (made) {
            free(base);
            return root;
        }
        free(root);
        if (GetLastError() != ERROR_ALREADY_EXISTS)
            break;
    }
    win_die("CreateDirectoryW (temp dir)");
}

/* Deletes `dir`'s contents and then `dir`. A link or junction is removed
 * itself, never followed. Read-only files are made writable first. */
static void delete_tree_w(const wchar_t *dir)
{
    size_t n = wcslen(dir);
    wchar_t *pattern = bs_xmalloc((n + 3) * sizeof *pattern);
    swprintf(pattern, n + 3, L"%ls\\*", dir);
    WIN32_FIND_DATAW e;
    HANDLE h = FindFirstFileW(pattern, &e);
    free(pattern);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(e.cFileName, L".") == 0 || wcscmp(e.cFileName, L"..") == 0)
                continue;
            size_t len = n + wcslen(e.cFileName) + 2;
            wchar_t *child = bs_xmalloc(len * sizeof *child);
            swprintf(child, len, L"%ls\\%ls", dir, e.cFileName);
            if (e.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
                SetFileAttributesW(child, e.dwFileAttributes & ~(DWORD)FILE_ATTRIBUTE_READONLY);
            bool is_dir = e.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
            if (is_dir && !(e.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                delete_tree_w(child);
            else if (is_dir)
                RemoveDirectoryW(child);
            else
                DeleteFileW(child);
            free(child);
        } while (FindNextFileW(h, &e));
        FindClose(h);
    }
    RemoveDirectoryW(dir);
}

void cli_os_delete_tree(const char *root)
{
    wchar_t *w = wide_path(root);
    delete_tree_w(w);
    free(w);
}

bool cli_os_mkdir(const char *path)
{
    /* A bare drive ("C:") from cli_mkdirs' walk up the path exists. */
    if (strlen(path) == 2 && path[1] == ':')
        return true;
    wchar_t *w = wide_path(path);
    bool ok = CreateDirectoryW(w, NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
    free(w);
    return ok;
}

FILE *cli_os_fopen(const char *path, const char *mode)
{
    wchar_t *w = wide_path(path);
    wchar_t *wmode = wide(mode);
    FILE *f = _wfopen(w, wmode);
    free(w);
    free(wmode);
    return f;
}

int cli_os_remove(const char *path)
{
    wchar_t *w = wide_path(path);
    int r = _wremove(w);
    free(w);
    return r;
}

int cli_os_rename(const char *from, const char *to)
{
    wchar_t *wf = wide_path(from), *wt = wide_path(to);
    int r = _wrename(wf, wt);
    free(wf);
    free(wt);
    return r;
}

/* Windows has no mode bits: no owner-write bit is the read-only attribute,
 * and that is all. */
void cli_os_chmod(const char *path, unsigned mode)
{
    wchar_t *w = wide_path(path);
    DWORD attrs = GetFileAttributesW(w);
    if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        DWORD want = (mode & 0200) ? attrs & ~(DWORD)FILE_ATTRIBUTE_READONLY : attrs | FILE_ATTRIBUTE_READONLY;
        if (want != attrs)
            SetFileAttributesW(w, want);
    }
    free(w);
}

void cli_os_sleep_ms(int ms) { Sleep((DWORD)ms); }

void cli_os_env_layout(cli_env *env)
{
    env->appdata = bs_path_join(BS_PATH_WINDOWS, env->home, "AppData/Roaming");
    env->localappdata = bs_path_join(BS_PATH_WINDOWS, env->home, "AppData/Local");
    /* bigscreen's folders (core/paths.h): config in APPDATA, data and state
     * in LOCALAPPDATA, the cache under it. The *_home fields name the
     * folders that hold a "bigscreen" one, as on Linux. */
    env->config_home = bs_xstrdup(env->appdata);
    env->data_home = bs_xstrdup(env->localappdata);
    env->state_home = bs_xstrdup(env->localappdata);
    env->cache_home = bs_xstrdup(env->localappdata);
    env->config_path = bs_path_join(BS_PATH_WINDOWS, env->appdata, "bigscreen/config.toml");
    env->log_path = bs_path_join(BS_PATH_WINDOWS, env->localappdata, "bigscreen/bigscreen.log");
    env->cache_dir = bs_path_join(BS_PATH_WINDOWS, env->localappdata, "bigscreen/cache");
    /* Shown whole, with backslashes: Windows never shortens home to "~". */
    char *data = bs_path_join(BS_PATH_WINDOWS, env->localappdata, "bigscreen");
    env->shown_config = bs_path_display(BS_PATH_WINDOWS, env->config_path);
    env->shown_cache = bs_path_display(BS_PATH_WINDOWS, env->cache_dir);
    env->shown_data = bs_path_display(BS_PATH_WINDOWS, data);
    env->shown_state = bs_path_display(BS_PATH_WINDOWS, data);
    free(data);
    /* Windows always has a display (Wine's null driver too), so "no
     * display" is SDL's dummy driver. */
    env->no_display = true;
}

/* NAME=value from our own environment, or NULL if it isn't set. */
static char *pass_through(const char *name)
{
    wchar_t *wname = wide(name);
    DWORD n = GetEnvironmentVariableW(wname, NULL, 0);
    char *var = NULL;
    if (n > 0) {
        wchar_t *buf = bs_xmalloc((size_t)n * sizeof *buf);
        if (GetEnvironmentVariableW(wname, buf, n) < n) {
            char *value = narrow(buf);
            var = bs_xasprintf("%s=%s", name, value);
            free(value);
        }
        free(buf);
    }
    free(wname);
    return var;
}

char **cli_os_base_env(const cli_env *env)
{
    /* What any process needs to start and find its DLLs (PATH holds
     * SDL3.dll's folder under Wine, from WINEPATH), passed through; the
     * user's own folders are replaced by the env's. */
    static const char *const passed[] = {
        "SystemRoot", "SystemDrive", "windir", "PATH", "PATHEXT", "TEMP", "TMP", "ComSpec",
        "NUMBER_OF_PROCESSORS", "PROCESSOR_ARCHITECTURE", "OS", "USERNAME", "USERDOMAIN", "COMPUTERNAME",
    };
    size_t max = sizeof passed / sizeof passed[0] + 4;
    char **out = bs_xcalloc(max, sizeof *out);
    size_t n = 0;
    out[n++] = bs_xasprintf("USERPROFILE=%s", env->home);
    out[n++] = bs_xasprintf("APPDATA=%s", env->appdata);
    out[n++] = bs_xasprintf("LOCALAPPDATA=%s", env->localappdata);
    for (size_t i = 0; i < sizeof passed / sizeof passed[0]; i++) {
        char *var = pass_through(passed[i]);
        if (var)
            out[n++] = var;
    }
    out[n] = NULL;
    return out;
}

char *cli_os_display_path(const char *path) { return bs_path_display(BS_PATH_WINDOWS, path); }

bs_path_style cli_os_path_style(void) { return BS_PATH_WINDOWS; }

/* ---- Processes ------------------------------------------------------------ */

typedef struct capture {
    HANDLE pipe; /* the read end */
    HANDLE thread;
    char *data;
    size_t len, cap;
} capture;

struct cli_os_proc {
    HANDLE process;
    DWORD pid;
    DWORD tid; /* its first thread's */
    bool reaped;
    bool terminated; /* by us: its exit code counts as -1, like a signal */
    capture caps[2]; /* stdout, stderr; pipe NULL when it went to a file */
};

/* Appends `arg` to `cmd` quoted as CommandLineToArgvW (and the CRT) read
 * it back: quotes only when needed; inside quotes, backslashes are
 * literal except before a '"' or the closing quote, where they double. */
static void append_arg(char **cmd, const char *arg)
{
    size_t len = strlen(arg);
    bool plain = len > 0 && !strpbrk(arg, " \t\n\v\"");
    char *buf = bs_xmalloc(len * 2 + 3);
    char *o = buf;
    if (plain) {
        memcpy(o, arg, len);
        o += len;
    } else {
        *o++ = '"';
        for (const char *p = arg;; p++) {
            size_t slashes = 0;
            while (*p == '\\') {
                slashes++;
                p++;
            }
            if (!*p) {
                for (size_t i = 0; i < slashes * 2; i++)
                    *o++ = '\\';
                break;
            }
            if (*p == '"') {
                for (size_t i = 0; i < slashes * 2 + 1; i++)
                    *o++ = '\\';
            } else {
                for (size_t i = 0; i < slashes; i++)
                    *o++ = '\\';
            }
            *o++ = *p;
        }
        *o++ = '"';
    }
    *o = '\0';
    char *joined = bs_xasprintf("%s%s%s", *cmd ? *cmd : "", *cmd ? " " : "", buf);
    free(*cmd);
    free(buf);
    *cmd = joined;
}

static int compare_vars(const void *a, const void *b)
{
    /* The block is sorted by name, ignoring case, as Windows keeps it. */
    return _wcsicmp(*(wchar_t *const *)a, *(wchar_t *const *)b);
}

/* The UTF-16 environment block: NAME=value\0...\0. */
static wchar_t *env_block(char *const *envp)
{
    size_t count = 0;
    while (envp[count])
        count++;
    wchar_t **vars = bs_xcalloc(count + 1, sizeof *vars);
    size_t total = 1;
    for (size_t i = 0; i < count; i++) {
        vars[i] = wide(envp[i]);
        total += wcslen(vars[i]) + 1;
    }
    qsort(vars, count, sizeof *vars, compare_vars);
    wchar_t *block = bs_xmalloc(total * sizeof *block);
    wchar_t *o = block;
    for (size_t i = 0; i < count; i++) {
        size_t n = wcslen(vars[i]) + 1;
        memcpy(o, vars[i], n * sizeof *o);
        o += n;
        free(vars[i]);
    }
    *o = L'\0';
    free(vars);
    return block;
}

/* The child's end of one output: a file it truncates, or a pipe's write
 * end (*read_end set to ours, which the child never inherits). */
static HANDLE output_handle(const char *path, HANDLE *read_end)
{
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof inherit, .bInheritHandle = TRUE};
    *read_end = NULL;
    if (path) {
        wchar_t *w = wide_path(path);
        HANDLE h = CreateFileW(w, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &inherit,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        free(w);
        if (h == INVALID_HANDLE_VALUE)
            win_die(path);
        return h;
    }
    HANDLE r, w;
    if (!CreatePipe(&r, &w, &inherit, 0))
        win_die("CreatePipe");
    SetHandleInformation(r, HANDLE_FLAG_INHERIT, 0);
    *read_end = r;
    return w;
}

/* Every child the harness starts goes into one job that kills it when the
 * test process ends, however it ends (a failed CHECK's exit, a crash, a
 * meson timeout). Without it, a test that dies midway leaves its children
 * running: on the PC a fake_instance_app outlived a failed
 * test_cli_instance_win32 and kept C:\bs-tests locked. Their own
 * children join the job too (no breakaway is allowed). A test that can't
 * have the job stops (exit 99) rather than run children that could
 * outlive it: a warning on a test's stderr is read by no one on the PC.
 *
 * This process goes on the desktop first. Under Wine the desktop is a
 * process, explorer.exe, which the first window starts when none is up,
 * inside that process's job; Wine closes it about a second after the last
 * process on it goes. Started by a child, it joined the job and died with
 * this test, under other tests' windows still on it, and those then hung
 * for good in their next window call (ticket 35). GetDesktopWindow here
 * starts it, if it isn't up, from this process, which is in no job (or,
 * for a test's own copy, from a parent that went on the desktop first),
 * and keeps it up until this process ends. (Started from here it would
 * get this process's stderr, meson's pipe, as Wine hands every process
 * its parent's stderr: meson/cross/wine-wrapper.sh keeps a desktop up for
 * the CLI tests, so it never is.) On Windows the desktop is always up and
 * this changes nothing. */
static HANDLE children_job(void)
{
    static HANDLE job;
    if (job)
        return job;
    GetDesktopWindow();
    job = CreateJobObjectW(NULL, NULL); /* not inheritable */
    if (!job)
        win_die("cli harness: CreateJobObjectW (the kill-on-close job)");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits))
        win_die("cli harness: SetInformationJobObject (kill on close)");
    return job;
}

cli_os_proc *cli_os_spawn(const cli_os_spawn_args *args)
{
    cli_os_proc *p = bs_xcalloc(1, sizeof *p);
    HANDLE out = output_handle(args->out_path, &p->caps[0].pipe);
    HANDLE err = output_handle(args->err_path, &p->caps[1].pipe);
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof inherit, .bInheritHandle = TRUE};
    HANDLE in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, NULL);
    if (in == INVALID_HANDLE_VALUE)
        win_die("NUL");

    /* The child inherits exactly these three handles, whatever else of
     * ours is inheritable at the moment (other tests' threads may be
     * spawning too). */
    HANDLE handles[3] = {in, out, err};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = bs_xmalloc(size);
    if (!InitializeProcThreadAttributeList(attrs, 1, 0, &size) ||
        !UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof handles, NULL, NULL))
        win_die("ProcThreadAttributeList");

    STARTUPINFOEXW si = {.StartupInfo = {.cb = sizeof si}};
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in;
    si.StartupInfo.hStdOutput = out;
    si.StartupInfo.hStdError = err;
    si.lpAttributeList = attrs;

    char *cmd = NULL;
    for (const char *const *a = args->argv; *a; a++)
        append_arg(&cmd, *a);
    wchar_t *wcmd = wide(cmd);
    wchar_t *wbin = wide_path(args->bin);
    wchar_t *block = env_block(args->envp);
    PROCESS_INFORMATION pi;
    BOOL ok = CreateProcessW(wbin, wcmd, NULL, NULL, TRUE,
                             EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW | CREATE_SUSPENDED,
                             block, NULL,
                             &si.StartupInfo, &pi);
    if (!ok)
        win_die(args->bin);
    free(block);
    free(wbin);
    free(wcmd);
    free(cmd);
    DeleteProcThreadAttributeList(attrs);
    free(attrs);
    /* Into the job before it runs a single instruction, so nothing it
     * starts can escape it. */
    if (!AssignProcessToJobObject(children_job(), pi.hProcess)) {
        DWORD error = GetLastError();
        TerminateProcess(pi.hProcess, 99); /* still suspended: it never ran */
        SetLastError(error);
        win_die("cli harness: AssignProcessToJobObject");
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    CloseHandle(in);
    CloseHandle(out);
    CloseHandle(err);
    p->process = pi.hProcess;
    p->pid = pi.dwProcessId;
    p->tid = pi.dwThreadId;
    return p;
}

/* One per pipe, so a child filling one pipe never stalls on the other. */
static DWORD WINAPI reader_main(void *arg)
{
    capture *c = arg;
    for (;;) {
        if (c->cap - c->len < 4097)
            c->data = bs_xrealloc(c->data, c->cap *= 2);
        DWORD n = 0;
        if (!ReadFile(c->pipe, c->data + c->len, (DWORD)(c->cap - c->len - 1), &n, NULL) || n == 0)
            break; /* ERROR_BROKEN_PIPE: the child closed its end */
        c->len += n;
        c->data[c->len] = '\0';
    }
    return 0;
}

void cli_os_proc_read_all(cli_os_proc *p, char **out, char **err)
{
    for (int i = 0; i < 2; i++) {
        capture *c = &p->caps[i];
        c->cap = 8192;
        c->data = bs_xcalloc(1, c->cap);
        if (c->pipe) {
            c->thread = CreateThread(NULL, 0, reader_main, c, 0, NULL);
            if (!c->thread)
                win_die("CreateThread");
        }
    }
    for (int i = 0; i < 2; i++) {
        capture *c = &p->caps[i];
        if (c->thread) {
            WaitForSingleObject(c->thread, INFINITE);
            CloseHandle(c->thread);
            CloseHandle(c->pipe);
            c->thread = c->pipe = NULL;
        }
    }
    *out = p->caps[0].data;
    *err = p->caps[1].data;
    p->caps[0].data = p->caps[1].data = NULL;
}

bool cli_os_proc_wait(cli_os_proc *p, int timeout_ms, int *exit_code)
{
    DWORD got = WaitForSingleObject(p->process, timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms);
    if (got == WAIT_TIMEOUT)
        return false;
    if (got != WAIT_OBJECT_0)
        win_die("WaitForSingleObject");
    DWORD code = 0;
    if (!GetExitCodeProcess(p->process, &code))
        win_die("GetExitCodeProcess");
    p->reaped = true;
    *exit_code = p->terminated ? -1 : (int)code;
    return true;
}

typedef struct close_ctx {
    DWORD pid;
    bool posted;
} close_ctx;

static BOOL CALLBACK close_window(HWND hwnd, LPARAM arg)
{
    close_ctx *c = (close_ctx *)arg;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == c->pid && PostMessageW(hwnd, WM_CLOSE, 0, 0))
        c->posted = true;
    return TRUE;
}

/* WM_CLOSE to its top-level windows, as Alt+F4 or End task would. A
 * process with no window (a CLI command) can't be asked: it is ended, as
 * the console launcher does on Ctrl+C. */
void cli_os_proc_close(cli_os_proc *p)
{
    close_ctx c = {.pid = p->pid};
    EnumWindows(close_window, (LPARAM)&c);
    if (!c.posted)
        cli_os_proc_terminate(p);
}

unsigned long cli_proc_pid(const cli_proc *p) { return cli_proc_os(p)->pid; }

static ULONGLONG thread_cpu_100ns(HANDLE thread)
{
    FILETIME created, exited, kernel, user;
    if (!GetThreadTimes(thread, &created, &exited, &kernel, &user))
        return (ULONGLONG)-1;
    ULARGE_INTEGER k = {.LowPart = kernel.dwLowDateTime, .HighPart = kernel.dwHighDateTime};
    ULARGE_INTEGER u = {.LowPart = user.dwLowDateTime, .HighPart = user.dwHighDateTime};
    return k.QuadPart + u.QuadPart;
}

bool cli_proc_wait_quiet(cli_proc *p, int quiet_ms, int timeout_ms)
{
    HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, cli_proc_os(p)->tid);
    if (!thread)
        return false;
    ULONGLONG start = GetTickCount64(), since = start;
    ULONGLONG last = thread_cpu_100ns(thread);
    bool quiet = false;
    while (last != (ULONGLONG)-1 && GetTickCount64() - start < (ULONGLONG)timeout_ms) {
        Sleep(10);
        ULONGLONG now = thread_cpu_100ns(thread);
        if (now != last) {
            last = now;
            since = GetTickCount64();
        } else if (GetTickCount64() - since >= (ULONGLONG)quiet_ms) {
            quiet = true;
            break;
        }
    }
    CloseHandle(thread);
    return quiet;
}

typedef struct send_ctx {
    DWORD pid;
    UINT msg;
    WPARAM wp;
    LPARAM lp;
    UINT timeout_ms;
    int answered;
    bool all_true;
} send_ctx;

static BOOL CALLBACK send_window(HWND hwnd, LPARAM arg)
{
    send_ctx *c = (send_ctx *)arg;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != c->pid)
        return TRUE;
    DWORD_PTR result = 0;
    if (SendMessageTimeoutW(hwnd, c->msg, c->wp, c->lp, SMTO_NORMAL, c->timeout_ms, &result)) {
        c->answered++;
        c->all_true = c->all_true && result != 0;
    }
    return TRUE;
}

bool cli_proc_send(cli_proc *p, unsigned msg, uintptr_t wparam, intptr_t lparam, int timeout_ms,
                   intptr_t *result)
{
    send_ctx c = {.pid = cli_proc_os(p)->pid,
                  .msg = msg,
                  .wp = wparam,
                  .lp = lparam,
                  .timeout_ms = (UINT)timeout_ms,
                  .all_true = true};
    EnumWindows(send_window, (LPARAM)&c);
    if (result)
        *result = c.answered && c.all_true;
    return c.answered > 0;
}

void cli_os_proc_terminate(cli_os_proc *p)
{
    if (!p->reaped && TerminateProcess(p->process, 1))
        p->terminated = true;
}

void cli_os_proc_free(cli_os_proc *p)
{
    if (!p->reaped) {
        int code;
        cli_os_proc_terminate(p);
        cli_os_proc_wait(p, -1, &code);
    }
    for (int i = 0; i < 2; i++) {
        if (p->caps[i].pipe)
            CloseHandle(p->caps[i].pipe);
        free(p->caps[i].data);
    }
    CloseHandle(p->process);
    free(p);
}

/* ---- Sockets and threads -------------------------------------------------- */

static INIT_ONCE winsock_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK winsock_init(PINIT_ONCE once, void *param, void **ctx)
{
    (void)once;
    (void)param;
    (void)ctx;
    WSADATA data;
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;
}

static void winsock(void)
{
    if (!InitOnceExecuteOnce(&winsock_once, winsock_init, NULL, NULL))
        cli_die("WSAStartup");
}

static struct sockaddr_in loopback(int port)
{
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons((u_short)port)};
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return addr;
}

/* A TCP socket no child process inherits. */
static SOCKET new_socket(void)
{
    winsock();
    return WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_NO_HANDLE_INHERIT);
}

static SOCKET bound_socket(int *port)
{
    SOCKET s = new_socket();
    struct sockaddr_in addr = loopback(0);
    int len = sizeof addr;
    if (s == INVALID_SOCKET || bind(s, (struct sockaddr *)&addr, sizeof addr) != 0 ||
        getsockname(s, (struct sockaddr *)&addr, &len) != 0)
        cli_die("socket");
    *port = ntohs(addr.sin_port);
    return s;
}

cli_sock cli_os_listen(int *port)
{
    SOCKET s = bound_socket(port);
    if (listen(s, 64) != 0)
        cli_die("listen");
    return (cli_sock)s;
}

cli_sock cli_os_accept(cli_sock listener, int timeout_ms)
{
    SOCKET s;
    while ((s = accept((SOCKET)listener, NULL, NULL)) == INVALID_SOCKET)
        if (WSAGetLastError() != WSAECONNRESET && WSAGetLastError() != WSAEINTR)
            return CLI_SOCK_NONE;
    SetHandleInformation((HANDLE)s, HANDLE_FLAG_INHERIT, 0);
    DWORD ms = (DWORD)timeout_ms;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof ms);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&ms, sizeof ms);
    return (cli_sock)s;
}

cli_sock cli_os_connect(int port)
{
    SOCKET s = new_socket();
    if (s == INVALID_SOCKET)
        return CLI_SOCK_NONE;
    struct sockaddr_in addr = loopback(port);
    if (connect(s, (struct sockaddr *)&addr, sizeof addr) != 0) {
        closesocket(s);
        return CLI_SOCK_NONE;
    }
    return (cli_sock)s;
}

long cli_os_recv(cli_sock s, void *buf, long len) { return recv((SOCKET)s, buf, (int)len, 0); }

long cli_os_send(cli_sock s, const void *buf, long len) { return send((SOCKET)s, buf, (int)len, 0); }

void cli_os_shutdown_send(cli_sock s) { shutdown((SOCKET)s, SD_SEND); }

void cli_os_close(cli_sock s) { closesocket((SOCKET)s); }

int cli_os_free_port(void)
{
    int port;
    /* Bound and left open, never listening, for the test's life: a connect
     * is refused, and no other test process can take the port meanwhile. */
    (void)bound_socket(&port);
    return port;
}

struct cli_os_thread {
    HANDLE handle;
    void (*fn)(void *);
    void *arg;
};

static DWORD WINAPI thread_main(void *arg)
{
    cli_os_thread *t = arg;
    t->fn(t->arg);
    return 0;
}

cli_os_thread *cli_os_thread_start(void (*fn)(void *), void *arg)
{
    cli_os_thread *t = bs_xcalloc(1, sizeof *t);
    t->fn = fn;
    t->arg = arg;
    t->handle = CreateThread(NULL, 0, thread_main, t, 0, NULL);
    if (!t->handle)
        win_die("CreateThread");
    return t;
}

void cli_os_thread_join(cli_os_thread *t)
{
    WaitForSingleObject(t->handle, INFINITE);
    CloseHandle(t->handle);
    free(t);
}
