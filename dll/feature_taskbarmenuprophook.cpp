// rtu3 start menu tab in taskbar properties

#include "common/rt_common.h"
#include "common/rt_payload.h"

#include <commctrl.h>
#include <tlhelp32.h>
#include <intrin.h>
#include <shlwapi.h>
#include <string>
#include <vector>
#include <map>
#include <cwctype>
#pragma intrinsic(_ReturnAddress)

namespace
{
enum : UINT
{
    IDD_JUMPLISTS_PAGE = 0xCD,
    IDD_STARTMENU_PAGE = 0x536,
    IDS_SHEET_TITLE = 0x32B,
    IDS_SHEET_TITLE_RT = 0x555,
    IDC_USE_START_MENU = 0x53A,
    IDC_CUSTOMIZE = 0x532,
    IDS_CHANGESTART_TITLE = 0x53C,
    IDS_CHANGESTART_CONTENT = 0x53D,
    IDS_CHANGESTART_SIGNOUT = 0x53E,
};

HMODULE g_explorer = nullptr;
SIZE_T g_explorerSize = 0;
HMODULE g_mui = nullptr;  // rts explorer.exe.mui

bool FromExplorer(void* ra)
{
    return g_explorer && (BYTE*)ra >= (BYTE*)g_explorer &&
           (BYTE*)ra < (BYTE*)g_explorer + g_explorerSize;
}

using CreatePropertySheetPageW_t = HPROPSHEETPAGE(WINAPI*)(LPCPROPSHEETPAGEW);
using TaskDialogIndirect_t = HRESULT(WINAPI*)(const TASKDIALOGCONFIG*, int*, int*, BOOL*);
using LoadStringW_t = int(WINAPI*)(HINSTANCE, UINT, LPWSTR, int);

CreatePropertySheetPageW_t g_origCreate[4] = {};
HMODULE g_ccMod[4] = {};
int g_ccCount = 0;
TaskDialogIndirect_t g_taskDialog = nullptr;
LoadStringW_t g_origLoadStringW = nullptr;
DLGPROC g_origPageProc = nullptr;

bool ConfirmChangeStart(HWND hwnd)
{
    if (!g_taskDialog || !g_mui)
        return false;
    TASKDIALOG_BUTTON btn = {6 /*IDYES*/, MAKEINTRESOURCEW(IDS_CHANGESTART_SIGNOUT)};
    TASKDIALOGCONFIG c = {};
    c.cbSize = sizeof(c);
    c.hwndParent = hwnd;
    c.hInstance = g_mui;
    c.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    c.pszWindowTitle = MAKEINTRESOURCEW(IDS_CHANGESTART_TITLE);
    c.pszContent = MAKEINTRESOURCEW(IDS_CHANGESTART_CONTENT);
    c.cButtons = 1;
    c.pButtons = &btn;
    c.nDefaultButton = IDCANCEL;
    int pressed = 0;
    const HRESULT hr = g_taskDialog(&c, &pressed, nullptr, nullptr);
    return SUCCEEDED(hr) && pressed == 6;
}

void SignOutAndChangeStart()
{
    rt::RegWriteDword(HKEY_CURRENT_USER, rt::kStateStoreKey, L"ResetCache", 8);
    using Ord54_t = void(WINAPI*)(HWND);
    HMODULE sh = GetModuleHandleW(L"shell32.dll");
    auto f = sh ? (Ord54_t)GetProcAddress(sh, MAKEINTRESOURCEA(54)) : nullptr;
    if (f)
        f(nullptr);
}

void RtInitStartMenuControls(HWND hDlg)
{
    HWND chk = GetDlgItem(hDlg, IDC_USE_START_MENU);
    HWND cust = GetDlgItem(hDlg, IDC_CUSTOMIZE);
    const bool on = rt::IsStartMenuEnabled();
    if (chk)
    {
        EnableWindow(chk, TRUE);
        CheckDlgButton(hDlg, IDC_USE_START_MENU, on ? BST_CHECKED : BST_UNCHECKED);
    }
    if (cust)
        EnableWindow(cust, on ? TRUE : FALSE);
}

void RtApplyStartMenu(HWND hDlg)
{
    HWND chk = GetDlgItem(hDlg, IDC_USE_START_MENU);
    if (!chk || !IsWindowEnabled(chk))
        return;
    const bool cur = rt::IsStartMenuEnabled();
    const bool want = IsDlgButtonChecked(hDlg, IDC_USE_START_MENU) == BST_CHECKED;
    if (cur == want)
        return;
    if (ConfirmChangeStart(hDlg))
    {
        rt::RegWriteDword(HKEY_CURRENT_USER, rt::kAdvancedKey,
                          L"RTStartMenuNotificationDisplayCount", 3);
        rt::SetStartMenuEnabled(want);
        SignOutAndChangeStart();
    }
    else
    {
        CheckDlgButton(hDlg, IDC_USE_START_MENU, want ? BST_UNCHECKED : BST_CHECKED);
    }
}

INT_PTR CALLBACK StartMenuPageProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_NOTIFY && lParam && ((NMHDR*)lParam)->code == (UINT)PSN_APPLY)
    {
        HWND chk = GetDlgItem(hDlg, IDC_USE_START_MENU);
        const bool en = chk && IsWindowEnabled(chk);
        if (en)
            EnableWindow(chk, FALSE);  // hide it from the broken x64 apply code
        INT_PTR r = g_origPageProc(hDlg, msg, wParam, lParam);
        if (en)
        {
            EnableWindow(chk, TRUE);
            RtApplyStartMenu(hDlg);
        }
        return r;
    }
    if (msg == WM_COMMAND && LOWORD(wParam) == IDC_CUSTOMIZE)
        rt::Log(L"Start Menu page: Customize clicked (notify=%u)", HIWORD(wParam));
    INT_PTR r = g_origPageProc(hDlg, msg, wParam, lParam);
    if (msg == WM_INITDIALOG)
        RtInitStartMenuControls(hDlg);
    return r;
}

