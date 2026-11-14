/* The DACL classifier behind fs_win32's others_can_read (dacl_win32.c), and
 * the private DACL fs_win32 gives what it creates 0600/0700.
 *
 * The classifier is fed SDDL strings first: that is what proves it, under
 * Wine and on the PC alike. Wine makes up a file's DACL from its Unix mode
 * (and the wrapper's umask 077 makes every new file owner-only), so the
 * real-file checks here are only those Wine does for real; the protected
 * DACL on creation is checked on the PC only. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include <aclapi.h>
#include <sddl.h>

#include "../test.h"
#include "core/util.h"
#include "osfile/osfile.h"
#include "osfile/osfile_win32.h"
#include "osfile_test_os.h"
#include "platform/dacl_win32.h"
#include "platform/platform.h"

#define USER "S-1-5-21-1111-2222-3333-1001"
#define OTHER "S-1-5-21-1111-2222-3333-1002"

static char *dir;
static const bs_fs_port *fs;

static bool under_wine(void)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    return ntdll && GetProcAddress(ntdll, "wine_get_version");
}

static void check_sddl(const char *sddl, int want, int line)
{
    int got = bs_dacl_sddl_others_can_read(sddl, USER);
    CHECK_AT(got == want, __FILE__, line, "%s: others_can_read %d, expected %d", sddl, got, want);
}

#define READABLE(sddl) check_sddl((sddl), 1, __LINE__)
#define PRIVATE(sddl) check_sddl((sddl), 0, __LINE__)

/* ---- The classifier, fed SDDL ------------------------------------------------- */

/* %APPDATA% (inherited from the profile: SYSTEM, Administrators and the
 * user) never warns, for the folder or a file in it. */
static void test_the_default_appdata_acl_is_private(void)
{
    PRIVATE("O:" USER "D:(A;OICIID;FA;;;SY)(A;OICIID;FA;;;BA)(A;OICIID;FA;;;" USER ")");
    PRIVATE("O:" USER "D:(A;ID;FA;;;SY)(A;ID;FA;;;BA)(A;ID;FA;;;" USER ")");
    /* The private DACL bigscreen writes itself. */
    PRIVATE("O:" USER "D:P(A;;FA;;;" USER ")(A;;FA;;;SY)(A;;FA;;;BA)");
}

/* A new folder under C:\ inherits Users read and execute and Authenticated
 * Users modify, so a key file there warns. */
static void test_an_inherited_c_drive_folder_is_readable(void)
{
    READABLE("O:" USER "D:(A;ID;FA;;;BA)(A;ID;FA;;;SY)(A;ID;0x1200a9;;;BU)(A;ID;0x1301bf;;;AU)");
    READABLE("O:" USER "D:(A;OICIID;FA;;;BA)(A;OICIIOID;GA;;;BA)(A;OICIID;FA;;;SY)(A;OICIIOID;GA;;;SY)"
             "(A;OICIID;0x1200a9;;;BU)(A;ID;0x1301bf;;;AU)(A;OICIIOID;SDGXGWGR;;;AU)");
    /* Users only: read and execute alone is enough. */
    READABLE("O:" USER "D:(A;ID;FA;;;" USER ")(A;ID;0x1200a9;;;BU)");
}

/* No DACL at all lets everyone in. */
static void test_a_null_dacl_is_readable(void)
{
    CHECK(bs_dacl_others_can_read(true, NULL, NULL, NULL));
    CHECK(bs_dacl_others_can_read(false, NULL, NULL, NULL));
    READABLE("O:" USER); /* no D: part: no DACL */
    /* Wine parses NO_ACCESS_CONTROL into an empty DACL (which denies
     * everyone) rather than a NULL one, so it is a PC check. */
    if (!under_wine())
        READABLE("O:" USER "D:NO_ACCESS_CONTROL");
}

static void test_everyone_read_is_readable(void)
{
    READABLE("O:" USER "D:(A;;FA;;;" USER ")(A;;FR;;;WD)");
    READABLE("O:" USER "D:(A;;FA;;;" USER ")(A;;FR;;;" OTHER ")");
}

