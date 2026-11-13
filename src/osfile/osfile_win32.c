/* Platform file I/O on Windows; see osfile.h and osfile_win32.h. */
#include "osfile/osfile.h"
#include "osfile/osfile_os.h"
#include "osfile/osfile_win32.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <io.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include <sddl.h>

/* ---- The edge: paths and errors ---------------------------------------------- */

static void *xmalloc(size_t n)
{
    void *p = malloc(n);
    if (!p)
        abort();
    return p;
}

static void *xrealloc(void *old, size_t n)
{
    void *p = realloc(old, n);
    if (!p)
        abort();
    return p;
}

/* CreateDirectoryW's limit is MAX_PATH less room for an 8.3 name; longer
 * paths need \\?\. */
#define LONG_PATH (MAX_PATH - 12)

static wchar_t *long_form(const wchar_t *path)
{
    DWORD n = GetFullPathNameW(path, 0, NULL, NULL);
    if (!n)
        return NULL;
    wchar_t *full = xmalloc((size_t)n * sizeof *full);
    DWORD got = GetFullPathNameW(path, n, full, NULL);
    if (!got || got >= n) {
        free(full);
        return NULL;
    }
    bool unc = full[0] == L'\\' && full[1] == L'\\';
    const wchar_t *prefix = unc ? L"\\\\?\\UNC\\" : L"\\\\?\\";
    size_t plen = wcslen(prefix);
    const wchar_t *rest = unc ? full + 2 : full;
    size_t rlen = wcslen(rest);
    wchar_t *out = xmalloc((plen + rlen + 1) * sizeof *out);
    memcpy(out, prefix, plen * sizeof *out);
    memcpy(out + plen, rest, (rlen + 1) * sizeof *out);
    free(full);
    return out;
}

wchar_t *bs_win32_wide_path(const char *path)
{
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (n <= 0) {
        errno = EINVAL;
        return NULL;
    }
    wchar_t *w = xmalloc((size_t)n * sizeof *w);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, w, n);
    for (wchar_t *p = w; *p; p++)
        if (*p == L'/')
            *p = L'\\';
    /* Already a device or \\?\ path: used as it is. */
    if (w[0] == L'\\' && w[1] == L'\\' && (w[2] == L'?' || w[2] == L'.') && w[3] == L'\\')
        return w;
    if ((size_t)n - 1 < LONG_PATH)
        return w;
    wchar_t *lf = long_form(w);
    if (!lf)
        return w; /* let the API report what's wrong with it */
    free(w);
    return lf;
}

char *bs_win32_short_form(const char *path)
{
    const char *rest = path;
    bool unc = false;
    if (strncmp(path, "\\\\?\\", 4) == 0) {
        if (_strnicmp(path + 4, "UNC\\", 4) == 0) {
            rest = path + 8; /* server\share\... */
            unc = true;
        } else if (path[4] && path[5] == ':') {
            rest = path + 4;
        }
    }
    size_t len = strlen(rest) + 1;
    char *out = xmalloc(len + (unc ? 2 : 0));
    if (unc)
        memcpy(out, "\\\\", 2);
    memcpy(out + (unc ? 2 : 0), rest, len);
    return out;
}

char *bs_win32_utf8(const wchar_t *text)
{
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, NULL, 0, NULL, NULL);
    if (n <= 0) {
        errno = EINVAL;
        return NULL;
    }
    char *out = xmalloc((size_t)n);
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, out, n, NULL, NULL);
    return out;
}

