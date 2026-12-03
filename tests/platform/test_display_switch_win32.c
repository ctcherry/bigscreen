/* The Win32 Display switch and restore (display_win32.c, display_os_win32.c,
 * ADR 0011) under Wine only: the mode set (with DC-9's DM_DISPLAYFLAGS),
 * the restore to the registry (desktop) mode, the backend's synchronous
 * answers, the shared backstop over it, the shared adapter's "mode changed
 * under us" (ticket 241), and the revert when the process that set a mode
 * ends normally.
 *
 * Wine's null display driver lists a few sizes at one rate (640x480,
 * 800x600, 1024x768 at 60 Hz), so this switches the size: a refresh-rate
 * switch through the adapter can't be driven here. A real PC is never
 * switched: off Wine, or under Wine with a display driver that could reach
 * the desktop's real screen, the file skips itself. The hardware checklist
 * switches the real Display, through the AVR, by hand.
 *
 * The mode is one per wineserver and test_display_os_win32 and
 * test_cli_display_modes_win32 read it, so Meson runs this alone
 * (is_parallel: false), and every test ends with a restore, so a failed
 * check can't leave the prefix at another size. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "../test.h"
#include "display/backstop.h"
#include "display/display_os.h"
#include "display/display_win32.h"
#include "display/marker.h"
#include "osfile_test_os.h"
#include "platform/display_port.h"

static bool under_wine(void)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    return ntdll && GetProcAddress(ntdll, "wine_get_version");
}

/* Wine's display driver is the null one (meson/cross/wine-wrapper.sh sets
 * it in the suite's prefix). With winex11 or winewayland a mode set would
 * reach the screen of the machine running the tests. */
static bool null_display_driver(void)
{
    wchar_t value[32];
    DWORD size = sizeof value;
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Wine\\Drivers", L"Graphics", RRF_RT_REG_SZ, NULL, value,
                        &size) == ERROR_SUCCESS &&
           _wcsicmp(value, L"null") == 0;
}

/* The default Display as it is now, and a listed mode of another size. */
typedef struct setup {
    bs_display_win32_list list;
    const bs_display_win32 *d;
    bs_display_os_mode first; /* the current mode at the start */
    bs_display_os_mode other;
    int other_pick; /* its index in d->modes, as bs_display_win32_set_mode takes it (DC-14) */
} setup;

static bool setup_read(setup *s)
{
    bs_display_win32_list_read(&s->list);
    s->d = bs_display_win32_find(&s->list, NULL);
    if (!s->d)
        return false;
    s->first = s->d->current;
    for (size_t i = 0; i < s->d->mode_count; i++) {
        const bs_display_os_mode *m = &s->d->modes[i];
        if (m->width != s->first.width || m->height != s->first.height) {
            s->other = *m;
            s->other_pick = (int)i;
            return true;
        }
    }
    return false;
}

static void setup_free(setup *s) { bs_display_win32_list_free(&s->list); }

/* A test's start: false (a failed check) when the Displays changed under it. */
static bool setup_start(setup *s)
{
    bool ok = setup_read(s);
    CHECK(ok);
    if (!ok)
        setup_free(s);
    return ok;
}

/* The default Display's current mode now (the names read, which the
 * backend uses too). */
static bs_display_os_mode current_now(void)
{
    bs_display_win32_list list;
    bs_display_win32_list_read_names(&list);
    const bs_display_win32 *d = bs_display_win32_find(&list, NULL);
    bs_display_os_mode m = d ? d->current : (bs_display_os_mode){0};
    bs_display_win32_list_free(&list);
    return m;
}

#define CHECK_SIZE(mode, want)                                                                                  \
    do {                                                                                                        \
        bs_display_os_mode m_ = (mode);                                                                         \
        CHECK_INT(m_.width, (want).width);                                                                      \
        CHECK_INT(m_.height, (want).height);                                                                    \
    } while (0)

/* Every test ends here, so the prefix is left at its desktop mode. */
static void put_back(const setup *s)
{
    char reason[128];
    if (s->d)
        bs_display_win32_restore(s->d, reason, sizeof reason);
}

