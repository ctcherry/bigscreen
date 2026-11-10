/*
 * The single-instance primitives on Windows; see instance_os.h, ADR 0011
 * and its amendment (one bigscreen per data folder).
 *
 *   - The lock is the named mutex Local\bigscreen-<SID>-<key>, judged by
 *     whether it already exists (ERROR_ALREADY_EXISTS), not by who owns
 *     it. The handle is closed to let go, or by Windows when the process
 *     ends, a crash or TerminateProcess included.
 *   - <key> is 16 hex digits of a 64-bit FNV-1a hash of the data folder
 *     (%LOCALAPPDATA%\bigscreen, from the same lookup the app uses), made
 *     absolute, case-folded, '/'-separated and without a trailing '/'. So
 *     each data folder has its own bigscreen, and tests are kept apart by
 *     their own LOCALAPPDATA.
 *   - A second launch finds the app's window by its class, bigscreen-<key>
 *     (instance_win32.h), grants it the foreground (AllowSetForegroundWindow,
 *     the counterpart of the xdg-activation token, so the token is always
 *     ""), and sends it the registered message bigscreen-raise with
 *     SendMessageTimeoutW. A subclass of the window answers it. There is
 *     no pipe and no listener thread.
 *   - The same subclass never blocks the session's end and runs the
 *     session-end hook on WM_ENDSESSION (instance_win32.h).
 */
#include "platform/instance_os.h"
#include "platform/instance_win32.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <windows.h>
#include <commctrl.h>
#include <sddl.h>

#include "compat.h"
#include "core/paths.h"
#include "core/util.h"
#include "osfile/osfile.h"
#include "osfile/osfile_win32.h"
#include "platform/platform.h"

#define RAISE_ANSWER ((LRESULT)0x62737261) /* "bsra": a bigscreen took the request */
#define SUBCLASS_ID 0x62737261u

/* Who this instance is, worked out once. */
static struct {
    bool done;
    bool ok;
    char why[256];          /* when !ok: why there's no lock */
    char class_name[40];    /* bigscreen-<key> */
    wchar_t wclass[40];
    wchar_t mutex_name[256]; /* Local\bigscreen-<SID>-<key> */
    char endpoint[96];      /* for the log */
    char *log_file;         /* may be NULL */
} id;

static HANDLE mutex;
static UINT raise_msg;

/* The listener: the callback, and the window it is hooked into. */
static struct {
    bool on;
    void (*cb)(const char *token);
    HWND window;
    bool subclassed;
} listener;

/* The session-end hook (bs_instance_win32_on_session_end). */
static struct {
    void (*hook)(void *ctx);
    void *ctx;
} session_end;

static wchar_t *wide(const char *text)
{
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0);
    if (n <= 0)
        return NULL;
    wchar_t *out = bs_xmalloc((size_t)n * sizeof *out);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, out, n);
    return out;
}

/* The current user's SID as S-1-5-..., or NULL. */
static char *user_sid(void)
{
    HANDLE token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return NULL;
    char *out = NULL;
    DWORD n = 0;
    GetTokenInformation(token, TokenUser, NULL, 0, &n);
    TOKEN_USER *user = n ? malloc(n) : NULL;
    LPWSTR text = NULL;
    if (user && GetTokenInformation(token, TokenUser, user, n, &n) && ConvertSidToStringSidW(user->User.Sid, &text)) {
        out = bs_win32_utf8(text);
        LocalFree(text);
    }
    free(user);
    CloseHandle(token);
    return out;
}

/* The data folder's key: 16 hex digits of the FNV-1a hash of its
 * normalised spelling. false if it can't be spelled. */
static bool folder_key(const char *folder, char key[17])
{
    wchar_t *w = wide(folder);
    if (!w)
        return false;
    for (wchar_t *c = w; *c; c++)
        if (*c == L'/')
            *c = L'\\';
    DWORD n = GetFullPathNameW(w, 0, NULL, NULL);
    wchar_t *full = n ? bs_xmalloc(((size_t)n + 1) * sizeof *full) : NULL;
    DWORD len = full ? GetFullPathNameW(w, n + 1, full, NULL) : 0;
    free(w);
    if (!len || len > n) {
        free(full);
        return false;
    }
    CharLowerBuffW(full, len);
    for (DWORD i = 0; i < len; i++)
        if (full[i] == L'\\')
            full[i] = L'/';
    while (len > 1 && full[len - 1] == L'/')
        full[--len] = L'\0';
    char *spelled = bs_win32_utf8(full);
    free(full);
    if (!spelled)
        return false;
    uint64_t h = 14695981039346656037ull;
    for (const unsigned char *p = (const unsigned char *)spelled; *p; p++)
        h = (h ^ *p) * 1099511628211ull;
    free(spelled);
    snprintf(key, 17, "%016llx", (unsigned long long)h);
    return true;
}