// navigation tab: start screen group grayed out + desktop at sign in forced, page found by shape
const wchar_t kNavPageProp[] = L"RTShell.NavPage";

struct PageKid
{
    HWND h;
    RECT r;  // screen coords
    DWORD type;  // BS_* or 0xFFFF
    bool isButton;
};

bool CollectKids(HWND dlg, std::vector<PageKid>* out, bool* wrongPage)
{
    struct Ctx
    {
        HWND dlg;
        std::vector<PageKid>* out;
        bool* wrong;
    } ctx = {dlg, out, wrongPage};
    EnumChildWindows(
        dlg,
        [](HWND h, LPARAM p) -> BOOL {
            Ctx* c = (Ctx*)p;
            if (GetParent(h) != c->dlg)
                return TRUE;
            wchar_t cls[48] = {};
            GetClassNameW(h, cls, ARRAYSIZE(cls));
            PageKid k = {};
            k.h = h;
            GetWindowRect(h, &k.r);
            k.type = 0xFFFF;
            if (_wcsicmp(cls, L"Button") == 0)
            {
                k.isButton = true;
                k.type = (DWORD)GetWindowLongPtrW(h, GWL_STYLE) & BS_TYPEMASK;
                if (k.type == BS_PUSHBUTTON || k.type == BS_DEFPUSHBUTTON)
                    *c->wrong = true;
            }
            else if (_wcsicmp(cls, L"ComboBox") == 0 || _wcsicmp(cls, L"ComboBoxEx32") == 0 ||
                     _wcsicmp(cls, WC_LISTVIEWW) == 0 || _wcsicmp(cls, WC_TREEVIEWW) == 0)
                *c->wrong = true;
            c->out->push_back(k);
            return TRUE;
        },
        (LPARAM)&ctx);
    return true;
}

bool IsCheckType(DWORD t)
{
    return t == BS_CHECKBOX || t == BS_AUTOCHECKBOX || t == BS_3STATE || t == BS_AUTO3STATE;
}

void LockStartScreenGroup(HWND dlg)
{
    if (!rt::IsStartMenuEnabled() || !dlg || !IsWindow(dlg))
        return;
    std::vector<PageKid> kids;
    bool wrong = false;
    CollectKids(dlg, &kids, &wrong);
    if (wrong)
        return;

    int groups = 0, checks = 0;
    const PageKid* group = nullptr;
    for (const PageKid& k : kids)
    {
        if (!k.isButton)
            continue;
        if (k.type == BS_GROUPBOX)
        {
            ++groups;
            if (!group || k.r.top > group->r.top)
                group = &k;  // lowest group = start screen
        }
        else if (IsCheckType(k.type))
            ++checks;
    }
    if (groups < 2 || checks < 5 || !group)
        return;

    const PageKid* first = nullptr;
    int locked = 0;
    for (const PageKid& k : kids)
    {
        if (k.h == group->h)
            continue;
        const POINT c = {(k.r.left + k.r.right) / 2, (k.r.top + k.r.bottom) / 2};
        if (!PtInRect(&group->r, c))
            continue;
        if (k.isButton && IsCheckType(k.type) &&
            (!first || k.r.top < first->r.top ||
             (k.r.top == first->r.top && k.r.left < first->r.left)))
            first = &k;
        EnableWindow(k.h, FALSE);
        ++locked;
    }
    if (first)
        SendMessageW(first->h, BM_SETCHECK, BST_CHECKED, 0);
    EnableWindow(group->h, FALSE);
    rt::EnforceDesktopAtLogon();
    SetPropW(dlg, kNavPageProp, (HANDLE)1);
    static volatile LONG s_logged = 0;
    if (InterlockedIncrement(&s_logged) <= 6)
        rt::Log(L"Navigation page: Start screen group locked (%d controls, first check id=%d)", locked,
                first ? GetDlgCtrlID(first->h) : 0);
}

// every page explorer creates goes thru these slot procs so we can catch navigation
constexpr int kPageSlots = 8;
DLGPROC g_slotProc[kPageSlots] = {};
int g_slotNext = 0;

