// rt u3 menu verbs: pin to start / pin to taskbar + shield on run as admin
// rt gets these from its shell32/twinui manifests (Launcher.* progids), x64 never had them,
// so we drop the same stuff into hkcu\software\classes and nuke it again when the menu goes off

#include <windows.h>
#include <string>
#include <vector>

#include "../common/rt_common.h"
#include "../common/rt_payload.h"

namespace
{
const wchar_t kClasses[] = L"Software\\Classes\\";
const wchar_t kListValue[] = L"MenuVerbKeys";

const wchar_t kTaskbandPin[] = L"{90AA3A4E-1CBA-4233-B8BB-535773D48449}";
const wchar_t kStartMenuPin[] = L"{a2a9545d-a0c2-42b4-9708-a0b2badd77c8}";
const wchar_t kLnkVerb[] = L"lnkfile\\shell\\uninstall";  // dev7 put this one in, cleaned up below

struct Val
{
    std::wstring name, data;
};

struct Key
{
    std::wstring path;
    std::vector<Val> vals;
};

// straight from arm_microsoft-windows-shell32 / -twinui manifests (kb3033055)
std::vector<Key> RtKeys()
{
    std::vector<Key> k;
    for (const wchar_t* p : {L"Launcher.ImmersiveApplication", L"Launcher.DualModeApplication",
                             L"Launcher.AllAppsDesktopApplication", L"Launcher.SystemSettings"})
        k.push_back({std::wstring(p) + L"\\shellex\\ContextMenuHandlers\\" + kTaskbandPin,
                     {{L"", L"Taskband Pin"}}});
    for (const wchar_t* p : {L"Launcher.ImmersiveApplication", L"Launcher.DualModeApplication",
                             L"Launcher.AllAppsDesktopApplication", L"Launcher.Computer",
                             L"Launcher.SystemSettings"})
        k.push_back({std::wstring(p) + L"\\shellex\\ContextMenuHandlers\\" + kStartMenuPin,
                     {{L"", L"Start Menu Pin"}}});

    // x64 explorer binds the items to Launcher.DesktopApplication (rt uses the AllApps one with
    // applies-to conditions), so the shield and the pin handlers have to go on that one too
    for (const wchar_t* p : {L"Launcher.DesktopApplication", L"Launcher.AllAppsDesktopApplication"})
    {
        k.push_back({std::wstring(p) + L"\\shellex\\ContextMenuHandlers\\" + kTaskbandPin, {{L"", L"Taskband Pin"}}});
        k.push_back({std::wstring(p) + L"\\shellex\\ContextMenuHandlers\\" + kStartMenuPin, {{L"", L"Start Menu Pin"}}});
        k.push_back({std::wstring(p) + L"\\shellex\\ContextMenuHandlers\\PintoStartScreen",
                     {{L"", L"{470C0EBD-5D73-4d58-9CED-E91E22E23282}"}}});
    }

    // same applies-to conditions as rt: folders (documents etc) get no new window / admin / uninstall.
    // rt shows uninstall on every desktop app, windows ones too (paint, calc...), so same here
    const std::wstring exe = L"(System.Link.TargetExtension:=.exe OR System.Link.TargetExtension:=.msc)";
    const std::wstring& uninst = exe;
    for (const wchar_t* p : {L"Launcher.DesktopApplication", L"Launcher.AllAppsDesktopApplication"})
    {
        const std::wstring sh = std::wstring(p) + L"\\Shell\\";
        k.push_back({sh + L"OpenNewWindow", {{L"AppliesTo", exe}}});
        k.push_back({sh + L"RunAs", {{L"AppliesTo", exe}, {L"HasLUAShield", L""}}});
        k.push_back({sh + L"RunAsUser", {{L"AppliesTo", exe}}});
        k.push_back({sh + L"Uninstall", {{L"AppliesTo", uninst}}});
    }

    // x64 may not even have the old start menu pin class registered
    k.push_back({std::wstring(L"CLSID\\") + kStartMenuPin,
                 {{L"", L"Start Menu Pin"}, {L"ImplementsVerbs", L"startpin;startunpin"}}});
    k.push_back({std::wstring(L"CLSID\\") + kStartMenuPin + L"\\InProcServer32",
                 {{L"", L"%SystemRoot%\\system32\\shell32.dll"}, {L"ThreadingModel", L"Apartment"}}});
    return k;
}

bool KeyExists(HKEY root, const std::wstring& path)
{
    HKEY h = nullptr;
    if (RegOpenKeyExW(root, path.c_str(), 0, KEY_READ, &h) != ERROR_SUCCESS)
        return false;
    RegCloseKey(h);
    return true;
}

// hkcu key hides the hklm values of the same key, so copy them over first or explorer loses them
void CopyValues(const std::wstring& path, HKEY dst)
{
    HKEY src = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_READ, &src) != ERROR_SUCCESS)
        return;
    std::vector<wchar_t> name(16384);
    std::vector<BYTE> data(65536);
    for (DWORD i = 0;; ++i)
    {
        DWORD nl = (DWORD)name.size(), dl = (DWORD)data.size(), type = 0;
        LSTATUS st = RegEnumValueW(src, i, name.data(), &nl, nullptr, &type, data.data(), &dl);
        if (st == ERROR_NO_MORE_ITEMS)
            break;
        if (st == ERROR_SUCCESS)
            RegSetValueExW(dst, name.data(), 0, type, data.data(), dl);
    }
    RegCloseKey(src);
}

