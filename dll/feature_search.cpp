// start menu search with the 9785 Windows.UI.Search.dll pane, port of my shitty wh mod 

#include "common/rt_common.h"
#include "common/rt_payload.h"

#include <shlwapi.h>
#include <dwmapi.h>
#include <objbase.h>
#include <propidl.h>
#include <propkeydef.h>
#include <string>
#include <vector>
#include <utility>
#include <cwctype>
#include <cstring>
#include <atomic>
#include <intrin.h>
#pragma intrinsic(_ReturnAddress)

#pragma comment(lib, "ole32.lib")

namespace
{
enum class SearchMode { Charm, Preview, Native };

std::atomic<HMODULE> g_customSearchDll{nullptr};
std::atomic<SearchMode> g_searchMode{SearchMode::Charm};
std::atomic<bool> g_previewFailed{false};
std::atomic<bool> g_nativeFailed{false};
std::atomic<bool> g_loaderFinished{false};
bool g_nativeResources = false;
bool g_menuSearchDisabled = false;

// explorers search entry points wait here till the 9785 dll is loaded, otherwise charms sometimes
HANDLE g_searchReady = nullptr;  // set when LoadCustomSearchDll is done
volatile DWORD g_searchLoaderTid = 0;
HANDLE g_searchLoadThread = nullptr;
const DWORD kSearchReadyTimeoutMs = 15000;

void WaitSearchReady(const wchar_t* who)
{
    HANDLE ev = g_searchReady;
    // the loader thread itself goes thru these hooks
    if (!ev || GetCurrentThreadId() == g_searchLoaderTid)
        return;
    if (WaitForSingleObject(ev, 0) == WAIT_OBJECT_0)
        return;
    const DWORD t0 = GetTickCount();
    const DWORD r = WaitForSingleObject(ev, kSearchReadyTimeoutMs);
    rt::Log(L"search: %s waited %lu ms for the 9785 DLL%s", who, GetTickCount() - t0,
            r == WAIT_OBJECT_0 ? L"" : L" - TIMED OUT, continuing without it");
}

// SearchUI.* from other threads gets nothing till the menu pane inits
volatile LONG g_menuSearchInitStarted = 0;
void LogAddress(const wchar_t* tag, void* addr);

bool AllowSearchUiActivation(PCWSTR what, void* caller)
{
    if (g_menuSearchInitStarted || GetCurrentThreadId() == g_searchLoaderTid)
        return true;
    static volatile LONG s_logged = 0;
    if (InterlockedIncrement(&s_logged) <= 12)
    {
        rt::Log(L"search: early activation of '%s' on thread %lu before the Start menu's search "
                L"pane - not routed to the 9785 DLL", what ? what : L"?", GetCurrentThreadId());
        LogAddress(L"search:   caller", caller);
    }
    return false;
}

bool UsePreviewSearch()
{
    return g_customSearchDll && !g_previewFailed &&
           (g_searchMode == SearchMode::Preview || GetCurrentThreadId() == g_searchLoaderTid);
}

void LogAddress(const wchar_t* tag, void* addr)
{
    HMODULE mod = nullptr;
    if (addr && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCWSTR)addr, &mod) &&
        mod)
    {
        wchar_t path[MAX_PATH] = L"?";
        GetModuleFileNameW(mod, path, ARRAYSIZE(path));
        const wchar_t* name = wcsrchr(path, L'\\');
        name = name ? name + 1 : path;
        const wchar_t* which = L"";
        if (mod == g_customSearchDll)
            which = L" [9785 copy]";
        else if (_wcsicmp(name, L"Windows.UI.Search.dll") == 0)
            which = L" [STOCK 8.1]";
        rt::Log(L"%s %p = %s%s+0x%llX", tag, addr, name, which,
                (unsigned long long)((char*)addr - (char*)mod));
    }
    else
    {
        rt::Log(L"%s %p = (unknown module)", tag, addr);
    }
}

void FmtGuid(const GUID& g, wchar_t* out)
{
    wsprintfW(out, L"{%08lX-%04hX-%04hX-%02X%02X-%02X%02X%02X%02X%02X%02X}", g.Data1, g.Data2,
              g.Data3, g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5],
              g.Data4[6], g.Data4[7]);     // holy shit
}

CONTEXT g_searchCtx;
volatile LONG g_searchArmed = 0;
volatile LONG g_searchRecovered = 0;
volatile DWORD g_searchTid = 0;
// ui threads of the two search panes, each one loads the search pri once. the menu one does it while
// _InitializeSearchPane waits for it, the other one is the charm
volatile DWORD g_menuUiTid = 0;
volatile DWORD g_charmUiTid = 0;
bool OnCharmThread(DWORD tid)
{
    return tid && tid == g_charmUiTid && tid != g_menuUiTid;
}

CONTEXT g_facCtx;
volatile LONG g_facArmed = 0;
volatile LONG g_facRecovered = 0;
volatile DWORD g_facTid = 0;

// two Windows.UI.Search.dll's in explorer (stock 8.1 + patched 9785), check the one that crapped out
bool IsWindowsUiSearchModule(HMODULE m)
{
    if (!m)
        return false;
    if (m == g_customSearchDll)
        return true;
    wchar_t path[MAX_PATH] = {};
    if (!GetModuleFileNameW(m, path, ARRAYSIZE(path)))
        return false;
    const wchar_t* name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    return _wcsicmp(name, L"Windows.UI.Search.dll") == 0;
}

bool IsFaultInWindowsUiSearch(PEXCEPTION_POINTERS ep)
{
    HMODULE fault = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)ep->ExceptionRecord->ExceptionAddress, &fault))
        return false;
    return IsWindowsUiSearchModule(fault);
}

bool TryRecoverSearchFault(PEXCEPTION_POINTERS ep)
{
    if (g_facArmed && GetCurrentThreadId() == g_facTid &&
        ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION)
    {
        InterlockedExchange(&g_facArmed, 0);
        InterlockedExchange(&g_facRecovered, 1);
        rt::Log(L"Search guard: AV inside custom DllGetActivationFactory recovered");
        *ep->ContextRecord = g_facCtx;
        return true;
    }
    if (!g_searchArmed || GetCurrentThreadId() != g_searchTid ||
        ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION ||
        !IsFaultInWindowsUiSearch(ep))
        return false;
    InterlockedExchange(&g_searchArmed, 0);
    InterlockedExchange(&g_searchRecovered, 1);
    {
        HMODULE m = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)ep->ExceptionRecord->ExceptionAddress, &m);
        wchar_t path[MAX_PATH] = L"?";
        if (m)
            GetModuleFileNameW(m, path, ARRAYSIZE(path));
        rt::Log(L"Search guard: AV in Windows.UI.Search recovered "
                L"(%s Windows.UI.Search.dll+0x%llX, %s)",
                m == g_customSearchDll ? L"build 9785 copy:" : L"STOCK 8.1 DLL:",
                (unsigned long long)((char*)ep->ExceptionRecord->ExceptionAddress - (char*)m), path);
    }
    *ep->ContextRecord = g_searchCtx;
    return true;
}

PVOID g_vehHandle = nullptr;
volatile LONG g_vehCount = 0;

LONG CALLBACK CrashLogVeh(PEXCEPTION_POINTERS ep)
{
    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != 0xC0000374 /* heap corruption */)
        return EXCEPTION_CONTINUE_SEARCH;

    // only log the search path, other first chance avs in explorer are normal
    if ((g_searchArmed || g_facArmed) && InterlockedIncrement(&g_vehCount) <= 20)
    {
        rt::Log(L"=== VEH: exception 0x%08X thread=%lu ===", code, GetCurrentThreadId());
        LogAddress(L"VEH: fault ip", ep->ExceptionRecord->ExceptionAddress);
        if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2)
            rt::Log(L"VEH: AV type=%llu target=%p",
                    (unsigned long long)ep->ExceptionRecord->ExceptionInformation[0],
                    (void*)ep->ExceptionRecord->ExceptionInformation[1]);
        void* frames[24] = {};
        const USHORT n = RtlCaptureStackBackTrace(0, ARRAYSIZE(frames), frames, nullptr);
        for (USHORT i = 0; i < n; ++i)
        {
            wchar_t tag[16];
            wsprintfW(tag, L"VEH: #%02u", (unsigned)i);
            LogAddress(tag, frames[i]);
        }
    }
    return TryRecoverSearchFault(ep) ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
}

// Search charm fallback: open with Win+S and replay text typed in the menu.
HWND g_menuHwnd = nullptr;
bool InVisibleMenu(HWND h);
volatile LONG g_ttsViewToActivate = -1;  // ITypeToSearchPriv2::put_SearchViewToActivate
HHOOK g_getMsgHook = nullptr;
HHOOK g_nativeKeyboardHook = nullptr;
std::wstring g_pendingText;
UINT_PTR g_replayTimer = 0;
// tag our own input so we dont recapture the replay (that looped the charm forever)
const ULONG_PTR kOurInput = 0x52545348;  // 'RTSH'
DWORD g_lastCharmOpen = 0;

void SendKeyChord(WORD vkMod, WORD vk)
{
    INPUT in[4] = {};
    for (INPUT& i : in)
    {
        i.type = INPUT_KEYBOARD;
        i.ki.dwExtraInfo = kOurInput;
    }
    in[0].ki.wVk = vkMod;
    in[1].ki.wVk = vk;
    in[2].ki.wVk = vk;
    in[2].ki.dwFlags = KEYEVENTF_KEYUP;
    in[3].ki.wVk = vkMod;
    in[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, in, sizeof(INPUT));
}

VOID CALLBACK ReplayTimer(HWND, UINT, UINT_PTR id, DWORD)
{
    KillTimer(nullptr, id);
    g_replayTimer = 0;
    std::wstring text;
    text.swap(g_pendingText);
    for (wchar_t ch : text)
    {
        INPUT in[2] = {};
        in[0].type = INPUT_KEYBOARD;
        in[0].ki.wScan = ch;
        in[0].ki.dwFlags = KEYEVENTF_UNICODE;
        in[0].ki.dwExtraInfo = kOurInput;
        in[1] = in[0];
        in[1].ki.dwFlags |= KEYEVENTF_KEYUP;
        SendInput(2, in, sizeof(INPUT));
    }
    rt::Log(L"Charms search: replayed %zu characters", text.size());
}

struct BoxSub
{
    HWND hwnd;
    WNDPROC orig;
};
BoxSub g_boxSubs[8];
int g_boxSubN = 0;
DWORD g_boxLastOpen = 0;

void OpenCharmFromBox(const wchar_t* why)
{
    const DWORD now = GetTickCount();
    if (g_boxLastOpen && now - g_boxLastOpen < 700)
        return;
    g_boxLastOpen = now;
    rt::Log(L"Search box: %s -> opening Search charm (Win+S)", why);
    SendKeyChord(VK_LWIN, 'S');
}

HWND NativeSearchWindow()
{
    for (HWND h = FindWindowExW(nullptr, nullptr, L"StartMenuSearchPane", nullptr); h;
         h = FindWindowExW(nullptr, h, L"StartMenuSearchPane", nullptr))
    {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId())
            return h;
    }
    return nullptr;
}

bool ActivateNativeSearch()
{
    const HWND view = NativeSearchWindow();
    if (view && (view == GetForegroundWindow() || SetForegroundWindow(view)))
        return true;
    rt::Log(L"Search: Windows 8.1 menu pane could not be activated; using Search charm");
    g_nativeFailed = true;
    g_searchMode = SearchMode::Charm;
    return false;
}

bool StartsSearch(WPARAM vk)
{
    if (GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_MENU) < 0 ||
        GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0)
        return false;
    return (vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z') ||
           (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE && vk != VK_SEPARATOR) ||
           (vk >= VK_OEM_1 && vk <= VK_OEM_3) || (vk >= VK_OEM_4 && vk <= VK_OEM_8) ||
           vk == VK_OEM_102;
}

LRESULT CALLBACK NativeSearchKeyboard(int code, WPARAM vk, LPARAM flags)
{
    if (code == HC_ACTION && !(flags & 0x80000000u) && g_searchMode == SearchMode::Native &&
        GetMessageExtraInfo() != (LPARAM)kOurInput && StartsSearch(vk) &&
        InVisibleMenu(GetFocus()) && ActivateNativeSearch())
    {
        INPUT key = {};
        key.type = INPUT_KEYBOARD;
        key.ki.wVk = (WORD)vk;
        key.ki.wScan = (WORD)((flags >> 16) & 0xFF);
        key.ki.dwFlags = (flags & (1u << 24)) ? KEYEVENTF_EXTENDEDKEY : 0;
        key.ki.dwExtraInfo = kOurInput;
        if (SendInput(1, &key, sizeof(key)) == 1)
            return 1;
    }
    return CallNextHookEx(nullptr, code, vk, flags);
}

LRESULT CALLBACK BoxSubProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    WNDPROC orig = nullptr;
    for (int i = 0; i < g_boxSubN; ++i)
        if (g_boxSubs[i].hwnd == h)
        {
            orig = g_boxSubs[i].orig;
            break;
        }
    if (m == WM_LBUTTONDOWN || m == WM_POINTERDOWN || m == WM_LBUTTONDBLCLK)
    {
        if (g_searchMode == SearchMode::Native && ActivateNativeSearch())
            return 0;
        if (g_searchMode == SearchMode::Charm)
            OpenCharmFromBox(m == WM_POINTERDOWN ? L"pointer down" : L"click");
    }
    return orig ? CallWindowProcW(orig, h, m, w, l) : DefWindowProcW(h, m, w, l);
}

void SubclassBox(HWND h)
{
    for (int i = 0; i < g_boxSubN; ++i)
        if (g_boxSubs[i].hwnd == h)
            return;
    if (g_boxSubN >= 8)
        return;
    WNDPROC orig = (WNDPROC)SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)BoxSubProc);
    if (!orig)
        return;
    g_boxSubs[g_boxSubN++] = {h, orig};
}

BOOL CALLBACK FindBoxProc(HWND h, LPARAM)
{
    wchar_t c[64] = {};
    GetClassNameW(h, c, 64);
    if (wcscmp(c, L"Search Box") == 0 || wcscmp(c, L"SearchEditBoxWrapperClass") == 0)
        SubclassBox(h);
    else if (wcscmp(c, L"DirectUIHWND") == 0)
    {
        wchar_t pc[64] = {};
        if (HWND p = GetParent(h))
            GetClassNameW(p, pc, 64);
        if (wcscmp(pc, L"SearchEditBoxWrapperClass") == 0 || wcscmp(pc, L"Search Box") == 0)
            SubclassBox(h);
    }
    return TRUE;
}

void InstallBoxSubclass(HWND menu)
{
    if (!menu || !IsWindow(menu))
        return;
    int j = 0;
    for (int i = 0; i < g_boxSubN; ++i)
        if (IsWindow(g_boxSubs[i].hwnd))
            g_boxSubs[j++] = g_boxSubs[i];
    g_boxSubN = j;
    EnumChildWindows(menu, FindBoxProc, 0);
}

void RemoveBoxSubclass()
{
    for (int i = 0; i < g_boxSubN; ++i)
        if (IsWindow(g_boxSubs[i].hwnd) &&
            GetWindowLongPtrW(g_boxSubs[i].hwnd, GWLP_WNDPROC) == (LONG_PTR)BoxSubProc)
            SetWindowLongPtrW(g_boxSubs[i].hwnd, GWLP_WNDPROC, (LONG_PTR)g_boxSubs[i].orig);
    g_boxSubN = 0;
}

