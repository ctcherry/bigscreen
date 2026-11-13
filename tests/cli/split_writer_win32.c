/*
 * split_writer.exe (Windows only, test_cli_launcher_win32): stands in for
 * bigscreen.exe beside a copy of bigscreen.com, and writes one line to
 * stderr with its "é" cut in two: the first byte, a pause long enough for
 * the launcher to read what has come, then the second. The app's own CRT
 * writes a line in pieces like this, but where a piece ends depends on
 * timing; here it is always inside the character. Exits 2.
 */
#include <string.h>
#include <windows.h>

static void put(const char *text)
{
    DWORD written;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), text, (DWORD)strlen(text), &written, NULL);
}

int main(void)
{
    put("bigscreen: unknown option \"--caf\xc3");
    Sleep(500);
    put("\xa9-x\".\n");
    return 2;
}
