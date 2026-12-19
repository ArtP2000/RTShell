#include "setup/setup.h"
#include "common/rt_common.h"

#include <shlwapi.h>
#include <shlobj.h>
#include <setupapi.h>
#include <virtdisk.h>
#include <string>
#include <vector>
#include <stdarg.h>
#include <cwctype>

#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "virtdisk.lib")

namespace setup
{
// VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT here so we dont need uuid.lib just for one guid
static const GUID kVendorMicrosoft = {
    0xEC984AEC, 0xA0F9, 0x47E9, {0x90, 0x1F, 0x71, 0x41, 0x5A, 0x66, 0x34, 0x5B}};

static void Log(std::wstring* log, const wchar_t* fmt, ...)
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

static bool EndsWithI(const std::wstring& s, const std::wstring& suffix)
{
    if (s.size() < suffix.size())
        return false;
    return _wcsicmp(s.c_str() + s.size() - suffix.size(), suffix.c_str()) == 0;
}

static std::wstring TempDir(const wchar_t* tag)
{
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    std::wstring d = std::wstring(tmp) + L"rtshell_" + tag;
    SHCreateDirectoryExW(nullptr, d.c_str(), nullptr);
    return d;
}

// iso mount via virtdisk, new drive letter = diff GetLogicalDrives before/after
static DWORD g_drivesBefore = 0;

bool MountIsoAndFindWim(const std::wstring& iso, std::wstring* wimPath, std::wstring* mountLetter)
{
    VIRTUAL_STORAGE_TYPE vst = {};
    vst.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_ISO;
    vst.VendorId = kVendorMicrosoft;

    HANDLE h = nullptr;
    OPEN_VIRTUAL_DISK_PARAMETERS op = {};
    op.Version = OPEN_VIRTUAL_DISK_VERSION_1;
    DWORD r = OpenVirtualDisk(&vst, iso.c_str(), VIRTUAL_DISK_ACCESS_READ, OPEN_VIRTUAL_DISK_FLAG_NONE,
                              &op, &h);
    if (r != ERROR_SUCCESS)
        return false;

    g_drivesBefore = GetLogicalDrives();
    ATTACH_VIRTUAL_DISK_PARAMETERS ap = {};
    ap.Version = ATTACH_VIRTUAL_DISK_VERSION_1;
    r = AttachVirtualDisk(h, nullptr,
                          ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY | ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME,
                          0, &ap, nullptr);
    if (r != ERROR_SUCCESS)
    {
        CloseHandle(h);
        return false;
    }
    // PERMANENT keeps shit mounted after close
    CloseHandle(h);

    DWORD letter = 0;
    for (int tries = 0; tries < 50; ++tries)
    {
        DWORD now = GetLogicalDrives();
        DWORD added = now & ~g_drivesBefore;
        if (added)
        {
            for (int i = 0; i < 26; ++i)
                if (added & (1u << i))
                {
                    letter = i;
                    break;
                }
            break;
        }
        Sleep(200);
    }
    if (!letter && !(GetLogicalDrives() & ~g_drivesBefore))
        return false;

    wchar_t root[4] = {(wchar_t)(L'A' + letter), L':', L'\\', 0};
    if (mountLetter)
        *mountLetter = root;

    const wchar_t* cands[] = {L"sources\\install.wim", L"sources\\install.esd"};
    for (const wchar_t* c : cands)
    {
        std::wstring p = std::wstring(root) + c;
        if (PathFileExistsW(p.c_str()))
        {
            if (wimPath)
                *wimPath = p;
            return true;
        }
    }
    return false;
}

void UnmountIso(const std::wstring& iso)
{
    VIRTUAL_STORAGE_TYPE vst = {};
    vst.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_ISO;
    vst.VendorId = kVendorMicrosoft;
    HANDLE h = nullptr;
    OPEN_VIRTUAL_DISK_PARAMETERS op = {};
    op.Version = OPEN_VIRTUAL_DISK_VERSION_1;
    if (OpenVirtualDisk(&vst, iso.c_str(), VIRTUAL_DISK_ACCESS_DETACH, OPEN_VIRTUAL_DISK_FLAG_NONE,
                        &op, &h) == ERROR_SUCCESS)
    {
        DetachVirtualDisk(h, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
        CloseHandle(h);
    }
}

// wim via wimgapi (loaded dynamically, 8.1 has it)
namespace wim
{
using WIMCreateFile_t = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, DWORD, DWORD, PDWORD);
using WIMSetTemporaryPath_t = BOOL(WINAPI*)(HANDLE, LPCWSTR);
using WIMLoadImage_t = HANDLE(WINAPI*)(HANDLE, DWORD);
using WIMExtractImagePath_t = BOOL(WINAPI*)(HANDLE, LPCWSTR, LPCWSTR, DWORD);
using WIMGetImageCount_t = DWORD(WINAPI*)(HANDLE);
using WIMCloseHandle_t = BOOL(WINAPI*)(HANDLE);
using WIMMountImageHandle_t = BOOL(WINAPI*)(HANDLE, PCWSTR, DWORD);
using WIMUnmountImageHandle_t = BOOL(WINAPI*)(HANDLE, DWORD);

HMODULE mod = nullptr;
WIMCreateFile_t Create = nullptr;
WIMSetTemporaryPath_t SetTemp = nullptr;
WIMLoadImage_t Load = nullptr;
WIMExtractImagePath_t Extract = nullptr;
WIMGetImageCount_t Count = nullptr;
WIMCloseHandle_t Close = nullptr;
WIMMountImageHandle_t MountH = nullptr;
WIMUnmountImageHandle_t UnmountH = nullptr;

bool Init()
{
    if (mod)
        return true;
    mod = LoadLibraryW(L"wimgapi.dll");
    if (!mod)
        return false;
    Create = (WIMCreateFile_t)GetProcAddress(mod, "WIMCreateFile");
    SetTemp = (WIMSetTemporaryPath_t)GetProcAddress(mod, "WIMSetTemporaryPath");
    Load = (WIMLoadImage_t)GetProcAddress(mod, "WIMLoadImage");
    Extract = (WIMExtractImagePath_t)GetProcAddress(mod, "WIMExtractImagePath");
    Count = (WIMGetImageCount_t)GetProcAddress(mod, "WIMGetImageCount");
    Close = (WIMCloseHandle_t)GetProcAddress(mod, "WIMCloseHandle");
    MountH = (WIMMountImageHandle_t)GetProcAddress(mod, "WIMMountImageHandle");
    UnmountH = (WIMUnmountImageHandle_t)GetProcAddress(mod, "WIMUnmountImageHandle");
    return Create && Load && Extract && Count && Close;
}
}

#ifndef WIM_GENERIC_READ
#define WIM_GENERIC_READ 0x80000000
#define WIM_OPEN_EXISTING 3
#define WIM_FLAG_SHARE_WRITE 0x00000002
#endif
#ifndef WIM_GENERIC_MOUNT
#define WIM_GENERIC_MOUNT 0x20000000
#endif
#ifndef WIM_FLAG_MOUNT_READONLY
#define WIM_FLAG_MOUNT_READONLY 0x00000200
#endif

bool WimExtractFile(const std::wstring& wimPath, int imageIndex, const std::wstring& pathInImage,
                    const std::wstring& destFile)
{
    if (!wim::Init())
        return false;
    DWORD created = 0;
    HANDLE hWim = wim::Create(wimPath.c_str(), WIM_GENERIC_READ, WIM_OPEN_EXISTING,
                              WIM_FLAG_SHARE_WRITE, 0, &created);
    if (!hWim)
        return false;
    wim::SetTemp(hWim, TempDir(L"wim").c_str());

    bool ok = false;
    std::wstring parent = destFile.substr(0, destFile.find_last_of(L'\\'));
    SHCreateDirectoryExW(nullptr, parent.c_str(), nullptr);

    int lo = imageIndex, hi = imageIndex;
    if (imageIndex <= 0)
    {
        lo = 1;
        hi = (int)wim::Count(hWim);
    }
    for (int i = lo; i <= hi && !ok; ++i)
    {
        HANDLE hImg = wim::Load(hWim, (DWORD)i);
        if (!hImg)
            continue;
        if (wim::Extract(hImg, pathInImage.c_str(), destFile.c_str(), 0))
            ok = true;
        wim::Close(hImg);
    }
    wim::Close(hWim);
    return ok;
}

// msu/cab via expand.exe, system locale first then en-us then any
static bool RunExpand(const std::wstring& src, const std::wstring& dest)
{
    SHCreateDirectoryExW(nullptr, dest.c_str(), nullptr);
    wchar_t sys[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(sys) + L"\\expand.exe\" -F:* \"" + src + L"\" \"" +
                       dest + L"\"";
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(0);
    STARTUPINFOW si = {sizeof(si)};
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        nullptr, &si, &pi))
        return false;
    WaitForSingleObject(pi.hProcess, 180000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

static std::wstring SystemLocaleTag()  // e.g. pl-pl
{
    wchar_t loc[LOCALE_NAME_MAX_LENGTH] = {};
    GetUserDefaultLocaleName(loc, ARRAYSIZE(loc));
    std::wstring s = loc;
    for (wchar_t& c : s)
        c = (wchar_t)towlower(c);
    return s;
}

static void WalkFiles(const std::wstring& dir, std::vector<std::wstring>& out)
{
    WIN32_FIND_DATAW fd = {};
    HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
            continue;
        std::wstring p = dir + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            WalkFiles(p, out);
        else
            out.push_back(p);
    } while (FindNextFileW(f, &fd));
    FindClose(f);
}

static bool PickAndCopy(const std::vector<std::wstring>& files, const std::wstring& wantName,
                        const std::wstring& locale, const std::wstring& dest)
{
    std::wstring bestLoc, bestEn, bestAny;
    for (const auto& f : files)
    {
        if (_wcsicmp(PathFindFileNameW(f.c_str()), wantName.c_str()) != 0)
            continue;
        std::wstring low = f;
        for (wchar_t& c : low)
            c = (wchar_t)towlower(c);
        if (!locale.empty() && low.find(L"_" + locale + L"_") != std::wstring::npos)
            bestLoc = f;
        else if (low.find(L"_en-us_") != std::wstring::npos)
            bestEn = f;
        else
            bestAny = f;
    }
    const std::wstring& pick = !bestLoc.empty() ? bestLoc : (!bestEn.empty() ? bestEn : bestAny);
    if (pick.empty())
        return false;
    std::wstring parent = dest.substr(0, dest.find_last_of(L'\\'));
    SHCreateDirectoryExW(nullptr, parent.c_str(), nullptr);
    return CopyFileW(pick.c_str(), dest.c_str(), FALSE) != 0;
}

// neutral file: prefer a path with no _xx-xx_ in it
static bool PickNeutral(const std::vector<std::wstring>& files, const std::wstring& wantName,
                        const std::wstring& dest)
{
    std::wstring neutral, any;
    for (const auto& f : files)
    {
        if (_wcsicmp(PathFindFileNameW(f.c_str()), wantName.c_str()) != 0)
            continue;
        std::wstring low = f;
        for (wchar_t& c : low)
            c = (wchar_t)towlower(c);
        bool hasLang = false;  // _ll-cc_ anywhere
        for (size_t i = 0; i + 7 <= low.size(); ++i)
            if (low[i] == L'_' && low[i + 3] == L'-' && low[i + 6] == L'_' && iswalpha(low[i + 1]) &&
                iswalpha(low[i + 2]) && iswalpha(low[i + 4]) && iswalpha(low[i + 5]))
            {
                hasLang = true;
                break;
            }
        if (!hasLang && neutral.empty())
            neutral = f;
        else if (any.empty())
            any = f;
    }
    const std::wstring& pick = !neutral.empty() ? neutral : any;
    if (pick.empty())
        return false;
    SHCreateDirectoryExW(nullptr, dest.substr(0, dest.find_last_of(L'\\')).c_str(), nullptr);
    return CopyFileW(pick.c_str(), dest.c_str(), FALSE) != 0;
}

// msu = two expand levels
static void ExpandPackage(const std::wstring& pkg, const std::wstring& outDir, std::wstring* log)
{
    SHCreateDirectoryExW(nullptr, outDir.c_str(), nullptr);
    if (EndsWithI(pkg, L".msu"))
    {
        std::wstring tmp1 = outDir + L"\\_msu";
        RunExpand(pkg, tmp1);
        std::vector<std::wstring> lvl1;
        WalkFiles(tmp1, lvl1);
        bool anyCab = false;
        for (const auto& f : lvl1)
            if (EndsWithI(f, L".cab") &&
                _wcsicmp(PathFindFileNameW(f.c_str()), L"WSUSSCAN.cab") != 0)
            {
                RunExpand(f, outDir);
                anyCab = true;
            }
        if (!anyCab)
            Log(log, L"  (no inner .cab inside the .msu)");
    }
    else
    {
        RunExpand(pkg, outDir);
    }
}

// | candidate lists and {lang}
static std::wstring ExpandLang(const std::wstring& s, const std::wstring& lang)
{
    std::wstring r = s;
    const std::wstring key = L"{lang}";
    for (size_t p; (p = r.find(key)) != std::wstring::npos;)
        r.replace(p, key.size(), lang);
    return r;
}

static bool HasLang(const wchar_t* s)
{
    return s && wcsstr(s, L"{lang}") != nullptr;
}

static std::vector<std::wstring> SplitBar(const wchar_t* s)
{
    std::vector<std::wstring> out;
    std::wstring cur;
    for (const wchar_t* p = s; p && *p; ++p)
    {
        if (*p == L'|')
        {
            if (!cur.empty())
                out.push_back(cur);
            cur.clear();
        }
        else
            cur += *p;
    }
    if (!cur.empty())
        out.push_back(cur);
    return out;
}

static std::wstring Lower(std::wstring s)
{
    for (wchar_t& c : s)
        c = (wchar_t)towlower(c);
    return s;
}

// display language, then en-US
static std::vector<std::wstring> LangsToTry(const wchar_t* tmpl)
{
    if (!HasLang(tmpl))
        return {L""};
    std::vector<std::wstring> l = {UiLanguageName()};
    if (_wcsicmp(l[0].c_str(), L"en-US") != 0)
        l.push_back(L"en-US");
    return l;
}

// pl-pl -> pl-PL
static std::wstring CanonicalLang(const std::wstring& tag)
{
    if (tag.size() < 2 || tag.size() >= LOCALE_NAME_MAX_LENGTH || tag.find(L'-') == std::wstring::npos)
        return L"";
    for (wchar_t c : tag)
        if (!iswalnum(c) && c != L'-')
            return L"";
    const LCID lcid = LocaleNameToLCID(tag.c_str(), 0);
    if (!lcid || lcid == LOCALE_CUSTOM_UNSPECIFIED || lcid == LOCALE_CUSTOM_DEFAULT)
        return L"";
    wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
    if (!LCIDToLocaleName(lcid, name, ARRAYSIZE(name), 0))
        return L"";
    return name;
}

static std::wstring LangStagingPath(const std::wstring& stagingDir, const AssetSpec& a,
                                    const std::wstring& lang)
{
    return stagingDir + L"\\" + kLangsDir + L"\\" + lang + L"\\" + ExpandLang(a.destRel, lang);
}

static std::vector<std::wstring> StagedLangs(const std::wstring& stagingDir)
{
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW fd = {};
    HANDLE f = FindFirstFileW((stagingDir + L"\\" + kLangsDir + L"\\*").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE)
        return out;
    do
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != L'.')
            out.push_back(fd.cFileName);
    while (FindNextFileW(f, &fd));
    FindClose(f);
    return out;
}