LRESULT CALLBACK GetMsgProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION && wParam == PM_REMOVE && lParam)
    {
        MSG* msg = (MSG*)lParam;
        if (msg->message == WM_CHAR && GetMessageExtraInfo() == (LPARAM)kOurInput)
            return CallNextHookEx(nullptr, code, wParam, lParam);  // our own replay
        if (msg->message == WM_CHAR && g_searchMode == SearchMode::Charm && InVisibleMenu(msg->hwnd))
        {
            const wchar_t ch = (wchar_t)msg->wParam;
            if (ch >= 0x20 && ch != 0x7F)
            {
                msg->message = WM_NULL;
                const bool first = g_pendingText.empty() && !g_replayTimer;
                g_pendingText.push_back(ch);
                if (first)
                {
                    const DWORD now = GetTickCount();
                    if (now - g_lastCharmOpen > 2000)  // second win+s would close it
                    {
                        g_lastCharmOpen = now;
                        rt::Log(L"Charms search: opening Search charm (Win+S)");
                        SendKeyChord(VK_LWIN, 'S');
                    }
                    g_replayTimer = SetTimer(nullptr, 0, 350, ReplayTimer);
                }
            }
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

// keep every CDesktopHost, taskbar props makes one too. the menu is whichever is visible
SRWLOCK g_hostsLock = SRWLOCK_INIT;
std::vector<HWND> g_menuHosts;

bool IsOurMenuHost(HWND h)
{
    if (!h || !IsWindow(h))
        return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId())
        return false;
    wchar_t cls[32] = {};
    GetClassNameW(h, cls, 32);
    return lstrcmpiW(cls, L"DV2ControlHost") == 0;
}

void AttachToMenu(HWND hwnd)
{
    if (!hwnd)
        return;
    bool added = false;
    AcquireSRWLockExclusive(&g_hostsLock);
    for (size_t i = 0; i < g_menuHosts.size();)
        if (!IsWindow(g_menuHosts[i]))
            g_menuHosts.erase(g_menuHosts.begin() + i);
        else
            ++i;
    bool known = false;
    for (HWND h : g_menuHosts)
        known |= (h == hwnd);
    if (!known)
    {
        g_menuHosts.push_back(hwnd);
        added = true;
    }
    ReleaseSRWLockExclusive(&g_hostsLock);
    g_menuHwnd = hwnd;
    InstallBoxSubclass(hwnd);
    if (added)
        rt::Log(L"search: menu host window %p tracked", hwnd);
    if (!g_getMsgHook)
        g_getMsgHook = SetWindowsHookExW(WH_GETMESSAGE, GetMsgProc, nullptr,
                                         GetWindowThreadProcessId(hwnd, nullptr));
}

// menu window on screen now, or null
HWND MenuHwnd()
{
    HWND found = nullptr;
    AcquireSRWLockShared(&g_hostsLock);
    for (HWND h : g_menuHosts)
        if (IsWindow(h) && IsWindowVisible(h))
        {
            found = h;
            break;
        }
    ReleaseSRWLockShared(&g_hostsLock);
    if (found)
        return found;
    // one we dont know (built before our hook or rebuilt behind our back)
    for (HWND h = FindWindowExW(nullptr, nullptr, L"DV2ControlHost", nullptr); h;
         h = FindWindowExW(nullptr, h, L"DV2ControlHost", nullptr))
        if (IsOurMenuHost(h) && IsWindowVisible(h))
        {
            rt::Log(L"search: Start menu window %p found late (CDesktopHost::_Create was missed)",
                    h);
            AttachToMenu(h);
            return h;
        }
    return nullptr;
}

bool InVisibleMenu(HWND h)
{
    const HWND root = h ? GetAncestor(h, GA_ROOT) : nullptr;
    if (!IsOurMenuHost(root) || !IsWindowVisible(root))
        return false;
    DWORD cloaked = 0;
    return FAILED(DwmGetWindowAttribute(root, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || !cloaked;
}

using DesktopHost_Create_t = HWND(RT_THISCALL*)(void* RT_EDX);
using DesktopHost_Init_t = HRESULT(RT_THISCALL*)(void* RT_EDX);
using DesktopHost_Acquire_t = HRESULT(RT_THISCALL*)(void* RT_EDX, const GUID*, void**);
using DesktopHost_Position_t = HRESULT(RT_THISCALL*)(void* RT_EDX, const RECT*);
DesktopHost_Create_t pOrigDHCreate = nullptr;
DesktopHost_Init_t pOrigDHInit = nullptr;
DesktopHost_Acquire_t pOrigDHAcquire = nullptr;
DesktopHost_Position_t pOrigDHPosition = nullptr;

HWND RT_THISCALL Hook_DHCreate(void* self RT_EDX)
{
    HWND hwnd = pOrigDHCreate(self RT_EDX_ARG);
    if (hwnd)
        AttachToMenu(hwnd);
    rt::Log(L"CDesktopHost::_Create: hwnd=%p", hwnd);
    return hwnd;
}

volatile LONG g_initAcquireCount = 0;
std::atomic<bool> g_initializingSearch{false};
std::atomic<bool> g_previewServiceFailed{false};
bool g_nativePositionPending = false;  // accessed on the initializing tray thread
RECT g_nativePosition = {};
void EnsureSearchPanePatched(const wchar_t* who);
void** g_paneVtPatchedRef();

HRESULT RT_THISCALL Hook_DHPosition(void* self RT_EDX, const RECT* rect)
{
    if (g_searchMode == SearchMode::Native && g_searchArmed &&
        GetCurrentThreadId() == g_searchTid)
    {
        // The Search STA can wait on the tray thread while it is building the pane.
        g_nativePositionPending = rect != nullptr;
        if (rect)
            g_nativePosition = *rect;
        return S_OK;
    }
    return pOrigDHPosition(self RT_EDX_ARG, rect);
}

HRESULT InitSearchPane(void* self, SearchMode mode)
{
    g_searchMode = mode;
    if (mode == SearchMode::Preview)
    {
        EnsureSearchPanePatched(L"9785 menu search init");
        if (!g_paneVtPatchedRef())
            return E_NOINTERFACE;
    }

    g_previewServiceFailed = false;
    g_nativePositionPending = false;
    InterlockedExchange(&g_menuSearchInitStarted, 1);
    InterlockedExchange(&g_initAcquireCount, 0);
    g_searchTid = GetCurrentThreadId();
    InterlockedExchange(&g_searchRecovered, 0);
    RtlCaptureContext(&g_searchCtx);
    if (g_searchRecovered)
        return E_UNEXPECTED;

    InterlockedExchange(&g_searchArmed, 1);
    const HRESULT hr = pOrigDHInit(self RT_EDX_ARG);
    InterlockedExchange(&g_searchArmed, 0);
    if (hr != S_OK)
        return FAILED(hr) ? hr : E_NOINTERFACE;
    if (mode == SearchMode::Preview)
        return g_previewServiceFailed || g_previewFailed ? E_FAIL : hr;

    if (g_nativePositionPending)
        pOrigDHPosition(self RT_EDX_ARG, &g_nativePosition);
    if (g_nativeKeyboardHook)
        UnhookWindowsHookEx(g_nativeKeyboardHook);
    g_nativeKeyboardHook = SetWindowsHookExW(WH_KEYBOARD, NativeSearchKeyboard, nullptr, GetCurrentThreadId());
    return g_nativeKeyboardHook ? hr : HRESULT_FROM_WIN32(GetLastError());
}

HRESULT RT_THISCALL Hook_DHInit(void* self RT_EDX)
{
    if (!pOrigDHInit || g_menuSearchDisabled || g_initializingSearch.exchange(true))
        return S_OK;
    WaitSearchReady(L"_InitializeSearchPane");

    if (g_loaderFinished && g_customSearchDll && !g_previewFailed)
    {
        const HRESULT hr = InitSearchPane(self, SearchMode::Preview);
        rt::Log(L"Search: 9785 menu pane initialization hr=0x%08X", (unsigned)hr);
        if (SUCCEEDED(hr))
        {
            g_initializingSearch = false;
            return hr;
        }
        g_previewFailed = true;
    }
    if (g_nativeResources && pOrigDHPosition && !g_nativeFailed)
    {
        const HRESULT hr = InitSearchPane(self, SearchMode::Native);
        rt::Log(L"Search: Windows 8.1 menu pane initialization hr=0x%08X", (unsigned)hr);
        if (SUCCEEDED(hr))
        {
            g_initializingSearch = false;
            return hr;
        }
        g_nativeFailed = true;
    }
    g_searchMode = SearchMode::Charm;
    g_initializingSearch = false;
    rt::Log(L"Search: using Search charm");
    // A failed search initializer would otherwise tear down the Start menu.
    return S_OK;
}

HRESULT RT_THISCALL Hook_DHAcquire(void* self RT_EDX, const GUID* serviceId, void** service)
{
    const SearchMode mode = g_searchMode;
    if (mode != SearchMode::Charm && pOrigDHAcquire)
    {
        // ShowView(3,1) runs a nested msg loop that reacquires the service and deadlocks, block that
        if (mode == SearchMode::Preview && g_searchArmed && GetCurrentThreadId() == g_searchTid &&
            InterlockedIncrement(&g_initAcquireCount) > 4)
        {
            if (service)
                *service = nullptr;
            rt::Log(L"CDesktopHost::_AcquireSearchServices: reentrant during init, blocked");
            return E_NOINTERFACE;
        }
        const HRESULT hr = pOrigDHAcquire(self RT_EDX_ARG, serviceId, service);
        rt::Log(L"CDesktopHost::_AcquireSearchServices: hr=0x%08X svc=%p tid=%lu", hr,
                service ? *service : nullptr, GetCurrentThreadId());
        return hr;
    }
    if (service)
        *service = nullptr;
    return E_NOINTERFACE;
}

struct DelayDesc
{
    DWORD Attr, DllNameRVA, ModuleHandleRVA, IatRVA, IntRVA, BoundIatRVA, UnloadRVA, TimeStamp;
};

bool ReadWholeFile(PCWSTR path, std::vector<BYTE>& out)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER sz;
    bool ok = GetFileSizeEx(h, &sz) && sz.QuadPart > 0 && sz.QuadPart < (1LL << 30);
    if (ok)
    {
        out.resize((size_t)sz.QuadPart);
        DWORD rd = 0;
        ok = ReadFile(h, out.data(), (DWORD)out.size(), &rd, nullptr) && rd == out.size();
    }
    CloseHandle(h);
    return ok;
}

// same bytes already there, dont rewrite (av scanners)
bool FileHasContent(PCWSTR path, const std::vector<BYTE>& in)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER sz;
    bool same = GetFileSizeEx(h, &sz) && (unsigned long long)sz.QuadPart == in.size();
    if (same)
    {
        std::vector<BYTE> cur(in.size());
        DWORD rd = 0;
        same = ReadFile(h, cur.data(), (DWORD)cur.size(), &rd, nullptr) && rd == cur.size() &&
               memcmp(cur.data(), in.data(), in.size()) == 0;
    }
    CloseHandle(h);
    return same;
}

bool WriteWholeFile(PCWSTR path, const std::vector<BYTE>& in)
{
    if (FileHasContent(path, in))
        return true;
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                           nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    DWORD wr = 0;
    const bool ok = WriteFile(h, in.data(), (DWORD)in.size(), &wr, nullptr) && wr == in.size();
    CloseHandle(h);
    return ok;
}

// shcore #188 in 9785 = SHCreateWorkerWindowW, 8.1 doesnt export it so we patch the iat ourselves
#ifdef RTSHELL_X86
// x86: CreateWindowInBandEx has one more arg, shim it
using CreateWindowInBand_t = HWND(WINAPI*)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int,
                                           HWND, HMENU, HINSTANCE, LPVOID, DWORD);
HWND WINAPI Shim_CreateWindowInBandEx(DWORD exStyle, LPCWSTR cls, LPCWSTR name, DWORD style, int x,
                                      int y, int w, int hgt, HWND parent, HMENU menu,
                                      HINSTANCE inst, LPVOID param, DWORD band, DWORD /*typeFlags*/)
{
    static const auto real = (CreateWindowInBand_t)GetProcAddress(
        GetModuleHandleW(L"user32.dll"), "CreateWindowInBand");
    if (!real)
    {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return nullptr;
    }
    return real(exStyle, cls, name, style, x, y, w, hgt, parent, menu, inst, param, band);
}
#endif

HWND WINAPI Shim_SHCreateWorkerWindowW(WNDPROC wndProc, HWND parent, DWORD exStyle, DWORD style,
                                       HMENU menu, LONG_PTR wndExtra)
{
    static const WCHAR kClass[] = L"WorkerW";
    HINSTANCE inst = GetModuleHandleW(L"shcore.dll");
    WNDCLASSW wc;
    if (!GetClassInfoW(inst, kClass, &wc))
    {
        wc = {};
        wc.lpfnWndProc = DefWindowProcW;
        wc.cbWndExtra = sizeof(LONG_PTR);
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClass;
        RegisterClassW(&wc);
    }
    HWND hwnd = CreateWindowExW(exStyle, kClass, nullptr, style, 0, 0, 0, 0, parent, menu, inst,
                                nullptr);
    if (hwnd)
    {
        SetWindowLongPtrW(hwnd, 0, wndExtra);
        if (wndProc)
            SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)wndProc);
    }
    return hwnd;
}

struct IatFixup
{
    DWORD rva;
    void* fn;
};
std::vector<IatFixup> g_iatFixups;
std::vector<std::wstring> g_searchImportModules;

// 0 = %TEMP%\RTShell_search, 1 = %LOCALAPPDATA%\RTShell\search (temp cleaners/scanners suck)
volatile LONG g_searchDirIdx = 0;

