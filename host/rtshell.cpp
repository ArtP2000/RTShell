// rtshell agent/injector, loads rtshell_hook.dll into explorer and logonui

#include "common/rt_common.h"

#include <shlwapi.h>
#include <shellapi.h>  // CommandLineToArgvW
#include <tlhelp32.h>
#include <winternl.h>
#include <shlobj.h>
#include <algorithm>
#include <string>
#include <vector>

#pragma comment(lib, "shlwapi.lib")

namespace
{
const wchar_t kHookDll[] = L"rtshell_hook.dll";
const wchar_t kRunValue[] = L"RTShell";
const wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

std::wstring SelfDir()
{
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    PathRemoveFileSpecW(path);
    return path;
}

std::wstring HookDllPath()
{
    std::wstring dir = rt::RegReadString(HKEY_LOCAL_MACHINE, rt::kRTShellKey, L"InstallDir");
    if (dir.empty())
        dir = SelfDir();
    std::wstring p = dir;
    if (!p.empty() && p.back() != L'\\')
        p += L'\\';
    p += kHookDll;
    return p;
}

std::vector<DWORD> FindProcesses(const wchar_t* name, bool sameSessionOnly)
{
    std::vector<DWORD> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return out;
    DWORD mySession = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &mySession);
    PROCESSENTRY32W pe = {sizeof(pe)};
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
    {
        if (_wcsicmp(pe.szExeFile, name) != 0)
            continue;
        DWORD session = 0;
        if (sameSessionOnly && ProcessIdToSessionId(pe.th32ProcessID, &session) &&
            session != mySession)
            continue;
        out.push_back(pe.th32ProcessID);
    }
    CloseHandle(snap);
    return out;
}

bool ModuleLoadedIn(DWORD pid, const wchar_t* dllName)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE)
        return false;
    bool found = false;
    MODULEENTRY32W me = {sizeof(me)};
    for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me))
        if (_wcsicmp(me.szModule, dllName) == 0)
        {
            found = true;
            break;
        }
    CloseHandle(snap);
    return found;
}

using NtCreateThreadEx_t = LONG(NTAPI*)(PHANDLE, ACCESS_MASK, PVOID, HANDLE, PVOID, PVOID, ULONG,
                                         SIZE_T, SIZE_T, SIZE_T, PVOID);

// CreateRemoteThread or NtCreateThreadEx for another session (service -> user / logonui)
HANDLE StartRemoteThread(HANDLE proc, LPTHREAD_START_ROUTINE fn, void* arg)
{
    HANDLE th = CreateRemoteThread(proc, nullptr, 0, fn, arg, 0, nullptr);
    if (th)
        return th;
    static auto ntCreate =
        (NtCreateThreadEx_t)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateThreadEx");
    if (!ntCreate)
        return nullptr;
    HANDLE h = nullptr;
    const LONG st = ntCreate(&h, THREAD_ALL_ACCESS, nullptr, proc, (PVOID)fn, arg, 0, 0, 0, 0,
                             nullptr);
    return st >= 0 ? h : nullptr;
}

// LoadLibraryW gave NULL in the target, check the file + its imports here to see why
void DiagnoseHookDll(const std::wstring& dllPath)
{
    static volatile LONG s_done = 0;
    if (InterlockedExchange(&s_done, 1))
        return;  // once per service run
    rt::Log(L"diag: hook DLL path '%s'", dllPath.c_str());
    HANDLE f = CreateFileW(dllPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
    {
        rt::Log(L"diag: cannot open it: error %lu", GetLastError());
        return;
    }
    std::vector<BYTE> img;
    LARGE_INTEGER sz = {};
    GetFileSizeEx(f, &sz);
    img.resize((size_t)sz.QuadPart);
    DWORD got = 0;
    const BOOL rd = ReadFile(f, img.data(), (DWORD)img.size(), &got, nullptr);
    CloseHandle(f);
    if (!rd || got != img.size() || img.size() < 0x400)
    {
        rt::Log(L"diag: read failed (%lu bytes of %zu)", got, img.size());
        return;
    }
    auto* dos = (IMAGE_DOS_HEADER*)img.data();
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || (size_t)dos->e_lfanew + 0x200 > img.size())
    {
        rt::Log(L"diag: not a PE file");
        return;
    }
    auto* fh = (IMAGE_FILE_HEADER*)(img.data() + dos->e_lfanew + 4);
    const WORD magic = *(WORD*)((BYTE*)fh + sizeof(IMAGE_FILE_HEADER));
    rt::Log(L"diag: size %zu, machine 0x%04X, optional header 0x%03X (this service: %s)",
            img.size(), fh->Machine, magic, sizeof(void*) == 8 ? L"x64" : L"x86");
    if (magic != IMAGE_NT_OPTIONAL_HDR_MAGIC)
    {
        rt::Log(L"diag: wrong architecture for this Windows - the x86 and x64 builds are mixed up");
        return;
    }
    auto* nt = (IMAGE_NT_HEADERS*)(img.data() + dos->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt);
    auto rva2p = [&](DWORD rva) -> BYTE* {
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
            if (rva >= sec[i].VirtualAddress &&
                rva < sec[i].VirtualAddress + (std::max)(sec[i].Misc.VirtualSize, sec[i].SizeOfRawData))
            {
                const size_t off = rva - sec[i].VirtualAddress + sec[i].PointerToRawData;
                return off < img.size() ? img.data() + off : nullptr;
            }
        return nullptr;
    };
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    auto* imp = (IMAGE_IMPORT_DESCRIPTOR*)rva2p(dir.VirtualAddress);
    int bad = 0;
    for (; imp && imp->Name; ++imp)
    {
        const char* modName = (const char*)rva2p(imp->Name);
        if (!modName)
            break;
        HMODULE m = LoadLibraryExA(modName, nullptr, DONT_RESOLVE_DLL_REFERENCES);
        if (!m)
        {
            rt::Log(L"diag: import module %S cannot be loaded: error %lu", modName, GetLastError());
            ++bad;
            continue;
        }
        auto* thunk = (IMAGE_THUNK_DATA*)rva2p(imp->OriginalFirstThunk ? imp->OriginalFirstThunk
                                                                       : imp->FirstThunk);
        for (; thunk && thunk->u1.AddressOfData; ++thunk)
        {
            if (IMAGE_SNAP_BY_ORDINAL(thunk->u1.Ordinal))
            {
                const WORD ord = (WORD)IMAGE_ORDINAL(thunk->u1.Ordinal);
                if (!GetProcAddress(m, MAKEINTRESOURCEA(ord)))
                {
                    rt::Log(L"diag: %S has no ordinal %u", modName, ord);
                    ++bad;
                }
                continue;
            }
            auto* ibn = (IMAGE_IMPORT_BY_NAME*)rva2p((DWORD)thunk->u1.AddressOfData);
            if (ibn && !GetProcAddress(m, (const char*)ibn->Name))
            {
                rt::Log(L"diag: %S has no export %S", modName, (const char*)ibn->Name);
                ++bad;
            }
        }
    }
    rt::Log(L"diag: %d missing import(s)%s", bad,
            bad ? L"" : L" - the file loads here; DllMain/TLS or access in the target fails");
    // last check, load as image here (no code runs)
    if (HMODULE h = LoadLibraryExW(dllPath.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE))
        FreeLibrary(h);
    else
        rt::Log(L"diag: mapping it as an image failed: error %lu", GetLastError());
}

