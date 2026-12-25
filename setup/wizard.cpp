// rtshell setup wizard: pick 9785 iso + KB3033055 arm -> extract -> install now / save installer

#include "setup/setup.h"
#include "common/rt_common.h"
#include "rtshell_version.h"

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>  // GetOpenFileNameW / GetSaveFileNameW
#include <shlobj.h>
#include <shlwapi.h>
#include <wincodec.h>  // wic for the png banner
#include <string>
#include <vector>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "windowscodecs.lib")

namespace
{
enum Step
{
    STEP_WELCOME = 0,
    STEP_SOURCES,
    STEP_EXTRACT,
    STEP_FINISH,
    STEP_COUNT
};

HINSTANCE g_inst = nullptr;
HWND g_main = nullptr;
HFONT g_font = nullptr, g_fontTitle = nullptr;
int g_dpi = 96;

// layout in 96 dpi px like a normal nsis/win32 wizard, scaled for the real dpi
int S(int v) { return MulDiv(v, g_dpi, 96); }
const int kClientW = 497, kClientH = 360;
const int kStripH = 47;      // gray bottom bar with the buttons
const int kBannerW = 164;    // left banner
const int kBtnW = 75, kBtnH = 23;
const int kX = kBannerW + 18, kW = kClientW - kX - 16;
int g_step = STEP_WELCOME;

HWND g_btnBack = nullptr, g_btnNext = nullptr, g_btnCancel = nullptr;
std::vector<HWND> g_content;

HBITMAP g_banner = nullptr;
int g_bannerW = 0, g_bannerH = 0;

std::wstring g_iso, g_kb, g_staging, g_selfDir;
std::vector<std::wstring> g_produced, g_missing;
bool g_extractDone = false;
bool g_extractRunning = false;
setup::InstallOptions g_options;

const UINT WM_EXTRACT_DONE = WM_APP + 1;
const UINT WM_EXTRACT_PROGRESS = WM_APP + 2;
const int ID_ISO = 1002, ID_KB = 1003, ID_ISO_BROWSE = 1004,
          ID_KB_BROWSE = 1005, ID_LOG = 1006, ID_INSTALL = 1007, ID_SAVE = 1008,
          ID_ADVANCED = 1009, ID_PROGRESS = 1010;

// IMAGE_FILE_MACHINE_* of a pe, 0 if not one
WORD PeMachine(const std::wstring& path)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0,
                           nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return 0;
    BYTE hdr[0x400] = {};
    DWORD got = 0;
    ReadFile(f, hdr, sizeof(hdr), &got, nullptr);
    CloseHandle(f);
    const auto* dos = (const IMAGE_DOS_HEADER*)hdr;
    if (got < 0x100 || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
        dos->e_lfanew + 6 > (LONG)got || *(const DWORD*)(hdr + dos->e_lfanew) != IMAGE_NT_SIGNATURE)
        return 0;
    return *(const WORD*)(hdr + dos->e_lfanew + 4);
}

#ifdef RTSHELL_X86
const WORD kOwnMachine = IMAGE_FILE_MACHINE_I386;
const wchar_t kOwnArch[] = L"x86 (32-bit)";
#else
const WORD kOwnMachine = IMAGE_FILE_MACHINE_AMD64;
const wchar_t kOwnArch[] = L"x64";
#endif