static void test_set_mode_changes_the_size_and_restore_puts_it_back(void)
{
    setup s;
    if (!setup_start(&s))
        return;
    char reason[128], want[64];
    CHECK(bs_display_win32_set_mode(s.d, s.other_pick, reason, sizeof reason));
    snprintf(want, sizeof want, "now %dx%d@", (int)s.other.width, (int)s.other.height);
    CHECK_AT(strncmp(reason, want, strlen(want)) == 0, __FILE__, __LINE__, "reason \"%s\", expected \"%s...\"",
             reason, want);
    CHECK_SIZE(current_now(), s.other);
    CHECK(bs_display_win32_restore(s.d, reason, sizeof reason));
    snprintf(want, sizeof want, "now %dx%d@", (int)s.first.width, (int)s.first.height);
    CHECK_AT(strncmp(reason, want, strlen(want)) == 0, __FILE__, __LINE__, "reason \"%s\", expected \"%s...\"",
             reason, want);
    CHECK_SIZE(current_now(), s.first);
    put_back(&s);
    setup_free(&s);
}

static int wakes;
static void wake(void) { wakes++; }

static void test_the_backend_answers_at_once_and_wakes(void)
{
    setup s;
    if (!setup_start(&s))
        return;
    bs_display_answers q = {0};
    char *error = NULL;
    bs_display_os *os = bs_display_os_open(&q, &error);
    CHECK(os != NULL);
    if (!os) {
        free(error);
        put_back(&s);
        setup_free(&s);
        return;
    }
    wakes = 0;
    CHECK(bs_display_os_set_wake(os, wake));
    bs_display_answer a;

    uint32_t id = bs_display_os_set_mode(os, NULL, &s.other);
    CHECK(id > 0);
    CHECK(bs_display_answers_take_id(&q, id, &a) && a.applied);
    CHECK_INT(wakes, 1);
    CHECK_SIZE(current_now(), s.other);

    uint32_t back = bs_display_os_restore_desktop(os, NULL, &s.first);
    CHECK(back > id);
    CHECK(bs_display_answers_take_id(&q, back, &a) && a.applied);
    CHECK_INT(wakes, 2);
    CHECK_INT((int)q.count, 0);
    CHECK_SIZE(current_now(), s.first);

    bs_display_os_close(os);
    put_back(&s);
    setup_free(&s);
}

/* Codex R3L-1: a restore run from inside the switch's own
 * ChangeDisplaySettingsExW, as WM_ENDSESSION's Settle does
 * (bs_ui_end_session). Windows sends WM_DISPLAYCHANGE to this thread's
 * windows inside the call, so a window here runs the nested restore once,
 * then fills the heap with blocks the size of find_mode's list, so a list
 * the restore freed is reused and the outer switch would read 'X's (its
 * answer then names no mode: "in 11 ms" before the fix). */
static bs_display_os *nested_os;
static bs_display_os_mode nested_first;
static size_t nested_block;
static int nested_runs;