bool InjectInto(DWORD pid, const std::wstring& dllPath, bool checkLoaded = true)
{
    if (checkLoaded && ModuleLoadedIn(pid, kHookDll))
        return true;  // already there

    HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                                  PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
                              FALSE, pid);
    if (!proc)
    {
        rt::Log(L"OpenProcess(%lu) failed: %lu", pid, GetLastError());
        return false;
    }

    bool ok = false;
    const SIZE_T cb = (dllPath.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(proc, nullptr, cb, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (remote && WriteProcessMemory(proc, remote, dllPath.c_str(), cb, nullptr))
    {
        // kernel32 is at the same base everywhere so our LoadLibraryW addr works in the target
        HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
        auto loadLib = (LPTHREAD_START_ROUTINE)GetProcAddress(k32, "LoadLibraryW");
        HANDLE th = loadLib ? StartRemoteThread(proc, loadLib, remote) : nullptr;
        if (th)
        {
            if (WaitForSingleObject(th, 30000) == WAIT_OBJECT_0)
            {
                DWORD exitCode = 0;
                GetExitCodeThread(th, &exitCode);  // truncated HMODULE, nonzero = loaded
                ok = exitCode != 0 || ModuleLoadedIn(pid, kHookDll);
            }
            else
            {
                remote = nullptr;  // thread still owns the string
            }
            CloseHandle(th);
        }
    }
    if (remote)
        VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
    CloseHandle(proc);
    rt::Log(L"Inject pid=%lu -> %s", pid, ok ? L"ok" : L"FAILED");
    if (!ok)
        DiagnoseHookDll(dllPath);
    return ok;
}

// call RTShellUnload in the target so it cleans up
bool UnloadFrom(DWORD pid)
{
    if (!ModuleLoadedIn(pid, kHookDll))
        return true;
    HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                                  PROCESS_VM_OPERATION | PROCESS_VM_READ,
                              FALSE, pid);
    if (!proc)
        return false;

    bool ok = false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap != INVALID_HANDLE_VALUE)
    {
        MODULEENTRY32W me = {sizeof(me)};
        for (BOOL m = Module32FirstW(snap, &me); m; m = Module32NextW(snap, &me))
        {
            if (_wcsicmp(me.szModule, kHookDll) != 0)
                continue;
            HMODULE local = LoadLibraryExW(me.szExePath, nullptr, DONT_RESOLVE_DLL_REFERENCES);
            if (local)
            {
                FARPROC localProc = GetProcAddress(local, "RTShellUnload");
                if (localProc)
                {
                    auto rva = (SIZE_T)localProc - (SIZE_T)local;
                    auto remoteProc = (LPTHREAD_START_ROUTINE)((BYTE*)me.modBaseAddr + rva);
                    HANDLE th = CreateRemoteThread(proc, nullptr, 0, remoteProc, nullptr, 0,
                                                   nullptr);
                    if (th)
                    {
                        WaitForSingleObject(th, 15000);
                        CloseHandle(th);
                        ok = true;
                    }
                }
                FreeLibrary(local);
            }
            break;
        }
        CloseHandle(snap);
    }
    CloseHandle(proc);
    rt::Log(L"Unload pid=%lu -> %s", pid, ok ? L"ok" : L"FAILED");
    return ok;
}

int InjectShell()
{
    const std::wstring dll = HookDllPath();
    if (!PathFileExistsW(dll.c_str()))
    {
        rt::Log(L"hook dll not found: %s", dll.c_str());
        return 2;
    }
    rt::EnableDebugPrivilege();
    int n = 0;
    for (DWORD pid : FindProcesses(L"explorer.exe", true))
        n += InjectInto(pid, dll) ? 1 : 0;
    for (DWORD pid : FindProcesses(L"logonui.exe", true))
        InjectInto(pid, dll);  // best effort
    return n > 0 ? 0 : 1;
}

