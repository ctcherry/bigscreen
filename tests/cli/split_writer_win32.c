/*
 * split_writer.exe [cp | raw | lines | prompt <name> | stall | race] (Windows only,
 * test_cli_launcher_win32): stands in for bigscreen.exe beside a copy of
 * bigscreen.com and writes to stderr (stdout too where said):
 *
 *   (no option)  one line with its "é" cut in two: the first byte, a pause
 *                long enough for the launcher to read what has come, then
 *                the second. The app's own CRT writes a line in pieces like
 *                this, but where a piece ends depends on timing; here it is
 *                always inside the character. Exits 2.
 *   cp           writes "✓ code page <n>", n the console's output code page
 *                as this console exe (it shares the launcher's console)
 *                sees it while the launcher runs. Exits 0.
 *   raw          bytes that aren't UTF-8, ending on a lone lead byte, for
 *                output that must go through a file untouched. Exits 0.
 *   lines        LINES lines to stdout ("out 0001 " and the alphabet) and as
 *                many to stderr ("err 0001 ...") at the same time, from two
 *                threads, each line in pieces cut at random with a yield
 *                between, as the app's CRT writes a printf. Exits 0.
 *   prompt <name>  "Continue? " to stdout with no newline; then sets the
 *                event <name>-written and waits (30 s at most) for the test
 *                to set <name>-seen once the prompt shows, and only then
 *                writes the newline. Exits 0, or 3 if the test never saw it.
 *   stall        "first half " to stdout, a stop of 300 ms (far longer than
 *                the launcher holds the start of a line), a whole line to
 *                stderr, another 300 ms, then "second half" and its newline
 *                to stdout: a line the app was held up in the middle of,
 *                with the other stream's line meanwhile. Exits 0.
 *   race         under launcher_race.com, with its events (prefix in
 *                BIGSCREEN_TEST_RELAY_EVENTS): "first half " to stdout; once
 *                the launcher's stdout relay has its turn with that start
 *                (out-turn), a whole line to stderr; once the start is
 *                written (out-wrote), "second half" and its newline to
 *                stdout. Exits 0, or 3 if a milestone never came (30 s),
 *                4 without the events.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define LINES 150

static void put_to(DWORD which, const char *text, size_t n)
{
    DWORD written;
    WriteFile(GetStdHandle(which), text, (DWORD)n, &written, NULL);
}

static void put(const char *text) { put_to(STD_ERROR_HANDLE, text, strlen(text)); }

/* LINES lines on one stream, each in up to four pieces. */
static DWORD WINAPI write_lines(void *arg)
{
    DWORD which = (DWORD)(uintptr_t)arg;
    const char *tag = which == STD_OUTPUT_HANDLE ? "out" : "err";
    unsigned seed = GetCurrentThreadId() * 2654435761u;
    for (int i = 1; i <= LINES; i++) {
        char line[64];
        int n = snprintf(line, sizeof line, "%s %04d abcdefghijklmnopqrstuvwxyz\n", tag, i);
        for (int at = 0; at < n;) {
            seed = seed * 1103515245u + 12345u;
            int piece = 1 + (int)((seed >> 16) % 12);
            if (piece > n - at)
                piece = n - at;
            put_to(which, line + at, (size_t)piece);
            at += piece;
            SwitchToThread();
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "cp") == 0) {
        char line[64];
        snprintf(line, sizeof line, "\xe2\x9c\x93 code page %u\n", GetConsoleOutputCP());
        put(line);
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "lines") == 0) {
        HANDLE t = CreateThread(NULL, 0, write_lines, (void *)(uintptr_t)STD_ERROR_HANDLE, 0, NULL);
        write_lines((void *)(uintptr_t)STD_OUTPUT_HANDLE);
        WaitForSingleObject(t, INFINITE);
        return 0;
    }
    if (argc > 2 && strcmp(argv[1], "prompt") == 0) {
        char name[256];
        snprintf(name, sizeof name, "%s-written", argv[2]);
        HANDLE written = OpenEventA(EVENT_MODIFY_STATE, FALSE, name);
        snprintf(name, sizeof name, "%s-seen", argv[2]);
        HANDLE seen = OpenEventA(SYNCHRONIZE, FALSE, name);
        if (!written || !seen)
            return 4;
        put_to(STD_OUTPUT_HANDLE, "Continue? ", 10);
        SetEvent(written);
        bool shown = WaitForSingleObject(seen, 30000) == WAIT_OBJECT_0;
        put_to(STD_OUTPUT_HANDLE, "\n", 1);
        return shown ? 0 : 3;
    }
    if (argc > 1 && strcmp(argv[1], "stall") == 0) {
        put_to(STD_OUTPUT_HANDLE, "first half ", 11);
        Sleep(300);
        put_to(STD_ERROR_HANDLE, "a stderr line\n", 14);
        Sleep(300);
        put_to(STD_OUTPUT_HANDLE, "second half\n", 12);
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "race") == 0) {
        char prefix[128], name[192];
        DWORD n = GetEnvironmentVariableA("BIGSCREEN_TEST_RELAY_EVENTS", prefix, sizeof prefix);
        if (n == 0 || n >= sizeof prefix)
            return 4;
        snprintf(name, sizeof name, "%s-out-turn", prefix);
        HANDLE turn = OpenEventA(SYNCHRONIZE, FALSE, name);
        snprintf(name, sizeof name, "%s-out-wrote", prefix);
        HANDLE wrote = OpenEventA(SYNCHRONIZE, FALSE, name);
        if (!turn || !wrote)
            return 4;
        put_to(STD_OUTPUT_HANDLE, "first half ", 11);
        bool ok = WaitForSingleObject(turn, 30000) == WAIT_OBJECT_0;
        put_to(STD_ERROR_HANDLE, "a stderr line\n", 14);
        ok = WaitForSingleObject(wrote, 30000) == WAIT_OBJECT_0 && ok;
        put_to(STD_OUTPUT_HANDLE, "second half\n", 12);
        return ok ? 0 : 3;
    }
    if (argc > 1 && strcmp(argv[1], "raw") == 0) {
        put("ok \xff\xc3\x28 end \xe2");
        return 0;
    }
    put("bigscreen: unknown option \"--caf\xc3");
    Sleep(500);
    put("\xa9-x\".\n");
    return 2;
}