/* Administrators and SYSTEM are left out, as root is on Linux, and so are
 * the user and the owner. */
static void test_administrators_system_user_and_owner_are_trusted(void)
{
    PRIVATE("O:BAD:(A;;FA;;;BA)");
    PRIVATE("O:SYD:(A;;FA;;;SY)(A;;GA;;;BA)");
    PRIVATE("O:" OTHER "D:(A;;FA;;;" OTHER ")(A;;FA;;;" USER ")");
    PRIVATE("O:" USER "D:");
}

/* Deny entries are ignored: a deny for Everyone doesn't hide a Users
 * allow, and a deny alone grants nothing. */
static void test_deny_entries_are_ignored(void)
{
    PRIVATE("O:" USER "D:(D;;FA;;;WD)(A;;FA;;;" USER ")");
    READABLE("O:" USER "D:(D;;FR;;;BU)(A;;FR;;;BU)(A;;FA;;;" USER ")");
}

/* GENERIC_READ, FILE_READ_DATA and GENERIC_ALL each count; rights that
 * can't read the contents don't. */
static void test_generic_read_and_file_read_data_both_count(void)
{
    READABLE("O:" USER "D:(A;;GR;;;BU)");
    READABLE("O:" USER "D:(A;;0x1;;;BU)"); /* FILE_READ_DATA alone */
    READABLE("O:" USER "D:(A;;GA;;;BU)");
    READABLE("O:" USER "D:(A;;FA;;;BU)"); /* FILE_ALL_ACCESS holds FILE_READ_DATA */
    PRIVATE("O:" USER "D:(A;;0x120088;;;BU)"); /* attributes, EAs, READ_CONTROL */
    PRIVATE("O:" USER "D:(A;;GW;;;BU)");
    PRIVATE("O:" USER "D:(A;;FX;;;BU)");
}

/* Inherit-only entries are for what gets created inside a folder. */
static void test_inherit_only_entries_do_not_apply(void)
{
    PRIVATE("O:" USER "D:(A;;FA;;;" USER ")(A;OICIIO;GR;;;BU)");
}

static void test_bad_sddl_is_reported(void)
{
    CHECK_INT(bs_dacl_sddl_others_can_read("D:(nonsense", USER), -1);
    CHECK_INT(bs_dacl_sddl_others_can_read("D:", "not a sid"), -1);
}

/* ---- Real files --------------------------------------------------------------- */

static char *path_in(const char *name) { return bs_path_join(BS_PATH_WINDOWS, dir, name); }

static bool stat_readable(const char *path)
{
    bs_fs_stat st = {.others_can_read = true};
    CHECK_INT(fs->stat(fs->self, path, &st), 0);
    return st.others_can_read;
}

static char *user_sid_string(void)
{
    char *s = NULL;
    const void *sid = bs_win32_user_sid();
    CHECK(sid != NULL);
    if (!sid || !ConvertSidToStringSidA((PSID)sid, &s))
        return NULL;
    char *out = bs_xstrdup(s);
    LocalFree(s);
    return out;
}

/* Gives the file a DACL through its handle (SetNamedSecurityInfoW does
 * nothing under Wine; this does, there and on the PC). */
static bool set_dacl(const char *path, const char *dacl_sddl)
{
    wchar_t *w = bs_win32_wide_path(path);
    HANDLE h = CreateFileW(w, READ_CONTROL | WRITE_DAC, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, 0, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    PSECURITY_DESCRIPTOR sd = NULL;
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = NULL;
    bool ok = ConvertStringSecurityDescriptorToSecurityDescriptorA(dacl_sddl, SDDL_REVISION_1, &sd, NULL) &&
              GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) &&
              SetSecurityInfo(h, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                              NULL, NULL, dacl, NULL) == ERROR_SUCCESS;
    LocalFree(sd);
    CloseHandle(h);
    return ok;
}

static void test_a_new_file_is_not_readable_by_others(void)
{
    char *path = path_in("private.toml");
    CHECK_INT(fs->create_file(fs->self, path, "k", 1, 0600), 0);
    CHECK(!stat_readable(path));
    free(path);
}

