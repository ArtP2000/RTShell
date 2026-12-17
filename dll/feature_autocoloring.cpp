// automatic coloring feature for rtshell based on a re of winaero colorsync
// but the color itself is more exact in its calculations to real RTu3 now...

#include "common/rt_common.h"
#include "common/rt_payload.h"

#include <dwmapi.h>
#include <shlwapi.h>  
#include <string>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shlwapi.lib")

namespace
{
const DWORD kStartColors[] = {
    0xFF061111, 0xFF1F2627, 0xFF353D3E, 0xFF4B5354, 0xFF636A6B, 0xFF7C8485, 0xFF0B1011, 0xFF1F2223,
    0xFF323536, 0xFF454A4B, 0xFF5B6162, 0xFF727878, 0xFF000000, 0xFF1C1C1C, 0xFF252525, 0xFF3B3B3B,
    0xFF515151, 0xFF6B6B6B, 0xFF6A6968, 0xFF1B1A18, 0xFF363432, 0xFF464342, 0xFF575451, 0xFF696663,
    0xFF7B7875, 0xFF0E0E0C, 0xFF1E1E1E, 0xFF322F2E, 0xFF434241, 0xFF565554, 0xFF6B6B6B, 0xFF000000,
    0xFF1C1C1C, 0xFF252525, 0xFF3B3B3B, 0xFF515151, 0xFF6A6968, 0xFFD17570, 0xFF6F0013, 0xFF8C0018,
    0xFFAC001E, 0xFFCE0024, 0xFFF00024, 0xFFFF2D37, 0xFF55001E, 0xFF710024, 0xFF8E0032, 0xFFAC2B3E,
    0xFFCD474A, 0xFFEB6461, 0xFF44001D, 0xFF5E1128, 0xFF792B38, 0xFF974448, 0xFFB55E59, 0xFFD17570,
    0xFFAC644F, 0xFF4F0006, 0xFF6C0003, 0xFF8C0000, 0xFFAC0000, 0xFFCC0000, 0xFFEE0000, 0xFF370003,
    0xFF510000, 0xFF6F0000, 0xFF8A1302, 0xFFA9331B, 0xFFC84F31, 0xFF280002, 0xFF400200, 0xFF591B0B,
    0xFF733320, 0xFF8E4A37, 0xFFAC644F, 0xFFC58065, 0xFF660002, 0xFF860000, 0xFFA40000, 0xFFC60000,
    0xFFE61D00, 0xFFFF4609, 0xFF510000, 0xFF6C0000, 0xFF881700, 0xFFA83711, 0xFFC65028, 0xFFE46A41,
    0xFF3C0600, 0xFF561F0A, 0xFF713420, 0xFF8B4B36, 0xFFA8664D, 0xFFC58065, 0xFFD99D7D, 0xFF750000,
    0xFF930000, 0xFFB32800, 0xFFD24400, 0xFFF26100, 0xFFFF7C1C, 0xFF601300, 0xFF7B2C00, 0xFF984412,
    0xFFB6602C, 0xFFD27842, 0xFFF2915B, 0xFF4F2306, 0xFF69391F, 0xFF855134, 0xFF9F694D, 0xFFBC8263,
    0xFFD99D7D, 0xFFCEA36C, 0xFF713300, 0xFF8E4A00, 0xFFAC6300, 0xFFCC8000, 0xFFEC9900, 0xFFFFB417,
    0xFF4D2600, 0xFF683C00, 0xFF845300, 0xFF9F6B13, 0xFFBD842F, 0xFFDAA049, 0xFF462800, 0xFF60400B,
    0xFF7A5723, 0xFF956F3C, 0xFFB18952, 0xFFCEA36C, 0xFFC7A669, 0xFF663E00, 0xFF825400, 0xFF9F6B00,
    0xFFBD8500, 0xFFDDA000, 0xFFFFBF00, 0xFF442800, 0xFF604100, 0xFF795800, 0xFF987107, 0xFFB38928,
    0xFFD0A344, 0xFF422D00, 0xFF594306, 0xFF755B20, 0xFF8F7338, 0xFFAA8D51, 0xFFC7A669, 0xFF879661,
    0xFF002800, 0xFF003C00, 0xFF005500, 0xFF1F6F00, 0xFF418800, 0xFF5CA200, 0xFF002200, 0xFF163700,
    0xFF2F4F00, 0xFF476600, 0xFF658217, 0xFF7B9A34, 0xFF122000, 0xFF263403, 0xFF3D4B1B, 0xFF556332,
    0xFF6F7C49, 0xFF879661, 0xFF99B47C, 0xFF004000, 0xFF005700, 0xFF007300, 0xFF008C00, 0xFF2EA800,
    0xFF53C400, 0xFF003900, 0xFF1D5100, 0xFF386A00, 0xFF52841C, 0xFF6C9E36, 0xFF88BA52, 0xFF1F3605,
    0xFF344D1C, 0xFF4E6633, 0xFF66804A, 0xFF7E9863, 0xFF99B47C, 0xFF6C9B83, 0xFF002800, 0xFF004217,
    0xFF00592D, 0xFF007543, 0xFF00915A, 0xFF00AA5E, 0xFF00260E, 0xFF003C22, 0xFF005338, 0xFF006C4F,
    0xFF248666, 0xFF44A277, 0xFF002215, 0xFF0A3829, 0xFF234E3F, 0xFF3A6756, 0xFF54816F, 0xFF6C9B83,
    0xFF6F9998, 0xFF002B2F, 0xFF003F44, 0xFF00575B, 0xFF007275, 0xFF008B8E, 0xFF00AAAA, 0xFF002526,
    0xFF003A3C, 0xFF005353, 0xFF006A6A, 0xFF258585, 0xFF449F9F, 0xFF002122, 0xFF0B3736, 0xFF244D4D,
    0xFF3C6665, 0xFF55807E, 0xFF6F9998, 0xFF7794B3, 0xFF002468, 0xFF003A82, 0xFF00529B, 0xFF0069B7,
    0xFF0085D5, 0xFF009CF0, 0xFF002148, 0xFF003662, 0xFF004B79, 0xFF1E6595, 0xFF407CAE, 0xFF5B96CA,
    0xFF001F35, 0xFF12334E, 0xFF2B4864, 0xFF44627D, 0xFF5E7B99, 0xFF7794B3, 0xFF686FA4, 0xFF000079,
    0xFF001B95, 0xFF002DB0, 0xFF0042CC, 0xFF0058EA, 0xFF006CFF, 0xFF00004A, 0xFF001A64, 0xFF002F7B,
    0xFF234396, 0xFF4359B1, 0xFF596CC8, 0xFF00002F, 0xFF091A46, 0xFF232F5C, 0xFF3C4475, 0xFF555A8E,
    0xFF686FA4, 0xFF655380, 0xFF00006F, 0xFF000084, 0xFF1F0099, 0xFF390DAE, 0xFF5424C4, 0xFF6D39D9,
    0xFF10003E, 0xFF180053, 0xFF2F1663, 0xFF432776, 0xFF56398A, 0xFF6A4B9E, 0xFF0F0024, 0xFF1D1034,
    0xFF2E1F47, 0xFF3F2F59, 0xFF52416B, 0xFF655380, 0xFF9362A6, 0xFF290075, 0xFF480091, 0xFF6600AA,
    0xFF8700C8, 0xFFA500E3, 0xFFBF00FF, 0xFF260048, 0xFF3C0060, 0xFF580079, 0xFF721A93, 0xFF8D37AE,
    0xFFA74FC8, 0xFF1F002D, 0xFF320543, 0xFF481D5A, 0xFF623373, 0xFF7C4D8E, 0xFF9362A6, 0xFFD1899B,
    0xFF800023, 0xFF9D0037, 0xFFBD004B, 0xFFDD0064, 0xFFFF0080, 0xFFFF3E99, 0xFF600024, 0xFF7B0037,
    0xFF992051, 0xFFB53E67, 0xFFD55B83, 0xFFF17499, 0xFF490C23, 0xFF64263A, 0xFF7D3E51, 0xFF985668,
    0xFFB77184, 0xFFD1899B, 0xFFCA759F, 0xFF6F0034, 0xFF8C004E, 0xFFAA0062, 0xFFCA007E, 0xFFEA0098,
    0xFFFF22B1, 0xFF55002D, 0xFF710044, 0xFF8C005B, 0xFFA82674, 0xFFC6468C, 0xFFE461A6, 0xFF440027,
    0xFF5E0D3E, 0xFF762954, 0xFF93426C, 0xFFAE5B85, 0xFFCA759F};

struct DwmColorizationParams
{
    DWORD color, afterglow, colorBalance, afterglowBalance, blurBalance,
        glassReflectionIntensity, opaqueBlend;
};

bool GetWindowColor(DWORD* argb)
{
    using GetParams_t = HRESULT(WINAPI*)(DwmColorizationParams*);
    static GetParams_t getParams = nullptr;
    static bool resolved = false;
    if (!resolved)
    {
        resolved = true;
        HMODULE dwm = GetModuleHandleW(L"dwmapi.dll");
        if (!dwm)
            dwm = LoadLibraryW(L"dwmapi.dll");
        if (dwm)
            getParams = (GetParams_t)GetProcAddress(dwm, MAKEINTRESOURCEA(127));
    }
    if (getParams)
    {
        DwmColorizationParams p = {};
        if (SUCCEEDED(getParams(&p)))
        {
            *argb = p.color;
            return true;
        }
    }
    DWORD color = 0;
    BOOL opaque = FALSE;
    if (SUCCEEDED(DwmGetColorizationColor(&color, &opaque)))
    {
        *argb = color;
        return true;
    }
    return false;
}

DWORD NearestStartColor(DWORD c)
{
    const int a = (c >> 24) & 0xFF, r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
    DWORD best = kStartColors[0];
    long long bestDist = -1;
    for (DWORD p : kStartColors)
    {
        const long long da = (int)((p >> 24) & 0xFF) - a;
        const long long dr = (int)((p >> 16) & 0xFF) - r;
        const long long dg = (int)((p >> 8) & 0xFF) - g;
        const long long db = (int)(p & 0xFF) - b;
        const long long d = da * da + dr * dr + dg * dg + db * db;
        if (bestDist < 0 || d < bestDist)
        {
            bestDist = d;
            best = p;
        }
    }
    return best;
}

DWORD ArgbToAbgr(DWORD c)
{
    return (c & 0xFF00FF00u) | ((c >> 16) & 0xFF) | ((c & 0xFF) << 16);
}

void ReloadImmersiveColors()
{
    using GetPref_t = DWORD(WINAPI*)(BOOL, BOOL);  // uxtheme #98
    HMODULE ux = GetModuleHandleW(L"uxtheme.dll");
    if (!ux)
        ux = LoadLibraryW(L"uxtheme.dll");
    auto getPref = ux ? (GetPref_t)GetProcAddress(ux, MAKEINTRESOURCEA(98)) : nullptr;
    if (getPref)
        getPref(TRUE, FALSE);
}

bool g_snap = false;   // legacy winaero cs mode: nearest of the 341 start colors
bool g_accent = true;  // also set the accent color

// 1:1 what rt's themecpl.dll (17904, +0x2F900) does in menu mode after the window colour changes:
// menu = window colour with lightness capped at 35%, accent = menu with lightness +15% (wrapping at 240),
// hue and saturation kept as they are (so grey stays grey)
void RtColorsFromWindow(DWORD window, COLORREF* accent, COLORREF* menu)
{
    const COLORREF w = RGB((window >> 16) & 0xFF, (window >> 8) & 0xFF, window & 0xFF);
    WORD h = 0, l = 0, s = 0;
    ColorRGBToHLS(w, &h, &l, &s);
    if (MulDiv(l, 100, 240) > 35)
        l = (WORD)MulDiv(35, 240, 100);
    *menu = ColorHLSToRGB(h, l, s);
    ColorRGBToHLS(*menu, &h, &l, &s);
    *accent = ColorHLSToRGB(h, (WORD)((l + MulDiv(15, 240, 100)) % 240), s);
}

DWORD ColorrefToAbgr(COLORREF c)  // the 8.1 StartColor/AccentColor format
{
    return 0xFF000000u | (DWORD)c;
}

bool AutoColorization()
{
    // Check if automatic color is enabled in personalize
    DWORD v = 0;
    if (rt::RegReadDword(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"AutoColorization", &v))
        return v != 0;
    const std::wstring sv = rt::RegReadString(HKEY_CURRENT_USER, L"Control Panel\\Desktop",
                                              L"AutoColorization");
    return !sv.empty() && sv != L"0";
}

const wchar_t kWroteStart[] = L"ColorSyncWroteStart";
const wchar_t kWroteAccent[] = L"ColorSyncWroteAccent";

// remove a StartColor/AccentColor override only if it is still the one we wrote,
// so a colour the user picked in pc settings is never touched (cause from what i saw rt also disables auto colorize when you disable start menu and returns to 8.1 normal beh.)
bool RemoveOurOverride(const wchar_t* value, const wchar_t* memo)
{
    DWORD ours = 0, cur = 0;
    if (!rt::RegReadDword(HKEY_CURRENT_USER, rt::kRTShellKey, memo, &ours))
        return false;
    bool changed = false;
    if (rt::RegReadDword(HKEY_CURRENT_USER, rt::kAccentKey, value, &cur) && cur == ours)
        changed = rt::RegDeleteValue(HKEY_CURRENT_USER, rt::kAccentKey, value);
    rt::RegDeleteValue(HKEY_CURRENT_USER, rt::kRTShellKey, memo);
    return changed;
}

// rt: once the user picks a colour by hand, auto colour for the menu stays off until the pc restarts,
// even if they switch back to automatic. remember it per boot (boot time in minutes, explorer restarts keep it)
const wchar_t kPausedBoot[] = L"ColorSyncPausedBoot";
int g_lastAuto = -1;

DWORD BootMinutes()
{
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const ULONGLONG now = ((ULONGLONG)ft.dwHighDateTime << 32 | ft.dwLowDateTime) / 10000;  // ms
    return (DWORD)((now - GetTickCount64()) / 60000);
}

bool PausedThisBoot()
{
    DWORD b = 0;
    if (!rt::RegReadDword(HKEY_CURRENT_USER, rt::kRTShellKey, kPausedBoot, &b))
        return false;
    const DWORD cur = BootMinutes();
    if (b + 2 >= cur && b <= cur + 2)  // clock drift
        return true;
    rt::RegDeleteValue(HKEY_CURRENT_USER, rt::kRTShellKey, kPausedBoot);  // older boot
    return false;
}

// session colour section (start, accent as abgr), what every app's uxtheme draws metro from.
// not activated = read-only for the user, the service hands us a writable handle (see host GiveColorSection)
DWORD* g_colorView = nullptr;

DWORD* ColorSection()
{
    if (g_colorView)
        return g_colorView;
    wchar_t v[40];
    swprintf_s(v, L"ColorSection_%lu", GetCurrentProcessId());
    const std::wstring sub = std::wstring(rt::kRTShellKey) + L"\\Runtime";
    ULONGLONG h = 0;
    DWORD sz = sizeof(h);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, sub.c_str(), v, RRF_RT_REG_QWORD, nullptr, &h, &sz) != ERROR_SUCCESS || !h)
        return nullptr;
    g_colorView = (DWORD*)MapViewOfFile((HANDLE)(ULONG_PTR)h, FILE_MAP_WRITE, 0, 0, 8);
    rt::Log(L"ColorSync: session colour section %s", g_colorView ? L"writable" : L"map failed");
    return g_colorView;
}