static std::vector<std::wstring> AssetLangs(const std::wstring& stagingDir, const AssetSpec& a)
{
    std::vector<std::wstring> out;
    for (const auto& l : StagedLangs(stagingDir))
        if (PathFileExistsW(LangStagingPath(stagingDir, a, l).c_str()))
            out.push_back(l);
    return out;
}

static bool CopyToStaging(const std::wstring& src, const std::wstring& dest)
{
    SHCreateDirectoryExW(nullptr, dest.substr(0, dest.find_last_of(L'\\')).c_str(), nullptr);
    return CopyFileW(src.c_str(), dest.c_str(), FALSE) != 0;
}

static void DeleteTree(const std::wstring& dir)
{
    WIN32_FIND_DATAW fd = {};
    HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
                continue;
            const std::wstring p = dir + L"\\" + fd.cFileName;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                DeleteTree(p);
            else
            {
                SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(p.c_str());
            }
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    RemoveDirectoryW(dir.c_str());
}

static std::wstring MatchLangTail(const std::wstring& pathOrig, const std::wstring& pathLower,
                                  const std::wstring& templLower)
{
    size_t leaf = templLower.find_last_of(L'\\');
    size_t parent = (leaf != std::wstring::npos && leaf) ? templLower.find_last_of(L'\\', leaf - 1)
                                                         : std::wstring::npos;
    const std::wstring tail =
        templLower.substr(parent == std::wstring::npos ? (leaf == std::wstring::npos ? 0 : leaf)
                                                       : parent);
    const size_t k = tail.find(L"{lang}");
    if (k == std::wstring::npos)
        return L"";
    const std::wstring pre = tail.substr(0, k), post = tail.substr(k + 6);
    if (pathLower.size() < pre.size() + post.size() + 2 ||
        pathLower.compare(pathLower.size() - post.size(), post.size(), post) != 0)
        return L"";
    const size_t end = pathLower.size() - post.size();
    size_t start = end;
    while (start > 0 && (iswalnum(pathLower[start - 1]) || pathLower[start - 1] == L'-'))
        --start;
    if (start == end || start < pre.size() ||
        pathLower.compare(start - pre.size(), pre.size(), pre) != 0)
        return L"";
    return CanonicalLang(pathOrig.substr(start, end - start));
}