static void test_a_file_shared_with_everyone_is_readable_by_others(void)
{
    char *path = path_in("shared.key");
    char *user = user_sid_string();
    CHECK_INT(fs->create_file(fs->self, path, "k", 1, 0600), 0);
    char *sddl = bs_xasprintf("D:(A;;FA;;;%s)(A;;FA;;;SY)(A;;FR;;;WD)", user ? user : "OW");
    CHECK(set_dacl(path, sddl));
    CHECK(stat_readable(path));
    free(sddl);
    sddl = bs_xasprintf("D:(A;;FA;;;%s)(A;;FA;;;SY)", user ? user : "OW");
    CHECK(set_dacl(path, sddl));
    CHECK(!stat_readable(path));
    free(sddl);
    free(user);
    free(path);
}

/* Folders aren't asked: only files hold keys. */
static void test_folders_are_never_readable_by_others(void)
{
    char *path = path_in("folder");
    CHECK_INT(fs->make_dirs(fs->self, path, 0755), 0);
    CHECK(!stat_readable(path));
    free(path);
}

/* What fs_win32 creates 0600/0700 gets a protected DACL (no inheritance);
 * other modes inherit. Wine ignores a new file's security descriptor
 * (beyond the Unix mode), so this is a PC check. */
static bool dacl_protected(const char *path, bool *readable)
{
    wchar_t *w = bs_win32_wide_path(path);
    PSECURITY_DESCRIPTOR sd = NULL;
    DWORD err = GetNamedSecurityInfoW(w, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                      NULL, NULL, NULL, NULL, &sd);
    CHECK_INT((int)err, 0);
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    if (!err)
        GetSecurityDescriptorControl(sd, &control, &revision);
    LocalFree(sd);
    *readable = bs_dacl_file_others_can_read(w);
    free(w);
    return control & SE_DACL_PROTECTED;
}

static void test_private_files_and_folders_get_a_protected_dacl(void)
{
    if (under_wine()) {
        fprintf(stderr, "  (under Wine: the protected DACL on creation is checked on the PC)\n");
        return;
    }
    bool readable = true;
    char *file = path_in("protected.toml");
    CHECK_INT(fs->create_file(fs->self, file, "k", 1, 0600), 0);
    CHECK(dacl_protected(file, &readable));
    CHECK(!readable);
    char *folder = path_in("protected/inner");
    CHECK_INT(fs->make_dirs(fs->self, folder, 0700), 0);
    CHECK(dacl_protected(folder, &readable));
    CHECK(!readable);
    /* The log (XC-13): appended, created private. */
    char *log = path_in("bigscreen.log");
    FILE *f = bs_osfile_open_append(log, 0600);
    CHECK(f != NULL);
    if (f)
        fclose(f);
    CHECK(dacl_protected(log, &readable));
    CHECK(!readable);
    free(log);
    char *inherits = path_in("inherits.txt");
    CHECK_INT(fs->create_file(fs->self, inherits, "k", 1, 0644), 0);
    CHECK(!dacl_protected(inherits, &readable));
    free(inherits);
    free(folder);
    free(file);
}

int main(void)
{
    fs = bs_win32_fs();
    RUN(test_the_default_appdata_acl_is_private);
    RUN(test_an_inherited_c_drive_folder_is_readable);
    RUN(test_a_null_dacl_is_readable);
    RUN(test_everyone_read_is_readable);
    RUN(test_administrators_system_user_and_owner_are_trusted);
    RUN(test_deny_entries_are_ignored);
    RUN(test_generic_read_and_file_read_data_both_count);
    RUN(test_inherit_only_entries_do_not_apply);
    RUN(test_bad_sddl_is_reported);
    dir = osfile_test_temp_dir();
    RUN(test_a_new_file_is_not_readable_by_others);
    RUN(test_a_file_shared_with_everyone_is_readable_by_others);
    RUN(test_folders_are_never_readable_by_others);
    RUN(test_private_files_and_folders_get_a_protected_dacl);
    osfile_test_remove_dir(dir);
    free(dir);
    return test_report();
}