static bool identity(void)
{
    if (id.done)
        return id.ok;
    id.done = true;
    bs_paths paths;
    if (!bs_host_paths(&paths)) {
        snprintf(id.why, sizeof id.why, "there's no LOCALAPPDATA folder to name this bigscreen by");
        return false;
    }
    id.log_file = bs_xstrdup(paths.log_file);
    char key[17];
    bool keyed = folder_key(paths.dirs.data, key);
    bs_paths_free(&paths);
    if (!keyed) {
        snprintf(id.why, sizeof id.why, "the data folder's path can't be read");
        return false;
    }
    char *sid = user_sid();
    if (!sid) {
        snprintf(id.why, sizeof id.why, "the current user's SID can't be read (Windows error %lu)", GetLastError());
        return false;
    }
    snprintf(id.class_name, sizeof id.class_name, "bigscreen-%s", key);
    snprintf(id.endpoint, sizeof id.endpoint, "its window (class %s)", id.class_name);
    char *name = bs_xasprintf("Local\\bigscreen-%s-%s", sid, key);
    free(sid);
    wchar_t *wname = wide(name), *wclass = wide(id.class_name);
    free(name);
    id.ok = wname && wclass && wcslen(wname) < sizeof id.mutex_name / sizeof id.mutex_name[0];
    if (id.ok) {
        wcscpy(id.mutex_name, wname);
        wcscpy(id.wclass, wclass);
    } else {
        snprintf(id.why, sizeof id.why, "the single-instance mutex can't be named");
    }
    free(wname);
    free(wclass);
    return id.ok;
}

static UINT raise_message(void)
{
    if (!raise_msg)
        raise_msg = RegisterWindowMessageW(L"bigscreen-raise");
    return raise_msg;
}

bool bs_instance_win32_window_class(char *out, size_t size)
{
    if (!identity())
        return false;
    snprintf(out, size, "%s", id.class_name);
    return true;
}

bs_instance_lock bs_instance_os_lock_try(char *note, size_t size)
{
    note[0] = '\0';
    if (!identity()) {
        snprintf(note, size, "%s", id.why);
        return BS_INSTANCE_LOCK_UNAVAILABLE;
    }
    if (mutex)
        return BS_INSTANCE_LOCK_ACQUIRED;
    /* Not inheritable: no child of the app should keep it alive. */
    HANDLE h = CreateMutexW(NULL, FALSE, id.mutex_name);
    DWORD err = GetLastError();
    if (h && err == ERROR_ALREADY_EXISTS) {
        CloseHandle(h);
        return BS_INSTANCE_LOCK_HELD;
    }
    if (!h && err == ERROR_ACCESS_DENIED)
        return BS_INSTANCE_LOCK_HELD; /* it exists, made by someone we can't open it as */
    if (!h) {
        snprintf(note, size, "can't make the single-instance mutex (Windows error %lu)", err);
        return BS_INSTANCE_LOCK_UNAVAILABLE;
    }
    mutex = h;
    return BS_INSTANCE_LOCK_ACQUIRED;
}

void bs_instance_os_lock_release(void)
{
    if (mutex)
        CloseHandle(mutex);
    mutex = NULL;
}

const char *bs_instance_os_raise_endpoint(void) { return id.endpoint; }

/* Every top-level window of the class is asked in turn (a closing app's
 * window may still be there, no longer listening); the first that answers
 * as bigscreen wins. */
bs_instance_raise bs_instance_os_raise_send(int timeout_ms)
{
    if (!identity())
        return BS_INSTANCE_RAISE_NO_ANSWER;
    UINT msg = raise_message();
    bool unconfirmed = false;
    for (HWND w = NULL; msg && (w = FindWindowExW(NULL, w, id.wclass, NULL));) {
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (!pid || pid == GetCurrentProcessId())
            continue;
        AllowSetForegroundWindow(pid);
        DWORD_PTR result = 0;
        if (SendMessageTimeoutW(w, msg, 0, 0, SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, (UINT)timeout_ms, &result)) {
            if ((LRESULT)result == RAISE_ANSWER)
                return BS_INSTANCE_RAISE_ANSWERED;
        } else if (IsWindow(w)) {
            unconfirmed = true; /* busy or hung, but there */
        }
    }
    return unconfirmed ? BS_INSTANCE_RAISE_UNCONFIRMED : BS_INSTANCE_RAISE_NO_ANSWER;
}