// the colours go into the session section (start, accent) and every app gets told. if someone else's
// broadcast makes the default come back anyway, put ours back quietly
HWND g_hwnd = nullptr;
DWORD g_wantStart = 0, g_wantAccent = 0;  // what rtshell last put in the session colours
bool g_haveWant = false;
bool g_selfNotify = false;

void NotifyExplorer()
{
    // with the colour check open in explorer nothing puts the purple back anymore, so tell every app like rt
    g_selfNotify = true;
    DWORD_PTR r;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet", SMTO_ABORTIFHUNG, 2000, &r);
    g_selfNotify = false;
}

// true if the section changed
bool PutSessionColors(DWORD start, DWORD accent, bool setAccent)
{
    DWORD* c = ColorSection();
    if (c && !setAccent)
        accent = c[1];
    g_wantStart = start;
    g_wantAccent = accent;
    g_haveWant = c != nullptr;
    if (!c || (c[0] == start && c[1] == accent))
        return false;
    c[0] = start;
    c[1] = accent;
    ReloadImmersiveColors();
    NotifyExplorer();
    if (g_hwnd)
        SetTimer(g_hwnd, 2 /*kTimerGuard*/, 600, nullptr);  // see if it got reset anyway
    return true;
}

// the default came back after someone else's broadcast
void ReassertSessionColors()
{
    DWORD* c = ColorSection();
    if (!c || !g_haveWant || (c[0] == g_wantStart && c[1] == g_wantAccent))
        return;
    // if it keeps getting reset on its own, dont turn it into a blinking fight
    static DWORD windowStart = 0, count = 0;
    const DWORD now = GetTickCount();
    if (now - windowStart > 10000)
    {
        windowStart = now;
        count = 0;
    }
    if (++count > 3)
    {
        if (count == 4)
            rt::Log(L"ColorSync: session colours keep getting reset (to %08X), giving up for now", c[0]);
        return;
    }
    c[0] = g_wantStart;
    c[1] = g_wantAccent;
    ReloadImmersiveColors();
    NotifyExplorer();
    static volatile LONG s_n = 0;
    if (InterlockedIncrement(&s_n) <= 10)
        rt::Log(L"ColorSync: session colours were reset to the locked default, put back quietly");
}


