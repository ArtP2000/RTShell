// RTShell - shared helpers (logging, registry, asset locations, version gate)
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <string>
#include <vector>

namespace rt
{
// logging: %ProgramData%\RTShell\logs\logs, plus OutputDebugString
void LogInit(const wchar_t* tag);
void Log(const wchar_t* fmt, ...);
void LogShutdown();

// registry keys used by rtu3 (from whatever i've gathered during RE) and other crap used by RTShell itself
extern const wchar_t* const kAdvancedKey;    
extern const wchar_t* const kExplorerKey;   
extern const wchar_t* const kStartPageKey;   
extern const wchar_t* const kStateStoreKey; 
extern const wchar_t* const kAccentKey;      
extern const wchar_t* const kRTShellKey;     

bool RegReadDword(HKEY root, const wchar_t* sub, const wchar_t* name, DWORD* out);
bool RegWriteDword(HKEY root, const wchar_t* sub, const wchar_t* name, DWORD value);
bool RegDeleteValue(HKEY root, const wchar_t* sub, const wchar_t* name);
std::wstring RegReadString(HKEY root, const wchar_t* sub, const wchar_t* name);
bool RegWriteString(HKEY root, const wchar_t* sub, const wchar_t* name, const std::wstring& value);

// enable switch: HKCU\....\Explorer\Advanced\EnableStartMenu (kinda like RTu3 behaviour, tho instead of AllowRTEnchancements we use ts)
bool IsStartMenuEnabled();

// Components chosen in the installer's Advanced settings (HKLM\SOFTWARE\RTShell,
// DWORD, missing = on): ColorSync, ColorSyncAccent, RoundedAvatars.
bool FeatureEnabled(const wchar_t* name);
bool SetStartMenuEnabled(bool on);
// Start menu on => sign-in goes to the desktop (OpenAtLogon=0); called at explorer start.
void EnforceDesktopAtLogon();

// files the installer pulled from the iso/kb
struct Assets
{
    std::wstring installDir;  // normally %ProgramFiles%\RTShell
    std::wstring explorerMui;  // explorer.exe.mui (RT 8.1 Update 3)
    std::wstring twinuiMui;  // twinui.dll.mui (RT 8.1 Update 3)
    std::wstring shell32Mui;  // shell32.dll.mui (RT 8.1 Update 3)
    std::wstring theme;  // aero.msstyles (ARM 9600 image)
    std::wstring searchDll;  // Windows.UI.Search.dll (build 9785)
    std::wstring searchPri;  // Windows.UI.Search.pri (build 9785)
    std::wstring searchLangPri;  // Windows.UI.Search.<lang>.pri
    std::wstring searchPriRt;  // Windows.UI.Search.pri (RT 8.1 Update 3)
    std::wstring searchLangPriRt;  // Windows.UI.Search.<lang>.pri (RT 8.1 Update 3)
    std::wstring wincorlib;  // optional wincorlib.dll (build 9785)
};
const Assets& GetAssets();
void ReloadAssets();

// misc
std::wstring ProgramDataDir();                 // %ProgramData%\RTShell (created)
std::wstring ModuleFileVersion(const wchar_t* path, VS_FIXEDFILEINFO* fixed = nullptr);
std::wstring SystemFile(const wchar_t* name);  // %SystemRoot%\System32\<name>

// RT code is only present in twinui 6.3.9600.17xxx and newer.
bool TwinUiVersionSupported(std::wstring* versionOut = nullptr);

std::wstring CurrentProcessName();
bool IsProcessElevated();
bool EnableDebugPrivilege();

// trustedinstaller owned system files (PolicyDefinitions). backup keeps the old file + its sddl,
// or a .new marker if there was nothing there
bool ReplaceProtectedFile(const std::wstring& dst, const std::wstring& src, const std::wstring& backup);
// puts back everything under backupRoot (mirrors targetRoot) and deletes the backup
int RestoreProtectedFiles(const std::wstring& backupRoot, const std::wstring& targetRoot);
std::wstring PolicyBackupDir();  // %ProgramData%\RTShell\backup\PolicyDefinitions
std::wstring PolicyDefinitionsDir();  // %SystemRoot%\PolicyDefinitions
}  // namespace rt
