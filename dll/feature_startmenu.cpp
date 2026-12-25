// the rtu3 dv2-dui start menu itself, ported from windhawk win81-start-menu-revival with my custom fixes
// credits to: allieistyping, Reprety, amrsatrio from ep project 

#include <intrin.h>
#include <cstddef>
#include "common/rt_common.h"
#include "common/rt_payload.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <uxtheme.h>
#include <dwmapi.h>
#include <string>
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <set>
#include <map>
#include <vector>

#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "dwmapi.lib")

namespace
{
// always true here, kept so the ported code reads the same
bool StartOn() { return rt::IsStartMenuEnabled(); }
void EnsureOptionMsgHook();
void LogOptionValues(const wchar_t* when);
void HookTrayMenuRouting(HMODULE explorer);  // tray loop -> CPearl::IsMenuMessage like rt

// CTray has its CPearl at +0x428 (x86 +0x2F4)
const size_t kTrayPearl = RT_OFF(0x428, 0x2F4);
// CLiveTileDataProvider kind (0 start screen, 1 menu): x64 this+0x6C, x86 this+0x48
const size_t kProviderKind = RT_OFF(0x6C, 0x48);

EXTERN_C const IID IID_IStartMenuPopup_local =
    {0x3e558c9e, 0x4da7, 0x4129, {0x8c, 0x7b, 0xf6, 0xb3, 0x36, 0x87, 0x9f, 0x2d}};

struct LocalThemeFile
{
    char header[7];
    void* sharableSectionView;
    HANDLE sharableSection;
    void* nonsharableSectionView;
    HANDLE nonsharableSection;
    char end[3];
};

using GetThemeDefaults_t = HRESULT(WINAPI*)(LPCWSTR, LPWSTR, DWORD, LPWSTR, DWORD);
using LoaderLoadTheme_t = HRESULT(WINAPI*)(HANDLE, HINSTANCE, LPCWSTR, LPCWSTR, LPCWSTR, HANDLE*,
                                           LPWSTR, int, HANDLE*, LPWSTR, int, PVOID, HANDLE*, int,
                                           int, BOOL);
using OpenThemeDataFromFile_t = HTHEME(WINAPI*)(HANDLE, HWND, LPCWSTR, DWORD);
using OpenThemeData_t = HTHEME(WINAPI*)(HWND, LPCWSTR);
using OpenThemeDataEx_t = HTHEME(WINAPI*)(HWND, LPCWSTR, DWORD);
using GetThemeFont_t = HRESULT(WINAPI*)(HTHEME, HDC, int, int, int, LOGFONTW*);

LocalThemeFile* g_localTheme = nullptr;
GetThemeDefaults_t g_getThemeDefaults = nullptr;
LoaderLoadTheme_t g_loaderLoadTheme = nullptr;
OpenThemeDataFromFile_t g_openThemeDataFromFile = nullptr;

OpenThemeData_t pOrigOpenThemeData = nullptr;
OpenThemeDataEx_t pOrigOpenThemeDataEx = nullptr;
GetThemeFont_t pOrigGetThemeFont = nullptr;

void ReleaseInactiveTheme()
{
    if (!g_localTheme)
        return;
    if (g_localTheme->sharableSectionView)
        UnmapViewOfFile(g_localTheme->sharableSectionView);
    if (g_localTheme->nonsharableSectionView)
        UnmapViewOfFile(g_localTheme->nonsharableSectionView);
    if (g_localTheme->sharableSection)
        CloseHandle(g_localTheme->sharableSection);
    if (g_localTheme->nonsharableSection)
        CloseHandle(g_localTheme->nonsharableSection);
    free(g_localTheme);
    g_localTheme = nullptr;
}

bool IsStartMenuThemeClass(LPCWSTR classList)
{
    if (!classList)
        return false;
    static const WCHAR* s_classes[] = {
        L"StartMenu", L"StartMenuPlaceListComposited",
        L"StartPanelCompositedBottom::StartPanelPriv", L"StartPanelCompositedBottom",
        L"StartPanelBottom::StartPanelPriv", L"StartPanelComposited::StartPanelPriv",
        L"StartPanel", L"StartPanelPriv", L"MorePrograms", L"OpenBox", L"LogoffButtons",
        L"SoftwareExplorer", L"RTStartMenuPlaceListComposited"};
    for (const WCHAR* c : s_classes)
        if (StrStrIW(classList, c))
            return true;
    return false;
}

bool IsStartMenuNscTree(HWND window)
{
    WCHAR cls[64];
    if (!window || !GetClassNameW(window, cls, ARRAYSIZE(cls)) ||
        lstrcmpiW(cls, L"SysTreeView32") != 0)
        return false;
    for (HWND parent = GetParent(window); parent; parent = GetParent(parent))
        if (GetClassNameW(parent, cls, ARRAYSIZE(cls)) && lstrcmpiW(cls, L"Desktop NSCHost") == 0)
            return true;
    return false;
}

// menu top level window (CDesktopHost, DV2ControlHost)
bool IsInStartMenuWindow(HWND window)
{
    if (!window)
        return false;
    HWND root = GetAncestor(window, GA_ROOT);
    WCHAR cls[64];
    return GetClassNameW(root ? root : window, cls, ARRAYSIZE(cls)) &&
           lstrcmpiW(cls, L"DV2ControlHost") == 0;
}

HTHEME OpenInactiveTheme(HWND window, LPCWSTR classList)
{
    if (!g_localTheme || !g_openThemeDataFromFile || !classList)
        return nullptr;
    LPCWSTR resolved = classList;
    const bool inMenu = IsInStartMenuWindow(window);
    if (StrStrIW(classList, L"TreeView") && IsStartMenuNscTree(window))
    {
        BOOL composited = FALSE;
        DwmIsCompositionEnabled(&composited);
        resolved = composited ? L"StartMenuHoverComposited::TreeView;TreeView"
                              : L"StartMenuHover::TreeView;TreeView";
    }
    else if (!IsStartMenuThemeClass(classList) && !inMenu)
    {
        return nullptr;
    }
    // whole menu from the rt style, x64 still has win7 classes
    return g_openThemeDataFromFile(reinterpret_cast<HANDLE>(g_localTheme), window, resolved, 0);
}

HTHEME WINAPI Hook_OpenThemeData(HWND window, LPCWSTR classList)
{
    HTHEME t = OpenInactiveTheme(window, classList);
    return t ? t : pOrigOpenThemeData(window, classList);
}
HTHEME WINAPI Hook_OpenThemeDataEx(HWND window, LPCWSTR classList, DWORD flags)
{
    HTHEME t = OpenInactiveTheme(window, classList);
    return t ? t : pOrigOpenThemeDataEx(window, classList, flags);
}

HRESULT WINAPI Hook_GetThemeFont(HTHEME theme, HDC dc, int partId, int stateId, int propId,
                                 LOGFONTW* font)
{
    HRESULT hr = pOrigGetThemeFont(theme, dc, partId, stateId, propId, font);
    if (SUCCEEDED(hr) || !font || partId != 5 || stateId != 1 || propId != 210)
        return hr;
    static volatile LONG s_fallbackLogged = 0;
    if (InterlockedExchange(&s_fallbackLogged, 1) == 0)
        rt::Log(L"Theme font: part 5/1/210 missing in the theme -> system menu font (fallback)");
    NONCLIENTMETRICSW m = {};
    m.cbSize = sizeof(m);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(m), &m, 0))
    {
        *font = m.lfMenuFont;
        return S_OK;
    }
    return hr;
}

HRESULT LoadThemeSections(const std::wstring& path, wchar_t* color, wchar_t* size,
                          HANDLE* sharable, HANDLE* nonsharable)
{
    color[0] = size[0] = 0;
    HRESULT hr = g_getThemeDefaults(path.c_str(), color, MAX_PATH, size, MAX_PATH);
    if (FAILED(hr))
        return hr;
    *sharable = *nonsharable = nullptr;
    return g_loaderLoadTheme(nullptr, nullptr, path.c_str(), color, size, sharable, nullptr, 0,
                             nonsharable, nullptr, 0, nullptr, nullptr, 0, 0, FALSE);
}

HRESULT LoadInactiveTheme(const std::wstring& path)
{
    ReleaseInactiveTheme();
    if (path.empty())
        return S_FALSE;

    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux)
        return HRESULT_FROM_WIN32(GetLastError());
    g_getThemeDefaults = (GetThemeDefaults_t)GetProcAddress(ux, MAKEINTRESOURCEA(7));
    g_loaderLoadTheme = (LoaderLoadTheme_t)GetProcAddress(ux, MAKEINTRESOURCEA(92));
    g_openThemeDataFromFile = (OpenThemeDataFromFile_t)GetProcAddress(ux, MAKEINTRESOURCEA(16));
    if (!g_getThemeDefaults || !g_loaderLoadTheme || !g_openThemeDataFromFile)
    {
        rt::Log(L"Start-menu theme: uxtheme private exports missing");
        return E_NOINTERFACE;
    }
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        rt::Log(L"Start-menu theme: %s not found - the menu will miss its RT look", path.c_str());
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }

    wchar_t color[MAX_PATH] = {}, size[MAX_PATH] = {};
    HANDLE sharable = nullptr, nonsharable = nullptr;
    HRESULT hr = LoadThemeSections(path, color, size, &sharable, &nonsharable);
    if (FAILED(hr))
    {
        // theme mui might not be in this pcs language, try all
        rt::Log(L"Start-menu theme: load failed 0x%08X in the user's UI language - trying the "
                L"languages shipped with the theme",
                (unsigned)hr);
        std::wstring dir = path.substr(0, path.find_last_of(L'\\'));
        WIN32_FIND_DATAW fd = {};
        HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
        if (f != INVALID_HANDLE_VALUE)
        {
            do
            {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.')
                    continue;
                const std::wstring mui = dir + L"\\" + fd.cFileName + L"\\aero.msstyles.mui";
                if (GetFileAttributesW(mui.c_str()) == INVALID_FILE_ATTRIBUTES)
                    continue;
                wchar_t langs[LOCALE_NAME_MAX_LENGTH + 2] = {};
                wcsncpy_s(langs, fd.cFileName, LOCALE_NAME_MAX_LENGTH);  // double nul list
                if (!SetThreadPreferredUILanguages(MUI_LANGUAGE_NAME, langs, nullptr))
                    continue;
                hr = LoadThemeSections(path, color, size, &sharable, &nonsharable);
                SetThreadPreferredUILanguages(0, nullptr, nullptr);
                rt::Log(L"Start-menu theme: with UI language %s -> 0x%08X", fd.cFileName,
                        (unsigned)hr);
                if (SUCCEEDED(hr))
                    break;
            } while (FindNextFileW(f, &fd));
            FindClose(f);
        }
        if (FAILED(hr))
        {
            rt::Log(L"Start-menu theme: could not load %s (0x%08X) - the menu will miss its RT "
                    L"look",
                    path.c_str(), (unsigned)hr);
            return hr;
        }
    }

    auto local = (LocalThemeFile*)calloc(1, sizeof(LocalThemeFile));
    if (!local)
    {
        CloseHandle(sharable);
        CloseHandle(nonsharable);
        return E_OUTOFMEMORY;
    }
    memcpy(local->header, "thmfile", 7);
    memcpy(local->end, "end", 3);
    local->sharableSection = sharable;
    local->nonsharableSection = nonsharable;
    local->sharableSectionView = MapViewOfFile(sharable, FILE_MAP_READ, 0, 0, 0);
    local->nonsharableSectionView = MapViewOfFile(nonsharable, FILE_MAP_READ, 0, 0, 0);
    if (!local->sharableSectionView || !local->nonsharableSectionView)
    {
        g_localTheme = local;
        ReleaseInactiveTheme();
        return HRESULT_FROM_WIN32(GetLastError());
    }
    g_localTheme = local;
    rt::Log(L"Loaded inactive Start-menu theme: %s color=%s size=%s", path.c_str(), color, size);
    return S_OK;
}

using LoadStringW_t = int(WINAPI*)(HINSTANCE, UINT, LPWSTR, int);
LoadStringW_t pOrigLoadStringW = nullptr;
HINSTANCE g_explorerMui = nullptr;
HINSTANCE g_twinuiMui = nullptr;

int WINAPI Hook_LoadStringW(HINSTANCE inst, UINT id, LPWSTR buf, int cch)
{
    if (const int n = rt::RtShell32String(inst, id, buf, cch))
        return n;
    HMODULE hExplorer = GetModuleHandleW(nullptr);
    HMODULE hTwinui = GetModuleHandleW(L"twinui.dll");
    HINSTANCE alt = nullptr;
    if (inst == hExplorer)
        alt = g_explorerMui;
    else if (inst == hTwinui)
        alt = g_twinuiMui;
    if (alt)
        return pOrigLoadStringW(alt, id, buf, cch);
    return pOrigLoadStringW(inst, id, buf, cch);
}

