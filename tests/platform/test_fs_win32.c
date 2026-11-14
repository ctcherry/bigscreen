/* The Win32 fs and clock ports (src/platform/fs_win32.c, clock_win32.c) and
 * their edge (src/osfile/osfile_win32.c): paths to UTF-16, Win32 errors to
 * the core's reasons. Runs under Wine and on the PC. An unreachable share
 * can't be made here, so its errors are checked through the mapping table;
 * the real thing is on the hardware checklist. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>
#include <windows.h>

#include <winioctl.h>

#include "../test.h"
#include "core/failure.h"
#include "core/fs_errors.h"
#include "core/util.h"
#include "osfile/osfile.h"
#include "osfile/osfile_win32.h"
#include "osfile_test_os.h"
#include "platform/platform.h"

static char *dir;
static const bs_fs_port *fs;

static char *path_in(const char *name) { return bs_path_join(BS_PATH_WINDOWS, dir, name); }

static void write_file(const char *path, const char *text)
{
    CHECK_INT(fs->create_file(fs->self, path, text, strlen(text), 0600), 0);
}

/* ---- The edge ----------------------------------------------------------------- */

static void check_wide(const char *in, const wchar_t *want)
{
    wchar_t *got = bs_win32_wide_path(in);
    CHECK_AT(got && wcscmp(got, want) == 0, __FILE__, __LINE__, "wide path of %s is %ls, expected %ls", in,
             got ? got : L"(null)", want);
    free(got);
}

static void test_paths_become_utf16_with_backslashes(void)
{
    check_wide("C:/Users/ann/bigscreen", L"C:\\Users\\ann\\bigscreen");
    check_wide("//nas/media/TV/S\xc3\xa9ries", L"\\\\nas\\media\\TV\\S\u00e9ries");
    check_wide("D:\\already\\back", L"D:\\already\\back");
    check_wide("//?/C:/x/../y", L"\\\\?\\C:\\x\\..\\y"); /* \\?\ is passed through */
    errno = 0;
    CHECK(bs_win32_wide_path("bad \xff utf-8") == NULL);
    CHECK_INT(errno, EINVAL);
}

static void test_long_paths_get_the_long_form(void)
{
    char *name = malloc(301);
    memset(name, 'a', 300);
    name[300] = '\0';
    char *local = bs_xasprintf("C:/x/%s", name);
    wchar_t *w = bs_win32_wide_path(local);
    CHECK(w && wcsncmp(w, L"\\\\?\\C:\\x\\aaa", 12) == 0);
    CHECK(w && wcslen(w) == 4 + strlen(local));
    free(w);
    char *unc = bs_xasprintf("//nas/media/%s", name);
    w = bs_win32_wide_path(unc);
    CHECK(w && wcsncmp(w, L"\\\\?\\UNC\\nas\\media\\aaa", 21) == 0);
    free(w);
    /* The long form isn't normalised by Windows, so "." and ".." go first. */
    char *dotted = bs_xasprintf("C:/x/./y/../%s", name);
    w = bs_win32_wide_path(dotted);
    CHECK(w && wcsncmp(w, L"\\\\?\\C:\\x\\aaa", 12) == 0);
    free(w);
    free(dotted);
    free(unc);
    free(local);
    free(name);
}

static void check_short(const char *in, const char *want)
{
    char *got = bs_win32_short_form(in);
    CHECK_AT(strcmp(got, want) == 0, __FILE__, __LINE__, "short form of %s is %s, expected %s", in, got, want);
    free(got);
}

/* PL-21: an exe started from a long path gets a data root that exists:
 * the \\?\ form is dropped for a drive and for UNC alike. */
static void test_paths_windows_gives_back_lose_the_long_form(void)
{
    check_short("\\\\?\\C:\\bigscreen\\bigscreen.exe", "C:\\bigscreen\\bigscreen.exe");
    check_short("\\\\?\\UNC\\nas\\apps\\bigscreen\\bigscreen.exe", "\\\\nas\\apps\\bigscreen\\bigscreen.exe");
    check_short("\\\\?\\unc\\nas\\apps\\b.exe", "\\\\nas\\apps\\b.exe");
    check_short("C:\\bigscreen\\bigscreen.exe", "C:\\bigscreen\\bigscreen.exe");
    check_short("\\\\nas\\apps\\b.exe", "\\\\nas\\apps\\b.exe");
    check_short("\\\\?\\Volume{0}\\b.exe", "\\\\?\\Volume{0}\\b.exe"); /* no shorter spelling */
}

