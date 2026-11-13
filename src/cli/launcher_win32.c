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
 * The app writes UTF-8. Into a console, the launcher writes it as UTF-16
 * with WriteConsoleW, which shows it right whatever the console's output
 * code page (on a stock Windows console 437 or 850, not UTF-8). WriteFile
 * of the UTF-8 bytes depends on that code page, and on a real console the
 * first character after the switch to UTF-8 came out as a space (ticket
 * 29). The launcher still sets the output code page to UTF-8 while it runs,
 * for its own messages, and puts the old one back before it exits, Ctrl+C
 * included (DC-4). Into a pipe or a file the bytes go through untouched.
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

/* The console's output code page before ours; 0 when we didn't change it.
 * Put back once, by whichever of main and the console's event thread
 * gets there first. */
static volatile LONG old_output_cp;

/* In a console (stdout or stderr is one), its output code page becomes
 * UTF-8 for as long as we run. */
static void console_utf8(void)
{
    DWORD mode;
    if (!GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode) &&
        !GetConsoleMode(GetStdHandle(STD_ERROR_HANDLE), &mode))
        return;
    UINT cp = GetConsoleOutputCP();
    if (cp && cp != CP_UTF8 && SetConsoleOutputCP(CP_UTF8))
        InterlockedExchange(&old_output_cp, (LONG)cp);
}

static void console_restore(void)
{
    UINT cp = (UINT)InterlockedExchange(&old_output_cp, 0);
    if (cp)
        SetConsoleOutputCP(cp);
}

/* Writes a message to our stderr (UTF-16 to UTF-8; there is no app yet
 * whose output it could mix with). */
static void say(const wchar_t *text)
{
    char buf[1024];
    int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, buf, sizeof buf, NULL, NULL);
    DWORD written;
    if (n > 1)
        WriteFile(GetStdHandle(STD_ERROR_HANDLE), buf, (DWORD)(n - 1), &written, NULL);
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
    HANDLE from; /* our end of the app's pipe */
    HANDLE to;   /* our stdout or stderr (may be NULL: discarded) */
    HANDLE thread;
} relay;

/* Writes `n` bytes of whole UTF-8 characters to `to`: as UTF-16 with
 * WriteConsoleW when it is a console (bytes that aren't UTF-8 show as
 * U+FFFD), else the bytes as they are. */
static void put(HANDLE to, bool console, const unsigned char *buf, DWORD n)
{
    DWORD written;
    if (!console) {
        WriteFile(to, buf, n, &written, NULL);
        return;
    }
    wchar_t wide[4096 + 3]; /* never more UTF-16 units than bytes */
    int len = MultiByteToWideChar(CP_UTF8, 0, (const char *)buf, (int)n, wide, (int)(sizeof wide / sizeof *wide));
    for (int at = 0; at < len; at += (int)written)
        if (!WriteConsoleW(to, wide + at, (DWORD)(len - at), &written, NULL) || written == 0)
            return;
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

/* Copies one pipe to one of our outputs until the app closes it. Bytes go
 * through untouched (UTF-8 stays UTF-8), but never with a character cut
 * in two across writes: a read ends wherever the pipe had got to, often
 * inside a character (the app's CRT writes a line in pieces), and a
 * console shows each half of a character written apart as a "?". The
 * tail of a cut character waits for the next read; at the end of the
 * pipe whatever is left goes out as it is. Into a console, as UTF-16
 * (put). */
static DWORD WINAPI relay_main(void *arg)
{
    relay *r = arg;
    unsigned char buf[4096 + 3];
    DWORD kept = 0, got, mode;
    bool out = r->to && r->to != INVALID_HANDLE_VALUE;
    bool console = out && GetConsoleMode(r->to, &mode);
    while (ReadFile(r->from, buf + kept, sizeof buf - kept, &got, NULL) && got > 0) {
        DWORD have = kept + got, whole = whole_utf8(buf, have);
        if (out && whole)
            put(r->to, console, buf, whole);
        kept = have - whole;
        memmove(buf, buf + whole, kept);
    }
    if (out && kept)
        put(r->to, console, buf, kept);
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
 * handled, so this launcher stays and keeps waiting for the app's exit
 * (and puts the code page back as it ends). The console closing, a log off
 * or a shut down end the launcher here: the code page goes back first.
 * Installed first thing, so a Ctrl+C that comes before the app runs is
 * ours too, not Windows's default (which would end the launcher with the
 * code page still UTF-8, and leave the app running on its own): the app
 * has no window yet, so it is ended as soon as it runs. */
static BOOL WINAPI on_console_event(DWORD event)
{
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) {
        console_restore();
        return FALSE;
    }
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
    relay relays[2] = {{.to = GetStdHandle(STD_OUTPUT_HANDLE)}, {.to = GetStdHandle(STD_ERROR_HANDLE)}};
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
        wchar_t msg[64];
        say(L"bigscreen: couldn't start ");
        say(exe);
        swprintf(msg, sizeof msg / sizeof *msg, L" (Windows error %lu).\n", (unsigned long)err);
        say(msg);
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
    console_utf8();
    int code = run();
    console_restore();
    return code;
}
