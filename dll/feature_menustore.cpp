// menu gets its own tile store like rtu3, appsFolder.itemdata-ms* -> appsFolder.menu.itemdata-ms*
// same for the default layout file, appsFolderLayout.bin -> appsFolderLayout-menu.bin

#include <windows.h>
#include <winternl.h>
#include <shlobj.h>
#include <oleauto.h>
#include <string>

#include "common/rt_common.h"
#include "common/rt_payload.h"

namespace
{
const wchar_t kStem[] = L"appsFolder.itemdata-ms";
const wchar_t kMenuStem[] = L"appsFolder.menu.itemdata-ms";
// start screen layout from an oem / customized image. windows takes it before the built in one, so the menu
// came up with the start screen tiles on such pcs. rt looks for its own -menu file here
const wchar_t kBin[] = L"appsFolderLayout.bin";
const wchar_t kMenuBin[] = L"appsFolderLayout-menu.bin";

struct FILE_RENAME_INFORMATION_T
{
    BOOLEAN ReplaceIfExists;
    HANDLE RootDirectory;
    ULONG FileNameLength;
    WCHAR FileName[1];
};
const int kFileRenameInformation = 10;
const int kFileLinkInformation = 11;

volatile LONG g_logged = 0;

// last path component starts with one of ours -> swap to the menu one
bool Rewrite(const wchar_t* name, size_t count, std::wstring* out)
{
    if (!name)
        return false;
    size_t start = count;
    while (start > 0 && name[start - 1] != L'\\' && name[start - 1] != L'/')
        --start;
    static const struct { const wchar_t* from; const wchar_t* to; size_t len; } kNames[] = {
        {kStem, kMenuStem, ARRAYSIZE(kStem) - 1},
        {kBin, kMenuBin, ARRAYSIZE(kBin) - 1},
    };
    for (const auto& k : kNames)
    {
        if (count - start < k.len || _wcsnicmp(name + start, k.from, k.len) != 0)
            continue;
        out->assign(name, start);
        out->append(k.to);
        out->append(name + start + k.len, count - start - k.len);
        return true;
    }
    return false;
}

// taskbar of this very explorer is up and twinui is in = the start screen store is loaded already
// (the tray window alone shows up way earlier)
bool TooLate()
{
    if (!GetModuleHandleW(L"twinui.dll"))
        return false;
    DWORD pid = 0;
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    return tray && GetWindowThreadProcessId(tray, &pid) && pid == GetCurrentProcessId();
}

struct Redirected
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING us;
    std::wstring buf;
};
bool Redirect(POBJECT_ATTRIBUTES oa, Redirected* r)
{
    if (!oa || !oa->ObjectName || !oa->ObjectName->Buffer)
        return false;
    if (!Rewrite(oa->ObjectName->Buffer, oa->ObjectName->Length / sizeof(WCHAR), &r->buf))
        return false;
    r->oa = *oa;
    r->us.Buffer = &r->buf[0];
    r->us.Length = (USHORT)(r->buf.size() * sizeof(WCHAR));
    r->us.MaximumLength = r->us.Length;
    r->oa.ObjectName = &r->us;
    if (InterlockedIncrement(&g_logged) <= 20)
        rt::Log(L"Menu store: '%.*s' -> '%s'", (int)(oa->ObjectName->Length / sizeof(WCHAR)),
                oa->ObjectName->Buffer, r->buf.c_str());
    return true;
}

using NtCreateFile_t = NTSTATUS(NTAPI*)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK,
                                        PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
using NtOpenFile_t = NTSTATUS(NTAPI*)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK,
                                      ULONG, ULONG);
using NtQueryAttributesFile_t = NTSTATUS(NTAPI*)(POBJECT_ATTRIBUTES, PVOID);
using NtDeleteFile_t = NTSTATUS(NTAPI*)(POBJECT_ATTRIBUTES);
using NtSetInformationFile_t = NTSTATUS(NTAPI*)(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, int);

NtCreateFile_t pNtCreateFile = nullptr;
NtOpenFile_t pNtOpenFile = nullptr;
NtQueryAttributesFile_t pNtQueryAttributesFile = nullptr;
NtQueryAttributesFile_t pNtQueryFullAttributesFile = nullptr;
NtDeleteFile_t pNtDeleteFile = nullptr;
NtSetInformationFile_t pNtSetInformationFile = nullptr;

