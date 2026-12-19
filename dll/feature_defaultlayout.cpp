// RTShell 2.0 stuff - default Start menu layout

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <propkey.h>
#include <knownfolders.h>
#include <string>
#include <vector>

#include "common/rt_common.h"
#include "common/rt_payload.h"

namespace
{
const wchar_t kUserKey[] = L"Software\\RTShell";
const wchar_t kAdvanced[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";

// set left column - the start menu pinned list as in rt u3 defaults
// a 100% default menu looks like shit
const CLSID kClsidStartMenuPin = {0xA2A9545D, 0xA0C2, 0x42B4, {0x97, 0x08, 0xA0, 0xB2, 0xBA, 0xDD, 0x77, 0xC8}};
const IID kIidPinnedList = {0x41B08956, 0xE129, 0x4F2B, {0xBE, 0x8F, 0x8D, 0x42, 0x0C, 0xB4, 0x42, 0x82}};

struct IPinnedListPriv : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE EnumObjects(IEnumFullIDList** out) = 0;            
    virtual HRESULT STDMETHODCALLTYPE Modify(PCIDLIST_ABSOLUTE unpin, PCIDLIST_ABSOLUTE pin) = 0;  
    virtual HRESULT STDMETHODCALLTYPE Slot5() = 0;
    virtual HRESULT STDMETHODCALLTYPE Slot6() = 0;
    virtual HRESULT STDMETHODCALLTYPE Slot7() = 0;
    virtual HRESULT STDMETHODCALLTYPE Slot8() = 0;
    virtual HRESULT STDMETHODCALLTYPE IsPinned(PCIDLIST_ABSOLUTE pidl) = 0;  
};

// explorer's table (same order): value name, known folder, path under it / app id
struct PlaceEntry
{
    const wchar_t* value;
    GUID folder;
    const wchar_t* sub;  
};
const GUID kFolderAppsFolder = {0x1E87508D, 0x89C2, 0x42F0, {0x8A, 0x7E, 0x64, 0x5A, 0x0F, 0x50, 0xCA, 0x58}};
const PlaceEntry kPlaces[] = {
    {L"Start_ShowControlPanel", FOLDERID_Programs, L"System Tools\\Control Panel.lnk"},
    {L"Start_ShowDefaultPrograms", FOLDERID_Programs, L"System Tools\\Default Apps.lnk"},
    {L"Start_ShowDevices", FOLDERID_Programs, L"System Tools\\Devices.lnk"},
    {L"Start_ShowDocuments", FOLDERID_Documents, nullptr},
    {L"Start_ShowDownloads", FOLDERID_Downloads, nullptr},
    {L"Start_ShowHelp", kFolderAppsFolder, L"Microsoft.HelpAndTips_8wekyb3d8bbwe!HelpAndTips"},
    {L"Start_ShowHomegroup", FOLDERID_HomeGroup, nullptr},
    {L"Start_ShowMusic", FOLDERID_Music, nullptr},
    {L"Start_ShowNetwork", FOLDERID_NetworkFolder, nullptr},
    {L"Start_ShowPCSettings", kFolderAppsFolder,
     L"windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel"},
    {L"Start_ShowPersonal", FOLDERID_Profile, nullptr},
    {L"Start_ShowPictures", FOLDERID_Pictures, nullptr},
    {L"Start_ShowThisPC", FOLDERID_ComputerFolder, nullptr},
    {L"Start_ShowVideos", FOLDERID_Videos, nullptr},
};
// new defaults, in rtu3 order (top to bottom)
const wchar_t* const kDefaultPlaces[] = {L"Start_ShowDocuments", L"Start_ShowPictures",
                                         L"Start_ShowControlPanel", L"Start_ShowThisPC"};

PIDLIST_ABSOLUTE PlacePidlIn(const GUID& folder, const PlaceEntry& e)
{
    PIDLIST_ABSOLUTE root = nullptr;
    if (FAILED(SHGetKnownFolderIDList(folder, KF_FLAG_DEFAULT, nullptr, &root)) || !root)
        return nullptr;
    if (!e.sub)
        return root;
    PIDLIST_ABSOLUTE full = nullptr;
    IShellFolder* sf = nullptr;
    if (SUCCEEDED(SHBindToObject(nullptr, root, nullptr, IID_PPV_ARGS(&sf))) && sf)
    {
        PIDLIST_RELATIVE rel = nullptr;
        if (SUCCEEDED(sf->ParseDisplayName(nullptr, nullptr, const_cast<LPWSTR>(e.sub), nullptr,
                                           &rel, nullptr)) && rel)
        {
            full = ILCombine(root, rel);
            CoTaskMemFree(rel);
        }
        sf->Release();
    }
    CoTaskMemFree(root);
    return full;
}

PIDLIST_ABSOLUTE PlacePidl(const PlaceEntry& e)
{
    PIDLIST_ABSOLUTE p = PlacePidlIn(e.folder, e);
    if (!p && e.sub && IsEqualGUID(e.folder, FOLDERID_Programs))
    {
        p = PlacePidlIn(FOLDERID_CommonPrograms, e);
        rt::Log(L"Default layout: %s not in the user's Programs, all-users: %s", e.sub,
                p ? L"found" : L"missing");
    }
    return p;
}

HRESULT SafeEnumPinned(IPinnedListPriv* pl, IEnumFullIDList** out)
{
    *out = nullptr;
    __try
    {
        return pl->EnumObjects(out);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        *out = nullptr;
        return E_UNEXPECTED;
    }
}

void ApplyPinnedList()
{
    IPinnedListPriv* pl = nullptr;
    HRESULT hr = CoCreateInstance(kClsidStartMenuPin, nullptr, CLSCTX_INPROC_SERVER, kIidPinnedList,
                                  (void**)&pl);
    if (FAILED(hr) || !pl)
    {
        rt::Log(L"Default layout: StartMenuPin unavailable hr=0x%08X", (unsigned)hr);
        return;
    }

    int removed = 0;
    IEnumFullIDList* en = nullptr;
    if (SUCCEEDED(SafeEnumPinned(pl, &en)) && en)
    {
        std::vector<PIDLIST_ABSOLUTE> all;
        PIDLIST_ABSOLUTE p = nullptr;
        ULONG got = 0;
        while (en->Next(1, &p, &got) == S_OK && got == 1)
            all.push_back(p);
        en->Release();
        for (PIDLIST_ABSOLUTE q : all)
        {
            if (SUCCEEDED(pl->Modify(q, nullptr)))
                ++removed;
            CoTaskMemFree(q);
        }
    }
    else
    {
        for (const PlaceEntry& e : kPlaces)
            if (PIDLIST_ABSOLUTE q = PlacePidl(e))
            {
                if (pl->IsPinned(q) == S_OK && SUCCEEDED(pl->Modify(q, nullptr)))
                    ++removed;
                CoTaskMemFree(q);
            }
    }
    for (const PlaceEntry& e : kPlaces)
    {
        DWORD on = 0;
        for (const wchar_t* d : kDefaultPlaces)
            on |= (lstrcmpW(d, e.value) == 0);
        rt::RegWriteDword(HKEY_CURRENT_USER, kAdvanced, e.value, on);
    }
    int pinned = 0;
    for (const wchar_t* d : kDefaultPlaces)
        for (const PlaceEntry& e : kPlaces)
            if (lstrcmpW(d, e.value) == 0)
            {
                PIDLIST_ABSOLUTE q = PlacePidl(e);
                const HRESULT h = q ? pl->Modify(nullptr, q) : E_FAIL;
                rt::Log(L"Default layout: pin %s -> 0x%08X", e.value, (unsigned)h);
                pinned += SUCCEEDED(h);
                if (q)
                    CoTaskMemFree(q);
            }
    pl->Release();
    rt::Log(L"Default layout: pinned list reset (%d removed, %d pinned)", removed, pinned);
}

DWORD WINAPI LayoutThread(void*)
{
    Sleep(8000);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 0;
    DWORD stamp = 0;
    rt::RegReadDword(HKEY_LOCAL_MACHINE, rt::kRTShellKey, L"DefaultLayoutStamp", &stamp);
    rt::Log(L"Default layout: applying (install stamp %lu)", stamp);
    ApplyPinnedList();

    rt::RegWriteDword(HKEY_CURRENT_USER, kUserKey, L"DefaultLayoutApplied", stamp);
    CoUninitialize();
    return 0;
}
}  