std::wstring SelfDir()
{
    wchar_t p[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    PathRemoveFileSpecW(p);
    return p;
}

// png rcdata -> 32bpp top down dib
HBITMAP LoadPngResource(HINSTANCE inst, const wchar_t* name, int* outW, int* outH)
{
    HRSRC res = FindResourceW(inst, name, RT_RCDATA);
    if (!res)
        return nullptr;
    HGLOBAL mem = LoadResource(inst, res);
    BYTE* data = mem ? (BYTE*)LockResource(mem) : nullptr;
    const DWORD size = SizeofResource(inst, res);
    if (!data || !size)
        return nullptr;

    const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    HBITMAP bmp = nullptr;
    IWICImagingFactory* factory = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&factory))) &&
        SUCCEEDED(factory->CreateStream(&stream)) &&
        SUCCEEDED(stream->InitializeFromMemory(data, size)) &&
        SUCCEEDED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad,
                                                   &decoder)) &&
        SUCCEEDED(decoder->GetFrame(0, &frame)) &&
        SUCCEEDED(factory->CreateFormatConverter(&conv)) &&
        SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                   nullptr, 0.0, WICBitmapPaletteTypeCustom)))
    {
        UINT w = 0, h = 0;
        conv->GetSize(&w, &h);
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = (LONG)w;
        bi.bmiHeader.biHeight = -(LONG)h;  // top down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (bmp && bits && SUCCEEDED(conv->CopyPixels(nullptr, w * 4, w * 4 * h, (BYTE*)bits)))
        {
            *outW = (int)w;
            *outH = (int)h;
        }
        else if (bmp)
        {
            DeleteObject(bmp);
            bmp = nullptr;
        }
    }
    if (conv) conv->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (stream) stream->Release();
    if (factory) factory->Release();
    if (SUCCEEDED(hrCom))
        CoUninitialize();
    return bmp;
}

HWND Add(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id,
         HFONT font = nullptr)
{
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | style, S(x),
                             S(y), S(w), S(h), g_main, (HMENU)(INT_PTR)id, g_inst, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)(font ? font : g_font), TRUE);
    g_content.push_back(c);
    return c;
}

void ClearContent()
{
    for (HWND c : g_content)
        DestroyWindow(c);
    g_content.clear();
}

std::wstring BrowseOpen(const wchar_t* title, const wchar_t* filter)
{
    wchar_t file[MAX_PATH] = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_main;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    return GetOpenFileNameW(&ofn) ? file : L"";
}

std::wstring BrowseSave(const wchar_t* title, const wchar_t* filter, const wchar_t* def)
{
    wchar_t file[MAX_PATH] = {};
    lstrcpynW(file, def, MAX_PATH);
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_main;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = title;
    ofn.lpstrDefExt = L"exe";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    return GetSaveFileNameW(&ofn) ? file : L"";
}

void SetLog(const std::wstring& text)
{
    for (HWND c : g_content)
        if (GetDlgCtrlID(c) == ID_LOG)
        {
            SetWindowTextW(c, text.c_str());
            SendMessageW(c, EM_SETSEL, (WPARAM)-2, -1);
            return;
        }
}

DWORD WINAPI ExtractThread(LPVOID)
{
    setup::ExtractInputs in;
    in.isoPath = g_iso;
    in.kbPackage = g_kb;
    in.progress = [](int pct) { PostMessageW(g_main, WM_EXTRACT_PROGRESS, (WPARAM)pct, 0); };
    g_produced.clear();
    g_missing.clear();
    std::wstring log;
    setup::ExtractAll(in, g_staging, &g_produced, &g_missing, &log);
    // log for the ui thread
    static std::wstring s_log;
    s_log = log;
    PostMessageW(g_main, WM_EXTRACT_DONE, 0, (LPARAM)&s_log);
    return 0;
}

const wchar_t* const kTitle[STEP_COUNT] = {
    L"Welcome to RTShell Creator", L"Choose your files", L"Extracting files", L"Ready to install"};