// the real lock (probe26): uxtheme's "is this colour pair allowed" (18835 +0x25B88) asks
// SLIsWindowsGenuineLocal, and when not genuine only the 50 stock start/accent pairs pass, anything else is
// swapped for the default purple. explorer holds the session colour section with full access, so its xaml
// reload kept writing that purple back over ours. rt lets the menu colour through in menu mode, so here:
// menu on = our wallpaper colour is allowed (only in explorer, the stock dialogs stay locked)
// only the colour rtshell itself made from the wallpaper gets through, a colour picked by hand (the colour
// page runs inside explorer too) stays locked like on rt without activation
using ColorAllowed_t = bool (*)(const DWORD* pref);
ColorAllowed_t g_colorAllowedOrig = nullptr;
bool Hook_ColorAllowed(const DWORD* pref)
{
    if (g_colorAllowedOrig(pref))
        return true;
    return pref && g_haveWant && rt::IsStartMenuEnabled() && pref[0] == g_wantStart && pref[1] == g_wantAccent;
}

void HookColorGate()
{
#ifndef RTSHELL_X86
    BYTE* ux = (BYTE*)GetModuleHandleW(L"uxtheme.dll");
    static const BYTE kSig[] = {0xFF, 0xF3, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xD9, 0x48, 0x8D, 0x4C, 0x24, 0x38, 0xFF, 0x15};
    if (!ux || memcmp(ux + 0x25B88, kSig, sizeof(kSig)))
    {
        rt::Log(L"ColorSync: uxtheme colour check not the 18835 one, left alone");
        return;
    }
    rt::Log(L"ColorSync: uxtheme genuine colour check hook ok=%d",
            rt::Hook(ux + 0x25B88, (void*)Hook_ColorAllowed, (void**)&g_colorAllowedOrig) ? 1 : 0);
#else
    rt::Log(L"ColorSync: uxtheme colour check not done for x86");
#endif
}

