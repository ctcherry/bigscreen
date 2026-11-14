/*
 * `bigscreen.com`, the console launcher (spec, module 11; ADR 0011).
 * bigscreen.exe is a GUI-subsystem exe, so a shortcut or a double-click
 * opens no console. Typed in cmd or PowerShell, `bigscreen` finds this
 * console exe first (PATHEXT lists .COM before .EXE). It runs bigscreen.exe
 * from its own folder with the same command line, copies the app's stdout
 * and stderr to its own, waits, and exits with the app's exit code.
 *
 * The app writes into pipes, not into the console: a GUI process holds no
 * console of its own, and is never sent the console's Ctrl+C. Ctrl+C and
 * Ctrl+Break come here instead: they post WM_CLOSE to the app's visible
 * windows (the app then closes as it does for Alt+F4), or, with no window
 * (a CLI command), end it with TerminateProcess.
 *
 * The app writes UTF-8. Into a console, the launcher writes it, and its
 * own messages, as UTF-16 with WriteConsoleW, which shows it right
 * whatever the console's output code page (on a stock Windows console 437
 * or 850, not UTF-8). It never changes that code page or anything else of
 * the console's (ticket 33; DC-4 used to switch it to UTF-8, and on a real
 * console the first character after the switch came out as a space, ticket
 * 29). Into a pipe or a file the bytes go through untouched, and its own
 * messages go as UTF-8.
 *
 * When stdout and stderr end in the same place (a console, or one file or
 * pipe as with `2>&1`), the two copies take turns in whole lines, so a log
 * line on stderr never cuts a stdout line in two (ticket 34), even when the
 * app stops in the middle of a line (ticket 36).
 *
 * Windows only, Win32 and the CRT only: no core, no SDL.
 */
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

/* As a shell reports a Ctrl+C on Linux (128 + SIGINT). */
#define EXIT_INTERRUPTED 130

/* Set once the app runs; read by the console's event thread. */
static HANDLE volatile app_process;
static DWORD volatile app_pid;
/* A Ctrl+C or Ctrl+Break came before the app ran: it is ended as soon as
 * it does. */
static volatile LONG interrupted;

static bool is_console(HANDLE h)
{
    DWORD mode;
    return h && h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode);
}

/* Writes `len` UTF-16 units to the console `to`. */
static void put_console(HANDLE to, const wchar_t *text, int len)
{
    DWORD written;
    for (int at = 0; at < len; at += (int)written)
        if (!WriteConsoleW(to, text + at, (DWORD)(len - at), &written, NULL) || written == 0)
            return;
}

/* Writes a message to our stderr: as it is into a console, else as UTF-8
 * (there is no app yet whose output it could mix with). */
