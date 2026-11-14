/*
 * crash.exe [--assert | --sdl-assert | --abort] <pid> (Windows only): makes
 * a running process go down for real, for the hardware checklist's crash
 * checks (W9, W9a). The product has no crash knob; this tool ships in the
 * test zip only, never in the product zip (packaging/windows/build-zip.sh).
 *
 *   (no option)    starts a thread in the target at address 0, so the
 *                  target takes an access violation and goes down through
 *                  its own unhandled-exception path and WER. A target
 *                  built with Control Flow Guard (bigscreen.exe is) ends
 *                  sooner on real Windows: ntdll finds address 0 isn't a
 *                  valid thread start and fast-fails it, 0xC0000409, so
 *                  no exception handler runs. Wine has no CFG: 0xC0000005.
 *   --assert       a thread in the target calls the UCRT's _wassert, as a
 *                  failed assert() in bigscreen or libmpv-2.dll does (both
 *                  share the exe's UCRT). In a GUI exe left at the CRT's
 *                  defaults that shows an "Assertion failed!" message box
 *                  (DC-3).
 *   --sdl-assert   a thread in the target calls SDL_ReportAssertion, as a
 *                  failed SDL_assert does; SDL's default is a message box.
 *   --abort        a thread in the target calls the UCRT's abort().
 *
 * The functions are found in the target's own modules (ucrtbase.dll,
 * SDL3.dll): the same DLL loaded here gives the function's offset. The
 * calls with arguments go through a few bytes of x64 code written into
 * the target with their strings.
 *
 * Under Wine the target makes the thread itself, in a signal handler on its
 * first thread; if that thread is inside malloc just then (bigscreen
 * drawing a frame) the target hangs for good and this tool gives up at
 * "starting the thread". So start it once the target is idle: its loop
 * asleep in its wait (ticket 223). Windows makes the thread in the kernel.
 *
 * Exits 0 once the thread is started, 1 if it can't be, 2 on bad usage,
 * 3 if starting it takes longer than STEP_MS (it names the step it was on,
 * so a test under load fails with the reason instead of being killed).
 * Then it says how the target ended, or that it is still running (a
 * dialog may be holding it). Each step is printed with its time.
 *
 * For its own test only: CRASH_STEP_MS shortens STEP_MS, and
 * CRASH_STALL_AT=<step> sleeps at the step whose name starts so, as a
 * stall under load would.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include <tlhelp32.h>

/* How long to wait for the target to end before saying it hasn't. */
#define WAIT_MS 10000
/* How long finding the function and starting the thread may take. */
#define STEP_MS 8000

static ULONGLONG t_start;
static int step_ms = STEP_MS;
static const char *volatile step = "starting";
static volatile LONG started; /* the thread is started: the watchdog stands down */

static void say(const char *what)
{
    step = what;
    printf("crash: %6llu ms: %s\n", (unsigned long long)(GetTickCount64() - t_start), what);
    fflush(stdout);
    const char *stall = getenv("CRASH_STALL_AT");
    if (stall && *stall && strncmp(what, stall, strlen(stall)) == 0)
        Sleep(60000);
}

/* Ends this process, naming the step, if the thread isn't started in time:
 * every step talks to the target or the loader and can stall under load. */
static DWORD WINAPI watchdog(void *arg)
{
    (void)arg;
    Sleep((DWORD)step_ms);
    if (InterlockedCompareExchange(&started, 0, 0))
        return 0;
    printf("crash: still at \"%s\" after %d ms; giving up\n", step, step_ms);
    fflush(stdout);
    ExitProcess(3);
}