// activated = the user may write the session colour section himself (that's exactly what windows locks
// when not activated). rt then takes any window colour for the menu, not only the wallpaper one
bool Activated()
{
    // same question uxtheme asks before it lets a colour through
    using IsGenuine_t = HRESULT(WINAPI*)(DWORD*);
    static IsGenuine_t isGenuine = nullptr;
    static bool resolved = false;
    if (!resolved)
    {
        resolved = true;
        if (HMODULE slc = LoadLibraryW(L"slc.dll"))
            isGenuine = (IsGenuine_t)GetProcAddress(slc, "SLIsWindowsGenuineLocal");
    }
    DWORD state = 1;
    if (isGenuine && SUCCEEDED(isGenuine(&state)))
        return state == 0;  // SL_GEN_STATE_IS_GENUINE
    HANDLE h = OpenFileMappingW(FILE_MAP_WRITE, FALSE, L"Local\\SessionImmersiveColorPreference");
    if (!h)
        return false;
    CloseHandle(h);
    return true;
}

// not activated: only a colour that came from a new wallpaper counts. the colour page previews any tile live
// (dwm colour changes, AutoColorization still 1 until you save), that must not reach the menu
ULONGLONG WallpaperSig()
{
    ULONGLONG h = 1469598103934665603ull;
    auto mix = [&](const void* p, size_t n) {
        for (size_t i = 0; i < n; i++)
            h = (h ^ ((const BYTE*)p)[i]) * 1099511628211ull;
    };
    const std::wstring wp = rt::RegReadString(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"Wallpaper");
    mix(wp.c_str(), wp.size() * sizeof(wchar_t));
    BYTE cache[1024];
    DWORD sz = sizeof(cache);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"TranscodedImageCache", RRF_RT_REG_BINARY, nullptr,
                     cache, &sz) == ERROR_SUCCESS)
        mix(cache, sz);
    wchar_t path[MAX_PATH];
    if (ExpandEnvironmentStringsW(L"%APPDATA%\\Microsoft\\Windows\\Themes\\TranscodedWallpaper", path, MAX_PATH))
    {
        WIN32_FILE_ATTRIBUTE_DATA fa = {};
        if (GetFileAttributesExW(path, GetFileExInfoStandard, &fa))
        {
            mix(&fa.ftLastWriteTime, sizeof(fa.ftLastWriteTime));
            mix(&fa.nFileSizeLow, sizeof(fa.nFileSizeLow));
        }
    }
    return h;
}
ULONGLONG g_acceptedSig = 0;
DWORD g_acceptedWindow = 0;
bool g_haveAccepted = false;

