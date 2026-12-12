// setup shared stuff (wizard, stub, install/extract)
#pragma once

#include <windows.h>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace setup
{
// files rtshell needs from the users iso / kb, where they come from and where they go
struct AssetSpec
{
    const wchar_t* destRel;  // e.g. assets\twinui.dll.mui
    const wchar_t* fromWim;  // path in install.wim (9785)
    const wchar_t* fromCab;  // name in the kb cab (arm)
    bool required;  // false = optional
    const wchar_t* label;
    // per language, install copies only the pcs display language
    bool perLang = false;
};

const std::vector<AssetSpec>& Assets();
bool IsPerLang(const AssetSpec& a);
const wchar_t* const kLangsDir = L"langs";
// display language of this pc, e.g. pl-PL
std::wstring UiLanguageName();

// payload: [u32 nameLen][name][u64 dataLen][data]..., footer [u64 offset]["RTSHELL1"]
bool PayloadWriteDir(const std::wstring& dir, const std::wstring& outFile);
bool PayloadAppendDir(const std::wstring& dir, const std::wstring& existingFile);
bool PayloadUnpackTo(const std::wstring& archiveFile, uint64_t offset, const std::wstring& destDir);
bool PayloadFindInSelf(std::wstring* selfPath, uint64_t* offset);

struct ExtractInputs
{
    std::wstring isoPath;  // 9785 iso
    std::wstring kbPackage;  // KB3033055 arm .msu/.cab
    std::function<void(int)> progress;  // 0..100, called from the extract thread
};
bool ExtractAll(const ExtractInputs& in, const std::wstring& stagingDir,
                std::vector<std::wstring>* produced, std::vector<std::wstring>* missing,
                std::wstring* log);

bool MountIsoAndFindWim(const std::wstring& iso, std::wstring* wimPath, std::wstring* mountLetter);
void UnmountIso(const std::wstring& iso);
bool WimExtractFile(const std::wstring& wim, int imageIndex, const std::wstring& pathInImage,
                    const std::wstring& destFile);

// optional components (advanced settings), DWORDs in HKLM\SOFTWARE\RTShell
struct InstallOptions
{
    bool colorSync = true;  // start color follows window color
    bool colorSyncAccent = true;  // + accent
    bool roundedAvatars = true;  // round avatars
    bool policyTemplates = true;  // rtu3 startmenu.admx/adml into PolicyDefinitions
};
bool ShowAdvancedSettings(HWND owner, InstallOptions* opts);

bool InstallFrom(const std::wstring& payloadAssetsDir, const std::wstring& binariesDir,
                 const InstallOptions& opts, std::wstring* log);

std::wstring DefaultInstallDir();  // %ProgramFiles%\RTShell
// install log + restart offer (service hooks explorer/logonui at start so they need a restart)
void FinishInstall(HWND owner, const std::wstring& log);

// 8.1 / 2012 R2 only, with the explorer/twinui/authui versions the rva map was made from
bool IsWindows81(std::wstring* detected = nullptr);  // e.g. Windows 10 Pro (10.0.19045)
struct FileVersionMismatch
{
    std::wstring name;
    std::wstring path;
    std::wstring found;  // empty if missing
    std::wstring required;
};
std::vector<FileVersionMismatch> RequiredFileVersionMismatches();  // empty = all good
// wrong os = no. wrong versions = explain + skip option with a 10s countdown
bool CheckInstallPrerequisites(HWND owner);

// RTShell.ico, small (title bar) or big (alt+tab)
inline HICON AppIcon(bool smallIcon)
{
    static HICON s_icons[2] = {};
    HICON& h = s_icons[smallIcon ? 1 : 0];
    if (!h)
        h = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON,
                              GetSystemMetrics(smallIcon ? SM_CXSMICON : SM_CXICON),
                              GetSystemMetrics(smallIcon ? SM_CYSMICON : SM_CYICON), LR_DEFAULTCOLOR);
    return h;
}
inline void SetAppIcon(HWND hwnd)
{
    SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)AppIcon(true));
    SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)AppIcon(false));
}
}