NTSTATUS NTAPI Hook_NtCreateFile(PHANDLE h, ACCESS_MASK acc, POBJECT_ATTRIBUTES oa,
                                 PIO_STATUS_BLOCK io, PLARGE_INTEGER size, ULONG attr,
                                 ULONG share, ULONG disp, ULONG opts, PVOID ea, ULONG eaLen)
{
    Redirected r;
    if (Redirect(oa, &r))
        return pNtCreateFile(h, acc, &r.oa, io, size, attr, share, disp, opts, ea, eaLen);
    return pNtCreateFile(h, acc, oa, io, size, attr, share, disp, opts, ea, eaLen);
}

NTSTATUS NTAPI Hook_NtOpenFile(PHANDLE h, ACCESS_MASK acc, POBJECT_ATTRIBUTES oa,
                               PIO_STATUS_BLOCK io, ULONG share, ULONG opts)
{
    Redirected r;
    if (Redirect(oa, &r))
        return pNtOpenFile(h, acc, &r.oa, io, share, opts);
    return pNtOpenFile(h, acc, oa, io, share, opts);
}

NTSTATUS NTAPI Hook_NtQueryAttributesFile(POBJECT_ATTRIBUTES oa, PVOID info)
{
    Redirected r;
    return pNtQueryAttributesFile(Redirect(oa, &r) ? &r.oa : oa, info);
}

NTSTATUS NTAPI Hook_NtQueryFullAttributesFile(POBJECT_ATTRIBUTES oa, PVOID info)
{
    Redirected r;
    return pNtQueryFullAttributesFile(Redirect(oa, &r) ? &r.oa : oa, info);
}

NTSTATUS NTAPI Hook_NtDeleteFile(POBJECT_ATTRIBUTES oa)
{
    Redirected r;
    return pNtDeleteFile(Redirect(oa, &r) ? &r.oa : oa);
}

// renames/hardlinks onto the store (MoveFileEx, ReplaceFile, the tmp->store commit)
NTSTATUS NTAPI Hook_NtSetInformationFile(HANDLE h, PIO_STATUS_BLOCK io, PVOID info, ULONG len,
                                         int cls)
{
    if ((cls == kFileRenameInformation || cls == kFileLinkInformation) && info &&
        len >= sizeof(FILE_RENAME_INFORMATION_T))
    {
        auto* ri = (FILE_RENAME_INFORMATION_T*)info;
        std::wstring nn;
        if (Rewrite(ri->FileName, ri->FileNameLength / sizeof(WCHAR), &nn))
        {
            const ULONG bytes = (ULONG)(nn.size() * sizeof(WCHAR));
            const ULONG total = (ULONG)(FIELD_OFFSET(FILE_RENAME_INFORMATION_T, FileName) + bytes +
                                        sizeof(WCHAR));
            void* mem = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total);
            if (mem)
            {
                auto* ni = (FILE_RENAME_INFORMATION_T*)mem;
                ni->ReplaceIfExists = ri->ReplaceIfExists;
                ni->RootDirectory = ri->RootDirectory;
                ni->FileNameLength = bytes;
                memcpy(ni->FileName, nn.c_str(), bytes);
                if (InterlockedIncrement(&g_logged) <= 20)
                    rt::Log(L"Menu store: rename -> '%s'", nn.c_str());
                const NTSTATUS st = pNtSetInformationFile(h, io, ni, total, cls);
                HeapFree(GetProcessHeap(), 0, mem);
                return st;
            }
        }
    }
    return pNtSetInformationFile(h, io, info, len, cls);
}

std::wstring StoreFolder()
{
    PWSTR p = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p)) && p)
        dir = std::wstring(p) + L"\\Microsoft\\Windows\\";
    CoTaskMemFree(p);
    return dir;
}

// rtu3 default menu layouts from the KB3033055 iuilp.dll, the small ones rt uses (62 w/ skype, 64 w/o).
// x64 iuilp doesnt have them. only the first tile differs
const wchar_t kRtMenuLayoutHead[] = L"<launcher><view name=\"Start\"><group>";
const wchar_t kTileSkype[] = L"<tile AppID=\"Microsoft.SkypeApp_kzf8qxf38zg5c!App\" size=\"square70x70\" />";
const wchar_t kTilePcSettings[] =
    L"<tile AppID=\"windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel\" size=\"square70x70\" />";
