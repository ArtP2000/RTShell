// advanced settings dialog

#include "setup/setup.h"

#include <windows.h>
#include <vector>

namespace setup
{
namespace
{
enum
{
    IDC_INTRO = 100,
    IDC_COLORSYNC = 101,
    IDC_ACCENT = 102,
    IDC_AVATARS = 103,
    IDC_POLICY = 104,
};

struct Ctl
{
    const wchar_t* cls;
    const wchar_t* text;
    DWORD style;
    int id;
    RECT dlu;  // dialog units
};

const Ctl kControls[] = {
    {L"STATIC",
     L"Choose the components to install. The Start menu itself is always installed.", 0,
     IDC_INTRO, {10, 8, 250, 28}},
    {L"BUTTON", L"Automatic coloring (Start color follows the window color)",
     BS_AUTOCHECKBOX | WS_TABSTOP | WS_GROUP, IDC_COLORSYNC, {10, 34, 250, 46}},
    {L"BUTTON", L"Also change the accent color (as on Windows RT)",
     BS_AUTOCHECKBOX | WS_TABSTOP, IDC_ACCENT, {22, 48, 250, 60}},
    {L"BUTTON", L"Rounded user pictures (Start, sign-in screen, Control Panel)",
     BS_AUTOCHECKBOX | WS_TABSTOP, IDC_AVATARS, {10, 64, 250, 76}},
    {L"BUTTON", L"Start menu Group Policy templates from Windows RT 8.1 Update 3",
     BS_AUTOCHECKBOX | WS_TABSTOP, IDC_POLICY, {10, 80, 250, 92}},
    {L"BUTTON", L"OK", BS_DEFPUSHBUTTON | WS_TABSTOP | WS_GROUP, IDOK, {146, 112, 196, 126}},
    {L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL, {202, 112, 252, 126}},
};

void SetCheck(HWND dlg, int id, bool on)
{
    CheckDlgButton(dlg, id, on ? BST_CHECKED : BST_UNCHECKED);
}
bool GetCheck(HWND dlg, int id)
{
    return IsDlgButtonChecked(dlg, id) == BST_CHECKED;
}

INT_PTR CALLBACK DlgProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        SetWindowLongPtrW(dlg, DWLP_USER, lParam);
        SetAppIcon(dlg);
        auto* opts = (InstallOptions*)lParam;
        HFONT font = (HFONT)SendMessageW(dlg, WM_GETFONT, 0, 0);
        for (const Ctl& c : kControls)
        {
            RECT r = c.dlu;
            MapDialogRect(dlg, &r);
            HWND h = CreateWindowExW(0, c.cls, c.text, WS_CHILD | WS_VISIBLE | c.style, r.left,
                                     r.top, r.right - r.left, r.bottom - r.top, dlg,
                                     (HMENU)(INT_PTR)c.id, nullptr, nullptr);
            SendMessageW(h, WM_SETFONT, (WPARAM)font, FALSE);
        }
        SetCheck(dlg, IDC_COLORSYNC, opts->colorSync);
        SetCheck(dlg, IDC_ACCENT, opts->colorSyncAccent);
        SetCheck(dlg, IDC_AVATARS, opts->roundedAvatars);
        SetCheck(dlg, IDC_POLICY, opts->policyTemplates);
        EnableWindow(GetDlgItem(dlg, IDC_ACCENT), opts->colorSync);
        SetFocus(GetDlgItem(dlg, IDOK));
        return FALSE;
    }
    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDC_COLORSYNC:
            EnableWindow(GetDlgItem(dlg, IDC_ACCENT), GetCheck(dlg, IDC_COLORSYNC));
            return TRUE;
        case IDOK:
        {
            auto* opts = (InstallOptions*)GetWindowLongPtrW(dlg, DWLP_USER);
            opts->colorSync = GetCheck(dlg, IDC_COLORSYNC);
            opts->colorSyncAccent = GetCheck(dlg, IDC_ACCENT);
            opts->roundedAvatars = GetCheck(dlg, IDC_AVATARS);
            opts->policyTemplates = GetCheck(dlg, IDC_POLICY);
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

// empty DLGTEMPLATE + font, controls get made in WM_INITDIALOG
std::vector<WORD> BuildTemplate()
{
    std::vector<WORD> t(sizeof(DLGTEMPLATE) / sizeof(WORD), 0);
    auto* dt = (DLGTEMPLATE*)t.data();
    dt->style = DS_MODALFRAME | DS_CENTER | DS_SETFONT | WS_POPUP | WS_CAPTION | WS_SYSMENU;
    dt->cdit = 0;
    dt->cx = 262;
    dt->cy = 134;
    t.push_back(0);  // no menu
    t.push_back(0);  // default class
    for (const wchar_t* p = L"Advanced settings"; *p; ++p)
        t.push_back(*p);
    t.push_back(0);
    t.push_back(9);  // point size
    for (const wchar_t* p = L"Segoe UI"; *p; ++p)
        t.push_back(*p);
    t.push_back(0);
    return t;
}
}

bool ShowAdvancedSettings(HWND owner, InstallOptions* opts)
{
    if (!opts)
        return false;
    std::vector<WORD> tmpl = BuildTemplate();
    InstallOptions work = *opts;
    const INT_PTR r = DialogBoxIndirectParamW(GetModuleHandleW(nullptr), (LPCDLGTEMPLATEW)tmpl.data(),
                                              owner, DlgProc, (LPARAM)&work);
    if (r != IDOK)
        return false;
    *opts = work;
    return true;
}
}