#define PEARL_RT_COLOR_TYPE_START 282

DWORD g_pearlGateTls = TLS_OUT_OF_INDEXES;
struct PearlGateScope
{
    PearlGateScope() { Adjust(+1); }
    ~PearlGateScope() { Adjust(-1); }
    static void Adjust(int d)
    {
        if (g_pearlGateTls == TLS_OUT_OF_INDEXES)
            return;
        const DWORD err = GetLastError();
        UINT_PTR v = (UINT_PTR)TlsGetValue(g_pearlGateTls);
        v += d;
        TlsSetValue(g_pearlGateTls, (LPVOID)v);
        SetLastError(err);
    }
};
bool InPearlGate()
{
    if (g_pearlGateTls == TLS_OUT_OF_INDEXES)
        return false;
    const DWORD err = GetLastError();
    const bool in = TlsGetValue(g_pearlGateTls) != nullptr;
    SetLastError(err);
    return in;
}

struct PearlLayerRenderData
{
    int f[9];
};

using ImmersiveColor_GetColor_t = DWORD(RT_STDCALL*)(int);
ImmersiveColor_GetColor_t pOrigGetColor = nullptr;

bool IsHighContrastActive()
{
    HIGHCONTRASTW hc = {};
    hc.cbSize = sizeof(hc);
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) &&
           (hc.dwFlags & HCF_HIGHCONTRASTON);
}

DWORD GetRTStartMenuColor()
{
    DWORD value = 0, type = 0, cb = sizeof(value);
    if (SHGetValueW(HKEY_LOCAL_MACHINE,
                    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartMenu\\Colors",
                    L"OverrideColor", &type, &value, &cb) == ERROR_SUCCESS &&
        type == REG_DWORD)
        return value;
    if (IsHighContrastActive())
        return GetSysColor(COLOR_WINDOW);
    return pOrigGetColor ? pOrigGetColor(0) : 0xFF000000;
}

DWORD RT_STDCALL Hook_GetColor(int type)
{
    if (type == PEARL_RT_COLOR_TYPE_START && StartOn() && InPearlGate())
        return GetRTStartMenuColor();
    return pOrigGetColor ? pOrigGetColor(type) : 0;
}

// 36 byte struct by value: x64 ptr to copy, x86 on stack + fastcall
#ifdef RTSHELL_X86
using PearlRenderDataArg = PearlLayerRenderData;
#define RT_RD(d) (&(d))
#else
using PearlRenderDataArg = PearlLayerRenderData*;
#define RT_RD(d) (d)
#endif
using Pearl_LoadColorizedImage_t = HRESULT(RT_FASTCALL*)(PearlRenderDataArg, bool, HBITMAP*);
Pearl_LoadColorizedImage_t pOrigLoadColorizedImage = nullptr;

struct PearlLayer3Entry
{
    int w, h;
    DWORD d7;
    bool valid;
};
PearlLayer3Entry g_layer3[8] = {};

void RememberLayer3(const PearlLayerRenderData* d)
{
    PearlLayer3Entry* freeSlot = nullptr;
    for (PearlLayer3Entry& e : g_layer3)
    {
        if (e.valid && e.w == d->f[3] && e.h == d->f[4])
        {
            e.d7 = (DWORD)d->f[7];
            return;
        }
        if (!e.valid && !freeSlot)
            freeSlot = &e;
    }
    if (freeSlot)
        *freeSlot = {d->f[3], d->f[4], (DWORD)d->f[7], true};
}
bool LookupLayer3(const PearlLayerRenderData* d, DWORD* pd7)
{
    for (const PearlLayer3Entry& e : g_layer3)
        if (e.valid && e.w == d->f[3] && e.h == d->f[4])
        {
            *pd7 = e.d7;
            return true;
        }
    return false;
}

HRESULT RT_FASTCALL Hook_LoadColorizedImage(PearlRenderDataArg arg, bool fFlag, HBITMAP* phbmp)
{
    PearlLayerRenderData* d = RT_RD(arg);
    if (d && StartOn() && d->f[6] == 1)
    {
        if (d->f[8] == 0)
            RememberLayer3(d);
        else if (d->f[8] == PEARL_RT_COLOR_TYPE_START)
        {
            DWORD l3 = 0;
            if (LookupLayer3(d, &l3))
            {
                const DWORD before = (DWORD)d->f[7];
                d->f[7] = (int)((before & 0x00FF0000u) | (l3 & 0xFF00FFFFu));
            }
        }
    }
    PearlGateScope gate;
    return pOrigLoadColorizedImage(arg, fFlag, phbmp);
}

using Pearl_RepaintInternal_t = HRESULT(RT_THISCALL*)(void* RT_EDX, HDC, int, const void*);
Pearl_RepaintInternal_t pOrigRepaintInternal = nullptr;
HRESULT RT_THISCALL Hook_RepaintInternal(void* self RT_EDX, HDC hdc, int target, const void* data)
{
    PearlGateScope gate;
    return pOrigRepaintInternal(self RT_EDX_ARG, hdc, target, data);
}

using Pearl_UpdateLayerVisibility_t = void(RT_THISCALL*)(void* RT_EDX);
Pearl_UpdateLayerVisibility_t pOrigUpdateLayerVisibility = nullptr;
void RT_THISCALL Hook_UpdateLayerVisibility(void* self RT_EDX)
{
    pOrigUpdateLayerVisibility(self RT_EDX_ARG);
    // menu pearl state + layer 1 visibility byte (x64 +0x7C, x86 +0x5C)
    if (self && StartOn() && *(int*)((char*)self + RT_OFF(0x1C, 0x18)) == 2)
        *((BYTE*)self + RT_OFF(0x7C, 0x5C) + 0x24) = 0;
}

using CPearl_void_t = void(RT_THISCALL*)(void* RT_EDX);
using CPearl_hr_t = HRESULT(RT_THISCALL*)(void* RT_EDX);
using CPearl_Initialize_t = HRESULT(RT_THISCALL*)(void* RT_EDX, HWND, void*);
using CPearl_IsOpen_t = bool(RT_THISCALL*)(void* RT_EDX);
using CPearl_OnShown_t = void(RT_THISCALL*)(void* RT_EDX, bool, HWND*);
using CTray_WndProc_t = LRESULT(RT_THISCALL*)(void* RT_EDX, HWND, UINT, WPARAM, LPARAM);
// fastcall on x86
using DesktopV2_Create_t = HRESULT(RT_FASTCALL*)(IMenuPopup**, IMenuBand**, void**, IUnknown**, HWND);
using DesktopV2_Build_t = HRESULT(RT_FASTCALL*)(void*, DWORD);
using ShowStartView_t = HRESULT(RT_STDCALL*)(void*, int, int);

CPearl_Initialize_t pOrigInitialize = nullptr;
CPearl_void_t pOrigBuildStartMenu = nullptr;
CPearl_void_t pOrigDisplayStartMenu = nullptr;
CPearl_hr_t pOrigShowStartPage = nullptr;
CPearl_void_t pOrigCloseStartMenu = nullptr;
CPearl_void_t pOrigDestroyStartMenu = nullptr;
CPearl_hr_t pOrigUpdateTheme = nullptr;
CPearl_IsOpen_t pfnIsStartMenuOpen = nullptr;
CPearl_OnShown_t pOrigOnStartMenuShownOnPearl = nullptr;
CTray_WndProc_t pOrigTrayWndProc = nullptr;
DesktopV2_Create_t pOrigDesktopV2_Create = nullptr;
DesktopV2_Build_t pOrigDesktopV2_Build = nullptr;
ShowStartView_t pOrigShowStartView = nullptr;

UINT g_msgPearlRefresh = 0;
bool CallPearlUpdateTheme(void* pearl)
{
    __try
    {
        pOrigUpdateTheme(pearl RT_EDX_ARG);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// open state tracking if CPearl::IsStartMenuOpen isnt there
void* g_pearlKeys[8] = {};
int g_pearlOpen[8] = {};
ULONGLONG g_lastClose = 0;
void* g_mainPearl = nullptr;
HMONITOR g_menuMon = nullptr;   // where the menu was shown last
HMONITOR g_clickMon = nullptr;  // start button just clicked, till 0x568 gets there

bool PearlGetOpen(void* p)
{
    for (int i = 0; i < 8; i++)
        if (g_pearlKeys[i] == p)
            return g_pearlOpen[i] != 0;
    return false;
}
void PearlSetOpen(void* p, bool open)
{
    int freeSlot = -1;
    for (int i = 0; i < 8; i++)
    {
        if (g_pearlKeys[i] == p)
        {
            if (!open && g_pearlOpen[i])
                g_lastClose = GetTickCount64();
            g_pearlOpen[i] = open ? 1 : 0;
            return;
        }
        if (freeSlot < 0 && !g_pearlKeys[i])
            freeSlot = i;
    }
    if (freeSlot >= 0)
    {
        g_pearlKeys[freeSlot] = p;
        g_pearlOpen[freeSlot] = open ? 1 : 0;
    }
}

HRESULT Hook_DesktopV2_Build(void* deskHost, DWORD flags)
{
    return pOrigDesktopV2_Build ? pOrigDesktopV2_Build(deskHost, flags) : E_FAIL;
}

void BuildStartMenu(void* self);
void RT_THISCALL Hook_BuildStartMenu(void* self RT_EDX)
{
    BuildStartMenu(self);
}
void BuildStartMenu(void* self)
{
    rt::Log(L"BuildStartMenu: entry self=%p StartOn=%d", self, StartOn() ? 1 : 0);
    EnsureOptionMsgHook();
    LogOptionValues(L"menu build");
    if (!StartOn() || !self)
    {
        if (pOrigBuildStartMenu)
            pOrigBuildStartMenu(self RT_EDX_ARG);
        return;
    }

    // same sequence as the windcrack mod, seh just so a fault logs instead of killing explorer
    __try
    {
        if (pOrigCloseStartMenu)
            pOrigCloseStartMenu(self RT_EDX_ARG);

        // notify the container (slot 3) like rt, CPearl+0xB8 (x86 +0x7C), thiscall on x86 not com
        void** ppContainer = (void**)((char*)self + RT_OFF(0xB8, 0x7C));
        if (*ppContainer)
        {
            void* container = *ppContainer;
            void** vtbl = *(void***)container;
            if (vtbl && vtbl[3])
                ((void(RT_THISCALL*)(void* RT_EDX))vtbl[3])(container RT_EDX_ARG);
        }

        if (pOrigDestroyStartMenu)
            pOrigDestroyStartMenu(self RT_EDX_ARG);

        HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
        if (!tray || !pOrigDesktopV2_Create)
        {
            rt::Log(L"BuildStartMenu: tray=%p create=%p - bailing", tray, pOrigDesktopV2_Create);
            __leave;
        }

        IMenuPopup* popup = nullptr;
        IMenuBand* band = nullptr;
        void* deskHost = nullptr;
        IUnknown* unk = nullptr;
        HRESULT hr = pOrigDesktopV2_Create(&popup, &band, &deskHost, &unk, tray);
        rt::Log(L"BuildStartMenu: DesktopV2_Create hr=0x%08X popup=%p host=%p", (unsigned)hr,
                popup, deskHost);
        if (FAILED(hr) || !deskHost)
            __leave;

        if (popup)
        {
            void** vtbl = *(void***)popup;
            if (vtbl && vtbl[0])
            {
                using QI_t = HRESULT(STDMETHODCALLTYPE*)(void*, REFIID, void**);
                ((QI_t)vtbl[0])(popup, IID_IStartMenuPopup_local, (void**)((char*)self + RT_OFF(0xA0, 0x70)));
            }
        }
        // pearl owns the IMenuBand like rt, hover needs it
        if (band)
        {
            IUnknown** slot = (IUnknown**)((char*)self + RT_OFF(0xA8, 0x74));
            if (*slot)  // DestroyStartMenu normally already cleared it
            {
                (*slot)->Release();
                *slot = nullptr;
            }
            *slot = (IUnknown*)band;  // pearl owns the ref now
            band = nullptr;
            rt::Log(L"BuildStartMenu: IMenuBand stored in CPearl+0xA8 (tray loop -> IsMenuMessage -> host)");
        }
        if (unk)
            IUnknown_SetSite(unk, reinterpret_cast<IUnknown*>((char*)self + RT_OFF(0x10, 0x8)));

        HRESULT bhr = Hook_DesktopV2_Build(deskHost, 0);
        rt::Log(L"BuildStartMenu: DesktopV2_Build hr=0x%08X", (unsigned)bhr);

        if (popup)
            ((IUnknown*)popup)->Release();
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        rt::Log(L"BuildStartMenu: EXCEPTION 0x%08X", (unsigned)GetExceptionCode());
    }
}

// pOrig can be null if minhook refused the prologue
void RT_THISCALL Hook_DisplayStartMenu(void* self RT_EDX)
{
    rt::Log(L"DisplayStartMenu: self=%p orig=%p", self, pOrigDisplayStartMenu);
    if (pOrigDisplayStartMenu)
        pOrigDisplayStartMenu(self RT_EDX_ARG);
}
void RT_THISCALL Hook_CloseStartMenu(void* self RT_EDX)
{
    PearlSetOpen(self, false);
    if (pOrigCloseStartMenu)
        pOrigCloseStartMenu(self RT_EDX_ARG);
}
void RT_THISCALL Hook_DestroyStartMenu(void* self RT_EDX)
{
    PearlSetOpen(self, false);
    if (pOrigDestroyStartMenu)
        pOrigDestroyStartMenu(self RT_EDX_ARG);
}
void RT_THISCALL Hook_OnStartMenuShownOnPearl(void* self RT_EDX, bool open, HWND* pphwnd)
{
    PearlSetOpen(self, open);
    if (pOrigOnStartMenuShownOnPearl)
        pOrigOnStartMenuShownOnPearl(self RT_EDX_ARG, open, pphwnd);
}

// build the menu if needed and show it, guarded cause DisplayStartMenu can call back into us
volatile LONG g_opening = 0;
void OpenMenu(void* pearl)
{
    if (!pearl)
        return;
    if (InterlockedCompareExchange(&g_opening, 1, 0) != 0)
        return;
    // build if explorer asked before we got in
    void* popupField = nullptr;
    __try
    {
        popupField = *(void**)((char*)pearl + RT_OFF(0xA0, 0x70));
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        popupField = nullptr;
    }
    rt::Log(L"OpenMenu: pearl=%p popup(+0xA0)=%p", pearl, popupField);
    if (!popupField)
        BuildStartMenu(pearl);
    Hook_DisplayStartMenu(pearl RT_EDX_ARG);
    InterlockedExchange(&g_opening, 0);
}

// start button path. like rt: close the menu if its open on another monitor, then the stock code moves the
// launcher to the monitor of this button and calls ShowStartView (-> 0x568). the menu opens where the launcher is
HRESULT RT_THISCALL Hook_ShowStartPage(void* self RT_EDX)
{
    if (StartOn() && self && pOrigShowStartPage)
    {
        const HWND button = *(HWND*)((char*)self + RT_OFF(8, 4));
        const HMONITOR mon = MonitorFromWindow(button, MONITOR_DEFAULTTONEAREST);
        rt::Log(L"ShowStartPage: button=%p monitor=%p, menu was on %p", button, mon, g_menuMon);
        if (g_mainPearl && pfnIsStartMenuOpen && pfnIsStartMenuOpen(g_mainPearl RT_EDX_ARG) && g_menuMon != mon)
            Hook_CloseStartMenu(g_mainPearl RT_EDX_ARG);
        g_clickMon = mon;
        const HRESULT hr = pOrigShowStartPage(self RT_EDX_ARG);
        if (SUCCEEDED(hr))
            return hr;
        g_clickMon = nullptr;
        rt::Log(L"ShowStartPage: stock path failed 0x%08X", (unsigned)hr);
    }
    if (StartOn() && self)
    {
        HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
        rt::Log(L"ShowStartPage: posting 0x568 to tray=%p", tray);
        if (tray)
        {
            PostMessageW(tray, 0x568, (WPARAM)1, 0);
            return 0;
        }
    }
    return pOrigShowStartPage ? pOrigShowStartPage(self RT_EDX_ARG) : S_OK;
}

// monitor the menu is on right now
HMONITOR MenuMonitor()
{
    for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, L"DV2ControlHost", nullptr)) != nullptr;)
    {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId() && IsWindowVisible(h))
            return MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
    }
    return nullptr;
}