static void check_errno(unsigned long code, int want, bs_failure reason)
{
    int got = bs_win32_errno(code);
    CHECK_AT(got == want, __FILE__, __LINE__, "Win32 error %lu maps to errno %d, expected %d", code, got, want);
    /* And the reason the core gives it, with the share root answering. */
    bs_failure r = bs_failure_from_errno(got, true);
    CHECK_AT(r == reason, __FILE__, __LINE__, "Win32 error %lu gives reason %s, expected %s", code, bs_failure_id(r),
             bs_failure_id(reason));
}

static void test_win32_errors_map_onto_the_core_reasons(void)
{
    check_errno(ERROR_FILE_NOT_FOUND, ENOENT, BS_FAILURE_NOT_FOUND);
    check_errno(ERROR_PATH_NOT_FOUND, ENOENT, BS_FAILURE_NOT_FOUND);
    check_errno(ERROR_INVALID_DRIVE, ENOENT, BS_FAILURE_NOT_FOUND);
    check_errno(ERROR_INVALID_NAME, ENOENT, BS_FAILURE_NOT_FOUND);
    check_errno(ERROR_DIRECTORY, ENOTDIR, BS_FAILURE_NOT_FOUND);
    check_errno(ERROR_ACCESS_DENIED, EACCES, BS_FAILURE_PERMISSION);
    check_errno(ERROR_SHARING_VIOLATION, EACCES, BS_FAILURE_PERMISSION);
    check_errno(ERROR_NETWORK_ACCESS_DENIED, EACCES, BS_FAILURE_PERMISSION);
    /* A share the server doesn't have: not found (winbox). */
    check_errno(ERROR_BAD_NET_NAME, ENOENT, BS_FAILURE_NOT_FOUND);
    check_errno(ERROR_CRC, EIO, BS_FAILURE_READ_ERROR);
    check_errno(ERROR_READ_FAULT, EIO, BS_FAILURE_READ_ERROR);
    check_errno(ERROR_GEN_FAILURE, EIO, BS_FAILURE_READ_ERROR);
    check_errno(ERROR_FILE_EXISTS, EEXIST, BS_FAILURE_READ_ERROR);
    check_errno(ERROR_DISK_FULL, ENOSPC, BS_FAILURE_READ_ERROR);
    check_errno(ERROR_FILENAME_EXCED_RANGE, ENAMETOOLONG, BS_FAILURE_READ_ERROR);
    CHECK_INT(bs_win32_errno(ERROR_SUCCESS), 0);
}

/* A failed sign-in to the share's server: its own code, the fs port's
 * BS_FS_ESIGNIN, worded by core/fs_errors.h. */
static void test_a_failed_sign_in_maps_to_its_own_code(void)
{
    const unsigned long codes[] = {ERROR_LOGON_FAILURE, ERROR_ACCOUNT_RESTRICTION, ERROR_ACCOUNT_DISABLED,
                                   ERROR_PASSWORD_EXPIRED};
    for (size_t i = 0; i < sizeof codes / sizeof *codes; i++)
        CHECK_AT(bs_win32_errno(codes[i]) == BS_FS_ESIGNIN, __FILE__, __LINE__, "Win32 error %lu isn't BS_FS_ESIGNIN",
                 codes[i]);
    CHECK_INT(BS_WIN32_ESIGNIN, BS_FS_ESIGNIN);
    /* On a share whose root answers, it isn't a file problem. */
    CHECK_INT(bs_failure_from_errno(BS_FS_ESIGNIN, false), BS_FAILURE_SHARE_UNAVAILABLE);
}

/* The four the PC met, through the port's words: the error winbox
 * gave for each (paths --share-root and --check), now each its own. */
static void check_words(unsigned long code, const char *path, const char *expected)
{
    int err = bs_win32_errno(code);
    bs_fs_why_kind kind = bs_fs_why_kind_of(fs, path, err);
    char *why = bs_fs_why_text(fs->path_style, path, kind, err);
    CHECK_AT(strcmp(why, expected) == 0, __FILE__, __LINE__, "Win32 error %lu on %s reads \"%s\", expected \"%s\"",
             code, path, why, expected);
    free(why);
}