void BuildStep()
{
    ClearContent();
    const int X = kX, W = kW;
    const int y = 62;

    Add(L"STATIC", kTitle[g_step], SS_NOPREFIX, X, 14, W, 40, 0, g_fontTitle);

    switch (g_step)
    {
    case STEP_WELCOME:
        Add(L"STATIC",
            L"This installer will install RTShell, a port of Windows RT Update 3 (KB3033055) for "
            L"regular 64/32-bit Windows 8.1.\r\n\r\n"
            L"It installs a proper Start Menu, new rounded user profile pictures (if you select "
            L"that feature) and many more!\r\n\r\n"
            L"To use this installer, you'll need:\r\n"
            L"    \x2022  KB3033055 msu Update package for Windows RT\r\n\r\n"
            L"A Windows 10 build 9785 ISO is optional. Its Start menu search pane is tried first.\r\n\r\n"
            L"RTShell is provided \"as is\", without any warranty.\r\n\r\n"
            L"Click Next to continue.",
            SS_NOPREFIX, X, y, W, 245, 0);
        break;

    case STEP_SOURCES:
        Add(L"STATIC", L"Windows 10 build 9785 ISO (optional):", SS_NOPREFIX, X, y, W, 15, 0);
        Add(L"EDIT", g_iso.c_str(), WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, X, y + 18,
            W - kBtnW - 6, 21, ID_ISO);
        Add(L"BUTTON", L"Browse\x2026", BS_PUSHBUTTON | WS_TABSTOP, X + W - kBtnW, y + 17, kBtnW,
            kBtnH, ID_ISO_BROWSE);
        Add(L"STATIC", L"KB3033055 for Windows RT (.msu or .cab):", SS_NOPREFIX, X, y + 54, W, 15,
            0);
        Add(L"EDIT", g_kb.c_str(), WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, X, y + 72,
            W - kBtnW - 6, 21, ID_KB);
        Add(L"BUTTON", L"Browse\x2026", BS_PUSHBUTTON | WS_TABSTOP, X + W - kBtnW, y + 71, kBtnW,
            kBtnH, ID_KB_BROWSE);
        Add(L"STATIC",
            L"You can leave one of them empty, but the features that need it won't be available.",
            SS_NOPREFIX, X, y + 110, W, 40, 0);
        break;

    case STEP_EXTRACT:
    {
        HWND bar = Add(PROGRESS_CLASSW, L"", PBS_SMOOTH, X, y, W, 17, ID_PROGRESS);
        SendMessageW(bar, PBM_SETRANGE32, 0, 100);
        SendMessageW(bar, PBM_SETPOS, g_extractDone ? 100 : 0, 0);
        Add(L"EDIT", L"",
            WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, X, y + 27, W,
            kClientH - kStripH - y - 27 - 14, ID_LOG);
        if (!g_extractDone && !g_extractRunning)
        {
            g_extractRunning = true;
            SetLog(L"Extracting files, please wait...");
            CreateThread(nullptr, 0, ExtractThread, nullptr, 0, nullptr);
        }
        break;
    }

    case STEP_FINISH:
    {
        std::wstring s = L"Extracted components:\r\n";
        for (auto& p : g_produced)
            s += L"    \x2713  " + p + L"\r\n";
        if (!g_missing.empty())
        {
            s += L"\r\nNot found (these features will be unavailable):\r\n";
            for (auto& m : g_missing)
                s += L"    \x2715  " + m + L"\r\n";
        }
        Add(L"EDIT", s.c_str(), WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY, X, y, W, 130,
            0);
        const int bw = (W - 12) / 3;
        Add(L"BUTTON", L"Install now", BS_PUSHBUTTON | WS_TABSTOP, X, y + 140, bw, kBtnH,
            ID_INSTALL);
        Add(L"BUTTON", L"Save installer\x2026", BS_PUSHBUTTON | WS_TABSTOP, X + bw + 6, y + 140, bw,
            kBtnH, ID_SAVE);
        Add(L"BUTTON", L"Advanced\x2026", BS_PUSHBUTTON | WS_TABSTOP, X + 2 * (bw + 6), y + 140, bw,
            kBtnH, ID_ADVANCED);
        Add(L"STATIC",
            L"Install now will install RTShell on this PC and turn on the Start Menu.\r\n"
            L"Save installer will create a single .exe with everything included, so you can "
            L"install RTShell later more easily.",
            SS_NOPREFIX, X, y + 172, W, 70, 0);
        break;
    }
    }

    EnableWindow(g_btnBack, g_step > STEP_WELCOME && !g_extractRunning);
    bool canNext = true;
    if (g_step == STEP_EXTRACT)
        canNext = g_extractDone;
    EnableWindow(g_btnNext, canNext && g_step < STEP_FINISH);
    SetWindowTextW(g_btnNext, g_step == STEP_SOURCES ? L"Extract" : L"Next >");
    ShowWindow(g_btnNext, g_step == STEP_FINISH ? SW_HIDE : SW_SHOW);
    SetWindowTextW(g_btnCancel, g_step == STEP_FINISH ? L"Close" : L"Cancel");
    InvalidateRect(g_main, nullptr, TRUE);
}