namespace rt
{
bool DefaultLayout_Pending()
{
    // only the very first rtshell run for this user ever: the menu's own tile store doesnt exist yet.
    // reinstalls / updates / uninstall+install keep whatever the user made (uninstall leaves the store alone).
    // checked once, before twinui gets to create the file
    static int pending = -1;
    if (pending < 0)
    {
        PWSTR p = nullptr;
        std::wstring dir;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p)) && p)
            dir = std::wstring(p) + L"\\Microsoft\\Windows\\";
        CoTaskMemFree(p);
        bool any = dir.empty();
        for (const wchar_t* f : {L"appsFolder.menu.itemdata-ms", L"appsFolder.menu.itemdata-ms.bak"})
            any |= GetFileAttributesW((dir + f).c_str()) != INVALID_FILE_ATTRIBUTES;
        pending = any ? 0 : 1;
        Log(L"Default layout: menu tile store %s", any ? L"exists, layout left as is" : L"missing, first run - rt default layout");
    }
    return pending == 1;
}

bool Feature_DefaultLayout_Init()
{
    if (!DefaultLayout_Pending())
        return false;
    if (HANDLE t = CreateThread(nullptr, 0, LayoutThread, nullptr, 0, nullptr))
    {
        CloseHandle(t);
        return true;
    }
    return false;
}
}  