std::wstring SearchTempDir()
{
    std::wstring dir;
    if (g_searchDirIdx > 0)
    {
        wchar_t lad[MAX_PATH] = {};
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", lad, MAX_PATH) > 0)
        {
            std::wstring base = std::wstring(lad) + L"\\RTShell\\";
            CreateDirectoryW(base.c_str(), nullptr);
            dir = base + L"search\\";
        }
    }
    if (dir.empty())
    {
        wchar_t tmp[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, tmp);
        dir = std::wstring(tmp) + L"RTShell_search\\";
    }
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::string LowerA(const char* s)
{
    std::string l(s);
    for (auto& c : l)
        c = (char)tolower((unsigned char)c);
    return l;
}

bool PatchImageToTemp(PCWSTR path, PCWSTR dstName, std::wstring& outDll, int depth)
{
    std::vector<BYTE> img;
    if (!ReadWholeFile(path, img))
    {
        rt::Log(L"search: cannot read '%s', error=%lu", path, GetLastError());
        return false;
    }
    auto* dos = (IMAGE_DOS_HEADER*)img.data();
    if (img.size() < sizeof(IMAGE_DOS_HEADER) || dos->e_magic != IMAGE_DOS_SIGNATURE)
        return false;
    // PE32+ on x64, PE32 on x86
    auto* nt = (IMAGE_NT_HEADERS*)(img.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR_MAGIC)
    {
        rt::Log(L"search: '%s' is not a %s PE image (9785 ISO of the other architecture?)", path,
                sizeof(void*) == 8 ? L"64-bit" : L"32-bit");
        return false;
    }
    auto* sec = IMAGE_FIRST_SECTION(nt);
    const WORD nsec = nt->FileHeader.NumberOfSections;
    auto rva2p = [&](DWORD rva) -> BYTE* {
        for (WORD i = 0; i < nsec; ++i)
        {
            const DWORD sz = sec[i].Misc.VirtualSize > sec[i].SizeOfRawData ? sec[i].Misc.VirtualSize
                                                                             : sec[i].SizeOfRawData;
            if (rva >= sec[i].VirtualAddress && rva < sec[i].VirtualAddress + sz)
            {
                const size_t off = sec[i].PointerToRawData + (rva - sec[i].VirtualAddress);
                return off < img.size() ? img.data() + off : nullptr;
            }
        }
        return nullptr;
    };

    static const PCWSTR kCandidates[] = {
        L"kernel32.dll", L"kernelbase.dll", L"ole32.dll",    L"combase.dll",
        L"shlwapi.dll",  L"shcore.dll",     L"user32.dll",   L"advapi32.dll",
        L"uiautomationcore.dll", L"shell32.dll", L"oleaut32.dll", L"ntdll.dll",
        L"propsys.dll",  L"wininet.dll",    L"urlmon.dll"};

    int patched = 0, missingFuncs = 0;
    auto fixModule = [&](char* name, DWORD thunkRva, DWORD iatRva) {
        wchar_t wname[260] = {};
        MultiByteToWideChar(CP_ACP, 0, name, -1, wname, 259);
        std::vector<std::string> funcs;
        std::vector<std::pair<WORD, int>> ords;
        int ordinals = 0, thunkIdx = -1;
        if (BYTE* tp = rva2p(thunkRva))
        {
            for (auto* t = (ULONG_PTR*)tp; *t; ++t)
            {
                ++thunkIdx;
                if (*t & IMAGE_ORDINAL_FLAG)
                {
                    ++ordinals;
                    ords.push_back({(WORD)(*t & 0xFFFF), thunkIdx});
                    continue;
                }
                if (BYTE* ip = rva2p((DWORD)*t))
                    funcs.emplace_back((char*)(ip + 2));
            }
        }
        // 9785 wincorlib next to it -> private copy
        if (LowerA(name) == "wincorlib.dll" && depth == 0)
        {
            const std::wstring sdir(path);
            const size_t sl = sdir.find_last_of(L"\\/");
            const std::wstring sib =
                (sl == std::wstring::npos ? L"" : sdir.substr(0, sl + 1)) + L"wincorlib.dll";
            if (GetFileAttributesW(sib.c_str()) != INVALID_FILE_ATTRIBUTES)
            {
                std::wstring outCorlib;
                if (PatchImageToTemp(sib.c_str(), L"wcorl97.dll", outCorlib, depth + 1))
                {
                    memcpy(name, "wcorl97.dll", sizeof("wcorl97.dll"));
                    ++patched;
                    rt::Log(L"search:   using private wincorlib copy from '%s'", sib.c_str());
                    return;
                }
            }
        }
        auto renameFunc = [&](const char* from, const char* to) {
            if (BYTE* tp = rva2p(thunkRva))
                for (auto* t = (ULONG_PTR*)tp; *t; ++t)
                    if (!(*t & IMAGE_ORDINAL_FLAG))
                        if (BYTE* ip = rva2p((DWORD)*t))
                            if (strcmp((char*)(ip + 2), from) == 0 && strlen(to) <= strlen(from))
                                memcpy(ip + 2, to, strlen(to) + 1);
        };
        auto exportsAll = [&](HMODULE h) {
            for (auto& f : funcs)
                if (!GetProcAddress(h, f.c_str()))
                    return false;
            return true;
        };
        HMODULE h = LoadLibraryExW(wname, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (h)
        {
            for (auto& oi : ords)
            {
                const WORD o = oi.first;
                if (GetProcAddress(h, (LPCSTR)(ULONG_PTR)o))
                    continue;
                if (depth == 0 && o == 188 && LowerA(name) == "shcore.dll" && iatRva)
                {
                    if (BYTE* tp2 = rva2p(thunkRva))
                        ((ULONG_PTR*)tp2)[oi.second] = IMAGE_ORDINAL_FLAG | 141;
                    g_iatFixups.push_back(
                        {iatRva + (DWORD)(oi.second * sizeof(void*)), (void*)&Shim_SHCreateWorkerWindowW});
                    ++patched;
                    rt::Log(L"search:   shcore #188 (SHCreateWorkerWindowW) -> built-in replacement");
                    continue;
                }
                ++missingFuncs;
                rt::Log(L"search: ORDINAL MISSING %s #%u", wname, o);
            }
            for (auto& f : funcs)
                if (!GetProcAddress(h, f.c_str()))
                {
                    if (f == "CreateWindowInBandEx" && GetProcAddress(h, "CreateWindowInBand"))
                    {
#ifdef RTSHELL_X86
                        int slot = -1, k = 0;
                        if (BYTE* tp = rva2p(thunkRva))
                            for (auto* t = (ULONG_PTR*)tp; *t; ++t, ++k)
                                if (!(*t & IMAGE_ORDINAL_FLAG))
                                    if (BYTE* ip = rva2p((DWORD)*t))
                                        if (strcmp((char*)(ip + 2), "CreateWindowInBandEx") == 0)
                                            slot = k;
                        if (slot < 0 || !iatRva)
                        {
                            ++missingFuncs;
                            rt::Log(L"search: import MISSING %s!%S (no IAT slot for the shim)",
                                    wname, f.c_str());
                            continue;
                        }
                        g_iatFixups.push_back({iatRva + (DWORD)(slot * sizeof(void*)),
                                               (void*)&Shim_CreateWindowInBandEx});
#endif
                        // x64: extra arg just gets ignored
                        renameFunc("CreateWindowInBandEx", "CreateWindowInBand");
                        ++patched;
                        rt::Log(L"search:   CreateWindowInBandEx -> CreateWindowInBand");
                        continue;
                    }
                    ++missingFuncs;
                    rt::Log(L"search: import MISSING %s!%S", wname, f.c_str());
                }
            return;
        }
        rt::Log(L"search: module '%s' not loadable (%zu named + %d ordinal imports)", wname,
                funcs.size(), ordinals);
        PCWSTR pick = nullptr;
        const std::string lower = LowerA(name);
        auto hint = [&](const char* key, PCWSTR dll) {
            if (!pick && lower.find(key) != std::string::npos)
                pick = dll;
        };
        hint("shlwapi", L"shlwapi.dll");
        hint("uiacore", L"uiautomationcore.dll");
        hint("ole32", L"ole32.dll");
        if (!pick && !funcs.empty())
            for (PCWSTR c : kCandidates)
            {
                HMODULE hc = LoadLibraryExW(c, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                if (hc && exportsAll(hc))
                {
                    pick = c;
                    break;
                }
            }
        if (!pick && funcs.empty())
            pick = L"kernel32.dll";
        if (!pick)
        {
            rt::Log(L"search:   no replacement found");
            return;
        }
        char narrow[64] = {};
        WideCharToMultiByte(CP_ACP, 0, pick, -1, narrow, 63, nullptr, nullptr);
        if (strlen(narrow) > strlen(name))
            return;
        HMODULE hp = LoadLibraryExW(pick, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        for (auto& f : funcs)
            if (hp && !GetProcAddress(hp, f.c_str()))
            {
                ++missingFuncs;
                rt::Log(L"search:   import MISSING in replacement %s!%S", pick, f.c_str());
            }
        memcpy(name, narrow, strlen(narrow) + 1);
        ++patched;
        rt::Log(L"search:   redirected '%s' -> '%s'", wname, pick);
    };

    const DWORD impRva = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (impRva)
        for (auto* d = (IMAGE_IMPORT_DESCRIPTOR*)rva2p(impRva); d && d->Name; ++d)
            if (char* nm = (char*)rva2p(d->Name))
            {
                fixModule(nm, d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk,
                          d->FirstThunk);
                d->TimeDateStamp = 0;
                wchar_t wn[260] = {};
                MultiByteToWideChar(CP_ACP, 0, nm, -1, wn, 259);
                g_searchImportModules.push_back(wn);
            }
    const DWORD delRva =
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT].VirtualAddress;
    if (delRva)
        for (auto* d = (DelayDesc*)rva2p(delRva); d && d->DllNameRVA; ++d)
            if (char* nm = (char*)rva2p(d->DllNameRVA))
                fixModule(nm, d->IntRVA, 0);
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BOUND_IMPORT] = {};
    rt::Log(L"search: %d import modules redirected, %d named imports missing", patched,
            missingFuncs);

    const std::wstring dir = SearchTempDir();
    const std::wstring src(path);
    const size_t slash = src.find_last_of(L"\\/");
    std::wstring file = slash == std::wstring::npos ? src : src.substr(slash + 1);
    if (dstName)
        file = dstName;
    outDll = dir + file;
    if (!WriteWholeFile(outDll.c_str(), img))
    {
        outDll = dir + std::to_wstring(GetTickCount()) + L"_" + file;
        if (!WriteWholeFile(outDll.c_str(), img))
        {
            rt::Log(L"search: cannot write patched copy, error=%lu", GetLastError());
            return false;
        }
    }
    auto swapExt = [](std::wstring f, PCWSTR ext) {
        const size_t d = f.find_last_of(L'.');
        return (d == std::wstring::npos ? f : f.substr(0, d)) + ext;
    };
    if (!dstName)
    {
        CopyFileW(swapExt(src, L".pri").c_str(), swapExt(outDll, L".pri").c_str(), FALSE);
        CopyFileW((src + L".mui").c_str(), (outDll + L".mui").c_str(), FALSE);
    }
    return true;
}

const wchar_t* g_searchWhy = nullptr;  // why 9785 search isnt used, for the log

bool IsTransientLoadError(DWORD e)
{
    switch (e)
    {
    case ERROR_FILE_NOT_FOUND:  // scanner ate it
    case ERROR_PATH_NOT_FOUND:
    case ERROR_ACCESS_DENIED:  // scanner/other process holds it
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
    case ERROR_NOT_READY:
    case ERROR_OPERATION_ABORTED:
    case ERROR_VIRUS_INFECTED:
    case ERROR_VIRUS_DELETED:
        return true;
    }
    return false;
}

HMODULE LoadPatchedSearchDllOnce(PCWSTR path, DWORD* err)
{
    g_iatFixups.clear();
    g_searchImportModules.clear();
    std::wstring outDll;
    if (!PatchImageToTemp(path, nullptr, outDll, 0))
    {
        *err = GetLastError() ? GetLastError() : ERROR_WRITE_FAULT;
        return nullptr;
    }
    HMODULE h = LoadLibraryExW(outDll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (h)
    {
        for (auto& fx : g_iatFixups)
        {
            void** slot = (void**)((BYTE*)h + fx.rva);
            DWORD old = 0;
            if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old))
            {
                *slot = fx.fn;
                VirtualProtect(slot, sizeof(void*), old, &old);
                rt::Log(L"search: IAT slot rva=0x%X patched", fx.rva);
            }
        }
        return h;
    }
    *err = GetLastError();
    rt::Log(L"search: patched copy failed to load, error=%lu (127 = a function is missing, "
            L"126 = a dependency is missing)",
            *err);
    const std::wstring dirOut = outDll.substr(0, outDll.find_last_of(L'\\') + 1);
    for (auto& m : g_searchImportModules)
    {
        const bool priv = m == L"wcorl97.dll";
        const std::wstring full = priv ? dirOut + m : m;
        HMODULE hp = LoadLibraryExW(full.c_str(), nullptr,
                                    priv ? LOAD_WITH_ALTERED_SEARCH_PATH : LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!hp)
            rt::Log(L"search: probe '%s' -> error %lu", m.c_str(), GetLastError());
    }
    return nullptr;
}

// retry while explorer waits, other folder from 3rd try
HMODULE LoadPatchedSearchDll(PCWSTR path)
{
    const int kAttempts = 5;
    DWORD err = 0;
    for (int attempt = 0; attempt < kAttempts; ++attempt)
    {
        if (attempt)
        {
            rt::Log(L"search: load retry %d/%d after error %lu", attempt + 1, kAttempts, err);
            Sleep(250 * attempt);
            if (attempt >= 2)
                InterlockedExchange(&g_searchDirIdx, 1);
        }
        if (HMODULE h = LoadPatchedSearchDllOnce(path, &err))
            return h;
        // missing func/dep wont fix itself
        if (!IsTransientLoadError(err) && err != ERROR_WRITE_FAULT)
            break;
    }
    g_searchWhy = L"the patched 9785 DLL could not be written or loaded (see the errors above)";
    return nullptr;
}

using DllGetActivationFactory_t = HRESULT(WINAPI*)(void*, void**);

HRESULT CustomSearchFactory(void* hs, void** outFactory)
{
    static volatile LONG s_facDead = 0;
    if (!g_customSearchDll || s_facDead)
        return E_FAIL;
    auto fn = (DllGetActivationFactory_t)GetProcAddress(g_customSearchDll, "DllGetActivationFactory");
    if (!fn)
        return E_NOTIMPL;
    HRESULT hr = E_FAIL;
    g_facTid = GetCurrentThreadId();
    InterlockedExchange(&g_facRecovered, 0);
    RtlCaptureContext(&g_facCtx);
    if (!g_facRecovered)
    {
        InterlockedExchange(&g_facArmed, 1);
        hr = fn(hs, outFactory);
        InterlockedExchange(&g_facArmed, 0);
    }
    else
    {
        InterlockedExchange(&s_facDead, 1);
        g_previewFailed = true;
        hr = E_FAIL;
    }
    return hr;
}

// 9785 caches factories w/o a ref, keep one ourselves
void PrepopulateSearchFactories(HMODULE h)
{
    using WCSR_t = HRESULT(WINAPI*)(PCWSTR, UINT32, void*, void**);
    HMODULE cb = LoadLibraryW(L"combase.dll");
    auto wcsr = cb ? (WCSR_t)GetProcAddress(cb, "WindowsCreateStringReference") : nullptr;
    if (!wcsr)
        return;
    auto dos = (PIMAGE_DOS_HEADER)h;
    auto nt = (PIMAGE_NT_HEADERS)((BYTE*)h + dos->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    int made = 0, failed = 0;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
    {
        if (!(sec[i].Characteristics & IMAGE_SCN_MEM_READ) ||
            (sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE))
            continue;
        const wchar_t* b = (const wchar_t*)((BYTE*)h + sec[i].VirtualAddress);
        const size_t cnt = sec[i].Misc.VirtualSize / sizeof(wchar_t);
        for (size_t k = 1; k + 40 < cnt; ++k)
        {
            if (b[k - 1] != 0 || b[k] != L'S' || wcsncmp(b + k, L"SearchUI.", 9) != 0)
                continue;
            size_t len = 0;
            while (k + len < cnt && b[k + len] && len < 200)
                ++len;
            if (len < 30 || len >= 200)
                continue;
            const std::wstring str(b + k, len);
            static const wchar_t suffix[] = L"ActivationFactory";
            const size_t sl = 17;
            if (str.size() <= sl || str.compare(str.size() - sl, sl, suffix) != 0)
                continue;
            const size_t pos = str.rfind(L".__");
            if (pos == std::wstring::npos)
                continue;
            const std::wstring cls =
                str.substr(0, pos) + L"." + str.substr(pos + 3, str.size() - sl - (pos + 3));
            alignas(8) BYTE hdr[32] = {};
            void* hs = nullptr;
            if (FAILED(wcsr(cls.c_str(), (UINT32)cls.size(), hdr, &hs)) || !hs)
                continue;
            void* af = nullptr;
            const HRESULT hr = CustomSearchFactory(hs, &af);  // ref kept on purpose
            if (SUCCEEDED(hr) && af)
                ++made;
            else
                ++failed;
            if (failed == 1 && FAILED(hr))
                rt::Log(L"Prepopulate: first failure '%s' hr=0x%08X", cls.c_str(), hr);
            k += len;
        }
    }
    rt::Log(L"Prepopulate: factories created=%d failed=%d", made, failed);
}

// x64 twinapi asks for view 0 (charm), use what explorer stored (3 = menu)
struct TtsOptions
{
    int view;
    HWND hwnd;
    PCWSTR appId;
    void* ime;
};
// x86: BeginTypeToSearch2 ret 8, HandleMessage ret 0x10
#ifdef RTSHELL_X86
using TtsBegin_t = HRESULT(__stdcall*)(void*, TtsOptions*);
using TtsHandle_t = HRESULT(__stdcall*)(void*, TtsOptions*, void*, void*);
#else
using TtsBegin_t = HRESULT(__fastcall*)(void*, TtsOptions*, void*, void*);
using TtsHandle_t = HRESULT(__fastcall*)(void*, TtsOptions*, void*, void*);
#endif
TtsBegin_t g_ttsBegin2Orig = nullptr;
TtsHandle_t g_ttsHandleOrig = nullptr;

// 9785 menu view, always 3 so far. missed the put? use 3 anyway, view 0 = charm
const LONG kStartMenuSearchView = 3;

bool RetargetView(TtsOptions* o, const wchar_t* what)
{
    if (g_searchMode != SearchMode::Preview || !o || (o->view != 0 && o->view != kStartMenuSearchView))
        return false;
    DWORD pid = 0;
    if (o->hwnd)
        GetWindowThreadProcessId(o->hwnd, &pid);
    if (pid != 0 && pid != GetCurrentProcessId())
        return false;
    // menu is up if the window you typed in is in it or any menu window is visible
    const bool menuUp = InVisibleMenu(o->hwnd) || MenuHwnd() != nullptr;
    if (!menuUp)
    {
        if (what[0] == L'B')  // once per search not per key
            rt::Log(L"TypeToSearch: %s view 0 kept - no Start menu on screen (hwnd=%p)", what,
                    o->hwnd);
        return false;
    }
    if (o->view == kStartMenuSearchView)
        return true;
    const LONG asked = g_ttsViewToActivate;
    const LONG want = asked > 0 ? asked : kStartMenuSearchView;
    o->view = (int)want;
    rt::Log(L"TypeToSearch: %s view 0 -> %ld (Start-menu search view%s)", what, want,
            asked > 0 ? L"" : L", default");
    return want == kStartMenuSearchView;
}

void CheckPreviewActivation(bool menu, HRESULT hr)
{
    if (menu && FAILED(hr) && hr != E_ABORT && hr != HRESULT_FROM_WIN32(ERROR_CANCELLED) &&
        !g_previewFailed.exchange(true))
    {
        rt::Log(L"Search: 9785 activation failed (0x%08X); rebuilding the Start menu for fallback", (unsigned)hr);
        rt::StartMenu_Rebuild();
    }
}

#ifdef RTSHELL_X86
HRESULT __stdcall Hook_TtsBegin2(void* self, TtsOptions* o)
{
    const bool menu = RetargetView(o, L"Begin");
    const HRESULT hr = g_ttsBegin2Orig(self, o);
#else
HRESULT __fastcall Hook_TtsBegin2(void* self, TtsOptions* o, void* r8, void* r9)
{
    const bool menu = RetargetView(o, L"Begin");
    const HRESULT hr = g_ttsBegin2Orig(self, o, r8, r9);
#endif
    rt::Log(L"TypeToSearch: Begin -> hr=0x%08X", (unsigned)hr);
    CheckPreviewActivation(menu, hr);
    return hr;
}

// HandleMessage calls ShowView(view) again with the same options
#ifdef RTSHELL_X86
HRESULT __stdcall Hook_TtsHandle(void* self, TtsOptions* o, void* r8, void* r9)
#else
HRESULT __fastcall Hook_TtsHandle(void* self, TtsOptions* o, void* r8, void* r9)
#endif
{
    const bool menu = RetargetView(o, L"HandleMessage");
    const HRESULT hr = g_ttsHandleOrig(self, o, r8, r9);
    CheckPreviewActivation(menu, hr);
    return hr;
}

// fixed 9785 offsets (no pdb), checked against first bytes, -1 = reloc
struct FixedTarget
{
    DWORD rva;
    short sig[20];
    int len;
};
bool MatchFixed(HMODULE h, const FixedTarget& t)
{
    const BYTE* p = (const BYTE*)h + t.rva;
    __try
    {
        for (int i = 0; i < t.len; ++i)
            if (t.sig[i] >= 0 && p[i] != (BYTE)t.sig[i])
                return false;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

void HookTypeToSearch(HMODULE h)
{
#ifdef RTSHELL_X86
    static const FixedTarget kHandle = {0x259EC0,
        {0x6A, 0x0C, 0xB8, -1, -1, -1, -1, 0xE8}, 8};
    static const FixedTarget kBegin = {0x259A50,
        {0x8B, 0xFF, 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x6A, 0xFF, 0x68}, 11};
#else
    static const FixedTarget kHandle = {0x402C50,
        {0x48, 0x8B, 0xC4, 0x55, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8B, 0xEC,
         0x48}, 16};
    static const FixedTarget kBegin = {0x402EE0,
        {0x48, 0x8B, 0xC4, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48,
         0x8D, 0x68, 0xA1}, 18};
#endif
    if (MatchFixed(h, kHandle))
        rt::Log(L"TypeToSearch: HandleMessage hook ok=%d",
                rt::Hook((BYTE*)h + kHandle.rva, (void*)Hook_TtsHandle,
                         (void**)&g_ttsHandleOrig) ? 1 : 0);
    else
        rt::Log(L"TypeToSearch: HandleMessage signature mismatch");

    if (!MatchFixed(h, kBegin))
    {
        rt::Log(L"TypeToSearch: BeginTypeToSearch2 signature mismatch, not hooking");
        return;
    }
    rt::Log(L"TypeToSearch: hook BeginTypeToSearch2 impl ok=%d",
            rt::Hook((BYTE*)h + kBegin.rva, (void*)Hook_TtsBegin2, (void**)&g_ttsBegin2Orig) ? 1
                                                                                          : 0);
}

// "show all results for" row of the menu search: 9785 loads its prefix through a resource lookup and
// when that comes back empty the row is just the bare query ("paint"). log what the lookup gives and
// fill in the text ourselves if it failed
using GetResString_t = HRESULT(__fastcall*)(PCWSTR key, void* out);
GetResString_t g_getResStringOrig = nullptr;

HRESULT FillShowAllText(void* out)
{
    using Create_t = HRESULT(WINAPI*)(PCWSTR, UINT32, void**);
    HMODULE cb = GetModuleHandleW(L"combase.dll");
    Create_t create = cb ? (Create_t)GetProcAddress(cb, "WindowsCreateString") : nullptr;
    if (!create)
        return E_FAIL;
    const bool pl = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_POLISH;
    const wchar_t* t = pl ? L"Poka\u017c wszystkie wyniki dla \u201e%1\u201d" : L"Show all results for \u201c%1\u201d";
    return create(t, (UINT32)wcslen(t), (void**)out);
}

HRESULT __fastcall Hook_GetResString(PCWSTR key, void* out)
{
    HRESULT hr = g_getResStringOrig(key, out);
    if (key && out && wcscmp(key, L"StartMenuSearch/ShowAllResultsFormat") == 0)
    {
        void* hs = *(void**)out;
        bool empty = !hs;
        if (hs)
        {
            HMODULE cb = GetModuleHandleW(L"combase.dll");
            using Len_t = UINT32(WINAPI*)(void*);
            Len_t len = cb ? (Len_t)GetProcAddress(cb, "WindowsGetStringLen") : nullptr;
            empty = len && len(hs) == 0;
        }
        static volatile LONG s_n = 0;
        if (InterlockedIncrement(&s_n) <= 3)
            rt::Log(L"search: ShowAllResultsFormat lookup hr=0x%08X empty=%d", (unsigned)hr, empty ? 1 : 0);
        if (FAILED(hr) || empty)
        {
            const HRESULT f = FillShowAllText(out);
            if (SUCCEEDED(f))
            {
                if (s_n <= 3)
                    rt::Log(L"search: ShowAllResultsFormat filled in by RTShell");
                return S_OK;
            }
        }
    }
    return hr;
}

void HookShowAllText(HMODULE h)
{
#ifdef RTSHELL_X86
    static const FixedTarget kGet = {0x265349, {0x6A, 0x0C, 0xB8, -1, -1, -1, -1, 0xE8}, 8};
#else
    static const FixedTarget kGet = {0xC32CC,
        {0x48, 0x8B, 0xC4, 0x56, 0x57, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x30, 0x48, 0xC7, 0x40}, 14};
#endif
    if (!MatchFixed(h, kGet))
    {
        rt::Log(L"search: resource lookup signature mismatch, show all text not hooked");
        return;
    }
    rt::Log(L"search: show all text hook ok=%d",
            rt::Hook((BYTE*)h + kGet.rva, (void*)Hook_GetResString, (void**)&g_getResStringOrig) ? 1 : 0);
}

// the "show all results" row. the ui side (kind 12, template, text) is the same in 9785 and rt, the
// difference is in searchfolder.dll: rt's 17904 one reads the "SearchView" the ui sends and, for the Start
// menu view (3), adds an extra query record before the normal one: type 12, id "Charm.Local,29.1", rank
// 0xF4242. the x64 8.1 one (17415) ignores SearchView and only ever adds the normal one (type 7, 28.1).
// so: remember SearchView from the ui, and in front of searchfolder's query record builder add the rt one
#ifndef RTSHELL_X86
static volatile LONG g_searchView = -1;
HWND MenuHwnd();

// ui: generic "set named property" (target, vt, name, PROPVARIANT*), SearchView goes through it
typedef HRESULT (__fastcall *SetNamedPropFn)(void*, DWORD, const wchar_t*, const PROPVARIANT*);
static SetNamedPropFn g_setNamedPropOrig;

static HRESULT __fastcall Hook_SetNamedProp(void* t, DWORD vt, const wchar_t* name, const PROPVARIANT* v)
{
    __try
    {
        if (name && v && !lstrcmpW(name, L"SearchView") && v->vt != VT_UI4)
            rt::Log(L"search: SearchView with vt=%u", v->vt);
        if (name && v && v->vt == VT_UI4 && !lstrcmpW(name, L"SearchView"))
        {
            LONG old = InterlockedExchange(&g_searchView, (LONG)v->ulVal);
            if (old != (LONG)v->ulVal)
                rt::Log(L"search: SearchView = %lu", v->ulVal);
        }
    }
    __except (1) {}
    return g_setNamedPropOrig(t, vt, name, v);
}

// searchfolder: query record builder (this, rank, query, ?, ?, isQuery, collection)
typedef HRESULT (__fastcall *QueryRecFn)(void*, DWORD, void*, void*, void*, BYTE, IUnknown*);
static QueryRecFn g_queryRecOrig;
static const PROPERTYKEY* g_typeKey;
static const PROPERTYKEY* g_idKey;

static const IID kIID_IPropertyStore = {0x886D8EEB, 0x8CF2, 0x4446, {0x8D, 0x02, 0xCD, 0xBA, 0x1D, 0xBD, 0xCF, 0x99}};

// IObjectCollection stand-in, only AddObject does something: retags the record before passing it on
struct ShowAllColl
{
    void** vtbl;
    IUnknown* real;
};

static HRESULT __stdcall Sac_QI(ShowAllColl* c, REFIID r, void** o) { return c->real->QueryInterface(r, o); }
static ULONG __stdcall Sac_AddRef(ShowAllColl*) { return 2; }
static ULONG __stdcall Sac_Release(ShowAllColl*) { return 1; }
template <int N> static HRESULT __stdcall Sac_Fwd1(ShowAllColl* c, void* a)
{
    return ((HRESULT(__stdcall*)(IUnknown*, void*))(*(void***)c->real)[N])(c->real, a);
}
template <int N> static HRESULT __stdcall Sac_Fwd3(ShowAllColl* c, void* a, void* b, void* d)
{
    return ((HRESULT(__stdcall*)(IUnknown*, void*, void*, void*))(*(void***)c->real)[N])(c->real, a, b, d);
}
static HRESULT __stdcall Sac_Clear(ShowAllColl* c)
{
    return ((HRESULT(__stdcall*)(IUnknown*))(*(void***)c->real)[8])(c->real);
}


// logging wrapper around the show-all record: who reads it, which keys, through what interface
static volatile DWORD g_showAllAt;  // tick of the last show all record (menu search pass going on)
static wchar_t g_showAllName[300];  // query of the newest show all record
static const PROPERTYKEY kNameKey = {{0xB725F130, 0x47EF, 0x101A, {0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC}}, 10};
static const PROPERTYKEY kRankKey = {{0x28636AA6, 0x953D, 0x11D2, {0xB5, 0xD6, 0x00, 0xC0, 0x4F, 0xD9, 0x18, 0xD0}}, 26};

static HRESULT __stdcall Sac_AddObject(ShowAllColl* c, IUnknown* rec)
{
    // IPropertyStore::SetValue is slot 6
    void* ps = nullptr;
    if (rec && SUCCEEDED(rec->QueryInterface(kIID_IPropertyStore, &ps)) && ps)
    {
        typedef HRESULT(__stdcall * SetValueFn)(void*, const PROPERTYKEY&, const PROPVARIANT&);
        SetValueFn set = (SetValueFn)(*(void***)ps)[6];
        PROPVARIANT v = {};
        v.vt = VT_UI4;
        v.ulVal = 12;
        HRESULT h1 = set(ps, *g_typeKey, v);
        PropVariantInit(&v);
        v.vt = VT_LPWSTR;
        v.pwszVal = (LPWSTR)L"Charm.Local,29.1";
        HRESULT h2 = set(ps, *g_idKey, v);
        // name stays the bare query (clicking it searches that), the row text is made in the ui.
        // rank under the query rows like the separate kind 12 list on rt
        PropVariantInit(&v);
        v.vt = VT_I4;
        v.lVal = 0xF4240;
        set(ps, kRankKey, v);
        ((IUnknown*)ps)->Release();
        g_showAllAt = GetTickCount();
        PROPVARIANT nv;
        PropVariantInit(&nv);
        if (SUCCEEDED(((HRESULT(__stdcall*)(void*, const PROPERTYKEY&, PROPVARIANT*))(*(void***)ps)[5])(ps, kNameKey, &nv)) &&
            nv.vt == VT_LPWSTR && nv.pwszVal)
            lstrcpynW(g_showAllName, nv.pwszVal, 300);
        PropVariantClear(&nv);
        static volatile LONG s_n;
        if (InterlockedIncrement(&s_n) <= 5)
            rt::Log(L"search: show all record added (type 0x%08X, id 0x%08X)", (unsigned)h1, (unsigned)h2);
    }
    return ((HRESULT(__stdcall*)(IUnknown*, IUnknown*))(*(void***)c->real)[5])(c->real, rec);
}

static void* g_sacVtbl[] = {
    (void*)Sac_QI, (void*)Sac_AddRef, (void*)Sac_Release,
    (void*)Sac_Fwd1<3>,     // GetCount
    (void*)Sac_Fwd3<4>,     // GetAt (index, riid, ppv)
    (void*)Sac_AddObject,
    (void*)Sac_Fwd1<6>,     // AddFromArray
    (void*)Sac_Fwd1<7>,     // RemoveObjectAt
    (void*)Sac_Clear,
};

static volatile LONG g_queryRecSeen;


static HRESULT __fastcall Hook_QueryRec(void* self, DWORD rank, void* query, void* r9, void* a5, BYTE isQuery, IUnknown* coll)
{
    // rt checks SearchView == 3, but 9785 doesnt always send it (didnt in the logs), so also go by
    // "our Start menu is on screen" - the charm pane never is
    const bool menu = MenuHwnd() != nullptr;
    const DWORD fgTid = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
    const bool charm = OnCharmThread(fgTid);
    if (InterlockedIncrement(&g_queryRecSeen) <= 30)
        rt::Log(L"search: query record rank=0x%X isQuery=%u view=%ld menu=%d charm=%d (fg tid %lu)", rank, isQuery,
                g_searchView, menu, charm, fgTid);
    const bool startView = (g_searchView == 3 || menu) && !charm;
    if (isQuery && coll && startView)
    {
        ShowAllColl c = {g_sacVtbl, coll};
        g_queryRecOrig(self, 0xF4242, query, r9, a5, 1, (IUnknown*)&c);
    }
    return g_queryRecOrig(self, rank, query, r9, a5, isQuery, coll);
}

// 17904 copies 25 named values from the search context onto the query, 17415 only 23: SearchView and
// SuggestionSource got added at the end. copy the list to a page near searchfolder (rel32), add those two,
// point the lea at it and bump the loop end
// free page within +-2 GB of a module, walks free regions both ways (the dll can sit low when it got rebased)
static BYTE* PageNear(const void* mod, DWORD prot)
{
    const ULONG_PTR b = (ULONG_PTR)mod;
    const ULONG_PTR span = 0x7FF00000;
    const ULONG_PTR lo = b > span + 0x10000 ? b - span : 0x10000;
    const ULONG_PTR hi = b + span;
    for (int dir = 0; dir < 2; dir++)
    {
        ULONG_PTR a = dir == 0 ? (b & ~(ULONG_PTR)0xFFFF) - 0x10000 : (b & ~(ULONG_PTR)0xFFFF) + 0x10000;
        while (a >= lo && a <= hi)
        {
            MEMORY_BASIC_INFORMATION mbi = {};
            if (!VirtualQuery((void*)a, &mbi, sizeof(mbi)))
                break;
            if (mbi.State == MEM_FREE)
            {
                ULONG_PTR start = ((ULONG_PTR)mbi.BaseAddress + 0xFFFF) & ~(ULONG_PTR)0xFFFF;
                ULONG_PTR end = (ULONG_PTR)mbi.BaseAddress + mbi.RegionSize;
                if (dir == 0 && end > a + 0x10000)
                    end = a + 0x10000;
                for (ULONG_PTR c = dir == 0 ? ((end - 0x10000) & ~(ULONG_PTR)0xFFFF) : start;
                     c >= start && c + 0x1000 <= end && c >= lo && c <= hi;
                     c = dir == 0 ? c - 0x10000 : c + 0x10000)
                    if (void* p = VirtualAlloc((void*)c, 0x1000, MEM_RESERVE | MEM_COMMIT, prot))
                        return (BYTE*)p;
            }
            if (dir == 0)
            {
                if ((ULONG_PTR)mbi.AllocationBase && (ULONG_PTR)mbi.AllocationBase < a)
                    a = ((ULONG_PTR)mbi.AllocationBase & ~(ULONG_PTR)0xFFFF) - 0x10000;
                else
                    a = (((ULONG_PTR)mbi.BaseAddress & ~(ULONG_PTR)0xFFFF)) - 0x10000;
            }
            else
                a = (((ULONG_PTR)mbi.BaseAddress + mbi.RegionSize + 0xFFFF) & ~(ULONG_PTR)0xFFFF);
        }
    }
    return nullptr;
}

static void ExtendQueryPropertyList(HMODULE sf)
{
    static const wchar_t kSearchView[] = L"SearchView";
    static const wchar_t kSuggestionSource[] = L"SuggestionSource";
    if (!sf)
        return;
    BYTE* lea = (BYTE*)sf + 0x405F2;   // lea r13, [rip+disp32]
    BYTE* cmp = (BYTE*)sf + 0x4062F;   // cmp rsi, 0B8h
    static const BYTE kLea[] = {0x4C, 0x8D, 0x2D};
    static const BYTE kCmp[] = {0x48, 0x81, 0xFE, 0xB8, 0x00, 0x00, 0x00};
    if (memcmp(lea, kLea, 3) || memcmp(cmp, kCmp, 7))
    {
        rt::Log(L"search: property list: code not as expected, left alone");
        return;
    }
    void** table = (void**)(lea + 7 + *(INT32*)(lea + 3));
    if (table != (void**)((BYTE*)sf + 0x71FB0) || lstrcmpW((const wchar_t*)table[22], L"Referer"))
    {
        rt::Log(L"search: property list: table not as expected, left alone");
        return;
    }
    // free page within 2 GB below the module
    void** mine = (void**)PageNear(sf, PAGE_READWRITE);
    if (!mine)
    {
        rt::Log(L"search: property list: no page near SearchFolder.dll");
        return;
    }
    memcpy(mine, table, 23 * sizeof(void*));
    mine[23] = (void*)kSearchView;
    mine[24] = (void*)kSuggestionSource;
    DWORD old = 0;
    VirtualProtect(mine, 0x1000, PAGE_READONLY, &old);
    const INT64 disp = (BYTE*)mine - (lea + 7);
    if (disp != (INT32)disp)
    {
        rt::Log(L"search: property list: page too far");
        return;
    }
    if (VirtualProtect(lea, 0x40, PAGE_EXECUTE_READWRITE, &old))
    {
        *(INT32*)(lea + 3) = (INT32)disp;
        *(DWORD*)(cmp + 3) = 25 * sizeof(void*);
        VirtualProtect(lea, 0x40, old, &old);
        FlushInstructionCache(GetCurrentProcess(), lea, 0x40);
        rt::Log(L"search: property list: 23 -> 25 names (SearchView, SuggestionSource) like 17904");
    }
}

static void HookShowAllSource(HMODULE ui)
{
    static const FixedTarget kSetNamed = {0x708A8,
        {0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8B, 0xEC, 0x48, 0x83, 0xEC, 0x68}, 16};
    int ok = 0;
    if (MatchFixed(ui, kSetNamed) && rt::Hook((BYTE*)ui + kSetNamed.rva, (void*)Hook_SetNamedProp, (void**)&g_setNamedPropOrig))
        ++ok;
    else
        rt::Log(L"search: show all: SearchView hook failed");

    // 6.3.9600.17415 x64 searchfolder.dll
    HMODULE sf = LoadLibraryW(L"SearchFolder.dll");
    static const FixedTarget kRec = {0x4E830,
        {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x70, 0x18, 0x48, 0x89, 0x78, 0x20, 0x48}, 16};
    // the hardcoded "type 7" store and the key it uses, to be sure it's the same build
    static const FixedTarget kType7 = {0x4E927, {0xC7, 0x45, 0xE8, 0x07, 0x00, 0x00, 0x00}, 7};
    static const BYTE kTypeKey[20] = {0x53, 0x49, 0xAD, 0xE1, 0x52, 0xA7, 0x3C, 0x44, 0x93, 0xBF,
                                      0x80, 0xC7, 0x52, 0x55, 0x66, 0xC2, 0x02, 0x00, 0x00, 0x00};
    if (sf && MatchFixed(sf, kRec) && MatchFixed(sf, kType7) &&
        !memcmp((BYTE*)sf + 0x72F98, kTypeKey, 20) && !memcmp((BYTE*)sf + 0x73990, kTypeKey, 16) &&
        *(DWORD*)((BYTE*)sf + 0x73990 + 16) == 5)
    {
        g_typeKey = (const PROPERTYKEY*)((BYTE*)sf + 0x72F98);
        g_idKey = (const PROPERTYKEY*)((BYTE*)sf + 0x73990);
        if (rt::Hook((BYTE*)sf + kRec.rva, (void*)Hook_QueryRec, (void**)&g_queryRecOrig))
            ++ok;
    }
    else
        rt::Log(L"search: show all: SearchFolder.dll %p is not the 17415 build we know", sf);
    ExtendQueryPropertyList(sf);
    rt::Log(L"search: show all row hooks %d/2", ok);
}

// the row itself lives in the system Windows.UI.Search.dll (17415), not in our 9785 copy: that one turns the
// records into list items, picks the templates and does the text. it has no idea about type 12 / kind 12,
// so the show all record goes through as a query row (kind 1) with its own "showall_" id, gets rt's
// StartMenuShowAllResults template (magnifier) and the "show all results for ..." text, while its name stays
// the bare query so clicking it searches the query. like on rt the plain query / history rows are hidden
// under the menu, the show all row is the only one there
static const PROPERTYKEY kSaName = {{0xB725F130, 0x47EF, 0x101A, {0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC}}, 10};
static const PROPERTYKEY kSaType = {{0xE1AD4953, 0xA752, 0x443C, {0x93, 0xBF, 0x80, 0xC7, 0x52, 0x55, 0x66, 0xC2}}, 2};
static const PROPERTYKEY kSaId = {{0xE1AD4953, 0xA752, 0x443C, {0x93, 0xBF, 0x80, 0xC7, 0x52, 0x55, 0x66, 0xC2}}, 5};
static const IID kIID_ShellItem2 = {0x7E9FB0D3, 0x919F, 0x4307, {0xAB, 0x2E, 0x9B, 0x18, 0x60, 0x31, 0x0C, 0x93}};
static const IID kIID_ShellItem = {0x43826D1E, 0xE718, 0x42EE, {0xBC, 0x55, 0xA1, 0xE2, 0x61, 0xC3, 0x7B, 0xFE}};
static const IID kIID_PropValue = {0x4BD682DD, 0x7554, 0x40E9, {0x9A, 0x9B, 0x82, 0x65, 0x4E, 0xDE, 0x7E, 0x62}};
static const IID kIID_PVStatics = {0x629BDBC8, 0xD932, 0x4FF4, {0x96, 0xB9, 0x8D, 0x96, 0xC5, 0xC1, 0xE8, 0x58}};
#define SA_SLOT(o, i) ((*(void***)(o))[i])

// the record's type comes back empty through the system schema for 12, this answers 12 for it
struct SaStore
{
    void** vtbl;
    LONG refs;
    void* real;
};
static HRESULT __stdcall SaS_QI(SaStore* s, REFIID r, void** o)
{
    if (IsEqualIID(r, IID_IUnknown) || IsEqualIID(r, kIID_IPropertyStore))
    {
        InterlockedIncrement(&s->refs);
        *o = s;
        return S_OK;
    }
    return ((IUnknown*)s->real)->QueryInterface(r, o);
}
static ULONG __stdcall SaS_AddRef(SaStore* s) { return InterlockedIncrement(&s->refs); }
static ULONG __stdcall SaS_Release(SaStore* s)
{
    const LONG n = InterlockedDecrement(&s->refs);
    if (!n)
    {
        ((IUnknown*)s->real)->Release();
        delete s;
    }
    return n;
}
static HRESULT __stdcall SaS_GetCount(SaStore* s, DWORD* c) { return ((HRESULT(__stdcall*)(void*, DWORD*))SA_SLOT(s->real, 3))(s->real, c); }
static HRESULT __stdcall SaS_GetAt(SaStore* s, DWORD i, PROPERTYKEY* k) { return ((HRESULT(__stdcall*)(void*, DWORD, PROPERTYKEY*))SA_SLOT(s->real, 4))(s->real, i, k); }
static HRESULT __stdcall SaS_GetValue(SaStore* s, const PROPERTYKEY& k, PROPVARIANT* v)
{
    if (IsEqualPropertyKey(k, kSaType) && v)
    {
        PropVariantInit(v);
        v->vt = VT_UI4;
        v->ulVal = 12;
        return S_OK;
    }
    return ((HRESULT(__stdcall*)(void*, const PROPERTYKEY&, PROPVARIANT*))SA_SLOT(s->real, 5))(s->real, k, v);
}
static HRESULT __stdcall SaS_SetValue(SaStore* s, const PROPERTYKEY& k, const PROPVARIANT& v) { return ((HRESULT(__stdcall*)(void*, const PROPERTYKEY&, const PROPVARIANT&))SA_SLOT(s->real, 6))(s->real, k, v); }
static HRESULT __stdcall SaS_Commit(SaStore* s) { return ((HRESULT(__stdcall*)(void*))SA_SLOT(s->real, 7))(s->real); }
static void* g_saStoreVtbl[] = {(void*)SaS_QI, (void*)SaS_AddRef, (void*)SaS_Release, (void*)SaS_GetCount, (void*)SaS_GetAt,
                                (void*)SaS_GetValue, (void*)SaS_SetValue, (void*)SaS_Commit};
static void SaWrapStore(REFIID riid, void** ppv)
{
    if (ppv && *ppv && IsEqualIID(riid, kIID_IPropertyStore))
        *ppv = new SaStore{g_saStoreVtbl, 1, *ppv};
}

struct SaItem
{
    void** vtbl;
    LONG refs;
    void* real;  // IShellItem2
};
typedef HRESULT (__stdcall *SaF6)(void*, void*, void*, void*, void*, void*);
template <int N> static HRESULT __stdcall SaI_Fwd(SaItem* p, void* a, void* b, void* c, void* d, void* e)
{
    return ((SaF6)SA_SLOT(p->real, N))(p->real, a, b, c, d, e);
}
static HRESULT __stdcall SaI_QI(SaItem* p, REFIID r, void** o)
{
    if (IsEqualIID(r, IID_IUnknown) || IsEqualIID(r, kIID_ShellItem2) || IsEqualIID(r, kIID_ShellItem))
    {
        InterlockedIncrement(&p->refs);
        *o = p;
        return S_OK;
    }
    return ((IUnknown*)p->real)->QueryInterface(r, o);
}
static ULONG __stdcall SaI_AddRef(SaItem* p) { return InterlockedIncrement(&p->refs); }
static ULONG __stdcall SaI_Release(SaItem* p)
{
    const LONG n = InterlockedDecrement(&p->refs);
    if (!n)
    {
        ((IUnknown*)p->real)->Release();
        delete p;
    }
    return n;
}
static HRESULT __stdcall SaI_GetPS(SaItem* p, DWORD f, REFIID r, void** o)
{
    const HRESULT hr = ((HRESULT(__stdcall*)(void*, DWORD, REFIID, void**))SA_SLOT(p->real, 8))(p->real, f, r, o);
    if (SUCCEEDED(hr))
        SaWrapStore(r, o);
    return hr;
}
static HRESULT __stdcall SaI_GetPSCO(SaItem* p, DWORD f, IUnknown* u, REFIID r, void** o)
{
    const HRESULT hr = ((HRESULT(__stdcall*)(void*, DWORD, IUnknown*, REFIID, void**))SA_SLOT(p->real, 9))(p->real, f, u, r, o);
    if (SUCCEEDED(hr))
        SaWrapStore(r, o);
    return hr;
}
static HRESULT __stdcall SaI_GetPSFK(SaItem* p, const PROPERTYKEY* k, UINT n, DWORD f, REFIID r, void** o)
{
    const HRESULT hr = ((HRESULT(__stdcall*)(void*, const PROPERTYKEY*, UINT, DWORD, REFIID, void**))SA_SLOT(p->real, 10))(p->real, k, n, f, r, o);
    if (SUCCEEDED(hr))
        SaWrapStore(r, o);
    return hr;
}
static HRESULT __stdcall SaI_GetProperty(SaItem* p, const PROPERTYKEY& k, PROPVARIANT* v)
{
    if (IsEqualPropertyKey(k, kSaType) && v)
    {
        PropVariantInit(v);
        v->vt = VT_UI4;
        v->ulVal = 12;
        return S_OK;
    }
    return ((HRESULT(__stdcall*)(void*, const PROPERTYKEY&, PROPVARIANT*))SA_SLOT(p->real, 13))(p->real, k, v);
}
static HRESULT __stdcall SaI_GetUInt32(SaItem* p, const PROPERTYKEY& k, ULONG* u)
{
    if (IsEqualPropertyKey(k, kSaType) && u)
    {
        *u = 12;
        return S_OK;
    }
    return ((HRESULT(__stdcall*)(void*, const PROPERTYKEY&, ULONG*))SA_SLOT(p->real, 18))(p->real, k, u);
}
static void* g_saItemVtbl[] = {(void*)SaI_QI, (void*)SaI_AddRef, (void*)SaI_Release,
                               (void*)SaI_Fwd<3>, (void*)SaI_Fwd<4>, (void*)SaI_Fwd<5>, (void*)SaI_Fwd<6>, (void*)SaI_Fwd<7>,
                               (void*)SaI_GetPS, (void*)SaI_GetPSCO, (void*)SaI_GetPSFK, (void*)SaI_Fwd<11>, (void*)SaI_Fwd<12>,
                               (void*)SaI_GetProperty, (void*)SaI_Fwd<14>, (void*)SaI_Fwd<15>, (void*)SaI_Fwd<16>, (void*)SaI_Fwd<17>,
                               (void*)SaI_GetUInt32, (void*)SaI_Fwd<19>, (void*)SaI_Fwd<20>};

static bool SaReadStr(IUnknown* item, const PROPERTYKEY& k, wchar_t* buf, int n)
{
    buf[0] = 0;
    void* si = nullptr;
    if (!item || FAILED(item->QueryInterface(kIID_ShellItem2, &si)) || !si)
        return false;
    PROPVARIANT v;
    PropVariantInit(&v);
    ((HRESULT(__stdcall*)(void*, const PROPERTYKEY&, PROPVARIANT*))SA_SLOT(si, 13))(si, k, &v);
    const bool ok = v.vt == VT_LPWSTR && v.pwszVal;
    if (ok)
        lstrcpynW(buf, v.pwszVal, n);
    PropVariantClear(&v);
    ((IUnknown*)si)->Release();
    return ok;
}

// "show all results for “%1”" in the user's language, rt has it as StartMenuSearch/ShowAllResultsFormat
static const wchar_t* SaFormat()
{
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_POLISH ? L"Poka\u017c wszystkie wyniki dla \u201e%1\u201d"
                                                                     : L"Show all results for \u201c%1\u201d";
}
// the fixed part up to the query, to spot old rows of this kind that ended up in the search history
static bool SaLooksLikeShowAll(const wchar_t* t)
{
    for (const wchar_t* f : {L"Poka\u017c wszystkie wyniki dla \u201e", L"Show all results for \u201c"})
        if (!wcsncmp(t, f, wcslen(f)))
            return true;
    return false;
}
// row text: the query goes in, every word of the fixed part gets a zero width space in front so the hit
// highlighting only lights up the query, like on rt
static std::wstring SaRowText(const wchar_t* q)
{
    std::wstring out;
    const wchar_t* f = SaFormat();
    bool wordStart = true;
    for (const wchar_t* p = f; *p; ++p)
    {
        if (p[0] == L'%' && p[1] == L'1')
        {
            out += q;
            ++p;
            wordStart = false;
            continue;
        }
        if (wordStart && *p != L' ')
            out += L'\u200B';
        out += *p;
        wordStart = *p == L' ';
    }
    return out;
}

static wchar_t g_saTyped[260];
static int g_saIdOff = -1;  // where the item keeps its id ("showall_..."), +0x28 in 17415

static bool SaItemIsShowAll(BYTE* it)
{
    if (!it || IsBadReadPtr(it, 0x100))
        return false;
    for (int o = 0; o < 0x100; o += 8)
    {
        if (g_saIdOff >= 0 && o != g_saIdOff)
            continue;
        const wchar_t* p = *(const wchar_t**)(it + o);
        if (!p || ((ULONG_PTR)p & 1) || IsBadReadPtr(p, 18))
            continue;
        if (!memcmp(p, L"showall_", 16))
        {
            if (g_saIdOff < 0)
                rt::Log(L"search: show all item id at +0x%X", o);
            g_saIdOff = o;
            return true;
        }
    }
    return false;
}

static IUnknown* SaBoxString(const wchar_t* s, UINT32 len)
{
    using WCS = HRESULT(WINAPI*)(PCWSTR, UINT32, void**);
    using WDS = HRESULT(WINAPI*)(void*);
    using RGAF = HRESULT(WINAPI*)(void*, REFIID, void**);
    HMODULE cb = GetModuleHandleW(L"combase.dll");
    static WCS wcs = (WCS)GetProcAddress(cb, "WindowsCreateString");
    static WDS wds = (WDS)GetProcAddress(cb, "WindowsDeleteString");
    static RGAF rgaf = (RGAF)GetProcAddress(cb, "RoGetActivationFactory");
    if (!wcs || !wds || !rgaf)
        return nullptr;
    void* cls = nullptr;
    void* f = nullptr;
    wcs(L"Windows.Foundation.PropertyValue", 32, &cls);
    if (cls)
        rgaf(cls, kIID_PVStatics, &f);
    if (cls)
        wds(cls);
    if (!f)
        return nullptr;
    IUnknown* r = nullptr;
    void* h = nullptr;
    wcs(s, len, &h);
    ((HRESULT(__stdcall*)(void*, void*, IUnknown**))SA_SLOT(f, 18))(f, h, &r);  // CreateString
    if (h)
        wds(h);
    ((IUnknown*)f)->Release();
    return r;
}

// record -> item id + kind
typedef HRESULT (*SaConvFn)(void*, void*, ULONG_PTR, void*, DWORD*, void*, void*, void*);
static SaConvFn g_saConvOrig;

static HRESULT SaConvert(void* a, void* b, ULONG_PTR c, void* outId, DWORD* outKind, void* f, void* g, void* h)
{
    void* si = nullptr;
    wchar_t id[64];
    SaReadStr((IUnknown*)b, kSaId, id, 64);
    if (!lstrcmpW(id, L"Charm.Local,29.1") && SUCCEEDED(((IUnknown*)b)->QueryInterface(kIID_ShellItem2, &si)) && si)
    {
        SaItem* px = new SaItem{g_saItemVtbl, 1, si};
        const HRESULT hr = g_saConvOrig(a, px, c, outId, outKind, f, g, h);
        SaI_Release(px);
        return hr;
    }
    return g_saConvOrig(a, b, c, outId, outKind, f, g, h);
}

static HRESULT HookSaConv(void* a, void* b, ULONG_PTR c, void* outId, DWORD* outKind, void* f, void* g, void* h)
{
    wchar_t id[64], nm[300];
    SaReadStr((IUnknown*)b, kSaId, id, 64);
    if (wcsncmp(id, L"Charm.Local,", 12))
        return SaConvert(a, b, c, outId, outKind, f, g, h);
    SaReadStr((IUnknown*)b, kSaName, nm, 300);
    const bool showAll = !lstrcmpW(id, L"Charm.Local,29.1");
    if (!lstrcmpW(id, L"Charm.Local,28.1"))
        lstrcpynW(g_saTyped, nm, 260);
    const char* why = nullptr;
    if (!showAll && SaLooksLikeShowAll(nm))
        why = "old show all row from the search history";  // clicked before this build
    else if (!showAll && GetTickCount() - g_showAllAt < 2000)
        why = "query row, the menu only shows the show all row";
    else if (showAll)
    {
        // one per search, for the newest query. 28.1 can come after it ("ddddd" showed nothing), so
        // go by the record we made
        static wchar_t last[300];
        static DWORD lastT;
        const DWORD now = GetTickCount();
        if (lstrcmpW(nm, g_showAllName) || (!lstrcmpW(nm, last) && now - lastT < 500))
            why = "show all for something else than what was typed";
        else
        {
            lstrcpynW(last, nm, 300);
            lastT = now;
        }
    }
    const HRESULT hr = SaConvert(a, b, c, outId, outKind, f, g, h);
    if (why && outKind)
    {
        *outKind = 0;  // no list takes kind 0, so the row just isnt there
        static volatile LONG s_n;
        if (InterlockedIncrement(&s_n) <= 10)
            rt::Log(L"search: '%s' (%s) hidden: %S", nm, id, why);
    }
    return hr;
}

// template key of an item: rt's magnifier template for the show all row
typedef INT_PTR (*SaSelFn)(void*, void*, void*, void*, void*, void*, void*, void*, void*, void*, void*, void*);
static SaSelFn g_saSelOrig;
static INT_PTR HookSaSel(void* a, void* b, void* c, void* d, void* e, void* f, void* g, void* h, void* i, void* j, void* k, void* l)
{
    const INT_PTR r = g_saSelOrig(a, b, c, d, e, f, g, h, i, j, k, l);
    if ((HRESULT)r >= 0 && c && *(DWORD*)((BYTE*)a + 0x20) == 1 && SaItemIsShowAll((BYTE*)a))
    {
        // the charm has no such template (blank row), there its just the normal query row
        const DWORD tid = GetCurrentThreadId();
        static volatile LONG s_n = 0;
        if (InterlockedIncrement(&s_n) <= 10)
            rt::Log(L"search: show all row on ui thread %lu (menu %lu, charm %lu)", tid, g_menuUiTid, g_charmUiTid);
        if (OnCharmThread(tid))
            return r;
        static const wchar_t kKey[] = L"GlobalSuggestions_QueryTemplate_StartMenuShowAllResults";
        if (IUnknown* key = SaBoxString(kKey, (UINT32)wcslen(kKey)))
        {
            IUnknown** out = (IUnknown**)c;
            if (*out)
                (*out)->Release();
            *out = key;
        }
    }
    return r;
}

// item property getter for xaml, 6th arg is the value (Text) the hit highlight is made from
typedef HRESULT (*SaGetFn)(void*, void*, void*, void*, ULONG_PTR, IUnknown*, void*, void*);
static SaGetFn g_saGetOrig;
static HRESULT HookSaGet(void* self, void* a2, void* a3, void* a4, ULONG_PTR a5, IUnknown* val, void* a7, void* a8)
{
    IUnknown* repl = nullptr;
    if (val && g_saIdOff >= 0 && !OnCharmThread(GetCurrentThreadId()) && SaItemIsShowAll((BYTE*)self))
    {
        void* pv = nullptr;
        if (SUCCEEDED(val->QueryInterface(kIID_PropValue, &pv)) && pv)
        {
            int type = 0;
            ((HRESULT(__stdcall*)(void*, int*))SA_SLOT(pv, 6))(pv, &type);
            void* hs = nullptr;
            if (type == 12 && SUCCEEDED(((HRESULT(__stdcall*)(void*, void**))SA_SLOT(pv, 19))(pv, &hs)) && hs)
            {
                using GRB = PCWSTR(WINAPI*)(void*, UINT32*);
                using WDS = HRESULT(WINAPI*)(void*);
                static GRB grb = (GRB)GetProcAddress(GetModuleHandleW(L"combase.dll"), "WindowsGetStringRawBuffer");
                static WDS wds = (WDS)GetProcAddress(GetModuleHandleW(L"combase.dll"), "WindowsDeleteString");
                UINT32 n = 0;
                const wchar_t* q = grb ? grb(hs, &n) : nullptr;
                if (q && *q != L'\u200B')  // not done already
                {
                    const std::wstring t = SaRowText(std::wstring(q, n).c_str());
                    repl = SaBoxString(t.c_str(), (UINT32)t.size());
                }
                if (wds)
                    wds(hs);
            }
            ((IUnknown*)pv)->Release();
        }
    }
    const HRESULT hr = g_saGetOrig(self, a2, a3, a4, a5, repl ? repl : val, a7, a8);
    if (repl)
        repl->Release();
    return hr;
}

// hit highlight goes through windows.data.text SemanticTextQuery::Find over the whole row text, so the fixed
// words lit up too ("all" in "show all results"). find gets a copy with the fixed part blanked out, same length,
// so the segments it hands back still point at the right spot. only the query lights up, like on rt
typedef HRESULT(STDMETHODCALLTYPE* StqFindFn)(void*, void*, void**);
static StqFindFn g_stqFindOrig;
static HRESULT STDMETHODCALLTYPE HookStqFind(void* self, void* content, void** out)
{
    using GRB = PCWSTR(WINAPI*)(void*, UINT32*);
    using WCS = HRESULT(WINAPI*)(PCWSTR, UINT32, void**);
    using WDS = HRESULT(WINAPI*)(void*);
    static GRB grb = (GRB)GetProcAddress(GetModuleHandleW(L"combase.dll"), "WindowsGetStringRawBuffer");
    static WCS wcs = (WCS)GetProcAddress(GetModuleHandleW(L"combase.dll"), "WindowsCreateString");
    static WDS wds = (WDS)GetProcAddress(GetModuleHandleW(L"combase.dll"), "WindowsDeleteString");
    UINT32 n = 0;
    const wchar_t* t = (grb && content) ? grb(content, &n) : nullptr;
    if (t && n && t[0] == L'\u200B' && wcs && wds)
    {
        const std::wstring row = SaRowText(L"\x01");
        const size_t at = row.find(L'\x01');
        const std::wstring pre = row.substr(0, at), suf = row.substr(at + 1);
        if (n >= pre.size() + suf.size() && !wcsncmp(t, pre.c_str(), pre.size()) &&
            !wcsncmp(t + n - suf.size(), suf.c_str(), suf.size()))
        {
            std::wstring m(t, n);
            for (size_t i = 0; i < pre.size(); i++)
                m[i] = L' ';
            for (size_t i = n - suf.size(); i < n; i++)
                m[i] = L' ';
            void* h = nullptr;
            if (SUCCEEDED(wcs(m.c_str(), n, &h)))
            {
                const HRESULT hr = g_stqFindOrig(self, h, out);
                wds(h);
                return hr;
            }
        }
    }
    return g_stqFindOrig(self, content, out);
}

// the highlight helper keeps its SemanticTextQuery at +0x20, swap Find in its vtable the first time round
typedef HRESULT (*SaHiFn)(void*, void*, void*, void*);
static SaHiFn g_saHiOrig;
static HRESULT HookSaHi(void* self, void* a2, void* a3, void* a4)
{
    static volatile LONG s_done = 0;
    void* q = self && !IsBadReadPtr((BYTE*)self + 0x20, 8) ? *(void**)((BYTE*)self + 0x20) : nullptr;
    if (q && !IsBadReadPtr(q, 8) && InterlockedCompareExchange(&s_done, 1, 0) == 0)
    {
        void** vt = *(void***)q;
        DWORD old = 0;
        if (!IsBadReadPtr(vt, 8 * 7) && VirtualProtect(&vt[6], sizeof(void*), PAGE_READWRITE, &old))
        {
            g_stqFindOrig = (StqFindFn)vt[6];
            vt[6] = (void*)HookStqFind;
            VirtualProtect(&vt[6], sizeof(void*), old, &old);
            rt::Log(L"search: show all: highlight query Find swapped (%p)", g_stqFindOrig);
        }
    }
    return g_saHiOrig(self, a2, a3, a4);
}

static BYTE* SaCaveNear(BYTE* b)
{
    return PageNear(b, PAGE_EXECUTE_READWRITE);
}
static void SaPut32(BYTE*& c, BYTE* target)
{
    *(INT32*)c = (INT32)(target - (c + 4));
    c += 4;
}

// 6.3.9600.17415 x64 system Windows.UI.Search.dll
static void HookShowAllSystemUi()
{
    wchar_t path[MAX_PATH];
    GetSystemDirectoryW(path, MAX_PATH);
    lstrcatW(path, L"\\Windows.UI.Search.dll");
    BYTE* b = (BYTE*)LoadLibraryW(path);
    static const FixedTarget kConv = {0x17D490, {0x48, 0x8B, 0xC4, 0x4C, 0x89, 0x48, 0x20, 0x44, 0x89, 0x40, 0x18, 0x48, 0x89, 0x48, 0x08, 0x55}, 16};
    static const FixedTarget kSel = {0x17B8A0, {0x4C, 0x89, 0x44, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10, 0x55, 0x53, 0x56, 0x57}, 14};
    static const FixedTarget kGet = {0x17AAE0, {0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57}, 13};
    static const FixedTarget kHi = {0x17BDE0, {0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0x6C}, 16};
    static const FixedTarget kType = {0x309979, {0x83, 0xF9, 0x0B, 0x75, 0x35, 0x48, 0x8D, 0x4D, 0x90, 0xE8, 0x49, 0xD8, 0xF0, 0xFF}, 14};
    if (!b || !MatchFixed((HMODULE)b, kConv) || !MatchFixed((HMODULE)b, kSel) || !MatchFixed((HMODULE)b, kGet) ||
        !MatchFixed((HMODULE)b, kType))
    {
        rt::Log(L"search: show all: system Windows.UI.Search.dll %p is not the 17415 one, row stays off", b);
        return;
    }
    // record type 12 -> id "showall_<hash>", kind 1 (in place of "cmp ecx,0Bh / jne" in the type switch)
    BYTE* cave = SaCaveNear(b);
    if (!cave)
    {
        rt::Log(L"search: show all: no page near the system dll (%p)", b);
        return;
    }
    BYTE* sShowAll = cave + 0x400;
    memcpy(sShowAll, L"showall_", 18);
    BYTE* c = cave;
    *c++ = 0x83; *c++ = 0xF9; *c++ = 0x0B;                    // cmp ecx, 0Bh
    *c++ = 0x0F; *c++ = 0x84; SaPut32(c, b + 0x30997E);       // je rich_ like before
    *c++ = 0x83; *c++ = 0xF9; *c++ = 0x0C;                    // cmp ecx, 0Ch
    *c++ = 0x0F; *c++ = 0x85; SaPut32(c, b + 0x3099B3);       // jne like before
    *c++ = 0x48; *c++ = 0x8D; *c++ = 0x4D; *c++ = 0x90;       // lea rcx, [rbp-70h]
    *c++ = 0xE8; SaPut32(c, b + 0x2171D0);
    *c++ = 0x4C; *c++ = 0x8D; *c++ = 0x44; *c++ = 0x24; *c++ = 0x30;  // lea r8, [rsp+30h]
    *c++ = 0x48; *c++ = 0x8D; *c++ = 0x0D; SaPut32(c, sShowAll);       // lea rcx, L"showall_"
    *c++ = 0x4C; *c++ = 0x8B; *c++ = 0xC8;                    // mov r9, rax
    *c++ = 0x49; *c++ = 0x8B; *c++ = 0xD7;                    // mov rdx, r15
    *c++ = 0xE8; SaPut32(c, b + 0x17E550);
    *c++ = 0x44; *c++ = 0x8B; *c++ = 0xF0;                    // mov r14d, eax
    *c++ = 0x85; *c++ = 0xC0;                                 // test eax, eax
    *c++ = 0x0F; *c++ = 0x88; SaPut32(c, b + 0x17D8C6);       // js error
    *c++ = 0xBE; *c++ = 0x01; *c++ = 0x00; *c++ = 0x00; *c++ = 0x00;  // mov esi, 1 (a query row)
    *c++ = 0xE9; SaPut32(c, b + 0x17D8CC);
    FlushInstructionCache(GetCurrentProcess(), cave, 0x100);
    BYTE jmp[5] = {0xE9};
    *(INT32*)(jmp + 1) = (INT32)(cave - (b + 0x309979 + 5));
    DWORD old = 0;
    bool ok = VirtualProtect(b + 0x309979, 5, PAGE_EXECUTE_READWRITE, &old) != FALSE;
    if (ok)
    {
        memcpy(b + 0x309979, jmp, 5);
        VirtualProtect(b + 0x309979, 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), b + 0x309979, 5);
    }
    const int hooks = (rt::Hook(b + kConv.rva, (void*)HookSaConv, (void**)&g_saConvOrig) ? 1 : 0) +
                      (rt::Hook(b + kSel.rva, (void*)HookSaSel, (void**)&g_saSelOrig) ? 1 : 0) +
                      (rt::Hook(b + kGet.rva, (void*)HookSaGet, (void**)&g_saGetOrig) ? 1 : 0) +
                      (MatchFixed((HMODULE)b, kHi) && rt::Hook(b + kHi.rva, (void*)HookSaHi, (void**)&g_saHiOrig) ? 1 : 0);
    rt::Log(L"search: show all row in the system ui (%p, cave %p): type patch %d, hooks %d/4", b, cave, ok ? 1 : 0, hooks);
}

void HookShowAllRow(HMODULE h)
{
    HookShowAllSource(h);
    HookShowAllSystemUi();
}
#else
void HookShowAllRow(HMODULE) { rt::Log(L"search: show all row not done for x86"); }
#endif

// stub for rt-only ITypeToSearchPriv2 {F695E830}, stock says E_NOINTERFACE
const GUID kIidF695 = {0xF695E830, 0xCEDE, 0x42BA, {0x82, 0x0E, 0x7C, 0x57, 0xA5, 0xAC, 0x19, 0x8C}};
const GUID kIidPaneStatics = {0x9572ADF1, 0x8F1D, 0x481F, {0xA1, 0x5B, 0xC6, 0x16, 0x55, 0xF1, 0x6A, 0x0E}};
const GUID kIidPaneStatics2 = {0x57C646B8, 0xD4AA, 0x4905, {0x81, 0x0D, 0xEC, 0x92, 0x61, 0x96, 0x71, 0x0A}};
const GUID kIidPaneInner = {0xFDACEC38, 0x3700, 0x4D73, {0x91, 0xA1, 0x2F, 0x99, 0x86, 0x74, 0x23, 0x8A}};
const GUID kIidIUnknownX = {0, 0, 0, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};

using QiFn = HRESULT(STDMETHODCALLTYPE*)(void*, REFIID, void**);
QiFn g_paneOrigQi = nullptr;
void** g_paneVtPatched = nullptr;
struct StubObj
{
    void** vt;
};

HRESULT STDMETHODCALLTYPE StubQi(void* self, REFIID iid, void** out)
{
    if (!out)
        return E_POINTER;
    if (IsEqualGUID(iid, kIidIUnknownX) || IsEqualGUID(iid, kIidF695))
    {
        *out = self;
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE StubRef(void*)
{
    return 2;
}
// 3 put_PasteEnabled 5 put_SearchViewToActivate 7 put_PreventUnwantedCharacters, one arg each
template <int N>
HRESULT STDMETHODCALLTYPE StubSlot(void*, UINT_PTR a)
{
    if (N == 5)
        InterlockedExchange(&g_ttsViewToActivate, (LONG)a);
    if (N == 6 && a)
        *(LONG*)a = g_ttsViewToActivate;
    if ((N == 4 || N == 8) && a)
        *(BYTE*)a = 1;
    rt::Log(L"F695E830 stub: slot %d a=%p", N, (void*)a);
    return S_OK;
}
void* g_stubVt[48];
StubObj g_stubObj = {g_stubVt};

HRESULT STDMETHODCALLTYPE PaneQiHook(void* self, REFIID iid, void** out)
{
    const HRESULT hr = g_paneOrigQi(self, iid, out);
    if (FAILED(hr) && UsePreviewSearch() && IsEqualGUID(iid, kIidF695))
    {
        rt::Log(L"SearchPane QI(F695E830) failed 0x%08X -> returning stub", (unsigned)hr);
        *out = &g_stubObj;
        return S_OK;
    }
    return hr;
}

template <int... I>
void FillStubSlots(std::integer_sequence<int, I...>)
{
    void* t[] = {(void*)StubSlot<I + 3>...};
    for (size_t i = 0; i < sizeof...(I); ++i)
        g_stubVt[3 + i] = t[i];
}

void PatchSearchPaneObject(void* statics)
{
    if (g_paneVtPatched || !statics)
        return;
    g_stubVt[0] = (void*)StubQi;
    g_stubVt[1] = (void*)StubRef;
    g_stubVt[2] = (void*)StubRef;
    FillStubSlots(std::make_integer_sequence<int, 21>());  // slots 3..23
    for (int i = 24; i < 48; ++i)
        g_stubVt[i] = (void*)StubSlot<99>;

    using Qi_t = HRESULT(STDMETHODCALLTYPE*)(void*, REFIID, void**);
    void* q = nullptr;
    HRESULT hr = (*(Qi_t**)statics)[0](statics, kIidPaneStatics2, &q);
    if (FAILED(hr) || !q)
    {
        rt::Log(L"SearchPane patch: QI(57C646B8) hr=0x%08X", (unsigned)hr);
        return;
    }
    void* obj = nullptr;
    hr = (*(Qi_t**)q)[3](q, kIidPaneInner, &obj);
    using Rel_t = ULONG(STDMETHODCALLTYPE*)(void*);
    (*(Rel_t**)q)[2](q);
    if (FAILED(hr) || !obj)
    {
        rt::Log(L"SearchPane patch: get inner hr=0x%08X", (unsigned)hr);
        return;
    }
    void** vt = *(void***)obj;
    DWORD old = 0;
    if (VirtualProtect(vt, sizeof(void*), PAGE_READWRITE, &old))
    {
        g_paneOrigQi = (QiFn)vt[0];
        vt[0] = (void*)PaneQiHook;
        VirtualProtect(vt, sizeof(void*), old, &old);
        g_paneVtPatched = vt;
        rt::Log(L"SearchPane patch: QI hooked on vtable %p", vt);
    }
}

using WGSRB_t = PCWSTR(WINAPI*)(void*, UINT32*);
PCWSTR HStrRaw(void* h)
{
    static WGSRB_t f =
        (WGSRB_t)GetProcAddress(LoadLibraryW(L"combase.dll"), "WindowsGetStringRawBuffer");
    UINT32 n = 0;
    return (f && h) ? f(h, &n) : nullptr;
}

bool IsSearchUiClass(PCWSTR n)
{
    // SearchPane isnt in the 9785 table, stays stock
    return n && _wcsnicmp(n, L"SearchUI.", 9) == 0;
}

using RoGetActivationFactory_t = HRESULT(WINAPI*)(void*, REFIID, void**);
using RoActivateInstance_t = HRESULT(WINAPI*)(void*, void**);
RoGetActivationFactory_t pOrigRoGetActivationFactory = nullptr;
RoActivateInstance_t pOrigRoActivateInstance = nullptr;

void** g_paneVtPatchedRef()
{
    return g_paneVtPatched;
}

// patch the stock SearchPane vtable ourselves whatever order explorer and the hook met in
void EnsureSearchPanePatched(const wchar_t* who)
{
    if (g_paneVtPatched)
        return;
    HMODULE cb = LoadLibraryW(L"combase.dll");
    if (!cb)
        return;
    struct HsHeader
    {
        void* r[3];
    };
    using CreateRef_t = HRESULT(WINAPI*)(PCWSTR, UINT32, HsHeader*, void**);
    auto createRef = (CreateRef_t)GetProcAddress(cb, "WindowsCreateStringReference");
    RoGetActivationFactory_t getFac =
        pOrigRoGetActivationFactory
            ? pOrigRoGetActivationFactory
            : (RoGetActivationFactory_t)GetProcAddress(cb, "RoGetActivationFactory");
    if (!createRef || !getFac)
        return;
    static const wchar_t kName[] = L"Windows.ApplicationModel.Search.SearchPane";
    HsHeader hdr = {};
    void* hs = nullptr;
    HRESULT hr = createRef(kName, (UINT32)(ARRAYSIZE(kName) - 1), &hdr, &hs);
    if (FAILED(hr))
        return;
    void* f = nullptr;
    hr = getFac(hs, kIidPaneStatics, &f);
    if (FAILED(hr) || !f)
    {
        rt::Log(L"SearchPane patch (%s): factory request hr=0x%08X", who, (unsigned)hr);
        return;
    }
    PatchSearchPaneObject(f);
    using Rel_t = ULONG(STDMETHODCALLTYPE*)(void*);
    (*(Rel_t**)f)[2](f);
    rt::Log(L"SearchPane patch (%s): %s", who,
            g_paneVtPatched ? L"applied by RTShell itself - the activation hook had not seen the factory"
                            : L"FAILED");
}

HRESULT WINAPI Hook_RoGetActivationFactory(void* hs, REFIID iid, void** f)
{
    PCWSTR n = HStrRaw(hs);
    if (UsePreviewSearch() && IsSearchUiClass(n) && AllowSearchUiActivation(n, _ReturnAddress()))
    {
        IUnknown* af = nullptr;
        HRESULT hr = CustomSearchFactory(hs, (void**)&af);
        if (SUCCEEDED(hr) && af)
        {
            hr = af->QueryInterface(iid, f);  // ref kept on purpose
            if (FAILED(hr))
            {
                wchar_t gs[64] = {};
                FmtGuid(iid, gs);
                rt::Log(L"RoGetActivationFactory('%s'): QI %s failed 0x%08X", n, gs, hr);
            }
        }
        return hr;  // never fall back to the stock unregistered one
    }
    const HRESULT hrF = pOrigRoGetActivationFactory(hs, iid, f);
    if (SUCCEEDED(hrF) && f && *f && n && UsePreviewSearch() && !g_paneVtPatched &&
        _wcsicmp(n, L"Windows.ApplicationModel.Search.SearchPane") == 0 &&
        IsEqualGUID(iid, kIidPaneStatics))
        PatchSearchPaneObject(*f);
    return hrF;
}

HRESULT WINAPI Hook_RoActivateInstance(void* hs, void** inst)
{
    PCWSTR n = HStrRaw(hs);
    if (UsePreviewSearch() && IsSearchUiClass(n) && AllowSearchUiActivation(n, _ReturnAddress()))
    {
        void* af = nullptr;
        HRESULT hr = CustomSearchFactory(hs, &af);
        if (SUCCEEDED(hr) && af)
        {
            using ActInst_t = HRESULT(STDMETHODCALLTYPE*)(void*, void**);
            hr = ((ActInst_t*)(*(void***)af))[6](af, inst);  // IActivationFactory::ActivateInstance
        }
        rt::Log(L"RoActivateInstance('%s') -> custom DLL hr=0x%08X", n, hr);
        return hr;
    }
    return pOrigRoActivateInstance(hs, inst);
}

const CLSID kClsidSearchServices = {0xd3ca534d, 0x3342, 0x42b2, {0x90, 0x0b, 0x1a, 0xce, 0xaf, 0xf8, 0x5e, 0x8a}};
const CLSID kClsidGridControl = {0x71c99ab9, 0x508a, 0x4671, {0x8b, 0x67, 0x30, 0x2e, 0x09, 0x8f, 0xbf, 0xa8}};
const IID kIidClassFactory = {0x00000001, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

HRESULT CreateFromTwinUI(REFCLSID clsid, LPUNKNOWN outer, REFIID riid, LPVOID* ppv)
{
    HMODULE twinui = LoadLibraryW(L"twinui.dll");
    if (!twinui)
        return HRESULT_FROM_WIN32(GetLastError());
    using DllGetClassObject_t = HRESULT(WINAPI*)(REFCLSID, REFIID, LPVOID*);
    auto get = (DllGetClassObject_t)GetProcAddress(twinui, "DllGetClassObject");
    if (!get)
        return REGDB_E_CLASSNOTREG;
    IClassFactory* factory = nullptr;
    HRESULT hr = get(clsid, kIidClassFactory, (LPVOID*)&factory);
    if (SUCCEEDED(hr) && factory)
    {
        hr = factory->CreateInstance(outer, riid, ppv);
        factory->Release();
    }
    return hr;
}

// Leave the service slot empty until the first menu can select its backend.
bool SearchServicesMustWait()
{
    return !g_menuSearchDisabled && !g_menuSearchInitStarted &&
           (g_nativeResources || g_customSearchDll ||
            (!g_loaderFinished && !rt::GetAssets().searchDll.empty()));
}

using CoCreateInstance_t = HRESULT(WINAPI*)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID*);
CoCreateInstance_t pOrigCoCreateInstance = nullptr;

HRESULT WINAPI Hook_CoCreateInstance(REFCLSID clsid, LPUNKNOWN outer, DWORD ctx, REFIID riid,
                                     LPVOID* ppv)
{
    const bool isSearchSvc = IsEqualCLSID(clsid, kClsidSearchServices);
    const bool searchSvc =
        isSearchSvc && AllowSearchUiActivation(L"CLSID_SearchServices", _ReturnAddress());
    if (isSearchSvc && !searchSvc && SearchServicesMustWait())
    {
        // twinui preloader caches the first one it gets, stock crashes so give it nothing
        if (ppv)
            *ppv = nullptr;
        return REGDB_E_CLASSNOTREG;
    }
    if (UsePreviewSearch() && searchSvc)
    {
        using DllGetClassObject_t = HRESULT(WINAPI*)(REFCLSID, REFIID, LPVOID*);
        auto get = (DllGetClassObject_t)GetProcAddress(g_customSearchDll, "DllGetClassObject");
        IClassFactory* factory = nullptr;
        HRESULT hrc = get ? get(clsid, kIidClassFactory, (LPVOID*)&factory) : E_FAIL;
        if (SUCCEEDED(hrc) && factory)
        {
            hrc = factory->CreateInstance(outer, riid, ppv);
            factory->Release();
        }
        rt::Log(L"CoCreateInstance(CLSID_SearchServices): custom DLL hr=0x%08X", (unsigned)hrc);
        if (SUCCEEDED(hrc) && (!factory || !ppv || !*ppv))
            hrc = E_NOINTERFACE;
        if (FAILED(hrc))
        {
            if (ppv)
                *ppv = nullptr;
            if (g_searchArmed)
                g_previewServiceFailed = true;
        }
        return hrc;
    }
    HRESULT hr = pOrigCoCreateInstance(clsid, outer, ctx, riid, ppv);
    if (FAILED(hr) && IsEqualCLSID(clsid, kClsidGridControl))
    {
        hr = CreateFromTwinUI(clsid, outer, riid, ppv);
        rt::Log(L"CoCreateInstance(CLSID_GridControl): twinui fallback hr=0x%08X", (unsigned)hr);
    }
    return hr;
}

std::wstring g_searchPriRedirect;  // 9785 pri
std::wstring g_langPriRedirect;  // language pri
std::wstring g_mergePrivatePath;  // private merged resource cache
std::wstring g_nativePriRoot;
std::wstring g_nativeCache;
volatile DWORD g_winTid = 0;
volatile LONG g_winLeft = 0;
volatile DWORD g_winUntil = 0;

using CreateFileW_t = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD,
                                      HANDLE);
CreateFileW_t pOrigCreateFileW = nullptr;
using CreateFile2_t = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, DWORD, LPCREATEFILE2_EXTENDED_PARAMETERS);
using GetFileAttributesW_t = DWORD(WINAPI*)(LPCWSTR);
using GetFileAttributesExW_t = BOOL(WINAPI*)(LPCWSTR, GET_FILEEX_INFO_LEVELS, LPVOID);
using FindFirstFileExW_t = HANDLE(WINAPI*)(LPCWSTR, FINDEX_INFO_LEVELS, LPVOID, FINDEX_SEARCH_OPS, LPVOID, DWORD);
CreateFile2_t pOrigCreateFile2 = nullptr;
GetFileAttributesW_t pOrigGetFileAttributesW = nullptr;
GetFileAttributesExW_t pOrigGetFileAttributesExW = nullptr;
FindFirstFileExW_t pOrigFindFirstFileExW = nullptr;

std::wstring LowerW(const wchar_t* s, size_t n)
{
    std::wstring l(s, n);
    for (auto& c : l)
        c = (wchar_t)towlower(c);
    return l;
}

std::wstring NativeSearchPath(LPCWSTR path, DWORD access = 0, bool cacheOnly = false)
{
    if (g_searchMode != SearchMode::Native || !path)
        return {};
    // MRT's premerged map contains offsets into the original language files.
    // Give this component its own cache so MRT can merge the RT language files.
    const std::wstring lower = LowerW(path, wcslen(path));
    static const std::wstring hash = L"\\2788343120";
    const auto cache = lower.find(hash);
    if (cache != std::wstring::npos &&
        (lower.size() == cache + hash.size() || lower[cache + hash.size()] == L'\\'))
    {
        const auto suffix = lower.substr(cache + hash.size());
        if (lower.find(L"\\rescache\\_merged\\") < cache)
            return g_nativeCache + L"machine" + suffix;
        if (lower.find(L"\\pricache\\") < cache)
            return g_nativeCache + L"user" + suffix;
    }
    if (cacheOnly)
        return {};

    static const std::wstring folder = L"\\systemresources\\windows.ui.search\\pris\\";
    static const std::wstring prefix = L"windows.ui.search.";
    const auto dir = lower.find(folder);
    if (dir == std::wstring::npos || (access & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | FILE_APPEND_DATA)))
        return {};
    const std::wstring file = lower.substr(dir + folder.size());
    if (file.size() <= prefix.size() + 4 || file.compare(0, prefix.size(), prefix) != 0 ||
        file.compare(file.size() - 4, 4, L".pri") != 0)
        return {};
    const std::wstring locale = file.substr(prefix.size(), file.size() - prefix.size() - 4);
    if (locale.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789-_") != std::wstring::npos)
        return {};
    const std::wstring candidate = g_nativePriRoot + locale + L"\\Windows.UI.Search.pri";
    const DWORD attributes = pOrigGetFileAttributesW ? pOrigGetFileAttributesW(candidate.c_str())
                                                    : GetFileAttributesW(candidate.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY) ? candidate
                                                                                               : std::wstring{};
}

HANDLE WINAPI Hook_CreateFileW(LPCWSTR name, DWORD acc, DWORD share, LPSECURITY_ATTRIBUTES sa,
                               DWORD disp, DWORD flags, HANDLE tmpl)
{
    if (g_searchMode == SearchMode::Native)
    {
        const std::wstring mapped = NativeSearchPath(name, acc);
        return pOrigCreateFileW(mapped.empty() ? name : mapped.c_str(), acc, share, sa, disp, flags, tmpl);
    }
    if (g_searchMode != SearchMode::Preview && GetCurrentThreadId() != g_searchLoaderTid)
        return pOrigCreateFileW(name, acc, share, sa, disp, flags, tmpl);
    if (name && g_winTid == GetCurrentThreadId() && g_winLeft > 0 &&
        (LONG)(g_winUntil - GetTickCount()) > 0 && !g_mergePrivatePath.empty())
    {
        const std::wstring lw = LowerW(name, wcslen(name));
        if (lw.find(L"\\systemresources\\windows.ui.search\\pris\\") != std::wstring::npos)
        {
            // stock lang pri has names 9785 lacks, merge fails
            InterlockedDecrement(&g_winLeft);
            if (!g_langPriRedirect.empty())
            {
                rt::Log(L"CreateFileW language pri redirect: '%s' -> '%s'", name,
                        g_langPriRedirect.c_str());
                return pOrigCreateFileW(g_langPriRedirect.c_str(), acc, share, sa, disp, flags, tmpl);
            }
            rt::Log(L"CreateFileW language pri hidden: '%s'", name);
            SetLastError(ERROR_FILE_NOT_FOUND);
            return INVALID_HANDLE_VALUE;
        }
        if (lw.find(L"\\rescache\\_merged\\") != std::wstring::npos)
        {
            InterlockedDecrement(&g_winLeft);
            return pOrigCreateFileW(g_mergePrivatePath.c_str(), acc, share, sa, disp, flags, tmpl);
        }
        if (lw.find(L"\\pricache\\") != std::wstring::npos)
        {
            InterlockedDecrement(&g_winLeft);
            const std::wstring up = g_mergePrivatePath + L".user";
            return pOrigCreateFileW(up.c_str(), acc, share, sa, disp, flags, tmpl);
        }
    }
    if (name && !g_searchPriRedirect.empty())
    {
        const size_t n = wcslen(name);
        if (n > 4 && n < 1024)
        {
            const bool isPri = _wcsicmp(name + n - 4, L".pri") == 0;
            const std::wstring low = LowerW(name, n);
            const bool isUiSearch =
                low.find(L"\\systemresources\\windows.ui.search\\") != std::wstring::npos;
            const bool mainPri = isUiSearch && isPri && low.find(L"\\pris\\") == std::wstring::npos &&
                                 _wcsicmp(name, g_searchPriRedirect.c_str()) != 0;
            if (mainPri)
            {
                rt::Log(L"CreateFileW redirect: '%s' -> '%s' (tid %lu, menu init %ld)", name,
                        g_searchPriRedirect.c_str(), GetCurrentThreadId(), g_searchArmed);
                (g_searchArmed ? g_menuUiTid : g_charmUiTid) = GetCurrentThreadId();
                g_winTid = GetCurrentThreadId();
                InterlockedExchange(&g_winLeft, 8);
                // merge can take 400ms+ cold, outside the window it silently used the stock cache
                g_winUntil = GetTickCount() + 5000;
                return pOrigCreateFileW(g_searchPriRedirect.c_str(), acc, share, sa, disp, flags,
                                        tmpl);
            }
        }
    }
    return pOrigCreateFileW(name, acc, share, sa, disp, flags, tmpl);
}

HANDLE WINAPI Hook_CreateFile2(LPCWSTR path, DWORD access, DWORD share, DWORD disposition,
                               LPCREATEFILE2_EXTENDED_PARAMETERS options)
{
    const std::wstring mapped = NativeSearchPath(path, access);
    return pOrigCreateFile2(mapped.empty() ? path : mapped.c_str(), access, share, disposition, options);
}

DWORD WINAPI Hook_GetFileAttributesW(LPCWSTR path)
{
    const std::wstring mapped = NativeSearchPath(path);
    return pOrigGetFileAttributesW(mapped.empty() ? path : mapped.c_str());
}

BOOL WINAPI Hook_GetFileAttributesExW(LPCWSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID info)
{
    const std::wstring mapped = NativeSearchPath(path);
    return pOrigGetFileAttributesExW(mapped.empty() ? path : mapped.c_str(), level, info);
}

HANDLE WINAPI Hook_FindFirstFileExW(LPCWSTR path, FINDEX_INFO_LEVELS level, LPVOID entry,
                                    FINDEX_SEARCH_OPS search, LPVOID filter, DWORD flags)
{
    const std::wstring mapped = NativeSearchPath(path, 0, true);
    return pOrigFindFirstFileExW(mapped.empty() ? path : mapped.c_str(), level, entry, search, filter, flags);
}

void InstallSearchFileHooks()
{
    const HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
    if (!kb)
        return;
    const bool createFile = rt::Hook((void*)GetProcAddress(kb, "CreateFileW"), (void*)Hook_CreateFileW,
                                     (void**)&pOrigCreateFileW);
#ifndef RTSHELL_X86
    const auto& assets = rt::GetAssets();
    if (!createFile || assets.searchLangPriRt.empty())
        return;
    g_nativePriRoot = assets.installDir + L"\\assets\\rt\\";
    g_nativeCache = SearchTempDir() + L"native\\";
    CreateDirectoryW(g_nativeCache.c_str(), nullptr);
    const auto makeCache = [](const std::wstring& path) {
        return CreateDirectoryW(path.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
    };
    if (!makeCache(g_nativeCache + L"machine") || !makeCache(g_nativeCache + L"user"))
        return;
    rt::Hook((void*)GetProcAddress(kb, "CreateFile2"), (void*)Hook_CreateFile2, (void**)&pOrigCreateFile2);
    rt::Hook((void*)GetProcAddress(kb, "GetFileAttributesW"), (void*)Hook_GetFileAttributesW,
             (void**)&pOrigGetFileAttributesW);
    rt::Hook((void*)GetProcAddress(kb, "GetFileAttributesExW"), (void*)Hook_GetFileAttributesExW,
             (void**)&pOrigGetFileAttributesExW);
    rt::Hook((void*)GetProcAddress(kb, "FindFirstFileExW"), (void*)Hook_FindFirstFileExW,
             (void**)&pOrigFindFirstFileExW);
    g_nativeResources = true;
#else
    (void)createFile;
#endif
}

void LoadCustomSearchDll()
{
    const rt::Assets& a = rt::GetAssets();
    if (a.searchDll.empty())
    {
        g_searchWhy = L"no build 9785 Windows.UI.Search.dll in the installed assets";
        return;
    }

    // pri source: rt (default) or 9785, SearchPriSource to force
    std::wstring src = rt::RegReadString(HKEY_CURRENT_USER, rt::kRTShellKey, L"SearchPriSource");
    const bool haveRt = !a.searchPriRt.empty() || !a.searchLangPriRt.empty();
    const bool useRt = _wcsicmp(src.c_str(), L"9785") != 0 && haveRt;
    if (useRt)
    {
        g_searchPriRedirect = !a.searchPriRt.empty() ? a.searchPriRt : a.searchPri;
        g_langPriRedirect = !a.searchLangPriRt.empty() ? a.searchLangPriRt : a.searchLangPri;
    }
    else
    {
        g_searchPriRedirect = a.searchPri;
        g_langPriRedirect = a.searchLangPri;
    }
    rt::Log(L"search: .pri source = %s", useRt ? L"RT 8.1 Update 3" : L"build 9785");
    g_mergePrivatePath = SearchTempDir() + L"merged_cache.pri";
    DeleteFileW(g_mergePrivatePath.c_str());
    DeleteFileW((g_mergePrivatePath + L".user").c_str());
    rt::Log(L"search: pri='%s' lang pri='%s'", g_searchPriRedirect.c_str(),
            g_langPriRedirect.c_str());

    HMODULE h = LoadPatchedSearchDll(a.searchDll.c_str());
    if (!h)
        return;
    if (!GetProcAddress(h, "DllGetClassObject") || !GetProcAddress(h, "DllGetActivationFactory"))
    {
        g_searchWhy = L"the 9785 DLL is missing a COM or WinRT activation export";
        FreeLibrary(h);
        return;
    }
    g_customSearchDll = h;
    rt::Log(L"search: build 9785 Windows.UI.Search.dll loaded at %p", h);
    PrepopulateSearchFactories(h);
    HookTypeToSearch(h);
    HookShowAllText(h);
    HookShowAllRow(h);
}

DWORD WINAPI SearchLoadThread(LPVOID)
{
    g_searchLoaderTid = GetCurrentThreadId();
    const DWORD t0 = GetTickCount();
    LoadCustomSearchDll();
    rt::Log(L"Search: 9785 loader finished after %lu ms (%s)", GetTickCount() - t0,
            g_customSearchDll ? L"DLL loaded" : (g_searchWhy ? g_searchWhy : L"DLL unavailable"));
    g_searchLoaderTid = 0;
    g_loaderFinished = true;
    if (g_searchReady)
        SetEvent(g_searchReady);
    return 0;
}

bool g_up = false;
}

namespace rt
{
// must go in first, the preloader grabs CLSID_SearchServices within a second
void Feature_Search_EarlyHooks()
{
    static bool s_done = false;
    if (s_done)
        return;
    s_done = true;
    DWORD enabled = 1;
    g_menuSearchDisabled = rt::RegReadDword(HKEY_CURRENT_USER, rt::kRTShellKey, L"EnableSearch", &enabled) && !enabled;
    if (!g_menuSearchDisabled)
        InstallSearchFileHooks();
    if (!g_searchReady)
        g_searchReady = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (HMODULE ole = LoadLibraryW(L"ole32.dll"))
        if (void* cci = (void*)GetProcAddress(ole, "CoCreateInstance"))
            Hook(cci, (void*)Hook_CoCreateInstance, (void**)&pOrigCoCreateInstance);
    if (HMODULE cb = LoadLibraryW(L"combase.dll"))
    {
        if (void* p = (void*)GetProcAddress(cb, "RoGetActivationFactory"))
            Hook(p, (void*)Hook_RoGetActivationFactory, (void**)&pOrigRoGetActivationFactory);
        if (void* p = (void*)GetProcAddress(cb, "RoActivateInstance"))
            Hook(p, (void*)Hook_RoActivateInstance, (void**)&pOrigRoActivateInstance);
    }
    rt::Log(L"search: activation hooks in");
}

bool Feature_Search_Init()
{
    if (g_up)
        return true;

    // hooks first (fast), slow dll prep on its own thread
    Feature_Search_EarlyHooks();
    if (!g_vehHandle)
        g_vehHandle = AddVectoredExceptionHandler(1, CrashLogVeh);

    HMODULE explorer = GetModuleHandleW(nullptr);
    HookTarget(explorer, patterns::kDesktopHost_Create, (void*)Hook_DHCreate, (void**)&pOrigDHCreate);
    HookTarget(explorer, patterns::kDesktopHost_InitializeSearchPane, (void*)Hook_DHInit,
               (void**)&pOrigDHInit);
    HookTarget(explorer, patterns::kDesktopHost_AcquireSearchServices, (void*)Hook_DHAcquire,
               (void**)&pOrigDHAcquire);
    if (g_nativeResources)
    {
        const sig::Target position = {"CDesktopHost::_SetSearchPanePosition", L"explorer.exe", nullptr};
        if (!HookTarget(explorer, position, (void*)Hook_DHPosition, (void**)&pOrigDHPosition))
            pOrigDHPosition = nullptr;
    }

    g_up = true;
    if (g_menuSearchDisabled)
    {
        g_loaderFinished = true;
        if (g_searchReady)
            SetEvent(g_searchReady);
        return true;
    }
    if (g_searchReady)
        g_searchLoadThread = CreateThread(nullptr, 0, SearchLoadThread, nullptr, 0, nullptr);
    if (!g_searchLoadThread)
        SearchLoadThread(nullptr);  // no event/thread, just load it here
    return true;
}

void Feature_Search_Uninit()
{
    if (g_searchLoadThread)
    {
        WaitForSingleObject(g_searchLoadThread, kSearchReadyTimeoutMs);
        CloseHandle(g_searchLoadThread);
        g_searchLoadThread = nullptr;
    }
    g_searchMode = SearchMode::Charm;
    RemoveBoxSubclass();
    if (g_nativeKeyboardHook)
    {
        UnhookWindowsHookEx(g_nativeKeyboardHook);
        g_nativeKeyboardHook = nullptr;
    }
    if (g_getMsgHook)
    {
        UnhookWindowsHookEx(g_getMsgHook);
        g_getMsgHook = nullptr;
    }
    if (g_paneVtPatched && g_paneOrigQi)
    {
        DWORD old = 0;
        if (VirtualProtect(g_paneVtPatched, sizeof(void*), PAGE_READWRITE, &old))
        {
            g_paneVtPatched[0] = (void*)g_paneOrigQi;
            VirtualProtect(g_paneVtPatched, sizeof(void*), old, &old);
        }
    }
    if (g_vehHandle)
    {
        RemoveVectoredExceptionHandler(g_vehHandle);
        g_vehHandle = nullptr;
    }
    g_up = false;
}
}