// language from the component folder name (..._pl-pl_<hash>\file)
static std::wstring LangFromComponentPath(const std::wstring& path)
{
    size_t end = path.find_last_of(L'\\');
    while (end != std::wstring::npos && end > 0)
    {
        size_t begin = path.find_last_of(L'\\', end - 1);
        begin = begin == std::wstring::npos ? 0 : begin + 1;
        const std::wstring dir = path.substr(begin, end - begin);
        size_t t0 = 0;
        for (;;)
        {
            const size_t t1 = dir.find(L'_', t0);
            const std::wstring tok = dir.substr(t0, t1 == std::wstring::npos ? std::wstring::npos : t1 - t0);
            const std::wstring lang = CanonicalLang(tok);
            if (!lang.empty())
                return lang;
            if (t1 == std::wstring::npos)
                break;
            t0 = t1 + 1;
        }
        if (begin == 0)
            break;
        end = begin - 1;
    }
    return L"";
}

static bool AssetPresent(const std::wstring& stagingDir, const AssetSpec& a)
{
    if (IsPerLang(a))
        return !AssetLangs(stagingDir, a).empty();
    return PathFileExistsW((stagingDir + L"\\" + a.destRel).c_str()) != FALSE;
}

static void WalkLimited(const std::wstring& dir, int depth, std::vector<std::wstring>& out)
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
            if (depth > 0 && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                WalkLimited(p, depth - 1, out);
        }
        else
            out.push_back(p);
    } while (FindNextFileW(f, &fd));
    FindClose(f);
}

