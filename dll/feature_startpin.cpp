#include "common/rt_common.h"
#include "common/rt_payload.h"

#ifndef RTSHELL_X86
#include <shlobj.h>
#include <MinHook.h>
#include <cstddef>

namespace
{
const CLSID kStartMenuPin = {0xA2A9545D, 0xA0C2, 0x42B4, {0x97, 0x08, 0xA0, 0xB2, 0xBA, 0xDD, 0x77, 0xC8}};

MIDL_INTERFACE("BBD20037-BC0E-42F1-913F-E2936BB0EA0C")
StartPinnedList : public IUnknown
{
    STDMETHOD(EnumObjects)(IEnumFullIDList**) PURE;
    STDMETHOD(Modify)(PCIDLIST_ABSOLUTE, PCIDLIST_ABSOLUTE) PURE;
    STDMETHOD(GetChangeCount)(ULONG*) PURE;
    STDMETHOD(GetPinnableInfo)(IDataObject*, int, IShellItem2**, IShellItem**, PWSTR*, INT*) PURE;
    STDMETHOD(IsPinnable)(IDataObject*, int) PURE;
};

constexpr int kPinFlags = 2;
constexpr UINT_PTR kAutoOpenTimer = 0xC;
// Offsets are relative to the IDropTarget subobject of CPearl in x64 explorer 18460.
constexpr ptrdiff_t kButtonWindow = -0x20;
constexpr ptrdiff_t kDropEffect = 0x70;
constexpr ptrdiff_t kDropAnimation = 0x90;

using DragCallback = HRESULT(STDMETHODCALLTYPE*)(BYTE*, IDataObject*, DWORD, POINTL, DWORD*);
using DragImageEnter = void(*)(HWND, POINTL, IDataObject*);
DragCallback g_dragEnter = nullptr;
DragCallback g_drop = nullptr;
DragImageEnter g_dragImageEnter = nullptr;

bool PinAllowed()
{
    return rt::StartMenu_DragDropEnabled() && !SHRestricted(REST_NOCHANGESTARMENU);
}

StartPinnedList* OpenPinnedList()
{
    StartPinnedList* pins = nullptr;
    CoCreateInstance(kStartMenuPin, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pins));
    return pins;
}

void SetDropDescription(IDataObject* data)
{
    const auto& path = rt::GetAssets().explorerMui;
    HMODULE mui = path.empty() ? nullptr : LoadLibraryExW(path.c_str(), nullptr,
                                    LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!mui)
        return;
    DROPDESCRIPTION description = {};
    description.type = DROPIMAGE_LINK;
    const bool loaded = LoadStringW(mui, 0x1FF, description.szMessage, ARRAYSIZE(description.szMessage)) &&
                        LoadStringW(mui, 0x552, description.szInsert, ARRAYSIZE(description.szInsert));
    FreeLibrary(mui);
    if (!loaded)
        return;
    FORMATETC format = {static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_DROPDESCRIPTION)),
                        nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    if (!format.cfFormat)
        return;
    STGMEDIUM medium = {TYMED_HGLOBAL};
    medium.hGlobal = GlobalAlloc(GMEM_MOVEABLE, sizeof(description));
    if (!medium.hGlobal)
        return;
    void* buffer = GlobalLock(medium.hGlobal);
    if (buffer)
    {
        CopyMemory(buffer, &description, sizeof(description));
        GlobalUnlock(medium.hGlobal);
        if (SUCCEEDED(data->SetData(&format, &medium, TRUE)))
            return;
    }
    ReleaseStgMedium(&medium);
}