static void say(const wchar_t *text)
{
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    if (!err || err == INVALID_HANDLE_VALUE)
        return;
    if (is_console(err)) {
        put_console(err, text, (int)wcslen(text));
        return;
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    char *buf = n > 1 ? malloc((size_t)n) : NULL;
    DWORD written;
    if (buf && WideCharToMultiByte(CP_UTF8, 0, text, -1, buf, n, NULL, NULL) == n)
        WriteFile(err, buf, (DWORD)(n - 1), &written, NULL);
    free(buf);
}

/* bigscreen.exe beside this exe: our own path with its extension swapped.
 * NULL if it can't be had. */
static wchar_t *app_path(void)
{
    for (DWORD cap = MAX_PATH;; cap *= 2) {
        wchar_t *path = malloc((cap + 4) * sizeof *path);
        if (!path)
            return NULL;
        DWORD n = GetModuleFileNameW(NULL, path, cap);
        if (n == 0) {
            free(path);
            return NULL;
        }
        if (n < cap) {
            wchar_t *dot = wcsrchr(path, L'.');
            wchar_t *slash = wcsrchr(path, L'\\');
            if (!dot || (slash && dot < slash))
                dot = path + n;
            wcscpy(dot, L".exe");
            return path;
        }
        free(path);
        if (cap >= 32768)
            return NULL;
    }
}

/* ---- Output ------------------------------------------------------------- */

typedef struct relay {
    HANDLE from;  /* our end of the app's pipe */
    HANDLE to;    /* our stdout or stderr (may be NULL: discarded) */
    bool console; /* `to` is a console */
    bool shared;  /* `to` is where the other relay writes too */
    const char *name; /* "out" or "err": the test build's event names */
    HANDLE thread;
} relay;

/* The size of a relay's buffer: the longest line it holds back whole. */
#define RELAY_BUFFER 16384

/* Held by a relay for each write when both write to the same place. */
static CRITICAL_SECTION shared_lock;
/* Under shared_lock: the relay whose last write ended inside a line (a
 * prompt, or a line the app stopped in the middle of for longer than
 * PARTIAL_LINE_WAIT_MS), or NULL. The other relay doesn't write until that
 * line has ended, so it never lands in the middle of it. */
static relay *open_line;
/* Woken when open_line goes back to NULL. */
static CONDITION_VARIABLE line_ended;

/* How long a shared relay holds the start of a line before it writes it
 * anyway: a prompt or a progress line with no newline yet still shows at
 * once to a person (50 ms is well under the ~100 ms that reads as
 * instant), and the rest of a line written in pieces (the app's CRT
 * writes a printf in several writes, microseconds apart) comes long
 * before. */
#define PARTIAL_LINE_WAIT_MS 50

/* Tests only (launcher_race.com, built with RELAY_TEST_EVENTS; never in
 * bigscreen.com): named events, "<prefix>-<out|err>-<milestone>" with the
 * prefix from BIGSCREEN_TEST_RELAY_EVENTS, by which test_cli_launcher_win32
 * puts the two shared relays in the order that once cut a line (Codex
 * R3L-4 and R4B-2, tickets 230 and 239), without timing:
 *
 *   contended  a relay found the shared lock held when it came to take its
 *              turn
 *   turn       a relay has its turn (checked, not written yet). stdout's
 *              first turn with only the start of a line then waits for
 *              stderr to be contended or to have its own turn; stderr's
 *              first turn waits for stdout's start to be written
 *   wrote      stdout has written the start of a line
 *
 * The test events are the test's to create; with none, the hooks do
 * nothing. */
#ifdef RELAY_TEST_EVENTS
static HANDLE test_event(const relay *r, const char *milestone)
{
    wchar_t prefix[128], name[192];
    DWORD n = GetEnvironmentVariableW(L"BIGSCREEN_TEST_RELAY_EVENTS", prefix, 128);
    if (n == 0 || n >= 128)
        return NULL;
    swprintf(name, 192, L"%ls-%hs-%hs", prefix, r->name, milestone);
    return OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, name);
}

static void test_signal(const relay *r, const char *milestone)
{
    HANDLE e = test_event(r, milestone);
    if (e) {
        SetEvent(e);
        CloseHandle(e);
    }
}

/* Waits (30 s at most) for any of the other relay's `n` milestones. */
static void test_wait(const relay *other, const char *const *milestones, int n)
{
    HANDLE e[2] = {0};
    int got = 0;
    for (int i = 0; i < n && i < 2; i++)
        if ((e[got] = test_event(other, milestones[i])) != NULL)
            got++;
    if (got)
        WaitForMultipleObjects((DWORD)got, e, FALSE, 30000);
    for (int i = 0; i < got; i++)
        CloseHandle(e[i]);
}

static void test_turn(relay *r, const unsigned char *buf, DWORD have)
{
    static bool out_done, err_done; /* each relay's thread its own */
    bool out = r->name[0] == 'o';
    const relay out_relay = {.name = "out"}, err_relay = {.name = "err"};
    if (out && !out_done && have && buf[have - 1] != '\n') {
        out_done = true;
        test_signal(r, "turn");
        test_wait(&err_relay, (const char *const[]){"contended", "turn"}, 2);
    } else if (!out && !err_done) {
        err_done = true;
        test_signal(r, "turn");
        test_wait(&out_relay, (const char *const[]){"wrote"}, 1);
    }
}

static void test_enter(relay *r)
{
    if (TryEnterCriticalSection(&shared_lock))
        return;
    test_signal(r, "contended");
    EnterCriticalSection(&shared_lock);
}

static void test_wrote(relay *r, const unsigned char *buf, DWORD n)
{
    if (r->name[0] == 'o' && buf[n - 1] != '\n')
        test_signal(r, "wrote");
}
#else
#define test_turn(r, buf, have) ((void)0)
#define test_enter(r) EnterCriticalSection(&shared_lock)
#define test_wrote(r, buf, n) ((void)0)
#endif

/* Whether `a` and `b` are the same console, file or pipe: both consoles
 * (a process has one), or one object behind two handles (`2>&1`). */
