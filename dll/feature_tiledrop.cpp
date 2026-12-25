#include "common/rt_common.h"
#include "common/rt_payload.h"

#ifndef RTSHELL_X86
#include <shlobj.h>
#include <shlwapi.h>
#include <propkey.h>
#include <wrl/client.h>

namespace
{
using Microsoft::WRL::ComPtr;
using DragCallback = HRESULT(STDMETHODCALLTYPE*)(void*, IDataObject*, DWORD, POINTL, DWORD*);
using OverCallback = HRESULT(STDMETHODCALLTYPE*)(void*, DWORD, POINTL, DWORD*);
using LeaveCallback = HRESULT(STDMETHODCALLTYPE*)(void*);
DragCallback g_gridEnter = nullptr;
DragCallback g_gridDrop = nullptr;
OverCallback g_gridOver = nullptr;
LeaveCallback g_gridLeave = nullptr;

// twinui 18819. The drop target uses state 2 for a shell item dragged from another window.
constexpr size_t kDragState = 0x30;
constexpr DWORD kExternalDrag = 2;

struct LaunchInfo
{
    std::wstring target;
    std::wstring arguments;
    std::wstring directory;
};

bool IsMenuGrid(POINTL point)
{
    const HWND hit = WindowFromPoint(POINT{point.x, point.y});
    const HWND root = hit ? GetAncestor(hit, GA_ROOT) : nullptr;
    wchar_t cls[32] = {};
    if (!root || !GetClassNameW(root, cls, ARRAYSIZE(cls)) || lstrcmpW(cls, L"DV2ControlHost"))
        return false;
    for (HWND h = hit; h && h != root; h = GetParent(h))
        if (GetClassNameW(h, cls, ARRAYSIZE(cls)) && !lstrcmpW(cls, L"DesktopGrid"))
            return true;
    return false;
}

std::wstring ReadProperty(IShellItem2* item, REFPROPERTYKEY key)
{
    PWSTR value = nullptr;
    item->GetString(key, &value);
    const std::wstring result = value ? value : L"";
    CoTaskMemFree(value);
    return result;
}

bool ReadShortcut(PCWSTR path, LaunchInfo* info)
{
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> persist;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link.As(&persist)) || FAILED(persist->Load(path, STGM_READ)))
        return false;
    wchar_t target[MAX_PATH] = {}, directory[MAX_PATH] = {};
    wchar_t args[4096] = {};
    if (FAILED(link->GetPath(target, ARRAYSIZE(target), nullptr, 0)) || !*target ||
        FAILED(link->GetArguments(args, ARRAYSIZE(args))))
        return false;
    link->GetWorkingDirectory(directory, ARRAYSIZE(directory));
    *info = {target, args, directory};
    return true;
}

ComPtr<IShellItem2> CatalogItemFor(const LaunchInfo& launch, PCWSTR title)
{
    ComPtr<IShellItem> apps;
    ComPtr<IEnumShellItems> items;
    if (FAILED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder, 0, nullptr, IID_PPV_ARGS(&apps))) ||
        FAILED(apps->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&items))))
        return {};

    ComPtr<IShellItem> next;
    while (items->Next(1, next.ReleaseAndGetAddressOf(), nullptr) == S_OK)
    {
        ComPtr<IShellItem2> item;
        if (SUCCEEDED(next.As(&item)) &&
            !_wcsicmp(ReadProperty(item.Get(), PKEY_Link_TargetParsingPath).c_str(), launch.target.c_str()) &&
            ReadProperty(item.Get(), PKEY_Link_Arguments) == launch.arguments &&
            !ReadProperty(item.Get(), PKEY_AppUserModel_ID).empty())
        {
            PWSTR name = nullptr;
            item->GetDisplayName(SIGDN_NORMALDISPLAY, &name);
            const bool match = name && !_wcsicmp(name, title);
            CoTaskMemFree(name);
            if (match)
                return item;
        }
    }
    return {};
}

