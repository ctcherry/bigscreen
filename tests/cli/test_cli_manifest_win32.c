/* bigscreen.exe's resources as Windows reads them (Windows only): the
 * embedded manifest and the version info. Wine starts an exe whatever its
 * manifest says, but real Windows refuses one whose assemblyIdentity
 * version isn't four numbers (error 14001, ERROR_SXS_CANT_GEN_ACTCTX), as
 * happened when an unconfigured "@VERSION4@" was embedded. So this reads
 * the resources themselves: no "@NAME@" left by configure_file, a
 * four-part version, and the settings the spec asks for. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "../test.h"
#include "cli_harness.h"

static wchar_t *bin_path(void)
{
    const char *bin = getenv("BIGSCREEN_BIN");
    if (!bin) {
        fprintf(stderr, "BIGSCREEN_BIN is not set\n");
        exit(99);
    }
    static wchar_t w[MAX_PATH * 2];
    if (!MultiByteToWideChar(CP_UTF8, 0, bin, -1, w, MAX_PATH * 2)) {
        fprintf(stderr, "bad BIGSCREEN_BIN\n");
        exit(99);
    }
    return w;
}

/* Text with a configure_file placeholder left in it: "@" + letters, digits
 * or '_' + "@". */
static bool has_placeholder(const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (s[i] != '@')
            continue;
        size_t j = i + 1;
        while (j < n && (s[j] == '_' || (s[j] >= 'A' && s[j] <= 'Z') || (s[j] >= 'a' && s[j] <= 'z') ||
                         (s[j] >= '0' && s[j] <= '9')))
            j++;
        if (j > i + 1 && j < n && s[j] == '@')
            return true;
    }
    return false;
}

/* "1.2.3.4": four numbers of at most five digits, each at most 65535. */
static bool four_part_version(const char *v, size_t n)
{
    int parts = 0;
    size_t i = 0;
    while (i < n) {
        long value = 0;
        size_t digits = 0;
        while (i < n && v[i] >= '0' && v[i] <= '9' && digits < 6) {
            value = value * 10 + (v[i] - '0');
            i++;
            digits++;
        }
        if (!digits || value > 65535)
            return false;
        parts++;
        if (i == n)
            break;
        if (v[i] != '.')
            return false;
        i++;
    }
    return parts == 4 && i == n;
}

static void test_the_manifest_is_configured_and_valid(void)
{
    HMODULE m = LoadLibraryExW(bin_path(), NULL, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    CHECK(m != NULL);
    if (!m)
        return;
    HRSRC r = FindResourceW(m, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(24)); /* RT_MANIFEST */
    CHECK(r != NULL);
    if (r) {
        DWORD n = SizeofResource(m, r);
        const char *text = LockResource(LoadResource(m, r));
        CHECK(text && n > 0);
        if (text && n > 0) {
            char *copy = bs_xstrndup(text, n);
            CHECK(!has_placeholder(copy, n));
            /* The version in <assemblyIdentity ... version="..."/>. */
            const char *id = strstr(copy, "<assemblyIdentity");
            const char *ver = id ? strstr(id, "version=\"") : NULL;
            const char *end = ver ? strchr(ver + 9, '"') : NULL;
            CHECK(end != NULL);
            if (end)
                CHECK(four_part_version(ver + 9, (size_t)(end - (ver + 9))));
            CHECK_CONTAINS(copy, "UTF-8</activeCodePage>");
            CHECK_CONTAINS(copy, "true</longPathAware>");
            CHECK_CONTAINS(copy, "PerMonitorV2");
            CHECK_CONTAINS(copy, "{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"); /* Windows 10 */
            free(copy);
        }
    }
    FreeLibrary(m);
}

static void test_the_version_info_is_filled_in(void)
{
    const wchar_t *bin = bin_path();
    DWORD handle = 0;
    DWORD size = GetFileVersionInfoSizeW(bin, &handle);
    CHECK(size > 0);
    if (!size)
        return;
    void *data = malloc(size);
    CHECK(GetFileVersionInfoW(bin, 0, size, data));
    VS_FIXEDFILEINFO *fixed = NULL;
    UINT len = 0;
    CHECK(VerQueryValueW(data, L"\\", (void **)&fixed, &len) && fixed);
    if (fixed) {
        CHECK(fixed->dwSignature == 0xFEEF04BD);
        CHECK(fixed->dwFileVersionMS != 0 || fixed->dwFileVersionLS != 0);
    }
    wchar_t *value = NULL;
    CHECK(VerQueryValueW(data, L"\\StringFileInfo\\040904b0\\FileVersion", (void **)&value, &len) && value);
    if (value) {
        char narrow[128];
        WideCharToMultiByte(CP_UTF8, 0, value, -1, narrow, sizeof narrow, NULL, NULL);
        CHECK(narrow[0] >= '0' && narrow[0] <= '9');
        CHECK(!has_placeholder(narrow, strlen(narrow)));
    }
    free(data);
}

int main(void)
{
    RUN(test_the_manifest_is_configured_and_valid);
    RUN(test_the_version_info_is_filled_in);
    return test_report();
}
