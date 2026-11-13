/*
 * split_writer.exe [cp437 | raw] (Windows only, test_cli_launcher_win32):
 * stands in for bigscreen.exe beside a copy of bigscreen.com and writes to
 * stderr:
 *
 *   (no option)  one line with its "é" cut in two: the first byte, a pause
 *                long enough for the launcher to read what has come, then
 *                the second. The app's own CRT writes a line in pieces like
 *                this, but where a piece ends depends on timing; here it is
 *                always inside the character. Exits 2.
 *   cp437        puts the console's output code page back to 437 (this
 *                console exe shares the launcher's console), then writes
 *                "✓ first line": what shows must not depend on the code
 *                page. Exits 0.
 *   raw          bytes that aren't UTF-8, ending on a lone lead byte, for
 *                output that must go through a file untouched. Exits 0.
 */
#include <string.h>
#include <windows.h>

static void put(const char *text)
{
    DWORD written;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), text, (DWORD)strlen(text), &written, NULL);
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "cp437") == 0) {
        SetConsoleOutputCP(437);
        put("\xe2\x9c\x93 first line\n");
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