template <int N>
INT_PTR CALLBACK SlotPageProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    const INT_PTR r = g_slotProc[N] ? g_slotProc[N](hDlg, msg, wParam, lParam) : 0;
    if (msg == WM_INITDIALOG)
        LockStartScreenGroup(hDlg);
    else if (msg == WM_NOTIFY && lParam)
    {
        const UINT code = ((NMHDR*)lParam)->code;
        if (code == (UINT)PSN_SETACTIVE)
            LockStartScreenGroup(hDlg);
        else if (code == (UINT)PSN_APPLY && GetPropW(hDlg, kNavPageProp))
            rt::EnforceDesktopAtLogon();
    }
    return r;
}
const DLGPROC kSlotProcs[kPageSlots] = {
    SlotPageProc<0>, SlotPageProc<1>, SlotPageProc<2>, SlotPageProc<3>,
    SlotPageProc<4>, SlotPageProc<5>, SlotPageProc<6>, SlotPageProc<7>};

HPROPSHEETPAGE WrapOtherPage(CreatePropertySheetPageW_t orig, LPCPROPSHEETPAGEW psp)
{
    if (!rt::IsStartMenuEnabled() || !psp->pfnDlgProc || (psp->dwFlags & PSP_DLGINDIRECT) ||
        psp->pszTemplate == MAKEINTRESOURCEW(IDD_JUMPLISTS_PAGE))
        return orig(psp);
    BYTE buf[sizeof(PROPSHEETPAGEW) + 64] = {};
    const DWORD cb = psp->dwSize <= sizeof(buf) ? psp->dwSize : (DWORD)sizeof(buf);
    memcpy(buf, psp, cb);
    auto* np = (PROPSHEETPAGEW*)buf;
    const int slot = g_slotNext++ % kPageSlots;
    g_slotProc[slot] = psp->pfnDlgProc;
    np->pfnDlgProc = kSlotProcs[slot];
    return orig(np);
}

HPROPSHEETPAGE HandleCreatePage(int idx, LPCPROPSHEETPAGEW psp, void* ra)
{
    CreatePropertySheetPageW_t orig = g_origCreate[idx];
    if (!psp || !FromExplorer(ra))
        return orig(psp);
    if (!g_mui || (psp->dwFlags & PSP_DLGINDIRECT) ||
        psp->pszTemplate != MAKEINTRESOURCEW(IDD_JUMPLISTS_PAGE))
        return WrapOtherPage(orig, psp);

    HRSRC rs = FindResourceW(g_mui, MAKEINTRESOURCEW(IDD_STARTMENU_PAGE), RT_DIALOG);
    HGLOBAL hg = rs ? LoadResource(g_mui, rs) : nullptr;
    void* tmpl = hg ? LockResource(hg) : nullptr;
    if (!tmpl)
        return orig(psp);

    BYTE buf[sizeof(PROPSHEETPAGEW) + 64] = {};
    DWORD cb = psp->dwSize <= sizeof(buf) ? psp->dwSize : (DWORD)sizeof(buf);
    memcpy(buf, psp, cb);
    auto* np = (PROPSHEETPAGEW*)buf;
    np->dwFlags |= PSP_DLGINDIRECT;
    np->pResource = (LPCDLGTEMPLATEW)tmpl;
    if (np->pfnDlgProc && np->pfnDlgProc != StartMenuPageProc)
    {
        g_origPageProc = np->pfnDlgProc;
        np->pfnDlgProc = StartMenuPageProc;
    }
    rt::Log(L"Jump Lists page -> RT Start Menu page 0x536");
    return orig(np);
}

template <int N>
HPROPSHEETPAGE WINAPI Hook_CreatePage(LPCPROPSHEETPAGEW psp)
{
    return HandleCreatePage(N, psp, _ReturnAddress());
}
void* const kCreateHooks[4] = {(void*)Hook_CreatePage<0>, (void*)Hook_CreatePage<1>,
                               (void*)Hook_CreatePage<2>, (void*)Hook_CreatePage<3>};

// customize... templates are gone from x64 mui, feed rts to the Indirect api
void CustomizeLabels_Begin();
void CustomizeLabels_End();
void CustomizeLabels_Attach(HWND dlg);

using DialogBoxParamW_t = INT_PTR(WINAPI*)(HINSTANCE, LPCWSTR, HWND, DLGPROC, LPARAM);
using CreateDialogParamW_t = HWND(WINAPI*)(HINSTANCE, LPCWSTR, HWND, DLGPROC, LPARAM);
DialogBoxParamW_t g_origDialogBoxParamW = nullptr;
CreateDialogParamW_t g_origCreateDialogParamW = nullptr;

LPCDLGTEMPLATEW RtTemplateFor(HINSTANCE h, LPCWSTR tmpl)
{
    if (!g_mui || h != g_explorer || !tmpl)
        return nullptr;
    if (FindResourceW(h, tmpl, RT_DIALOG))
        return nullptr;  // explorer still has it
    HRSRC rs = FindResourceW(g_mui, tmpl, RT_DIALOG);
    HGLOBAL hg = rs ? LoadResource(g_mui, rs) : nullptr;
    return hg ? (LPCDLGTEMPLATEW)LockResource(hg) : nullptr;
}

INT_PTR WINAPI Hook_DialogBoxParamW(HINSTANCE h, LPCWSTR tmpl, HWND parent, DLGPROC proc, LPARAM lp)
{
    if (LPCDLGTEMPLATEW t = RtTemplateFor(h, tmpl))
    {
        rt::Log(L"DialogBoxParamW: dialog %p missing in x64 mui -> RT template", tmpl);
        CustomizeLabels_Begin();
        const INT_PTR r = DialogBoxIndirectParamW(h, t, parent, proc, lp);
        CustomizeLabels_End();
        return r;
    }
    return g_origDialogBoxParamW(h, tmpl, parent, proc, lp);
}