int bs_win32_errno(unsigned long code)
{
    switch (code) {
    case ERROR_SUCCESS:
        return 0;
    /* Not found. */
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_DRIVE:
    case ERROR_INVALID_NAME:
    case ERROR_BAD_PATHNAME:
    case ERROR_NO_MORE_FILES:
    /* The server answered but has no share by that name. */
    case ERROR_BAD_NET_NAME:
        return ENOENT;
    case ERROR_DIRECTORY:
        return ENOTDIR;
    /* Permission denied. */
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
    case ERROR_PRIVILEGE_NOT_HELD:
    case ERROR_NETWORK_ACCESS_DENIED:
    case ERROR_CANT_ACCESS_FILE:
        return EACCES;
    /* Windows couldn't sign in to the share's server with the credentials
     * it has (wrong, stale, expired or for a disabled account). */
    case ERROR_LOGON_FAILURE:
    case ERROR_ACCOUNT_RESTRICTION:
    case ERROR_ACCOUNT_DISABLED:
    case ERROR_PASSWORD_EXPIRED:
        return BS_WIN32_ESIGNIN;
    /* The share can't be reached: the server is down or gone, the network
     * is, or the connection dropped. */
    case ERROR_BAD_NETPATH:
    case ERROR_NETNAME_DELETED:
    case ERROR_REM_NOT_LIST:
    case ERROR_DEV_NOT_EXIST:
    case ERROR_NETWORK_BUSY:
    case ERROR_UNEXP_NET_ERR:
    case ERROR_BAD_NET_RESP:
    case ERROR_NETWORK_UNREACHABLE:
    case ERROR_HOST_UNREACHABLE:
    case ERROR_CONNECTION_ABORTED:
    case ERROR_CONNECTION_REFUSED:
    case ERROR_CONNECTION_UNAVAIL:
    case ERROR_NO_NETWORK:
    case ERROR_NO_NET_OR_BAD_PATH:
    case ERROR_NOT_CONNECTED:
    case ERROR_SEM_TIMEOUT:
    case ERROR_HOST_DOWN:
        return EHOSTUNREACH;
    /* What the platform tells apart. */
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS:
        return EEXIST;
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL:
        return ENOSPC;
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY:
        return ENOMEM;
    case ERROR_FILENAME_EXCED_RANGE:
        return ENAMETOOLONG;
    case ERROR_DIR_NOT_EMPTY:
        return ENOTEMPTY;
    case ERROR_WRITE_PROTECT:
        return EROFS;
    case ERROR_TOO_MANY_OPEN_FILES:
        return EMFILE;
    case ERROR_INVALID_PARAMETER:
        return EINVAL;
    /* Read error: ERROR_CRC, ERROR_READ_FAULT, ERROR_GEN_FAILURE, ... */
    default:
        return EIO;
    }
}

/* ---- Private files and folders --------------------------------------------- */

static INIT_ONCE user_once = INIT_ONCE_STATIC_INIT;
static INIT_ONCE sd_once = INIT_ONCE_STATIC_INIT;
static PSID user_sid;
static PSECURITY_DESCRIPTOR private_file_sd, private_folder_sd;

static BOOL CALLBACK read_user(PINIT_ONCE once, void *param, void **ctx)
{
    (void)once, (void)param, (void)ctx;
    HANDLE token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return TRUE;
    DWORD n = 0;
    GetTokenInformation(token, TokenUser, NULL, 0, &n);
    TOKEN_USER *tu = n ? malloc(n) : NULL;
    if (tu && GetTokenInformation(token, TokenUser, tu, n, &n) && IsValidSid(tu->User.Sid)) {
        DWORD len = GetLengthSid(tu->User.Sid);
        user_sid = xmalloc(len);
        if (!CopySid(len, user_sid, tu->User.Sid)) {
            free(user_sid);
            user_sid = NULL;
        }
    }
    free(tu);
    CloseHandle(token);
    return TRUE;
}

const void *bs_win32_user_sid(void)
{
    InitOnceExecuteOnce(&user_once, read_user, NULL, NULL);
    return user_sid;
}

static PSECURITY_DESCRIPTOR sd_from(const wchar_t *format, const wchar_t *user)
{
    wchar_t sddl[256];
    PSECURITY_DESCRIPTOR sd = NULL;
    if (_snwprintf(sddl, sizeof sddl / sizeof *sddl, format, user) < 0 ||
        !ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, NULL))
        return NULL;
    return sd;
}

static BOOL CALLBACK build_sds(PINIT_ONCE once, void *param, void **ctx)
{
    (void)once, (void)param, (void)ctx;
    const void *sid = bs_win32_user_sid();
    wchar_t *user = NULL;
    if (!sid || !ConvertSidToStringSidW((PSID)sid, &user))
        return TRUE;
    /* D:P is a protected DACL: nothing is inherited from the parent. */
    private_file_sd = sd_from(L"D:P(A;;FA;;;%ls)(A;;FA;;;SY)(A;;FA;;;BA)", user);
    private_folder_sd = sd_from(L"D:P(A;OICI;FA;;;%ls)(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", user);
    LocalFree(user);
    return TRUE;
}

