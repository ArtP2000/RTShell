#include "setup/setup.h"
#include "common/rt_common.h"
#include "rtshell_version.h"

#include <shlwapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdarg.h>

#pragma comment(lib, "shlwapi.lib")

namespace setup
{
// files rtshell needs, pulled out by the wizard
const std::vector<AssetSpec>& Assets()
{
    // fromWim = path in 9785 install.wim, fromCab = suffix match in the kb
    static const std::vector<AssetSpec> a = {
        {L"assets\\Windows.UI.Search.dll", L"\\Windows\\System32\\Windows.UI.Search.dll", nullptr,
         false, L"Start-menu search pane (build 9785)"},
        // fromWim can be several paths split by |, {lang} = system lang then en-US
        {L"assets\\Windows.UI.Search.pri",
         L"\\Windows\\SystemResources\\Windows.UI.Search\\Windows.UI.Search.pri|"
         L"\\Windows\\System32\\Windows.UI.Search.pri",
         nullptr, false, L"Search pane resources (build 9785)"},
        {L"assets\\{lang}\\Windows.UI.Search.pri",
         L"\\Windows\\SystemResources\\Windows.UI.Search\\pris\\Windows.UI.Search.{lang}.pri|"
         L"\\Windows\\SystemResources\\Windows.UI.Search\\{lang}\\Windows.UI.Search.pri|"
         L"\\Windows\\System32\\{lang}\\Windows.UI.Search.pri",
         nullptr, false, L"Search pane strings (build 9785)"},
        // rtu3 pair (KB3033055 arm), ! = prefer the neutral copy
        {L"assets\\rt\\Windows.UI.Search.pri", nullptr, L"!Windows.UI.Search.pri", false,
         L"Search pane resources (RT 8.1 Update 3)"},
        {L"assets\\rt\\{lang}\\Windows.UI.Search.pri", nullptr, L"Windows.UI.Search.{lang}.pri",
         false, L"Search pane strings (RT 8.1 Update 3)"},
        {L"assets\\wincorlib.dll", L"\\Windows\\System32\\wincorlib.dll", nullptr, false,
         L"Search pane dependency (optional)"},
        // rt .mui files: every language gets extracted, install picks the pcs one
        {L"assets\\explorer.exe.mui", nullptr, L"explorer.exe.mui", false,
         L"RT Start-menu strings + Taskbar tab (explorer.exe.mui)", true},
        {L"assets\\shell32.dll.mui", nullptr, L"shell32.dll.mui", false,
         L"RT Customize Start Menu strings (shell32.dll.mui)", true},
        {L"assets\\twinui.dll.mui", nullptr, L"twinui.dll.mui", false,
         L"RT Start-menu strings (twinui.dll.mui)", true},
        {L"assets\\aero.msstyles", nullptr, L"aero.msstyles", false,
         L"Inactive Start-menu visual style (aero.msstyles)"},
        // theme names, must sit in assets\<lang>\ next to the msstyles
        {L"assets\\{lang}\\aero.msstyles.mui", nullptr, L"aero.msstyles.mui", false,
         L"Inactive Start-menu visual style strings (aero.msstyles.mui)", true},
        // rtu3 gpedit templates for the menu
        {L"assets\\policy\\startmenu.admx", nullptr, L"!startmenu.admx", false,
         L"RT Start menu Group Policy template (startmenu.admx)"},
        {L"assets\\policy\\{lang}\\startmenu.adml", nullptr, L"startmenu.adml", false,
         L"RT Start menu Group Policy strings (startmenu.adml)", true},
    };
    return a;
}

bool IsPerLang(const AssetSpec& a)
{
    return a.perLang || (a.destRel && wcsstr(a.destRel, L"{lang}"));
}

std::wstring UiLanguageName()
{
    wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
    if (LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), name,
                         ARRAYSIZE(name), 0))
        return name;
    if (GetUserDefaultLocaleName(name, ARRAYSIZE(name)))
        return name;
    return L"en-US";
}

std::wstring DefaultInstallDir()
{
    wchar_t buf[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, 0, buf)))
        return L"C:\\Program Files\\RTShell";
    std::wstring d = buf;
    d += L"\\RTShell";
    return d;
}
    static const char kMagic[8] = {'R', 'T', 'S', 'H', 'E', 'L', 'L', '1'};