static bool same_place(HANDLE a, HANDLE b)
{
    if (!a || a == INVALID_HANDLE_VALUE || !b || b == INVALID_HANDLE_VALUE)
        return false;
    if (a == b || (is_console(a) && is_console(b)))
        return true;
    /* Windows 10 1607 and later; looked up so the exe still loads before. */
    typedef BOOL(WINAPI * compare_fn)(HANDLE, HANDLE);
    compare_fn compare =
        (compare_fn)(void (*)(void))GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "CompareObjectHandles");
    return compare && compare(a, b);
}

/* Writes `n` bytes of whole UTF-8 characters to `to`: as UTF-16 with
 * WriteConsoleW when it is a console (bytes that aren't UTF-8 show as
 * U+FFFD), else the bytes as they are. */
static void put(HANDLE to, bool console, const unsigned char *buf, DWORD n)
{
    if (!console) {
        DWORD written;
        WriteFile(to, buf, n, &written, NULL);
        return;
    }
    wchar_t wide[RELAY_BUFFER]; /* never more UTF-16 units than bytes */
    int len = MultiByteToWideChar(CP_UTF8, 0, (const char *)buf, (int)n, wide, (int)(sizeof wide / sizeof *wide));
    put_console(to, wide, len);
}

/* How many of the `n` bytes at `buf` end on a whole UTF-8 character: all
 * of them, less a lead byte and its continuation bytes at the end when
 * the rest of that character hasn't come yet. */
static DWORD whole_utf8(const unsigned char *buf, DWORD n)
{
    for (DWORD k = 1; k <= 3 && k <= n; k++) {
        unsigned char b = buf[n - k];
        if ((b & 0xC0) == 0x80)
            continue; /* a continuation byte: look further back */
        DWORD len = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1;
        return k < len ? n - k : n;
    }
    return n;
}

/* How many of the `n` bytes at `buf` end a line: up to and with the last
 * newline; 0 if there is none. */
static DWORD whole_lines(const unsigned char *buf, DWORD n)
{
    while (n > 0 && buf[n - 1] != '\n')
        n--;
    return n;
}

/* Not shared: writes `n` bytes. */
static void relay_put(relay *r, const unsigned char *buf, DWORD n)
{
    if (!r->to || r->to == INVALID_HANDLE_VALUE || n == 0)
        return;
    put(r->to, r->console, buf, n);
}

/* Shared, under shared_lock (take_turn): writes `n` bytes and notes
 * whether they left a line open. */
static void put_shared(relay *r, const unsigned char *buf, DWORD n)
{
    if (n == 0)
        return;
    put(r->to, r->console, buf, n);
    test_wrote(r, buf, n);
    if (buf[n - 1] != '\n')
        open_line = r;
    else if (open_line) {
        open_line = NULL;
        WakeAllConditionVariable(&line_ended);
    }
}

/* Shared, with something to write: takes shared_lock, and while the other
 * relay's line is open, waits for it to end, reading on from the app's
 * pipe into `buf` (holding `*have` bytes) meanwhile, so the app never
 * waits on its writes here. Stops waiting when the buffer is full (then the
 * bytes go out anyway: the other line could be waiting on this stream to
 * go on). Returns with the lock still held: the caller writes with
 * put_shared and then leaves it, so the other relay can't take its turn
 * between this check and that write and land in the middle of the line
 * (Codex R3L-4, ticket 230). */
static void take_turn(relay *r, unsigned char *buf, DWORD *have)
{
    bool pipe_open = true;
    test_enter(r);
    while (open_line && open_line != r && *have < RELAY_BUFFER) {
        /* The wake-up is the line's end; the 10 ms steps only serve the
         * pipe in between. */
        SleepConditionVariableCS(&line_ended, &shared_lock, 10);
        DWORD avail = 0;
        if (pipe_open && !PeekNamedPipe(r->from, NULL, 0, NULL, &avail, NULL))
            pipe_open = false; /* ended: the next read says so */
        DWORD got = 0;
        if (avail && ReadFile(r->from, buf + *have, RELAY_BUFFER - *have, &got, NULL))
            *have += got;
    }
    test_turn(r, buf, *have);
}

/* What the app's pipe has within a wait: something to read, nothing yet,
 * or its end (everything in it read, and the app's end closed). */
typedef enum pipe_news { PIPE_MORE, PIPE_QUIET, PIPE_ENDED } pipe_news;

/* Whether the app's pipe has something to read within `ms`, or has
 * ended. */
static pipe_news more_within(HANDLE pipe, DWORD ms)
{
    DWORD start = GetTickCount();
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(pipe, NULL, 0, NULL, &avail, NULL))
            return PIPE_ENDED;
        if (avail)
            return PIPE_MORE;
        if (GetTickCount() - start >= ms)
            return PIPE_QUIET;
        Sleep(1);
    }
}