static void test_share_errors_read_accurately(void)
{
    check_words(ERROR_BAD_NET_NAME, "//Vault/NoSuchShare", "isn't there (share \"NoSuchShare\" not found on Vault)");
    check_words(ERROR_BAD_NETPATH, "//Vault/Public", "can't be reached (server Vault not found or not answering)");
    check_words(ERROR_ACCESS_DENIED, "//Vault/Public", "can't be opened (permission denied)");
    check_words(ERROR_LOGON_FAILURE, "//Vault/Public", "can't be opened (Windows couldn't sign in to Vault)");
}

/* An unreachable share: its own errno. The core calls the share
 * unavailable when the share root doesn't answer (failure.h), and these
 * are what the root answers with when the NAS is off or the link drops. */
static void test_an_unreachable_share_maps_to_its_own_errno(void)
{
    const unsigned long codes[] = {
        ERROR_BAD_NETPATH,       ERROR_NETNAME_DELETED, ERROR_REM_NOT_LIST,
        ERROR_DEV_NOT_EXIST,     ERROR_UNEXP_NET_ERR,   ERROR_NETWORK_UNREACHABLE, ERROR_HOST_UNREACHABLE,
        ERROR_CONNECTION_ABORTED, ERROR_NO_NETWORK,     ERROR_SEM_TIMEOUT,      ERROR_HOST_DOWN,
    };
    for (size_t i = 0; i < sizeof codes / sizeof *codes; i++)
        CHECK_AT(bs_win32_errno(codes[i]) == EHOSTUNREACH, __FILE__, __LINE__, "Win32 error %lu isn't EHOSTUNREACH",
                 codes[i]);
    CHECK_INT(bs_failure_from_errno(EHOSTUNREACH, false), BS_FAILURE_SHARE_UNAVAILABLE);
}

/* ---- The fs port on a real disk ------------------------------------------------ */

static void test_the_port_says_windows_paths(void) { CHECK_INT(fs->path_style, BS_PATH_WINDOWS); }

static void test_stat_and_read_a_file(void)
{
    char *path = path_in("config.toml");
    write_file(path, "[sonarr]\n");
    bs_fs_stat st = {0};
    CHECK_INT(fs->stat(fs->self, path, &st), 0);
    CHECK(!st.is_dir);
    CHECK_INT(st.size, 9);
    char *data = NULL;
    size_t len = 0;
    CHECK_INT(fs->read_file(fs->self, path, &data, &len), 0);
    CHECK_STR(data, "[sonarr]\n");
    CHECK_INT(len, 9);
    free(data);
    CHECK_INT(fs->stat(fs->self, dir, &st), 0);
    CHECK(st.is_dir);
    CHECK_INT(fs->create_file(fs->self, path, "x", 1, 0600), EEXIST);
    CHECK_INT(fs->probe_readable(fs->self, path), 0);
    bs_osfile_remove(path);
    free(path);
}

static void test_missing_files_are_not_found(void)
{
    char *path = path_in("missing.mkv");
    char *below = path_in("missing/movie.mkv");
    bs_fs_stat st;
    char *data = NULL;
    size_t len;
    CHECK_INT(fs->stat(fs->self, path, &st), ENOENT);
    CHECK_INT(fs->stat(fs->self, below, &st), ENOENT);
    CHECK_INT(fs->read_file(fs->self, path, &data, &len), ENOENT);
    CHECK_INT(fs->probe_readable(fs->self, path), ENOENT);
    CHECK_INT(fs->probe_readable(fs->self, below), ENOENT);
    CHECK_INT(bs_failure_from_errno(fs->probe_readable(fs->self, below), true), BS_FAILURE_NOT_FOUND);
    free(below);
    free(path);
}

/* A file someone else has open with no sharing (a copy still running on
 * the NAS, say) is a permission problem, not a missing file. */
