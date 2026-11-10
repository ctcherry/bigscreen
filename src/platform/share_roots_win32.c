/*
 * `bigscreen paths` share roots on Windows (share_roots_os.h): the network
 * drives from WNetOpenEnum (connected, then remembered), then the disk
 * shares NetShareEnum lists on each Catalog Source's host. A host given as
 * an IP address is first tried by its name from a reverse lookup ("vault"
 * from vault.lan): Windows users name SMB servers that way, and a stored
 * credential is tied to the name, not the IP. Not unit tested (Wine has no
 * real network shares); the hardware checklist covers it.
 */
#include "platform/share_roots_os.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <lm.h>
#include <winnetwk.h>

#include "core/log.h"
#include "core/util.h"
#include "osfile/osfile_win32.h"

/* "\\nas\media" -> "//nas/media". Free it; NULL if it can't be converted. */
static char *core_path(const wchar_t *w)
{
    char *utf8 = w ? bs_win32_utf8(w) : NULL;
    if (!utf8)
        return NULL;
    char *path = bs_path_internal(BS_PATH_WINDOWS, utf8);
    free(utf8);
    return path;
}

/* Disk connections in one WNet scope: lettered ones as drives of `kind`,
 * letterless ones ("net use \\nas\media") as shares. */
static void add_connections(DWORD scope, bs_share_root_kind kind, bs_share_roots *out)
{
    HANDLE h;
    DWORD err = WNetOpenEnumW(scope, RESOURCETYPE_DISK, 0, NULL, &h);
    if (err != NO_ERROR) {
        BS_LOG_I("paths", "Windows didn't list the network drives (error %lu).", (unsigned long)err);
        return;
    }
    DWORD size = 16 * 1024;
    NETRESOURCEW *buf = bs_xmalloc(size);
    for (;;) {
        DWORD count = (DWORD)-1, got = size;
        err = WNetEnumResourceW(h, &count, buf, &got);
        if (err == ERROR_MORE_DATA && got > size) {
            free(buf);
            buf = bs_xmalloc(size = got);
            continue;
        }
        if (err != NO_ERROR)
            break;
        for (DWORD i = 0; i < count; i++) {
            char *path = core_path(buf[i].lpRemoteName);
            char *letter = buf[i].lpLocalName && buf[i].lpLocalName[0] ? bs_win32_utf8(buf[i].lpLocalName) : NULL;
            if (path && bs_path_root_len(BS_PATH_WINDOWS, path) > 2 && path[0] == '/') {
                if (letter)
                    bs_share_roots_add(out, kind, path, letter);
                else
                    bs_share_roots_add(out, BS_SHARE_ROOT_HOST_SHARE, path, NULL);
            }
            free(letter);
            free(path);
        }
    }
    if (err != ERROR_NO_MORE_ITEMS)
        BS_LOG_I("paths", "Windows stopped listing the network drives (error %lu).", (unsigned long)err);
    free(buf);
    WNetCloseEnum(h);
}

static wchar_t *wide(const char *utf8)
{
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, NULL, 0);
    if (n <= 0)
        return NULL;
    wchar_t *w = bs_xmalloc((size_t)n * sizeof *w);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, w, n);
    return w;
}

/* The ordinary disk shares on `host` (no ADMIN$, C$ or IPC$), as
 * //<host>/<share>. A host with no file sharing (Sonarr in Docker on Linux,
 * say) just adds none. How many it added. */
