/*
 * The per-OS half of the CLI test seam (ADR 0012): temp dirs, processes,
 * sockets and threads. cli_harness.c and fake_source.c are shared and reach
 * the OS only through this header; Meson picks cli_harness_os_posix.c or
 * cli_harness_os_win32.c by host_machine.system().
 *
 * Paths are UTF-8 and may use '/' on every OS. Failures that leave a test
 * unable to go on print a line and exit 99 (Meson's "hard error").
 */
#ifndef BS_CLI_HARNESS_OS_H
#define BS_CLI_HARNESS_OS_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "cli_harness.h"

/* ---- Files ---------------------------------------------------------------- */

/* Makes a fresh, empty temp dir only this user can use; returns its path. */
char *cli_os_make_temp_dir(void);
/* Deletes the tree under `root` and `root` itself, even where a test took
 * permissions away. Never follows links out of the tree. */
void cli_os_delete_tree(const char *root);
/* Makes one dir (0700 on POSIX); true if it exists afterwards. */
bool cli_os_mkdir(const char *path);
/* Sets a file's POSIX mode bits (Windows: the read-only bit at most). */
void cli_os_chmod(const char *path, unsigned mode);
/* fopen, remove and rename for UTF-8 paths (Windows: _wfopen, _wremove,
 * _wrename, so a non-ASCII name means the same file under any ANSI code
 * page, as in a temp dir under C:\Users\Zoë). */
FILE *cli_os_fopen(const char *path, const char *mode);
int cli_os_remove(const char *path);
int cli_os_rename(const char *from, const char *to);
void cli_os_sleep_ms(int ms);

/* Fills in the env's folders under env->home: the XDG dirs on POSIX,
 * AppData on Windows, plus config_path, log_path and cache_dir; and
 * no_display's default. The shared code then makes home and runtime_dir. */
void cli_os_env_layout(cli_env *env);
/* The variables every child starts with, "NAME=value", NULL-terminated:
 * the env's folders (HOME and XDG_* on POSIX; USERPROFILE, APPDATA and
 * LOCALAPPDATA on Windows), a fixed PATH and locale, whatever the OS
 * needs to start a process at all, and on POSIX the test's own
 * ASAN_OPTIONS, UBSAN_OPTIONS and LSAN_OPTIONS when set. Free each string
 * and the array. */
char **cli_os_base_env(const cli_env *env);
/* How bigscreen shows `path` to the user (core's bs_path_display): the
 * identity on POSIX, '\' separators on Windows. */
char *cli_os_display_path(const char *path);
/* How this OS spells paths (core/util.h), as bigscreen's fs port does. */
bs_path_style cli_os_path_style(void);

/* ---- Processes ------------------------------------------------------------ */

typedef struct cli_os_proc cli_os_proc;

typedef struct cli_os_spawn_args {
    const char *bin;
    const char *const *argv; /* argv[0] is bin; NULL-terminated */
    char *const *envp;       /* the child's whole env block, NULL-terminated */
    /* NULL: that stream goes to a pipe, read with cli_os_proc_read_all.
     * Otherwise the file is created (or truncated) for it. */
    const char *out_path;
    const char *err_path;
} cli_os_spawn_args;

/* Starts a child with stdin from the null device and stdout/stderr as
 * asked. It inherits no other handle or fd of ours (POSIX: everything is
 * O_CLOEXEC; Windows: PROC_THREAD_ATTRIBUTE_HANDLE_LIST). */
cli_os_proc *cli_os_spawn(const cli_os_spawn_args *args);
/* Reads the child's stdout and stderr pipes until both reach EOF (both
 * at once, so neither can fill up and stall it); NUL-terminated. */
void cli_os_proc_read_all(cli_os_proc *p, char **out, char **err);
/* Waits up to timeout_ms (negative: forever) for the child to exit. False
 * on timeout; else *exit_code is its exit code, or -1 if a signal ended
 * it. Once it returns true, the child is reaped. */
bool cli_os_proc_wait(cli_os_proc *p, int timeout_ms, int *exit_code);
/* Asks it to close (SIGTERM; WM_CLOSE on Windows). */
void cli_os_proc_close(cli_os_proc *p);
/* Ends it at once (SIGKILL; TerminateProcess on Windows). */
void cli_os_proc_terminate(cli_os_proc *p);
/* Frees p; terminates and reaps the child first if it hasn't been waited. */
void cli_os_proc_free(cli_os_proc *p);

/* ---- Sockets and threads (the fake source) ------------------------------- */

/* A socket handle (an fd on POSIX, a SOCKET on Windows). */
typedef intptr_t cli_sock;
#define CLI_SOCK_NONE ((cli_sock)-1)

/* Listens on 127.0.0.1 on a free port; sets *port. */
cli_sock cli_os_listen(int *port);
/* The next connection, or CLI_SOCK_NONE on error. Reads on it time out
 * after timeout_ms. */
cli_sock cli_os_accept(cli_sock listener, int timeout_ms);
/* Connects to 127.0.0.1:port; CLI_SOCK_NONE if nothing listens. */
cli_sock cli_os_connect(int port);
/* As recv/send: bytes moved, 0 at EOF, negative on error or timeout. */
long cli_os_recv(cli_sock s, void *buf, long len);
long cli_os_send(cli_sock s, const void *buf, long len);
/* No more sending: the peer reads EOF after what was sent. */
void cli_os_shutdown_send(cli_sock s);
void cli_os_close(cli_sock s);
/* A port where nothing listens (bound, never listening, held until exit). */
int cli_os_free_port(void);

typedef struct cli_os_thread cli_os_thread;
cli_os_thread *cli_os_thread_start(void (*fn)(void *), void *arg);
/* Waits for it to finish and frees it. */
void cli_os_thread_join(cli_os_thread *t);

/* ---- Internal to the harness: cli_harness.c for the other files --------- */

/* Prints `what` (and errno's text) and exits 99. */
_Noreturn void cli_die(const char *what);
/* Makes `path` and any missing parents. */
void cli_mkdirs(const char *path);
/* Writes a whole file (making its dir), then sets its mode. */
void cli_write_file(const char *path, const char *contents, unsigned mode);
/* The OS half of a cli_spawn process (for cli_harness_posix.h). */
cli_os_proc *cli_proc_os(const cli_proc *p);
/* Stops a fake source and frees it (fake_source.c; at cli_env_free). */
void cli_source_stop(cli_source *source);

#endif
