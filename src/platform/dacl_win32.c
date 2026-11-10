/* The DACL classifier; see dacl_win32.h. */
#include "platform/dacl_win32.h"

#include <windows.h>

#include <aclapi.h>
#include <sddl.h>

#include "osfile/osfile_win32.h"

static bool trusted(PSID sid, PSID user, PSID owner)
{
    return (user && EqualSid(sid, user)) || (owner && EqualSid(sid, owner)) ||
           IsWellKnownSid(sid, WinLocalSystemSid) || IsWellKnownSid(sid, WinBuiltinAdministratorsSid);
}

bool bs_dacl_others_can_read(bool present, const void *dacl, const void *user, const void *owner)
{
    if (!present || !dacl)
        return true;
    const DWORD reads = FILE_READ_DATA | GENERIC_READ | GENERIC_ALL;
    PACL acl = (PACL)dacl;
    for (DWORD i = 0; i < acl->AceCount; i++) {
        ACE_HEADER *ace;
        if (!GetAce(acl, i, (void **)&ace))
            continue;
        /* The callback form has the same layout (mask, then the SID). */
        if (ace->AceType != ACCESS_ALLOWED_ACE_TYPE && ace->AceType != ACCESS_ALLOWED_CALLBACK_ACE_TYPE)
            continue;
        if (ace->AceFlags & INHERIT_ONLY_ACE)
            continue;
        ACCESS_ALLOWED_ACE *allow = (ACCESS_ALLOWED_ACE *)ace;
        if ((allow->Mask & reads) && !trusted(&allow->SidStart, (PSID)user, (PSID)owner))
            return true;
    }
    return false;
}

static bool classify(PSECURITY_DESCRIPTOR sd, const void *user)
{
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = NULL;
    PSID owner = NULL;
    if (!GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted))
        return false;
    if (!GetSecurityDescriptorOwner(sd, &owner, &defaulted))
        owner = NULL;
    return bs_dacl_others_can_read(present, dacl, user, owner);
}

int bs_dacl_sddl_others_can_read(const char *sddl, const char *user)
{
    PSECURITY_DESCRIPTOR sd = NULL;
    PSID sid = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(sddl, SDDL_REVISION_1, &sd, NULL))
        return -1;
    if (!ConvertStringSidToSidA(user, &sid)) {
        LocalFree(sd);
        return -1;
    }
    int readable = classify(sd, sid);
    LocalFree(sid);
    LocalFree(sd);
    return readable;
}

bool bs_dacl_file_others_can_read(const wchar_t *path)
{
    const void *user = bs_win32_user_sid();
    if (!user)
        return false; /* who "others" are is unknown: no warning */
    PSECURITY_DESCRIPTOR sd = NULL;
    if (GetNamedSecurityInfoW(path, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, NULL,
                              NULL, NULL, NULL, &sd) != ERROR_SUCCESS)
        return false;
    bool readable = classify(sd, user);
    LocalFree(sd);
    return readable;
}