void GoNext()
{
    if (g_step == STEP_SOURCES)
    {
        wchar_t buf[MAX_PATH];
        for (HWND c : g_content)
        {
            int id = GetDlgCtrlID(c);
            if (id == ID_ISO)
            {
                GetWindowTextW(c, buf, MAX_PATH);
                g_iso = buf;
            }
            if (id == ID_KB)
            {
                GetWindowTextW(c, buf, MAX_PATH);
                g_kb = buf;
            }
        }
        if (g_iso.empty() && g_kb.empty())
        {
            if (MessageBoxW(g_main,
                            L"You haven't selected any files. RTShell will still install, but most "
                            L"of its features won't work. Continue anyway?",
                            L"RTShell", MB_YESNO | MB_ICONWARNING) != IDYES)
                return;
        }
        g_extractDone = false;
    }
    if (g_step < STEP_FINISH)
    {
        ++g_step;
        BuildStep();
    }
}

void DoInstall()
{
    if (!setup::CheckInstallPrerequisites(g_main))
        return;
    std::wstring log;
    setup::InstallFrom(g_staging, g_selfDir, g_options, &log);
    setup::FinishInstall(g_main, log);
}

void DoSaveInstaller()
{
    std::wstring out = BrowseSave(L"Save installer", L"Installer (*.exe)\0*.exe\0",
                                  L"RTShell-setup-filesintegrated.exe");
    if (out.empty())
        return;

    // payload root = staging assets + rtshell bins + stub
    std::wstring stub = g_selfDir + L"\\rtshell-installer-stub.exe";
    if (!PathFileExistsW(stub.c_str()))
    {
        MessageBoxW(g_main, L"rtshell-installer-stub.exe was not found next to the wizard.",
                    L"RTShell", MB_OK | MB_ICONERROR);
        return;
    }
    // copy the bins in, a failed copy must not leave an old (maybe other arch) one there
    for (const wchar_t* bin : {L"rtshell.exe", L"rtshell_hook.dll"})
    {
        const std::wstring from = g_selfDir + L"\\" + bin, to = g_staging + L"\\" + bin;
        DeleteFileW(to.c_str());
        if (!CopyFileW(from.c_str(), to.c_str(), FALSE) || PeMachine(to) != kOwnMachine)
        {
            MessageBoxW(g_main, (std::wstring(bin) + L" next to the wizard is missing or is not an " +
                                 kOwnArch + L" build. Run the wizard from the folder its own "
                                 L"build put it in.").c_str(),
                        L"RTShell", MB_OK | MB_ICONERROR);
            return;
        }
    }
    // 9785 bins from the iso must match the arch too
    for (const wchar_t* asset : {L"assets\\Windows.UI.Search.dll", L"assets\\wincorlib.dll"})
    {
        const std::wstring p = g_staging + L"\\" + asset;
        const WORD m = PathFileExistsW(p.c_str()) ? PeMachine(p) : kOwnMachine;
        if (m != kOwnMachine)
        {
            MessageBoxW(g_main, (std::wstring(asset) + L" was extracted from an ISO of another "
                                 L"architecture (this is the " + kOwnArch + L" RTShell). Extract "
                                 L"again from the " + kOwnArch + L" 9785 ISO.").c_str(),
                        L"RTShell", MB_OK | MB_ICONERROR);
            return;
        }
    }

    if (!CopyFileW(stub.c_str(), out.c_str(), FALSE) ||
        !setup::PayloadAppendDir(g_staging, out))
    {
        MessageBoxW(g_main, L"Could not write the installer.", L"RTShell",
                    MB_OK | MB_ICONERROR);
        return;
    }
    MessageBoxW(g_main, L"Installer saved.", L"RTShell", MB_OK | MB_ICONINFORMATION);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        // nsis style: back+next stuck together, cancel 10px off to the right
        const int by = S(kClientH - kStripH + 12), bw = S(kBtnW), bh = S(kBtnH);
        const int cx = S(kClientW - 11 - kBtnW), nx = cx - S(10) - bw, bx = nx - bw;
        g_btnBack = CreateWindowExW(0, L"BUTTON", L"< Back", WS_CHILD | WS_VISIBLE | WS_TABSTOP, bx,
                                    by, bw, bh, hwnd, (HMENU)IDRETRY, g_inst, nullptr);
        g_btnNext = CreateWindowExW(0, L"BUTTON", L"Next >",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, nx, by, bw,
                                    bh, hwnd, (HMENU)IDOK, g_inst, nullptr);
        g_btnCancel = CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP, cx,
                                      by, bw, bh, hwnd, (HMENU)IDCANCEL, g_inst, nullptr);
        SendMessageW(g_btnBack, WM_SETFONT, (WPARAM)g_font, TRUE);
        SendMessageW(g_btnNext, WM_SETFONT, (WPARAM)g_font, TRUE);
        SendMessageW(g_btnCancel, WM_SETFONT, (WPARAM)g_font, TRUE);
        return 0;
    }

    case WM_COMMAND:
    {
        const int id = LOWORD(wParam);
        if (id == IDOK)
            GoNext();
        else if (id == IDRETRY)
        {
            if (g_step > STEP_WELCOME)
            {
                --g_step;
                BuildStep();
            }
        }
        else if (id == IDCANCEL)
            DestroyWindow(hwnd);
        else if (id == ID_ISO_BROWSE)
        {
            std::wstring f = BrowseOpen(L"Select the build 9785 ISO",
                                        L"ISO images (*.iso)\0*.iso\0All files\0*.*\0");
            if (!f.empty())
                for (HWND c : g_content)
                    if (GetDlgCtrlID(c) == ID_ISO)
                        SetWindowTextW(c, f.c_str());
        }
        else if (id == ID_KB_BROWSE)
        {
            std::wstring f = BrowseOpen(L"Select KB3033055 for Windows RT",
                                        L"Update packages (*.msu;*.cab)\0*.msu;*.cab\0All files\0*.*\0");
            if (!f.empty())
                for (HWND c : g_content)
                    if (GetDlgCtrlID(c) == ID_KB)
                        SetWindowTextW(c, f.c_str());
        }
        else if (id == ID_INSTALL)
            DoInstall();
        else if (id == ID_SAVE)
            DoSaveInstaller();
        else if (id == ID_ADVANCED)
            setup::ShowAdvancedSettings(hwnd, &g_options);
        return 0;
    }

    case WM_EXTRACT_PROGRESS:
        for (HWND c : g_content)
            if (GetDlgCtrlID(c) == ID_PROGRESS)
                SendMessageW(c, PBM_SETPOS, wParam, 0);
        return 0;

    case WM_EXTRACT_DONE:
    {
        for (HWND c : g_content)
            if (GetDlgCtrlID(c) == ID_PROGRESS)
                SendMessageW(c, PBM_SETPOS, 100, 0);
        g_extractRunning = false;
        g_extractDone = true;
        auto* log = (std::wstring*)lParam;
        std::wstring text = L"Extraction finished.\r\n\r\n";
        if (log)
            text += *log;
        SetLog(text);
        EnableWindow(g_btnNext, TRUE);
        EnableWindow(g_btnBack, TRUE);
        return 0;
    }

    case WM_CTLCOLORSTATIC:
        // opaque white, TRANSPARENT leaves trails when read-only edits scroll
        SetBkColor((HDC)wParam, RGB(255, 255, 255));
        SetBkMode((HDC)wParam, OPAQUE);
        return (LRESULT)GetStockObject(WHITE_BRUSH);

    case WM_ERASEBKGND:
    {
        HDC dc = (HDC)wParam;
        RECT rc;
        GetClientRect(hwnd, &rc);
        const int stripTop = rc.bottom - S(kStripH);
        RECT top = {0, 0, rc.right, stripTop};
        FillRect(dc, &top, (HBRUSH)GetStockObject(WHITE_BRUSH));
        RECT strip = {0, stripTop, rc.right, rc.bottom};
        FillRect(dc, &strip, GetSysColorBrush(COLOR_BTNFACE));
        RECT line = strip;
        DrawEdge(dc, &line, EDGE_ETCHED, BF_TOP);
        // banner, cropped to fill (keeps its aspect), blue fill if the png didnt load
        RECT banner = {0, 0, S(kBannerW), stripTop};
        if (g_banner)
        {
            const int dw = banner.right, dh = banner.bottom;
            int sw = g_bannerW, sh = g_bannerH, sx = 0, sy = 0;
            if ((long long)sw * dh > (long long)sh * dw)
            {
                sw = MulDiv(g_bannerH, dw, dh);
                sx = (g_bannerW - sw) / 2;
            }
            else
            {
                sh = MulDiv(g_bannerW, dh, dw);
                sy = (g_bannerH - sh) / 2;
            }
            HDC mem = CreateCompatibleDC(dc);
            HGDIOBJ old = SelectObject(mem, g_banner);
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, nullptr);
            StretchBlt(dc, 0, 0, dw, dh, mem, sx, sy, sw, sh, SRCCOPY);
            SelectObject(mem, old);
            DeleteDC(mem);
        }
        else
        {
            HBRUSH b = CreateSolidBrush(RGB(0, 120, 215));
            FillRect(dc, &banner, b);
            DeleteObject(b);
        }
        return 1;
    }

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
}