HWND WINAPI Hook_CreateDialogParamW(HINSTANCE h, LPCWSTR tmpl, HWND parent, DLGPROC proc, LPARAM lp)
{
    if (LPCDLGTEMPLATEW t = RtTemplateFor(h, tmpl))
    {
        rt::Log(L"CreateDialogParamW: dialog %p missing in x64 mui -> RT template", tmpl);
        HWND dlg = CreateDialogIndirectParamW(h, t, parent, proc, lp);
        if (dlg)
            CustomizeLabels_Attach(dlg);
        return dlg;
    }
    return g_origCreateDialogParamW(h, tmpl, parent, proc, lp);
}

int WINAPI Hook_LoadStringW(HINSTANCE h, UINT id, LPWSTR buf, int cch)
{
    if (const int n = rt::RtShell32String(h, id, buf, cch))
        return n;
    if (h == g_explorer && id == IDS_SHEET_TITLE && g_mui && buf && cch > 0)
    {
        const int n = g_origLoadStringW(g_mui, IDS_SHEET_TITLE_RT, buf, cch);
        if (n > 0)
            return n;
    }
    return g_origLoadStringW(h, id, buf, cch);
}

// customize tree strings x64 dropped, from rts mui
HMODULE g_shell32Mui = nullptr;

bool ParseIndirect(PCWSTR src, std::wstring* module, int* id)
{
    if (!src || src[0] != L'@')
        return false;
    const wchar_t* comma = wcsrchr(src, L',');
    if (!comma || comma[1] != L'-')
        return false;
    module->assign(src + 1, comma - (src + 1));
    for (wchar_t& c : *module)
        c = (wchar_t)towlower(c);
    *id = _wtoi(comma + 2);
    return *id > 0;
}