int UnloadShell()
{
    for (DWORD pid : FindProcesses(L"explorer.exe", true))
        UnloadFrom(pid);
    return 0;
}

void SetAutostart(bool on)
{
    if (on)
    {
        std::wstring cmd = L"\"" + SelfDir() + L"\\rtshell.exe\" --watch";
        rt::RegWriteString(HKEY_CURRENT_USER, kRunKey, kRunValue, cmd);
    }
    else
    {
        rt::RegDeleteValue(HKEY_CURRENT_USER, kRunKey, kRunValue);
    }
}

// rtshell --disable kills everything, EnableStartMenu is just the menu
bool RTShellDisabled()
{
    DWORD v = 0;
    return rt::RegReadDword(HKEY_CURRENT_USER, rt::kRTShellKey, L"Disabled", &v) && v;
}

// stay resident and hook every new explorer, one per session
bool ServiceRunning();

int Watch()
{
    if (ServiceRunning())
        return 0;  // service already hooks from process start
    HANDLE mtx = CreateMutexW(nullptr, FALSE, L"Local\\RTShellWatch");
    if (!mtx || GetLastError() == ERROR_ALREADY_EXISTS)
        return 0;
    rt::EnableDebugPrivilege();
    const std::wstring dll = HookDllPath();
    std::vector<DWORD> injected, seenOnce;

    while (!RTShellDisabled())
    {
        const std::vector<DWORD> now = FindProcesses(L"explorer.exe", true);
        auto has = [](const std::vector<DWORD>& v, DWORD p) {
            for (DWORD x : v)
                if (x == p)
                    return true;
            return false;
        };
        std::vector<DWORD> keep;
        for (DWORD p : injected)
            if (has(now, p))
                keep.push_back(p);
        injected.swap(keep);

        std::vector<DWORD> nextSeen;
        for (DWORD p : now)
        {
            if (has(injected, p))
                continue;
            if (!has(seenOnce, p))
            {
                nextSeen.push_back(p);  // first sighting, inject next poll
                continue;
            }
            if (InjectInto(p, dll))
            {
                injected.push_back(p);
                rt::Log(L"watch: hooked explorer pid=%lu", p);
            }
            else
            {
                nextSeen.push_back(p);  // retry
            }
        }
        seenOnce.swap(nextSeen);
        Sleep(400);
    }
    CloseHandle(mtx);
    return 0;
}

// detached rtshell --watch (mutex = noop if running)
void StartWatcher()
{
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(self) + L"\" --watch";
    STARTUPINFOW si = {sizeof(si)};
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                       DETACHED_PROCESS | CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
    {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

// service (system): hook explorer/logonui at process start
const wchar_t kServiceName[] = L"RTShell";

bool ServiceRunning()
{
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm)
        return false;
    bool running = false;
    if (SC_HANDLE s = OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS))
    {
        SERVICE_STATUS st = {};
        running = QueryServiceStatus(s, &st) && st.dwCurrentState == SERVICE_RUNNING;
        CloseServiceHandle(s);
    }
    CloseServiceHandle(scm);
    return running;
}

bool StopService(SC_HANDLE s)
{
    SERVICE_STATUS st = {};
    ControlService(s, SERVICE_CONTROL_STOP, &st);
    for (int i = 0; i < 50; i++)
    {
        if (!QueryServiceStatus(s, &st) || st.dwCurrentState == SERVICE_STOPPED)
            return true;
        Sleep(100);
    }
    return false;
}

bool RegisterLogonFilter();

int InstallService(bool start = true)
{
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
    if (!scm)
    {
        rt::Log(L"service: OpenSCManager failed %lu (not elevated?)", GetLastError());
        return 1;
    }
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const std::wstring cmd = L"\"" + std::wstring(self) + L"\" --service";

    SC_HANDLE s = CreateServiceW(scm, kServiceName, L"RTShell", SERVICE_ALL_ACCESS,
                                 SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START,
                                 SERVICE_ERROR_NORMAL, cmd.c_str(), nullptr, nullptr, nullptr,
                                 nullptr, nullptr);
    if (!s && GetLastError() == ERROR_SERVICE_EXISTS)
    {
        s = OpenServiceW(scm, kServiceName, SERVICE_ALL_ACCESS);
        if (s)
            ChangeServiceConfigW(s, SERVICE_NO_CHANGE, SERVICE_AUTO_START, SERVICE_NO_CHANGE,
                                 cmd.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr,
                                 L"RTShell");
    }
    if (!s)
    {
        rt::Log(L"service: create failed %lu", GetLastError());
        CloseServiceHandle(scm);
        return 1;
    }
    SERVICE_DESCRIPTIONW desc = {
        (LPWSTR)L"Loads RTShell into Explorer and the sign-in screen as they start."};
    ChangeServiceConfig2W(s, SERVICE_CONFIG_DESCRIPTION, &desc);
    SC_ACTION actions[3] = {{SC_ACTION_RESTART, 2000}, {SC_ACTION_RESTART, 5000},
                            {SC_ACTION_NONE, 0}};
    SERVICE_FAILURE_ACTIONSW fa = {};
    fa.dwResetPeriod = 3600;
    fa.cActions = 3;
    fa.lpsaActions = actions;
    ChangeServiceConfig2W(s, SERVICE_CONFIG_FAILURE_ACTIONS, &fa);

    // fresh install: dont start it now, runs from the next boot so nothing gets half hooked
    const bool started = !start || StartServiceW(s, 0, nullptr) ||
                         GetLastError() == ERROR_SERVICE_ALREADY_RUNNING;
    rt::Log(L"service: installed, %s", !start ? L"starts at next boot" : started ? L"started" : L"start failed");
    RegisterLogonFilter();
    CloseServiceHandle(s);
    CloseServiceHandle(scm);
    return started ? 0 : 1;
}