static void test_a_locked_file_is_permission_denied(void)
{
    char *path = path_in("locked.mkv");
    write_file(path, "video");
    wchar_t *w = bs_win32_wide_path(path);
    HANDLE h = CreateFileW(w, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(h != INVALID_HANDLE_VALUE);
    int err = fs->probe_readable(fs->self, path);
    CHECK_INT(err, EACCES);
    CHECK_INT(bs_failure_from_errno(err, true), BS_FAILURE_PERMISSION);
    char *data = NULL;
    size_t len;
    CHECK_INT(fs->read_file(fs->self, path, &data, &len), EACCES);
    if (h != INVALID_HANDLE_VALUE)
        CloseHandle(h);
    CHECK_INT(fs->probe_readable(fs->self, path), 0);
    free(w);
    bs_osfile_remove(path);
    free(path);
}

/* Reading a folder as a file fails, isn't "not found", and is EISDIR as
 * on POSIX (PL-21), not the permission problem CreateFileW says. */
static void test_reading_a_folder_is_an_error_but_not_missing(void)
{
    CHECK_INT(fs->probe_readable(fs->self, dir), EISDIR);
}

static void test_make_dirs_creates_every_level(void)
{
    char *deep = path_in("a/b/c");
    CHECK_INT(fs->make_dirs(fs->self, deep, 0700), 0);
    bs_fs_stat st;
    CHECK_INT(fs->stat(fs->self, deep, &st), 0);
    CHECK(st.is_dir);
    CHECK_INT(fs->make_dirs(fs->self, deep, 0700), 0); /* already there */
    char *trailing = path_in("a/b/d/");
    CHECK_INT(fs->make_dirs(fs->self, trailing, 0700), 0);
    char *file = path_in("a/file");
    write_file(file, "x");
    char *under = path_in("a/file/sub");
    CHECK(fs->make_dirs(fs->self, under, 0700) != 0);
    CHECK_INT(fs->make_dirs(fs->self, file, 0700), ENOTDIR);
    CHECK_INT(fs->probe_writable_dir(fs->self, deep), 0);
    char *missing = path_in("nope");
    CHECK_INT(fs->probe_writable_dir(fs->self, missing), ENOENT);
    free(missing);
    free(under);
    free(file);
    free(trailing);
    free(deep);
}

static void test_list_subdirs_lists_folders_only(void)
{
    char *root = path_in("TV");
    char *a = path_in("TV/S\xc3\xa9ries");
    char *b = path_in("TV/Shows");
    char *f = path_in("TV/readme.txt");
    CHECK_INT(fs->make_dirs(fs->self, a, 0700), 0);
    CHECK_INT(fs->make_dirs(fs->self, b, 0700), 0);
    write_file(f, "x");
    char **names = NULL;
    size_t count = 0;
    CHECK_INT(fs->list_subdirs(fs->self, root, &names, &count), 0);
    CHECK_INT(count, 2);
    bool seen_a = false, seen_b = false;
    for (size_t i = 0; i < count; i++) {
        seen_a |= strcmp(names[i], "S\xc3\xa9ries") == 0;
        seen_b |= strcmp(names[i], "Shows") == 0;
        free(names[i]);
    }
    free(names);
    CHECK(seen_a && seen_b);
    CHECK_INT(fs->list_subdirs(fs->self, f, &names, &count), ENOTDIR);
    char *missing = path_in("TV/nope");
    CHECK_INT(fs->list_subdirs(fs->self, missing, &names, &count), ENOENT);
    CHECK_INT(fs->list_subdirs(fs->self, b, &names, &count), 0); /* empty */
    CHECK_INT(count, 0);
    free(missing);
    free(f);
    free(b);
    free(a);
    free(root);
}

/* A junction at `link` to the folder `target` (FSCTL_SET_REPARSE_POINT;
 * the struct is the DDK's REPARSE_DATA_BUFFER's mount-point arm). */
static bool make_junction(const char *link, const char *target)
{
    wchar_t *wt = bs_win32_wide_path(target), full[1024], sub[1100];
    DWORD n = wt ? GetFullPathNameW(wt, 1024, full, NULL) : 0;
    free(wt);
    if (!n || n >= 1024)
        return false;
    swprintf(sub, 1100, L"\\??\\%ls", full);
    size_t sub_b = wcslen(sub) * 2, print_b = wcslen(full) * 2;
    struct {
        DWORD tag;
        WORD data_len, reserved, sub_off, sub_len, print_off, print_len;
        WCHAR path[2200];
    } buf = {.tag = IO_REPARSE_TAG_MOUNT_POINT,
             .sub_len = (WORD)sub_b,
             .print_off = (WORD)(sub_b + 2),
             .print_len = (WORD)print_b};
    memcpy(buf.path, sub, sub_b + 2);
    memcpy((char *)buf.path + sub_b + 2, full, print_b + 2);
    buf.data_len = (WORD)(8 + sub_b + 2 + print_b + 2);
    wchar_t *wl = bs_win32_wide_path(link);
    bool ok = wl && CreateDirectoryW(wl, NULL);
    HANDLE h = ok ? CreateFileW(wl, GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, NULL)
                  : INVALID_HANDLE_VALUE;
    DWORD got = 0;
    ok = h != INVALID_HANDLE_VALUE &&
         DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, &buf, 8 + buf.data_len, NULL, 0, &got, NULL);
    if (h != INVALID_HANDLE_VALUE)
        CloseHandle(h);
    if (!ok && wl)
        RemoveDirectoryW(wl);
    free(wl);
    return ok;
}