void SyncColors(const wchar_t* why)
{
    if (!rt::IsStartMenuEnabled())
        return;
    const bool activated = Activated();
    const bool autoNow = AutoColorization();
    if (!activated && g_lastAuto == 1 && !autoNow && !PausedThisBoot())
    {
        rt::RegWriteDword(HKEY_CURRENT_USER, rt::kRTShellKey, kPausedBoot, BootMinutes());
        rt::Log(L"ColorSync: colour picked by hand, auto menu colour off until restart");
    }
    g_lastAuto = autoNow ? 1 : 0;
    DWORD window = 0;
    if (!GetWindowColor(&window))
        return;
    if (!activated)
    {
        // a colour without a wallpaper change = picked/previewed by hand, stays on the last wallpaper one
        const ULONGLONG sig = WallpaperSig();
        if (!g_haveAccepted || sig != g_acceptedSig)
        {
            g_haveAccepted = true;
            g_acceptedSig = sig;
            g_acceptedWindow = window;
        }
        else if (window != g_acceptedWindow)
        {
            static volatile LONG s_n = 0;
            if (InterlockedIncrement(&s_n) <= 10)
                rt::Log(L"ColorSync: window colour 0x%08X without a new wallpaper (picked by hand), not activated - menu keeps 0x%08X",
                        window, g_acceptedWindow);
            if (g_hwnd)
                SetTimer(g_hwnd, 3 /*kTimerLate*/, 2000, nullptr);  // in case the wallpaper bits land a bit later
            window = g_acceptedWindow;
        }
    }

    COLORREF accent = 0, menu = 0;
    if (g_snap)
    {
        const DWORD m = NearestStartColor(window);
        menu = RGB((m >> 16) & 0xFF, (m >> 8) & 0xFF, m & 0xFF);
        accent = menu;
    }
    else
        RtColorsFromWindow(window, &accent, &menu);

    bool changed = false;
    auto put = [&](const wchar_t* name, DWORD v) {
        DWORD cur = 0;
        if (!rt::RegReadDword(HKEY_CURRENT_USER, rt::kAccentKey, name, &cur) || cur != v)
            changed |= rt::RegWriteDword(HKEY_CURRENT_USER, rt::kAccentKey, name, v);
    };
    put(L"StartColorMenu", menu);
    if (g_accent)
        put(L"AccentColorMenu", accent);

    // what the x64 shell actually draws from - only in automatic colour mode, and not after a manual pick this boot
    const bool autoColor = activated || (autoNow && !PausedThisBoot());
    if (autoColor)
    {
        put(L"StartColor", ColorrefToAbgr(menu));
        rt::RegWriteDword(HKEY_CURRENT_USER, rt::kRTShellKey, kWroteStart, ColorrefToAbgr(menu));
        if (g_accent)
        {
            put(L"AccentColor", ColorrefToAbgr(accent));
            rt::RegWriteDword(HKEY_CURRENT_USER, rt::kRTShellKey, kWroteAccent,
                              ColorrefToAbgr(accent));
        }
    }
    else
    {
        changed |= RemoveOurOverride(L"StartColor", kWroteStart);
        changed |= RemoveOurOverride(L"AccentColor", kWroteAccent);
    }

    // like rt in menu mode: the colour goes to every app, activated or not
    if (autoColor && PutSessionColors(ColorrefToAbgr(menu), ColorrefToAbgr(accent), g_accent))
        changed = true;
    if (!autoColor && g_haveWant)
    {
        // auto off (picked by hand, not activated): let uxtheme put its own locked colour back
        g_haveWant = false;
        ReloadImmersiveColors();
        NotifyExplorer();
        rt::Log(L"ColorSync: auto colour off, session colours handed back to windows");
    }

    if (changed)
    {
        rt::Log(L"ColorSync (%s): window 0x%08X auto=%d -> menu %06X, accent %06X", why, window,
                autoColor ? 1 : 0, menu, accent);
        ReloadImmersiveColors();
    }
}