// sign-in filter: logonui loads our dll itself at boot before drawing avatars
const wchar_t kFilterClsid[] = L"{8B3D5C71-2E4A-4F69-9C1B-7A6E2D4F3B10}";

bool RegisterLogonFilter()
{
    const std::wstring dll = HookDllPath();
    const std::wstring clsKey = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + kFilterClsid;
    const std::wstring inproc = clsKey + L"\\InprocServer32";
    const std::wstring filterKey =
        std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\"
                     L"Credential Provider Filters\\") +
        kFilterClsid;
    bool ok = rt::RegWriteString(HKEY_LOCAL_MACHINE, clsKey.c_str(), nullptr,
                                 L"RTShell sign-in screen helper");
    ok &= rt::RegWriteString(HKEY_LOCAL_MACHINE, inproc.c_str(), nullptr, dll);
    ok &= rt::RegWriteString(HKEY_LOCAL_MACHINE, inproc.c_str(), L"ThreadingModel", L"Apartment");
    ok &= rt::RegWriteString(HKEY_LOCAL_MACHINE, filterKey.c_str(), nullptr, L"RTShell");
    rt::Log(L"logon filter registered: %d", ok ? 1 : 0);
    return ok;
}

void UnregisterLogonFilter()
{
    RegDeleteTreeW(HKEY_LOCAL_MACHINE,
                   (std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + kFilterClsid).c_str());
    RegDeleteTreeW(HKEY_LOCAL_MACHINE,
                   (std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Authentication\\"
                                 L"Credential Provider Filters\\") +
                    kFilterClsid)
                       .c_str());
}

int RemoveService()
{
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm)
        return 1;
    int rc = 1;
    if (SC_HANDLE s = OpenServiceW(scm, kServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE))
    {
        StopService(s);
        rc = DeleteService(s) ? 0 : 1;
        UnregisterLogonFilter();
        CloseServiceHandle(s);
    }
    CloseServiceHandle(scm);
    return rc;
}

SERVICE_STATUS_HANDLE g_svcHandle = nullptr;
SERVICE_STATUS g_svcStatus = {};
HANDLE g_svcStop = nullptr;

void SetSvcState(DWORD state)
{
    g_svcStatus.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_svcStatus.dwCurrentState = state;
    g_svcStatus.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP |
                                                                    SERVICE_ACCEPT_SHUTDOWN
                                                              : 0;
    g_svcStatus.dwWin32ExitCode = NO_ERROR;
    g_svcStatus.dwWaitHint = state == SERVICE_RUNNING ? 0 : 3000;
    SetServiceStatus(g_svcHandle, &g_svcStatus);
}

DWORD WINAPI SvcCtrl(DWORD ctrl, DWORD, LPVOID, LPVOID)
{
    if (ctrl == SERVICE_CONTROL_STOP || ctrl == SERVICE_CONTROL_SHUTDOWN)
    {
        SetSvcState(SERVICE_STOP_PENDING);
        SetEvent(g_svcStop);
    }
    return NO_ERROR;
}

struct InjectJob
{
    DWORD pid;
    bool logon;
    bool early;  // was running before the service
};

LONGLONG ProcessAgeMs(DWORD pid)
{
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p)
        return -1;
    FILETIME c, e, k, u;
    LONGLONG age = -1;
    if (GetProcessTimes(p, &c, &e, &k, &u))
    {
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        ULARGE_INTEGER a, b;
        a.LowPart = c.dwLowDateTime;
        a.HighPart = c.dwHighDateTime;
        b.LowPart = now.dwLowDateTime;
        b.HighPart = now.dwHighDateTime;
        age = (LONGLONG)((b.QuadPart - a.QuadPart) / 10000);
    }
    CloseHandle(p);
    return age;
}

void LogTargetModules(DWORD pid, const wchar_t* tag)
{
    DWORD logging = 0;
    if (!rt::RegReadDword(HKEY_LOCAL_MACHINE, rt::kRTShellKey, L"Logging", &logging) || !logging)
        return;
    HANDLE snap = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 5 && snap == INVALID_HANDLE_VALUE; i++)
    {
        snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snap == INVALID_HANDLE_VALUE)
        {
            if (GetLastError() != ERROR_BAD_LENGTH && GetLastError() != ERROR_PARTIAL_COPY)
                break;
            Sleep(20);
        }
    }
    if (snap == INVALID_HANDLE_VALUE)
    {
        rt::Log(L"modules %s pid=%lu: snapshot failed (%lu)", tag, pid, GetLastError());
        return;
    }
    MODULEENTRY32W me = {sizeof(me)};
    std::wstring line;
    int count = 0;
    for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me))
    {
        ++count;
        if (line.size() + wcslen(me.szModule) + 2 > 800)
        {
            rt::Log(L"modules %s pid=%lu: %s", tag, pid, line.c_str());
            line.clear();
        }
        if (!line.empty())
            line += L' ';
        line += me.szModule;
    }
    if (!line.empty())
        rt::Log(L"modules %s pid=%lu: %s", tag, pid, line.c_str());
    rt::Log(L"modules %s pid=%lu: %d total", tag, pid, count);
    CloseHandle(snap);
}