static size_t add_shares(const char *host, bs_share_roots *out)
{
    size_t before = out->count;
    char *server = bs_xasprintf("\\\\%s", host);
    wchar_t *w = wide(server);
    free(server);
    if (!w)
        return 0;
    DWORD resume = 0;
    NET_API_STATUS st;
    do {
        BYTE *buf = NULL;
        DWORD read = 0, total = 0;
        st = NetShareEnum(w, 1, &buf, MAX_PREFERRED_LENGTH, &read, &total, &resume);
        if (st != NERR_Success && st != ERROR_MORE_DATA) {
            BS_LOG_I("paths", "Couldn't list the shares on %s (error %lu).", host, (unsigned long)st);
            break;
        }
        const SHARE_INFO_1 *info = (const SHARE_INFO_1 *)buf;
        for (DWORD i = 0; buf && i < read; i++) {
            /* The low byte is the type (STYPE_MASK, which llvm-mingw lacks). */
            if ((info[i].shi1_type & 0xff) != STYPE_DISKTREE || (info[i].shi1_type & STYPE_SPECIAL))
                continue;
            char *name = bs_win32_utf8(info[i].shi1_netname);
            if (name && *name) {
                char *path = bs_xasprintf("//%s/%s", host, name);
                bs_share_roots_add(out, BS_SHARE_ROOT_HOST_SHARE, path, NULL);
                free(path);
            }
            free(name);
        }
        if (buf)
            NetApiBufferFree(buf);
    } while (st == ERROR_MORE_DATA);
    free(w);
    return out->count - before;
}

/* The first label of the name an IP address reverse-resolves to ("vault"
 * from vault.lan), or NULL when it has none. Free it. */
static char *name_of_address(const char *ip)
{
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        return NULL;
    char *label = NULL;
    struct addrinfo hints = {.ai_flags = AI_NUMERICHOST, .ai_family = AF_UNSPEC}, *ai = NULL;
    if (getaddrinfo(ip, NULL, &hints, &ai) == 0 && ai) {
        char name[NI_MAXHOST];
        int err = getnameinfo(ai->ai_addr, (socklen_t)ai->ai_addrlen, name, sizeof name, NULL, 0, NI_NAMEREQD);
        if (err == 0)
            label = bs_host_first_label(name);
        else
            BS_LOG_I("paths", "%s has no name in DNS (error %d), so its shares are listed by address.", ip, err);
        freeaddrinfo(ai);
    }
    WSACleanup();
    return label;
}

/* A host's shares; for an IP address, by its name first and by the address
 * only when the name lists none. */
static void add_host_shares(const char *host, bs_share_roots *out)
{
    if (bs_host_is_ip_literal(host)) {
        char *name = name_of_address(host);
        size_t added = name ? add_shares(name, out) : 0;
        if (name)
            BS_LOG_I("paths", "%s is %s: %zu shares by that name.", host, name, added);
        free(name);
        if (added)
            return;
    }
    add_shares(host, out);
}

void bs_share_roots_os_find(const char *const *hosts, size_t host_count, bs_share_roots *out)
{
    add_connections(RESOURCE_CONNECTED, BS_SHARE_ROOT_DRIVE, out);
    add_connections(RESOURCE_REMEMBERED, BS_SHARE_ROOT_REMEMBERED, out);
    for (size_t i = 0; i < host_count; i++)
        add_host_shares(hosts[i], out);
}

void bs_share_roots_os_given(const char *path, bs_share_roots *out)
{
    size_t n = strlen(path);
    bool drive = (n == 2 || (n == 3 && path[2] == '/')) && path[1] == ':' &&
                 ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z'));
    if (drive) {
        wchar_t local[3] = {(wchar_t)(path[0] & ~0x20), L':', 0};
        wchar_t remote[1024];
        DWORD len = sizeof remote / sizeof *remote;
        if (WNetGetConnectionW(local, remote, &len) == NO_ERROR) {
            char *unc = core_path(remote);
            char letter[3] = {(char)(path[0] & ~0x20), ':', 0};
            if (unc) {
                bs_share_roots_add(out, BS_SHARE_ROOT_DRIVE, unc, letter);
                out->items[out->count - 1].given = true;
                free(unc);
                return;
            }
        }
    }
    bs_share_roots_add(out, BS_SHARE_ROOT_FOLDER, path, NULL);
    out->items[out->count - 1].given = true;
}