/* Copies one pipe to one of our outputs until the app closes it. Bytes go
 * through untouched (UTF-8 stays UTF-8), but never with a character cut
 * in two across writes: a read ends wherever the pipe had got to, often
 * inside a character (the app's CRT writes a line in pieces), and a
 * console shows each half of a character written apart as a "?". The
 * tail of a cut character waits for the next read; at the end of the
 * pipe whatever is left goes out as it is. Into a console, as UTF-16
 * (put).
 *
 * Shared with the other relay (same console, file or pipe): whole lines
 * only, each write under the lock, so the two streams alternate line by
 * line. The start of a line waits for its end up to PARTIAL_LINE_WAIT_MS
 * while the pipe stays quiet, then goes out (a prompt, a progress line);
 * a line longer than the buffer goes out in whole characters. Once a
 * line's start has gone out, the other relay writes nothing until that
 * line has ended (take_turn): an app held up in the middle of a
 * line (a busy PC) gets its line whole, with the other stream's lines
 * after it. Not shared (separate files or pipes): every read goes out at
 * once, as before. */
static DWORD WINAPI relay_main(void *arg)
{
    relay *r = arg;
    unsigned char buf[RELAY_BUFFER];
    DWORD kept = 0, held_since = 0; /* when the kept start of a line came */
    for (;;) {
        DWORD got = 0;
        bool timed_out = false; /* the kept start of a line goes out now */
        if (r->shared && kept) {
            /* The pipe's end is seen here, not by ReadFile: a kept tail
             * that is only the start of a character never goes out on a
             * timeout (whole_utf8), so without this the loop would wait
             * for the rest of it for ever (Codex R3L-2, ticket 199). */
            DWORD held = GetTickCount() - held_since;
            pipe_news news = held >= PARTIAL_LINE_WAIT_MS ? PIPE_QUIET
                                                          : more_within(r->from, PARTIAL_LINE_WAIT_MS - held);
            if (news == PIPE_ENDED)
                break;
            timed_out = news == PIPE_QUIET;
        }
        if (!timed_out) {
            if (!ReadFile(r->from, buf + kept, sizeof buf - kept, &got, NULL) || got == 0)
                break;
            if (!kept)
                held_since = GetTickCount();
        }
        DWORD have = kept + got, out = 0;
        if (!r->shared) {
            out = whole_utf8(buf, have);
            relay_put(r, buf, out);
        } else if (timed_out || have == sizeof buf || whole_lines(buf, have)) {
            take_turn(r, buf, &have);
            out = whole_lines(buf, have);
            if (!out && (timed_out || have == sizeof buf))
                out = whole_utf8(buf, have);
            put_shared(r, buf, out);
            LeaveCriticalSection(&shared_lock);
        }
        if (timed_out || (out && out < have))
            held_since = GetTickCount(); /* a new line has started */
        kept = have - out;
        memmove(buf, buf + out, kept);
    }
    if (!r->shared) {
        relay_put(r, buf, kept);
        return 0;
    }
    if (kept)
        take_turn(r, buf, &kept);
    else
        EnterCriticalSection(&shared_lock);
    put_shared(r, buf, kept);
    /* The pipe has ended: a line this relay left open is over. */
    if (open_line == r) {
        open_line = NULL;
        WakeAllConditionVariable(&line_ended);
    }
    LeaveCriticalSection(&shared_lock);
    return 0;
}

/* ---- Ctrl+C ------------------------------------------------------------- */

typedef struct close_ctx {
    DWORD pid;
    bool posted;
} close_ctx;

static BOOL CALLBACK close_window(HWND hwnd, LPARAM arg)
{
    close_ctx *c = (close_ctx *)arg;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == c->pid && IsWindowVisible(hwnd) && PostMessageW(hwnd, WM_CLOSE, 0, 0))
        c->posted = true;
    return TRUE;
}

/* Runs on a thread of its own that Windows starts for the event. TRUE:
 * handled, so this launcher stays and keeps waiting for the app's exit.
 * The console closing, a log off or a shut down end the launcher here
 * (FALSE: Windows's default). Installed first thing, so a Ctrl+C that
 * comes before the app runs is ours too, not Windows's default (which
 * would end the launcher and leave the app running on its own): the app
 * has no window yet, so it is ended as soon as it runs. */