// kb3033055 colours: on a not activated 8.1 the session colour section (Local\SessionImmersiveColorPreference,
// start + accent colour that every app's uxtheme reads) is read-only for the user, so the wallpaper colour never
// reaches metro. rt in menu mode gets it everywhere, so the service (system) opens the section writable and
// hands explorer a handle; the hook dll writes the menu colours into it. value goes to a volatile key
using NtOpenSection_t = LONG(NTAPI*)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES);
void GiveColorSection(DWORD pid)
{
    static auto ntOpen = (NtOpenSection_t)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtOpenSection");
    DWORD session = 0;
    if (!ntOpen || !ProcessIdToSessionId(pid, &session))
        return;
    wchar_t name[160];
    if (session)
        swprintf_s(name, L"\\Sessions\\%lu\\BaseNamedObjects\\SessionImmersiveColorPreference", session);
    else
        wcscpy_s(name, L"\\BaseNamedObjects\\SessionImmersiveColorPreference");
    UNICODE_STRING us;
    us.Buffer = name;
    us.Length = (USHORT)(wcslen(name) * sizeof(wchar_t));
    us.MaximumLength = us.Length + sizeof(wchar_t);
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
    HANDLE sec = nullptr;
    LONG st = -1;
    for (int i = 0; i < 40 && (st = ntOpen(&sec, SECTION_MAP_READ | SECTION_MAP_WRITE | SECTION_QUERY, &oa)) < 0; i++)
        Sleep(250);  // uxtheme / theme service makes it at logon, may be a bit late
    if (st < 0)
    {
        rt::Log(L"service: colour section for session %lu not opened (0x%08X)", session, (unsigned)st);
        return;
    }
    HANDLE proc = OpenProcess(PROCESS_DUP_HANDLE, FALSE, pid);
    HANDLE theirs = nullptr;
    const bool ok = proc && DuplicateHandle(GetCurrentProcess(), sec, proc, &theirs,
                                            SECTION_MAP_READ | SECTION_MAP_WRITE, FALSE, 0);
    if (proc)
        CloseHandle(proc);
    CloseHandle(sec);
    if (!ok)
    {
        rt::Log(L"service: colour section handle for pid=%lu failed %lu", pid, GetLastError());
        return;
    }
    HKEY k = nullptr;
    const std::wstring sub = std::wstring(rt::kRTShellKey) + L"\\Runtime";
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, sub.c_str(), 0, nullptr, REG_OPTION_VOLATILE, KEY_SET_VALUE, nullptr, &k,
                        nullptr) == ERROR_SUCCESS)
    {
        wchar_t v[40];
        swprintf_s(v, L"ColorSection_%lu", pid);
        const ULONGLONG h = (ULONGLONG)(ULONG_PTR)theirs;
        RegSetValueExW(k, v, 0, REG_QWORD, (const BYTE*)&h, sizeof(h));
        RegCloseKey(k);
    }
    rt::Log(L"service: explorer pid=%lu got the session %lu colour section (0x%llX)", pid, session,
            (unsigned long long)(ULONG_PTR)theirs);
}

// explorer was up before the service (autologon, slow disk): its tile store is loaded already so the menu would
// get the start screen layout. bring it up again and hook the new one from the start
bool RestartLateExplorer(DWORD pid)
{
    DWORD session = 0;
    if (!ProcessIdToSessionId(pid, &session))
        return false;
    HANDLE proc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_INFORMATION, FALSE, pid);
    HANDLE tok = nullptr, prim = nullptr;
    if (proc && OpenProcessToken(proc, TOKEN_DUPLICATE | TOKEN_QUERY, &tok))
        DuplicateTokenEx(tok, TOKEN_ALL_ACCESS, nullptr, SecurityImpersonation, TokenPrimary, &prim);
    if (tok)
        CloseHandle(tok);
    // no token = couldnt start it again, dont touch it
    const bool killed = prim && TerminateProcess(proc, 0);
    if (killed)
        WaitForSingleObject(proc, 5000);
    if (proc)
        CloseHandle(proc);
    if (!killed)
    {
        if (prim)
            CloseHandle(prim);
        return false;
    }
    rt::Log(L"service: explorer pid=%lu was up before us, restarting it", pid);

    // winlogon usually does it by itself
    bool back = false;
    for (int i = 0; i < 30 && !back; ++i)
    {
        Sleep(100);
        for (DWORD p : FindProcesses(L"explorer.exe", false))
        {
            DWORD s = 0;
            back |= p != pid && ProcessIdToSessionId(p, &s) && s == session;
        }
    }
    if (!back)
    {
        wchar_t win[MAX_PATH] = {};
        GetWindowsDirectoryW(win, MAX_PATH);
        std::wstring cmd = L"\"" + std::wstring(win) + L"\\explorer.exe\"";
        using CreateEnv_t = BOOL(WINAPI*)(LPVOID*, HANDLE, BOOL);
        using DestroyEnv_t = BOOL(WINAPI*)(LPVOID);
        HMODULE ue = LoadLibraryW(L"userenv.dll");
        auto createEnv = ue ? (CreateEnv_t)GetProcAddress(ue, "CreateEnvironmentBlock") : nullptr;
        auto destroyEnv = ue ? (DestroyEnv_t)GetProcAddress(ue, "DestroyEnvironmentBlock") : nullptr;
        LPVOID env = nullptr;
        if (createEnv && !createEnv(&env, prim, FALSE))
            env = nullptr;
        wchar_t desk[] = L"winsta0\\default";
        STARTUPINFOW si = {sizeof(si)};
        si.lpDesktop = desk;
        PROCESS_INFORMATION pi = {};
        const BOOL ok = CreateProcessAsUserW(prim, nullptr, &cmd[0], nullptr, nullptr, FALSE,
                                             CREATE_UNICODE_ENVIRONMENT, env, nullptr, &si, &pi);
        rt::Log(L"service: explorer started by hand (%d, err %lu)", ok, ok ? 0 : GetLastError());
        if (ok)
        {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        if (env && destroyEnv)
            destroyEnv(env);
        if (ue)
            FreeLibrary(ue);
    }
    CloseHandle(prim);
    return true;
}