// Unregistered executables need a Programs shortcut so the launcher can resolve them again
// after logon. Copy existing links so their arguments, icon and working directory survive.
HRESULT ProgramsShortcut(PCWSTR programs, const std::wstring& source, bool isLink,
                         const LaunchInfo& launch, std::wstring* path, bool* created)
{
    const std::wstring folder = std::wstring(programs) + L"\\RTShell Tiles";
    if (!CreateDirectoryW(folder.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        return HRESULT_FROM_WIN32(GetLastError());

    std::wstring title = PathFindFileNameW(source.c_str());
    title.resize(title.size() - 4);  // validated .lnk or .exe
    for (unsigned attempt = 0; attempt < 100; ++attempt)
    {
        *path = folder + L"\\" + title;
        if (attempt)
            *path += L" (" + std::to_wstring(attempt + 1) + L")";
        *path += L".lnk";

        if (GetFileAttributesW(path->c_str()) != INVALID_FILE_ATTRIBUTES)
        {
            LaunchInfo existing;
            if (ReadShortcut(path->c_str(), &existing) && !_wcsicmp(existing.target.c_str(), launch.target.c_str()) &&
                existing.arguments == launch.arguments && existing.directory == launch.directory)
                return S_OK;
            continue;
        }

        if (isLink)
        {
            if (!CopyFileW(source.c_str(), path->c_str(), TRUE))
            {
                const DWORD err = GetLastError();
                if (err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS)
                    continue;
                return HRESULT_FROM_WIN32(err);
            }
        }
        else
        {
            ULONGLONG id = 0;
            std::wstring normalized = source;
            CharLowerBuffW(normalized.data(), (DWORD)normalized.size());
            HRESULT hr = HashData(reinterpret_cast<BYTE*>(normalized.data()), (DWORD)(normalized.size() * sizeof(wchar_t)),
                                  reinterpret_cast<BYTE*>(&id), sizeof(id));
            if (FAILED(hr))
                return hr;
            wchar_t appId[64] = {};
            swprintf_s(appId, L"RTShell.Tile.%016llX", id);
            PROPVARIANT value = {};
            value.vt = VT_LPWSTR;
            value.pwszVal = appId;

            ComPtr<IShellLinkW> link;
            ComPtr<IPersistFile> persist;
            ComPtr<IPropertyStore> properties;
            hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
            if (SUCCEEDED(hr)) hr = link->SetPath(source.c_str());
            if (SUCCEEDED(hr)) hr = link->SetWorkingDirectory(launch.directory.c_str());
            if (SUCCEEDED(hr)) hr = link.As(&properties);
            if (SUCCEEDED(hr)) hr = properties->SetValue(PKEY_AppUserModel_ID, value);
            if (SUCCEEDED(hr)) hr = properties->Commit();
            if (SUCCEEDED(hr)) hr = link.As(&persist);
            if (FAILED(hr))
                return hr;

            wchar_t temp[MAX_PATH] = {};
            if (!GetTempFileNameW(folder.c_str(), L"RTS", 0, temp))
                return HRESULT_FROM_WIN32(GetLastError());
            hr = persist->Save(temp, FALSE);
            if (SUCCEEDED(hr) && MoveFileW(temp, path->c_str()))
            {
                *created = true;
                SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, path->c_str(), nullptr);
                return S_OK;
            }
            const DWORD err = GetLastError();
            DeleteFileW(temp);
            if (FAILED(hr))
                return hr;
            if (err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS)
                continue;
            return HRESULT_FROM_WIN32(err);
        }
        *created = true;
        SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, path->c_str(), nullptr);
        return S_OK;
    }
    return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
}