/* The address of `name` in `module` as loaded in process `pid`, or NULL. */
static void *remote_proc(DWORD pid, const wchar_t *module, const char *name)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
    if (snap == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "crash: can't list the modules of process %lu (Win32 error %lu)\n", (unsigned long)pid,
                GetLastError());
        return NULL;
    }
    MODULEENTRY32W me = {.dwSize = sizeof me};
    bool found = false;
    for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me))
        if (_wcsicmp(me.szModule, module) == 0) {
            found = true;
            break;
        }
    CloseHandle(snap);
    if (!found) {
        fprintf(stderr, "crash: process %lu has no %ls loaded\n", (unsigned long)pid, module);
        return NULL;
    }
    /* Mapped only for its export table: no DllMain, none of its imports
     * (SDL3.dll pulls in user32, setupapi and more, whose start-up under
     * Wine can stall), nothing run here. */
    HMODULE here = LoadLibraryExW(me.szExePath, NULL, DONT_RESOLVE_DLL_REFERENCES);
    FARPROC fn = here ? GetProcAddress(here, name) : NULL;
    if (!fn) {
        fprintf(stderr, "crash: can't find %s in %ls\n", name, me.szExePath);
        return NULL;
    }
    return me.modBaseAddr + ((uintptr_t)fn - (uintptr_t)here);
}

/* x64 code that calls fn(a1, a2, a3, a4) and returns: the four arguments
 * in rcx, rdx, r8 and r9, with the stack aligned and the shadow space the
 * Windows x64 convention wants. */
static size_t call4(uint8_t *out, void *fn, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4)
{
    size_t n = 0;
#define B(...)                                                                                                         \
    do {                                                                                                               \
        const uint8_t b_[] = {__VA_ARGS__};                                                                            \
        memcpy(out + n, b_, sizeof b_);                                                                                \
        n += sizeof b_;                                                                                                \
    } while (0)
#define Q(v)                                                                                                           \
    do {                                                                                                               \
        uint64_t q_ = (v);                                                                                             \
        memcpy(out + n, &q_, 8);                                                                                       \
        n += 8;                                                                                                        \
    } while (0)
    B(0x48, 0x83, 0xEC, 0x28); /* sub rsp, 40 */
    B(0x48, 0xB9);             /* mov rcx, a1 */
    Q(a1);
    B(0x48, 0xBA); /* mov rdx, a2 */
    Q(a2);
    B(0x49, 0xB8); /* mov r8, a3 */
    Q(a3);
    B(0x49, 0xB9); /* mov r9, a4 */
    Q(a4);
    B(0x48, 0xB8); /* mov rax, fn */
    Q((uint64_t)(uintptr_t)fn);
    B(0xFF, 0xD0);             /* call rax */
    B(0x48, 0x83, 0xC4, 0x28); /* add rsp, 40 */
    B(0x31, 0xC0);             /* xor eax, eax */
    B(0xC3);                   /* ret */
#undef B
#undef Q
    return n;
}

/* SDL_AssertData's layout (SDL3/SDL_assert.h), for --sdl-assert. */
typedef struct remote_assert_data {
    uint8_t always_ignore; /* bool */
    uint32_t trigger_count;
    uint64_t condition;
    uint64_t filename;
    int32_t linenum;
    uint64_t function;
    uint64_t next;
} remote_assert_data;

/* The page written into the target: code first, then its data. */
typedef struct remote_page {
    uint8_t code[128];
    wchar_t wmsg[64];
    wchar_t wfile[64];
    char msg[64];
    char file[64];
    char func[64];
    remote_assert_data data;
} remote_page;

/* Starts a thread in the target that calls `how`'s function. The thread's
 * start address, or NULL. */
static void *remote_start(HANDLE process, DWORD pid, const char *how)
{
    if (strcmp(how, "--abort") == 0)
        return remote_proc(pid, L"ucrtbase.dll", "abort");
    bool sdl = strcmp(how, "--sdl-assert") == 0;
    void *fn = sdl ? remote_proc(pid, L"SDL3.dll", "SDL_ReportAssertion")
                   : remote_proc(pid, L"ucrtbase.dll", "_wassert");
    if (!fn)
        return NULL;
    uint8_t *at = VirtualAllocEx(process, NULL, sizeof(remote_page), MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!at) {
        fprintf(stderr, "crash: can't allocate memory in process %lu (Win32 error %lu)\n", (unsigned long)pid,
                GetLastError());
        return NULL;
    }
    remote_page page;
    memset(&page, 0, sizeof page);
    wcscpy(page.wmsg, L"crash.exe --assert");
    wcscpy(page.wfile, L"crash_win32.c");
    strcpy(page.msg, "crash.exe --sdl-assert");
    strcpy(page.file, "crash_win32.c");
    strcpy(page.func, "remote_start");
#define AT(field) ((uint64_t)(uintptr_t)(at + offsetof(remote_page, field)))
    if (sdl) {
        page.data.condition = AT(msg);
        page.data.filename = AT(file);
        page.data.linenum = 1;
        page.data.function = AT(func);
        /* SDL_ReportAssertion(data, func, file, line) */
        call4(page.code, fn, AT(data), AT(func), AT(file), 1);
    } else {
        /* _wassert(message, file, line) */
        call4(page.code, fn, AT(wmsg), AT(wfile), 1, 0);
    }
#undef AT
    SIZE_T wrote = 0;
    if (!WriteProcessMemory(process, at, &page, sizeof page, &wrote) || wrote != sizeof page) {
        fprintf(stderr, "crash: can't write to process %lu (Win32 error %lu)\n", (unsigned long)pid, GetLastError());
        return NULL;
    }
    FlushInstructionCache(process, at, sizeof page.code);
    return at;
}