/* PL-21: a DFS link or a junction is how a share's namespace reaches its
 * folders, so list_subdirs lists reparse-point folders; a symbolic link
 * is skipped, as fs_posix skips symlinks. Each kind is checked where this
 * Windows (or Wine) lets the test make one. */
static void test_list_subdirs_lists_junctions_not_symlinks(void)
{
    char *root = path_in("NS");
    char *real = path_in("NS/Real");
    char *junction = path_in("NS/Junction");
    char *link = path_in("NS/Link");
    CHECK_INT(fs->make_dirs(fs->self, real, 0700), 0);
    bool has_junction = make_junction(junction, real);
    wchar_t *wl = bs_win32_wide_path(link), *wr = bs_win32_wide_path(real);
    bool has_link = CreateSymbolicLinkW(wl, wr, SYMBOLIC_LINK_FLAG_DIRECTORY | 0x2 /* unprivileged */) != 0;
    free(wl);
    free(wr);
    if (!has_junction)
        fprintf(stderr, "  (can't make a junction here (error %lu): checked on the PC)\n", GetLastError());
    if (!has_link)
        fprintf(stderr, "  (can't make a symbolic link here: checked on the PC)\n");
    char **names = NULL;
    size_t count = 0;
    CHECK_INT(fs->list_subdirs(fs->self, root, &names, &count), 0);
    bool seen_real = false, seen_junction = false, seen_link = false;
    for (size_t i = 0; i < count; i++) {
        seen_real |= strcmp(names[i], "Real") == 0;
        seen_junction |= strcmp(names[i], "Junction") == 0;
        seen_link |= strcmp(names[i], "Link") == 0;
        free(names[i]);
    }
    free(names);
    CHECK(seen_real);
    CHECK(seen_junction == has_junction);
    CHECK(!seen_link);
    free(link);
    free(junction);
    free(real);
    free(root);
}

/* Paths past MAX_PATH work: folders, files and an atomic replace. */
static void test_long_paths_work_end_to_end(void)
{
    char *seg = malloc(81);
    memset(seg, 'd', 80);
    seg[80] = '\0';
    char *deep = bs_xasprintf("%s/%s/%s/%s/%s", dir, seg, seg, seg, seg);
    CHECK(strlen(deep) > MAX_PATH);
    CHECK_INT(fs->make_dirs(fs->self, deep, 0700), 0);
    char *file = bs_path_join(BS_PATH_WINDOWS, deep, "movie.nfo");
    write_file(file, "old");
    bs_osfile_replace r;
    CHECK_INT(bs_osfile_replace_begin(&r, file, 0644), 0);
    if (r.file) {
        fputs("new", r.file);
        CHECK_INT(bs_osfile_replace_commit(&r, true), 0);
    }
    char *data = NULL;
    size_t len;
    CHECK_INT(fs->read_file(fs->self, file, &data, &len), 0);
    CHECK_STR(data, "new");
    free(data);
    CHECK_INT(bs_osfile_remove(file), 0);
    free(file);
    free(deep);
    free(seg);
}

static void deliver(void *ctx, uint64_t id, const bs_fs_probe_result *result)
{
    bs_fs_probe_result *answers = ctx;
    answers[id] = *result;
}