DWORD WINAPI InjectWorker(LPVOID p)
{
    InjectJob job = *(InjectJob*)p;
    delete (InjectJob*)p;
    const std::wstring dll = HookDllPath();
    if (job.early && !job.logon && ProcessAgeMs(job.pid) > 1500 && RestartLateExplorer(job.pid))
        return 0;  // the scan picks up the new one
    // InjectDelayMs: wait this long before injecting a new explorer (default 0)
    DWORD delay = 0;
    rt::RegReadDword(HKEY_LOCAL_MACHINE, rt::kRTShellKey, L"InjectDelayMs", &delay);
    if (delay > 30000)
        delay = 30000;
    if (!job.logon && delay)
    {
        for (;;)
        {
            const LONGLONG age = ProcessAgeMs(job.pid);
            if (age < 0 || age >= (LONGLONG)delay)
                break;
            Sleep((DWORD)((delay - age) < 100 ? (delay - age) : 100));
        }
    }
    rt::Log(L"service: %s pid=%lu is %lld ms old at injection (InjectDelayMs=%lu)",
            job.logon ? L"logonui" : L"explorer", job.pid, ProcessAgeMs(job.pid),
            (unsigned long)delay);
    LogTargetModules(job.pid, L"before injection");
    for (int attempt = 0; attempt < 5; attempt++)
    {
        if (InjectInto(job.pid, dll, attempt > 0))
        {
            rt::Log(L"service: hooked %s pid=%lu", job.logon ? L"logonui" : L"explorer", job.pid);
            if (!job.logon)
                GiveColorSection(job.pid);
            Sleep(4000);
            LogTargetModules(job.pid, L"4 s after injection");
            return 0;
        }
        Sleep(300);
    }
    rt::Log(L"service: giving up on pid=%lu", job.pid);
    return 1;
}

// one cheap system wide snapshot
using NtQSI_t = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);
void ScanShellProcesses(std::vector<std::pair<DWORD, bool>>& out, std::vector<BYTE>& buf)
{
    out.clear();
    static auto ntQsi =
        (NtQSI_t)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation");
    if (!ntQsi)
        return;
    if (buf.empty())
        buf.resize(256 * 1024);
    ULONG need = 0;
    LONG st;
    while ((st = ntQsi(5 /*SystemProcessInformation*/, buf.data(), (ULONG)buf.size(), &need)) ==
           (LONG)0xC0000004 /*STATUS_INFO_LENGTH_MISMATCH*/)
        buf.resize(need + 64 * 1024);
    if (st < 0)
        return;
    auto* e = (SYSTEM_PROCESS_INFORMATION*)buf.data();
    for (;;)
    {
        if (e->ImageName.Buffer)
        {
            const std::wstring name(e->ImageName.Buffer, e->ImageName.Length / sizeof(wchar_t));
            const DWORD pid = (DWORD)(ULONG_PTR)e->UniqueProcessId;
            if (_wcsicmp(name.c_str(), L"explorer.exe") == 0)
                out.push_back({pid, false});
            else if (_wcsicmp(name.c_str(), L"logonui.exe") == 0)
                out.push_back({pid, true});
        }
        if (!e->NextEntryOffset)
            break;
        e = (SYSTEM_PROCESS_INFORMATION*)((BYTE*)e + e->NextEntryOffset);
    }
}

void WINAPI SvcMain(DWORD, LPWSTR*)
{
    g_svcHandle = RegisterServiceCtrlHandlerExW(kServiceName, SvcCtrl, nullptr);
    if (!g_svcHandle)
        return;
    g_svcStop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    SetSvcState(SERVICE_RUNNING);
    rt::EnableDebugPrivilege();
    rt::Log(L"service: running (RTShell build %S %S)", __DATE__, __TIME__);

    std::vector<DWORD> handled;
    std::vector<std::pair<DWORD, bool>> now;
    std::vector<BYTE> buf;
    bool first = true;
    // 50ms, explorer gets hooked way before twinui/pearl, logonui before the user tile
    while (WaitForSingleObject(g_svcStop, 50) == WAIT_TIMEOUT)
    {
        ScanShellProcesses(now, buf);
        std::vector<DWORD> keep;
        for (const auto& pr : now)
        {
            bool known = false;
            for (DWORD h : handled)
                if (h == pr.first)
                    known = true;
            keep.push_back(pr.first);
            if (known)
                continue;
            HANDLE th = CreateThread(nullptr, 0, InjectWorker, new InjectJob{pr.first, pr.second, first},
                                     0, nullptr);
            if (th)
                CloseHandle(th);
        }
        handled.swap(keep);
        first = false;
    }
    rt::Log(L"service: stopping");
    SetSvcState(SERVICE_STOPPED);
}

