/* `--bench` on Windows; see bench_os.h. Windows counts every context
 * switch, not only the voluntary ones; in the idle phase the two are
 * nearly the same, so the < 1/s bar stands, labelled for what it counts.
 * A thread is ours or a driver's/the OS's by the module it started in
 * (bench_rules.h). */
#include "ui/bench_os.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include <winternl.h>

#include "core/log.h"
#include "ui/bench_nvml.h"
#include "ui/bench_rules.h"

const char bs_bench_os_switches_label[] = "context switches (all)";
const char bs_bench_os_wakeup_bar[] = "idle wakeups per second, bigscreen's own threads, context switches (all)";
const char bs_bench_os_display_off_how[] = "SC_MONITORPOWER";
const char bs_bench_os_manual_hint[] = "";

/* A FILETIME in 100 ns units. */
static double filetime_ms(FILETIME t) { return (double)(((uint64_t)t.dwHighDateTime << 32) | t.dwLowDateTime) / 1e4; }

double bs_bench_os_cpu_ms(void)
{
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
        return 0;
    return filetime_ms(kernel) + filetime_ms(user);
}

double bs_bench_os_gpu_busy_ms(void) { return -1; }
/* Ticket 252: an NVIDIA GPU's clock through NVML (bench_nvml.h), from the
 * nvml.dll the driver installs in System32 (current drivers; before about
 * 2019 it was in NVSMI, tried second). The GL adapter's PCI address isn't
 * known here, so it is NVML's only device; two NVIDIA GPUs, no nvml.dll
 * or any failure: -1, the report's n/a. Other GPUs: n/a. */
static bool nvml_on;

static void *open_nvml(char *why, size_t why_size)
{
    HMODULE lib = LoadLibraryExW(L"nvml.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) {
        wchar_t path[MAX_PATH];
        DWORD n = ExpandEnvironmentStringsW(L"%ProgramFiles%\\NVIDIA Corporation\\NVSMI\\nvml.dll", path, MAX_PATH);
        if (n > 0 && n <= MAX_PATH)
            lib = LoadLibraryW(path);
    }
    if (!lib)
        snprintf(why, why_size, "nvml.dll isn't in System32 or NVSMI (error %lu)", (unsigned long)GetLastError());
    return (void *)lib;
}

void bs_bench_os_gpu_select(const char *gl_vendor, const char *gl_renderer)
{
    unsigned glv = bs_bench_gl_pci_vendor(gl_vendor, gl_renderer);
    if (glv != BS_BENCH_PCI_NVIDIA) {
        BS_LOG_I("bench", "GPU clock n/a: only NVIDIA's (through NVML) is read on Windows");
        return;
    }
    nvml_on = bs_bench_nvml_start(open_nvml, NULL, glv);
}

double bs_bench_os_gpu_mhz(double *max_mhz)
{
    *max_mhz = -1;
    return nvml_on ? bs_bench_nvml_mhz(max_mhz) : -1;
}

void bs_bench_os_gpu_clocks(bs_bench_gpu_clocks *out) { memset(out, 0, sizeof *out); }

const char *bs_bench_os_gpu_clock_source(void) { return nvml_on && bs_bench_nvml_reading() ? "NVML" : "n/a"; }

const char bs_bench_os_gpu_clock_hint[] =
    "On Windows the bench reads an NVIDIA GPU's clock through NVML when nvml.dll is there, and pins none.\n"
    "By hand, NVIDIA: in a second window\n"
    "  nvidia-smi --query-gpu=clocks.gr,clocks.max.gr,pstate --format=csv -lms 500\n"
    "shows the clock while the bench runs. To pin it (as administrator), Volta (2017) and later:\n"
    "  nvidia-smi -lgc <max MHz>,<max MHz>     undo: nvidia-smi -rgc\n"
    "Older cards (the GTX 9xx) refuse -lgc: NVIDIA Control Panel, Manage 3D settings, Program Settings,\n"
    "bigscreen.exe, Power management mode: Prefer maximum performance (undo: back to the global setting).\n"
    "Other GPUs: none known.\n";

double bs_bench_os_since_start_ms(void)
{
    FILETIME now, created, exited, kernel, user;
    GetSystemTimePreciseAsFileTime(&now);
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
        return 0;
    return filetime_ms(now) - filetime_ms(created);
}

/* SystemProcessInformation gives one record per process, each followed by
 * its threads. winternl.h names the thread's ContextSwitches Reserved3;
 * the asserts pin the x64 layout that the threads follow. */
_Static_assert(sizeof(void *) != 8 || sizeof(SYSTEM_PROCESS_INFORMATION) == 0x100, "SYSTEM_PROCESS_INFORMATION layout");
_Static_assert(sizeof(void *) != 8 || sizeof(SYSTEM_THREAD_INFORMATION) == 0x50, "SYSTEM_THREAD_INFORMATION layout");
_Static_assert(sizeof(void *) != 8 || offsetof(SYSTEM_THREAD_INFORMATION, Reserved3) == 0x40,
               "ContextSwitches offset");

#define STATUS_INFO_LENGTH_MISMATCH_ ((NTSTATUS)0xC0000004L)

typedef NTSTATUS(NTAPI *query_fn)(SYSTEM_INFORMATION_CLASS, PVOID, ULONG, PULONG);