void *bs_win32_private_sd(bool folder)
{
    InitOnceExecuteOnce(&sd_once, build_sds, NULL, NULL);
    return folder ? private_folder_sd : private_file_sd;
}

/* ---- Streams ------------------------------------------------------------------ */

/* CreateFileW; the handle is not inheritable. `sd` (may be NULL) is the
 * new file's security descriptor. */
static FILE *open_stream(const char *path, DWORD access, DWORD share, DWORD disposition, int crt_flags,
                         const char *fmode, void *sd)
{
    wchar_t *w = bs_win32_wide_path(path);
    if (!w)
        return NULL;
    SECURITY_ATTRIBUTES sa = {.nLength = sizeof sa, .lpSecurityDescriptor = sd, .bInheritHandle = FALSE};
    HANDLE h = CreateFileW(w, access, share, sd ? &sa : NULL, disposition, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) {
        errno = bs_win32_errno(GetLastError());
        return NULL;
    }
    int fd = _open_osfhandle((intptr_t)h, crt_flags | _O_BINARY);
    if (fd < 0) {
        int err = errno;
        CloseHandle(h);
        errno = err;
        return NULL;
    }
    FILE *f = _fdopen(fd, fmode);
    if (!f) {
        int err = errno;
        _close(fd);
        errno = err;
    }
    return f;
}

/* Readers share everything, so a writer or a delete is never refused for
 * sharing. Windows may still refuse to replace a file while it is open
 * (MoveFileExW answers access denied), so a replace retries briefly;
 * readers are short. */
#define SHARE_ALL (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)

FILE *bs_osfile_open_read(const char *path)
{
    return open_stream(path, GENERIC_READ, SHARE_ALL, OPEN_EXISTING, _O_RDONLY, "rb", NULL);
}

FILE *bs_osfile_open_append(const char *path, unsigned mode)
{
    /* FILE_APPEND_DATA without FILE_WRITE_DATA: every write lands at the
     * end, even with another process appending too (the log). The DACL
     * applies only when the file is new (OPEN_ALWAYS). */
    void *sd = (mode & 077) ? NULL : bs_win32_private_sd(false);
    return open_stream(path, FILE_APPEND_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE, SHARE_ALL, OPEN_ALWAYS,
                       _O_WRONLY | _O_APPEND, "ab", sd);
}

/* A mode with no group or other bits (0600) gets the private DACL; any
 * other mode inherits the folder's ACL. */
FILE *bs_osfile_create_new(const char *path, unsigned mode)
{
    void *sd = (mode & 077) ? NULL : bs_win32_private_sd(false);
    return open_stream(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, CREATE_NEW, _O_WRONLY, "wb", sd);
}

/* ---- Atomic replace --------------------------------------------------------- */

static atomic_uint temp_counter;

int bs_osfile_replace_begin(bs_osfile_replace *r, const char *path, unsigned mode)
{
    *r = (bs_osfile_replace){0};
    size_t n = strlen(path) + 48;
    for (int attempt = 0; attempt < 100; attempt++) {
        char *tmp = xmalloc(n);
        snprintf(tmp, n, "%s.tmp-%lu-%u", path, (unsigned long)GetCurrentProcessId(),
                 atomic_fetch_add(&temp_counter, 1));
        FILE *f = bs_osfile_create_new(tmp, mode);
        if (f) {
            size_t len = strlen(path) + 1;
            r->file = f;
            r->tmp = tmp;
            r->path = memcpy(xmalloc(len), path, len);
            return 0;
        }
        int err = errno;
        free(tmp);
        if (err != EEXIST)
            return err;
    }
    return EEXIST;
}

static void release(bs_osfile_replace *r)
{
    free(r->tmp);
    free(r->path);
    *r = (bs_osfile_replace){0};
}

static void delete_file(const char *path)
{
    wchar_t *w = bs_win32_wide_path(path);
    if (w)
        DeleteFileW(w);
    free(w);
}

/* MoveFileExW over a file that is open (a reader, a virus scanner, the
 * search indexer) fails for as long as it stays open; try for a moment. */