LRESULT RT_THISCALL Hook_TrayWndProc(void* self RT_EDX, HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg && msg == g_msgPearlRefresh)
    {
        if (self && pOrigUpdateTheme)
        {
            const bool ok = CallPearlUpdateTheme((char*)self + kTrayPearl);
            if (HWND pearlWnd = FindWindowExW(hWnd, nullptr, L"Start", nullptr))
                InvalidateRect(pearlWnd, nullptr, TRUE);
            rt::Log(L"Start button refresh: %s", ok ? L"ok" : L"EXCEPTION");
        }
        return 0;
    }
    if (StartOn())
    {
        if (msg == 0x40D || msg == 0x568)
            rt::Log(L"Tray: msg=0x%X wParam=%Iu self=%p", msg, wParam, self);
        if (msg == 0x40D)  // rebuild
        {
            if (self)
                BuildStartMenu((char*)self + kTrayPearl);
            return 0;
        }
        if (msg == 0x568)  // toggle/show
        {
            if (self && pOrigDisplayStartMenu)
            {
                void* pearl = (char*)self + kTrayPearl;
                g_mainPearl = pearl;
                const HMONITOR clicked = g_clickMon;
                g_clickMon = nullptr;
                const bool isOpen = pfnIsStartMenuOpen ? pfnIsStartMenuOpen(pearl RT_EDX_ARG)
                                                       : PearlGetOpen(pearl);
                const bool toggles = wParam <= 11 && ((0x826u >> wParam) & 1u) != 0;
                rt::Log(L"Tray 0x568: isOpen=%d toggles=%d", isOpen ? 1 : 0, toggles ? 1 : 0);
                if (isOpen && toggles)
                    Hook_CloseStartMenu(pearl RT_EDX_ARG);
                else if (!isOpen && toggles && GetTickCount64() - g_lastClose < 300 &&
                         (!clicked || clicked == g_menuMon))
                    ;  // debounce, not when its the button of another monitor
                else
                {
                    OpenMenu(pearl);
                    const HMONITOR now = MenuMonitor();
                    g_menuMon = now ? now : clicked;
                    rt::Log(L"Tray 0x568: menu on monitor %p (clicked %p)", g_menuMon, clicked);
                }
            }
            return 0;
        }
    }
    return pOrigTrayWndProc(self RT_EDX_ARG, hWnd, msg, wParam, lParam);
}

HRESULT RT_STDCALL Hook_ShowStartView(void* self, int method, int flags)
{
    if (StartOn())
    {
        HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
        rt::Log(L"ShowStartView: redirect to menu, tray=%p (method=%d flags=%d)", tray, method,
                flags);
        if (tray)
            PostMessageW(tray, 0x568, (WPARAM)method, 0);  // rt passes the method too
        return 0;
    }
    return pOrigShowStartView ? pOrigShowStartView(self, method, flags) : 0;
}

// dui element array: UINT then first item/buffer ptr (+8 on x64, +4 on x86)
struct DuiElementArray
{
    UINT sizeAndFlags;
    void* bufferOrFirstItem;
};
static_assert(offsetof(DuiElementArray, bufferOrFirstItem) == RT_OFF(8, 4), "DirectUI array layout");
// all dui members are thiscall on x86
using Element_SetClass_t = HRESULT(RT_THISCALL*)(void* RT_EDX, const wchar_t*);
using Element_GetChildren_t = DuiElementArray*(RT_THISCALL*)(void* RT_EDX, void**);
using Value_Release_t = void(RT_THISCALL*)(void* RT_EDX);
using RichText_SetInt_t = HRESULT(RT_THISCALL*)(void* RT_EDX, int);
using DuiCreateElement_t = HRESULT(RT_THISCALL*)(void* RT_EDX, const wchar_t*, void*, void*, DWORD*, void**);
using Element_FireEvent_t = void(RT_THISCALL*)(void* RT_EDX, void*, bool, bool);

using Element_SetInt_t = HRESULT(RT_THISCALL*)(void* RT_EDX, int);
using Element_SetFontFace_t = HRESULT(RT_THISCALL*)(void* RT_EDX, const wchar_t*);
Element_SetInt_t pfnElement_SetFontSize = nullptr;
Element_SetInt_t pfnElement_SetFontWeight = nullptr;
Element_SetInt_t pfnElement_SetFontStyle = nullptr;
Element_SetFontFace_t pfnElement_SetFontFace = nullptr;
Element_SetFontFace_t pfnElement_SetFont = nullptr;  // whole "size;weight;style;face" string, parsed like markup
Element_SetClass_t pfnElement_SetClass = nullptr;
Element_GetChildren_t pfnElement_GetChildren = nullptr;
Value_Release_t pfnValue_Release = nullptr;
RichText_SetInt_t pfnRichText_SetBaseline = nullptr;
RichText_SetInt_t pfnRichText_SetLineSpacing = nullptr;
DuiCreateElement_t pOrigDuiCreateElement = nullptr;
Element_FireEvent_t pOrigFireEvent = nullptr;