/* Waits up to 5 s for `want` answers. */
static size_t drain_answers(bs_fs_probe_result *answers, size_t want)
{
    size_t got = 0;
    for (int i = 0; i < 500 && got < want; i++) {
        got += bs_fs_probe_drain(deliver, answers);
        if (got < want)
            Sleep(10);
    }
    return got;
}

static void test_probe_start_answers_from_a_thread(void)
{
    char *there = path_in("there.mkv");
    char *gone = path_in("gone.mkv");
    write_file(there, "v");
    bs_fs_probe_result answers[2] = {{.err = -1}, {.err = -1}};
    fs->probe_start(fs->self, there, dir, 0);
    fs->probe_start(fs->self, gone, NULL, 1);
    CHECK_INT(drain_answers(answers, 2), 2);
    CHECK_INT(answers[0].err, 0);
    CHECK(answers[0].share_up);
    CHECK_INT(answers[0].root_err, -1);
    CHECK_INT(answers[1].err, ENOENT);
    CHECK(!answers[1].share_up); /* no share root: down */
    bs_osfile_remove(there);
    free(gone);
    free(there);
}

/* The share's state comes with the file's error, decided on the probe
 * thread: a missing file under a folder that exists is the file, not the
 * share; a missing file on an empty share root is the share. */
static void test_probe_start_reports_the_share_with_the_file(void)
{
    char *root = path_in("share");
    char *movies = bs_path_join(BS_PATH_WINDOWS, root, "Movies");
    CHECK_INT(fs->make_dirs(fs->self, movies, 0700), 0);
    char *missing = bs_path_join(BS_PATH_WINDOWS, movies, "gone.mkv");
    char *empty = path_in("empty");
    CHECK_INT(fs->make_dirs(fs->self, empty, 0700), 0);
    char *on_empty = bs_path_join(BS_PATH_WINDOWS, empty, "Dune/dune.mkv");
    bs_fs_probe_result answers[2] = {{.err = -1}, {.err = -1}};
    fs->probe_start(fs->self, missing, root, 0);
    fs->probe_start(fs->self, on_empty, empty, 1);
    CHECK_INT(drain_answers(answers, 2), 2);
    CHECK_INT(answers[0].err, ENOENT);
    CHECK(answers[0].share_up);
    CHECK_INT(answers[0].root_err, 0);
    CHECK_INT(answers[1].err, ENOENT);
    CHECK(!answers[1].share_up);
    free(on_empty);
    free(empty);
    free(missing);
    free(movies);
    free(root);
}

/* ---- The clock ------------------------------------------------------------------- */

static void test_the_clock_is_monotonic_and_on_unix_time(void)
{
    const bs_clock_port *clock = bs_win32_clock();
    int64_t a = clock->monotonic_ms(clock->self);
    Sleep(30);
    int64_t b = clock->monotonic_ms(clock->self);
    CHECK(b - a >= 20 && b - a < 5000);
    int64_t wall = clock->wall_ms(clock->self);
    int64_t now = (int64_t)time(NULL) * 1000;
    CHECK(wall > now - 5000 && wall < now + 5000);
}

int main(void)
{
    fs = bs_win32_fs();
    dir = osfile_test_temp_dir();
    RUN(test_paths_become_utf16_with_backslashes);
    RUN(test_long_paths_get_the_long_form);
    RUN(test_paths_windows_gives_back_lose_the_long_form);
    RUN(test_win32_errors_map_onto_the_core_reasons);
    RUN(test_an_unreachable_share_maps_to_its_own_errno);
    RUN(test_a_failed_sign_in_maps_to_its_own_code);
    RUN(test_share_errors_read_accurately);
    RUN(test_the_port_says_windows_paths);
    RUN(test_stat_and_read_a_file);
    RUN(test_missing_files_are_not_found);
    RUN(test_a_locked_file_is_permission_denied);
    RUN(test_reading_a_folder_is_an_error_but_not_missing);
    RUN(test_make_dirs_creates_every_level);
    RUN(test_list_subdirs_lists_folders_only);
    RUN(test_list_subdirs_lists_junctions_not_symlinks);
    RUN(test_long_paths_work_end_to_end);
    RUN(test_probe_start_answers_from_a_thread);
    RUN(test_probe_start_reports_the_share_with_the_file);
    RUN(test_the_clock_is_monotonic_and_on_unix_time);
    osfile_test_remove_dir(dir);
    free(dir);
    return test_report();
}