void bs_instance_os_raise_endpoint_remove(void)
{
    /* nothing on disk: the mutex goes with its handle */
}

static void rehook(void);

/* Log off or shut down: never blocks it, and does what must be done
 * before the process may be ended (instance_win32.h). The hook runs once. */
static LRESULT end_session(UINT msg, WPARAM wp)
{
    if (msg == WM_QUERYENDSESSION)
        return TRUE;
    void (*hook)(void *ctx) = session_end.hook;
    if (wp && hook) {
        session_end.hook = NULL;
        hook(session_end.ctx);
        rehook();
    }
    return 0;
}

static LRESULT CALLBACK subclass_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR sub, DWORD_PTR data)
{
    (void)data;
    if (msg == raise_msg && msg && listener.on) {
        if (listener.cb)
            listener.cb("");
        return RAISE_ANSWER;
    }
    if (msg == WM_QUERYENDSESSION || msg == WM_ENDSESSION)
        return end_session(msg, wp);
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, subclass_proc, sub);
        listener.subclassed = false;
        listener.window = NULL;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

/* The window is subclassed while there is a window and something to take:
 * raise requests while listening, or the session's end. */
static void rehook(void)
{
    bool wanted = listener.window && (listener.on || session_end.hook);
    if (wanted && !listener.subclassed)
        listener.subclassed = SetWindowSubclass(listener.window, subclass_proc, SUBCLASS_ID, 0);
    else if (!wanted && listener.subclassed) {
        if (listener.window)
            RemoveWindowSubclass(listener.window, subclass_proc, SUBCLASS_ID);
        listener.subclassed = false;
    }
}

void bs_instance_win32_set_window(void *hwnd)
{
    if (hwnd != listener.window && listener.subclassed)
        RemoveWindowSubclass(listener.window, subclass_proc, SUBCLASS_ID); /* off the old one */
    if (hwnd != listener.window)
        listener.subclassed = false;
    listener.window = hwnd;
    rehook();
}

void bs_instance_win32_on_session_end(void (*hook)(void *ctx), void *ctx)
{
    session_end.hook = hook;
    session_end.ctx = ctx;
    rehook();
}

/* Ready as soon as the lock is held; requests reach the callback once the
 * window is handed over (bs_instance_win32_set_window). Until then a
 * second launch finds no window and waits, as for a closing app. */
bool bs_instance_os_raise_listen_start(void (*cb)(const char *token))
{
    if (!mutex || !raise_message())
        return false;
    listener.cb = cb;
    listener.on = true;
    rehook();
    return true;
}

void bs_instance_os_raise_listen_stop(void)
{
    listener.on = false;
    listener.cb = NULL;
    rehook(); /* the subclass stays only for a session-end hook */
}

/* One line to stderr and, if its folder exists, the log, as log_sink.c. */
void bs_instance_os_say(const char *level, const char *msg)
{
    char stamp[32];
    struct timespec ts;
    if (!timespec_get(&ts, TIME_UTC))
        ts = (struct timespec){.tv_sec = time(NULL)};
    time_t now = ts.tv_sec;
    struct tm tm;
    if (bs_localtime_r(&now, &tm)) {
        size_t n = strftime(stamp, sizeof stamp, "%Y-%m-%dT%H:%M:%S", &tm);
        snprintf(stamp + n, sizeof stamp - n, ".%03ld", ts.tv_nsec / 1000000);
    } else
        snprintf(stamp, sizeof stamp, "-");
    fprintf(stderr, "%s %-5s supervisor: %s\n", stamp, level, msg);
    identity();
    FILE *f = id.log_file ? bs_osfile_open_append(id.log_file) : NULL;
    if (f) {
        fprintf(f, "%s %-5s supervisor: %s\n", stamp, level, msg);
        fclose(f);
    }
}

void bs_instance_os_sleep_ms(int ms) { Sleep((DWORD)ms); }