// uninstall
const wchar_t kUninstallKey[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\RTShell";

bool IsElevated()
{
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok))
        return false;
    TOKEN_ELEVATION e = {};
    DWORD cb = 0;
    const bool ok = GetTokenInformation(tok, TokenElevation, &e, sizeof(e), &cb) && e.TokenIsElevated;
    CloseHandle(tok);
    return ok;
}

// delete now or at reboot if locked
void DeleteNowOrAtReboot(const std::wstring& path)
{
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
    if (!DeleteFileW(path.c_str()))
        MoveFileExW(path.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
}

void DeleteTree(const std::wstring& dir)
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
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                DeleteTree(p);
            else
                DeleteNowOrAtReboot(p);
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    if (!RemoveDirectoryW(dir.c_str()))
        MoveFileExW(dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
}

void KillOtherAgents()
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return;
    PROCESSENTRY32W pe = {sizeof(pe)};
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
        if (_wcsicmp(pe.szExeFile, L"rtshell.exe") == 0 && pe.th32ProcessID != GetCurrentProcessId())
            if (HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID))
            {
                TerminateProcess(h, 0);
                CloseHandle(h);
            }
    CloseHandle(snap);
}

// only remove StartColor/AccentColor if its still the one we wrote
void RemoveColorOverride(const wchar_t* value, const wchar_t* memo)
{
    DWORD ours = 0, cur = 0;
    if (rt::RegReadDword(HKEY_CURRENT_USER, rt::kRTShellKey, memo, &ours) &&
        rt::RegReadDword(HKEY_CURRENT_USER, rt::kAccentKey, value, &cur) && cur == ours)
        rt::RegDeleteValue(HKEY_CURRENT_USER, rt::kAccentKey, value);
}

// uninstall: explorer holds the hook dll, so kill it before the files go and bring it back after.
// winlogon usually respawns the shell on its own, if not start it with the non elevated token
void KillExplorer()
{
    for (DWORD pid : FindProcesses(L"explorer.exe", true))
        if (HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid))
        {
            TerminateProcess(h, 0);
            WaitForSingleObject(h, 5000);
            CloseHandle(h);
        }
}

void StartExplorerIfMissing()
{
    for (int i = 0; i < 6; ++i)
    {
        Sleep(500);
        if (!FindProcesses(L"explorer.exe", true).empty())
            return;
    }
    wchar_t win[MAX_PATH] = {};
    GetWindowsDirectoryW(win, MAX_PATH);
    std::wstring exe = std::wstring(win) + L"\\explorer.exe";
    std::wstring cmd = L"\"" + exe + L"\"";

    HANDLE tok = nullptr, linked = nullptr, prim = nullptr;
    STARTUPINFOW si = {sizeof(si)};
    PROCESS_INFORMATION pi = {};
    bool ok = false;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &tok))
    {
        TOKEN_LINKED_TOKEN lt = {};
        DWORD cb = 0;
        if (GetTokenInformation(tok, TokenLinkedToken, &lt, sizeof(lt), &cb) && lt.LinkedToken)
        {
            linked = lt.LinkedToken;
            if (DuplicateTokenEx(linked, TOKEN_ALL_ACCESS, nullptr, SecurityImpersonation, TokenPrimary, &prim))
                ok = CreateProcessAsUserW(prim, nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                                          &si, &pi) != FALSE;
        }
    }
    if (!ok)
        ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi) != FALSE;
    rt::Log(L"uninstall: explorer started by hand (%d)", ok ? 1 : 0);
    if (ok)
    {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    for (HANDLE h : {prim, linked, tok})
        if (h)
            CloseHandle(h);
}

int Uninstall(bool quiet)
{
    if (!IsElevated())
    {
        // programs and features might start us w/o admin
        wchar_t self[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        SHELLEXECUTEINFOW sei = {sizeof(sei)};
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.lpVerb = L"runas";
        sei.lpFile = self;
        sei.lpParameters = quiet ? L"--uninstall --quiet" : L"--uninstall";
        sei.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&sei))
            return 1;
        if (sei.hProcess)
        {
            WaitForSingleObject(sei.hProcess, INFINITE);
            DWORD rc = 0;
            GetExitCodeProcess(sei.hProcess, &rc);
            CloseHandle(sei.hProcess);
            return (int)rc;
        }
        return 0;
    }

    if (!quiet && MessageBoxW(nullptr,
                              L"Remove RTShell from this PC?\r\n\r\nThe Windows 8.1 Start screen comes "
                              L"back and the extracted files are deleted.",
                              L"RTShell", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
        return 2;

    rt::Log(L"uninstall: start");

    // 1) stop hooking new stuff, running explorer keeps the dll till restart
    RemoveService();  // service + logon filter
    UnregisterLogonFilter();
    KillOtherAgents();  // per user watchers
    SetAutostart(false);

    // 2) settings back to stock 8.1
    rt::SetStartMenuEnabled(false);
    RemoveColorOverride(L"StartColor", L"ColorSyncWroteStart");
    RemoveColorOverride(L"AccentColor", L"ColorSyncWroteAccent");
    rt::RegDeleteValue(HKEY_CURRENT_USER, rt::kAccentKey, L"StartColorMenu");
    rt::RegDeleteValue(HKEY_CURRENT_USER, rt::kAccentKey, L"AccentColorMenu");

    const std::wstring dir = SelfDir();
    // Logging is a dev switch, survives uninstall
    DWORD logging = 0;
    const bool keepLogging =
        rt::RegReadDword(HKEY_LOCAL_MACHINE, rt::kRTShellKey, L"Logging", &logging);
    RegDeleteTreeW(HKEY_CURRENT_USER, rt::kRTShellKey);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, rt::kRTShellKey);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kUninstallKey);
    if (keepLogging)
        rt::RegWriteDword(HKEY_LOCAL_MACHINE, rt::kRTShellKey, L"Logging", logging);

    // gpedit templates back to stock
    rt::Log(L"uninstall: %d policy file(s) restored",
            rt::RestoreProtectedFiles(rt::PolicyBackupDir(), rt::PolicyDefinitionsDir()));

    // explorer lets go of the hook dll, it comes back after the cleanup
    rt::Log(L"uninstall: restarting explorer");
    KillExplorer();

    // 3) files: install folder, logs, search cache
    rt::Log(L"uninstall: removing files");
    rt::LogShutdown();  // our log is in ProgramData
    DeleteTree(dir);
    wchar_t pd[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_COMMON_APPDATA, nullptr, 0, pd)))
        DeleteTree(std::wstring(pd) + L"\\RTShell");
    wchar_t tmp[MAX_PATH] = {};
    if (GetTempPathW(MAX_PATH, tmp))
        DeleteTree(std::wstring(tmp) + L"RTShell_search");
    StartExplorerIfMissing();

    if (!quiet &&
        MessageBoxW(nullptr,
                    L"RTShell has been removed and Explorer was restarted.\r\n\r\nRestart Windows now to finish? (The "
                    L"sign-in screen releases the remaining files at restart.)",
                    L"RTShell", MB_YESNO | MB_ICONINFORMATION) == IDYES)
    {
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
    return 0;
}