bool EndsWith(const std::wstring& s, const wchar_t* tail)
{
    const size_t n = wcslen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

// true: rt mui wins, false: fallback only
bool ResolveRtIndirect(PCWSTR src, PWSTR out, UINT cchOut, bool before)
{
    std::wstring mod;
    int id = 0;
    if (!out || !cchOut || !g_origLoadStringW || !ParseIndirect(src, &mod, &id))
        return false;
    // 30460..30720 always from rt (x64 might reuse ids), the rest only as fallback
    const bool shell32 = EndsWith(mod, L"shell32.dll");
    const bool startMenuId = id >= 30460 && id <= 30720;
    HMODULE res = nullptr;
    if (before && EndsWith(mod, L"explorer.exe"))
        res = g_mui;
    else if (shell32 && (before == startMenuId))
        res = g_shell32Mui;
    return res && g_origLoadStringW(res, (UINT)id, out, (int)cchOut) > 0;
}

volatile LONG g_strLog = 0;
void LogIndirect(const wchar_t* api, PCWSTR src, const wchar_t* how)
{
    if (src && wcsstr(src, L",-") && InterlockedIncrement(&g_strLog) <= 40)
        rt::Log(L"Customize strings: %s('%s') -> %s", api, src, how);
}

// same api in shlwapi and shcore (different code on 8.1), hook both
using SHLoadIndirectString_t = HRESULT(WINAPI*)(PCWSTR, PWSTR, UINT, void**);
SHLoadIndirectString_t g_origLIS[2] = {};
template <int N>
HRESULT WINAPI Hook_SHLoadIndirectString(PCWSTR src, PWSTR out, UINT cchOut, void** reserved)
{
    if (ResolveRtIndirect(src, out, cchOut, true))
    {
        LogIndirect(L"SHLoadIndirectString", src, L"RT");
        return S_OK;
    }
    const HRESULT hr = g_origLIS[N](src, out, cchOut, reserved);
    if (FAILED(hr) && ResolveRtIndirect(src, out, cchOut, false))
    {
        LogIndirect(L"SHLoadIndirectString", src, L"RT (fallback)");
        return S_OK;
    }
    LogIndirect(L"SHLoadIndirectString", src, SUCCEEDED(hr) ? L"system" : L"FAILED");
    return hr;
}

using SHLoadRegUIStringW_t = HRESULT(WINAPI*)(HKEY, LPCWSTR, LPWSTR, UINT);
SHLoadRegUIStringW_t g_origLRUS[2] = {};
template <int N>
HRESULT WINAPI Hook_SHLoadRegUIStringW(HKEY key, LPCWSTR value, LPWSTR out, UINT cchOut)
{
    wchar_t raw[512] = {};
    DWORD cb = sizeof(raw) - sizeof(wchar_t), type = 0;
    const bool haveRaw = out && cchOut &&
                         RegQueryValueExW(key, value, nullptr, &type, (BYTE*)raw, &cb) == ERROR_SUCCESS &&
                         (type == REG_SZ || type == REG_EXPAND_SZ);
    if (haveRaw && ResolveRtIndirect(raw, out, cchOut, true))
    {
        LogIndirect(L"SHLoadRegUIStringW", raw, L"RT");
        return S_OK;
    }
    const HRESULT hr = g_origLRUS[N](key, value, out, cchOut);
    if (haveRaw && (FAILED(hr) || (out && out[0] == L'@')) && ResolveRtIndirect(raw, out, cchOut, false))
    {
        LogIndirect(L"SHLoadRegUIStringW", raw, L"RT (fallback)");
        return S_OK;
    }
    if (haveRaw)
        LogIndirect(L"SHLoadRegUIStringW", raw, SUCCEEDED(hr) ? L"system" : L"FAILED");
    return hr;
}

void HookStringApis(HMODULE shl, HMODULE shc)
{
    // one may forward to the other, hook each real impl once
    void* lis[2] = {shl ? (void*)GetProcAddress(shl, "SHLoadIndirectString") : nullptr,
                    shc ? (void*)GetProcAddress(shc, "SHLoadIndirectString") : nullptr};
    void* lrus[2] = {nullptr, shc ? (void*)GetProcAddress(shc, "SHLoadRegUIStringW") : nullptr};
    if (shl)
    {
        lrus[0] = (void*)GetProcAddress(shl, "SHLoadRegUIStringW");
        if (!lrus[0])
            lrus[0] = (void*)GetProcAddress(shl, MAKEINTRESOURCEA(439));  // by ordinal
    }
    if (lis[0])
        rt::Hook(lis[0], (void*)Hook_SHLoadIndirectString<0>, (void**)&g_origLIS[0]);
    if (lis[1] && lis[1] != lis[0])
        rt::Hook(lis[1], (void*)Hook_SHLoadIndirectString<1>, (void**)&g_origLIS[1]);
    if (lrus[0])
        rt::Hook(lrus[0], (void*)Hook_SHLoadRegUIStringW<0>, (void**)&g_origLRUS[0]);
    if (lrus[1] && lrus[1] != lrus[0])
        rt::Hook(lrus[1], (void*)Hook_SHLoadRegUIStringW<1>, (void**)&g_origLRUS[1]);
    rt::Log(L"Customize strings: hooked SHLoadIndirectString %p/%p, SHLoadRegUIStringW %p/%p", lis[0],
            lis[1] != lis[0] ? lis[1] : nullptr, lrus[0], lrus[1] != lrus[0] ? lrus[1] : nullptr);
}

using RegLoadMUIStringW_t = LSTATUS(WINAPI*)(HKEY, LPCWSTR, LPWSTR, DWORD, LPDWORD, DWORD, LPCWSTR);
RegLoadMUIStringW_t g_origRegLoadMUIStringW = nullptr;
LSTATUS WINAPI Hook_RegLoadMUIStringW(HKEY key, LPCWSTR value, LPWSTR out, DWORD cbOut,
                                      LPDWORD pcbData, DWORD flags, LPCWSTR dir)
{
    wchar_t raw[512] = {};
    bool haveRaw = false;
    if (out && cbOut >= sizeof(wchar_t))
    {
        DWORD cb = sizeof(raw) - sizeof(wchar_t), type = 0;
        haveRaw = RegQueryValueExW(key, value, nullptr, &type, (BYTE*)raw, &cb) == ERROR_SUCCESS &&
                  (type == REG_SZ || type == REG_EXPAND_SZ);
    }
    const UINT cch = cbOut / sizeof(wchar_t);
    auto ok = [&]() {
        if (pcbData)
            *pcbData = (DWORD)((wcslen(out) + 1) * sizeof(wchar_t));
        return (LSTATUS)ERROR_SUCCESS;
    };
    if (haveRaw && ResolveRtIndirect(raw, out, cch, true))
        return ok();
    const LSTATUS st = g_origRegLoadMUIStringW(key, value, out, cbOut, pcbData, flags, dir);
    if (st != ERROR_SUCCESS && haveRaw && ResolveRtIndirect(raw, out, cch, false))
        return ok();
    return st;
}

// anything still showing a raw key name gets rts label
HMODULE g_twinuiMuiTab = nullptr;  // rts twinui.dll.mui

// StartPanel on rtu3: key -> Text
struct RtTreeText
{
    const wchar_t* path;
    const wchar_t* text;
};
const RtTreeText kRtTreeText[] = {
    {L"EnableDragDrop", L"@shell32.dll,-30475"},
    {L"HoverOpen", L"@shell32.dll,-30712"},
    {L"PinnedItems", L"@shell32.dll,-30608"},
    {L"PinnedItems\\ControlPanel", L"@shell32.dll,-30609"},
    {L"PinnedItems\\DefaultPrograms", L"@shell32.dll,-30610"},
    {L"PinnedItems\\Devices", L"@shell32.dll,-30611"},
    {L"PinnedItems\\Documents", L"@shell32.dll,-30612"},
    {L"PinnedItems\\Downloads", L"@shell32.dll,-30613"},
    {L"PinnedItems\\Help", L"@shell32.dll,-30614"},
    {L"PinnedItems\\Homegroup", L"@shell32.dll,-30615"},
    {L"PinnedItems\\Music", L"@shell32.dll,-30616"},
    {L"PinnedItems\\Network", L"@shell32.dll,-30617"},
    {L"PinnedItems\\PCSettings", L"@shell32.dll,-30618"},
    {L"PinnedItems\\Personal", L"@shell32.dll,-30619"},
    {L"PinnedItems\\Pictures", L"@shell32.dll,-30620"},
    {L"PinnedItems\\ThisPC", L"@shell32.dll,-30621"},
    {L"PinnedItems\\Videos", L"@shell32.dll,-30622"},
};

std::wstring JoinPath(const std::vector<std::wstring>& path)
{
    std::wstring j;
    for (const std::wstring& s : path)
        j += (j.empty() ? L"" : L"\\") + s;
    return j;
}

const wchar_t* RtTextFor(const std::wstring& joined)
{
    for (const RtTreeText& t : kRtTreeText)
        if (_wcsicmp(t.path, joined.c_str()) == 0)
            return t.text;
    return nullptr;
}

int LoadStr(HMODULE m, UINT id, wchar_t* buf, int cch)
{
    return g_origLoadStringW ? g_origLoadStringW(m, id, buf, cch) : ::LoadStringW(m, id, buf, cch);
}

// @module,-id -> label, rts mui of that module first then system
bool ResolveLabelValue(const std::wstring& raw, std::wstring* out, const wchar_t** how)
{
    if (raw.empty())
        return false;
    if (raw[0] != L'@')
    {
        *out = raw;
        *how = L"plain text";
        return true;
    }
    wchar_t buf[512] = {};
    std::wstring mod;
    int id = 0;
    if (ParseIndirect(raw.c_str(), &mod, &id))
    {
        HMODULE mui = nullptr;
        if (EndsWith(mod, L"shell32.dll"))
            mui = g_shell32Mui;
        else if (EndsWith(mod, L"explorer.exe"))
            mui = g_mui;
        else if (EndsWith(mod, L"twinui.dll"))
            mui = g_twinuiMuiTab;
        if (mui && LoadStr(mui, (UINT)id, buf, ARRAYSIZE(buf)) > 0)
        {
            *out = buf;
            *how = L"RT mui";
            return true;
        }
    }
    buf[0] = 0;
    if (SUCCEEDED(SHLoadIndirectString(raw.c_str(), buf, ARRAYSIZE(buf), nullptr)) && buf[0] &&
        buf[0] != L'@')
    {
        *out = buf;
        *how = L"system";
        return true;
    }
    return false;
}

const wchar_t kExplorerKey[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer";

HKEY OpenUnder(HKEY root, const std::wstring& base, const std::vector<std::wstring>& path)
{
    std::wstring p = base;
    for (const std::wstring& s : path)
        p += L"\\" + s;
    HKEY k = nullptr;
    return RegOpenKeyExW(root, p.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &k) == ERROR_SUCCESS ? k
                                                                                             : nullptr;
}

HKEY FindItemKey(const std::vector<std::wstring>& path)
{
    const std::wstring base = std::wstring(kExplorerKey) + L"\\StartMenu\\StartPanel";
    if (HKEY k = OpenUnder(HKEY_LOCAL_MACHINE, base, path))
        return k;
    return OpenUnder(HKEY_CURRENT_USER, base, path);
}

std::wstring ReadTextValue(HKEY k)
{
    wchar_t buf[512] = {};
    DWORD cb = sizeof(buf) - sizeof(wchar_t), type = 0;
    if (RegQueryValueExW(k, L"Text", nullptr, &type, (BYTE*)buf, &cb) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ))
        return buf;
    return L"";
}

volatile LONG g_labelLog = 0;

bool LabelFor(const std::vector<std::wstring>& path, std::wstring* label)
{
    const std::wstring joined = JoinPath(path);
    const wchar_t* rtText = RtTextFor(joined);
    std::wstring text;
    const wchar_t* textFrom = L"registry";
    if (HKEY k = FindItemKey(path))
    {
        text = ReadTextValue(k);
        RegCloseKey(k);
    }
    else if (!rtText)
        return false;  // not ours
    if (text.empty() && rtText)
    {
        text = rtText;  // this pc doesnt have it, use rts
        textFrom = L"RT table";
    }

    const wchar_t* how = nullptr;
    const bool ok = ResolveLabelValue(text, label, &how) && _wcsicmp(label->c_str(), path.back().c_str()) != 0;
    if (InterlockedIncrement(&g_labelLog) <= 60)
        rt::Log(L"Customize tree: %s Text='%s' (%s) -> '%s' (%s)", joined.c_str(), text.c_str(), textFrom,
                ok ? label->c_str() : L"", ok ? how : L"UNRESOLVED - is the RT shell32.dll.mui installed?");
    return ok;
}

std::wstring TreeItemText(HWND tv, HTREEITEM it)
{
    wchar_t buf[512] = {};
    TVITEMW ti = {};
    ti.mask = TVIF_TEXT | TVIF_HANDLE;
    ti.hItem = it;
    ti.pszText = buf;
    ti.cchTextMax = ARRAYSIZE(buf);
    TreeView_GetItem(tv, &ti);
    return buf;
}

struct FixedItem
{
    std::wstring raw;
    std::wstring label;
};
std::map<HTREEITEM, FixedItem> g_fixedItems;

void FixTreeLevel(HWND tv, HTREEITEM first, std::vector<std::wstring>& path, int* renamed)
{
    for (HTREEITEM it = first; it; it = TreeView_GetNextSibling(tv, it))
    {
        const std::wstring cur = TreeItemText(tv, it);
        auto f = g_fixedItems.find(it);
        const bool done = f != g_fixedItems.end() && f->second.label == cur;
        path.push_back(done ? f->second.raw : cur);
        std::wstring label;
        if (!done && !cur.empty() && LabelFor(path, &label) && label != cur)
        {
            TVITEMW ti = {};
            ti.mask = TVIF_TEXT | TVIF_HANDLE;
            ti.hItem = it;
            ti.pszText = const_cast<wchar_t*>(label.c_str());
            if (TreeView_SetItem(tv, &ti))
            {
                g_fixedItems[it] = {cur, label};
                ++*renamed;
            }
        }
        FixTreeLevel(tv, TreeView_GetChild(tv, it), path, renamed);
        path.pop_back();
    }
}

void FixCustomizeTree(HWND dlg)
{
    if (!dlg || !IsWindow(dlg))
        return;
    std::vector<HWND> trees;
    EnumChildWindows(
        dlg,
        [](HWND h, LPARAM p) -> BOOL {
            wchar_t cls[32] = {};
            GetClassNameW(h, cls, ARRAYSIZE(cls));
            if (_wcsicmp(cls, WC_TREEVIEWW) == 0)
                ((std::vector<HWND>*)p)->push_back(h);
            return TRUE;
        },
        (LPARAM)&trees);
    for (HWND tv : trees)
    {
        int renamed = 0;
        std::vector<std::wstring> path;
        FixTreeLevel(tv, TreeView_GetRoot(tv), path, &renamed);
        if (renamed)
            rt::Log(L"Customize tree: %d labels fixed", renamed);
    }
}

// tree may get filled during or right after WM_INITDIALOG so fix now + a few more times
const UINT_PTR kFixTimerId = 0x52545348;  // 'RTSH'
const wchar_t kFixPassProp[] = L"RTShell.CustomizeFixPass";

VOID CALLBACK FixTimerProc(HWND dlg, UINT, UINT_PTR id, DWORD)
{
    FixCustomizeTree(dlg);
    const UINT_PTR pass = (UINT_PTR)GetPropW(dlg, kFixPassProp) + 1;
    if (pass >= 4)
    {
        KillTimer(dlg, id);
        RemovePropW(dlg, kFixPassProp);
    }
    else
        SetPropW(dlg, kFixPassProp, (HANDLE)pass);
}

void CustomizeLabels_Attach(HWND dlg)
{
    FixCustomizeTree(dlg);
    SetPropW(dlg, kFixPassProp, (HANDLE)0);
    SetTimer(dlg, kFixTimerId, 150, FixTimerProc);
}

// watch the modal dialogs messages to catch init and a rebuilt tree (use default settings)
HHOOK g_custHook = nullptr;
HWND g_custDlg = nullptr;
int g_custDepth = 0;

LRESULT CALLBACK CustomizeRetProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION && lParam)
    {
        const CWPRETSTRUCT* m = (const CWPRETSTRUCT*)lParam;
        if (m->message == WM_INITDIALOG && !g_custDlg)
        {
            g_custDlg = m->hwnd;
            g_fixedItems.clear();
            CustomizeLabels_Attach(m->hwnd);
        }
        else if (m->message == WM_COMMAND && m->hwnd == g_custDlg)
        {
            static volatile LONG s_cmdLog = 0;
            if (InterlockedIncrement(&s_cmdLog) <= 40)
                rt::Log(L"Customize dialog: WM_COMMAND id=%u notify=%u", (unsigned)LOWORD(m->wParam),
                        (unsigned)HIWORD(m->wParam));
            FixCustomizeTree(g_custDlg);
            DWORD a = 0xFFFFFFFF, d = 0xFFFFFFFF;
            rt::RegReadDword(HKEY_CURRENT_USER, rt::kAdvancedKey, L"Start_AutoCascade", &a);
            rt::RegReadDword(HKEY_CURRENT_USER, rt::kAdvancedKey, L"Start_EnableDragDrop", &d);
            rt::Log(L"Customize dialog: after WM_COMMAND registry has Start_AutoCascade=%lu "
                    L"Start_EnableDragDrop=%lu (4294967295 = absent)",
                    (unsigned long)a, (unsigned long)d);
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

void CustomizeLabels_Begin()
{
    if (g_custDepth++ == 0)
    {
        g_custDlg = nullptr;
        g_custHook =
            SetWindowsHookExW(WH_CALLWNDPROCRET, CustomizeRetProc, nullptr, GetCurrentThreadId());
    }
}

void CustomizeLabels_End()
{
    if (g_custDepth > 0 && --g_custDepth == 0)
    {
        if (g_custHook)
            UnhookWindowsHookEx(g_custHook);
        g_custHook = nullptr;
        g_custDlg = nullptr;
        g_fixedItems.clear();
    }
}

bool HookComctl(HMODULE m)
{
    for (int i = 0; i < g_ccCount; ++i)
        if (g_ccMod[i] == m)
            return false;
    if (g_ccCount >= 4)
        return false;
    void* create = (void*)GetProcAddress(m, "CreatePropertySheetPageW");
    if (!create)
        return false;
    if (!rt::Hook(create, kCreateHooks[g_ccCount], (void**)&g_origCreate[g_ccCount]))
        return false;
    if (!g_taskDialog)
        g_taskDialog = (TaskDialogIndirect_t)GetProcAddress(m, "TaskDialogIndirect");
    g_ccMod[g_ccCount++] = m;
    rt::Log(L"Hooked CreatePropertySheetPageW in comctl32 %p", m);
    return true;
}

void HookLoadedComctls()
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE)
        return;
    MODULEENTRY32W me = {sizeof(me)};
    for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me))
        if (lstrcmpiW(me.szModule, L"comctl32.dll") == 0)
            HookComctl(me.hModule);
    CloseHandle(snap);
}