const wchar_t kWndClass[] = L"RTShellAeroToStartColor";
const UINT_PTR kTimerSync = 1;
const UINT_PTR kTimerGuard = 2;
const UINT kMsgSyncNow = WM_APP + 1;
HANDLE g_thread = nullptr;
HANDLE g_ready = nullptr;
HANDLE g_instanceMutex = nullptr;

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_SETTINGCHANGE:
        if (g_selfNotify)
            return 0;  // our own nudge
        if (lParam && !IsBadReadPtr((const void*)lParam, 2) && !lstrcmpiW((const wchar_t*)lParam, L"ImmersiveColorSet"))
        {
            SetTimer(hwnd, kTimerGuard, 150, nullptr);  // someone else touched immersive colours
            return 0;
        }
        SetTimer(hwnd, kTimerSync, 400, nullptr);  // "automatic" color switched on/off
        return 0;
    case WM_DWMCOLORIZATIONCOLORCHANGED:
        SetTimer(hwnd, kTimerSync, 400, nullptr);
        return 0;
    case WM_TIMER:
        if (wParam == kTimerSync)
        {
            KillTimer(hwnd, kTimerSync);
            SyncColors(L"color changed");
        }
        else if (wParam == 3)
        {
            KillTimer(hwnd, 3);
            SyncColors(L"late wallpaper check");
        }
        else if (wParam == kTimerGuard)
        {
            KillTimer(hwnd, kTimerGuard);
            ReassertSessionColors();
        }
        return 0;
    case kMsgSyncNow:
        SyncColors(L"requested");
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, kTimerSync);
        KillTimer(hwnd, kTimerGuard);
        KillTimer(hwnd, 3);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