static bool MatchesTail(const std::wstring& pathLower, const std::wstring& candidate)
{
    std::wstring c = Lower(candidate);
    size_t leaf = c.find_last_of(L'\\');
    if (leaf == std::wstring::npos)
        return false;
    size_t parent = leaf ? c.find_last_of(L'\\', leaf - 1) : std::wstring::npos;
    const std::wstring tail = c.substr(parent == std::wstring::npos ? 0 : parent);
    return pathLower.size() >= tail.size() &&
           pathLower.compare(pathLower.size() - tail.size(), tail.size(), tail) == 0;
}

// mount read only and look for whatever direct extraction didnt find (location differs per build)
static void FindInMountedImage(const std::wstring& wimPath, const std::vector<const AssetSpec*>& todo,
                               const std::wstring& stagingDir, std::wstring* log)
{
    if (todo.empty() || !wim::Init() || !wim::MountH || !wim::UnmountH)
        return;
    Log(log, L"  Searching the image for %zu missing file(s)\x2026", todo.size());
    DWORD created = 0;
    HANDLE hWim = wim::Create(wimPath.c_str(), WIM_GENERIC_READ | WIM_GENERIC_MOUNT,
                              WIM_OPEN_EXISTING, 0, 0, &created);
    if (!hWim)
    {
        Log(log, L"  (could not open the image for mounting: %lu)", GetLastError());
        return;
    }
    wim::SetTemp(hWim, TempDir(L"wimtmp").c_str());
    const std::wstring mountDir = TempDir(L"wimmount");
    HANDLE hImg = wim::Load(hWim, 1);
    if (hImg && wim::MountH(hImg, mountDir.c_str(), WIM_FLAG_MOUNT_READONLY))
    {
        std::vector<std::wstring> files;
        WalkLimited(mountDir + L"\\Windows\\SystemResources", 4, files);
        WalkLimited(mountDir + L"\\Windows\\System32", 1, files);
        std::vector<std::wstring> lower;
        int listed = 0;
        for (const auto& f : files)
        {
            lower.push_back(Lower(f));
            if (lower.back().find(L"windows.ui.search") != std::wstring::npos && listed++ < 24)
                Log(log, L"    found %s", f.c_str() + mountDir.size());
        }
        for (const AssetSpec* a : todo)
        {
            if (IsPerLang(*a))
            {
                // every language in the image
                int count = 0;
                for (const auto& cand : SplitBar(a->fromWim))
                {
                    const std::wstring templ = Lower(cand);
                    for (size_t i = 0; i < files.size(); ++i)
                    {
                        const std::wstring lang = MatchLangTail(files[i], lower[i], templ);
                        if (lang.empty())
                            continue;
                        const std::wstring dest = LangStagingPath(stagingDir, *a, lang);
                        if (PathFileExistsW(dest.c_str()))
                            continue;  // already got this lang
                        if (CopyToStaging(files[i], dest))
                            ++count;
                    }
                }
                Log(log, L"  [wim] %s: %d language(s)", a->label, count);
                continue;
            }
            bool done = false;
            for (const auto& lang : LangsToTry(a->destRel))
            {
                for (const auto& cand : SplitBar(a->fromWim))
                {
                    const std::wstring want = ExpandLang(cand, lang);
                    for (size_t i = 0; i < files.size() && !done; ++i)
                    {
                        if (!MatchesTail(lower[i], want))
                            continue;
                        const std::wstring dest = stagingDir + L"\\" + ExpandLang(a->destRel, lang);
                        SHCreateDirectoryExW(nullptr, dest.substr(0, dest.find_last_of(L'\\')).c_str(),
                                             nullptr);
                        if (CopyFileW(files[i].c_str(), dest.c_str(), FALSE))
                        {
                            Log(log, L"  [wim] %s%s%s (%s)", a->label, lang.empty() ? L"" : L" ",
                                lang.c_str(), files[i].c_str() + mountDir.size());
                            done = true;
                        }
                    }
                    if (done)
                        break;
                }
                if (done)
                    break;
            }
            if (!done)
                Log(log, L"  [wim] MISSING %s", a->label);
        }
        wim::UnmountH(hImg, 0);
    }
    else
    {
        Log(log, L"  (could not mount the image: %lu)", GetLastError());
    }
    if (hImg)
        wim::Close(hImg);
    wim::Close(hWim);
    RemoveDirectoryW(mountDir.c_str());
}