// find export by mangled name prefix so we dont hardcode manglings
void* FindExportPrefix(HMODULE m, const char* prefix, const char* mustContain = nullptr)
{
    if (!m)
        return nullptr;
    auto base = (BYTE*)m;
    auto nt = (PIMAGE_NT_HEADERS)(base + ((PIMAGE_DOS_HEADER)base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY& d = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!d.VirtualAddress)
        return nullptr;
    auto ex = (PIMAGE_EXPORT_DIRECTORY)(base + d.VirtualAddress);
    auto names = (DWORD*)(base + ex->AddressOfNames);
    auto ords = (WORD*)(base + ex->AddressOfNameOrdinals);
    auto funcs = (DWORD*)(base + ex->AddressOfFunctions);
    const size_t plen = strlen(prefix);
    for (DWORD i = 0; i < ex->NumberOfNames; ++i)
    {
        const char* n = (const char*)(base + names[i]);
        if (strncmp(n, prefix, plen) == 0 && (!mustContain || strstr(n, mustContain)))
            return base + funcs[ords[i]];
    }
    return nullptr;
}

thread_local bool g_inSysTileInit = false;
thread_local void* g_sysTileRoot = nullptr;

HRESULT RT_THISCALL Hook_DuiCreateElement(void* self RT_EDX, const wchar_t* resid, void* parent,
                                          void* unk, DWORD* cookie, void** out)
{
    HRESULT hr = pOrigDuiCreateElement(self RT_EDX_ARG, resid, parent, unk, cookie, out);
    if (g_inSysTileInit && SUCCEEDED(hr) && parent && resid && _wcsicmp(resid, L"main") == 0)
        g_sysTileRoot = parent;
    return hr;
}

HRESULT ApplyStartMenuClassToTree(void* el, UINT depth, UINT* count)
{
    if (!el || depth >= 256)
        return E_FAIL;
    HRESULT hr = pfnElement_SetClass(el RT_EDX_ARG, L"StartMenu");
    if (FAILED(hr))
        return hr;
    if (hr != S_FALSE)
        ++*count;
    void* childrenValue = nullptr;
    DuiElementArray* children = pfnElement_GetChildren(el RT_EDX_ARG, &childrenValue);
    if (children)
    {
        const UINT n = children->sizeAndFlags & 0x0FFFFFFF;
        void** items = (children->sizeAndFlags & 0x10000000) ? (void**)children->bufferOrFirstItem
                                                              : &children->bufferOrFirstItem;
        for (UINT i = 0; i < n; ++i)
        {
            HRESULT c = ApplyStartMenuClassToTree(items[i], depth + 1, count);
            if (FAILED(c))
            {
                hr = c;
                break;
            }
        }
    }
    if (childrenValue)
        pfnValue_Release(childrenValue RT_EDX_ARG);
    return FAILED(hr) ? hr : S_OK;
}

using SystemTile_Initialize_t = HRESULT(RT_THISCALL*)(void* RT_EDX);
SystemTile_Initialize_t pOrigSystemTileInit = nullptr;
HRESULT RT_THISCALL Hook_SystemTileInit(void* self RT_EDX)
{
    g_inSysTileInit = true;
    g_sysTileRoot = nullptr;
    HRESULT hr = pOrigSystemTileInit(self RT_EDX_ARG);
    g_inSysTileInit = false;
    if (SUCCEEDED(hr) && StartOn() && g_sysTileRoot && pfnElement_SetClass &&
        pfnElement_GetChildren && pfnValue_Release)
    {
        UINT n = 0;
        HRESULT c = ApplyStartMenuClassToTree(g_sysTileRoot, 0, &n);
        rt::Log(L"SystemTile: SetClass(StartMenu) hr=0x%08X on %u elements", (unsigned)c, n);
    }
    g_sysTileRoot = nullptr;
    return hr;
}

struct LauncherSettings_t
{
    char pad[2];
    bool _fNeedToReadForcedScaleFactorFromRegistry;  // +2
    char pad2[9];
    int32_t _forcedScaleFactorForAllParts;  // +0xC
    char pad3[8];
    HWND _hwndForScaleFactors;  // +0x18
};
LauncherSettings_t* g_pLauncherSettings = nullptr;
using GetScaleFactorForPart_t = int(RT_THISCALL*)(void* RT_EDX, int);
GetScaleFactorForPart_t pfnGetScaleFactorForPart = nullptr;

// static, fastcall on x86 (apps ecx, site edx)
using HostElement_Create_t = HRESULT(RT_FASTCALL*)(void*, bool, unsigned int, IUnknown*, void**);
HostElement_Create_t pOrigHostElementCreate = nullptr;
HRESULT RT_FASTCALL Hook_HostElementCreate(void* apps, bool site, unsigned int host, IUnknown* a4,
                                           void** out)
{
    int32_t scale = 0;
    bool needReg = false;
    HWND hwnd = nullptr;
    if (g_pLauncherSettings)
    {
        scale = g_pLauncherSettings->_forcedScaleFactorForAllParts;
        needReg = g_pLauncherSettings->_fNeedToReadForcedScaleFactorFromRegistry;
        hwnd = g_pLauncherSettings->_hwndForScaleFactors;
    }
    HRESULT hr = pOrigHostElementCreate(apps, site, host, a4, out);
    if (StartOn() && g_pLauncherSettings)
    {
        g_pLauncherSettings->_forcedScaleFactorForAllParts = scale;
        g_pLauncherSettings->_fNeedToReadForcedScaleFactorFromRegistry = needReg;
        g_pLauncherSettings->_hwndForScaleFactors = hwnd;
    }
    return hr;
}

using GridPane_CreatePane_t = HRESULT(RT_STDCALL*)(void*, int, int, int, int, int, HWND);
GridPane_CreatePane_t pOrigGridPaneCreatePane = nullptr;
HRESULT RT_STDCALL Hook_GridPaneCreatePane(void* self, int a, int b, int c, int d, int e, HWND parent)
{
    if (StartOn() && g_pLauncherSettings && parent)
    {
        // RegisterHWNDForScaling / SetRTL which amd64 doesnt do anymore
        g_pLauncherSettings->_fNeedToReadForcedScaleFactorFromRegistry = true;
        g_pLauncherSettings->_forcedScaleFactorForAllParts = 0;
        g_pLauncherSettings->_hwndForScaleFactors = parent;
        const bool rtl = (GetWindowLongW(parent, GWL_EXSTYLE) & WS_EX_LAYOUTRTL) != 0;
        reinterpret_cast<unsigned char*>(g_pLauncherSettings)[1] = rtl ? 1 : 0;
        rt::Log(L"GridPane::CreatePane: scaling hwnd=%p rtl=%d", parent, rtl ? 1 : 0);
    }
    return pOrigGridPaneCreatePane(self, a, b, c, d, e, parent);
}

int ScaledIntFromTwinUiString(UINT id, int scale)
{
    if (!g_twinuiMui)
        return 0;
    wchar_t buf[12] = {};
    const int n = LoadStringW(g_twinuiMui, id, buf, ARRAYSIZE(buf));
    if (n <= 0 || n > (int)ARRAYSIZE(buf))
        return 0;
    const int v = _wtoi(buf);
    return v > 0 ? v * scale / 100 : v;
}

// rt name font from twinui mui #12001, baseline 18 spacing 28
int DuiFontWeight(const wchar_t* w)
{
    static const struct
    {
        const wchar_t* name;
        int weight;
    } kWeights[] = {{L"Thin", 100},     {L"ExtraLight", 200}, {L"UltraLight", 200},
                    {L"Light", 300},    {L"SemiLight", 350},  {L"Normal", 400},
                    {L"Regular", 400},  {L"Medium", 500},     {L"SemiBold", 600},
                    {L"DemiBold", 600}, {L"Bold", 700},       {L"ExtraBold", 800},
                    {L"UltraBold", 800}, {L"Black", 900},     {L"Heavy", 900}};
    for (const auto& k : kWeights)
        if (_wcsicmp(w, k.name) == 0)
            return k.weight;
    const int n = _wtoi(w);
    return n > 0 ? n : 0;
}

void ApplyRtNameFont(void* displayName, int scale)
{
    (void)scale;
    if (!displayName || !pfnElement_SetFont)
        return;
    // rt sets no font here: CImmersiveSystemTile::_Initialize puts class "StartMenu" on the tile tree and
    // twinui's markup gives the name resstr(12016) = "11;Semilight;None;Segoe UI". x64's mui has no 12016 so
    // that markup font never comes through, hand the same string to dui's own font parser (pixel-identical to rt)
    wchar_t menuSpec[128] = {};
    if (!g_twinuiMui || LoadStringW(g_twinuiMui, 12016, menuSpec, ARRAYSIZE(menuSpec)) <= 0)
        lstrcpynW(menuSpec, L"11;Semilight;None;Segoe UI", ARRAYSIZE(menuSpec));
    const HRESULT hr = pfnElement_SetFont(displayName RT_EDX_ARG, menuSpec);
    static volatile LONG s_n = 0;
    if (InterlockedIncrement(&s_n) <= 3)
        rt::Log(L"AdjustName: RT name font '%s' hr=0x%08X", menuSpec, (unsigned)hr);
}

using AdjustName_t = void(RT_THISCALL*)(void* RT_EDX);
AdjustName_t pOrigAdjustName = nullptr;
void RT_THISCALL Hook_AdjustName(void* self RT_EDX)
{
    pOrigAdjustName(self RT_EDX_ARG);
    if (!StartOn() || !self || !g_pLauncherSettings || !pfnGetScaleFactorForPart ||
        !pfnRichText_SetBaseline || !pfnRichText_SetLineSpacing)
        return;
    const int scale = pfnGetScaleFactorForPart(g_pLauncherSettings RT_EDX_ARG, 0);
    // name RichText (+0xBC on arm and x86)
    void* displayName = *reinterpret_cast<void**>((char*)self + RT_OFF(0x128, 0xBC));
    if (!displayName)
        return;
    int baseline = ScaledIntFromTwinUiString(12019, scale);
    if (!baseline)
        baseline = 18;
    int spacing = ScaledIntFromTwinUiString(12022, scale);
    if (!spacing)
        spacing = 28;
    ApplyRtNameFont(displayName, scale);  // font first, baseline/spacing are its metrics
    pfnRichText_SetBaseline(displayName RT_EDX_ARG, baseline);
    pfnRichText_SetLineSpacing(displayName RT_EDX_ARG, spacing);
    rt::Log(L"AdjustName: scale=%d baseline=%d spacing=%d", scale, baseline, spacing);
}

// menu provider is env 1 which amd64 ignores, fake 0 for the call + use start screens options
using SubscribeToTiles_t = INT_PTR(RT_STDCALL*)(void*, void*, void*, void*, void*);
SubscribeToTiles_t pOrigSubscribeToTiles = nullptr;
volatile LONG g_startSubOptions = -1;  // start screens last SubscribeToTiles options

INT_PTR RT_STDCALL Hook_SubscribeToTiles(void* self, void* a, void* b, void* c, void* d)
{
    DWORD* env = self ? reinterpret_cast<DWORD*>((char*)self + kProviderKind) : nullptr;
    const bool fix = env && *env == 1 && StartOn();
    if (env && *env == 0)
    {
        InterlockedExchange(&g_startSubOptions, (LONG)(size_t)d);
        return pOrigSubscribeToTiles(self, a, b, c, d);
    }
    void* opts = d;
    const LONG startOpts = g_startSubOptions;
    if (fix && startOpts >= 0 && (size_t)startOpts != (size_t)d)
        opts = (void*)(size_t)(DWORD)((DWORD)(size_t)d | (DWORD)startOpts);
    if (fix)
        *env = 0;
    INT_PTR r = pOrigSubscribeToTiles(self, a, b, c, opts);
    if (fix)
        *env = 1;
    static volatile LONG s_n = 0;
    if (fix && InterlockedIncrement(&s_n) <= 10)
        rt::Log(L"SubscribeToTiles: menu provider %p fixed, options 0x%IX%s, ret=0x%IX", self,
                (size_t)d, opts != d ? L" + Start screen's" : L"", (size_t)r);
    return r;
}

// menu provider needs the tile cache too, kind 0 for the call
using SetResourceSelectors_t = HRESULT(RT_STDCALL*)(void*, int, int);
SetResourceSelectors_t pOrigSetResourceSelectors = nullptr;
HRESULT RT_STDCALL Hook_SetResourceSelectors(void* self, int scale, int theme)
{
    DWORD* kind = self ? reinterpret_cast<DWORD*>((char*)self + kProviderKind) : nullptr;
    const bool fix = kind && *kind == 1 && StartOn();
    if (fix)
        *kind = 0;
    const HRESULT hr = pOrigSetResourceSelectors(self, scale, theme);
    if (fix)
        *kind = 1;
    if (fix)
        rt::Log(L"SetResourceSelectors: menu provider %p -> 0x%08X", self, (unsigned)hr);
    return hr;
}

using IsBottomCorner_t = bool(RT_THISCALL*)(void* RT_EDX);
IsBottomCorner_t pOrigIsBottomCorner = nullptr;
bool RT_THISCALL Hook_IsBottomCorner(void* self RT_EDX)
{
    if (StartOn())
        return false;
    return pOrigIsBottomCorner(self RT_EDX_ARG);
}

// no corner start tip / switch list fix when the menu is on, rt has || IsStartMenuEnabled() there
using SwitchModeView_UpdatePearlInfo_t = HRESULT(RT_STDCALL*)(void*, int, const void*);
SwitchModeView_UpdatePearlInfo_t pOrigSmvUpdatePearlInfo = nullptr;
HRESULT RT_STDCALL Hook_SmvUpdatePearlInfo(void* self, int hasPearl, const void* props)
{
    const bool force = !hasPearl && props && StartOn();
    static volatile LONG s_n = 0;
    if (force && InterlockedIncrement(&s_n) <= 5)
        rt::Log(L"Start tip: UpdatePearlInfo(no pearl in the corner) -> pearl present (Start menu on, as in RT)");
    return pOrigSmvUpdatePearlInfo(self, force ? 1 : hasPearl, props);
}

DWORD g_switchListGateTls = TLS_OUT_OF_INDEXES;
struct SwitchListGate
{
    SwitchListGate() { Set(+1); }
    ~SwitchListGate() { Set(-1); }
    static void Set(int d)
    {
        if (g_switchListGateTls == TLS_OUT_OF_INDEXES)
            return;
        UINT_PTR v = (UINT_PTR)TlsGetValue(g_switchListGateTls);
        TlsSetValue(g_switchListGateTls, (LPVOID)(v + d));
    }
    static bool In()
    {
        return g_switchListGateTls != TLS_OUT_OF_INDEXES && TlsGetValue(g_switchListGateTls) != nullptr;
    }
};

using SwitchList_PositionWindow_t = void(RT_THISCALL*)(void* RT_EDX, const void*);
SwitchList_PositionWindow_t pOrigSwitchListPositionWindow = nullptr;
void RT_THISCALL Hook_SwitchListPositionWindow(void* self RT_EDX, const void* props)
{
    SwitchListGate g;
    pOrigSwitchListPositionWindow(self RT_EDX_ARG, props);
}

using SwitchListItem_SetDesktopPearl_t = void(RT_STDCALL*)(void*, const void*);
SwitchListItem_SetDesktopPearl_t pOrigSetDesktopPearl = nullptr;
void RT_STDCALL Hook_SetDesktopPearl(void* self, const void* props)
{
    SwitchListGate g;
    pOrigSetDesktopPearl(self, props);
}

using SwitchList_IsTaskbarVisible_t = bool(RT_STDCALL*)(void*);
SwitchList_IsTaskbarVisible_t pOrigIsTaskbarVisible = nullptr;
bool RT_STDCALL Hook_IsTaskbarVisible(void* self)
{
    if (SwitchListGate::In() && StartOn())
    {
        static volatile LONG s_n = 0;
        if (InterlockedIncrement(&s_n) <= 5)
            rt::Log(L"Switch list: IsTaskbarVisible -> true (Start menu on, as in RT)");
        return true;
    }
    return pOrigIsTaskbarVisible(self);
}

// esc gives focus back to the pearl, dont draw it as hover
volatile LONG g_dismissFocus = 0;
volatile ULONGLONG g_dismissFocusTick = 0;  // menu closed notification can come a bit later

using SetFocusToStartButton_t = void(RT_THISCALL*)(void* RT_EDX);
SetFocusToStartButton_t pOrigSetFocusToStartButton = nullptr;
void RT_THISCALL Hook_SetFocusToStartButton(void* self RT_EDX)
{
    g_dismissFocusTick = GetTickCount64();
    InterlockedIncrement(&g_dismissFocus);
    pOrigSetFocusToStartButton(self RT_EDX_ARG);
    InterlockedDecrement(&g_dismissFocus);
    g_dismissFocusTick = GetTickCount64();
}

using UpdateState_t = long(RT_THISCALL*)(void* RT_EDX, int, bool);
UpdateState_t pOrigUpdateState = nullptr;
long RT_THISCALL Hook_UpdateState(void* self RT_EDX, int state, bool animate)
{
    int effective = state;
    if (StartOn())
    {
        const bool open = PearlGetOpen(self);
        if (open && state != 2)
            effective = 2;
        else if (!open && state == 2)
            effective = 1;
        else if (!open && state == 3 &&
                 (g_dismissFocus > 0 || GetTickCount64() - g_dismissFocusTick < 600))
            effective = 0;
    }
    return pOrigUpdateState(self RT_EDX_ARG, effective, animate);
}

void RT_THISCALL Hook_FireEvent(void* self RT_EDX, void* ev, bool full, bool bubble)
{
    if (!self)
        return;  // rt menu sometimes fires on a null element
    pOrigFireEvent(self RT_EDX_ARG, ev, full, bubble);
}

using Tickle_IsAnimatable_t = HRESULT(RT_THISCALL*)(void* RT_EDX, unsigned int, bool*);
Tickle_IsAnimatable_t pOrigTickleIsAnimatable = nullptr;

void ModuleOffset(void* addr, wchar_t* out, size_t cch)
{
    HMODULE mod = nullptr;
    wchar_t path[MAX_PATH] = L"?";
    if (addr && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCWSTR)addr, &mod) && mod)
        GetModuleFileNameW(mod, path, MAX_PATH);
    const wchar_t* leaf = wcsrchr(path, L'\\');
    _snwprintf_s(out, cch, _TRUNCATE, L"%s+0x%llX", leaf ? leaf + 1 : path,
                 mod ? (unsigned long long)((char*)addr - (char*)mod) : 0ULL);
}