HRESULT STDMETHODCALLTYPE DragEnter(BYTE* self, IDataObject* data, DWORD keys, POINTL pt, DWORD* effect)
{
    const DWORD offered = effect ? *effect : DROPEFFECT_NONE;
    const HRESULT hr = g_dragEnter(self, data, keys, pt, effect);
    if (FAILED(hr) || !data || !effect || !(offered & DROPEFFECT_LINK) || !PinAllowed())
        return hr;

    StartPinnedList* pins = OpenPinnedList();
    if (!pins)
        return hr;
    const bool pinnable = pins->IsPinnable(data, kPinFlags) == S_OK;
    pins->Release();
    if (!pinnable)
        return hr;

    const HWND button = *reinterpret_cast<HWND*>(self + kButtonWindow);
    *effect = *reinterpret_cast<DWORD*>(self + kDropEffect) = DROPEFFECT_LINK;
    SetDropDescription(data);
    RECT bounds;
    if (GetWindowRect(button, &bounds) && PtInRect(&bounds, POINT{pt.x, pt.y}))
        SetTimer(button, kAutoOpenTimer, 1000, nullptr);
    if (auto* animation = *reinterpret_cast<IUnknown**>(self + kDropAnimation))
    {
        using Animate = HRESULT(STDMETHODCALLTYPE*)(IUnknown*, LONG, LONG);
        reinterpret_cast<Animate>((*reinterpret_cast<void***>(animation))[7])(animation, pt.x, pt.y);
    }
    g_dragImageEnter(button, pt, data);
    return S_OK;
}

HRESULT STDMETHODCALLTYPE Drop(BYTE* self, IDataObject* data, DWORD keys, POINTL pt, DWORD* effect)
{
    const bool wasLink = effect && (*effect & DROPEFFECT_LINK) &&
                         (*reinterpret_cast<DWORD*>(self + kDropEffect) & DROPEFFECT_LINK);
    const HRESULT hr = g_drop(self, data, keys, pt, effect);  // cancels the stock hover timer
    if (!wasLink)
        return hr;

    DAD_DragLeave();
    *effect = DROPEFFECT_NONE;
    if (!data || !PinAllowed())
        return S_OK;
    StartPinnedList* pins = OpenPinnedList();
    if (!pins)
        return S_OK;

    IShellItem2* item = nullptr;
    PWSTR name = nullptr;
    HRESULT pinned = pins->GetPinnableInfo(data, kPinFlags, &item, nullptr, &name, nullptr);
    if (pinned == S_OK && item)
    {
        PIDLIST_ABSOLUTE pidl = nullptr;
        pinned = SHGetIDListFromObject(item, &pidl);
        if (SUCCEEDED(pinned) && pidl)
        {
            pins->Modify(pidl, nullptr);  // move an existing entry to the top as on RT
            pinned = pins->Modify(nullptr, pidl);
            if (SUCCEEDED(pinned))
                *effect = DROPEFFECT_LINK;
            CoTaskMemFree(pidl);
        }
    }
    if (item)
        item->Release();
    CoTaskMemFree(name);
    pins->Release();
    rt::Log(L"Start button drop: pin hr=0x%08X", (unsigned)pinned);
    return S_OK;
}
}
#endif

bool rt::Feature_StartPin_Init()
{
#ifdef RTSHELL_X86
    return false;
#else
    const HMODULE explorer = GetModuleHandleW(nullptr);
    std::wstring guid;
    uint32_t age = 0;
    if (!sig::ReadModuleCodeView(explorer, &guid, &age) || age != 2 ||
        guid != L"{1DEAE52F-DCC8-498F-84B7-14874B0930BB}")
        return false;
    const auto& map = Map();
    void* enter = map.Resolve(explorer, L"explorer.exe", "CPearl::DragEnter");
    void* drop = map.Resolve(explorer, L"explorer.exe", "CPearl::Drop");
    g_dragImageEnter = reinterpret_cast<DragImageEnter>(map.Resolve(explorer, L"explorer.exe", "DADHelper_DragEnter"));
    if (!enter || !drop || !g_dragImageEnter)
        return false;
    const bool installed = Hook(drop, (void*)Drop, (void**)&g_drop) &&
                           Hook(enter, (void*)DragEnter, (void**)&g_dragEnter);
    if (!installed)
    {
        if (g_dragEnter)
            MH_RemoveHook(enter);
        if (g_drop)
            MH_RemoveHook(drop);
    }
    Log(L"Start button pinning: %s", installed ? L"ready" : L"hooks unavailable");
    return installed;
#endif
}