int APIENTRY wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int)
{
    g_inst = inst;
    InitCommonControls();
    rt::LogInit(L"rtshell-setup");

    g_selfDir = SelfDir();
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    // staging per arch so an x64 9785 dll never ends up in the x86 installer
#ifdef RTSHELL_X86
    g_staging = std::wstring(tmp) + L"RTShell-staging-x86";
#else
    g_staging = std::wstring(tmp) + L"RTShell-staging";
#endif
    SHCreateDirectoryExW(nullptr, g_staging.c_str(), nullptr);

    // same font every normal window uses (segoe ui 9pt on 8.1), title = that in bold 12pt like nsis
    HDC sdc = GetDC(nullptr);
    g_dpi = GetDeviceCaps(sdc, LOGPIXELSY);
    ReleaseDC(nullptr, sdc);
    NONCLIENTMETRICSW ncm = {sizeof(ncm)};
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW title = ncm.lfMessageFont;
    title.lfHeight = -MulDiv(12, g_dpi, 72);
    title.lfWeight = FW_BOLD;
    g_fontTitle = CreateFontIndirectW(&title);

    g_banner = LoadPngResource(inst, L"BANNER", &g_bannerW, &g_bannerH);

    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"RTShellSetupWnd";
    wc.hIcon = setup::AppIcon(false);
    wc.hIconSm = setup::AppIcon(true);
    RegisterClassExW(&wc);

    RECT rc = {0, 0, S(kClientW), S(kClientH)};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    AdjustWindowRect(&rc, style, FALSE);
    const int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    g_main = CreateWindowExW(0, wc.lpszClassName, L"RTShell Creator " RTSHELL_VERSION_WSTR, style,
                             wa.left + (wa.right - wa.left - ww) / 2,
                             wa.top + (wa.bottom - wa.top - wh) / 2, ww, wh, nullptr, nullptr, inst,
                             nullptr);
    BuildStep();
    ShowWindow(g_main, SW_SHOW);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0)
    {
        if (!IsDialogMessageW(g_main, &m))
        {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    if (g_banner)
        DeleteObject(g_banner);
    rt::LogShutdown();
    return 0;
}
