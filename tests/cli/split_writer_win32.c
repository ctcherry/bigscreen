/*
 * split_writer.exe [cp | raw | lines | prompt] (Windows only,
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
 *   prompt       "Continue? " to stdout with no newline, then nothing for
 *                5 s, then the newline. Exits 0.
 */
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
    if (argc > 1 && strcmp(argv[1], "prompt") == 0) {
        put_to(STD_OUTPUT_HANDLE, "Continue? ", 10);
        Sleep(5000);
        put_to(STD_OUTPUT_HANDLE, "\n", 1);
        return 0;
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