// menu grid uses start screen coords so the scroll test always fails, unbounded rect while in it
using GetWindowRect_t = BOOL(WINAPI*)(HWND, LPRECT);
GetWindowRect_t pOrigGetWindowRect = nullptr;
thread_local bool t_inIsAnim = false;  // inside _IsAnimatableTile

struct WrProbe
{
    int calls;
    HWND hwnd;
    bool menu;
};
thread_local WrProbe t_wrProbe = {};

BOOL WINAPI Hook_GetWindowRect(HWND hwnd, LPRECT rc)
{
    const BOOL ok = pOrigGetWindowRect(hwnd, rc);
    if (!t_inIsAnim)
        return ok;
    WrProbe& p = t_wrProbe;
    ++p.calls;
    p.hwnd = hwnd;
    p.menu = IsInStartMenuWindow(hwnd);
    if (p.menu && rc)
    {
        rc->left = rc->top = -0x3FFFFFFF;
        rc->right = rc->bottom = 0x3FFFFFFF;
        SetLastError(ERROR_SUCCESS);
        return TRUE;
    }
    return ok;
}

// site slot 6, tells which apps the menu tiles are
using View_GetNextTickle_t = HRESULT(RT_STDCALL*)(void*, const wchar_t*, int*);  // com
View_GetNextTickle_t pOrigViewGetNextTickle = nullptr;
volatile LONG g_viewNextTickleHooked = 0;

void NoteTickleApp(void* site, const wchar_t* app, HRESULT hr, int state);

HRESULT RT_STDCALL Hook_ViewGetNextTickle(void* site, const wchar_t* app, int* state)
{
    const HRESULT hr = pOrigViewGetNextTickle(site, app, state);
    NoteTickleApp(site, app, hr, state ? *state : 0);
    return hr;
}

void HookViewGetNextTickle(void* tickle)
{
    if (InterlockedCompareExchange(&g_viewNextTickleHooked, 1, 0) != 0)
        return;
    void* fn = nullptr;
    __try
    {
        void* site = *(void**)tickle;
        fn = (*(void***)site)[6];
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        fn = nullptr;
    }
    HMODULE mod = nullptr;
    if (!fn || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCWSTR)fn, &mod) ||
        mod != GetModuleHandleW(L"twinui.dll"))
    {
        rt::Log(L"Tiles: tickle site slot 6 %p is not in twinui - not hooked", fn);
        return;
    }
    const bool ok = rt::Hook(fn, (void*)Hook_ViewGetNextTickle, (void**)&pOrigViewGetNextTickle);
    wchar_t pos[96];
    ModuleOffset(fn, pos, 96);
    rt::Log(L"Tiles: CTileView::GetNextTickleNotificationState (%s) hooked=%d", pos, ok ? 1 : 0);
}

// tickle menu live tiles ourselves while its visible
using View_TickleTile_t = HRESULT(RT_STDCALL*)(void* site, const wchar_t* app);  // com
void* volatile g_menuTickleSite = nullptr;  // view+0x50
HWND volatile g_menuTickleRoot = nullptr;  // its DV2ControlHost
HWND g_tickerWnd = nullptr;  // msg only window on the menu thread
volatile DWORD g_menuUiTid = 0;  // menu ui thread
const wchar_t kTickerClass[] = L"RTShellMenuTileTicker";
SRWLOCK g_tickleAppsLock = SRWLOCK_INIT;
std::map<std::wstring, DWORD> g_menuApps;  // app id -> last tickle
std::set<std::wstring> g_startAnimApps;  // apps the start screen finds animatable
size_t g_tickerNext = 0;
const DWORD kTickleEveryMs = 2500;  // check interval
const DWORD kTickleAppMinMs = 7000;  // min per app

void NoteTickleApp(void* site, const wchar_t* app, HRESULT hr, int state)
{
    if (!app || !*app || !site)
        return;
    AcquireSRWLockExclusive(&g_tickleAppsLock);
    if (site == g_menuTickleSite)
        g_menuApps.emplace(app, 0);
    else if (SUCCEEDED(hr) && (state & 3))
        g_startAnimApps.insert(app);
    ReleaseSRWLockExclusive(&g_tickleAppsLock);
}

View_TickleTile_t MenuTickleFn(void* site)
{
    static View_TickleTile_t s_fn = nullptr;
    static bool s_checked = false;
    if (s_checked)
        return s_fn;
    s_checked = true;
    void* fn = nullptr;
    __try
    {
        fn = (*(void***)site)[12];
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        fn = nullptr;
    }
    HMODULE twinui = GetModuleHandleW(L"twinui.dll");
    HMODULE mod = nullptr;
    const bool inTwinui = fn && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                                   (LPCWSTR)fn, &mod) &&
                          mod == twinui;
    void* mapped = twinui ? rt::Resolve(twinui, rt::patterns::kView_TickleTile) : nullptr;
    wchar_t pos[96];
    ModuleOffset(fn, pos, 96);
    if (!inTwinui || (mapped && mapped != fn))
    {
        rt::Log(L"Tiles: menu ticker off - site slot 12 (%s) is not CTileView::TickleTile (%p)", pos,
                mapped);
        return nullptr;
    }
    s_fn = (View_TickleTile_t)fn;
    rt::Log(L"Tiles: menu ticker uses CTileView::TickleTile at %s%s", pos,
            mapped ? L" (matches the RVA map)" : L"");
    return s_fn;
}

bool CallGetNextTickle(void* site, const wchar_t* app, int* state, HRESULT* hr)
{
    __try
    {
        *hr = pOrigViewGetNextTickle(site, app, state);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

bool CallTickleTile(View_TickleTile_t fn, void* site, const wchar_t* app, HRESULT* hr)
{
    __try
    {
        *hr = fn(site, app);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

void MenuTickerTick()
{
    void* site = g_menuTickleSite;
    HWND root = g_menuTickleRoot;
    if (!site || !root || !IsWindow(root) || !IsWindowVisible(root) || !pOrigViewGetNextTickle)
        return;
    View_TickleTile_t tickle = MenuTickleFn(site);
    if (!tickle)
        return;

    std::vector<std::wstring> apps;
    AcquireSRWLockShared(&g_tickleAppsLock);
    for (const auto& kv : g_menuApps)
        apps.push_back(kv.first);
    ReleaseSRWLockShared(&g_tickleAppsLock);
    if (apps.empty())
        return;

    const DWORD now = GetTickCount();
    for (size_t k = 0; k < apps.size(); ++k)
    {
        const std::wstring& app = apps[(g_tickerNext + k) % apps.size()];
        bool startAnim = false;
        DWORD last = 0;
        AcquireSRWLockShared(&g_tickleAppsLock);
        startAnim = g_startAnimApps.count(app) != 0;
        auto it = g_menuApps.find(app);
        if (it != g_menuApps.end())
            last = it->second;
        ReleaseSRWLockShared(&g_tickleAppsLock);
        if (last && now - last < kTickleAppMinMs)
            continue;

        int state = 0;
        HRESULT hrState = E_FAIL;
        if (!CallGetNextTickle(site, app.c_str(), &state, &hrState))
        {
            g_menuTickleSite = nullptr;  // view gone
            return;
        }
        if (!(SUCCEEDED(hrState) && (state & 3)) && !startAnim)
            continue;

        HRESULT hr = E_FAIL;
        const bool ok = CallTickleTile(tickle, site, app.c_str(), &hr);
        AcquireSRWLockExclusive(&g_tickleAppsLock);
        g_menuApps[app] = now ? now : 1;
        ReleaseSRWLockExclusive(&g_tickleAppsLock);
        g_tickerNext = (g_tickerNext + k + 1) % apps.size();
        if (!ok)
            g_menuTickleSite = nullptr;
        return;  // one tile per tick like the start screen
    }
}

LRESULT CALLBACK TickerWndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m)
    {
    case WM_TIMER:
        if (w == 1)
            MenuTickerTick();
        return 0;
    case WM_CLOSE:
        KillTimer(h, 1);
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        if (g_tickerWnd == h)
            g_tickerWnd = nullptr;
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void StartMenuTileTicker(void* tickle, HWND probeHwnd)
{
    void* site = nullptr;
    __try
    {
        site = *(void**)tickle;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        site = nullptr;
    }
    if (!site)
        return;
    if (site != g_menuTickleSite)
    {
        AcquireSRWLockExclusive(&g_tickleAppsLock);
        g_menuApps.clear();  // new menu view, record again
        ReleaseSRWLockExclusive(&g_tickleAppsLock);
        g_menuTickleSite = site;
    }
    if (probeHwnd)
        g_menuTickleRoot = GetAncestor(probeHwnd, GA_ROOT);
    g_menuUiTid = GetCurrentThreadId();
    if (g_tickerWnd)
        return;
    // timer on a msg only window on the menu thread, RTShellUnload can stop it with one SendMessage
    HINSTANCE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)&TickerWndProc, &self);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = TickerWndProc;
    wc.hInstance = self;
    wc.lpszClassName = kTickerClass;
    RegisterClassW(&wc);  // fails fine if already registered
    HWND w = CreateWindowExW(0, kTickerClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, self,
                             nullptr);
    if (w && SetTimer(w, 1, kTickleEveryMs, nullptr))
        g_tickerWnd = w;
    else if (w)
        DestroyWindow(w);
    rt::Log(L"Tiles: menu live-tile ticker %s on thread %lu", g_tickerWnd ? L"started" : L"FAILED",
            GetCurrentThreadId());
}

void StopMenuTileTicker()
{
    g_menuTickleSite = nullptr;
    if (HWND w = g_tickerWnd)
        SendMessageTimeoutW(w, WM_CLOSE, 0, 0, SMTO_BLOCK | SMTO_ABORTIFHUNG, 2000, nullptr);
    HINSTANCE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)&TickerWndProc, &self);
    UnregisterClassW(kTickerClass, self);
}

HRESULT RT_THISCALL Hook_TickleIsAnimatable(void* self RT_EDX, unsigned int id, bool* out)
{
    const bool outer = !t_inIsAnim;
    if (outer)
    {
        t_wrProbe = {};
        t_inIsAnim = true;
    }
    const HRESULT hr = pOrigTickleIsAnimatable(self RT_EDX_ARG, id, out);
    if (!outer)
        return hr;
    const WrProbe p = t_wrProbe;
    t_inIsAnim = false;

    HookViewGetNextTickle(self);
    if (p.calls && p.menu)
        StartMenuTileTicker(self, p.hwnd);

    return hr;
}