const wchar_t kRtMenuLayoutTail[] =
    L"<tile AppID=\"Microsoft.ZuneMusic_8wekyb3d8bbwe!Microsoft.ZuneMusic\" size=\"square70x70\" />"
    L"<tile AppID=\"Microsoft.InternetExplorer.Default\" size=\"square70x70\" />"
    L"<tile AppID=\"FileManager_cw5n1h2txyewy!Microsoft.Windows.FileManager\" size=\"square70x70\" />"
    L"<tile AppID=\"microsoft.windowscommunicationsapps_8wekyb3d8bbwe!Microsoft.WindowsLive.People\" size=\"square150x150\" />"
    L"<tile AppID=\"microsoft.windowscommunicationsapps_8wekyb3d8bbwe!Microsoft.WindowsLive.Mail\" size=\"square150x150\" />"
    L"<tile AppID=\"microsoft.windowscommunicationsapps_8wekyb3d8bbwe!Microsoft.WindowsLive.Calendar\" size=\"square150x150\" />"
    L"<tile AppID=\"Microsoft.BingNews_8wekyb3d8bbwe!AppexNews\" size=\"wide310x150\" />"
    L"<tile AppID=\"winstore_cw5n1h2txyewy!Windows.Store\" size=\"square150x150\" />"
    L"<tile AppID=\"Microsoft.BingWeather_8wekyb3d8bbwe!App\" size=\"square150x150\" />"
    L"</group></view></launcher>";

// rt picks the skype one only if skype is there, same check: is the package registered for this user
bool SkypeInstalled()
{
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\Repository\\Packages",
                      0, KEY_ENUMERATE_SUB_KEYS, &k) != ERROR_SUCCESS)
        return false;
    bool found = false;
    wchar_t name[256];
    for (DWORD i = 0; !found; ++i)
    {
        DWORD len = ARRAYSIZE(name);
        if (RegEnumKeyExW(k, i, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            break;
        found = _wcsnicmp(name, L"Microsoft.SkypeApp_", 19) == 0 && wcsstr(name, L"kzf8qxf38zg5c");
    }
    RegCloseKey(k);
    return found;
}

std::wstring RtMenuLayout(bool* skype = nullptr)
{
    const bool sk = SkypeInstalled();
    if (skype)
        *skype = sk;
    return std::wstring(kRtMenuLayoutHead) + (sk ? kTileSkype : kTilePcSettings) + kRtMenuLayoutTail;
}

// fresh store: the menu got built before windows finished writing it so it shows no tiles.
// wait till the store is on disk and rebuild the menu once
volatile LONG g_rebuildQueued = 0;

DWORD WINAPI RebuildWhenStoreReady(void*)
{
    PWSTR la = nullptr;
    std::wstring path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &la)) && la)
        path = std::wstring(la) + L"\\Microsoft\\Windows\\" + kMenuStem;
    CoTaskMemFree(la);
    for (int i = 0; i < 600 && !path.empty(); ++i)
    {
        if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES)
            break;
        Sleep(100);
    }
    Sleep(300);  // windows writes it as tmp + rename, by now its done
    rt::StartMenu_Rebuild();
    return 0;
}

// iuilp loads its layout xml with DOMDocument60::loadXML, swap any launcher layout for the menu one.
// the store gets built by windows itself then so the checksum in the header is right
using LoadXML_t = HRESULT(STDMETHODCALLTYPE*)(void*, BSTR, VARIANT_BOOL*);
LoadXML_t pOrigLoadXML = nullptr;

HRESULT STDMETHODCALLTYPE Hook_LoadXML(void* self, BSTR xml, VARIANT_BOOL* ok)
{
    if (xml)
    {
        const wchar_t* p = xml;
        while (*p == 0xFEFF || *p == L' ' || *p == L'\r' || *p == L'\n' || *p == L'\t')
            ++p;
        bool skype = false;
        const std::wstring layout = RtMenuLayout(&skype);
        if (_wcsnicmp(p, L"<launcher>", 10) == 0 && wcsstr(p, L"<view name=\"Start\"") &&
            layout != p)
        {
            if (BSTR mine = SysAllocString(layout.c_str()))
            {
                rt::Log(L"Menu store: default launcher layout -> rtu3 menu layout %d", skype ? 62 : 64);
                const HRESULT hr = pOrigLoadXML(self, mine, ok);
                SysFreeString(mine);
                if (InterlockedExchange(&g_rebuildQueued, 1) == 0)
                    if (HANDLE t = CreateThread(nullptr, 0, RebuildWhenStoreReady, nullptr, 0, nullptr))
                        CloseHandle(t);
                return hr;
            }
        }
    }
    return pOrigLoadXML(self, xml, ok);
}