bool ExtractAll(const ExtractInputs& in, const std::wstring& stagingDir,
                std::vector<std::wstring>* produced, std::vector<std::wstring>* missing,
                std::wstring* log)
{
    // wipe staging every time (only RTShell-staging*)
    if (stagingDir.size() > 3 && StrStrIW(stagingDir.c_str(), L"\\RTShell-staging"))
        DeleteTree(stagingDir);
    SHCreateDirectoryExW(nullptr, (stagingDir + L"\\assets").c_str(), nullptr);
    const auto& assets = Assets();

    // rough progress: iso gets the first chunk, kb the rest, never goes backwards
    const bool haveIso = !in.isoPath.empty(), haveKb = !in.kbPackage.empty();
    const int isoEnd = haveIso ? (haveKb ? 55 : 95) : 0;
    int lastPct = -1;
    auto prog = [&](int pct) {
        pct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
        if (pct > lastPct && in.progress)
            in.progress(pct);
        if (pct > lastPct)
            lastPct = pct;
    };
    auto isoAt = [&](int part) { prog(isoEnd * part / 100); };
    auto kbAt = [&](int part) { prog(isoEnd + (95 - isoEnd) * part / 100); };
    prog(0);

    // 9785 iso
    if (!in.isoPath.empty())
    {
        std::wstring wim, letter;
        if (MountIsoAndFindWim(in.isoPath, &wim, &letter))
        {
            Log(log, L"Mounted ISO at %s, using %s", letter.c_str(), wim.c_str());
            isoAt(10);
            std::vector<const AssetSpec*> notFound;
            size_t done = 0;
            for (const auto& a : assets)
            {
                isoAt(10 + (int)(50 * done++ / (assets.size() ? assets.size() : 1)));
                if (!a.fromWim)
                    continue;
                if (IsPerLang(a))
                {
                    notFound.push_back(&a);  // all langs, from the mounted image
                    continue;
                }
                bool ok = false;
                for (const auto& lang : LangsToTry(a.destRel))
                {
                    for (const auto& cand : SplitBar(a.fromWim))
                    {
                        const std::wstring dest = stagingDir + L"\\" + ExpandLang(a.destRel, lang);
                        if (WimExtractFile(wim, 0, ExpandLang(cand, lang), dest))
                        {
                            Log(log, L"  [wim] %s%s%s", a.label, lang.empty() ? L"" : L" ",
                                lang.c_str());
                            ok = true;
                            break;
                        }
                    }
                    if (ok)
                        break;
                }
                if (!ok)
                    notFound.push_back(&a);
            }
            isoAt(60);
            FindInMountedImage(wim, notFound, stagingDir, log);
            isoAt(90);
            // cant mount, at least grab this pcs lang + en-US straight from the wim
            for (const AssetSpec* a : notFound)
            {
                if (!IsPerLang(*a) || AssetPresent(stagingDir, *a))
                    continue;
                for (const auto& lang : LangsToTry(L"{lang}"))
                    for (const auto& cand : SplitBar(a->fromWim))
                        if (WimExtractFile(wim, 0, ExpandLang(cand, lang),
                                           LangStagingPath(stagingDir, *a, lang)))
                        {
                            Log(log, L"  [wim] %s %s (direct)", a->label, lang.c_str());
                            break;
                        }
            }
            UnmountIso(in.isoPath);
        }
        else
        {
            Log(log, L"Could not mount the ISO or find install.wim/esd");
        }
        isoAt(100);
    }

    // KB3033055 arm
    if (!in.kbPackage.empty())
    {
        std::wstring tree = TempDir(L"kb");
        kbAt(5);
        ExpandPackage(in.kbPackage, tree, log);
        kbAt(60);
        std::vector<std::wstring> files;
        WalkFiles(tree, files);
        Log(log, L"Expanded %zu files from the update package", files.size());
        const std::wstring locale = SystemLocaleTag();
        Log(log, L"System locale: %s", locale.c_str());
        {
            int listed = 0;
            for (const auto& f : files)
                if (Lower(f).find(L"windows.ui.search") != std::wstring::npos && listed++ < 24)
                    Log(log, L"    found %s", f.c_str() + tree.size());
        }
        size_t done = 0;
        for (const auto& a : assets)
        {
            kbAt(60 + (int)(40 * done++ / (assets.size() ? assets.size() : 1)));
            if (!a.fromCab)
                continue;
            if (a.fromWim && AssetPresent(stagingDir, a))
                continue;  // already from 9785
            if (IsPerLang(a))
            {
                // every language in the package
                const std::wstring want = Lower(a.fromCab);
                const bool nameHasLang = want.find(L"{lang}") != std::wstring::npos;
                int count = 0;
                for (const auto& f : files)
                {
                    const wchar_t* leaf = PathFindFileNameW(f.c_str());
                    std::wstring lang;
                    if (nameHasLang)
                        lang = MatchLangTail(leaf, Lower(leaf), want);
                    else if (_wcsicmp(leaf, a.fromCab) == 0)
                        lang = LangFromComponentPath(f);
                    if (lang.empty())
                        continue;
                    const std::wstring dest = LangStagingPath(stagingDir, a, lang);
                    if (PathFileExistsW(dest.c_str()))
                        continue;
                    if (CopyToStaging(f, dest))
                        ++count;
                }
                Log(log, count ? L"  [cab] %s: %d language(s)" : L"  [cab] MISSING %s", a.label,
                    count);
                continue;
            }
            bool ok = false;
            const bool neutral = a.fromCab[0] == L'!';
            const wchar_t* cabName = neutral ? a.fromCab + 1 : a.fromCab;
            for (const auto& lang : LangsToTry(cabName))
            {
                const std::wstring dest = stagingDir + L"\\" + ExpandLang(a.destRel, lang);
                if (neutral ? PickNeutral(files, cabName, dest)
                            : PickAndCopy(files, ExpandLang(cabName, lang), locale, dest))
                {
                    Log(log, L"  [cab] %s%s%s", a.label, lang.empty() ? L"" : L" ", lang.c_str());
                    ok = true;
                    break;
                }
            }
            if (!ok)
                Log(log, L"  [cab] MISSING %s", a.label);
        }
        kbAt(100);
    }

    {
        std::wstring all;
        for (const auto& l : StagedLangs(stagingDir))
            all += (all.empty() ? L"" : L", ") + l;
        Log(log, L"Languages in this payload: %s", all.empty() ? L"(none)" : all.c_str());
    }
    for (const auto& a : assets)
    {
        if (AssetPresent(stagingDir, a))
        {
            if (produced)
            {
                std::wstring label = a.label;
                if (IsPerLang(a))
                {
                    wchar_t n[48];
                    swprintf_s(n, L" - %zu language(s)", AssetLangs(stagingDir, a).size());
                    label += n;
                }
                produced->push_back(label);
            }
        }
        else if (missing)
        {
            missing->push_back(a.label);
        }
    }
    prog(100);
    return true;
}
}