void InstallMenuLiveTiles(HMODULE twinui)
{
    using namespace rt;
    if (!twinui || pOrigTickleIsAnimatable)
        return;
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    void* gwr = user32 ? (void*)GetProcAddress(user32, "GetWindowRect") : nullptr;
    if (!gwr || !Hook(gwr, (void*)Hook_GetWindowRect, (void**)&pOrigGetWindowRect))
    {
        Log(L"Tiles: GetWindowRect hook failed - menu live tiles stay static");
        return;
    }
    if (!HookTarget(twinui, patterns::kTickle_IsAnimatableTile, (void*)Hook_TickleIsAnimatable,
                    (void**)&pOrigTickleIsAnimatable))
        Log(L"Tiles: CTickle::_IsAnimatableTile not resolved - menu live tiles stay static");
    else
        Log(L"Tiles: menu live-tile window check relaxed");
}

void InstallWindhawkFunctionalHooks(HMODULE explorer, HMODULE twinui)
{
    using namespace rt;
    // dui70
    HMODULE dui = GetModuleHandleW(L"dui70.dll");
    if (!dui)
        dui = LoadLibraryW(L"dui70.dll");
    pfnElement_SetClass = (Element_SetClass_t)FindExportPrefix(dui, "?SetClass@Element@DirectUI@@");
    pfnElement_GetChildren =
        (Element_GetChildren_t)FindExportPrefix(dui, "?GetChildren@Element@DirectUI@@");
    pfnValue_Release = (Value_Release_t)FindExportPrefix(dui, "?Release@Value@DirectUI@@");
    pfnRichText_SetBaseline =
        (RichText_SetInt_t)FindExportPrefix(dui, "?SetBaseline@RichText@DirectUI@@");
    pfnRichText_SetLineSpacing =
        (RichText_SetInt_t)FindExportPrefix(dui, "?SetLineSpacing@RichText@DirectUI@@");
    pfnElement_SetFontSize =
        (Element_SetInt_t)FindExportPrefix(dui, "?SetFontSize@Element@DirectUI@@");
    pfnElement_SetFontWeight =
        (Element_SetInt_t)FindExportPrefix(dui, "?SetFontWeight@Element@DirectUI@@");
    pfnElement_SetFontStyle =
        (Element_SetInt_t)FindExportPrefix(dui, "?SetFontStyle@Element@DirectUI@@");
    pfnElement_SetFontFace =
        (Element_SetFontFace_t)FindExportPrefix(dui, "?SetFontFace@Element@DirectUI@@");
    pfnElement_SetFont = (Element_SetFontFace_t)FindExportPrefix(dui, "?SetFont@Element@DirectUI@@");
#ifdef RTSHELL_X86
    void* createEl = FindExportPrefix(dui, "?CreateElement@DUIXmlParser@DirectUI@@", "PAK");
#else
    void* createEl = FindExportPrefix(dui, "?CreateElement@DUIXmlParser@DirectUI@@", "PEAK");
#endif
    void* fireEv = FindExportPrefix(dui, "?FireEvent@Element@DirectUI@@");
    Log(L"dui70: SetClass=%p GetChildren=%p Release=%p SetBaseline=%p SetLineSpacing=%p "
        L"CreateElement=%p FireEvent=%p",
        pfnElement_SetClass, pfnElement_GetChildren, pfnValue_Release, pfnRichText_SetBaseline,
        pfnRichText_SetLineSpacing, createEl, fireEv);
    if (createEl)
        Hook(createEl, (void*)Hook_DuiCreateElement, (void**)&pOrigDuiCreateElement);
    if (fireEv)
        Hook(fireEv, (void*)Hook_FireEvent, (void**)&pOrigFireEvent);

    // twinui
    if (twinui)
    {
        g_pLauncherSettings =
            (LauncherSettings_t*)Resolve(twinui, patterns::kLauncherSettings_Global);
        pfnGetScaleFactorForPart =
            (GetScaleFactorForPart_t)Resolve(twinui, patterns::kLauncherSettings_GetScaleFactor);
        InstallMenuLiveTiles(twinui);
        HookTarget(twinui, patterns::kTile_SubscribeToTiles, (void*)Hook_SubscribeToTiles,
                   (void**)&pOrigSubscribeToTiles);
        if (!HookTarget(twinui, patterns::kProv_SetResourceSelectors,
                        (void*)Hook_SetResourceSelectors, (void**)&pOrigSetResourceSelectors))
            Log(L"Tiles: SetResourceSelectors not in the RVA map - menu live tiles stay static");
        HookTarget(twinui, patterns::kHostElement_Create, (void*)Hook_HostElementCreate,
                   (void**)&pOrigHostElementCreate);
        HookTarget(twinui, patterns::kSystemTile_Initialize, (void*)Hook_SystemTileInit,
                   (void**)&pOrigSystemTileInit);
        HookTarget(twinui, patterns::kSystemTileElement_AdjustName, (void*)Hook_AdjustName,
                   (void**)&pOrigAdjustName);
        Log(L"twinui: g_launcherSettings=%p GetScaleFactorForPart=%p", g_pLauncherSettings,
            pfnGetScaleFactorForPart);
    }

    // explorer
    HookTarget(explorer, patterns::kGridPane_CreatePane, (void*)Hook_GridPaneCreatePane,
               (void**)&pOrigGridPaneCreatePane);
    HookTrayMenuRouting(explorer);
}

// customize options the x64 menu ignores, default on
int StartOptionRaw(const wchar_t* name, DWORD* typeOut = nullptr, wchar_t* dump = nullptr, int dumpCch = 0)
{
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, rt::kAdvancedKey, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS)
        return 1;
    BYTE buf[64] = {};
    DWORD cb = sizeof(buf) - 2, type = 0;
    const LONG rc = RegQueryValueExW(k, name, nullptr, &type, buf, &cb);
    RegCloseKey(k);
    if (typeOut)
        *typeOut = rc == ERROR_SUCCESS ? type : 0xFFFFFFFF;
    if (dump && dumpCch > 0)
    {
        if (rc != ERROR_SUCCESS)
            swprintf_s(dump, dumpCch, L"absent");
        else if (type == REG_SZ)
            swprintf_s(dump, dumpCch, L"SZ'%s'", (wchar_t*)buf);
        else if (type == REG_DWORD)
            swprintf_s(dump, dumpCch, L"DWORD %lu", (unsigned long)*(DWORD*)buf);
        else
            swprintf_s(dump, dumpCch, L"type %lu, %lu bytes", (unsigned long)type, (unsigned long)cb);
    }
    if (rc != ERROR_SUCCESS)
        return 1;
    if (type == REG_DWORD)
        return *(DWORD*)buf != 0;
    if (type == REG_SZ || type == REG_EXPAND_SZ)
        return _wtoi((wchar_t*)buf) != 0;
    if (cb >= 1)
        return buf[0] != 0;
    return 1;
}

bool StartOption(const wchar_t* name)
{
    return StartOptionRaw(name) != 0;
}

void LogOptionValues(const wchar_t* when)
{
    wchar_t a[48], d[48];
    StartOptionRaw(L"Start_AutoCascade", nullptr, a, ARRAYSIZE(a));
    StartOptionRaw(L"Start_EnableDragDrop", nullptr, d, ARRAYSIZE(d));
    rt::Log(L"Start options (%s): Start_AutoCascade=%s, Start_EnableDragDrop=%s", when, a, d);
}

DWORD g_optMsgTid = 0;  // thread that owns the menu window

// pointer over the visible menu (any child, dui tile area too)
bool CursorInStartMenu()
{
    if (!g_optMsgTid)
        return false;
    struct Ctx
    {
        POINT pt;
        bool hit;
    } ctx = {};
    if (!GetCursorPos(&ctx.pt))
        return false;
    EnumThreadWindows(
        g_optMsgTid,
        [](HWND h, LPARAM p) -> BOOL {
            Ctx* c = (Ctx*)p;
            WCHAR cls[32];
            RECT rc;
            if (IsWindowVisible(h) && GetClassNameW(h, cls, ARRAYSIZE(cls)) &&
                lstrcmpiW(cls, L"DV2ControlHost") == 0 && GetWindowRect(h, &rc) &&
                PtInRect(&rc, c->pt))
                c->hit = true;
            return !c->hit;
        },
        (LPARAM)&ctx);
    return ctx.hit;
}

bool StartMenuIsActive()
{
    return IsInStartMenuWindow(GetForegroundWindow()) || IsInStartMenuWindow(GetCapture()) ||
           IsInStartMenuWindow(GetActiveWindow());
}

volatile LONG g_optLog = 0;
void LogOpt(const wchar_t* what)
{
    if (InterlockedIncrement(&g_optLog) <= 30)
        rt::Log(L"Start option: %s", what);
}

using DoDragDrop_t = HRESULT(WINAPI*)(LPDATAOBJECT, LPDROPSOURCE, DWORD, LPDWORD);
DoDragDrop_t pOrigDoDragDrop = nullptr;
HRESULT WINAPI Hook_DoDragDrop(LPDATAOBJECT data, LPDROPSOURCE src, DWORD ok, LPDWORD effect)
{
    if (!StartOption(L"Start_EnableDragDrop") && StartMenuIsActive())
    {
        LogOpt(L"drag and drop blocked");
        if (effect)
            *effect = DROPEFFECT_NONE;
        return DRAGDROP_S_CANCEL;
    }
    return pOrigDoDragDrop(data, src, ok, effect);
}

// right click menu opens at the pointer, dropdowns at their button, only block the first
bool IsPointerContextMenu(int x, int y, HWND owner)
{
    POINT pt = {};
    return (IsInStartMenuWindow(owner) || CursorInStartMenu()) && GetCursorPos(&pt) &&
           abs(pt.x - x) <= 3 && abs(pt.y - y) <= 3;
}

// menu shows "run as different user" always on desktop skus (license value
// explorer-AlwaysShowRunAsDifferentUser), rt only with shift. go the rt way:
// drop it unless shift is down or ShowRunAsDifferentUserInStart policy is on
bool SameMenuText(const wchar_t* item, const wchar_t* res)
{
    wchar_t a[128] = {}, b[128] = {};
    int n = 0;
    for (const wchar_t* p = item; *p && *p != L'\t' && n < 127; ++p)
        if (*p != L'&')
            a[n++] = *p;
    n = 0;
    for (const wchar_t* p = res; *p && *p != L'\t' && n < 127; ++p)
        if (*p != L'&')
            b[n++] = *p;
    return b[0] && _wcsicmp(a, b) == 0;
}

void StripRunAsUser(HMENU m, HWND owner)
{
    if (!m || GetKeyState(VK_SHIFT) < 0 || !(IsInStartMenuWindow(owner) || CursorInStartMenu()))
        return;
    DWORD pol = 0;
    if (rt::RegReadDword(HKEY_CURRENT_USER, L"Software\\Policies\\Microsoft\\Windows\\Explorer",
                         L"ShowRunAsDifferentUserInStart", &pol) && pol)
        return;
    const UINT ids[] = {8502, 8558};  // twinui "Run as different user" / "Run as &different user"
    std::vector<std::wstring> texts;
    for (HMODULE mod : {GetModuleHandleW(L"twinui.dll"), (HMODULE)g_twinuiMui})
        for (UINT id : ids)
        {
            wchar_t buf[128] = {};
            if (mod && LoadStringW(mod, id, buf, ARRAYSIZE(buf)) > 0)
                texts.push_back(buf);
        }
    for (int i = GetMenuItemCount(m) - 1; i >= 0; --i)
    {
        wchar_t t[128] = {};
        if (GetMenuStringW(m, i, t, ARRAYSIZE(t), MF_BYPOSITION) <= 0)
            continue;
        for (const auto& r : texts)
            if (SameMenuText(t, r.c_str()))
            {
                DeleteMenu(m, i, MF_BYPOSITION);
                rt::Log(L"Start menu: hid run as different user (no shift)");
                break;
            }
    }
}


// rt's recent list menu is open / pin to start / pin to taskbar / uninstall / remove from this list.
// x64 gives it the full all apps verb set. the recent one is the one where the last item
// (remove from list) hangs below a separator, all apps menus end with the pin items
bool IsSeparator(HMENU m, int pos)
{
    MENUITEMINFOW mi = {sizeof(mi)};
    mi.fMask = MIIM_FTYPE;
    return GetMenuItemInfoW(m, pos, TRUE, &mi) && (mi.fType & MFT_SEPARATOR);
}