int bs_bench_os_thread_switches(bs_bench_os_switches *out, int max)
{
    static query_fn query;
    static void *buf;
    static ULONG cap;
    if (!query) {
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        query = ntdll ? (query_fn)(void (*)(void))GetProcAddress(ntdll, "NtQuerySystemInformation") : NULL;
        if (!query) {
            BS_LOG_W("bench", "no NtQuerySystemInformation: context switches unknown");
            return 0;
        }
    }
    /* Every process on the machine; grow until it fits (the list can grow
     * between the two calls, hence the margin). */
    NTSTATUS st;
    for (int tries = 0; tries < 8; tries++) {
        ULONG need = 0;
        st = buf ? query(SystemProcessInformation, buf, cap, &need) : STATUS_INFO_LENGTH_MISMATCH_;
        if (st != STATUS_INFO_LENGTH_MISMATCH_)
            break;
        cap = (need > cap ? need : cap ? cap * 2 : 256 * 1024) + 64 * 1024;
        free(buf);
        buf = malloc(cap);
        if (!buf) {
            cap = 0;
            return 0;
        }
    }
    if (st < 0)
        return 0;
    HANDLE me = (HANDLE)(uintptr_t)GetCurrentProcessId();
    const unsigned char *p = buf;
    for (;;) {
        const SYSTEM_PROCESS_INFORMATION *proc = (const SYSTEM_PROCESS_INFORMATION *)p;
        if (proc->UniqueProcessId == me) {
            const SYSTEM_THREAD_INFORMATION *t = (const SYSTEM_THREAD_INFORMATION *)(proc + 1);
            int n = 0;
            for (ULONG i = 0; i < proc->NumberOfThreads && n < max; i++, n++) {
                out[n].tid = (unsigned long)(uintptr_t)t[i].ClientId.UniqueThread;
                out[n].count = (long long)t[i].Reserved3; /* ContextSwitches */
            }
            return n;
        }
        if (!proc->NextEntryOffset)
            return 0;
        p += proc->NextEntryOffset;
    }
}

unsigned long bs_bench_os_main_thread_id(void) { return (unsigned long)GetCurrentThreadId(); }

typedef HRESULT(WINAPI *describe_fn)(HANDLE, PWSTR *);
typedef NTSTATUS(NTAPI *thread_query_fn)(HANDLE, THREADINFOCLASS, PVOID, ULONG, PULONG);
#define THREAD_QUERY_WIN32_START_ADDRESS ((THREADINFOCLASS)9)

/* GetThreadDescription (Windows 10 1607 on), and the module holding the
 * thread's Win32 start address: SDL3.dll, nvoglv64.dll, ntdll.dll (the
 * thread pool), bigscreen.exe, or ucrtbase.dll (_beginthreadex: our
 * pthreads, SDL's and mpv's threads). */
void bs_bench_os_thread_info(unsigned long tid, bs_bench_os_thread *out)
{
    snprintf(out->name, sizeof out->name, "?");
    snprintf(out->origin, sizeof out->origin, "?");
    out->ours = true;
    out->compositor = false; /* the Wayland cursor thread is Linux's */
    HANDLE h = OpenThread(THREAD_QUERY_INFORMATION | THREAD_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)tid);
    if (!h)
        return;
    char name[64] = "", module[64] = "";
    describe_fn describe =
        (describe_fn)(void (*)(void))GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription");
    PWSTR desc = NULL;
    if (describe && SUCCEEDED(describe(h, &desc)) && desc) {
        if (!WideCharToMultiByte(CP_UTF8, 0, desc, -1, name, sizeof name, NULL, NULL))
            name[0] = '\0';
        LocalFree(desc);
    }
    thread_query_fn query =
        (thread_query_fn)(void (*)(void))GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread");
    void *start = NULL;
    HMODULE mod = NULL;
    wchar_t path[MAX_PATH];
    if (query && query(h, THREAD_QUERY_WIN32_START_ADDRESS, &start, sizeof start, NULL) >= 0 && start &&
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)start, &mod) &&
        GetModuleFileNameW(mod, path, MAX_PATH)) {
        const wchar_t *base = wcsrchr(path, L'\\');
        if (!WideCharToMultiByte(CP_UTF8, 0, base ? base + 1 : path, -1, module, sizeof module, NULL, NULL))
            module[0] = '\0';
    }
    CloseHandle(h);
    if (name[0] && module[0])
        snprintf(out->name, sizeof out->name, "%s (%s)", name, module);
    else if (name[0] || module[0])
        snprintf(out->name, sizeof out->name, "%s", name[0] ? name : module);
    if (module[0])
        snprintf(out->origin, sizeof out->origin, "%s", module);
    out->ours = bs_bench_module_is_ours(out->origin);
}

/* SDL's window procedure swallows SC_MONITORPOWER while it inhibits the
 * screensaver, which the loop does for the whole bench (keep_awake.h), so
 * the message goes to DefWindowProcW, past SDL. The loop let go of
 * ES_DISPLAY_REQUIRED just before (S_HOLD); the screensaver stays held
 * off, as SDL still swallows SC_SCREENSAVE. */
void bs_bench_os_display_off(SDL_Window *window)
{
    HWND hwnd = window ? SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL)
                       : NULL;
    if (!hwnd) {
        BS_LOG_W("bench", "no window to send SC_MONITORPOWER to");
        return;
    }
    BS_LOG_I("bench", "SC_MONITORPOWER 2: display off");
    DefWindowProcW(hwnd, WM_SYSCOMMAND, SC_MONITORPOWER, 2);
}

/* SC_MONITORPOWER -1 no longer turns the display on (Windows 10 and later);
 * input does, and a zero-distance mouse move is input that moves nothing. */
void bs_bench_os_display_on(SDL_Window *window)
{
    BS_LOG_I("bench", "SendInput mouse move: display on");
    INPUT in = {.type = INPUT_MOUSE, .mi = {.dx = 0, .dy = 0, .dwFlags = MOUSEEVENTF_MOVE}};
    if (SendInput(1, &in, sizeof in) != 1)
        BS_LOG_W("bench", "SendInput failed (error %lu)", (unsigned long)GetLastError());
}