// RTSHELLLLLLL !!11
// ⠀⠀⠀⠀⠀⠀⠀⣠⣤⣤⣤⡤⢤⣤⣤⣤⣤⣤⣄⣀⣀⡀⠀⠀⠀⠀⠀⠀⠀⠀
// ⠀⠀⠀⠀⠀⣠⣿⡿⣟⠯⡒⢯⣽⣓⣒⢾⣯⣭⣿⣿⠿⠭⠭⣯⣷⣦⡀⠀⠀⠀
// ⠀⠀⠀⠀⣰⣿⣯⣞⣕⣽⠾⠿⠿⠿⢿⣏⣿⣿⣿⡗⣽⣿⣿⣷⡝⣿⣿⡆⠀⠀
// ⠀⠀⠀⣀⣛⠛⢿⣛⢝⢁⣀⣀⣀⠓⠶⠈⣿⣿⡿⠗⠉⠁⢀⣀⣹⣛⣛⣳⢄⠀
// ⠀⡔⡾⢁⣴⡆⢦⣬⣙⣛⣋⣤⣿⣿⣷⣾⣿⣿⣿⡆⢿⣿⡟⠻⠛⡉⣍⣲⢱⠁
// ⠀⣇⣇⢸⣉⡀⢦⣌⡙⠻⠿⣯⣭⣥⠡⡤⠿⢿⣿⣿⡆⠉⡻⢿⣿⠇⢻⣟⠼⠀
// ⠀⠈⠪⣴⣿⣧⡀⢉⠛⠘⢶⣦⣬⠉⣀⠓⠿⠿⠯⢉⣴⠿⠿⠓⡁⡄⠀⣿⠃⠀
// ⠀⠀⠀⠙⣿⣿⣷⣌⠻⢠⣤⣀⠉⠐⠛⠿⠿⠰⠶⠦⠰⠶⠇⠘⠃⠁⠀⣿⠀⠀
// ⠀⠀⠀⠀⠘⢿⣿⣿⣷⣌⠻⢿⠇⣼⣶⣦⡄⣄⣀⡀⢀⡀⢀⡀⡀⠀⢠⣿⠀⠀
// ⠀⠀⠀⠀⠀⠀⠙⠯⣛⠭⣻⠶⣬⣉⣛⠛⠃⠿⠿⠃⠿⠃⠚⣀⣁⣤⣾⣿⡀⠀
// ⠀⠀⠀⠀⠀⠀⠀⠀⠀⠙⠒⠯⣶⣋⡽⢛⣿⣯⣿⣭⣭⡿⢿⣿⣻⣾⢟⣿⡇⠀
// ⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠉⠛⠿⠿⣶⣾⣿⣿⣿⣭⣭⣭⣶⣿⡿⠁⠀
// ⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠉⠙⠛⠛⠛⠛⠋⠁⠀⠀⠀

static void WriteU32(HANDLE h, uint32_t v)
{
    DWORD w;
    WriteFile(h, &v, 4, &w, nullptr);
}
static void WriteU64(HANDLE h, uint64_t v)
{
    DWORD w;
    WriteFile(h, &v, 8, &w, nullptr);
}