bool g_up = false;
}

namespace rt
{
// whatever api the tree uses it ends up as LoadStringW(shell32, id) so answer those from rt
int RtShell32String(HINSTANCE inst, UINT id, LPWSTR buf, int cch)
{
    if (!g_shell32Mui || !buf || cch <= 0 || id < 30460 || id > 30720 || !inst)
        return 0;
    static HMODULE s_shell32 = nullptr;
    if (!s_shell32)
        s_shell32 = GetModuleHandleW(L"shell32.dll");
    auto load = [&](HINSTANCE m) {
        return g_origLoadStringW ? g_origLoadStringW(m, id, buf, cch) : ::LoadStringW(m, id, buf, cch);
    };
    if (inst != s_shell32)
    {
        // SHLoadIndirectString maps shell32 as a datafile, keep its answer if it has one
        if (!((ULONG_PTR)inst & 3))
            return 0;
        const int own = load(inst);
        if (own > 0)
            return own;
    }
    const int n = load(g_shell32Mui);
    static volatile LONG s_logged = 0;
    if (InterlockedIncrement(&s_logged) <= 20)
        rt::Log(L"Customize strings: shell32 #%u -> %s", id, n > 0 ? buf : L"(not in RT mui)");
    return n > 0 ? n : 0;
}

void TaskbarTab_OnModule(HMODULE module, const wchar_t* leaf)
{
    // comctl32 shows up as just comctl32.dll
    if (_wcsicmp(leaf, L"comctl32.dll") == 0)
        HookComctl(module);
}

bool Feature_TaskbarTab_Init()
{
    if (g_up)
        return true;

    g_explorer = GetModuleHandleW(nullptr);
    auto nt = (PIMAGE_NT_HEADERS)((BYTE*)g_explorer + ((PIMAGE_DOS_HEADER)g_explorer)->e_lfanew);
    g_explorerSize = nt->OptionalHeader.SizeOfImage;

    const std::wstring& mui = GetAssets().explorerMui;
    if (!mui.empty())
        g_mui = LoadLibraryExW(mui.c_str(), nullptr,
                               LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!g_mui)
        Log(L"RT explorer.exe.mui not available; Start Menu tab stays as Jump Lists");
    else if (!FindResourceW(g_mui, MAKEINTRESOURCEW(IDD_STARTMENU_PAGE), RT_DIALOG))
        Log(L"RT mui present but dialog 0x536 missing");

    HookLoadedComctls();
    EnforceDesktopAtLogon();  // menu on = sign in goes to desktop

    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    void* loadStr = user32 ? (void*)GetProcAddress(user32, "LoadStringW") : nullptr;
    if (loadStr)
        Hook(loadStr, (void*)Hook_LoadStringW, (void**)&g_origLoadStringW);
    if (void* p = user32 ? (void*)GetProcAddress(user32, "DialogBoxParamW") : nullptr)
        Hook(p, (void*)Hook_DialogBoxParamW, (void**)&g_origDialogBoxParamW);
    if (void* p = user32 ? (void*)GetProcAddress(user32, "CreateDialogParamW") : nullptr)
        Hook(p, (void*)Hook_CreateDialogParamW, (void**)&g_origCreateDialogParamW);
    const std::wstring& shellMui = GetAssets().shell32Mui;
    if (!shellMui.empty())
        g_shell32Mui = LoadLibraryExW(shellMui.c_str(), nullptr,
                                      LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    const std::wstring& twMui = GetAssets().twinuiMui;
    if (!twMui.empty())
        g_twinuiMuiTab = LoadLibraryExW(twMui.c_str(), nullptr,
                                        LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    Log(L"Customize strings: RT explorer.exe.mui %s, RT shell32.dll.mui %s", g_mui ? L"loaded" : L"missing",
        g_shell32Mui ? L"loaded" : L"missing");
    if (g_mui || g_shell32Mui)
    {
        HookStringApis(LoadLibraryW(L"shlwapi.dll"), LoadLibraryW(L"shcore.dll"));
        if (HMODULE kb = GetModuleHandleW(L"kernelbase.dll"))
            if (void* p = (void*)GetProcAddress(kb, "RegLoadMUIStringW"))
                Hook(p, (void*)Hook_RegLoadMUIStringW, (void**)&g_origRegLoadMUIStringW);
    }

    g_up = true;
    return true;
}

void Feature_TaskbarTab_Uninit()
{
    if (g_twinuiMuiTab)
    {
        FreeLibrary(g_twinuiMuiTab);
        g_twinuiMuiTab = nullptr;
    }
    if (g_mui)
    {
        FreeLibrary(g_mui);
        g_mui = nullptr;
    }
    g_up = false;
}
}