int main(int argc, char **argv)
{
    const char *how = NULL;
    if (argc == 3 && (strcmp(argv[1], "--assert") == 0 || strcmp(argv[1], "--sdl-assert") == 0 ||
                      strcmp(argv[1], "--abort") == 0))
        how = argv[1];
    else if (argc != 2) {
        fprintf(stderr, "usage: crash [--assert | --sdl-assert | --abort] <pid>\n");
        return 2;
    }
    const char *arg = argv[argc - 1];
    char *end = NULL;
    unsigned long pid = strtoul(arg, &end, 10);
    if (end == arg || *end != '\0' || pid == 0) {
        fprintf(stderr, "crash: not a process id: %s\n", arg);
        return 2;
    }

    t_start = GetTickCount64();
    const char *ms = getenv("CRASH_STEP_MS");
    if (ms && atoi(ms) > 0)
        step_ms = atoi(ms);
    HANDLE dog = CreateThread(NULL, 0, watchdog, NULL, 0, NULL);
    if (dog)
        CloseHandle(dog);
    say("opening the process");
    DWORD access = PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                   PROCESS_VM_WRITE | PROCESS_VM_READ | SYNCHRONIZE;
    HANDLE process = OpenProcess(access, FALSE, (DWORD)pid);
    if (!process) {
        fprintf(stderr, "crash: can't open process %lu (Win32 error %lu)\n", pid, GetLastError());
        return 1;
    }
    /* No option: address 0, so the new thread faults on its first
     * instruction. */
    void *start = NULL;
    if (how)
        say("finding the function and writing the call");
    if (how && !(start = remote_start(process, (DWORD)pid, how))) {
        CloseHandle(process);
        return 1;
    }
    say("starting the thread");
    HANDLE thread = CreateRemoteThread(process, NULL, 0, (LPTHREAD_START_ROUTINE)start, NULL, 0, NULL);
    if (!thread) {
        fprintf(stderr, "crash: can't start a thread in process %lu (Win32 error %lu)\n", pid,
                GetLastError());
        CloseHandle(process);
        return 1;
    }
    CloseHandle(thread);
    InterlockedExchange(&started, 1);
    ULONGLONG t_thread = GetTickCount64();
    if (how)
        printf("crash: started a thread calling %s in process %lu\n",
               strcmp(how, "--abort") == 0 ? "abort" : strcmp(how, "--assert") == 0 ? "_wassert" : "SDL_ReportAssertion",
               pid);
    else
        printf("crash: started a thread at address 0 in process %lu\n", pid);

    /* Say how it ended, so the checklist can record it. */
    if (WaitForSingleObject(process, WAIT_MS) == WAIT_OBJECT_0) {
        DWORD code = 0;
        GetExitCodeProcess(process, &code);
        printf("crash: process %lu ended with exit code 0x%08lX, %llu ms after the thread started\n", pid,
               (unsigned long)code, (unsigned long long)(GetTickCount64() - t_thread));
    } else {
        printf("crash: process %lu is still running after %d s (a dialog may be holding it)\n", pid,
               WAIT_MS / 1000);
    }
    fflush(stdout);
    CloseHandle(process);
    return 0;
}