static bool WriteOneFile(HANDLE out, const std::wstring& diskPath, const std::string& storedName)
{
    HANDLE in = CreateFileW(diskPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (in == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER sz = {};
    GetFileSizeEx(in, &sz);
    WriteU32(out, (uint32_t)storedName.size());
    DWORD w;
    WriteFile(out, storedName.data(), (DWORD)storedName.size(), &w, nullptr);
    WriteU64(out, (uint64_t)sz.QuadPart);
    std::vector<char> buf(1 << 20);
    for (;;)
    {
        DWORD got = 0;
        if (!ReadFile(in, buf.data(), (DWORD)buf.size(), &got, nullptr) || got == 0)
            break;
        WriteFile(out, buf.data(), got, &w, nullptr);
    }
    CloseHandle(in);
    return true;
}

static std::string ToUtf8(const std::wstring& w)
{
    if (w.empty())
        return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}
static std::wstring FromUtf8(const std::string& s)
{
    if (s.empty())
        return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

static void RecurseAdd(HANDLE out, const std::wstring& root, const std::wstring& rel)
{
    std::wstring dir = root;
    if (!rel.empty())
        dir += L"\\" + rel;
    std::wstring pat = dir + L"\\*";
    WIN32_FIND_DATAW fd = {};
    HANDLE f = FindFirstFileW(pat.c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
            continue;
        std::wstring childRel = rel.empty() ? fd.cFileName : rel + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            RecurseAdd(out, root, childRel);
        else
        {
            std::string stored = ToUtf8(childRel);
            for (char& c : stored)
                if (c == '\\')
                    c = '/';
            WriteOneFile(out, root + L"\\" + childRel, stored);
        }
    } while (FindNextFileW(f, &fd));
    FindClose(f);
}

bool PayloadWriteDir(const std::wstring& dir, const std::wstring& outFile)
{
    HANDLE out = CreateFileW(outFile.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER start = {};
    SetFilePointerEx(out, {}, &start, FILE_CURRENT);
    RecurseAdd(out, dir, L"");
    WriteU32(out, 0);  // end
    LARGE_INTEGER pos = {};
    SetFilePointerEx(out, {}, &pos, FILE_CURRENT);
    WriteU64(out, (uint64_t)start.QuadPart);
    DWORD w;
    WriteFile(out, kMagic, 8, &w, nullptr);
    CloseHandle(out);
    return true;
}

bool PayloadAppendDir(const std::wstring& dir, const std::wstring& existingFile)
{
    HANDLE out = CreateFileW(existingFile.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER end = {};
    SetFilePointerEx(out, {}, &end, FILE_END);  // payload starts after the stub image
    RecurseAdd(out, dir, L"");
    WriteU32(out, 0);
    WriteU64(out, (uint64_t)end.QuadPart);
    DWORD w;
    WriteFile(out, kMagic, 8, &w, nullptr);
    CloseHandle(out);
    return true;
}

bool PayloadUnpackTo(const std::wstring& archiveFile, uint64_t offset, const std::wstring& destDir)
{
    HANDLE in = CreateFileW(archiveFile.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (in == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)offset;
    SetFilePointerEx(in, li, nullptr, FILE_BEGIN);
    SHCreateDirectoryExW(nullptr, destDir.c_str(), nullptr);
    bool ok = true;
    for (;;)
    {
        uint32_t nameLen = 0;
        DWORD got = 0;
        if (!ReadFile(in, &nameLen, 4, &got, nullptr) || got != 4 || nameLen == 0)
            break;
        std::string name(nameLen, '\0');
        ReadFile(in, name.data(), nameLen, &got, nullptr);
        uint64_t dataLen = 0;
        ReadFile(in, &dataLen, 8, &got, nullptr);

        std::wstring rel = FromUtf8(name);
        for (wchar_t& c : rel)
            if (c == L'/')
                c = L'\\';
        std::wstring full = destDir + L"\\" + rel;
        std::wstring parent = full.substr(0, full.find_last_of(L'\\'));
        SHCreateDirectoryExW(nullptr, parent.c_str(), nullptr);

        HANDLE out = CreateFileW(full.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        if (out == INVALID_HANDLE_VALUE)
        {
            ok = false;
            break;
        }
        std::vector<char> buf(1 << 20);
        uint64_t left = dataLen;
        while (left)
        {
            DWORD chunk = (DWORD)(left < buf.size() ? left : buf.size());
            if (!ReadFile(in, buf.data(), chunk, &got, nullptr) || got == 0)
                break;
            DWORD w;
            WriteFile(out, buf.data(), got, &w, nullptr);
            left -= got;
        }
        CloseHandle(out);
    }
    CloseHandle(in);
    return ok;
}

bool PayloadFindInSelf(std::wstring* selfPath, uint64_t* offset)
{
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    HANDLE in = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
    if (in == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER sz = {};
    GetFileSizeEx(in, &sz);
    if (sz.QuadPart < 16)
    {
        CloseHandle(in);
        return false;
    }
    LARGE_INTEGER foot;
    foot.QuadPart = sz.QuadPart - 16;
    SetFilePointerEx(in, foot, nullptr, FILE_BEGIN);
    uint64_t off = 0;
    char magic[8] = {};
    DWORD got = 0;
    ReadFile(in, &off, 8, &got, nullptr);
    ReadFile(in, magic, 8, &got, nullptr);
    CloseHandle(in);
    if (memcmp(magic, kMagic, 8) != 0)
        return false;
    if (selfPath)
        *selfPath = path;
    if (offset)
        *offset = off;
    return true;
}

static void Appendf(std::wstring* log, const wchar_t* fmt, ...)
{
    if (!log)
        return;
    wchar_t buf[512];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _TRUNCATE, fmt, ap);
    va_end(ap);
    *log += buf;
    *log += L"\r\n";
}

static bool CopyTreeInto(const std::wstring& srcRoot, const std::wstring& dstRoot)
{
    std::wstring pat = srcRoot + L"\\*";
    WIN32_FIND_DATAW fd = {};
    HANDLE f = FindFirstFileW(pat.c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE)
        return true;  // nothing to copy
    SHCreateDirectoryExW(nullptr, dstRoot.c_str(), nullptr);
    bool ok = true;
    do
    {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
            continue;
        std::wstring s = srcRoot + L"\\" + fd.cFileName;
        std::wstring d = dstRoot + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            ok &= CopyTreeInto(s, d);
        else
            ok &= CopyFileW(s.c_str(), d.c_str(), FALSE) != 0;
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    return ok;
}

// stop the service, move a locked dll aside
void StopRTShellService()
{
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm)
        return;
    if (SC_HANDLE s = OpenServiceW(scm, L"RTShell", SERVICE_STOP | SERVICE_QUERY_STATUS))
    {
        SERVICE_STATUS st = {};
        ControlService(s, SERVICE_CONTROL_STOP, &st);
        for (int i = 0; i < 50 && QueryServiceStatus(s, &st) && st.dwCurrentState != SERVICE_STOPPED;
             i++)
            Sleep(100);
        CloseServiceHandle(s);
    }
    CloseServiceHandle(scm);
}

void MoveAsideIfLocked(const std::wstring& path)
{
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES || DeleteFileW(path.c_str()))
        return;
    wchar_t suffix[32];
    swprintf_s(suffix, L".%lu.old", GetTickCount());
    const std::wstring old = path + suffix;
    if (MoveFileExW(path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING))
        MoveFileExW(old.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
}

// wipe the old install folder, locked files get renamed to .old and deleted at reboot
static void ClearInstalledTree(const std::wstring& dir)
{
    WIN32_FIND_DATAW fd = {};
    HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
            continue;
        const std::wstring p = dir + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            ClearInstalledTree(p);
            RemoveDirectoryW(p.c_str());  // stays while an .old is in it
        }
        else if (!StrStrIW(fd.cFileName, L".old"))
        {
            SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
            MoveAsideIfLocked(p);
        }
    } while (FindNextFileW(f, &fd));
    FindClose(f);
}

static std::wstring ExpandLangTag(const wchar_t* tmpl, const std::wstring& lang)
{
    std::wstring r = tmpl;
    for (size_t p; (p = r.find(L"{lang}")) != std::wstring::npos;)
        r.replace(p, 6, lang);
    return r;
}

static std::wstring PrimaryTag(const std::wstring& lang)  // pt-BR -> pt
{
    return lang.substr(0, lang.find(L'-'));
}

static void InstallLanguageAssets(const std::wstring& payloadRoot, const std::wstring& installDir,
                                  std::wstring* log)
{
    const std::wstring langsRoot = payloadRoot + L"\\" + kLangsDir;
    std::vector<std::wstring> langs;
    {
        WIN32_FIND_DATAW fd = {};
        HANDLE f = FindFirstFileW((langsRoot + L"\\*").c_str(), &fd);
        if (f != INVALID_HANDLE_VALUE)
        {
            do
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != L'.')
                    langs.push_back(fd.cFileName);
            while (FindNextFileW(f, &fd));
            FindClose(f);
        }
    }
    const std::wstring ui = UiLanguageName();
    if (langs.empty())
    {
        Appendf(log, L"  Language files: none in this installer (built by an older setup?)");
        return;
    }
    std::wstring all;
    for (const auto& l : langs)
        all += (all.empty() ? L"" : L", ") + l;
    Appendf(log, L"  Display language: %s; languages in this installer: %s", ui.c_str(),
            all.c_str());

    for (const AssetSpec& a : Assets())
    {
        if (!IsPerLang(a))
            continue;
        auto has = [&](const std::wstring& l) {
            return PathFileExistsW(
                       (langsRoot + L"\\" + l + L"\\" + ExpandLangTag(a.destRel, l)).c_str()) != FALSE;
        };
        // this pcs language, same lang other region, english, whatever
        std::wstring pick;
        for (const auto& l : langs)
            if (!_wcsicmp(l.c_str(), ui.c_str()) && has(l))
                pick = l;
        if (pick.empty())
            for (const auto& l : langs)
                if (!_wcsicmp(PrimaryTag(l).c_str(), PrimaryTag(ui).c_str()) && has(l))
                {
                    pick = l;
                    break;
                }
        if (pick.empty())
            for (const auto& l : langs)
                if (!_wcsicmp(l.c_str(), L"en-US") && has(l))
                    pick = l;
        if (pick.empty())
            for (const auto& l : langs)
                if (has(l))
                {
                    pick = l;
                    break;
                }
        if (pick.empty())
        {
            Appendf(log, L"  WARNING: %s - not in this installer", a.label);
            continue;
        }

        std::vector<std::wstring> copyLangs = {pick};
        // {lang} folders: keep english too as fallback
        if (wcsstr(a.destRel, L"{lang}") && _wcsicmp(pick.c_str(), L"en-US") != 0 && has(L"en-US"))
            copyLangs.push_back(L"en-US");
        for (const auto& l : copyLangs)
        {
            const std::wstring rel = ExpandLangTag(a.destRel, l);
            const std::wstring src = langsRoot + L"\\" + l + L"\\" + rel;
            const std::wstring dst = installDir + L"\\" + rel;
            SHCreateDirectoryExW(nullptr, dst.substr(0, dst.find_last_of(L'\\')).c_str(), nullptr);
            MoveAsideIfLocked(dst);  // explorer keeps the rt muis open
            if (CopyFileW(src.c_str(), dst.c_str(), FALSE))
                Appendf(log, L"  %s: %s%s", a.label, l.c_str(),
                        _wcsicmp(l.c_str(), ui.c_str()) && l == pick ? L" (closest to the display language)" : L"");
            else
                Appendf(log, L"  WARNING: could not copy %s (err %lu)", rel.c_str(), GetLastError());
        }
    }
}

// rtu3 startmenu.admx uses a few "8.1 Update2" supportedOn ids x64s windows.admx might not have,
// so they get defined in our own namespace or gpedit throws errors
struct SupportedU2
{
    const char* id;
    const char* text;
};
const SupportedU2 kSupportedU2[] = {
    {"SUPPORTED_Windows7To2kAndWindows8_1Update2", "Windows 2000 to Windows 7, and Windows 8.1 Update 3"},
    {"SUPPORTED_Windows7ToVistaAndWindows8_1Update2", "Windows Vista to Windows 7, and Windows 8.1 Update 3"},
    {"SUPPORTED_Windows7ToXPAndWindows8_1Update2", "Windows XP to Windows 7, and Windows 8.1 Update 3"},
    {"SUPPORTED_Windows_6_3_Update2", "At least Windows 8.1 Update 3"},
};

static bool ReadBytes(const std::wstring& path, std::string* out)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    const DWORD size = GetFileSize(f, nullptr);
    out->resize(size);
    DWORD rd = 0;
    const bool ok = size != INVALID_FILE_SIZE && (!size || ReadFile(f, &(*out)[0], size, &rd, nullptr)) && rd == size;
    CloseHandle(f);
    return ok;
}

static bool WriteBytes(const std::wstring& path, const std::string& data)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    DWORD wr = 0;
    const bool ok = WriteFile(f, data.data(), (DWORD)data.size(), &wr, nullptr) && wr == data.size();
    CloseHandle(f);
    return ok;
}

static void PatchAdmx(const std::wstring& path)
{
    std::string s;
    if (!ReadBytes(path, &s) || s.find("startmenu:SUPPORTED_") != std::string::npos)
        return;
    std::string defs = "  <supportedOn>\r\n    <definitions>\r\n";
    for (const auto& u : kSupportedU2)
    {
        const std::string from = std::string("windows:") + u.id, to = std::string("startmenu:") + u.id;
        for (size_t p; (p = s.find(from)) != std::string::npos;)
            s.replace(p, from.size(), to);
        defs += std::string("      <definition name=\"") + u.id + "\" displayName=\"$(string." + u.id + ")\" />\r\n";
    }
    defs += "    </definitions>\r\n  </supportedOn>\r\n";
    const size_t res = s.find("<resources");
    const size_t end = res == std::string::npos ? res : s.find("/>", res);
    if (end == std::string::npos)
        return;
    const size_t eol = s.find('\n', end);
    s.insert(eol == std::string::npos ? end + 2 : eol + 1, defs);
    WriteBytes(path, s);
}

static void PatchAdml(const std::wstring& path)
{
    std::string s;
    if (!ReadBytes(path, &s) || s.find(kSupportedU2[0].id) != std::string::npos)
        return;
    const size_t p = s.find("<stringTable>");
    if (p == std::string::npos)
        return;
    std::string add = "\r\n";
    for (const auto& u : kSupportedU2)
        add += std::string("      <string id=\"") + u.id + "\">" + u.text + "</string>\r\n";
    s.insert(p + 13, add);
    WriteBytes(path, s);
}

// language we dont ship: keep our english adml but take every string windows already has translated
// (same string ids in the 8.1 original), so gpedit isnt half english on a polish system
static bool MergeLocalizedAdml(const std::string& ours, const std::string& orig, std::string* out)
{
    *out = ours;
    bool any = false;
    size_t pos = 0;
    while ((pos = out->find("<string id=\"", pos)) != std::string::npos)
    {
        const size_t idBeg = pos + 12, idEnd = out->find('"', idBeg);
        const size_t tBeg = out->find('>', idEnd), tEnd = out->find("</string>", idEnd);
        if (idEnd == std::string::npos || tBeg == std::string::npos || tEnd == std::string::npos || tBeg > tEnd)
            break;
        const std::string key = "<string id=\"" + out->substr(idBeg, idEnd - idBeg) + "\"";
        const size_t o = orig.find(key);
        size_t next = tEnd;
        if (o != std::string::npos)
        {
            const size_t ob = orig.find('>', o), oe = orig.find("</string>", o);
            if (ob != std::string::npos && oe != std::string::npos && ob < oe)
            {
                const std::string t = orig.substr(ob + 1, oe - ob - 1);
                out->replace(tBeg + 1, tEnd - tBeg - 1, t);
                next = tBeg + 1 + t.size();
                any = true;
            }
        }
        pos = next;
    }
    return any;
}

// gpedit templates: startmenu.admx + adml for every language PolicyDefinitions has (ours or english,
// the old strings wouldnt match the new admx). originals go to ProgramData\RTShell\backup
static void InstallPolicyTemplates(const std::wstring& dir, bool on, std::wstring* log)
{
    const std::wstring pol = rt::PolicyDefinitionsDir(), bak = rt::PolicyBackupDir();
    if (!on)
    {
        if (const int n = rt::RestoreProtectedFiles(bak, pol))
            Appendf(log, L"  Group Policy templates: %d original file(s) restored", n);
        return;
    }
    const std::wstring src = dir + L"\\assets\\policy";
    if (!PathFileExistsW((src + L"\\startmenu.admx").c_str()))
    {
        Appendf(log, L"  Group Policy templates: not in this installer");
        return;
    }
    PatchAdmx(src + L"\\startmenu.admx");
    std::vector<std::wstring> ours;
    {
        WIN32_FIND_DATAW fd = {};
        HANDLE f = FindFirstFileW((src + L"\\*").c_str(), &fd);
        if (f != INVALID_HANDLE_VALUE)
        {
            do
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != L'.')
                {
                    ours.push_back(fd.cFileName);
                    PatchAdml(src + L"\\" + fd.cFileName + L"\\startmenu.adml");
                }
            while (FindNextFileW(f, &fd));
            FindClose(f);
        }
    }
    if (!rt::ReplaceProtectedFile(pol + L"\\startmenu.admx", src + L"\\startmenu.admx",
                                  bak + L"\\startmenu.admx"))
    {
        Appendf(log, L"  WARNING: could not replace startmenu.admx (err %lu)", GetLastError());
        return;
    }
    int langs = 0;
    WIN32_FIND_DATAW fd = {};
    HANDLE f = FindFirstFileW((pol + L"\\*").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.')
                continue;
            const std::wstring lang = fd.cFileName;
            if (!PathFileExistsW((pol + L"\\" + lang + L"\\startmenu.adml").c_str()))
                continue;
            std::wstring from;
            for (const auto& o : ours)
                if (!_wcsicmp(o.c_str(), lang.c_str()))
                    from = src + L"\\" + o + L"\\startmenu.adml";
            if (from.empty() || !PathFileExistsW(from.c_str()))
            {
                from = src + L"\\en-US\\startmenu.adml";
                // original of this language: our backup if an earlier install already replaced it
                std::wstring orig = bak + L"\\" + lang + L"\\startmenu.adml";
                if (!PathFileExistsW(orig.c_str()))
                    orig = pol + L"\\" + lang + L"\\startmenu.adml";
                std::string en, loc, merged;
                if (ReadBytes(from, &en) && ReadBytes(orig, &loc) && MergeLocalizedAdml(en, loc, &merged))
                {
                    const std::wstring tmp = src + L"\\merged-" + lang + L".adml";
                    if (WriteBytes(tmp, merged))
                        from = tmp;
                }
            }
            if (!PathFileExistsW(from.c_str()))
                continue;
            if (rt::ReplaceProtectedFile(pol + L"\\" + lang + L"\\startmenu.adml", from,
                                         bak + L"\\" + lang + L"\\startmenu.adml"))
                ++langs;
            else
                Appendf(log, L"  WARNING: could not replace %s\\startmenu.adml (err %lu)", lang.c_str(),
                        GetLastError());
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    Appendf(log, L"  Group Policy templates: startmenu.admx + %d language(s)", langs);
}

bool InstallFrom(const std::wstring& payloadAssetsDir, const std::wstring& binariesDir,
                 const InstallOptions& opts, std::wstring* log)
{
    const std::wstring dir = DefaultInstallDir();
    Appendf(log, L"Installing to %s", dir.c_str());
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);

    // 1) bins
    StopRTShellService();
    const wchar_t* bins[] = {L"rtshell.exe", L"rtshell_hook.dll"};
    for (const wchar_t* b : bins)
    {
        std::wstring s = binariesDir + L"\\" + b;
        std::wstring d = dir + L"\\" + b;
        MoveAsideIfLocked(d);
        if (CopyFileW(s.c_str(), d.c_str(), FALSE))
            Appendf(log, L"  %s", b);
        else
            Appendf(log, L"  WARNING: could not copy %s (err %lu)", b, GetLastError());
    }

    // 2) assets, old ones wiped first so whats not in this installer stays out
    std::wstring assetsDst = dir + L"\\assets";
    ClearInstalledTree(assetsDst);
    if (CopyTreeInto(payloadAssetsDir + L"\\assets", assetsDst))
        Appendf(log, L"  assets\\ copied");
    InstallLanguageAssets(payloadAssetsDir, dir, log);

    // 3) registry
    rt::RegWriteString(HKEY_LOCAL_MACHINE, rt::kRTShellKey, L"InstallDir", dir);
    Appendf(log, L"  HKLM\\SOFTWARE\\RTShell\\InstallDir set");
    // stamp is informational now, the dll applies the default layout only when the menu tile store doesnt exist yet
    DWORD oldStamp = 0;
    if (!rt::RegReadDword(HKEY_LOCAL_MACHINE, rt::kRTShellKey, L"DefaultLayoutStamp", &oldStamp) || !oldStamp)
    {
        rt::RegWriteDword(HKEY_LOCAL_MACHINE, rt::kRTShellKey, L"DefaultLayoutStamp",
                          (DWORD)(GetTickCount64() ^ GetCurrentProcessId()) | 1);
        Appendf(log, L"  default Start menu layout scheduled");
    }
    rt::RegWriteDword(HKEY_LOCAL_MACHINE, rt::kRTShellKey, L"ColorSync", opts.colorSync ? 1 : 0);
    rt::RegWriteDword(HKEY_LOCAL_MACHINE, rt::kRTShellKey, L"ColorSyncAccent",
                      opts.colorSync && opts.colorSyncAccent ? 1 : 0);
    rt::RegWriteDword(HKEY_LOCAL_MACHINE, rt::kRTShellKey, L"RoundedAvatars",
                      opts.roundedAvatars ? 1 : 0);
    rt::RegWriteDword(HKEY_LOCAL_MACHINE, rt::kRTShellKey, L"PolicyTemplates",
                      opts.policyTemplates ? 1 : 0);
    InstallPolicyTemplates(dir, opts.policyTemplates, log);
    Appendf(log, L"  Components: Start menu%s%s%s", opts.colorSync ? L", automatic color" : L"",
            opts.colorSync && opts.colorSyncAccent ? L" (+ accent)" : L"",
            opts.roundedAvatars ? L", circular account pictures" : L"");

    // programs and features -> rtshell.exe --uninstall
    {
        const wchar_t* key = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\RTShell";
        const std::wstring exe = L"\"" + dir + L"\\rtshell.exe\"";
        ULONGLONG bytes = 0;
        std::vector<std::wstring> stack = {dir};
        while (!stack.empty())
        {
            const std::wstring d = stack.back();
            stack.pop_back();
            WIN32_FIND_DATAW fd = {};
            HANDLE f = FindFirstFileW((d + L"\\*").c_str(), &fd);
            if (f == INVALID_HANDLE_VALUE)
                continue;
            do
            {
                if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
                    continue;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                    stack.push_back(d + L"\\" + fd.cFileName);
                else
                    bytes += ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            } while (FindNextFileW(f, &fd));
            FindClose(f);
        }
        rt::RegWriteString(HKEY_LOCAL_MACHINE, key, L"DisplayName", L"RTShell");
        rt::RegWriteString(HKEY_LOCAL_MACHINE, key, L"DisplayVersion", RTSHELL_VERSION_WSTR);
        rt::RegWriteString(HKEY_LOCAL_MACHINE, key, L"Publisher", L"lixkote");
        rt::RegWriteString(HKEY_LOCAL_MACHINE, key, L"DisplayIcon", dir + L"\\rtshell.exe,0");
        rt::RegWriteString(HKEY_LOCAL_MACHINE, key, L"InstallLocation", dir);
        rt::RegWriteString(HKEY_LOCAL_MACHINE, key, L"UninstallString", exe + L" --uninstall");
        rt::RegWriteString(HKEY_LOCAL_MACHINE, key, L"QuietUninstallString",
                           exe + L" --uninstall --quiet");
        rt::RegWriteDword(HKEY_LOCAL_MACHINE, key, L"EstimatedSize", (DWORD)(bytes / 1024));
        rt::RegWriteDword(HKEY_LOCAL_MACHINE, key, L"NoModify", 1);
        rt::RegWriteDword(HKEY_LOCAL_MACHINE, key, L"NoRepair", 1);
        Appendf(log, L"  Added to Programs and Features");
    }

    // 4) service, menu on, autostart fallback. nothing gets hooked till the next boot
    std::wstring agent = dir + L"\\rtshell.exe";
    STARTUPINFOW si = {sizeof(si)};
    PROCESS_INFORMATION pi = {};
    std::wstring cmd = L"\"" + agent + L"\" --enable --after-reboot";
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
    {
        WaitForSingleObject(pi.hProcess, 20000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        Appendf(log, L"  RTShell service installed, it will start after a restart");
    }
    else
    {
        Appendf(log, L"  WARNING: could not launch agent (err %lu)", GetLastError());
    }
    {
        bool svc = false;
        if (SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT))
        {
            if (SC_HANDLE sv = OpenServiceW(scm, L"RTShell", SERVICE_QUERY_CONFIG))
            {
                svc = true;
                CloseServiceHandle(sv);
            }
            CloseServiceHandle(scm);
        }
        if (!svc)
            Appendf(log, L"  WARNING: RTShell service is not installed");
    }
    Appendf(log, L"Done.");
    return true;
}

void FinishInstall(HWND owner, const std::wstring& log)
{
    const std::wstring text =
        log + L"\r\n\r\nRTShell will start after you restart Windows. Restart now?";
    if (MessageBoxW(owner, text.c_str(), L"RTShell",
                    MB_YESNO | MB_ICONINFORMATION | MB_DEFBUTTON1) != IDYES)
        return;
    HANDLE tok = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok))
    {
        TOKEN_PRIVILEGES tp = {};
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        if (LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid))
            AdjustTokenPrivileges(tok, FALSE, &tp, 0, nullptr, nullptr);
        CloseHandle(tok);
    }
    ExitWindowsEx(EWX_REBOOT, SHTDN_REASON_MAJOR_APPLICATION | SHTDN_REASON_MINOR_INSTALLATION |
                                  SHTDN_REASON_FLAG_PLANNED);
}
}