void TrimRecentMenu(HMENU m, HWND owner)
{
    if (!m || !(IsInStartMenuWindow(owner) || CursorInStartMenu()))
        return;
    int n = GetMenuItemCount(m);
    if (n < 4 || IsSeparator(m, n - 1) || !IsSeparator(m, n - 2))
        return;
    // twinui: open file location, open new window, run as admin / different user. uninstall stays, rt has it
    std::vector<std::wstring> texts;
    for (HMODULE mod : {GetModuleHandleW(L"twinui.dll"), (HMODULE)g_twinuiMui})
        for (UINT id : {8505u, 8509u, 8504u, 8503u, 8502u, 8558u})
        {
            wchar_t buf[128] = {};
            if (mod && LoadStringW(mod, id, buf, ARRAYSIZE(buf)) > 0)
                texts.push_back(buf);
        }
    for (int i = n - 1; i >= 0; --i)
    {
        wchar_t t[128] = {};
        if (GetMenuStringW(m, i, t, ARRAYSIZE(t), MF_BYPOSITION) <= 0)
            continue;
        for (const auto& r : texts)
            if (SameMenuText(t, r.c_str()))
            {
                DeleteMenu(m, i, MF_BYPOSITION);
                break;
            }
    }
    // shift adds verbs with no text of their own (blank row in the menu), rt has none of those
    for (int i = GetMenuItemCount(m) - 1; i >= 0; --i)
    {
        MENUITEMINFOW mi = {sizeof(mi)};
        mi.fMask = MIIM_FTYPE | MIIM_SUBMENU | MIIM_ID | MIIM_STRING;
        wchar_t t[128] = {};
        mi.dwTypeData = t;
        mi.cch = ARRAYSIZE(t);
        if (!GetMenuItemInfoW(m, i, TRUE, &mi) || (mi.fType & (MFT_SEPARATOR | MFT_OWNERDRAW)) || mi.hSubMenu)
            continue;
        bool blank = true;
        for (const wchar_t* p = t; *p; ++p)
            if (*p != L' ' && *p != L'&' && *p != L'\t')
                blank = false;
        if (blank)
        {
            rt::Log(L"Start menu: dropped a blank item (id %u, type 0x%X)", mi.wID, mi.fType);
            DeleteMenu(m, i, MF_BYPOSITION);
        }
    }
    // separators left at the start / end / doubled
    for (int i = GetMenuItemCount(m) - 1; i >= 0; --i)
        if (IsSeparator(m, i) && (i == 0 || i == GetMenuItemCount(m) - 1 || IsSeparator(m, i - 1)))
            DeleteMenu(m, i, MF_BYPOSITION);
    rt::Log(L"Start menu: trimmed recent list menu");
}

// rt shows the uac shield next to run as administrator in the item menus, x64 doesnt draw it
// (shell32 only hands out the shield for verbs it knows). explorer reads every item with
// GetMenuItemInfoW when it turns the menu into its owner drawn one, so put the shield in there
HBITMAP g_shieldBmp = nullptr;
std::vector<std::wstring> g_runAsTexts;
bool g_runAsTextsLoaded = false;

HBITMAP MakeShieldBitmap()
{
    // same layout as SHSTOCKICONINFO, loaded by hand so the old sdk headers dont matter
    struct StockIconInfo
    {
        DWORD cbSize;
        HICON hIcon;
        int iSysImageIndex;
        int iIcon;
        WCHAR szPath[MAX_PATH];
    } si = {sizeof(si)};
    using GetStock_t = HRESULT(WINAPI*)(int, UINT, StockIconInfo*);
    GetStock_t getStock = (GetStock_t)GetProcAddress(GetModuleHandleW(L"shell32.dll"), "SHGetStockIconInfo");
    const int kShield = 77;           // SIID_SHIELD
    const UINT kIconSmall = 0x101;    // SHGSI_ICON | SHGSI_SMALLICON
    if (!getStock || FAILED(getStock(kShield, kIconSmall, &si)) || !si.hIcon)
        return nullptr;
    HBITMAP out = nullptr;
    ICONINFO ii = {};
    if (GetIconInfo(si.hIcon, &ii))
    {
        BITMAP bm = {};
        if (ii.hbmColor && GetObject(ii.hbmColor, sizeof(bm), &bm) && bm.bmWidth > 0 && bm.bmHeight > 0)
        {
            const int w = bm.bmWidth, h = bm.bmHeight;
            BITMAPINFO bi = {};
            bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
            bi.bmiHeader.biWidth = w;
            bi.bmiHeader.biHeight = -h;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            void* bits = nullptr;
            HDC dc = GetDC(nullptr);
            out = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (out && bits && GetDIBits(dc, ii.hbmColor, 0, h, bits, &bi, DIB_RGB_COLORS))
            {
                // premultiply, menus want pargb
                DWORD* px = (DWORD*)bits;
                for (int i = 0; i < w * h; ++i)
                {
                    const DWORD c = px[i], a = c >> 24;
                    px[i] = (a << 24) | ((((c >> 16) & 0xff) * a / 255) << 16) |
                            ((((c >> 8) & 0xff) * a / 255) << 8) | ((c & 0xff) * a / 255);
                }
            }
            else if (out)
            {
                DeleteObject(out);
                out = nullptr;
            }
            ReleaseDC(nullptr, dc);
        }
        if (ii.hbmColor)
            DeleteObject(ii.hbmColor);
        if (ii.hbmMask)
            DeleteObject(ii.hbmMask);
    }
    DestroyIcon(si.hIcon);
    return out;
}

bool IsRunAsText(const wchar_t* t)
{
    if (!g_runAsTextsLoaded)
    {
        for (HMODULE mod : {GetModuleHandleW(L"twinui.dll"), (HMODULE)g_twinuiMui})
            for (UINT id : {8504u, 8503u})  // twinui "Run as administrator"
            {
                wchar_t buf[128] = {};
                if (mod && LoadStringW(mod, id, buf, ARRAYSIZE(buf)) > 0)
                    g_runAsTexts.push_back(buf);
            }
        g_runAsTextsLoaded = true;
    }
    for (const auto& r : g_runAsTexts)
        if (SameMenuText(t, r.c_str()))
            return true;
    return false;
}

using GetMenuItemInfoW_t = BOOL(WINAPI*)(HMENU, UINT, BOOL, LPMENUITEMINFOW);
GetMenuItemInfoW_t pOrigGetMenuItemInfoW = nullptr;
BOOL WINAPI Hook_GetMenuItemInfoW(HMENU m, UINT item, BOOL byPos, LPMENUITEMINFOW mii)
{
    const BOOL ok = pOrigGetMenuItemInfoW(m, item, byPos, mii);
    if (!ok || !mii || !(mii->fMask & MIIM_BITMAP) || mii->hbmpItem || !StartOn())
        return ok;
    wchar_t t[128] = {};
    if (GetMenuStringW(m, item, t, ARRAYSIZE(t), byPos ? MF_BYPOSITION : MF_BYCOMMAND) <= 0 || !IsRunAsText(t))
        return ok;
    if (!g_shieldBmp)
    {
        HBITMAP b = MakeShieldBitmap();
        if (b && InterlockedCompareExchangePointer((void* volatile*)&g_shieldBmp, b, nullptr))
            DeleteObject(b);
        if (g_shieldBmp)
            rt::Log(L"Start menu: shield bitmap ready");
    }
    if (g_shieldBmp)
        mii->hbmpItem = g_shieldBmp;
    return ok;
}

using TrackPopupMenuEx_t = BOOL(WINAPI*)(HMENU, UINT, int, int, HWND, LPTPMPARAMS);
TrackPopupMenuEx_t pOrigTrackPopupMenuEx = nullptr;
BOOL WINAPI Hook_TrackPopupMenuEx(HMENU m, UINT f, int x, int y, HWND w, LPTPMPARAMS prm)
{
    if (!StartOption(L"Start_EnableDragDrop") && !prm && IsPointerContextMenu(x, y, w))
    {
        LogOpt(L"context menu blocked (TrackPopupMenuEx)");
        SetLastError(0);
        return 0;
    }
    if (StartOn())
    {
        StripRunAsUser(m, w);
        TrimRecentMenu(m, w);
    }
    return pOrigTrackPopupMenuEx(m, f, x, y, w, prm);
}

using TrackPopupMenu_t = BOOL(WINAPI*)(HMENU, UINT, int, int, int, HWND, const RECT*);
TrackPopupMenu_t pOrigTrackPopupMenu = nullptr;
BOOL WINAPI Hook_TrackPopupMenu(HMENU m, UINT f, int x, int y, int res, HWND w, const RECT* r)
{
    if (!StartOption(L"Start_EnableDragDrop") && IsPointerContextMenu(x, y, w))
    {
        LogOpt(L"context menu blocked (TrackPopupMenu)");
        SetLastError(0);
        return 0;
    }
    if (StartOn())
    {
        StripRunAsUser(m, w);
        TrimRecentMenu(m, w);
    }
    return pOrigTrackPopupMenu(m, f, x, y, res, w, r);
}

using SystemParametersInfoW_t = BOOL(WINAPI*)(UINT, UINT, PVOID, UINT);
SystemParametersInfoW_t pOrigSpiW = nullptr;
BOOL WINAPI Hook_SystemParametersInfoW(UINT action, UINT param, PVOID pv, UINT winIni)
{
    if (action == SPI_GETMENUSHOWDELAY && pv && !StartOption(L"Start_AutoCascade"))
    {
        *(DWORD*)pv = 3600000;  // an hour = never opens a submenu
        LogOpt(L"cascade delay raised (hover open off)");
        return TRUE;
    }
    return pOrigSpiW(action, param, pv, winIni);
}

// right click menu 0x550 is gone from x64 mui, use rts
HMODULE g_rtMenuMui = nullptr;
volatile LONG g_menuLogged = 0;
using SHLoadMenuPopup_t = HMENU(WINAPI*)(HINSTANCE, UINT);
SHLoadMenuPopup_t pOrigSHLoadMenuPopup = nullptr;

HMENU WINAPI Hook_SHLoadMenuPopup(HINSTANCE inst, UINT id)
{
    HMENU m = pOrigSHLoadMenuPopup(inst, id);
    if (m || id != 0x550 || inst != (HINSTANCE)GetModuleHandleW(nullptr) || !StartOn())
        return m;
    if (!g_rtMenuMui)
    {
        const std::wstring& path = rt::GetAssets().explorerMui;
        if (!path.empty())
            g_rtMenuMui = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE);
    }
    if (g_rtMenuMui)
        m = pOrigSHLoadMenuPopup((HINSTANCE)g_rtMenuMui, id);
    if (InterlockedExchange(&g_menuLogged, 1) == 0)
        rt::Log(L"Start menu: context menu 0x550 %s", m ? L"loaded from the RT explorer.exe.mui"
                                                          : L"NOT found in the RT explorer.exe.mui");
    return m;
}

void HookStartOptionApis()
{
    if (HMODULE sh = GetModuleHandleW(L"shlwapi.dll"))
        if (void* p = (void*)GetProcAddress(sh, MAKEINTRESOURCEA(177)))  // SHLoadMenuPopup
            rt::Hook(p, (void*)Hook_SHLoadMenuPopup, (void**)&pOrigSHLoadMenuPopup);
    if (HMODULE ole = LoadLibraryW(L"ole32.dll"))
        if (void* p = (void*)GetProcAddress(ole, "DoDragDrop"))
            rt::Hook(p, (void*)Hook_DoDragDrop, (void**)&pOrigDoDragDrop);
    if (HMODULE u = GetModuleHandleW(L"user32.dll"))
    {
        if (void* p = (void*)GetProcAddress(u, "TrackPopupMenuEx"))
            rt::Hook(p, (void*)Hook_TrackPopupMenuEx, (void**)&pOrigTrackPopupMenuEx);
        if (void* p = (void*)GetProcAddress(u, "TrackPopupMenu"))
            rt::Hook(p, (void*)Hook_TrackPopupMenu, (void**)&pOrigTrackPopupMenu);
        if (void* p = (void*)GetProcAddress(u, "GetMenuItemInfoW"))
            rt::Hook(p, (void*)Hook_GetMenuItemInfoW, (void**)&pOrigGetMenuItemInfoW);
        if (void* p = (void*)GetProcAddress(u, "SystemParametersInfoW"))
            rt::Hook(p, (void*)Hook_SystemParametersInfoW, (void**)&pOrigSpiW);
    }
}

// kill posted mouse msgs in the menu when the option is off
HHOOK g_optMsgHook = nullptr;

// tray loop skips IsMenuMessage when StartMenuOnSeparateThread is on, say off for that one call
using IsFeatureEnabled_t = bool(RT_STDCALL*)(int feature);
IsFeatureEnabled_t pOrigIsFeatureEnabled = nullptr;
const void* g_pearlGateReturn = nullptr;  // return addr of that call
volatile LONG g_gateLogged = 0;
volatile LONG g_gateHits = 0;  // times the tray loop got told to feed the menu

// gate gets asked every tray message, cache StartOn for a sec
bool StartOnCached()
{
    static DWORD s_tick = 0;
    static bool s_on = false;
    const DWORD now = GetTickCount();
    if (!s_tick || now - s_tick > 1000)
    {
        s_on = StartOn();
        s_tick = now;
    }
    return s_on;
}