bool HasArg(int argc, wchar_t** argv, const wchar_t* flag)
{
    for (int i = 1; i < argc; ++i)
        if (_wcsicmp(argv[i], flag) == 0)
            return true;
    return false;
}

const wchar_t* ArgValue(int argc, wchar_t** argv, const wchar_t* flag)
{
    for (int i = 1; i < argc - 1; ++i)
        if (_wcsicmp(argv[i], flag) == 0)
            return argv[i + 1];
    return nullptr;
}
}

int APIENTRY wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int)
{
    rt::LogInit(L"rtshell");
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    int rc = 0;

    if (HasArg(argc, argv, L"--service"))
    {
        SERVICE_TABLE_ENTRYW table[] = {{(LPWSTR)kServiceName, SvcMain}, {nullptr, nullptr}};
        StartServiceCtrlDispatcherW(table);
    }
    else if (HasArg(argc, argv, L"--uninstall"))
    {
        rc = Uninstall(HasArg(argc, argv, L"--quiet"));
        if (argv)
            LocalFree(argv);
        return rc;  // log already closed
    }
    else if (HasArg(argc, argv, L"--install-service"))
    {
        rc = InstallService();
    }
    else if (HasArg(argc, argv, L"--remove-service"))
    {
        rc = RemoveService();
    }
    else if (HasArg(argc, argv, L"--status"))
    {
        rc = 1;
        for (DWORD pid : FindProcesses(L"explorer.exe", true))
            if (ModuleLoadedIn(pid, kHookDll))
            {
                rc = 0;
                break;
            }
    }
    else if (HasArg(argc, argv, L"--enable"))
    {
        // install / on: menu on, autostart, hook now, keep watching
        rt::RegWriteDword(HKEY_CURRENT_USER, rt::kRTShellKey, L"Disabled", 0);
        rt::SetStartMenuEnabled(true);
        // like installing the rt update, start is back shows again (up to 3x)
        rt::RegWriteDword(HKEY_CURRENT_USER, rt::kAdvancedKey,
                          L"RTStartMenuNotificationDisplayCount", 0);
        SetAutostart(true);  // fallback, the run key watcher exits when the service runs
        // --after-reboot (installer): only set everything up, rtshell kicks in after a restart.
        // hooking the already running explorer left it half done
        if (HasArg(argc, argv, L"--after-reboot"))
        {
            rc = InstallService(false);
        }
        else
        {
            // service needs admin, no service = hook running shell + watcher
            const bool svc = InstallService() == 0;
            rc = InjectShell();
            if (!svc)
                StartWatcher();
        }
    }
    else if (HasArg(argc, argv, L"--disable"))
    {
        // rtshell fully off (the taskbar tab only toggles the menu)
        rt::RegWriteDword(HKEY_CURRENT_USER, rt::kRTShellKey, L"Disabled", 1);
        SetAutostart(false);
        rc = UnloadShell();
    }
    else if (HasArg(argc, argv, L"--inject"))
    {
        rc = InjectShell();
        if (!RTShellDisabled())
            StartWatcher();
    }
    else if (HasArg(argc, argv, L"--autostart"))
    {
        const wchar_t* v = ArgValue(argc, argv, L"--autostart");
        SetAutostart(v && _wcsicmp(v, L"on") == 0);
    }
    else if (HasArg(argc, argv, L"--watch"))
    {
        rc = Watch();
    }
    else
    {
        MessageBoxW(nullptr,
                    L"RTShell agent.\n\nUsage:\n"
                    L"  rtshell --enable\n  rtshell --disable\n  rtshell --inject\n"
                    L"  rtshell --watch\n  rtshell --autostart on|off\n  rtshell --status\n"
                    L"  rtshell --install-service\n  rtshell --remove-service",
                    L"RTShell", MB_OK | MB_ICONINFORMATION);
    }

    if (argv)
        LocalFree(argv);
    rt::LogShutdown();
    return rc;
}