void HookLayoutXml()
{
    const HRESULT ci = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    static const CLSID kDomDocument60 = {0x88d96a05, 0xf192, 0x11d4, {0xa6, 0x5f, 0x00, 0x40, 0x96, 0x32, 0x51, 0xe5}};
    static const IID kIidDomDocument = {0x2933bf81, 0x7b36, 0x11d2, {0xb2, 0x0e, 0x00, 0xc0, 0x4f, 0x98, 0x3e, 0x60}};
    IUnknown* doc = nullptr;
    const HRESULT hr = CoCreateInstance(kDomDocument60, nullptr, CLSCTX_INPROC_SERVER, kIidDomDocument, (void**)&doc);
    if (SUCCEEDED(hr) && doc)
    {
        void* fn = (*(void***)doc)[65];  // IXMLDOMDocument::loadXML
        const bool ok = rt::Hook(fn, (void*)Hook_LoadXML, (void**)&pOrigLoadXML);
        rt::Log(L"Menu store: loadXML hook %s", ok ? L"ok" : L"FAILED");
        doc->Release();
    }
    else
        rt::Log(L"Menu store: no DOMDocument60 (0x%08X), menu starts from the start screen layout", (unsigned)hr);
    if (SUCCEEDED(ci))
        CoUninitialize();
}

// not used anymore: the store is only ever made fresh (no file = first run), an existing one is never dropped
void ResetMenuStore(const std::wstring& dir)
{
    for (const wchar_t* suffix : {L"", L".bak"})
    {
        const std::wstring path = dir + kMenuStem + suffix;
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
            continue;
        const bool ok = DeleteFileW(path.c_str()) != FALSE;
        rt::Log(L"Menu store: reset %s: %s", path.c_str(), ok ? L"ok" : L"FAILED");
    }
}

bool g_up = false;
}

namespace rt
{
// must run before twinui loads the item state
bool Feature_MenuStore_Init(HMODULE self, bool resetToDefault)
{
    if (g_up)
        return true;
    (void)self;
    if (TooLate())
    {
        // too late, redirecting now would save the start screen tiles as the menu layout
        Log(L"Menu store: hooked after the taskbar came up, store left alone till explorer restarts");
        return false;
    }
    const std::wstring dir = StoreFolder();
    Log(L"Menu store: start screen default layout file %s",
        GetFileAttributesW((dir + kBin).c_str()) != INVALID_FILE_ATTRIBUTES ? L"present, menu skips it" : L"not there");
    (void)resetToDefault;  // no store yet = windows builds it from the default layout (ours) by itself
    (void)&ResetMenuStore;
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    struct
    {
        const char* name;
        void* detour;
        void** orig;
    } hooks[] = {
        {"NtCreateFile", (void*)Hook_NtCreateFile, (void**)&pNtCreateFile},
        {"NtOpenFile", (void*)Hook_NtOpenFile, (void**)&pNtOpenFile},
        {"NtQueryAttributesFile", (void*)Hook_NtQueryAttributesFile, (void**)&pNtQueryAttributesFile},
        {"NtQueryFullAttributesFile", (void*)Hook_NtQueryFullAttributesFile,
         (void**)&pNtQueryFullAttributesFile},
        {"NtDeleteFile", (void*)Hook_NtDeleteFile, (void**)&pNtDeleteFile},
        {"NtSetInformationFile", (void*)Hook_NtSetInformationFile, (void**)&pNtSetInformationFile},
    };
    int n = 0;
    for (auto& k : hooks)
    {
        void* p = nt ? (void*)GetProcAddress(nt, k.name) : nullptr;
        if (p && Hook(p, k.detour, k.orig))
            ++n;
        else
            Log(L"Menu store: %S not hooked", k.name);
    }
    Log(L"Menu store: %d/%d ntdll hooks - the Start menu uses appsFolder.menu.itemdata-ms (as on RT)",
        n, (int)ARRAYSIZE(hooks));
    HookLayoutXml();  // after the file ones, its slow
    g_up = n == (int)ARRAYSIZE(hooks);
    return g_up;
}
}