static LRESULT CALLBACK nested_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_DISPLAYCHANGE && nested_os && nested_runs == 0) {
        nested_runs++;
        bs_display_os_restore_desktop(nested_os, NULL, &nested_first);
        enum { BLOCKS = 64 };
        static void *blocks[BLOCKS];
        for (int i = 0; i < BLOCKS; i++) {
            blocks[i] = malloc(nested_block);
            if (blocks[i])
                memset(blocks[i], 'X', nested_block);
        }
        for (int i = 0; i < BLOCKS; i++)
            free(blocks[i]); /* freed blocks keep the 'X's */
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static void test_a_restore_inside_the_switch_leaves_its_read_alone(void)
{
    setup s;
    if (!setup_start(&s))
        return;
    WNDCLASSW wc = {.lpfnWndProc = nested_proc, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"bs_nested"};
    RegisterClassW(&wc);
    HWND w = CreateWindowExW(0, L"bs_nested", L"nested", WS_OVERLAPPEDWINDOW, 0, 0, 10, 10, NULL, NULL,
                             wc.hInstance, NULL);
    CHECK(w != NULL);
    bs_display_answers q = {0};
    char *error = NULL;
    bs_display_os *os = bs_display_os_open(&q, &error);
    CHECK(os != NULL);
    free(error);
    if (w && os) {
        nested_os = os;
        nested_first = s.first;
        nested_block = s.list.count * sizeof(bs_display_win32);
        nested_runs = 0;
        bs_display_os_mode got;
        CHECK(bs_display_os_find_mode(os, NULL, &s.other, &got)); /* the read set_mode uses */
        uint32_t id = bs_display_os_set_mode(os, NULL, &got);
        CHECK_INT(nested_runs, 1);
        bs_display_answer a;
        CHECK(id > 0 && bs_display_answers_take_id(&q, id, &a));
        /* Wine sends WM_DISPLAYCHANGE once the mode is set, so the nested
         * restore lands last; the answer names the mode the Display is at. */
        bs_display_os_mode now = current_now();
        char want[64];
        snprintf(want, sizeof want, "now %dx%d@", (int)now.width, (int)now.height);
        CHECK(a.applied);
        CHECK_AT(strncmp(a.reason, want, strlen(want)) == 0, __FILE__, __LINE__,
                 "reason \"%s\", expected \"%s...\"", a.reason, want);
        nested_os = NULL;
    }
    if (os)
        bs_display_os_close(os);
    if (w)
        DestroyWindow(w);
    put_back(&s);
    setup_free(&s);
}

static void test_the_backstop_puts_the_desktop_mode_back(void)
{
    setup s;
    if (!setup_start(&s))
        return;
    char reason[128], detail[256];
    char *dir = osfile_test_temp_dir();
    char *path = bs_display_marker_path(dir);
    bs_display_marker m = {.width = s.first.width, .height = s.first.height, .refresh_mhz = s.first.refresh_mhz};
    snprintf(m.display, sizeof m.display, "%s", s.d->name);
    CHECK_INT(bs_display_marker_write(path, &m), 0);
    CHECK(bs_display_win32_set_mode(s.d, s.other_pick, reason, sizeof reason));

    bs_display_answers q = {0};
    char *error = NULL;
    bs_display_os *os = bs_display_os_open(&q, &error);
    CHECK(os != NULL);
    free(error);
    CHECK_INT(bs_display_restore_marker(os, &q, path, 3000, detail, sizeof detail), BS_DISPLAY_RESTORE_DONE);
    CHECK_CONTAINS(detail, "marker deleted");
    bs_display_marker left;
    CHECK_INT(bs_display_marker_read(path, &left), ENOENT);
    CHECK_SIZE(current_now(), s.first);

    bs_display_os_close(os);
    free(path);
    osfile_test_remove_dir(dir);
    free(dir);
    put_back(&s);
    setup_free(&s);
}

/* Ticket 241, the shared adapter over this backend: a mode set behind the
 * adapter's back (Windows putting the TV's mode back when it comes on
 * behind the AVR; here the registry mode, as the restore sets it) is read
 * on the display event and delivered once by the drain. The adapter's own
 * switch and restore are not. A size change stands in for the rate. */
static int adapter_wakes, moves;
static bs_display_mode moved_to;
static void adapter_wake(void) { adapter_wakes++; }
static void on_answer(void *ctx, bool applied) { (void)ctx, (void)applied; }
static void on_moved(void *ctx, const char *display, const bs_display_mode *mode)
{
    (void)ctx, (void)display;
    moves++;
    moved_to = *mode;
}

static size_t drain_adapter(bs_display_adapter *a) { return bs_display_adapter_drain(a, on_answer, NULL, on_moved, NULL); }

static void test_the_adapter_delivers_a_mode_set_behind_its_back_once(void)
{
    setup s;
    if (!setup_start(&s))
        return;
    char *dir = osfile_test_temp_dir();
    bs_display_adapter *a = bs_display_adapter_create(dir, NULL);
    const bs_display_port *port = bs_display_adapter_port(a);
    bs_display_adapter_set_wake(a, adapter_wake);
    moves = 0;
    bs_display_mode other = {.width = (int)s.other.width, .height = (int)s.other.height, .refresh_hz = s.other.refresh_mhz / 1000.0};
    bs_display_mode first = {.width = (int)s.first.width, .height = (int)s.first.height, .refresh_hz = s.first.refresh_mhz / 1000.0};
    CHECK(port->request_mode(port->self, &other));
    bs_display_adapter_displays_changed(a); /* its WM_DISPLAYCHANGE, before the drain */
    CHECK_INT((int)drain_adapter(a), 1);
    bs_display_adapter_displays_changed(a); /* ... and after it */
    CHECK_INT((int)drain_adapter(a), 0);
    CHECK_INT(moves, 0);
    CHECK_SIZE(current_now(), s.other);

    int wakes_before = adapter_wakes;
    char reason[128];
    CHECK(bs_display_win32_restore(s.d, reason, sizeof reason)); /* not through the adapter */
    bs_display_adapter_displays_changed(a);
    CHECK_INT(adapter_wakes, wakes_before + 1);
    CHECK_INT((int)drain_adapter(a), 1);
    CHECK_INT(moves, 1);
    CHECK_INT(moved_to.width, first.width);
    CHECK_INT(moved_to.height, first.height);
    bs_display_adapter_displays_changed(a);
    CHECK_INT((int)drain_adapter(a), 0);
    CHECK_INT(moves, 1);

    /* Switched again and put back through the adapter: none. */
    CHECK(port->request_mode(port->self, &other));
    bs_display_adapter_displays_changed(a);
    CHECK_INT((int)drain_adapter(a), 1);
    CHECK(port->restore_mode(port->self, &first));
    bs_display_adapter_displays_changed(a);
    CHECK_INT((int)drain_adapter(a), 1);
    bs_display_adapter_displays_changed(a);
    CHECK_INT((int)drain_adapter(a), 0);
    CHECK_INT(moves, 1);
    CHECK_SIZE(current_now(), s.first);

    bs_display_adapter_destroy(a);
    osfile_test_remove_dir(dir);
    free(dir);
    put_back(&s);
    setup_free(&s);
}

/* Under Wine a process that ends normally has its CDS_FULLSCREEN mode put
 * back; a killed one (TerminateProcess) does not. ADR 0011's must-pass
 * check on the Windows PC is the proof for a crash. */
static void test_a_mode_set_by_a_process_that_ends_is_put_back(void)
{
    setup s;
    if (!setup_start(&s))
        return;
    wchar_t exe[MAX_PATH], cmd[MAX_PATH + 32];
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
    CHECK(n > 0 && n < MAX_PATH);
    swprintf(cmd, MAX_PATH + 32, L"\"%ls\" --set-and-exit", exe);
    STARTUPINFOW si = {.cb = sizeof si};
    PROCESS_INFORMATION pi;
    bool started = CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    CHECK(started);
    if (started) {
        CHECK_INT(WaitForSingleObject(pi.hProcess, 30000), WAIT_OBJECT_0);
        DWORD code = 1;
        GetExitCodeProcess(pi.hProcess, &code);
        CHECK_INT(code, 0); /* the child's set applied */
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        /* Wine puts the mode back a moment after the process handle is
         * signalled (its desktop process sees the exit), so this polls.
         * The cap is only how long a broken revert takes to fail. */
        ULONGLONG start = GetTickCount64();
        bs_display_os_mode now = current_now();
        while ((now.width != s.first.width || now.height != s.first.height) && GetTickCount64() - start < 10000) {
            Sleep(10);
            now = current_now();
        }
        printf("the revert was seen %llu ms after the child ended\n", GetTickCount64() - start);
        CHECK_SIZE(now, s.first);
    }
    put_back(&s);
    setup_free(&s);
}

/* The child: sets the other size and ends without a restore. */
static int set_and_exit(void)
{
    setup s;
    char reason[128];
    bool ok = setup_read(&s) && bs_display_win32_set_mode(s.d, s.other_pick, reason, sizeof reason);
    if (ok)
        ok = current_now().width == s.other.width;
    setup_free(&s);
    return ok ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (!under_wine()) {
        printf("skipped: not under Wine; the hardware checklist switches the real Display\n");
        return 0;
    }
    if (!null_display_driver()) {
        printf("skipped: Wine's display driver isn't the null one, so a mode set would reach a real screen\n");
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "--set-and-exit") == 0)
        return set_and_exit();
    setup s;
    bool two_sizes = setup_read(&s);
    setup_free(&s);
    if (!two_sizes) {
        printf("skipped: one size only\n");
        return 0;
    }
    RUN(test_set_mode_changes_the_size_and_restore_puts_it_back);
    RUN(test_the_backend_answers_at_once_and_wakes);
    RUN(test_a_restore_inside_the_switch_leaves_its_read_alone);
    RUN(test_the_backstop_puts_the_desktop_mode_back);
    RUN(test_the_adapter_delivers_a_mode_set_behind_its_back_once);
    RUN(test_a_mode_set_by_a_process_that_ends_is_put_back);
    return test_report();
}