DWORD WINAPI WindowThread(LPVOID)
{
    HINSTANCE inst = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)&WndProc, &inst);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = kWndClass;
    RegisterClassW(&wc);

    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kWndClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr,
                             nullptr, inst, nullptr);
    SetEvent(g_ready);
    if (!g_hwnd)
    {
        UnregisterClassW(kWndClass, inst);
        return 0;
    }
    PostMessageW(g_hwnd, kMsgSyncNow, 0, 0);
    SetTimer(g_hwnd, kTimerSync, 8000, nullptr);  // again once the service handed over the colour section

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    g_hwnd = nullptr;
    UnregisterClassW(kWndClass, inst);
    return 0;
}

bool g_up = false;
}  // namespace

namespace rt
{
bool Feature_ColorSync_Init()
{
    if (g_up)
        return true;

    if (!FeatureEnabled(L"ColorSync"))
    {
        Log(L"ColorSync: turned off at install");
        return true;
    }
    g_accent = FeatureEnabled(L"ColorSyncAccent");
    HookColorGate();
    DWORD snap = 0; 
    if (RegReadDword(HKEY_CURRENT_USER, kRTShellKey, L"ColorSyncSnap", &snap))
        g_snap = snap != 0;

    // one explorer process syncs per session
    wchar_t name[80];
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    wsprintfW(name, L"Local\\RTShellAeroToStartColor_%lu", session);
    g_instanceMutex = CreateMutexW(nullptr, FALSE, name);
    if (!g_instanceMutex || GetLastError() == ERROR_ALREADY_EXISTS)
    {
        if (g_instanceMutex)
        {
            CloseHandle(g_instanceMutex);
            g_instanceMutex = nullptr;
        }
        g_up = true; 
        return true;
    }

    g_ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_thread = CreateThread(nullptr, 0, WindowThread, nullptr, 0, nullptr);
    if (g_thread && g_ready)
        WaitForSingleObject(g_ready, 5000);
    g_up = true;
    return true;
}

void Feature_ColorSync_Uninit()
{
    if (g_thread)
    {
        if (g_hwnd)
            PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
        WaitForSingleObject(g_thread, 5000);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    if (g_ready)
    {
        CloseHandle(g_ready);
        g_ready = nullptr;
    }
    if (g_instanceMutex)
    {
        CloseHandle(g_instanceMutex);
        g_instanceMutex = nullptr;
    }
    g_up = false;
}
} 