HRESULT STDMETHODCALLTYPE GridDrop(void* self, IDataObject* data, DWORD keys, POINTL pt, DWORD* effect)
{
    if (!data || !effect || !*effect || !rt::StartMenu_DragDropEnabled() || !IsMenuGrid(pt) ||
        SHRestricted(REST_NOCHANGESTARMENU) ||
        *reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(self) + kDragState) != kExternalDrag)
        return g_gridDrop(self, data, keys, pt, effect);

    ComPtr<IShellItem> source;
    PWSTR path = nullptr;
    if (FAILED(SHGetItemFromDataObject(data, DOGIF_ONLY_IF_ONE, IID_PPV_ARGS(&source))) || !source ||
        FAILED(source->GetDisplayName(SIGDN_FILESYSPATH, &path)) || !path)
        return g_gridDrop(self, data, keys, pt, effect);
    const std::wstring file = path;
    CoTaskMemFree(path);
    const wchar_t* ext = PathFindExtensionW(file.c_str());
    const bool isLink = !_wcsicmp(ext, L".lnk");
    if (!isLink && _wcsicmp(ext, L".exe"))
        return g_gridDrop(self, data, keys, pt, effect);

    LaunchInfo launch{file, {}, file.substr(0, file.find_last_of(L'\\'))};
    if (isLink && !ReadShortcut(file.c_str(), &launch))
        return g_gridDrop(self, data, keys, pt, effect);

    ComPtr<IShellItem> app;
    if (isLink)
    {
        PWSTR title = nullptr;
        if (SUCCEEDED(source->GetDisplayName(SIGDN_NORMALDISPLAY, &title)) && title)
            app = CatalogItemFor(launch, title);
        CoTaskMemFree(title);
    }
    std::wstring shortcut;
    bool created = false;
    HRESULT hr = S_OK;
    if (!app)
    {
        PWSTR programs = nullptr;
        hr = SHGetKnownFolderPath(FOLDERID_Programs, KF_FLAG_CREATE, nullptr, &programs);
        if (SUCCEEDED(hr))
            hr = ProgramsShortcut(programs, file, isLink, launch, &shortcut, &created);
        CoTaskMemFree(programs);
        if (SUCCEEDED(hr))
        {
            ComPtr<IShellItem2> link;
            hr = SHCreateItemFromParsingName(shortcut.c_str(), nullptr, IID_PPV_ARGS(&link));
            if (SUCCEEDED(hr))
            {
                app = link;
                const std::wstring id = ReadProperty(link.Get(), PKEY_AppUserModel_ID);
                if (!id.empty())
                {
                    ComPtr<IShellItem> registered;
                    const std::wstring parsingName = L"shell:AppsFolder\\" + id;
                    if (SUCCEEDED(SHCreateItemFromParsingName(parsingName.c_str(), nullptr,
                                                             IID_PPV_ARGS(&registered))))
                        app = registered;
                }
            }
        }
    }

    ComPtr<IDataObject> replacement;
    if (SUCCEEDED(hr))
        hr = app->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&replacement));

    // Drop itself uses the identity cached by DragEnter. Cancel the file's temporary
    // tile, then let twinui create and drop a tile for the registered item at the same spot.
    DWORD accepted = *effect & (DROPEFFECT_COPY | DROPEFFECT_LINK);
    *effect = DROPEFFECT_NONE;
    g_gridLeave(self);
    if (SUCCEEDED(hr) && accepted)
    {
        hr = g_gridEnter(self, replacement.Get(), keys, pt, &accepted);
        if (SUCCEEDED(hr) && accepted)
            hr = g_gridOver(self, keys, pt, &accepted);
        if (SUCCEEDED(hr) && accepted &&
            *reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(self) + kDragState) == kExternalDrag)
        {
            hr = g_gridDrop(self, replacement.Get(), keys, pt, &accepted);
            if (SUCCEEDED(hr))
                *effect = accepted & (DROPEFFECT_COPY | DROPEFFECT_LINK);
        }
    }
    if (!*effect)
    {
        g_gridLeave(self);
        if (created && DeleteFileW(shortcut.c_str()))
            SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, shortcut.c_str(), nullptr);
    }
    rt::Log(L"Tile drop: %s hr=0x%08X effect=0x%lX", shortcut.empty() ? L"app catalog" : L"Programs shortcut",
            (unsigned)hr, *effect);
    return hr;
}
}
#endif

bool rt::Feature_TileDrop_Init()
{
#ifdef RTSHELL_X86
    return false;
#else
    const HMODULE twinui = GetModuleHandleW(L"twinui.dll");
    if (!twinui)
        return false;
    const sig::Target enter = {"DesktopGridDropTarget::DragEnter", L"twinui.dll", nullptr};
    const sig::Target over = {"DesktopGridDropTarget::DragOver", L"twinui.dll", nullptr};
    const sig::Target leave = {"DesktopGridDropTarget::DragLeave", L"twinui.dll", nullptr};
    const sig::Target drop = {"DesktopGridDropTarget::Drop", L"twinui.dll", nullptr};
    g_gridEnter = reinterpret_cast<DragCallback>(Resolve(twinui, enter));
    g_gridOver = reinterpret_cast<OverCallback>(Resolve(twinui, over));
    g_gridLeave = reinterpret_cast<LeaveCallback>(Resolve(twinui, leave));
    return g_gridEnter && g_gridOver && g_gridLeave &&
           HookTarget(twinui, drop, (void*)GridDrop, (void**)&g_gridDrop);
#endif
}