static int move_over(const char *from, const char *to)
{
    wchar_t *wfrom = bs_win32_wide_path(from), *wto = bs_win32_wide_path(to);
    int err = 0;
    if (!wfrom || !wto) {
        err = errno;
    } else {
        for (int attempt = 0;; attempt++) {
            if (MoveFileExW(wfrom, wto, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                err = 0;
                break;
            }
            DWORD code = GetLastError();
            err = bs_win32_errno(code);
            if (attempt >= 10 || (code != ERROR_ACCESS_DENIED && code != ERROR_SHARING_VIOLATION))
                break;
            Sleep(10);
        }
    }
    free(wfrom);
    free(wto);
    return err;
}

int bs_osfile_replace_commit(bs_osfile_replace *r, bool sync)
{
    int err = 0;
    errno = 0;
    if (fflush(r->file) != 0 || ferror(r->file))
        err = errno ? errno : EIO;
    if (!err && sync && !FlushFileBuffers((HANDLE)_get_osfhandle(_fileno(r->file))))
        err = bs_win32_errno(GetLastError());
    if (fclose(r->file) != 0 && !err)
        err = errno;
    if (!err)
        err = move_over(r->tmp, r->path);
    if (err)
        delete_file(r->tmp);
    release(r);
    return err;
}

void bs_osfile_replace_abort(bs_osfile_replace *r)
{
    fclose(r->file);
    delete_file(r->tmp);
    release(r);
}

int bs_osfile_remove(const char *path)
{
    wchar_t *w = bs_win32_wide_path(path);
    if (!w)
        return errno;
    int err = DeleteFileW(w) ? 0 : bs_win32_errno(GetLastError());
    free(w);
    return err;
}

int bs_osfile_rename(const char *from, const char *to) { return move_over(from, to); }

int bs_osfile_size(const char *path, long long *size)
{
    wchar_t *w = bs_win32_wide_path(path);
    if (!w)
        return errno;
    WIN32_FILE_ATTRIBUTE_DATA a;
    BOOL ok = GetFileAttributesExW(w, GetFileExInfoStandard, &a);
    free(w);
    if (!ok)
        return bs_win32_errno(GetLastError());
    if (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        return EISDIR;
    *size = (long long)(((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow);
    return 0;
}

int bs_osfile_dir_usage(const char *dir, size_t *files, long long *bytes)
{
    *files = 0;
    *bytes = 0;
    size_t n = strlen(dir);
    char *pattern = xmalloc(n + 3);
    memcpy(pattern, dir, n);
    memcpy(pattern + n, "/*", 3);
    wchar_t *w = bs_win32_wide_path(pattern);
    free(pattern);
    if (!w)
        return errno;
    WIN32_FIND_DATAW e;
    HANDLE h = FindFirstFileW(w, &e);
    free(w);
    if (h == INVALID_HANDLE_VALUE)
        return bs_win32_errno(GetLastError());
    do {
        if (e.cFileName[0] == L'.' || (e.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
            continue;
        char *name = bs_win32_utf8(e.cFileName);
        bool temp = name && bs_osfile_is_temp(name);
        free(name);
        if (temp)
            continue;
        (*files)++;
        *bytes += (long long)(((uint64_t)e.nFileSizeHigh << 32) | e.nFileSizeLow);
    } while (FindNextFileW(h, &e));
    DWORD code = GetLastError();
    FindClose(h);
    return code == ERROR_NO_MORE_FILES ? 0 : bs_win32_errno(code);
}

int bs_osfile_list_files(const char *dir, bs_osfile_entry **entries, size_t *count)
{
    *entries = NULL;
    *count = 0;
    size_t n = strlen(dir);
    char *pattern = xmalloc(n + 3);
    memcpy(pattern, dir, n);
    memcpy(pattern + n, "/*", 3);
    wchar_t *w = bs_win32_wide_path(pattern);
    free(pattern);
    if (!w)
        return errno;
    WIN32_FIND_DATAW e;
    HANDLE h = FindFirstFileW(w, &e);
    free(w);
    if (h == INVALID_HANDLE_VALUE)
        return bs_win32_errno(GetLastError());
    size_t cap = 0;
    int err = 0;
    do {
        if (e.cFileName[0] == L'.' || (e.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
            continue;
        char *name = bs_win32_utf8(e.cFileName);
        if (!name)
            continue; /* not convertible: not one of ours */
        if (*count == cap) {
            cap = cap ? cap * 2 : 16;
            *entries = xrealloc(*entries, cap * sizeof **entries);
        }
        (*entries)[(*count)++] = (bs_osfile_entry){
            .name = name,
            .mtime = (int64_t)(((uint64_t)e.ftLastWriteTime.dwHighDateTime << 32) | e.ftLastWriteTime.dwLowDateTime),
        };
    } while (FindNextFileW(h, &e));
    DWORD code = GetLastError();
    FindClose(h);
    if (code != ERROR_NO_MORE_FILES)
        err = bs_win32_errno(code);
    if (err) {
        bs_osfile_list_free(*entries, *count);
        *entries = NULL;
        *count = 0;
    }
    return err;
}

void bs_osfile_list_free(bs_osfile_entry *entries, size_t count)
{
    for (size_t i = 0; i < count; i++)
        free(entries[i].name);
    free(entries);
}

/* ---- Positional I/O ------------------------------------------------------------ */

struct bs_osfile_fd {
    HANDLE h;
};

int bs_osfile_fd_open(const char *path, bool write, unsigned mode, bs_osfile_fd **out)
{
    *out = NULL;
    wchar_t *w = bs_win32_wide_path(path);
    if (!w)
        return errno;
    void *sd = write && !(mode & 077) ? bs_win32_private_sd(false) : NULL;
    SECURITY_ATTRIBUTES sa = {.nLength = sizeof sa, .lpSecurityDescriptor = sd, .bInheritHandle = FALSE};
    HANDLE h = CreateFileW(w, GENERIC_READ | (write ? GENERIC_WRITE : 0), SHARE_ALL, sd ? &sa : NULL,
                           write ? OPEN_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE)
        return bs_win32_errno(GetLastError());
    bs_osfile_fd *f = xmalloc(sizeof *f);
    f->h = h;
    *out = f;
    return 0;
}

void bs_osfile_fd_close(bs_osfile_fd *f)
{
    if (!f)
        return;
    CloseHandle(f->h);
    free(f);
}

static OVERLAPPED at(long long offset)
{
    OVERLAPPED ov = {0};
    ov.Offset = (DWORD)((uint64_t)offset & 0xffffffffu);
    ov.OffsetHigh = (DWORD)((uint64_t)offset >> 32);
    return ov;
}

#define IO_CHUNK (1u << 30) /* ReadFile and WriteFile take a DWORD length */

int bs_osfile_pread(bs_osfile_fd *f, void *buf, size_t len, long long offset, size_t *got)
{
    *got = 0;
    while (*got < len) {
        size_t want = len - *got;
        DWORD n = 0;
        OVERLAPPED ov = at(offset + (long long)*got);
        if (!ReadFile(f->h, (char *)buf + *got, want > IO_CHUNK ? IO_CHUNK : (DWORD)want, &n, &ov)) {
            DWORD code = GetLastError();
            if (code == ERROR_HANDLE_EOF)
                break;
            return bs_win32_errno(code);
        }
        if (n == 0)
            break;
        *got += n;
    }
    return 0;
}

int bs_osfile_pwrite(bs_osfile_fd *f, const void *buf, size_t len, long long offset)
{
    size_t done = 0;
    while (done < len) {
        size_t want = len - done;
        DWORD n = 0;
        OVERLAPPED ov = at(offset + (long long)done);
        if (!WriteFile(f->h, (const char *)buf + done, want > IO_CHUNK ? IO_CHUNK : (DWORD)want, &n, &ov))
            return bs_win32_errno(GetLastError());
        if (n == 0)
            return EIO;
        done += n;
    }
    return 0;
}

int bs_osfile_fd_size(bs_osfile_fd *f, long long *size)
{
    LARGE_INTEGER n;
    if (!GetFileSizeEx(f->h, &n))
        return bs_win32_errno(GetLastError());
    *size = (long long)n.QuadPart;
    return 0;
}

int bs_osfile_fd_truncate(bs_osfile_fd *f, long long size)
{
    FILE_END_OF_FILE_INFO eof = {.EndOfFile.QuadPart = size};
    return SetFileInformationByHandle(f->h, FileEndOfFileInfo, &eof, sizeof eof) ? 0
                                                                                 : bs_win32_errno(GetLastError());
}

int bs_osfile_fd_sync(bs_osfile_fd *f) { return FlushFileBuffers(f->h) ? 0 : bs_win32_errno(GetLastError()); }

int64_t bs_osfile_os_mtime_now(void)
{
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    return (int64_t)(((uint64_t)now.dwHighDateTime << 32) | now.dwLowDateTime);
}

int64_t bs_osfile_os_mtime_per_s(void) { return 10000000; }
