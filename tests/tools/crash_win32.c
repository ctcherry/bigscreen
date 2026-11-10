/*
 * crash.exe <pid> (Windows only): makes a running process crash for real,
 * for the hardware checklist's crash checks. It starts a thread in the
 * target at address 0, so the target takes an access violation and goes
 * down through its own unhandled-exception path and WER. The product has
 * no crash knob; this tool ships in the test zip only, never in the
 * product zip (packaging/windows/build-zip.sh).
 *
 * Exits 0 once the thread is started, 1 if it can't be, 2 on bad usage.
 */
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>

/* How long to wait for the target to end before saying it hasn't. */
#define WAIT_MS 10000

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: crash <pid>\n");
        return 2;
    }
    char *end = NULL;
    unsigned long pid = strtoul(argv[1], &end, 10);
    if (end == argv[1] || *end != '\0' || pid == 0) {
        fprintf(stderr, "crash: not a process id: %s\n", argv[1]);
        return 2;
    }

    DWORD access = PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                   PROCESS_VM_WRITE | PROCESS_VM_READ | SYNCHRONIZE;
    HANDLE process = OpenProcess(access, FALSE, (DWORD)pid);
    if (!process) {
        fprintf(stderr, "crash: can't open process %lu (Win32 error %lu)\n", pid, GetLastError());
        return 1;
    }
    /* Address 0: the new thread faults on its first instruction. */
    HANDLE thread = CreateRemoteThread(process, NULL, 0, (LPTHREAD_START_ROUTINE)0, NULL, 0, NULL);
    if (!thread) {
        fprintf(stderr, "crash: can't start a thread in process %lu (Win32 error %lu)\n", pid,
                GetLastError());
        CloseHandle(process);
        return 1;
    }
    CloseHandle(thread);
    printf("crash: started a thread at address 0 in process %lu\n", pid);

    /* Say how it ended, so the checklist can record it. */
    if (WaitForSingleObject(process, WAIT_MS) == WAIT_OBJECT_0) {
        DWORD code = 0;
        GetExitCodeProcess(process, &code);
        printf("crash: process %lu ended with exit code 0x%08lX\n", pid, (unsigned long)code);
    } else {
        printf("crash: process %lu is still running after %d s (WER may be showing a dialog)\n", pid,
               WAIT_MS / 1000);
    }
    fflush(stdout);
    CloseHandle(process);
    return 0;
}