static BOOL WINAPI on_console_event(DWORD event)
{
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT)
        return FALSE;
    InterlockedExchange(&interrupted, 1);
    HANDLE app = app_process;
    if (!app)
        return TRUE;
    close_ctx c = {.pid = app_pid};
    EnumWindows(close_window, (LPARAM)&c);
    if (!c.posted)
        TerminateProcess(app, EXIT_INTERRUPTED);
    return TRUE;
}

/* ---- Main --------------------------------------------------------------- */

static int run(void)
{
    wchar_t *exe = app_path();
    if (!exe) {
        say(L"bigscreen: couldn't find its own folder.\n");
        return 1;
    }

    /* The app's stdout and stderr are pipes we read; its stdin is the null
     * device. It inherits exactly these three handles. */
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof inherit, .bInheritHandle = TRUE};
    relay relays[2] = {{.to = GetStdHandle(STD_OUTPUT_HANDLE), .name = "out"},
                       {.to = GetStdHandle(STD_ERROR_HANDLE), .name = "err"}};
    HANDLE child_ends[2];
    for (int i = 0; i < 2; i++) {
        if (!CreatePipe(&relays[i].from, &child_ends[i], &inherit, 0)) {
            say(L"bigscreen: couldn't make a pipe for its output.\n");
            return 1;
        }
        SetHandleInformation(relays[i].from, HANDLE_FLAG_INHERIT, 0);
    }
    HANDLE in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, NULL);
    if (in == INVALID_HANDLE_VALUE) {
        say(L"bigscreen: couldn't open the null device.\n");
        return 1;
    }

    HANDLE handles[3] = {in, child_ends[0], child_ends[1]};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = malloc(size);
    if (!attrs || !InitializeProcThreadAttributeList(attrs, 1, 0, &size) ||
        !UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof handles, NULL, NULL)) {
        say(L"bigscreen: couldn't set up the app's handles.\n");
        return 1;
    }
    STARTUPINFOEXW si = {.StartupInfo = {.cb = sizeof si}};
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in;
    si.StartupInfo.hStdOutput = child_ends[0];
    si.StartupInfo.hStdError = child_ends[1];
    si.lpAttributeList = attrs;

    /* Our command line as typed, UTF-16 and untouched, so the app parses
     * the same arguments we were given (its argv[0] is whatever was
     * typed; the app finds its folder from its own module path). */
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, GetCommandLineW(), NULL, NULL, TRUE, EXTENDED_STARTUPINFO_PRESENT, NULL, NULL,
                        &si.StartupInfo, &pi)) {
        DWORD err = GetLastError();
        size_t cap = wcslen(exe) + 64;
        wchar_t *msg = malloc(cap * sizeof *msg);
        if (msg) {
            swprintf(msg, cap, L"bigscreen: couldn't start %ls (Windows error %lu).\n", exe, (unsigned long)err);
            say(msg);
            free(msg);
        }
        return 1;
    }
    DeleteProcThreadAttributeList(attrs);
    free(attrs);
    free(exe);
    CloseHandle(pi.hThread);
    CloseHandle(in);
    CloseHandle(child_ends[0]);
    CloseHandle(child_ends[1]);
    app_pid = pi.dwProcessId;
    app_process = pi.hProcess;
    /* After app_process is set (the exchange is a full barrier): a Ctrl+C
     * before it is seen here, one after it by the handler. */
    if (InterlockedCompareExchange(&interrupted, 0, 0))
        TerminateProcess(app_process, EXIT_INTERRUPTED);

    InitializeCriticalSection(&shared_lock);
    InitializeConditionVariable(&line_ended);
    bool shared = same_place(relays[0].to, relays[1].to);
    for (int i = 0; i < 2; i++) {
        relays[i].console = is_console(relays[i].to);
        relays[i].shared = shared;
    }
    for (int i = 0; i < 2; i++) {
        relays[i].thread = CreateThread(NULL, 0, relay_main, &relays[i], 0, NULL);
        if (!relays[i].thread) {
            say(L"bigscreen: couldn't start a thread for its output.\n");
            TerminateProcess(app_process, 1);
            return 1;
        }
    }

    WaitForSingleObject(app_process, INFINITE);
    /* The pipes end when the app (and anything it passed them to) has
     * gone; whatever it wrote last is still on its way here. */
    for (int i = 0; i < 2; i++) {
        WaitForSingleObject(relays[i].thread, INFINITE);
        CloseHandle(relays[i].thread);
        CloseHandle(relays[i].from);
    }

    DWORD code = 1;
    GetExitCodeProcess(app_process, &code);
    CloseHandle(app_process);
    return (int)code;
}

int wmain(void)
{
    SetConsoleCtrlHandler(on_console_event, TRUE);
    return run();
}
