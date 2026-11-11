/* `bigscreen keys` on Windows, where there is always a display (Wine's
 * null driver too): its window opens, and closing it (WM_CLOSE, as Alt+F4
 * or End task) ends it with exit 0. Also proves the harness's
 * cli_proc_close. Whether a real key press shows is on the hardware
 * checklist. The window answers WM_GETICON with its own icons (ticket
 * 32), as the main window does (the same window_os_win32.c call). */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "../test.h"
#include "cli_harness.h"
#include "cli_harness_win32.h"

typedef struct find {
    DWORD pid;
    HWND hwnd;
} find;

static BOOL CALLBACK find_titled(HWND hwnd, LPARAM lp)
{
    find *f = (find *)lp;
    DWORD pid = 0;
    wchar_t title[64];
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == f->pid && GetWindowTextW(hwnd, title, 64) && wcscmp(title, L"bigscreen keys") == 0) {
        f->hwnd = hwnd;
        return FALSE;
    }
    return TRUE;
}

/* Wine answers another process's WM_GETICON with nothing, so there only
 * the app's own read-back (its log line) is checked. */
static bool under_wine(void)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    return ntdll && GetProcAddress(ntdll, "wine_get_version");
}

/* As the taskbar asks: WM_GETICON from another process (0 for none). */
static uintptr_t get_icon(HWND hwnd, WPARAM type)
{
    DWORD_PTR icon = 0;
    if (!SendMessageTimeoutW(hwnd, WM_GETICON, type, 0, SMTO_ABORTIFHUNG, 5000, &icon))
        return 0;
    return (uintptr_t)icon;
}

static void check_icons_from_outside(cli_proc *p)
{
    find f = {.pid = cli_proc_pid(p)};
    EnumWindows(find_titled, (LPARAM)&f);
    CHECK(f.hwnd != NULL);
    if (!f.hwnd)
        return;
    uintptr_t big = get_icon(f.hwnd, ICON_BIG), small = get_icon(f.hwnd, ICON_SMALL);
    CHECK(big != 0);
    CHECK(small != 0);
    CHECK(get_icon(f.hwnd, ICON_SMALL2) != 0);
    CHECK(big != small); /* two sizes, two icons */
}

static void test_keys_opens_with_its_icons_and_closes_on_wm_close(void)
{
    cli_env *env = cli_env_new();
    env->no_display = false; /* the real (null) driver, not SDL's dummy */
    cli_proc *p = cli_spawn(env, NULL, NULL, "keys", NULL);
    CHECK(cli_wait_for(cli_proc_out_path(p), "bigscreen keys: press keys", 15000));
    if (!under_wine())
        check_icons_from_outside(p);
    cli_proc_close(p);
    cli_result r = cli_proc_wait(p);
    CHECK_INT(r.exit_code, 0);
    /* The window's own icons, at the system's sizes (the app's: it is
     * DPI aware and this test isn't, so the sizes are only compared). */
    const char *line = strstr(r.err, "window icons: WM_GETICON gives ");
    int big = 0, small = 0, small2 = 0;
    CHECK(line && sscanf(line, "window icons: WM_GETICON gives %d px big, %d px small, %d px small2", &big, &small,
                         &small2) == 3);
    CHECK(small >= 16 && big > small && small2 == small);
    CHECK_NOT_CONTAINS(r.out, "couldn't open its window");
    cli_result_free(&r);
    cli_env_free(env);
}

int main(void)
{
    RUN(test_keys_opens_with_its_icons_and_closes_on_wm_close);
    return test_report();
}