bool RT_STDCALL Hook_IsFeatureEnabled(int feature)
{
    if (feature == 0 && g_pearlGateReturn && _ReturnAddress() == g_pearlGateReturn && StartOnCached())
    {
        const LONG n = InterlockedIncrement(&g_gateHits);
        if (InterlockedExchange(&g_gateLogged, 1) == 0)
            rt::Log(L"Start menu: tray message loop now feeds CPearl::IsMenuMessage (RT behaviour)");
        else if (n == 2000 || n == 20000 || n == 200000)
            rt::Log(L"Start menu: tray message loop gate opened %ld times", n);
        return false;
    }
    return pOrigIsFeatureEnabled(feature);
}

// call site = the IsFeatureEnabled call followed by IsMenuMessage, found by scanning
const void* FindPearlGateReturn(HMODULE explorer, const uint8_t* isFeature, const uint8_t* isMenuMessage)
{
    auto* dos = (const IMAGE_DOS_HEADER*)explorer;
    auto* nt = (const IMAGE_NT_HEADERS*)((const BYTE*)explorer + dos->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i)
    {
        if (!(sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE))
            continue;
        const uint8_t* p = (const uint8_t*)explorer + sec[i].VirtualAddress;
        const size_t n = sec[i].Misc.VirtualSize;
        for (size_t o = 0; o + 5 <= n; ++o)
        {
            if (p[o] != 0xE8 || p + o + 5 + *(const int32_t*)(p + o + 1) != isFeature)
                continue;
            for (size_t k = 5; k < 48 && o + k + 5 <= n; ++k)
                if (p[o + k] == 0xE8 && p + o + k + 5 + *(const int32_t*)(p + o + k + 1) == isMenuMessage)
                    return p + o + 5;
        }
    }
    return nullptr;
}

void HookTrayMenuRouting(HMODULE explorer)
{
    DWORD route = 1;  // RouteMenuMessages = 0 turns this off
    rt::RegReadDword(HKEY_LOCAL_MACHINE, rt::kRTShellKey, L"RouteMenuMessages", &route);
    if (!explorer || !route)
    {
        rt::Log(L"Start menu: tray message routing left as it is (RouteMenuMessages=%lu)", (unsigned long)route);
        return;
    }
    auto* isFeature = (const uint8_t*)rt::Resolve(explorer, rt::patterns::kFeatures_IsFeatureEnabled);
    auto* isMenuMsg = (const uint8_t*)rt::Resolve(explorer, rt::patterns::kPearl_IsMenuMessage);
    if (!isFeature || !isMenuMsg)
    {
        rt::Log(L"Start menu: tray message routing - targets not found (IsFeatureEnabled=%p IsMenuMessage=%p)",
                isFeature, isMenuMsg);
        return;
    }
    g_pearlGateReturn = FindPearlGateReturn(explorer, isFeature, isMenuMsg);
    if (!g_pearlGateReturn)
    {
        rt::Log(L"Start menu: tray message routing - the message loop's call site was not found");
        return;
    }
    const bool ok = rt::HookTarget(explorer, rt::patterns::kFeatures_IsFeatureEnabled,
                                   (void*)Hook_IsFeatureEnabled, (void**)&pOrigIsFeatureEnabled);
    rt::Log(L"Start menu: tray message routing hook=%d call site return=%p", ok ? 1 : 0, g_pearlGateReturn);
}

LRESULT CALLBACK OptionGetMsgProc(int code, WPARAM wp, LPARAM lp)
{
    if (code >= 0 && wp == PM_REMOVE && lp)
    {
        MSG* m = (MSG*)lp;
        switch (m->message)
        {
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        case WM_NCRBUTTONDOWN:
        case WM_NCRBUTTONUP:
        case WM_CONTEXTMENU:
            if (IsInStartMenuWindow(m->hwnd) || CursorInStartMenu())
            {
                if (!StartOption(L"Start_EnableDragDrop"))
                    m->message = WM_NULL;
            }
            break;
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

void EnsureOptionMsgHook()
{
    const DWORD tid = GetCurrentThreadId();
    if (g_optMsgHook && g_optMsgTid == tid)
        return;
    if (g_optMsgHook)
        UnhookWindowsHookEx(g_optMsgHook);
    g_optMsgHook = SetWindowsHookExW(WH_GETMESSAGE, OptionGetMsgProc, nullptr, tid);
    g_optMsgTid = tid;
    rt::Log(L"Start options: message hook on thread %lu -> %s", (unsigned long)tid,
            g_optMsgHook ? L"ok" : L"FAILED");
}

bool g_up = false;
}

namespace rt
{
bool StartMenu_DragDropEnabled()
{
    return StartOn() && StartOption(L"Start_EnableDragDrop");
}

bool Feature_StartMenu_Init()
{
    if (g_up)
        return true;

    if (g_pearlGateTls == TLS_OUT_OF_INDEXES)
        g_pearlGateTls = TlsAlloc();

    const Assets& a = GetAssets();

    // pearl first, it loads bitmaps while the taskbar gets created
    HMODULE explorer = GetModuleHandleW(nullptr);
    HMODULE twinui = GetModuleHandleW(L"twinui.dll");
    if (!twinui)
        twinui = LoadLibraryExW(L"twinui.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (twinui)
    {
        HookTarget(twinui, patterns::kImmersiveColor_GetColor, (void*)Hook_GetColor,
                   (void**)&pOrigGetColor);
        HookTarget(twinui, patterns::kPearl_LoadColorizedImage, (void*)Hook_LoadColorizedImage,
                   (void**)&pOrigLoadColorizedImage);
        HookTarget(twinui, patterns::kPearl_RepaintInternal, (void*)Hook_RepaintInternal,
                   (void**)&pOrigRepaintInternal);
        HookTarget(twinui, patterns::kPearl_UpdateLayerVisibility,
                   (void*)Hook_UpdateLayerVisibility, (void**)&pOrigUpdateLayerVisibility);
        // corner start tip / switch list like rts twinui
        if (g_switchListGateTls == TLS_OUT_OF_INDEXES)
            g_switchListGateTls = TlsAlloc();
        HookTarget(twinui, patterns::kSwitchModeView_UpdatePearlInfo,
                   (void*)Hook_SmvUpdatePearlInfo, (void**)&pOrigSmvUpdatePearlInfo);
        HookTarget(twinui, patterns::kSwitchList_IsTaskbarVisible, (void*)Hook_IsTaskbarVisible,
                   (void**)&pOrigIsTaskbarVisible);
        HookTarget(twinui, patterns::kSwitchList_PositionWindow,
                   (void*)Hook_SwitchListPositionWindow, (void**)&pOrigSwitchListPositionWindow);
        HookTarget(twinui, patterns::kSwitchListItem_SetDesktopPearl, (void*)Hook_SetDesktopPearl,
                   (void**)&pOrigSetDesktopPearl);
    }
    HookTarget(explorer, patterns::kPearl_IsBottomCornerPosition, (void*)Hook_IsBottomCorner,
               (void**)&pOrigIsBottomCorner);
    HookTarget(explorer, patterns::kDesktopHost_SetFocusToStartButton, (void*)Hook_SetFocusToStartButton,
               (void**)&pOrigSetFocusToStartButton);
    HookTarget(explorer, patterns::kPearl_UpdateState, (void*)Hook_UpdateState,
               (void**)&pOrigUpdateState);
    HookTarget(explorer, patterns::kPearl_OnStartMenuShownOnPearl,
               (void*)Hook_OnStartMenuShownOnPearl, (void**)&pOrigOnStartMenuShownOnPearl);
    pOrigUpdateTheme = (CPearl_hr_t)Resolve(explorer, patterns::kPearl_UpdateTheme);
    g_msgPearlRefresh = RegisterWindowMessageW(L"RTShell.PearlRefresh");

    // customize dialog options
    HookStartOptionApis();

    // mui strings
    if (!a.explorerMui.empty())
        g_explorerMui = LoadLibraryExW(a.explorerMui.c_str(), nullptr,
                                       LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!a.twinuiMui.empty())
        g_twinuiMui = LoadLibraryExW(a.twinuiMui.c_str(), nullptr,
                                     LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);

    HMODULE ux = GetModuleHandleW(L"uxtheme.dll");
    if (!ux)
        ux = LoadLibraryW(L"uxtheme.dll");
    void* loadStr = nullptr;
    if (HMODULE ll = GetModuleHandleW(L"api-ms-win-core-libraryloader-l1-2-0.dll"))
        loadStr = (void*)GetProcAddress(ll, "LoadStringW");
    if (!loadStr)
    {
        HMODULE k = GetModuleHandleW(L"kernelbase.dll");
        loadStr = k ? (void*)GetProcAddress(k, "LoadStringW") : nullptr;
    }
    if (loadStr)
        Hook(loadStr, (void*)Hook_LoadStringW, (void**)&pOrigLoadStringW);

    // theme
    if (ux)
    {
        if (void* p = (void*)GetProcAddress(ux, "GetThemeFont"))
            Hook(p, (void*)Hook_GetThemeFont, (void**)&pOrigGetThemeFont);
        if (void* p = (void*)GetProcAddress(ux, "OpenThemeData"))
            Hook(p, (void*)Hook_OpenThemeData, (void**)&pOrigOpenThemeData);
        if (void* p = (void*)GetProcAddress(ux, "OpenThemeDataEx"))
            Hook(p, (void*)Hook_OpenThemeDataEx, (void**)&pOrigOpenThemeDataEx);
    }
    LoadInactiveTheme(a.theme);

    // pearl / tray
    if (twinui)
        HookTarget(twinui, patterns::kImmersiveLauncher_ShowStartView, (void*)Hook_ShowStartView,
                   (void**)&pOrigShowStartView);
    bool core = true;
    core &= HookTarget(explorer, patterns::kPearl_BuildStartMenu, (void*)Hook_BuildStartMenu,
                       (void**)&pOrigBuildStartMenu);
    core &= HookTarget(explorer, patterns::kTray_v_WndProc, (void*)Hook_TrayWndProc,
                       (void**)&pOrigTrayWndProc);
    HookTarget(explorer, patterns::kPearl_DisplayStartMenu, (void*)Hook_DisplayStartMenu,
               (void**)&pOrigDisplayStartMenu);
    HookTarget(explorer, patterns::kPearl_CloseStartMenu, (void*)Hook_CloseStartMenu,
               (void**)&pOrigCloseStartMenu);
    HookTarget(explorer, patterns::kPearl_DestroyStartMenu, (void*)Hook_DestroyStartMenu,
               (void**)&pOrigDestroyStartMenu);
    pOrigDesktopV2_Create = (DesktopV2_Create_t)Resolve(explorer, patterns::kDesktopV2_Create);
    pOrigDesktopV2_Build = (DesktopV2_Build_t)Resolve(explorer, patterns::kDesktopV2_Build);
    pfnIsStartMenuOpen = (CPearl_IsOpen_t)Resolve(explorer, patterns::kPearl_IsStartMenuOpen);
    // start button path -> rt menu
    HookTarget(explorer, patterns::kPearl_ShowStartPage, (void*)Hook_ShowStartPage,
               (void**)&pOrigShowStartPage);
    pOrigInitialize = (CPearl_Initialize_t)Resolve(explorer, patterns::kPearl_Initialize);

    InstallWindhawkFunctionalHooks(explorer, twinui);

    if (!core)
        Log(L"StartMenu: core hooks (BuildStartMenu/TrayWndProc) missing - add this build to the "
            L"RVA map; menu wiring is off");

    g_up = true;
    return true;
}

// taskbar already up, rebuild pearl + menu on the tray thread (after the search hooks)
void StartMenu_RefreshIfTaskbarUp()
{
    if (!g_up || !g_msgPearlRefresh)
        return;
    if (HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr))
    {
        Log(L"StartMenu: taskbar already up - refreshing the Start button");
        PostMessageW(tray, g_msgPearlRefresh, 0, 0);
    }
}

// full menu rebuild (tray 0x40D -> BuildStartMenu), from any thread
void StartMenu_Rebuild()
{
    if (!g_up)
        return;
    if (HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr))
    {
        Log(L"StartMenu: rebuilding the menu");
        PostMessageW(tray, 0x40D, 0, 0);
    }
}

void Feature_StartMenu_Uninit()
{
    if (g_optMsgHook)
    {
        UnhookWindowsHookEx(g_optMsgHook);
        g_optMsgHook = nullptr;
    }
    StopMenuTileTicker();
    ReleaseInactiveTheme();
    if (g_pearlGateTls != TLS_OUT_OF_INDEXES)
    {
        TlsFree(g_pearlGateTls);
        g_pearlGateTls = TLS_OUT_OF_INDEXES;
    }
    if (g_explorerMui)
    {
        FreeLibrary(g_explorerMui);
        g_explorerMui = nullptr;
    }
    if (g_twinuiMui)
    {
        FreeLibrary(g_twinuiMui);
        g_twinuiMui = nullptr;
    }
    g_up = false;
}
}