void SetSz(HKEY h, const Val& v)
{
    const DWORD type = v.data.find(L'%') != std::wstring::npos ? REG_EXPAND_SZ : REG_SZ;
    RegSetValueExW(h, v.name.empty() ? nullptr : v.name.c_str(), 0, type, (const BYTE*)v.data.c_str(),
                   (DWORD)((v.data.size() + 1) * sizeof(wchar_t)));
}

std::vector<std::wstring> LoadList()
{
    std::vector<std::wstring> out;
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, rt::kRTShellKey, 0, KEY_READ, &h) != ERROR_SUCCESS)
        return out;
    DWORD type = 0, cb = 0;
    if (RegQueryValueExW(h, kListValue, nullptr, &type, nullptr, &cb) == ERROR_SUCCESS && type == REG_MULTI_SZ)
    {
        std::vector<wchar_t> buf(cb / sizeof(wchar_t) + 2, 0);
        if (RegQueryValueExW(h, kListValue, nullptr, nullptr, (BYTE*)buf.data(), &cb) == ERROR_SUCCESS)
            for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1)
                out.push_back(p);
    }
    RegCloseKey(h);
    return out;
}

void SaveList(const std::vector<std::wstring>& list)
{
    std::wstring ms;
    for (auto& s : list)
        ms.append(s).push_back(L'\0');
    ms.push_back(L'\0');
    HKEY h = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, rt::kRTShellKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &h, nullptr) !=
        ERROR_SUCCESS)
        return;
    if (list.empty())
        RegDeleteValueW(h, kListValue);
    else
        RegSetValueExW(h, kListValue, 0, REG_MULTI_SZ, (const BYTE*)ms.data(), (DWORD)(ms.size() * sizeof(wchar_t)));
    RegCloseKey(h);
}

// creates path under hkcu classes, every key we make gets remembered so we can drop it later
HKEY MakeKey(const std::wstring& rel, std::vector<std::wstring>& made)
{
    size_t pos = 0;
    HKEY last = nullptr;
    for (;;)
    {
        pos = rel.find(L'\\', pos + 1);
        const std::wstring part = rel.substr(0, pos);
        const std::wstring full = kClasses + part;
        if (last)
            RegCloseKey(last), last = nullptr;
        const bool had = KeyExists(HKEY_CURRENT_USER, full);
        if (RegCreateKeyExW(HKEY_CURRENT_USER, full.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &last,
                            nullptr) != ERROR_SUCCESS)
            return nullptr;
        if (!had)
        {
            CopyValues(full, last);
            made.push_back(part);
        }
        if (pos == std::wstring::npos)
            return last;
    }
}

void DropOurs()
{
    std::vector<std::wstring> made = LoadList();
    for (auto it = made.rbegin(); it != made.rend(); ++it)
        RegDeleteTreeW(HKEY_CURRENT_USER, (kClasses + *it).c_str());
    SaveList({});
    // the shortcut verb goes away even if the list got lost, it'd show on every start menu shortcut otherwise
    const std::wstring lnk = std::wstring(kClasses) + kLnkVerb;
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, lnk.c_str(), 0, KEY_READ, &h) == ERROR_SUCCESS)
    {
        const bool ours = RegQueryValueExW(h, L"RTShell", nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
        RegCloseKey(h);
        if (ours)
            RegDeleteTreeW(HKEY_CURRENT_USER, lnk.c_str());
    }
}

void Apply()
{
    DropOurs();
    std::vector<std::wstring> made;
    for (const Key& k : RtKeys())
    {
        // dont register the pin class if windows already has it
        if (k.path.rfind(L"CLSID\\", 0) == 0 && KeyExists(HKEY_LOCAL_MACHINE, kClasses + k.path) &&
            !KeyExists(HKEY_CURRENT_USER, kClasses + k.path))
            continue;
        HKEY h = MakeKey(k.path, made);
        if (!h)
        {
            rt::Log(L"Menu verbs: cant create %ls", k.path.c_str());
            continue;
        }
        for (const Val& v : k.vals)
            SetSz(h, v);
        RegCloseKey(h);
    }
    SaveList(made);
    rt::Log(L"Menu verbs: rt context menu stuff in place (%u keys of ours)", (unsigned)made.size());
}
}  // namespace

namespace rt
{
bool Feature_MenuVerbs_Init()
{
    Apply();
    return true;
}

void Feature_MenuVerbs_Remove()
{
    DropOurs();
    rt::Log(L"Menu verbs: removed");
}
}  // namespace rt
